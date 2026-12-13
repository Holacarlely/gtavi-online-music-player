#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifndef WINVER
#define WINVER 0x0A00
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <winhttp.h>

#include <cstdio>
#include <map>
#include <vector>

#include "http_client.h"
#include "netease_api.h"   // utf8FromWide / wideFromUtf8

namespace radio {
namespace {

const wchar_t* kUserAgent =
    L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
    L"Chrome/131.0.0.0 Safari/537.36";

std::wstring sessionKey(int variant, const wchar_t* ua) {
    std::wstring k = std::to_wstring(variant);
    k += L'|';
    k += ua ? ua : L"";
    return k;
}

std::wstring connKey(int variant, const wchar_t* ua, const std::wstring& host, unsigned short port) {
    std::wstring k = sessionKey(variant, ua);
    k += L'|';
    k += host;
    k += L'|';
    k += std::to_wstring(static_cast<unsigned long>(port));
    return k;
}

struct WinHttpGuard {
    HINTERNET h = nullptr;
    WinHttpGuard() = default;
    explicit WinHttpGuard(HINTERNET v) : h(v) {}
    ~WinHttpGuard() { if (h) WinHttpCloseHandle(h); }
    WinHttpGuard(const WinHttpGuard&) = delete;
    WinHttpGuard& operator=(const WinHttpGuard&) = delete;
    operator HINTERNET() const { return h; }
};

// 部分机器的系统时间偏差较大，证书日期校验会失败，这里在失败时放宽一次
bool sendWithFallback(HINTERNET hReq, const std::wstring& headers, const void* body, DWORD bodyLen) {
    SetLastError(0);
    BOOL ok = WinHttpSendRequest(hReq, headers.c_str(), static_cast<DWORD>(headers.size()),
                                 const_cast<void*>(body), bodyLen, bodyLen, 0);
    if (!ok) {
        DWORD err = GetLastError();
        if (err == ERROR_WINHTTP_SECURE_FAILURE || err == ERROR_WINHTTP_CANNOT_CONNECT ||
            err == 12037 || err == 12038 || err == 12045) {
            DWORD secFlags = SECURITY_FLAG_IGNORE_CERT_DATE_INVALID | SECURITY_FLAG_IGNORE_UNKNOWN_CA |
                             SECURITY_FLAG_IGNORE_CERT_CN_INVALID;
            WinHttpSetOption(hReq, WINHTTP_OPTION_SECURITY_FLAGS, &secFlags, sizeof(secFlags));
            SetLastError(0);
            ok = WinHttpSendRequest(hReq, headers.c_str(), static_cast<DWORD>(headers.size()),
                                    const_cast<void*>(body), bodyLen, bodyLen, 0);
        }
    }
    return ok != FALSE;
}

void collectSetCookies(HINTERNET hReq, std::vector<std::string>& out) {
    DWORD idx = 0;
    while (true) {
        DWORD len = 0;
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_SET_COOKIE, WINHTTP_HEADER_NAME_BY_INDEX,
                            nullptr, &len, &idx);
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || len == 0) break;
        std::wstring wbuf(len / sizeof(wchar_t), L'\0');
        if (!WinHttpQueryHeaders(hReq, WINHTTP_QUERY_SET_COOKIE, WINHTTP_HEADER_NAME_BY_INDEX,
                                 &wbuf[0], &len, &idx)) break;
        while (!wbuf.empty() && wbuf.back() == L'\0') wbuf.pop_back();
        if (!wbuf.empty()) out.push_back(utf8FromWide(wbuf));
    }
}

bool queryHeaderString(HINTERNET hReq, DWORD which, std::string& out) {
    DWORD len = 0;
    WinHttpQueryHeaders(hReq, which, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &len, nullptr);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || len == 0) return false;
    std::wstring wbuf(len / sizeof(wchar_t) + 1, L'\0');
    if (!WinHttpQueryHeaders(hReq, which, WINHTTP_HEADER_NAME_BY_INDEX, &wbuf[0], &len, nullptr)) return false;
    while (!wbuf.empty() && wbuf.back() == L'\0') wbuf.pop_back();
    out = utf8FromWide(wbuf);
    return !out.empty();
}

bool crack(const std::string& url, std::wstring& host, std::wstring& pathAndQuery, unsigned short& port, bool& https) {
    std::wstring wurl = wideFromUtf8(url);
    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hbuf[256]{};
    wchar_t pbuf[4096]{};
    wchar_t ebuf[4096]{};
    uc.lpszHostName = hbuf;   uc.dwHostNameLength = 256;
    uc.lpszUrlPath = pbuf;    uc.dwUrlPathLength = 4096;
    uc.lpszExtraInfo = ebuf;  uc.dwExtraInfoLength = 4096;
    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) return false;
    host = hbuf;
    pathAndQuery = std::wstring(pbuf) + std::wstring(ebuf);
    if (pathAndQuery.empty()) pathAndQuery = L"/";
    port = uc.nPort;
    https = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    return true;
}

}  // namespace

// ==================== 连接池 ====================

struct HttpPool::Impl {
    // session：WinHttpOpen 的结果，按 (直连/代理, UA) 复用
    std::map<std::wstring, HINTERNET> sessions;
    // connect：WinHttpConnect 的结果，按 (直连/代理, UA, host, port) 复用
    std::map<std::wstring, HINTERNET> conns;

    HINTERNET session(int variant, const wchar_t* ua) {
        const std::wstring k = sessionKey(variant, ua);
        auto it = sessions.find(k);
        if (it != sessions.end()) return it->second;
        DWORD accessType = (variant == 0) ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;
        HINTERNET h = WinHttpOpen(ua, accessType, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!h) return nullptr;
        WinHttpSetTimeouts(h, 6000, 6000, 12000, 15000);
        sessions[k] = h;
        return h;
    }

    HINTERNET connect(int variant, const wchar_t* ua, const std::wstring& host, unsigned short port) {
        HINTERNET s = session(variant, ua);
        if (!s) return nullptr;
        const std::wstring k = connKey(variant, ua, host, port);
        auto it = conns.find(k);
        if (it != conns.end()) return it->second;
        HINTERNET c = WinHttpConnect(s, host.c_str(), port, 0);
        if (!c) return nullptr;
        conns[k] = c;
        return c;
    }

    void dropConnect(int variant, const wchar_t* ua, const std::wstring& host, unsigned short port) {
        const std::wstring k = connKey(variant, ua, host, port);
        auto it = conns.find(k);
        if (it == conns.end()) return;
        if (it->second) WinHttpCloseHandle(it->second);
        conns.erase(it);
    }

    void closeAll() {
        for (auto& kv : conns) if (kv.second) WinHttpCloseHandle(kv.second);
        conns.clear();
        for (auto& kv : sessions) if (kv.second) WinHttpCloseHandle(kv.second);
        sessions.clear();
    }
};

HttpPool::HttpPool() : impl_(new Impl()) {}
HttpPool::~HttpPool() = default;

HttpPool& HttpPool::instance() {
    // 故意不 delete：这些句柄要用到进程结束，进程退出时由系统统一回收。
    // 也避免在 .asi 卸载后还去执行 TLS 析构（那会跳进已卸载的代码里）。
    thread_local HttpPool* inst = new HttpPool();
    return *inst;
}

void* HttpPool::session(int variant, const wchar_t* userAgent) {
    return impl_->session(variant, userAgent ? userAgent : kUserAgent);
}

void* HttpPool::connect(int variant, const wchar_t* userAgent, const std::wstring& host, unsigned short port) {
    return impl_->connect(variant, userAgent ? userAgent : kUserAgent, host, port);
}

void HttpPool::dropConnect(int variant, const wchar_t* userAgent, const std::wstring& host, unsigned short port) {
    impl_->dropConnect(variant, userAgent ? userAgent : kUserAgent, host, port);
}

void HttpPool::closeAll() {
    impl_->closeAll();
}

// ==================== 请求 ====================

bool httpRequest(const std::wstring& method,
                 const std::string& url,
                 const std::string& body,
                 const std::string& contentType,
                 const std::string& cookie,
                 const std::string& referer,
                 HttpResult& out,
                 std::string* outErr) {
    out = HttpResult{};
    std::wstring host, pathAndQuery;
    unsigned short port = 0;
    bool https = false;
    if (!crack(url, host, pathAndQuery, port, https)) {
        if (outErr) *outErr = "URL 解析失败";
        out.status = -1;
        return false;
    }

    auto& pool = HttpPool::instance();

    // 外层：直连 → 系统代理
    // 内层：连接失效（服务端关掉了空闲连接）时丢掉缓存连接重建一次
    for (int attempt = 0; attempt < 2; ++attempt) {
        for (int inner = 0; inner < 2; ++inner) {
            HINTERNET conn = static_cast<HINTERNET>(
                pool.connect(attempt, kUserAgent, host, port));
            if (!conn) break;

            bool failed = false;
            {
                DWORD flags = https ? WINHTTP_FLAG_SECURE : 0;
                // 不传 lpszReferrer，Referer 统一由下面手动拼的请求头给出，避免重复头导致发送被拒
                WinHttpGuard hReq(WinHttpOpenRequest(conn, method.c_str(), pathAndQuery.c_str(), nullptr,
                                                     WINHTTP_NO_REFERER,
                                                     WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
                if (!hReq) {
                    failed = true;
                } else {
                    DWORD disableCookies = WINHTTP_DISABLE_COOKIES;
                    WinHttpSetOption(hReq, WINHTTP_OPTION_DISABLE_FEATURE, &disableCookies, sizeof(disableCookies));

                    std::wstring hdrs;
                    if (!contentType.empty()) hdrs += L"Content-Type: " + wideFromUtf8(contentType) + L"\r\n";
                    if (!referer.empty())     hdrs += L"Referer: " + wideFromUtf8(referer) + L"\r\n";
                    if (!cookie.empty())      hdrs += L"Cookie: " + wideFromUtf8(cookie) + L"\r\n";
                    hdrs += L"Accept: */*\r\n";

                    const void* bodyPtr = body.empty() ? nullptr : body.data();
                    DWORD bodyLen = body.empty() ? 0 : static_cast<DWORD>(body.size());

                    if (!sendWithFallback(hReq, hdrs, bodyPtr, bodyLen)) {
                        if (outErr) *outErr = "网络请求发送失败 (err=" + std::to_string(GetLastError()) +
                                              ", hdr=" + std::to_string(hdrs.size()) +
                                              ", url=" + url.substr(0, 80) + ")";
                        failed = true;
                    } else if (!WinHttpReceiveResponse(hReq, nullptr)) {
                        if (outErr) *outErr = "接收响应失败 (err=" + std::to_string(GetLastError()) + ")";
                        failed = true;
                    } else {
                        DWORD status = 0, sz = sizeof(status);
                        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sz, nullptr);
                        out.status = static_cast<int>(status);

                        collectSetCookies(hReq, out.setCookies);
                        queryHeaderString(hReq, WINHTTP_QUERY_LOCATION, out.location);

                        DWORD avail = 0;
                        while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
                            size_t old = out.body.size();
                            out.body.resize(old + avail);
                            DWORD read = 0;
                            if (!WinHttpReadData(hReq, &out.body[old], avail, &read)) { out.body.resize(old); break; }
                            out.body.resize(old + read);
                            if (out.body.size() > (8u << 20)) break;   // 接口响应不该这么大，防跑飞
                        }
                    }
                }
            }   // 请求句柄先关掉，之后再动连接句柄才安全

            if (!failed) return true;

            // 网络层失败：缓存的连接多半已经被服务端关掉了，丢掉重建
            pool.dropConnect(attempt, kUserAgent, host, port);
            out.body.clear();
            out.setCookies.clear();
            out.status = 0;
        }
    }
    if (out.status == 0) out.status = -1;
    return false;
}

bool httpDownload(const std::string& url,
                  const std::wstring& destPath,
                  size_t maxBytes,
                  const std::wstring& referer) {
    if (url.empty()) return false;

    std::wstring host, pathAndQuery;
    unsigned short port = 0;
    bool https = false;
    if (!crack(url, host, pathAndQuery, port, https)) return false;

    std::wstring partPath = destPath + L".part";
    auto& pool = HttpPool::instance();

    for (int attempt = 0; attempt < 2; ++attempt) {
        for (int inner = 0; inner < 2; ++inner) {
            HINTERNET conn = static_cast<HINTERNET>(
                pool.connect(attempt, kUserAgent, host, port));
            if (!conn) break;

            bool failed = false;
            {
                DWORD flags = https ? WINHTTP_FLAG_SECURE : 0;
                WinHttpGuard hReq(WinHttpOpenRequest(conn, L"GET", pathAndQuery.c_str(), nullptr,
                                                     https ? L"https://y.qq.com/" : nullptr,
                                                     WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
                if (!hReq) {
                    failed = true;
                } else {
                    DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
                    WinHttpSetOption(hReq, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));

                    std::wstring hdrs = L"Referer: " + referer + L"\r\nAccept: */*\r\n";
                    if (!sendWithFallback(hReq, hdrs, nullptr, 0)) {
                        failed = true;
                    } else if (!WinHttpReceiveResponse(hReq, nullptr)) {
                        failed = true;
                    } else {
                        DWORD status = 0, ssz = sizeof(status);
                        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &ssz, nullptr);
                        if (status < 200 || status >= 300) {
                            failed = true;
                        } else {
                            HANDLE hf = CreateFileW(partPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                                    CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                            if (hf == INVALID_HANDLE_VALUE) return false;

                            std::vector<uint8_t> buf(65536);
                            size_t total = 0;
                            bool ok = true;
                            while (true) {
                                DWORD avail = 0;
                                if (!WinHttpQueryDataAvailable(hReq, &avail) || avail == 0) break;
                                DWORD toRead = avail > buf.size() ? static_cast<DWORD>(buf.size()) : avail;
                                DWORD got = 0;
                                if (!WinHttpReadData(hReq, buf.data(), toRead, &got) || got == 0) break;
                                if (total + got > maxBytes) { ok = false; break; }
                                DWORD wrote = 0;
                                if (!WriteFile(hf, buf.data(), got, &wrote, nullptr) || wrote != got) { ok = false; break; }
                                total += wrote;
                            }
                            CloseHandle(hf);

                            if (ok && total >= 1024) {
                                DeleteFileW(destPath.c_str());
                                if (MoveFileW(partPath.c_str(), destPath.c_str())) return true;
                            }
                            DeleteFileW(partPath.c_str());
                            // 下载体失败也算网络层失败，重建连接再试一次
                            failed = true;
                        }
                    }
                }
            }   // 请求句柄先关掉

            if (!failed) return false;

            // 缓存的连接多半已经被服务端关掉了，丢掉重建再试一次
            pool.dropConnect(attempt, kUserAgent, host, port);
        }
    }
    return false;
}

}  // namespace radio
