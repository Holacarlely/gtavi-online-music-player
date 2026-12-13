#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifndef WINVER
#define WINVER 0x0A00
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"
#include "browser_login.h"
#include "http_client.h"
#include "radio_engine.h"

#pragma comment(lib, "ws2_32.lib")

using json = nlohmann::json;

namespace radio {
namespace {

// ---------------- 基础工具 ----------------

std::string b64encode(const std::string& in) {
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    int val = 0, bits = -6;
    for (unsigned char c : in) {
        val = (val << 8) + c;
        bits += 8;
        while (bits >= 0) {
            out.push_back(t[(val >> bits) & 0x3F]);
            bits -= 6;
        }
    }
    if (bits > -6) out.push_back(t[((val << 8) >> (bits + 8)) & 0x3F]);
    while (out.size() % 4) out.push_back('=');
    return out;
}

bool recvAll(SOCKET s, char* buf, int need) {
    int got = 0;
    while (got < need) {
        int n = ::recv(s, buf + got, need - got, 0);
        if (n <= 0) return false;
        got += n;
    }
    return true;
}

bool sendAll(SOCKET s, const char* buf, int len) {
    int sent = 0;
    while (sent < len) {
        int n = ::send(s, buf + sent, len - sent, 0);
        if (n <= 0) return false;
        sent += n;
    }
    return true;
}

// ---------------- 极简 WebSocket 客户端（只用于 CDP） ----------------

bool wsHandshake(SOCKET s, const std::string& host, int port, const std::string& path) {
    char keyRaw[16];
    for (int i = 0; i < 16; ++i) keyRaw[i] = static_cast<char>(rand() & 0xFF);
    std::string key = b64encode(std::string(keyRaw, 16));

    std::string req = "GET " + path + " HTTP/1.1\r\n";
    req += "Host: " + host + ":" + std::to_string(port) + "\r\n";
    req += "Upgrade: websocket\r\n";
    req += "Connection: Upgrade\r\n";
    req += "Sec-WebSocket-Key: " + key + "\r\n";
    req += "Sec-WebSocket-Version: 13\r\n\r\n";
    if (!sendAll(s, req.data(), static_cast<int>(req.size()))) return false;

    std::string resp;
    char c;
    while (resp.find("\r\n\r\n") == std::string::npos) {
        if (::recv(s, &c, 1, 0) != 1) return false;
        resp.push_back(c);
        if (resp.size() > 8192) return false;
    }
    return resp.find(" 101 ") != std::string::npos;
}

bool wsSendText(SOCKET s, const std::string& text) {
    std::string frame;
    frame.push_back(static_cast<char>(0x81));   // FIN + text
    size_t len = text.size();
    if (len < 126) {
        frame.push_back(static_cast<char>(0x80 | len));
    } else if (len < 65536) {
        frame.push_back(static_cast<char>(0x80 | 126));
        frame.push_back(static_cast<char>((len >> 8) & 0xFF));
        frame.push_back(static_cast<char>(len & 0xFF));
    } else {
        frame.push_back(static_cast<char>(0x80 | 127));
        for (int i = 7; i >= 0; --i) frame.push_back(static_cast<char>((len >> (i * 8)) & 0xFF));
    }
    char mask[4];
    for (int i = 0; i < 4; ++i) mask[i] = static_cast<char>(rand() & 0xFF);
    frame.append(mask, 4);
    size_t old = frame.size();
    frame.resize(old + len);
    for (size_t i = 0; i < len; ++i) frame[old + i] = static_cast<char>(text[i] ^ mask[i % 4]);
    return sendAll(s, frame.data(), static_cast<int>(frame.size()));
}

// 读一条完整消息（自动拼接分片，忽略 ping/pong）
bool wsReadMessage(SOCKET s, std::string& out) {
    out.clear();
    bool started = false;
    while (true) {
        unsigned char hdr[2];
        if (!recvAll(s, reinterpret_cast<char*>(hdr), 2)) return false;
        bool fin = (hdr[0] & 0x80) != 0;
        int opcode = hdr[0] & 0x0F;
        bool masked = (hdr[1] & 0x80) != 0;
        uint64_t len = hdr[1] & 0x7F;
        if (len == 126) {
            unsigned char b[2];
            if (!recvAll(s, reinterpret_cast<char*>(b), 2)) return false;
            len = (static_cast<uint64_t>(b[0]) << 8) | b[1];
        } else if (len == 127) {
            unsigned char b[8];
            if (!recvAll(s, reinterpret_cast<char*>(b), 8)) return false;
            len = 0;
            for (int i = 0; i < 8; ++i) len = (len << 8) | b[i];
        }
        if (len > (8u << 20)) return false;
        unsigned char mask[4] = {0, 0, 0, 0};
        if (masked && !recvAll(s, reinterpret_cast<char*>(mask), 4)) return false;
        std::string payload;
        payload.resize(static_cast<size_t>(len));
        if (len && !recvAll(s, &payload[0], static_cast<int>(len))) return false;
        if (masked) {
            for (size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<char>(payload[i] ^ mask[i % 4]);
        }
        if (opcode == 0x8) return false;             // close
        if (opcode == 0x9 || opcode == 0xA) continue; // ping/pong
        out += payload;
        if (fin) return true;
        started = true;
        (void)started;
    }
}

// ---------------- CDP ----------------

struct Cdp {
    SOCKET sock = INVALID_SOCKET;
    int nextId = 0;

    bool call(const std::string& method, const json& params, json& outResult, std::string* outErr) {
        json req = {{"id", ++nextId}, {"method", method}, {"params", params}};
        if (!wsSendText(sock, req.dump())) {
            if (outErr) *outErr = "CDP 发送失败";
            return false;
        }
        for (int guard = 0; guard < 400; ++guard) {
            std::string msg;
            if (!wsReadMessage(sock, msg)) {
                if (outErr) *outErr = "CDP 连接中断";
                return false;
            }
            json j = json::parse(msg, nullptr, false);
            if (j.is_discarded() || !j.is_object()) continue;
            if (!j.contains("id") || j["id"].get<int>() != nextId) continue;   // 事件或旧响应
            if (j.contains("error")) {
                if (outErr) *outErr = "CDP 错误：" + j["error"].dump();
                return false;
            }
            outResult = j.value("result", json::object());
            return true;
        }
        if (outErr) *outErr = "CDP 响应超时";
        return false;
    }
};

// ---------------- 浏览器进程 ----------------

std::wstring findBrowser() {
    const wchar_t* cands[] = {
        L"C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe",
        L"C:\\Program Files\\Microsoft\\Edge\\Application\\msedge.exe",
        L"C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe",
        L"C:\\Program Files (x86)\\Google\\Chrome\\Application\\chrome.exe",
    };
    for (const wchar_t* p : cands) {
        if (GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES) return p;
    }
    // 注册表兜底
    for (const wchar_t* key : {L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\msedge.exe",
                               L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\chrome.exe"}) {
        HKEY h = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key, 0, KEY_READ, &h) == ERROR_SUCCESS) {
            wchar_t buf[MAX_PATH]{};
            DWORD sz = sizeof(buf) - sizeof(wchar_t), type = 0;
            if (RegQueryValueExW(h, nullptr, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &sz) == ERROR_SUCCESS) {
                RegCloseKey(h);
                if (GetFileAttributesW(buf) != INVALID_FILE_ATTRIBUTES) return buf;
            } else {
                RegCloseKey(h);
            }
        }
    }
    return std::wstring();
}

int freePort() {
    SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return 0;
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    int port = 0;
    if (::bind(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0) {
        int len = sizeof(a);
        if (::getsockname(s, reinterpret_cast<sockaddr*>(&a), &len) == 0) port = ntohs(a.sin_port);
    }
    ::closesocket(s);
    return port;
}

void removeTree(const std::wstring& dir) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            std::wstring p = dir + L"\\" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) removeTree(p);
            else DeleteFileW(p.c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());
}

// 连接 127.0.0.1:port，返回 socket
SOCKET connectLocal(int port) {
    SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return INVALID_SOCKET;
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons(static_cast<u_short>(port));
    if (::connect(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) {
        ::closesocket(s);
        return INVALID_SOCKET;
    }
    DWORD tv = 20000;
    ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
    ::setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
    return s;
}

// 等 /json/list 就绪，取页面调试地址
bool waitPageWs(int port, std::string& outPath, int timeoutMs) {
    DWORD start = GetTickCount();
    while (GetTickCount() - start < static_cast<DWORD>(timeoutMs)) {
        HttpResult r;
        std::string err;
        httpRequest(L"GET", "http://127.0.0.1:" + std::to_string(port) + "/json/list",
                    std::string(), std::string(), std::string(), std::string(), r, &err);
        if (r.status == 200) {
            json j = json::parse(r.body, nullptr, false);
            if (!j.is_discarded() && j.is_array()) {
                std::string fallback;
                for (const auto& t : j) {
                    if (!t.is_object()) continue;
                    std::string type = t.value("type", std::string());
                    std::string url = t.value("url", std::string());
                    std::string ws = t.value("webSocketDebuggerUrl", std::string());
                    if (type != "page" || ws.empty()) continue;
                    // 跳过 Edge 自带的内部页面和扩展页，优先用 about:blank 那个标签
                    if (url.rfind("devtools", 0) == 0) continue;
                    if (url.rfind("edge://", 0) == 0 || url.rfind("chrome://", 0) == 0) continue;
                    if (url.rfind("chrome-extension://", 0) == 0) continue;
                    size_t p = ws.find("/devtools/");
                    if (p == std::string::npos) continue;
                    if (url == "about:blank" || url.empty()) {
                        outPath = ws.substr(p);
                        return true;
                    }
                    if (fallback.empty()) fallback = ws.substr(p);
                }
                if (!fallback.empty()) {
                    outPath = fallback;
                    return true;
                }
            }
        }
        Sleep(200);
    }
    return false;
}

}  // namespace

bool browserFetchQqCookies(const std::string& sigUrl,
                           const std::string& initialCookie,
                           std::string& outCookie,
                           std::string& outErr) {
    outCookie.clear();
    if (sigUrl.empty()) { outErr = "缺少登录地址"; return false; }

    std::wstring exe = findBrowser();
    if (exe.empty()) { outErr = "未找到 Edge 或 Chrome，无法完成 QQ 授权"; return false; }

    WSADATA wsa{};
    bool wsaOwned = (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);

    int port = freePort();
    if (port == 0) { if (wsaOwned) WSACleanup(); outErr = "无法分配本地端口"; return false; }

    wchar_t tmp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmp);
    std::wstring profile = std::wstring(tmp) + L"nrmod_qq_" + std::to_wstring(GetCurrentProcessId()) +
                           L"_" + std::to_wstring(GetTickCount64());

    std::wstring cmd = L"\"" + exe + L"\" --headless=new --disable-gpu --no-first-run"
                       L" --no-default-browser-check --disable-extensions --disable-sync"
                       L" --remote-allow-origins=* --remote-debugging-port=" + std::to_wstring(port) +
                       L" --user-data-dir=\"" + profile + L"\" about:blank";

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');

    bool ok = false;
    std::string err;
    if (!CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        err = "启动浏览器失败 (err=" + std::to_string(GetLastError()) + ")";
    } else {
        std::string wsPath;
        if (!waitPageWs(port, wsPath, 15000)) {
            err = "浏览器调试端口未就绪";
        } else {
            SOCKET s = connectLocal(port);
            if (s == INVALID_SOCKET) {
                err = "连接浏览器调试端口失败";
            } else {
                if (!wsHandshake(s, "127.0.0.1", port, wsPath)) {
                    err = "与浏览器建立调试通道失败";
                } else {
                    Cdp cdp;
                    cdp.sock = s;
                    json res;
                    std::string cdpErr;
                    bool step = cdp.call("Page.enable", json::object(), res, &cdpErr);
                    if (step) step = cdp.call("Network.enable", json::object(), res, &cdpErr);

                    // 1) 打开 check_sig：浏览器会完成登录并种下完整 cookie
                    if (step) {
                        step = cdp.call("Page.navigate", {{"url", sigUrl}}, res, &cdpErr);
                        if (step) Sleep(2500);
                    }

                    // 2) 在页面里提交 authorize 表单（POST 才被接受）
                    if (step) {
                        const char* js =
                            "(function(){"
                            "var f=document.createElement('form');"
                            "f.method='POST';"
                            "f.action='https://graph.qq.com/oauth2.0/authorize';"
                            "var d={response_type:'code',client_id:'100497308',"
                            "redirect_uri:'https://y.qq.com/portal/wx_redirect.html?login_type=1&surl=https://y.qq.com/',"
                            "state:'state',switch:'',from_ptlogin:'1',src:'1',update_auth:'1',"
                            "openapi:'1010_1030',scope:'get_user_info,get_app_friends',g_tk:'5381'};"
                            "for(var k in d){var i=document.createElement('input');i.type='hidden';"
                            "i.name=k;i.value=d[k];f.appendChild(i);}"
                            "document.body.appendChild(f);f.submit();return 'posted';})()";
                        step = cdp.call("Runtime.evaluate", {{"expression", js}, {"returnByValue", true}}, res, &cdpErr);
                        if (step) Sleep(3000);
                    }

                    // 3) 取回 cookie
                    if (step) {
                        step = cdp.call("Network.getAllCookies", json::object(), res, &cdpErr);
                        if (step) {
                            std::string ck;
                            if (res.contains("cookies") && res["cookies"].is_array()) {
                                for (const auto& c : res["cookies"]) {
                                    if (!c.is_object()) continue;
                                    std::string name = c.value("name", std::string());
                                    std::string val = c.value("value", std::string());
                                    std::string dom = c.value("domain", std::string());
                                    if (name.empty() || val.empty()) continue;
                                    if (dom.find("qq.com") == std::string::npos) continue;
                                    if (!ck.empty()) ck += "; ";
                                    ck += name + "=" + val;
                                }
                            }
                            if (ck.find("qm_keyst") == std::string::npos &&
                                ck.find("qqmusic_key") == std::string::npos) {
                                err = "浏览器未取到 QQ 音乐登录凭证（qm_keyst）";
                            } else {
                                outCookie = ck;
                                ok = true;
                            }
                        } else {
                            err = cdpErr;
                        }
                    } else if (err.empty()) {
                        err = cdpErr;
                    }
                }
                ::closesocket(s);
            }
        }
        TerminateProcess(pi.hProcess, 0);
        WaitForSingleObject(pi.hProcess, 3000);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }

    // 浏览器进程退出后再清 profile，避免文件占用残留
    for (int i = 0; i < 5; ++i) {
        removeTree(profile);
        if (GetFileAttributesW(profile.c_str()) == INVALID_FILE_ATTRIBUTES) break;
        Sleep(200);
    }

    if (wsaOwned) WSACleanup();
    if (!ok) outErr = err.empty() ? "QQ 授权未完成" : err;
    return ok;
}

}  // namespace radio
