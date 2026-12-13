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

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "nlohmann/json.hpp"
#include "netease_api.h"
#include "qrcodegen.hpp"
#include "radio_engine.h"
#include "web_server.h"
#include "web_ui.h"

using json = nlohmann::json;
using qrcodegen::QrCode;

namespace radio {

namespace {

struct ServerState {
    std::atomic<bool> running{false};
    std::atomic<int>  boundPort{0};
    SOCKET            listenSock = INVALID_SOCKET;
    bool              wsaInited = false;

    // —— 客户端线程池 ——
    // 以前每个连接丢一个 detach 线程：线程数不受控，退出时线程可能还停在 DLL 代码里，
    // .asi 一卸载就可能崩。现在改成固定数量的 worker + 等待队列，退出时统一收拢。
    static constexpr int kWorkers = 8;

    std::mutex               mu;
    std::condition_variable  cv;
    std::deque<SOCKET>       pending;    // 等待处理的连接
    std::vector<SOCKET>      active;     // 正在处理中的连接（停服时用来打断 recv）
    bool                     stopWorkers = false;
    std::atomic<int>         liveThreads{0};   // accept 线程 + worker 线程的存活计数
};

ServerState& WS() {
    // 故意泄漏：进程退出时静态析构会和还在跑的 worker 线程打架，
    // 让操作系统回收即可，也避免 DllMain 里出现 std::terminate。
    static ServerState* s = new ServerState();
    return *s;
}

std::string urlDecode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            char hex[3] = {s[i + 1], s[i + 2], 0};
            out.push_back(static_cast<char>(strtol(hex, nullptr, 16)));
            i += 2;
        } else if (s[i] == '+') {
            out.push_back(' ');
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::string queryParam(const std::string& query, const std::string& key) {
    size_t pos = 0;
    while (pos < query.size()) {
        size_t amp = query.find('&', pos);
        if (amp == std::string::npos) amp = query.size();
        size_t eq = query.find('=', pos);
        if (eq != std::string::npos && eq < amp) {
            if (query.substr(pos, eq - pos) == key) {
                return urlDecode(query.substr(eq + 1, amp - eq - 1));
            }
        }
        pos = amp + 1;
    }
    return {};
}

std::string buildQrSvg(const std::string& text) {
    const QrCode qr = QrCode::encodeText(text.c_str(), QrCode::Ecc::MEDIUM);
    const int border = 2;
    const int sz = qr.getSize() + border * 2;
    std::ostringstream sb;
    sb << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
       << "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 " << sz << " " << sz
       << "\" shape-rendering=\"crispEdges\">\n"
       << "<rect width=\"100%\" height=\"100%\" fill=\"#ffffff\"/>\n"
       << "<path d=\"";
    for (int y = 0; y < qr.getSize(); ++y) {
        for (int x = 0; x < qr.getSize(); ++x) {
            if (qr.getModule(x, y)) {
                sb << "M" << (x + border) << "," << (y + border) << "h1v1h-1z";
            }
        }
    }
    sb << "\" fill=\"#000000\"/>\n</svg>\n";
    return sb.str();
}

void sendResponse(SOCKET sock, int code, const char* statusText, const char* contentType, const std::string& body) {
    std::ostringstream hdr;
    hdr << "HTTP/1.1 " << code << " " << statusText << "\r\n"
        << "Content-Type: " << contentType << "\r\n"
        << "Content-Length: " << body.size() << "\r\n"
        << "Cache-Control: no-store\r\n"
        << "Connection: close\r\n\r\n";
    std::string h = hdr.str();
    send(sock, h.data(), static_cast<int>(h.size()), 0);
    size_t sent = 0;
    while (sent < body.size()) {
        int n = send(sock, body.data() + sent, static_cast<int>(std::min<size_t>(body.size() - sent, 65536)), 0);
        if (n <= 0) break;
        sent += static_cast<size_t>(n);
    }
}

json trackToJson(const Track& t) {
    return json{
        {"id", t.id},
        {"sid", t.sid},
        {"title", t.title},
        {"artist", t.artist},
        {"album", t.album},
        {"coverUrl", t.coverUrl},
        {"durationMs", t.durationMs},
    };
}

}  // namespace

WebServer& WebServer::instance() {
    static WebServer inst;
    return inst;
}

int WebServer::start(int preferredPort) {
    auto& ws = WS();
    if (ws.running.load()) return ws.boundPort.load();

    WSADATA wd{};
    if (WSAStartup(MAKEWORD(2, 2), &wd) != 0) return 0;
    ws.wsaInited = true;

    SOCKET s = INVALID_SOCKET;
    int chosenPort = 0;
    for (int p = preferredPort; p < preferredPort + 10; ++p) {
        s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET) break;
        BOOL reuse = TRUE;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // 127.0.0.1 only for security
        addr.sin_port = htons(static_cast<u_short>(p));
        if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0 && listen(s, 16) == 0) {
            chosenPort = p;
            break;
        }
        closesocket(s);
        s = INVALID_SOCKET;
    }

    if (s == INVALID_SOCKET || chosenPort == 0) {
        WSACleanup();
        ws.wsaInited = false;
        return 0;
    }

    ws.listenSock = s;
    ws.boundPort.store(chosenPort);
    ws.running.store(true);
    ws.stopWorkers = false;
    RadioEngine::instance().setActiveWebPort(chosenPort);
    RadioEngine::instance().log("Web console started at http://127.0.0.1:" + std::to_string(chosenPort));

    // worker 线程：固定 8 个，谁空谁接手连接
    for (int i = 0; i < ServerState::kWorkers; ++i) {
        ws.liveThreads.fetch_add(1);
        std::thread([this]() { this->workerLoop(); }).detach();
    }
    // accept 线程
    ws.liveThreads.fetch_add(1);
    std::thread([this]() { this->acceptLoop(); }).detach();
    return chosenPort;
}

void WebServer::stop() {
    auto& ws = WS();
    if (!ws.running.exchange(false)) return;

    // 1) 让 worker 收工，并把正在 recv 的连接打断（shutdown 不会真的关掉句柄）
    {
        std::lock_guard<std::mutex> lk(ws.mu);
        ws.stopWorkers = true;
        for (SOCKET c : ws.pending) closesocket(c);
        ws.pending.clear();
        for (SOCKET c : ws.active) shutdown(c, SD_BOTH);
    }
    ws.cv.notify_all();

    // 2) 等线程自己退出来。stop() 会在 DllMain 里被调用，join 有死锁风险，
    //    这里只做有上限的等待，超时也只能像以前那样放它走。
    for (int i = 0; i < 200 && ws.liveThreads.load() > 0; ++i) Sleep(10);

    // 3) 线程都退了再收监听套接字和 WSA
    if (ws.listenSock != INVALID_SOCKET) {
        closesocket(ws.listenSock);
        ws.listenSock = INVALID_SOCKET;
    }
    if (ws.wsaInited) {
        WSACleanup();
        ws.wsaInited = false;
    }
    ws.boundPort.store(0);
}

void WebServer::releasePort() {
    auto& ws = WS();
    // 只关监听套接字。accept 线程用的是带 200ms 超时的 select，下一轮就会自己退出。
    // 正在处理的连接全部打断，worker 随后自行收工。
    // 这里刻意不调 WSACleanup、不等线程：调用方是旧副本的 worker 线程，
    // 而新副本马上要用同一份 Winsock 重新绑定端口，把它清掉只会互相拆台。
    ws.running.store(false);
    {
        std::lock_guard<std::mutex> lk(ws.mu);
        ws.stopWorkers = true;
        for (SOCKET c : ws.pending) closesocket(c);
        ws.pending.clear();
        for (SOCKET c : ws.active) shutdown(c, SD_BOTH);
        if (ws.listenSock != INVALID_SOCKET) {
            closesocket(ws.listenSock);
            ws.listenSock = INVALID_SOCKET;
        }
    }
    ws.cv.notify_all();
    ws.boundPort.store(0);
}

int WebServer::port() const {
    return WS().boundPort.load();
}

void WebServer::acceptLoop() {
    auto& ws = WS();
    while (ws.running.load()) {
        // 用带超时的 select 等连接，这样 stop() 一置位就能立刻收工，
        // 不用依赖「关掉监听套接字把 accept 唤醒」这种不确定的行为。
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(ws.listenSock, &rfds);
        timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 200000;
        if (select(0, &rfds, nullptr, nullptr, &tv) <= 0) continue;

        sockaddr_in cli{};
        int cliLen = sizeof(cli);
        SOCKET c = accept(ws.listenSock, reinterpret_cast<sockaddr*>(&cli), &cliLen);
        if (c == INVALID_SOCKET) {
            Sleep(20);
            continue;
        }
        {
            std::lock_guard<std::mutex> lk(ws.mu);
            if (ws.stopWorkers) { closesocket(c); break; }
            ws.pending.push_back(c);
        }
        ws.cv.notify_one();
    }
    ws.liveThreads.fetch_sub(1);
}

void WebServer::workerLoop() {
    auto& ws = WS();
    for (;;) {
        SOCKET c = INVALID_SOCKET;
        {
            std::unique_lock<std::mutex> lk(ws.mu);
            ws.cv.wait(lk, [&ws]() { return ws.stopWorkers || !ws.pending.empty(); });
            if (ws.pending.empty()) {
                if (ws.stopWorkers) break;
                continue;
            }
            c = ws.pending.front();
            ws.pending.pop_front();
            ws.active.push_back(c);
        }
        if (c == INVALID_SOCKET) continue;

        this->handleClient(static_cast<uintptr_t>(c));

        std::lock_guard<std::mutex> lk(ws.mu);
        for (size_t i = 0; i < ws.active.size(); ++i) {
            if (ws.active[i] == c) { ws.active.erase(ws.active.begin() + static_cast<long>(i)); break; }
        }
        // 从 active 里摘掉之后再关，停服时的 shutdown 就不会打到已关闭的句柄上
        closesocket(c);
    }
    ws.liveThreads.fetch_sub(1);
}

void WebServer::handleClient(uintptr_t rawSock) {
    SOCKET sock = static_cast<SOCKET>(rawSock);
    DWORD timeoutMs = 4000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));

    std::string req;
    char buf[4096];
    size_t headerEnd = std::string::npos;
    size_t contentLen = 0;

    while (req.size() < 262144) {
        int n = recv(sock, buf, sizeof(buf), 0);
        if (n <= 0) break;
        req.append(buf, static_cast<size_t>(n));
        if (headerEnd == std::string::npos) {
            headerEnd = req.find("\r\n\r\n");
            if (headerEnd != std::string::npos) {
                std::string hdrs = req.substr(0, headerEnd);
                std::string lowerH = hdrs;
                for (auto& ch : lowerH) ch = static_cast<char>(tolower(static_cast<unsigned char>(ch)));
                size_t cl = lowerH.find("content-length:");
                if (cl != std::string::npos) {
                    contentLen = static_cast<size_t>(strtoul(lowerH.c_str() + cl + 15, nullptr, 10));
                }
            }
        }
        if (headerEnd != std::string::npos && req.size() >= headerEnd + 4 + contentLen) break;
    }

    if (headerEnd == std::string::npos) {
        // 套接字由 worker 线程统一关闭，这里不关，免得和停服时的 shutdown 抢同一个句柄
        return;
    }

    size_t firstLineEnd = req.find("\r\n");
    std::string firstLine = req.substr(0, firstLineEnd);
    std::istringstream fls(firstLine);
    std::string method, target;
    fls >> method >> target;
    std::string path = target, query;
    size_t qpos = target.find('?');
    if (qpos != std::string::npos) {
        path = target.substr(0, qpos);
        query = target.substr(qpos + 1);
    }
    std::string body = req.substr(headerEnd + 4, contentLen);

    auto& eng = RadioEngine::instance();

    if (method == "GET" && (path == "/" || path == "/index.html")) {
        sendResponse(sock, 200, "OK", "text/html; charset=utf-8", kWebUiHtml);
    } else if (method == "GET" && path == "/api/qr/svg") {
        std::string text = queryParam(query, "text");
        if (text.empty()) {
            sendResponse(sock, 400, "Bad Request", "text/plain", "missing text");
        } else {
            sendResponse(sock, 200, "OK", "image/svg+xml; charset=utf-8", buildQrSvg(text));
        }
    } else if (method == "GET" && path == "/api/qr/create") {
        std::string key, url, err;
        bool ok = eng.qrCreate(key, url, err);
        // image=true 表示二维码由服务端直接给图（QQ），前端改用 /api/qr/png
        json j = {{"ok", ok}, {"key", key}, {"url", url}, {"image", eng.qrUsesImage()}, {"error", err}};
        sendResponse(sock, 200, "OK", "application/json; charset=utf-8", j.dump());
    } else if (method == "GET" && path == "/api/qr/png") {
        std::string key = queryParam(query, "key");
        std::string png, err;
        if (!eng.qrImage(key, png, err)) {
            sendResponse(sock, 503, "Service Unavailable", "text/plain; charset=utf-8",
                         err.empty() ? "二维码不可用" : err);
        } else {
            sendResponse(sock, 200, "OK", "image/png", png);
        }
    } else if (method == "POST" && path == "/api/provider") {
        try {
            auto jb = json::parse(body);
            int p = jb.value("provider", 0);
            eng.setProvider(p);
            sendResponse(sock, 200, "OK", "application/json; charset=utf-8", R"({"ok":true})");
        } catch (...) {
            sendResponse(sock, 400, "Bad Request", "application/json; charset=utf-8", R"({"ok":false})");
        }
    } else if (method == "GET" && path == "/api/qr/check") {
        std::string key = queryParam(query, "key");
        QrCheckResult r = eng.qrCheck(key);
        json j = {{"code", r.code}, {"message", r.message}, {"nickname", r.nickname}, {"avatarUrl", r.avatarUrl}};
        sendResponse(sock, 200, "OK", "application/json; charset=utf-8", j.dump());
    } else if (method == "POST" && path == "/api/cookie") {
        try {
            auto jb = json::parse(body);
            std::string err;
            bool ok = eng.setRawCookie(jb.value("cookie", std::string()), err);
            sendResponse(sock, 200, "OK", "application/json; charset=utf-8", json{{"ok", ok}, {"error", err}}.dump());
        } catch (...) {
            sendResponse(sock, 400, "Bad Request", "application/json; charset=utf-8", R"({"ok":false,"error":"JSON 格式错误"})");
        }
    } else if (method == "POST" && path == "/api/logout") {
        eng.logout();
        sendResponse(sock, 200, "OK", "application/json; charset=utf-8", R"({"ok":true})");
    } else if (method == "GET" && path == "/api/state") {
        Snapshot s = eng.getSnapshot();
        json j = {
            {"version", radio::kVersionTag},
            {"versionTag", radio::kVersionTag},
            {"fork", radio::kForkTag},
            {"forkLabel", radio::kForkLabel},
            {"maintainer", radio::kMaintainer},
            {"provider", s.config.provider},
            {"qrImage", eng.qrUsesImage()},
            {"playing", s.playing},
            {"paused", s.paused},
            {"loading", s.loading},
            {"hasTrack", s.hasTrack},
            {"currentTrack", trackToJson(s.currentTrack)},
            {"currentIndex", s.currentIndex},
            {"queueSize", s.queueSize},
            {"currentPlaylistId", s.currentPlaylistId},
            {"currentPlaylistName", s.currentPlaylistName},
            {"posMs", s.posMs},
            {"durMs", s.durMs},
            {"statusHint", s.statusHint},
            {"inCar", s.inCar},
            {"userPaused", s.userPaused},
            {"hasLyric", s.hasLyric},
            {"lyricLoading", s.lyricLoading},
            {"lyricPrev", s.lyricPrev},
            {"lyricCur", s.lyricCur},
            {"lyricNext", s.lyricNext},
            {"lyricTrCur", s.lyricTrCur},
            {"gameRadioText", s.gameRadioText},
            {"gameRadioIndex", s.gameRadioIndex},
            {"activeWebPort", s.activeWebPort},
            {"account", {
                {"loggedIn", s.account.loggedIn},
                {"uid", s.account.uid},
                {"nickname", s.account.nickname},
                {"avatarUrl", s.account.avatarUrl},
                {"vipType", s.account.vipType},
            }},
            {"config", {
                {"enabled", s.config.enabled},
                {"triggerMode", s.config.triggerMode},
                {"playMode", s.config.playMode},
                {"quality", s.config.quality},
                {"volume", s.config.volume},
                {"pauseOnExit", s.config.pauseOnExit},
                {"padMode", s.config.padMode},
                {"padMenuMod", s.config.padMenuMod},
                {"padMenuKey", s.config.padMenuKey},
                {"cardMode", s.config.cardMode},
                {"cardPos", s.config.cardPos},
                {"cardSize", s.config.cardSize},
                {"lyricMode", s.config.lyricMode},
                {"lyricAlignCard", s.config.lyricAlignCard},
                {"lyricAlignPanel", s.config.lyricAlignPanel},
                {"lyricFontSizeCard", s.config.lyricFontSizeCard},
                {"lyricFontSizePanel", s.config.lyricFontSizePanel},
                {"lyricCardPos", s.config.lyricCardPos},
                {"lyricTranslate", s.config.lyricTranslate},
                {"lyricPos", s.config.lyricPos},
                {"lyricSize", s.config.lyricSize},
                {"hideInCutscene", s.config.hideInCutscene},
                {"hideWhenPaused", s.config.hideWhenPaused},
                {"hkMenuVk", s.config.hkMenuVk}, {"hkMenuMod", s.config.hkMenuMod},
                {"hkPlayVk", s.config.hkPlayVk}, {"hkPlayMod", s.config.hkPlayMod},
                {"hkNextVk", s.config.hkNextVk}, {"hkNextMod", s.config.hkNextMod},
                {"hkPrevVk", s.config.hkPrevVk}, {"hkPrevMod", s.config.hkPrevMod},
            }}
        };
        sendResponse(sock, 200, "OK", "application/json; charset=utf-8", j.dump());
    } else if (method == "GET" && path == "/api/playlists") {
        auto pls = eng.getPlaylists();
        json arr = json::array();
        for (const auto& p : pls) {
            arr.push_back({{"id", p.id}, {"name", p.name}, {"coverUrl", p.coverUrl}, {"trackCount", p.trackCount}, {"isSpecial", p.isSpecial}});
        }
        sendResponse(sock, 200, "OK", "application/json; charset=utf-8", arr.dump());
    } else if (method == "GET" && path == "/api/queue") {
        // 支持分页：?offset=0&limit=100（默认每页 100 首，与网页控制台一致）
        int offset = atoi(queryParam(query, "offset").c_str());
        int limit  = atoi(queryParam(query, "limit").c_str());
        if (offset < 0) offset = 0;
        if (limit <= 0) limit = 100;
        if (limit > 500) limit = 500;

        // 只取这一页需要的曲目：上千首的歌单不用每次请求都整队复制一遍
        std::vector<Track> page;
        int total = 0;
        eng.getQueuePage(offset, limit, page, total);
        if (offset > total) offset = total;

        json arr = json::array();
        for (const auto& t : page) arr.push_back(trackToJson(t));
        auto s = eng.getSnapshot();
        json j = {{"currentIndex", s.currentIndex}, {"total", total},
                  {"offset", offset}, {"limit", limit}, {"tracks", arr}};
        sendResponse(sock, 200, "OK", "application/json; charset=utf-8", j.dump());
    } else if (method == "GET" && path == "/api/cache") {
        uint64_t a = 0, b = 0, t = 0;
        eng.cacheUsage(a, b, t);
        json j = {{"ok", true}, {"artBytes", a}, {"audioBytes", b}, {"totalBytes", t},
                  {"artLimit", 100ull << 20}, {"audioLimit", 400ull << 20}};
        sendResponse(sock, 200, "OK", "application/json; charset=utf-8", j.dump());
    } else if (method == "POST" && path == "/api/cache/clear") {
        uint64_t freed = eng.clearCache();
        uint64_t a = 0, b = 0, t = 0;
        eng.cacheUsage(a, b, t);
        json j = {{"ok", true}, {"freedBytes", freed},
                  {"artBytes", a}, {"audioBytes", b}, {"totalBytes", t}};
        sendResponse(sock, 200, "OK", "application/json; charset=utf-8", j.dump());
    } else if (method == "POST" && path == "/api/playlist/load") {
        try {
            auto jb = json::parse(body);
            eng.loadPlaylistAsync(jb.value("id", std::string("3778678")), jb.value("play", true));
            sendResponse(sock, 200, "OK", "application/json; charset=utf-8", R"({"ok":true})");
        } catch (...) {
            sendResponse(sock, 400, "Bad Request", "application/json; charset=utf-8", R"({"ok":false})");
        }
    } else if (method == "GET" && path == "/api/search") {
        std::string q = queryParam(query, "q");
        std::string err;
        auto tracks = eng.searchSongs(q, err);
        json arr = json::array();
        for (const auto& t : tracks) arr.push_back(trackToJson(t));
        sendResponse(sock, 200, "OK", "application/json; charset=utf-8", json{{"ok", err.empty()}, {"error", err}, {"tracks", arr}}.dump());
    } else if (method == "POST" && path == "/api/track/select") {
        try {
            auto jb = json::parse(body);
            eng.playTrackAt(jb.value("index", 0));
            sendResponse(sock, 200, "OK", "application/json; charset=utf-8", R"({"ok":true})");
        } catch (...) {
            sendResponse(sock, 400, "Bad Request", "application/json; charset=utf-8", R"({"ok":false})");
        }
    } else if (method == "POST" && path == "/api/track/play") {
        try {
            auto jb = json::parse(body);
            Track t;
            t.id = jb.value("id", static_cast<int64_t>(0));
            t.sid = jb.value("sid", std::string());
            if (t.sid.empty() && t.id > 0) t.sid = std::to_string(t.id);
            t.title = jb.value("title", std::string());
            t.artist = jb.value("artist", std::string());
            t.album = jb.value("album", std::string());
            t.coverUrl = jb.value("coverUrl", std::string());
            t.durationMs = jb.value("durationMs", static_cast<int64_t>(0));
            if (!t.sid.empty()) eng.playSingleTrack(t);
            sendResponse(sock, 200, "OK", "application/json; charset=utf-8", R"({"ok":true})");
        } catch (...) {
            sendResponse(sock, 400, "Bad Request", "application/json; charset=utf-8", R"({"ok":false})");
        }
    } else if (method == "POST" && path == "/api/play") {
        eng.playByUser();
        sendResponse(sock, 200, "OK", "application/json; charset=utf-8", R"({"ok":true})");
    } else if (method == "POST" && path == "/api/pause") {
        eng.pauseByUser();
        sendResponse(sock, 200, "OK", "application/json; charset=utf-8", R"({"ok":true})");
    } else if (method == "POST" && path == "/api/toggle") {
        eng.togglePlayPause();
        sendResponse(sock, 200, "OK", "application/json; charset=utf-8", R"({"ok":true})");
    } else if (method == "POST" && path == "/api/next") {
        eng.next(false);
        sendResponse(sock, 200, "OK", "application/json; charset=utf-8", R"({"ok":true})");
    } else if (method == "POST" && path == "/api/prev") {
        eng.prev();
        sendResponse(sock, 200, "OK", "application/json; charset=utf-8", R"({"ok":true})");
    } else if (method == "POST" && path == "/api/volume") {
        try {
            auto jb = json::parse(body);
            eng.setVolume(jb.value("volume", 70));
            sendResponse(sock, 200, "OK", "application/json; charset=utf-8", R"({"ok":true})");
        } catch (...) {
            sendResponse(sock, 400, "Bad Request", "application/json; charset=utf-8", R"({"ok":false})");
        }
    } else if (method == "POST" && path == "/api/config") {
        try {
            auto jb = json::parse(body);
            Config c = eng.getConfig();
            if (jb.contains("enabled")) c.enabled = jb["enabled"].get<bool>();
            if (jb.contains("triggerMode")) c.triggerMode = jb["triggerMode"].get<int>();
            if (jb.contains("pauseOnExit")) c.pauseOnExit = jb["pauseOnExit"].get<bool>();
            if (jb.contains("playMode")) c.playMode = jb["playMode"].get<int>();
            if (jb.contains("quality")) c.quality = jb["quality"].get<int>();
            if (jb.contains("padMode")) c.padMode = jb["padMode"].get<int>();
            // 手柄呼出菜单的按钮编号：0..16，越界就夹住，免得写进 config.ini 一个非法值
            if (jb.contains("padMenuMod")) {
                int n = jb["padMenuMod"].get<int>();
                c.padMenuMod = n < 0 ? 0 : (n > 16 ? 16 : n);
            }
            if (jb.contains("padMenuKey")) {
                int n = jb["padMenuKey"].get<int>();
                c.padMenuKey = n < 0 ? 0 : (n > 16 ? 16 : n);
            }
            if (jb.contains("cardMode")) c.cardMode = jb["cardMode"].get<int>();
            if (jb.contains("cardPos")) c.cardPos = jb["cardPos"].get<int>();
            if (jb.contains("cardSize")) c.cardSize = jb["cardSize"].get<int>();
            if (jb.contains("lyricMode")) c.lyricMode = jb["lyricMode"].get<int>();
            if (jb.contains("lyricAlignCard")) c.lyricAlignCard = jb["lyricAlignCard"].get<int>();
            if (jb.contains("lyricAlignPanel")) c.lyricAlignPanel = jb["lyricAlignPanel"].get<int>();
            if (jb.contains("lyricFontSizeCard")) c.lyricFontSizeCard = jb["lyricFontSizeCard"].get<int>();
            if (jb.contains("lyricFontSizePanel")) c.lyricFontSizePanel = jb["lyricFontSizePanel"].get<int>();
            if (jb.contains("lyricCardPos")) c.lyricCardPos = jb["lyricCardPos"].get<int>();
            if (jb.contains("lyricTranslate")) c.lyricTranslate = jb["lyricTranslate"].get<bool>();
            if (jb.contains("lyricPos")) c.lyricPos = jb["lyricPos"].get<int>();
            if (jb.contains("lyricSize")) c.lyricSize = jb["lyricSize"].get<int>();
            if (jb.contains("hideInCutscene")) c.hideInCutscene = jb["hideInCutscene"].get<bool>();
            if (jb.contains("hideWhenPaused")) c.hideWhenPaused = jb["hideWhenPaused"].get<bool>();
            if (jb.contains("hkMenuVk")) c.hkMenuVk = jb["hkMenuVk"].get<int>();
            if (jb.contains("hkMenuMod")) c.hkMenuMod = jb["hkMenuMod"].get<int>();
            if (jb.contains("hkPlayVk")) c.hkPlayVk = jb["hkPlayVk"].get<int>();
            if (jb.contains("hkPlayMod")) c.hkPlayMod = jb["hkPlayMod"].get<int>();
            if (jb.contains("hkNextVk")) c.hkNextVk = jb["hkNextVk"].get<int>();
            if (jb.contains("hkNextMod")) c.hkNextMod = jb["hkNextMod"].get<int>();
            if (jb.contains("hkPrevVk")) c.hkPrevVk = jb["hkPrevVk"].get<int>();
            if (jb.contains("hkPrevMod")) c.hkPrevMod = jb["hkPrevMod"].get<int>();
            eng.updateConfig(c);
            sendResponse(sock, 200, "OK", "application/json; charset=utf-8", R"({"ok":true})");
        } catch (...) {
            sendResponse(sock, 400, "Bad Request", "application/json; charset=utf-8", R"({"ok":false})");
        }
    } else if (method == "GET" && path == "/api/cover") {
        Snapshot s = eng.getSnapshot();
        std::string data;
        if (!s.artPath.empty()) {
            HANDLE h = CreateFileW(wideFromUtf8(s.artPath).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                DWORD sz = GetFileSize(h, nullptr);
                if (sz > 0 && sz < (4u << 20)) {
                    data.resize(sz);
                    DWORD rd = 0;
                    if (ReadFile(h, &data[0], sz, &rd, nullptr)) data.resize(rd);
                    else data.clear();
                }
                CloseHandle(h);
            }
        }
        if (data.empty()) sendResponse(sock, 404, "Not Found", "text/plain", "no cover");
        else sendResponse(sock, 200, "OK", "image/png", data);
    } else {
        sendResponse(sock, 404, "Not Found", "text/plain; charset=utf-8", "Not Found");
    }
    // 套接字由 worker 线程统一关闭
}

}  // namespace radio
