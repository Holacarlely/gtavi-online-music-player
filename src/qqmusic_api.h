#pragma once

#include "music_provider.h"
#include "radio_engine.h"

#include <mutex>
#include <string>
#include <vector>

namespace radio {

// QQ 音乐后端。
// 与网易云共用同一套界面与播放流程，差异仅在于：二维码由服务端直接给图、曲目用字符串 mid。
class QQMusicApi : public IMusicApi {
public:
    QQMusicApi() = default;
    ~QQMusicApi() override = default;

    const char* id() const override { return "qq"; }
    const char* displayName() const override { return "QQ音乐"; }
    const char* cookieHint() const override { return "uin=...; qm_keyst=...; qqmusic_key=..."; }
    const wchar_t* referer() const override { return L"https://y.qq.com/"; }

    void setCookie(const std::string& cookieStr) override;
    std::string getCookie() const override;
    void mergeSetCookies(const std::vector<std::string>& setCookieHeaders) override;

    bool qrCreateKey(std::string& outKey, std::string& outErr) override;
    bool qrUsesImage() const override { return true; }
    bool qrImagePng(const std::string& key, std::string& outPng, std::string& outErr) override;
    QrCheckResult qrCheck(const std::string& key, std::vector<std::string>& outSetCookies) override;

    AccountInfo getAccount() override;
    std::vector<Playlist> getUserPlaylists(int64_t uid) override;
    std::vector<Playlist> headPlaylists(bool loggedIn) const override;
    std::vector<Playlist> chartPlaylists() const override;
    bool getPlaylistTracks(const std::string& playlistId, std::string& outName, std::vector<Track>& outTracks, std::string& outErr) override;
    bool getDailyRecommend(std::vector<Track>& outTracks, std::string& outErr) override;
    bool getPersonalFM(std::vector<Track>& outTracks, std::string& outErr) override;
    bool searchSongs(const std::string& query, std::vector<Track>& outTracks, std::string& outErr) override;
    bool getSongUrl(const std::string& songKey, int qualityLevel, std::string& outUrl, int64_t& outDurMs, std::string& outType, std::string& outErr) override;
    bool getLyric(const std::string& songKey, std::string& outLrc, std::string& outTr, std::string& outErr) override;

    bool downloadToFile(const std::string& url, const std::wstring& destPath, size_t maxBytes = 64u << 20) override;

private:
    // 带 Cookie 的请求，自动把 Set-Cookie 合并回本地
    bool call(const std::string& url, const std::string& body, const std::string& contentType,
              std::string& outBody, std::string* outErr, int* outStatus = nullptr);
    // 跟随 302 链（登录链路需要）
    bool follow(const std::string& url, int maxHops, std::string& outBody, std::string* outErr);
    bool musicu(const std::string& payload, std::string& outBody, std::string* outErr);

    std::string uinLocked() const;
    std::string gtkLocked() const;
    bool loginReadyLocked() const;

    mutable std::mutex mu_;
    std::string cookie_;

    // 二维码会话（服务端持有，前端只拿图）
    std::string qrSig_;
    std::string qrPng_;
    uint64_t    qrStampMs_ = 0;
    bool        qrConsumed_ = false;

    // 高音质权限探测：连续几首拿不到 320k 就认为账号没这个权限，
    // 之后直接跳过，省掉每首歌一次无用的 vkey 请求。
    int highTierMiss_ = 0;
    bool highTierOk_ = true;

    // 会员探测：连续几首标准音质都被判「需要会员」，说明当前账号不是会员，
    // 之后遇到标记为付费的曲目直接跳过，不再请求 vkey。
    int payMiss_ = 0;
    bool noVip_ = false;
};

}  // namespace radio
