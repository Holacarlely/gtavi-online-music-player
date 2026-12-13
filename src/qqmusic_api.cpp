#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifndef WINVER
#define WINVER 0x0A00
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "nlohmann/json.hpp"
#include "http_client.h"
#include "netease_api.h"
#include "browser_login.h"
#include "qqmusic_api.h"

using json = nlohmann::json;

namespace radio {
namespace {

// ---- QQ 互联应用常量（QQ音乐网页版）----
constexpr const char* kAppId  = "716027609";
constexpr const char* kDaid   = "383";
constexpr const char* kApp3rd = "100497308";
constexpr const char* kAudioCdn = "https://ws.stream.qqmusic.qq.com/";
constexpr const char* kMusicu   = "https://u.y.qq.com/cgi-bin/musicu.fcg";

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

// QQ 的 ptqrtoken / g_tk 都来自同一个 hash33
uint32_t hash33(const std::string& s) {
    uint32_t e = 0;
    for (unsigned char c : s) e += (e << 5) + static_cast<uint32_t>(c);
    return e & 0x7FFFFFFFu;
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

std::string joinSingers(const json& arr) {
    std::string out;
    if (!arr.is_array()) return out;
    for (const auto& s : arr) {
        if (!s.is_object()) continue;
        std::string n = safeStr(s, "name");
        if (n.empty()) n = safeStr(s, "singerName");
        if (n.empty()) n = safeStr(s, "title");
        if (n.empty()) continue;
        if (!out.empty()) out += " / ";
        out += n;
    }
    return out;
}

// QQ 的歌词是 base64 编码的 LRC
std::string base64Decode(const std::string& in) {
    static const int8_t tbl[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-2,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1
    };
    std::string out;
    out.reserve(in.size() * 3 / 4 + 4);
    int val = 0, bits = -8;
    for (unsigned char c : in) {
        if (c == '=' || c == '\n' || c == '\r') continue;
        int d = (c < 128) ? tbl[c] : -1;
        if (d < 0) return std::string();
        val = (val << 6) | d;
        bits += 6;
        if (bits >= 0) {
            out.push_back(static_cast<char>((val >> bits) & 0xFF));
            bits -= 8;
        }
    }
    return out;
}

// 兜底解析：QQ 部分推荐接口返回结构不稳定，递归挑出所有像歌曲的对象
void collectTracks(const json& j, std::vector<Track>& out, int depth = 0) {
    if (depth > 8) return;
    if (j.is_array()) {
        for (const auto& e : j) collectTracks(e, out, depth + 1);
        return;
    }
    if (!j.is_object()) return;

    std::string mid = safeStr(j, "mid");
    if (mid.empty()) mid = safeStr(j, "songmid");
    std::string name = safeStr(j, "name");
    if (name.empty()) name = safeStr(j, "title");
    if (name.empty()) name = safeStr(j, "songname");

    if (mid.size() >= 10 && !name.empty()) {
        Track t;
        t.sid = mid;
        t.title = name;
        if (j.contains("singer")) t.artist = joinSingers(j["singer"]);
        if (t.artist.empty() && j.contains("singers")) t.artist = joinSingers(j["singers"]);
        if (j.contains("album") && j["album"].is_object()) {
            t.album = safeStr(j["album"], "name");
            std::string amid = safeStr(j["album"], "mid");
            if (!amid.empty()) t.coverUrl = "https://y.qq.com/music/photo_new/T002R300x300M000" + amid + ".jpg";
        }
        if (t.album.empty()) t.album = safeStr(j, "albumname");
        t.durationMs = safeInt(j, "interval") * 1000;
        if (t.durationMs == 0) t.durationMs = safeInt(j, "duration") * 1000;
        bool dup = false;
        for (const auto& e : out) if (e.sid == t.sid) { dup = true; break; }
        if (!dup) out.push_back(std::move(t));
        return;   // 命中歌曲就不再往下钻，避免重复
    }
    for (auto it = j.begin(); it != j.end(); ++it) collectTracks(*it, out, depth + 1);
}

Track parseSongObject(const json& s) {
    Track t;
    if (!s.is_object()) return t;
    t.sid = safeStr(s, "mid");
    if (t.sid.empty()) t.sid = safeStr(s, "songmid");
    t.title = safeStr(s, "name");
    if (t.title.empty()) t.title = safeStr(s, "songname");
    if (s.contains("singer")) t.artist = joinSingers(s["singer"]);
    if (s.contains("singers")) {
        std::string a = joinSingers(s["singers"]);
        if (!a.empty()) t.artist = a;
    }
    if (s.contains("album") && s["album"].is_object()) {
        t.album = safeStr(s["album"], "name");
        std::string amid = safeStr(s["album"], "mid");
        if (!amid.empty()) t.coverUrl = "https://y.qq.com/music/photo_new/T002R300x300M000" + amid + ".jpg";
    }
    if (t.album.empty()) t.album = safeStr(s, "albumname");
    if (t.coverUrl.empty()) {
        std::string amid = safeStr(s, "albummid");
        if (!amid.empty()) t.coverUrl = "https://y.qq.com/music/photo_new/T002R300x300M000" + amid + ".jpg";
    }
    t.durationMs = safeInt(s, "interval") * 1000;
    return t;
}

// QQ 互联的 check_sig 不是用 302 跳转，而是返回一个只有几十字节的页面，
// 里面用 JS 改 location。这里把目标地址抠出来，继续往下跟。
std::string extractJsRedirect(const std::string& body) {
    if (body.size() > 4096) return std::string();
    static const char* kNeedles[] = {"location.href", "location.replace", "location.assign", "window.location"};
    for (const char* needle : kNeedles) {
        size_t p = body.find(needle);
        if (p == std::string::npos) continue;
        size_t q = body.find_first_of("\"'", p);
        if (q == std::string::npos) continue;
        char quote = body[q];
        size_t end = body.find(quote, q + 1);
        if (end == std::string::npos || end <= q + 1) continue;
        std::string url = body.substr(q + 1, end - q - 1);
        if (url.rfind("http", 0) == 0) return url;
    }
    return std::string();
}

// vkey 接口只认固定 guid（官方网页播放器用的就是这个公开值）。
// 换成随机 guid 会直接被判 invalidq（code 104009），拿不到任何 purl。
const char* fixedGuid() { return "10000"; }

}  // namespace

// ==================== Cookie ====================

void QQMusicApi::setCookie(const std::string& cookieStr) {
    std::lock_guard<std::mutex> lk(mu_);
    cookie_ = serializeCookieMap(parseCookieMap(cookieStr));
    // 换了账号，权限探测的结论要重新来过
    highTierMiss_ = 0;
    highTierOk_ = true;
    payMiss_ = 0;
    noVip_ = false;
}

std::string QQMusicApi::getCookie() const {
    std::lock_guard<std::mutex> lk(mu_);
    return cookie_;
}

void QQMusicApi::mergeSetCookies(const std::vector<std::string>& setCookieHeaders) {
    std::lock_guard<std::mutex> lk(mu_);
    auto kv = parseCookieMap(cookie_);
    for (const auto& sc : setCookieHeaders) {
        auto one = parseCookieMap(sc.substr(0, sc.find(';')));
        for (const auto& p : one) if (!p.second.empty()) kv[p.first] = p.second;
    }
    cookie_ = serializeCookieMap(kv);
}

std::string QQMusicApi::uinLocked() const {
    auto kv = parseCookieMap(cookie_);
    std::string u;
    // uin 是纯数字；p_uin / qqmusic_uin 形如 "o1040880367"，要去掉 o 前缀和前导 0
    for (const char* k : {"uin", "p_uin", "qqmusic_uin"}) {
        auto it = kv.find(k);
        if (it == kv.end() || it->second.empty()) continue;
        std::string v = it->second;
        if (v[0] == 'o' || v[0] == 'O') v.erase(0, 1);
        while (!v.empty() && v[0] == '0') v.erase(v.begin());
        if (!v.empty() && v.find_first_not_of("0123456789") == std::string::npos) {
            u = v;
            break;
        }
    }
    return u;
}

std::string QQMusicApi::gtkLocked() const {
    auto kv = parseCookieMap(cookie_);
    for (const char* k : {"p_skey", "skey", "qm_keyst", "qqmusic_key"}) {
        auto it = kv.find(k);
        if (it != kv.end() && !it->second.empty()) return std::to_string(hash33(it->second));
    }
    return "5381";
}

bool QQMusicApi::loginReadyLocked() const {
    auto kv = parseCookieMap(cookie_);
    return kv.count("qm_keyst") || kv.count("qqmusic_key");
}

// ==================== HTTP ====================

bool QQMusicApi::call(const std::string& url, const std::string& body, const std::string& contentType,
                      std::string& outBody, std::string* outErr, int* outStatus) {
    std::string ck;
    {
        std::lock_guard<std::mutex> lk(mu_);
        ck = cookie_;
    }
    HttpResult r;
    bool ok = httpRequest(body.empty() ? L"GET" : L"POST", url, body, contentType, ck,
                          "https://y.qq.com/", r, outErr);
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!r.setCookies.empty()) {
            auto kv = parseCookieMap(cookie_);
            for (const auto& sc : r.setCookies) {
                auto one = parseCookieMap(sc.substr(0, sc.find(';')));
                for (const auto& p : one) if (!p.second.empty()) kv[p.first] = p.second;
            }
            cookie_ = serializeCookieMap(kv);
        }
    }
    if (outStatus) *outStatus = r.status;
    outBody = std::move(r.body);
    if (!ok) return false;
    return r.status >= 200 && r.status < 400;
}

bool QQMusicApi::follow(const std::string& url, int maxHops, std::string& outBody, std::string* outErr) {
    std::string cur = url;
    for (int hop = 0; hop < maxHops; ++hop) {
        HttpResult r;
        std::string ck;
        {
            std::lock_guard<std::mutex> lk(mu_);
            ck = cookie_;
        }
        std::string err;
        httpRequest(L"GET", cur, std::string(), std::string(), ck, "https://y.qq.com/", r, &err);
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (!r.setCookies.empty()) {
                auto kv = parseCookieMap(cookie_);
                for (const auto& sc : r.setCookies) {
                    auto one = parseCookieMap(sc.substr(0, sc.find(';')));
                    for (const auto& p : one) if (!p.second.empty()) kv[p.first] = p.second;
                }
                cookie_ = serializeCookieMap(kv);
            }
        }
        outBody = r.body;
        if (r.status >= 300 && r.status < 400 && !r.location.empty()) {
            if (r.location.rfind("http", 0) == 0) { cur = r.location; continue; }
            // 相对跳转
            size_t schemeEnd = cur.find("://");
            if (schemeEnd != std::string::npos) {
                size_t hostEnd = cur.find('/', schemeEnd + 3);
                std::string base = (hostEnd == std::string::npos) ? cur : cur.substr(0, hostEnd);
                cur = base + (r.location[0] == '/' ? "" : "/") + r.location;
                continue;
            }
            break;
        }
        if (r.status == 200) {
            std::string js = extractJsRedirect(r.body);
            if (!js.empty()) { cur = js; continue; }
        }
        if (r.status <= 0) {
            if (outErr) *outErr = err.empty() ? "网络请求失败" : err;
            return false;
        }
        return true;
    }
    return true;
}

bool QQMusicApi::musicu(const std::string& payload, std::string& outBody, std::string* outErr) {
    int status = 0;
    bool ok = call(kMusicu, payload, "application/json", outBody, outErr, &status);
    if (!ok && outErr && outErr->empty()) *outErr = "QQ音乐接口返回 HTTP " + std::to_string(status);
    return ok;
}

// ==================== 扫码登录 ====================

bool QQMusicApi::qrCreateKey(std::string& outKey, std::string& outErr) {
    outKey = "qq";
    std::string png;
    if (!qrImagePng("qq", png, outErr)) return false;
    outKey = "qq";
    return true;
}

bool QQMusicApi::qrImagePng(const std::string& key, std::string& outPng, std::string& outErr) {
    (void)key;
    std::lock_guard<std::mutex> lk(mu_);
    // 只在「还没有码」或「上一张已失效」时换新。
    // 不能按时间定时换码：用户扫码后往往要过十几秒才在手机上点确认，
    // 中途换码会让确认结果落到旧会话上，表现为一直卡在「已扫码」。
    bool needNew = qrPng_.empty() || qrConsumed_;
    if (!needNew) {
        outPng = qrPng_;
        return true;
    }

    // 换码前清掉旧会话，避免 qrsig 串号
    auto kv = parseCookieMap(cookie_);
    kv.erase("qrsig");
    kv.erase("ptqrtoken");
    cookie_ = serializeCookieMap(kv);

    uint64_t now = GetTickCount64();
    std::string url = std::string("https://ssl.ptlogin2.qq.com/ptqrshow?appid=") + kAppId +
                      "&e=2&l=M&s=3&d=72&v=4&t=" + std::to_string(now) +
                      "&daid=" + kDaid + "&pt_3rd_aid=" + kApp3rd;

    HttpResult r;
    std::string ck = cookie_;
    std::string err;
    httpRequest(L"GET", url, std::string(), std::string(), ck, "https://xui.ptlogin2.qq.com/", r, &err);
    if (r.status != 200 || r.body.size() < 100) {
        outErr = "获取 QQ 登录二维码失败" + (err.empty() ? std::string() : ("（" + err + "）"));
        return false;
    }
    std::string sig;
    for (const auto& sc : r.setCookies) {
        auto one = parseCookieMap(sc.substr(0, sc.find(';')));
        auto it = one.find("qrsig");
        if (it != one.end()) sig = it->second;
        for (const auto& p : one) if (!p.second.empty()) kv[p.first] = p.second;
    }
    cookie_ = serializeCookieMap(kv);
    if (sig.empty()) {
        outErr = "未取到 QQ 二维码会话（qrsig）";
        return false;
    }

    qrSig_      = sig;
    qrPng_      = std::move(r.body);
    qrStampMs_  = now;
    qrConsumed_ = false;
    outPng = qrPng_;
    return true;
}

QrCheckResult QQMusicApi::qrCheck(const std::string& key, std::vector<std::string>& outSetCookies) {
    (void)key;
    QrCheckResult res;
    {
        // 已登录就直接回报成功：前端会继续轮询几次，不能每次重新跑一遍授权
        std::lock_guard<std::mutex> lk(mu_);
        if (loginReadyLocked()) {
            res.code = 803;
            res.message = "登录成功";
            res.nickname = "QQ音乐用户";
            qrConsumed_ = true;
            return res;
        }
    }
    std::string sig;
    {
        std::lock_guard<std::mutex> lk(mu_);
        sig = qrSig_;
    }
    if (sig.empty()) {
        res.code = 800;
        res.message = "二维码已失效，请刷新";
        return res;
    }

    std::string ts = std::to_string(GetTickCount64());
    std::string url = std::string("https://ssl.ptlogin2.qq.com/ptqrlogin?u1=") +
        urlEncode("https://graph.qq.com/oauth2.0/login_jump") +
        "&ptqrtoken=" + std::to_string(hash33(sig)) +
        "&ptredirect=1&h=1&t=1&g=1&from_ui=1&ptlang=2052&action=0-0-" + ts +
        "&js_ver=20102616&js_type=1&login_sig=&pt_uistyle=40&aid=" + kAppId +
        "&daid=" + kDaid + "&pt_3rd_aid=" + kApp3rd + "&has_onekey=1";

    std::string body, err;
    if (!call(url, std::string(), std::string(), body, &err)) {
        res.code = -1;
        res.message = err.empty() ? "查询扫码状态失败" : err;
        return res;
    }

    // ptuiCB('0','0','<url>','0','<msg>', '<nick>')
    std::vector<std::string> parts;
    {
        size_t pos = 0;
        while (true) {
            size_t q = body.find('\'', pos);
            if (q == std::string::npos) break;
            size_t q2 = body.find('\'', q + 1);
            if (q2 == std::string::npos) break;
            parts.push_back(body.substr(q + 1, q2 - q - 1));
            pos = q2 + 1;
        }
    }
    if (parts.size() < 2) {
        res.code = -1;
        res.message = "扫码状态返回异常";
        return res;
    }

    const std::string& st = parts[0];
    if (st == "66") { res.code = 801; res.message = "等待扫码"; return res; }
    if (st == "67") { res.code = 802; res.message = "已扫码，请在手机上确认"; return res; }
    if (st == "65") {
        {
            std::lock_guard<std::mutex> lk(mu_);
            qrConsumed_ = true;
        }
        res.code = 800;
        res.message = "二维码已失效，请刷新";
        return res;
    }
    if (st != "0") {
        res.code = -1;
        res.message = parts.size() > 4 ? parts[4] : "登录失败";
        return res;
    }

    // 第 3 段是 check_sig 地址。纯 HTTP 跟随后只能拿到 p_skey，
    // 而 oauth2.0/authorize 要求「来自带 CSRF 令牌的页面」，该令牌是服务端会话态，
    // 纯 HTTP 取不到（100046）。所以这一步交给系统自带的 Edge/Chrome 无窗口完成。
    std::string sigUrl = parts.size() > 2 ? parts[2] : std::string();
    if (sigUrl.empty()) {
        res.code = -1;
        res.message = "未取到登录跳转地址";
        return res;
    }

    std::string seed;
    {
        std::lock_guard<std::mutex> lk(mu_);
        seed = cookie_;
    }

    std::string browserCookie, browserErr;
    bool got = browserFetchQqCookies(sigUrl, seed, browserCookie, browserErr);
    if (got) {
        std::lock_guard<std::mutex> lk(mu_);
        cookie_ = serializeCookieMap(parseCookieMap(browserCookie));
        got = loginReadyLocked();
        if (!got) browserErr = "浏览器未返回有效的登录凭证";
    }

    bool ready = false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        ready = loginReadyLocked();
        qrConsumed_ = true;
    }
    if (!ready) {
        res.code = -1;
        res.message = browserErr.empty() ? "授权未完成，请重试" : browserErr;
        return res;
    }

    res.code = 803;
    res.message = "登录成功";
    res.nickname = parts.size() > 5 ? parts[5] : std::string();
    res.justLoggedIn = true;
    return res;
}

// ==================== 账号 ====================

AccountInfo QQMusicApi::getAccount() {
    AccountInfo acc;
    std::string uin, gtk;
    bool ready = false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        uin = uinLocked();
        gtk = gtkLocked();
        ready = loginReadyLocked();
    }
    if (!ready || uin.empty()) return acc;

    acc.loggedIn = true;
    try { acc.uid = std::stoll(uin); } catch (...) { acc.uid = 1; }
    acc.nickname = "QQ音乐用户";

    std::string body, err;
    std::string url = "https://c.y.qq.com/rsc/fcgi-bin/fcg_get_profile_homepage.fcg?cid=205360838&ct=20&userid=" +
                      uin + "&reqfrom=1&g_tk=" + gtk + "&format=json";
    if (call(url, std::string(), std::string(), body, &err)) {
        try {
            auto j = json::parse(body);
            if (j.contains("data") && j["data"].is_object() && j["data"].contains("creator")) {
                const auto& c = j["data"]["creator"];
                std::string nick = safeStr(c, "nick");
                std::string face = safeStr(c, "headpic");
                if (!nick.empty()) acc.nickname = nick;
                if (!face.empty()) {
                    if (face.rfind("http://", 0) == 0) face = "https://" + face.substr(7);
                    acc.avatarUrl = face;
                }
            }
        } catch (...) {}
    }
    if (acc.avatarUrl.empty()) {
        acc.avatarUrl = "https://q1.qlogo.cn/g?b=qq&nk=" + uin + "&s=100";
    }
    return acc;
}

// ==================== 歌单 ====================

std::vector<Playlist> QQMusicApi::headPlaylists(bool loggedIn) const {
    std::vector<Playlist> out;
    if (loggedIn) {
        out.push_back({"daily", "每日推荐歌曲", "", 30, true});
        out.push_back({"fm", "私人 FM", "", 0, true});
    }
    return out;
}

std::vector<Playlist> QQMusicApi::chartPlaylists() const {
    // 数量留空：榜单实际有多少首要等加载后才知道，不写死
    return {
        {"qq-toplist:26", "QQ音乐热歌榜", "", 0, true},
        {"qq-toplist:27", "QQ音乐新歌榜", "", 0, true},
        {"qq-toplist:62", "QQ音乐飙升榜", "", 0, true},
    };
}

std::vector<Playlist> QQMusicApi::getUserPlaylists(int64_t uid) {
    std::vector<Playlist> out;
    std::string uin;
    {
        std::lock_guard<std::mutex> lk(mu_);
        uin = uinLocked();
        if (uin.empty() && uid > 0) uin = std::to_string(uid);
    }
    if (uin.empty()) return out;

    auto addFrom = [&out](const json& data) {
        if (!data.is_object() || !data.contains("v_playlist")) return;
        const auto& arr = data["v_playlist"];
        if (!arr.is_array()) return;
        for (const auto& d : arr) {
            if (!d.is_object()) continue;
            int64_t tid = safeInt(d, "tid");
            if (tid <= 0) continue;
            Playlist pl;
            pl.id = "qq-diss:" + std::to_string(tid);
            pl.name = safeStr(d, "dirName");
            if (pl.name.empty()) pl.name = safeStr(d, "dissname");
            pl.coverUrl = safeStr(d, "picUrl");
            if (pl.coverUrl.empty()) pl.coverUrl = safeStr(d, "bigpicUrl");
            pl.trackCount = static_cast<int>(safeInt(d, "songNum"));
            if (pl.name.empty()) continue;
            bool dup = false;
            for (const auto& e : out) if (e.id == pl.id) { dup = true; break; }
            if (!dup) out.push_back(std::move(pl));
        }
    };

    // uin 必须传字符串，传数字会返回 10006
    struct Job { const char* module; const char* method; };
    const Job jobs[] = {
        {"music.musicasset.PlaylistBaseRead", "GetPlaylistByUin"},   // 自建歌单
        {"music.musicasset.PlaylistFavRead",  "GetPlaylistFavInfo"}, // 收藏的歌单
    };
    for (const auto& job : jobs) {
        json payload = {
            {"req_0", {{"module", job.module},
                       {"method", job.method},
                       {"param", {{"uin", uin}, {"sin", 0}, {"size", 30}}}}},
            {"comm", {{"uin", uin}, {"format", "json"}, {"ct", 24}, {"cv", 0}}}
        };
        std::string body, err;
        if (!musicu(payload.dump(), body, &err)) continue;
        try {
            auto j = json::parse(body);
            addFrom(j["req_0"]["data"]);
        } catch (...) {}
    }
    return out;
}

bool QQMusicApi::getPlaylistTracks(const std::string& playlistId, std::string& outName,
                                   std::vector<Track>& outTracks, std::string& outErr) {
    outTracks.clear();
    std::string uin;
    {
        std::lock_guard<std::mutex> lk(mu_);
        uin = uinLocked();
    }

    if (playlistId.rfind("qq-toplist:", 0) == 0) {
        std::string topid = playlistId.substr(11);
        outName = "QQ音乐榜单";
        // 该接口单次最多返回 50 首，一页一页往后翻，直到某页不足 50 首为止。
        // 不设固定目标数量：榜单有多少就取多少。
        const int kPage = 50;
        const int kPageGuard = 40;   // 兜底，防止接口异常时无限翻页
        for (int page = 0; page < kPageGuard; ++page) {
            int begin = page * kPage;
            std::string body, err;
            std::string url = "https://c.y.qq.com/v8/fcg-bin/fcg_v8_toplist_cp.fcg?topid=" + topid +
                              "&format=json&page=detail&type=top&song_begin=" + std::to_string(begin) +
                              "&song_num=" + std::to_string(kPage);
            if (!call(url, std::string(), std::string(), body, &err)) {
                if (outTracks.empty()) {
                    outErr = err.empty() ? "榜单加载失败" : err;
                    return false;
                }
                break;
            }
            int got = 0;
            try {
                auto j = json::parse(body);
                if (begin == 0 && j.contains("topinfo") && j["topinfo"].is_object()) {
                    std::string n = safeStr(j["topinfo"], "ListName");
                    if (!n.empty()) outName = n;
                }
                if (j.contains("songlist") && j["songlist"].is_array()) {
                    for (const auto& e : j["songlist"]) {
                        if (!e.is_object()) continue;
                        ++got;
                        Track t = e.contains("data") ? parseSongObject(e["data"]) : parseSongObject(e);
                        if (!t.sid.empty() && !t.title.empty()) outTracks.push_back(std::move(t));
                    }
                }
            } catch (...) {
                if (outTracks.empty()) { outErr = "解析榜单数据失败"; return false; }
                break;
            }
            if (got < kPage) break;   // 已经是最后一页
        }
        if (outTracks.empty()) { outErr = "榜单没有可播放的曲目"; return false; }
        return true;
    }

    if (playlistId.rfind("qq-diss:", 0) == 0) {
        std::string disstid = playlistId.substr(8);
        outName.clear();   // 由调用方用侧栏里的名字补
        json payload = {
            {"req_0", {{"module", "music.srfDissInfo.DissInfo"},
                       {"method", "CgiGetDiss"},
                       {"param", {{"disstid", std::stoll(disstid.empty() ? "0" : disstid)},
                                  {"tag", 1}, {"song_begin", 0}, {"song_num", 1000},
                                  {"userinfo", 1}, {"orderlist", 1}}}}},
            {"comm", {{"uin", uin}, {"format", "json"}, {"ct", 24}, {"cv", 0}}}
        };
        std::string body, err;
        if (!musicu(payload.dump(), body, &err)) {
            outErr = err.empty() ? "歌单加载失败" : err;
            return false;
        }
        try {
            auto j = json::parse(body);
            const auto& d = j["req_0"]["data"];
            std::string n = safeStr(d, "disstname");
            if (!n.empty()) outName = n;
            if (d.contains("songlist") && d["songlist"].is_array()) {
                for (const auto& s : d["songlist"]) {
                    Track t = parseSongObject(s);
                    if (!t.sid.empty() && !t.title.empty()) outTracks.push_back(std::move(t));
                }
            }
        } catch (...) {
            outErr = "解析歌单数据失败";
            return false;
        }
        if (outTracks.empty()) { outErr = "歌单没有可播放的曲目"; return false; }
        return true;
    }

    outErr = "不支持的歌单类型：" + playlistId;
    return false;
}

// ==================== 推荐 / FM ====================

bool QQMusicApi::getDailyRecommend(std::vector<Track>& outTracks, std::string& outErr) {
    outTracks.clear();
    std::string uin;
    {
        std::lock_guard<std::mutex> lk(mu_);
        uin = uinLocked();
    }
    if (uin.empty()) {
        outErr = "请先扫码登录 QQ 音乐";
        return false;
    }

    // 雷达推荐每页只给 5 首，翻几页凑成 20 首左右的队列
    std::string err;
    for (int page = 1; page <= 4; ++page) {
        json payload = {
            {"req_0", {{"module", "music.recommend.TrackRelationServer"},
                       {"method", "GetRadarSong"},
                       {"param", {{"Page", page}}}}},
            {"comm", {{"uin", uin}, {"format", "json"}, {"ct", 24}, {"cv", 0}}}
        };
        std::string body;
        if (!musicu(payload.dump(), body, &err)) break;
        size_t before = outTracks.size();
        try {
            auto j = json::parse(body);
            if (j.contains("req_0") && j["req_0"].contains("data")) {
                collectTracks(j["req_0"]["data"], outTracks);
            }
        } catch (...) { break; }
        if (outTracks.size() == before) break;   // 这页没有新歌，后面也不会有了
    }
    if (outTracks.empty()) {
        outErr = err.empty() ? "每日推荐暂时没有返回曲目（可能账号未开通该功能）" : err;
        return false;
    }
    return true;
}

bool QQMusicApi::getPersonalFM(std::vector<Track>& outTracks, std::string& outErr) {
    outTracks.clear();
    std::string uin;
    {
        std::lock_guard<std::mutex> lk(mu_);
        uin = uinLocked();
    }
    if (uin.empty()) {
        outErr = "请先扫码登录 QQ 音乐";
        return false;
    }

    // 私人电台每次只回几首，要连取多次才凑得出队列。
    // 以前是串行取 8 次，每次都得等一个网络往返，加起来好几秒；
    // 现在 8 次并发发出去，一轮网络往返就齐了。
    constexpr int kPages = 8;
    std::vector<std::string> bodies(kPages);
    std::vector<std::thread> workers;
    workers.reserve(kPages);
    for (int i = 0; i < kPages; ++i) {
        workers.emplace_back([this, i, &bodies, &uin]() {
            json payload = {
                {"req_0", {{"module", "music.radioProxy.MbTrackRadioSvr"},
                           {"method", "get_radio_track"},
                           {"param", {{"Page", i + 1}}}}},
                {"comm", {{"uin", uin}, {"format", "json"}, {"ct", 24}, {"cv", 0}}}
            };
            std::string body, err;
            if (musicu(payload.dump(), body, &err)) bodies[i] = std::move(body);
        });
    }
    for (auto& t : workers) t.join();

    for (int i = 0; i < kPages; ++i) {
        if (bodies[i].empty()) continue;
        try {
            auto j = json::parse(bodies[i]);
            if (j.contains("req_0") && j["req_0"].contains("data")) {
                collectTracks(j["req_0"]["data"], outTracks);
            }
        } catch (...) {}
    }

    if (!outTracks.empty()) return true;
    return getDailyRecommend(outTracks, outErr);
}

// ==================== 搜索 ====================

bool QQMusicApi::searchSongs(const std::string& query, std::vector<Track>& outTracks, std::string& outErr) {
    outTracks.clear();
    if (query.empty()) return true;
    std::string uin;
    {
        std::lock_guard<std::mutex> lk(mu_);
        uin = uinLocked();
    }

    json payload = {
        {"req_0", {{"module", "music.search.SearchCgiService"},
                   {"method", "DoSearchForQQMusicDesktop"},
                   {"param", {{"search_type", 0}, {"query", query},
                              {"page_num", 1}, {"num_per_page", 30}}}}},
        // 搜索模块要求 ct=11，其它模块用 24；这里单独指定
        {"comm", {{"uin", uin.empty() ? "0" : uin}, {"format", "json"}, {"ct", 11}, {"cv", 0}}}
    };
    std::string body, err;
    if (!musicu(payload.dump(), body, &err)) {
        outErr = err.empty() ? "搜索失败" : err;
        return false;
    }
    try {
        auto j = json::parse(body);
        const auto& d = j["req_0"]["data"];
        if (d.contains("body") && d["body"].is_object() && d["body"].contains("song")) {
            const auto& sg = d["body"]["song"];
            if (sg.contains("list") && sg["list"].is_array()) {
                for (const auto& s : sg["list"]) {
                    Track t = parseSongObject(s);
                    if (!t.sid.empty() && !t.title.empty()) outTracks.push_back(std::move(t));
                }
            }
        }
    } catch (...) {
        outErr = "解析搜索结果失败";
        return false;
    }
    return true;
}

// ==================== 取流 ====================

bool QQMusicApi::getSongUrl(const std::string& songKey, int qualityLevel, std::string& outUrl,
                            int64_t& outDurMs, std::string& outType, std::string& outErr) {
    outUrl.clear();
    outDurMs = 0;
    outType = "mp3";
    if (songKey.empty()) { outErr = "曲目标识无效"; return false; }

    std::string uin;
    {
        std::lock_guard<std::mutex> lk(mu_);
        uin = uinLocked();
    }
    if (uin.empty()) uin = "0";

    // 1) 取歌曲详情：media_mid 才是 CDN 上的真实文件名，songmid 不是。
    //    get_song_detail_yqq 已经改版（只返回 info 元数据），改用 CgiGetTrackInfo。
    std::string body, err;
    json detail = {
        {"req_0", {{"module", "music.trackInfo.UniformRuleCtrl"},
                   {"method", "CgiGetTrackInfo"},
                   {"param", {{"types", json::array({0})},
                              {"mids", json::array({songKey})}}}}},
        {"comm", {{"uin", uin}, {"format", "json"}, {"ct", 24}, {"cv", 0}}}
    };
    std::string mediaMid;
    int payPlay = -1;   // 1 = 该曲目要求会员/付费
    if (musicu(detail.dump(), body, &err)) {
        try {
            auto j = json::parse(body);
            const auto& tr = j["req_0"]["data"]["tracks"];
            if (tr.is_array() && !tr.empty()) {
                const auto& ti = tr[0];
                if (ti.contains("file") && ti["file"].is_object()) mediaMid = safeStr(ti["file"], "media_mid");
                outDurMs = safeInt(ti, "interval") * 1000;
                if (ti.contains("pay") && ti["pay"].is_object()) payPlay = static_cast<int>(safeInt(ti["pay"], "pay_play"));
            }
        } catch (...) {}
    }
    if (mediaMid.empty()) mediaMid = songKey;   // 兜底：部分老歌两者相同

    // 已经确认当前账号没有会员，遇到付费曲目就不必再请求 vkey 了
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (noVip_ && payPlay == 1) {
            outErr = "该曲目需要 QQ 音乐会员才能播放";
            return false;
        }
    }

    // 2) 按音质优先级取 vkey，高音质拿不到就往下退
    bool highOk;
    {
        std::lock_guard<std::mutex> lk(mu_);
        highOk = highTierOk_;
    }
    struct Qual { int level; const char* prefix; const char* ext; int songtype; };
    Qual order[4];
    int n = 0;
    if (qualityLevel == QUAL_LOSSLESS) {
        if (highOk) order[n++] = {QUAL_LOSSLESS, "F000", ".flac", 1};
        if (highOk) order[n++] = {QUAL_EXHIGH,   "M800", ".mp3",  0};
        order[n++] = {QUAL_STANDARD, "M500", ".mp3",  0};
        order[n++] = {QUAL_STANDARD, "C400", ".m4a",  0};
    } else if (qualityLevel == QUAL_EXHIGH) {
        if (highOk) order[n++] = {QUAL_EXHIGH,   "M800", ".mp3",  0};
        order[n++] = {QUAL_STANDARD, "M500", ".mp3",  0};
        order[n++] = {QUAL_STANDARD, "C400", ".m4a",  0};
    } else {
        order[n++] = {QUAL_STANDARD, "M500", ".mp3",  0};
        order[n++] = {QUAL_STANDARD, "C400", ".m4a",  0};
    }

    std::string lastErr = "该曲目暂无可用音源（可能版权受限）";
    for (int i = 0; i < n; ++i) {
        std::string filename = std::string(order[i].prefix) + mediaMid + order[i].ext;
        json vk = {
            {"req_0", {{"module", "vkey.GetVkeyServer"},
                       {"method", "CgiGetVkey"},
                       {"param", {{"guid", fixedGuid()},
                                  {"songmid", json::array({songKey})},
                                  {"songtype", json::array({order[i].songtype})},
                                  {"filename", json::array({filename})},
                                  {"uin", uin},
                                  {"loginflag", 1},
                                  {"platform", "20"}}}}},
            {"comm", {{"uin", uin}, {"format", "json"}, {"ct", 24}, {"cv", 0}}}
        };
        std::string vbody;
        if (!musicu(vk.dump(), vbody, &err)) continue;
        try {
            auto j = json::parse(vbody);
            const auto& d = j["req_0"]["data"];
            if (d.contains("midurlinfo") && d["midurlinfo"].is_array() && !d["midurlinfo"].empty()) {
                const auto& mi = d["midurlinfo"][0];
                std::string purl = safeStr(mi, "purl");
                if (!purl.empty()) {
                    outUrl = std::string(kAudioCdn) + purl;
                    outType = (order[i].ext[0] == '.' ? order[i].ext + 1 : order[i].ext);
                    if (order[i].level >= QUAL_EXHIGH) {
                        std::lock_guard<std::mutex> lk(mu_);
                        highTierMiss_ = 0;
                    }
                    return true;
                }
                int64_t code = safeInt(mi, "result");
                // 104003 = 需要会员；104009 = 登录态无效；101404 = 没有这个文件
                if (code == 104003) lastErr = "该曲目需要 QQ 音乐会员才能播放";
                else if (code == 101404) lastErr = "该曲目暂无可用音源";
                else if (code == 104009) lastErr = "QQ 音乐登录状态已失效，请重新扫码";
                // 连续多首拿不到高音质就降级探测，避免每首都白发一次请求
                if (code == 104003) {
                    std::lock_guard<std::mutex> lk(mu_);
                    if (order[i].level >= QUAL_EXHIGH) {
                        if (highTierOk_ && ++highTierMiss_ >= 3) highTierOk_ = false;
                    } else {
                        // 连标准音质都判会员，说明账号确实不是会员
                        if (!noVip_ && ++payMiss_ >= 3) noVip_ = true;
                    }
                }
            }
        } catch (...) {}
    }

    outErr = lastErr;
    return false;
}

// ==================== 歌词 ====================

bool QQMusicApi::getLyric(const std::string& songKey, std::string& outLrc, std::string& outTr, std::string& outErr) {
    outLrc.clear();
    outTr.clear();
    if (songKey.empty()) return false;

    std::string uin;
    {
        std::lock_guard<std::mutex> lk(mu_);
        uin = uinLocked();
    }
    json payload = {
        {"req_0", {{"module", "music.musichallSong.PlayLyricInfo"},
                   {"method", "GetPlayLyricInfo"},
                   {"param", {{"songMID", songKey}, {"songID", 0}}}}},
        {"comm", {{"uin", uin.empty() ? "0" : uin}, {"format", "json"}, {"ct", 24}, {"cv", 0}}}
    };
    std::string body, err;
    if (!musicu(payload.dump(), body, &err)) {
        outErr = err.empty() ? "获取歌词失败" : err;
        return false;
    }
    try {
        auto j = json::parse(body);
        const auto& d = j["req_0"]["data"];
        std::string lrc = safeStr(d, "lyric");
        std::string tr  = safeStr(d, "trans");
        // QQ 返回的是 base64；解码失败就按原文处理
        std::string dec = base64Decode(lrc);
        outLrc = (!dec.empty() && dec.find('[') != std::string::npos) ? dec : lrc;
        std::string decTr = base64Decode(tr);
        outTr = (!decTr.empty() && decTr.find('[') != std::string::npos) ? decTr : tr;
        return true;
    } catch (...) {
        outErr = "解析歌词失败";
        return false;
    }
}

// ==================== 下载 ====================

bool QQMusicApi::downloadToFile(const std::string& url, const std::wstring& destPath, size_t maxBytes) {
    return httpDownload(url, destPath, maxBytes, L"https://y.qq.com/");
}

}  // namespace radio
