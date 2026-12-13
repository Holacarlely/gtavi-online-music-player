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

#include <algorithm>
#include <cstdio>
#include <map>
#include <sstream>
#include <unordered_map>
#include <vector>

#include "nlohmann/json.hpp"
#include "http_client.h"
#include "netease_api.h"
#include "qqmusic_api.h"

using json = nlohmann::json;

namespace radio {

std::string utf8FromWide(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(n > 0 ? n : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), &out[0], n, nullptr, nullptr);
    return out;
}

std::wstring wideFromUtf8(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(n > 0 ? n : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &out[0], n);
    return out;
}

std::string urlEncode(const std::string& s) {
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3);
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return out;
}

namespace {

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

std::map<std::string, std::string> parseCookieMap(const std::string& raw) {
    std::map<std::string, std::string> kv;
    size_t pos = 0;
    while (pos < raw.size()) {
        size_t semi = raw.find(';', pos);
        if (semi == std::string::npos) semi = raw.size();
        std::string part = trim(raw.substr(pos, semi - pos));
        size_t eq = part.find('=');
        if (eq != std::string::npos && eq > 0) {
            std::string k = trim(part.substr(0, eq));
            std::string v = trim(part.substr(eq + 1));
            std::string kl = k;
            std::transform(kl.begin(), kl.end(), kl.begin(), [](unsigned char c) { return static_cast<char>(tolower(c)); });
            if (kl != "path" && kl != "domain" && kl != "expires" && kl != "max-age" &&
                kl != "httponly" && kl != "secure" && kl != "samesite") {
                kv[k] = v;
            }
        }
        pos = semi + 1;
    }
    return kv;
}

std::string serializeCookieMap(const std::map<std::string, std::string>& kv) {
    std::string out;
    for (const auto& p : kv) {
        if (p.second.empty()) continue;
        if (!out.empty()) out += "; ";
        out += p.first + "=" + p.second;
    }
    return out;
}

std::string buildFullCookieHeader(const std::string& userCookie) {
    auto kv = parseCookieMap(userCookie);
    if (kv.find("os") == kv.end()) kv["os"] = "pc";
    if (kv.find("appver") == kv.end()) kv["appver"] = "3.1.43.205627";
    return serializeCookieMap(kv);
}

// 网易云部分字段（尤其下架/无版权曲目的专辑信息）会返回 null。nlohmann 对 null 取
// std::string 会抛 type_error，原先的写法会让整张歌单加载失败，这里统一做容错取值。
std::string safeStr(const json& o, const char* key) {
    auto it = o.find(key);
    return (it != o.end() && it->is_string()) ? it->get<std::string>() : std::string();
}

int64_t safeInt(const json& o, const char* key, int64_t def = 0) {
    auto it = o.find(key);
    if (it == o.end()) return def;
    try {
        if (it->is_number_integer()) return it->get<int64_t>();
        if (it->is_number_unsigned()) return static_cast<int64_t>(it->get<uint64_t>());
        if (it->is_number_float()) return static_cast<int64_t>(it->get<double>());
        if (it->is_string()) return std::stoll(it->get<std::string>());
    } catch (...) {}
    return def;
}

std::string joinArtists(const json& arr) {
    if (!arr.is_array()) return {};
    std::string out;
    for (const auto& a : arr) {
        if (a.is_object() && a.contains("name") && a["name"].is_string()) {
            std::string n = a["name"].get<std::string>();
            if (!n.empty()) {
                if (!out.empty()) out += " / ";
                out += n;
            }
        }
    }
    return out;
}

Track parseTrackObject(const json& s) {
    Track t;
    if (!s.is_object()) return t;
    try {
        t.id = safeInt(s, "id");
        t.title = safeStr(s, "name");
        if (s.contains("ar") && s["ar"].is_array()) t.artist = joinArtists(s["ar"]);
        else if (s.contains("artists") && s["artists"].is_array()) t.artist = joinArtists(s["artists"]);

        if (s.contains("al") && s["al"].is_object()) {
            t.album = safeStr(s["al"], "name");
            t.coverUrl = safeStr(s["al"], "picUrl");
        } else if (s.contains("album") && s["album"].is_object()) {
            t.album = safeStr(s["album"], "name");
            t.coverUrl = safeStr(s["album"], "picUrl");
        }
        if (t.coverUrl.rfind("http://", 0) == 0) t.coverUrl = "https://" + t.coverUrl.substr(7);

        if (s.contains("dt") && s["dt"].is_number()) t.durationMs = safeInt(s, "dt");
        else if (s.contains("duration") && s["duration"].is_number()) t.durationMs = safeInt(s, "duration");
        if (t.id > 0) t.sid = std::to_string(t.id);   // 统一标识：网易云用数字 id 的字符串形式
    } catch (...) {
        // 单曲字段异常只丢字段，不中断整张歌单的解析
    }
    return t;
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

bool sendWithDateFallback(HINTERNET hReq, const std::wstring& headers, const void* body, DWORD bodyLen) {
    BOOL ok = WinHttpSendRequest(hReq, headers.c_str(), static_cast<DWORD>(headers.size()),
                                 const_cast<void*>(body), bodyLen, bodyLen, 0);
    if (!ok) {
        DWORD err = GetLastError();
        if (err == ERROR_WINHTTP_SECURE_FAILURE || err == ERROR_WINHTTP_CANNOT_CONNECT ||
            err == 12037 || err == 12038 || err == 12045) {
            DWORD secFlags = SECURITY_FLAG_IGNORE_CERT_DATE_INVALID | SECURITY_FLAG_IGNORE_UNKNOWN_CA |
                             SECURITY_FLAG_IGNORE_CERT_CN_INVALID;
            WinHttpSetOption(hReq, WINHTTP_OPTION_SECURITY_FLAGS, &secFlags, sizeof(secFlags));
            ok = WinHttpSendRequest(hReq, headers.c_str(), static_cast<DWORD>(headers.size()),
                                    const_cast<void*>(body), bodyLen, bodyLen, 0);
        }
    }
    return ok != FALSE;
}

// 网易云侧的 User-Agent。跟 QQ 侧不是同一个，所以连接池里会分开建 session。
const wchar_t* kNeteaseUA =
    L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/128.0.0.0 Safari/537.36";

}  // namespace

void NetEaseApi::setCookie(const std::string& cookieStr) {
    std::lock_guard<std::mutex> lk(mu_);
    auto kv = parseCookieMap(cookieStr);
    cookie_ = serializeCookieMap(kv);
}

std::string NetEaseApi::getCookie() const {
    std::lock_guard<std::mutex> lk(mu_);
    return cookie_;
}

void NetEaseApi::mergeSetCookies(const std::vector<std::string>& setCookieHeaders) {
    std::lock_guard<std::mutex> lk(mu_);
    auto kv = parseCookieMap(cookie_);
    for (const auto& sc : setCookieHeaders) {
        size_t semi = sc.find(';');
        std::string pair = trim(semi == std::string::npos ? sc : sc.substr(0, semi));
        size_t eq = pair.find('=');
        if (eq != std::string::npos && eq > 0) {
            std::string k = trim(pair.substr(0, eq));
            std::string v = trim(pair.substr(eq + 1));
            if (!v.empty()) kv[k] = v;
        }
    }
    cookie_ = serializeCookieMap(kv);
}

bool NetEaseApi::postForm(const std::wstring& path, const std::string& formBody,
                          std::string& outBody, std::vector<std::string>* outSetCookies,
                          std::string* outErr) {
    outBody.clear();
    if (outSetCookies) outSetCookies->clear();

    // Direct connection first (avoids 502/geo-block when Windows system proxy routes Chinese music.163.com abroad)
    // session / connect 都走线程内连接池复用，省掉每次请求重新做 TLS 握手
    auto& pool = HttpPool::instance();
    static const std::wstring kHost = L"music.163.com";
    for (int attempt = 0; attempt < 2; ++attempt) {
        HINTERNET hConn = static_cast<HINTERNET>(
            pool.connect(attempt, kNeteaseUA, kHost, INTERNET_DEFAULT_HTTPS_PORT));
        if (!hConn) continue;

        bool broken = false;   // 连接层面出错 → 丢掉缓存的连接重建
        bool done = false;     // 已经拿到响应
        {
            WinHttpGuard hReq(WinHttpOpenRequest(hConn, L"POST", path.c_str(), nullptr,
                                                 L"https://music.163.com/", WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                 WINHTTP_FLAG_SECURE));
            if (!hReq) {
                broken = true;
            } else {
                DWORD disableCookies = WINHTTP_DISABLE_COOKIES;
                WinHttpSetOption(hReq, WINHTTP_OPTION_DISABLE_FEATURE, &disableCookies, sizeof(disableCookies));

                std::string cookieHdr;
                {
                    std::lock_guard<std::mutex> lk(mu_);
                    cookieHdr = buildFullCookieHeader(cookie_);
                }

                std::wstring hdrs = L"Content-Type: application/x-www-form-urlencoded\r\n"
                                    L"Origin: https://music.163.com\r\n"
                                    L"Cookie: " + wideFromUtf8(cookieHdr) + L"\r\n";

                std::string payload = formBody.empty() ? "dummy=1" : formBody;
                if (!sendWithDateFallback(hReq, hdrs, payload.data(), static_cast<DWORD>(payload.size()))) {
                    if (outErr) *outErr = "网络请求发送失败 (err=" + std::to_string(GetLastError()) + ")";
                    broken = true;
                } else if (!WinHttpReceiveResponse(hReq, nullptr)) {
                    if (outErr) *outErr = "接收网易云响应失败 (err=" + std::to_string(GetLastError()) + ")";
                    broken = true;
                } else {
                    DWORD status = 0, statusSz = sizeof(status);
                    WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &statusSz, nullptr);
                    if (status < 200 || status >= 300) {
                        // 服务端正常应答，只是状态码不对：连接是好的，留着复用
                        if (outErr) *outErr = "网易云接口返回 HTTP " + std::to_string(status);
                    } else {
                        if (outSetCookies) {
                            outSetCookies->clear();
                            DWORD idx = 0;
                            while (true) {
                                DWORD len = 0;
                                WinHttpQueryHeaders(hReq, WINHTTP_QUERY_SET_COOKIE, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &len, &idx);
                                if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || len == 0) break;
                                std::wstring wbuf(len / sizeof(wchar_t), L'\0');
                                if (!WinHttpQueryHeaders(hReq, WINHTTP_QUERY_SET_COOKIE, WINHTTP_HEADER_NAME_BY_INDEX, &wbuf[0], &len, &idx)) break;
                                while (!wbuf.empty() && wbuf.back() == L'\0') wbuf.pop_back();
                                outSetCookies->push_back(utf8FromWide(wbuf));
                            }
                        }

                        outBody.clear();
                        DWORD avail = 0;
                        while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
                            size_t old = outBody.size();
                            outBody.resize(old + avail);
                            DWORD read = 0;
                            if (!WinHttpReadData(hReq, &outBody[old], avail, &read)) break;
                            outBody.resize(old + read);
                            if (outBody.size() > (16u << 20)) break;
                        }
                        done = true;
                    }
                }
            }
        }   // 请求句柄先关掉，之后再动连接句柄才安全

        if (done) return true;
        if (broken) pool.dropConnect(attempt, kNeteaseUA, kHost, INTERNET_DEFAULT_HTTPS_PORT);
    }
    return false;
}

bool NetEaseApi::qrCreateKey(std::string& outKey, std::string& outErr) {
    std::string body;
    if (!postForm(L"/api/login/qrcode/unikey", "type=1", body, nullptr, &outErr)) return false;
    try {
        auto j = json::parse(body);
        if (j.value("code", 0) != 200 || !j.contains("unikey")) {
            outErr = "获取二维码 key 失败: " + body.substr(0, 120);
            return false;
        }
        outKey = j["unikey"].get<std::string>();
        return !outKey.empty();
    } catch (...) {
        outErr = "解析二维码响应失败";
        return false;
    }
}

std::string NetEaseApi::qrText(const std::string& key) const {
    return "https://music.163.com/login?codekey=" + key;
}

QrCheckResult NetEaseApi::qrCheck(const std::string& key, std::vector<std::string>& outSetCookies) {
    QrCheckResult res;
    std::string body, err;
    if (!postForm(L"/api/login/qrcode/client/login", "key=" + urlEncode(key) + "&type=1", body, &outSetCookies, &err)) {
        res.code = -1;
        res.message = err;
        return res;
    }
    try {
        auto j = json::parse(body);
        res.code = j.value("code", 0);
        res.message = j.value("message", std::string());
        res.nickname = j.value("nickname", std::string());
        res.avatarUrl = j.value("avatarUrl", std::string());
        if (res.avatarUrl.rfind("http://", 0) == 0) res.avatarUrl = "https://" + res.avatarUrl.substr(7);
        if (res.code == 803 && !outSetCookies.empty()) {
            mergeSetCookies(outSetCookies);
            // 只有带回了新的登录 Cookie 才算「这一次刚完成登录」，
            // 之后前端继续轮询同样返回 803，但不必重复保存。
            res.justLoggedIn = true;
        }
    } catch (...) {
        res.code = -1;
        res.message = "解析扫码状态失败";
    }
    return res;
}

AccountInfo NetEaseApi::getAccount() {
    AccountInfo acc;
    std::string body, err;
    if (!postForm(L"/api/w/nuser/account/get", "dummy=1", body, nullptr, &err)) return acc;
    try {
        auto j = json::parse(body);
        if (j.value("code", 0) == 200 && j.contains("profile") && j["profile"].is_object()) {
            const auto& prof = j["profile"];
            acc.uid = prof.value("userId", static_cast<int64_t>(0));
            acc.nickname = prof.value("nickname", std::string());
            acc.avatarUrl = prof.value("avatarUrl", std::string());
            if (acc.avatarUrl.rfind("http://", 0) == 0) acc.avatarUrl = "https://" + acc.avatarUrl.substr(7);
            acc.vipType = prof.value("vipType", 0);
            acc.loggedIn = (acc.uid > 0 && !acc.nickname.empty());
        }
    } catch (...) {}
    return acc;
}

std::vector<Playlist> NetEaseApi::getUserPlaylists(int64_t uid) {
    std::vector<Playlist> list;
    if (uid <= 0) return list;
    // 分页拉全（原先固定 limit=50，歌单数量多的账号会被截断）
    constexpr int kPage = 100;
    for (int offset = 0; offset < 2000; offset += kPage) {
        std::string body, err;
        if (!postForm(L"/api/user/playlist",
                      "uid=" + std::to_string(uid) + "&limit=" + std::to_string(kPage) + "&offset=" + std::to_string(offset),
                      body, nullptr, &err)) break;
        int got = 0;
        try {
            auto j = json::parse(body);
            if (j.contains("playlist") && j["playlist"].is_array()) {
                for (const auto& p : j["playlist"]) {
                    if (!p.is_object()) continue;
                    ++got;
                    Playlist pl;
                    pl.id = std::to_string(safeInt(p, "id"));
                    pl.name = safeStr(p, "name");
                    pl.coverUrl = safeStr(p, "coverImgUrl");
                    if (pl.coverUrl.rfind("http://", 0) == 0) pl.coverUrl = "https://" + pl.coverUrl.substr(7);
                    pl.trackCount = static_cast<int>(safeInt(p, "trackCount"));
                    if (pl.id != "0" && !pl.name.empty()) list.push_back(std::move(pl));
                }
            }
        } catch (...) { break; }
        if (got < kPage) break;
    }
    return list;
}

std::vector<Playlist> NetEaseApi::headPlaylists(bool loggedIn) const {
    std::vector<Playlist> out;
    if (loggedIn) {
        out.push_back({"daily", "每日推荐歌曲", "", 30, true});
        out.push_back({"fm", "私人 FM", "", 0, true});
    }
    return out;
}

std::vector<Playlist> NetEaseApi::chartPlaylists() const {
    // 数量留空：榜单实际有多少首要等加载后才知道，不写死
    return {
        {"3778678", "网易云热歌榜", "", 0, true},
        {"3779629", "网易云新歌榜", "", 0, true},
        {"19723756", "网易云飙升榜", "", 0, true},
    };
}

bool NetEaseApi::getPlaylistTracks(const std::string& playlistId, std::string& outName, std::vector<Track>& outTracks, std::string& outErr) {
    outTracks.clear();
    std::string body;
    if (!postForm(L"/api/v6/playlist/detail", "id=" + urlEncode(playlistId) + "&n=200&s=0", body, nullptr, &outErr)) return false;

    // 歌单详情单独解析：大歌单返回几百 KB，若这里不是 JSON（风控页 / 截断），
    // 要能明确报出来，而不是笼统地说"解析失败"。
    json j;
    try {
        j = json::parse(body);
    } catch (...) {
        outErr = "歌单详情不是有效 JSON（" + std::to_string(body.size()) + " 字节）：" + body.substr(0, 100);
        return false;
    }
    if (!j.is_object()) { outErr = "歌单详情格式异常"; return false; }
    const int64_t code = safeInt(j, "code");
    if (code != 200 || !j.contains("playlist") || !j["playlist"].is_object()) {
        outErr = "加载歌单失败 (code=" + std::to_string(code) + ")";
        return false;
    }
    const json& pl = j["playlist"];
    outName = safeStr(pl, "name");
    if (outName.empty()) outName = "歌单";

    // 1) 完整曲目 ID 列表（不截断）
    std::vector<int64_t> allIds;
    try {
        if (pl.contains("trackIds") && pl["trackIds"].is_array()) {
            allIds.reserve(pl["trackIds"].size());
            for (const auto& ti : pl["trackIds"]) {
                if (!ti.is_object()) continue;
                int64_t tid = safeInt(ti, "id");
                if (tid > 0) allIds.push_back(tid);
            }
        }
    } catch (...) {
        allIds.clear();
    }

    // 2) detail 里已带回的曲目先按 id 建索引
    std::unordered_map<int64_t, Track> byId;
    std::vector<Track> detailTracks;
    try {
        if (pl.contains("tracks") && pl["tracks"].is_array()) {
            for (const auto& s : pl["tracks"]) {
                Track t = parseTrackObject(s);
                if (t.id > 0) {
                    byId[t.id] = t;
                    detailTracks.push_back(t);
                }
            }
        }
    } catch (...) {
        // 单个曲目字段异常不影响其它曲目
    }

    // 3) 缺的曲目按每批 100 首补齐，单批失败不影响其它批
    if (!allIds.empty()) {
        std::vector<int64_t> missing;
        missing.reserve(allIds.size());
        for (int64_t id : allIds) {
            if (byId.find(id) == byId.end()) missing.push_back(id);
        }

        constexpr size_t kBatch = 100;
        for (size_t off = 0; off < missing.size(); off += kBatch) {
            size_t end = std::min(missing.size(), off + kBatch);
            std::string cArr = "[";
            for (size_t i = off; i < end; ++i) {
                if (i > off) cArr += ",";
                cArr += "{\"id\":" + std::to_string(missing[i]) + "}";
            }
            cArr += "]";
            std::string dbody, derr;
            if (!postForm(L"/api/v3/song/detail", "c=" + urlEncode(cArr), dbody, nullptr, &derr)) continue;
            try {
                auto dj = json::parse(dbody);
                if (dj.contains("songs") && dj["songs"].is_array()) {
                    for (const auto& s : dj["songs"]) {
                        Track t = parseTrackObject(s);
                        if (t.id > 0) byId[t.id] = t;
                    }
                }
            } catch (...) {
                // 该批返回非 JSON（风控/限流）时跳过，保留其它批结果
            }
        }

        // 4) 按歌单原始顺序组装
        try {
            outTracks.reserve(allIds.size());
            for (int64_t id : allIds) {
                auto it = byId.find(id);
                if (it != byId.end()) outTracks.push_back(it->second);
            }
        } catch (...) {
            outTracks.clear();
        }
    }

    if (outTracks.empty()) outTracks = std::move(detailTracks);
    if (outTracks.empty()) {
        outErr = "歌单没有可播放的曲目";
        return false;
    }
    return true;
}

bool NetEaseApi::getDailyRecommend(std::vector<Track>& outTracks, std::string& outErr) {
    outTracks.clear();
    std::string body;
    if (!postForm(L"/api/v3/discovery/recommend/songs", "dummy=1", body, nullptr, &outErr)) return false;
    try {
        auto j = json::parse(body);
        if (j.value("code", 0) != 200 || !j.contains("data") || !j["data"].is_object()) {
            outErr = "获取每日推荐失败（请先扫码登录）";
            return false;
        }
        const auto& arr = j["data"]["dailySongs"];
        if (arr.is_array()) {
            for (const auto& s : arr) {
                Track t = parseTrackObject(s);
                if (t.id > 0) outTracks.push_back(std::move(t));
            }
        }
        return !outTracks.empty();
    } catch (...) {
        outErr = "解析每日推荐失败";
        return false;
    }
}

bool NetEaseApi::getPersonalFM(std::vector<Track>& outTracks, std::string& outErr) {
    outTracks.clear();
    std::string body;
    if (!postForm(L"/api/v1/radio/get", "dummy=1", body, nullptr, &outErr)) return false;
    try {
        auto j = json::parse(body);
        if (j.contains("data") && j["data"].is_array()) {
            for (const auto& s : j["data"]) {
                Track t = parseTrackObject(s);
                if (t.id > 0) outTracks.push_back(std::move(t));
            }
        }
        return !outTracks.empty();
    } catch (...) {
        outErr = "解析私人 FM 失败";
        return false;
    }
}

bool NetEaseApi::getLyric(const std::string& songKey, std::string& outLrc, std::string& outTr, std::string& outErr) {
    outLrc.clear();
    outTr.clear();
    int64_t songId = 0;
    try { songId = std::stoll(songKey); } catch (...) { return false; }
    if (songId <= 0) return false;
    std::string body;
    std::string form = "id=" + std::to_string(songId) + "&lv=1&kv=1&tv=-1";
    if (!postForm(L"/api/song/lyric", form, body, nullptr, &outErr)) return false;
    try {
        auto j = json::parse(body);
        if (j.contains("lrc") && j["lrc"].is_object()) outLrc = safeStr(j["lrc"], "lyric");
        if (j.contains("tlyric") && j["tlyric"].is_object()) outTr = safeStr(j["tlyric"], "lyric");
        return true;   // 纯音乐/无版权时 lrc 为空，属正常情况
    } catch (...) {
        outErr = "解析歌词失败";
        return false;
    }
}

bool NetEaseApi::searchSongs(const std::string& query, std::vector<Track>& outTracks, std::string& outErr) {
    outTracks.clear();
    if (query.empty()) return true;
    std::string body;
    std::string form = "s=" + urlEncode(query) + "&type=1&limit=30&offset=0";
    if (!postForm(L"/api/cloudsearch/pc", form, body, nullptr, &outErr)) return false;
    try {
        auto j = json::parse(body);
        if (j.contains("result") && j["result"].is_object() && j["result"].contains("songs") && j["result"]["songs"].is_array()) {
            for (const auto& s : j["result"]["songs"]) {
                Track t = parseTrackObject(s);
                if (t.id > 0) outTracks.push_back(std::move(t));
            }
        }
        return true;
    } catch (...) {
        outErr = "解析搜索结果失败";
        return false;
    }
}

bool NetEaseApi::getSongUrl(const std::string& songKey, int qualityLevel, std::string& outUrl, int64_t& outDurMs, std::string& outType, std::string& outErr) {
    outUrl.clear();
    outDurMs = 0;
    outType = "mp3";
    int64_t songId = 0;
    try { songId = std::stoll(songKey); } catch (...) { outErr = "曲目标识无效"; return false; }
    if (songId <= 0) { outErr = "曲目标识无效"; return false; }
    const char* lvl = "exhigh";
    if (qualityLevel == QUAL_STANDARD) lvl = "standard";
    else if (qualityLevel == QUAL_LOSSLESS) lvl = "lossless";

    std::string form = "ids=[" + std::to_string(songId) + "]&level=" + lvl + "&encodeType=mp3";
    std::string body;
    if (!postForm(L"/api/song/enhance/player/url/v1", form, body, nullptr, &outErr)) return false;
    try {
        auto j = json::parse(body);
        if (j.contains("data") && j["data"].is_array() && !j["data"].empty()) {
            const auto& d = j["data"][0];
            if (d.contains("url") && d["url"].is_string() && !d["url"].get<std::string>().empty()) {
                outUrl = d["url"].get<std::string>();
                outDurMs = d.value("time", static_cast<int64_t>(0));
                if (d.contains("type") && d["type"].is_string() && !d["type"].get<std::string>().empty()) {
                    outType = d["type"].get<std::string>();
                }
                return true;
            }
        }
        outErr = "该曲目暂无可用音源（可能需要 VIP 或版权受限）";
        return false;
    } catch (...) {
        outErr = "解析音频地址失败";
        return false;
    }
}

bool NetEaseApi::downloadToFile(const std::string& url, const std::wstring& destPath, size_t maxBytes) {
    if (url.empty()) return false;
    std::wstring wurl = wideFromUtf8(url);
    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{};
    wchar_t path[2048]{};
    wchar_t extra[2048]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;
    uc.lpszExtraInfo = extra;
    uc.dwExtraInfoLength = 2048;
    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) return false;

    std::wstring fullPath = std::wstring(path) + std::wstring(extra);
    if (fullPath.empty()) fullPath = L"/";

    // Direct connection first (avoids 502 from local overseas proxy on Chinese NetEase CDN *.music.126.net)
    auto& pool = HttpPool::instance();
    for (int attempt = 0; attempt < 2; ++attempt) {
        HINTERNET hConn = static_cast<HINTERNET>(
            pool.connect(attempt, kNeteaseUA, host, uc.nPort));
        if (!hConn) continue;

        DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
        bool broken = false;   // 连接层面出错 → 丢掉缓存的连接重建
        bool done = false;     // 文件已经落盘
        {
            WinHttpGuard hReq(WinHttpOpenRequest(hConn, L"GET", fullPath.c_str(), nullptr, L"https://music.163.com/",
                                                 WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
            if (!hReq) {
                broken = true;
            } else {
                DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
                WinHttpSetOption(hReq, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));

                std::wstring hdrs = L"Referer: https://music.163.com/\r\n";
                if (!sendWithDateFallback(hReq, hdrs, nullptr, 0)) {
                    broken = true;
                } else if (!WinHttpReceiveResponse(hReq, nullptr)) {
                    broken = true;
                } else {
                    DWORD status = 0, ssz = sizeof(status);
                    WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &ssz, nullptr);
                    if (status < 200 || status >= 300) {
                        broken = true;
                    } else {
                        HANDLE hf = CreateFileW(destPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                        if (hf == INVALID_HANDLE_VALUE) return false;

                        std::vector<uint8_t> buf(32768);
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
                        if (ok && total >= 64) {
                            done = true;
                        } else {
                            DeleteFileW(destPath.c_str());
                            broken = true;
                        }
                    }
                }
            }
        }   // 请求句柄先关掉，之后再动连接句柄才安全

        if (done) return true;
        if (broken) pool.dropConnect(attempt, kNeteaseUA, host, uc.nPort);
    }
    return false;
}

IMusicApi* createProvider(int provider) {
    if (provider == PROV_QQ) return new QQMusicApi();
    return new NetEaseApi();
}

}  // namespace radio
