#pragma once

#include "music_provider.h"
#include "radio_engine.h"
#include <mutex>
#include <string>
#include <vector>

namespace radio {

class NetEaseApi : public IMusicApi {
public:
    // ---- IMusicApi ----
    const char* id() const override { return "netease"; }
    const char* displayName() const override { return "网易云音乐"; }
    const char* cookieHint() const override { return "MUSIC_U=...; __csrf=..."; }
    const wchar_t* referer() const override { return L"https://music.163.com/"; }

    void setCookie(const std::string& cookieStr) override;
    std::string getCookie() const override;
    void mergeSetCookies(const std::vector<std::string>& setCookieHeaders) override;

    bool qrCreateKey(std::string& outKey, std::string& outErr) override;
    bool qrUsesImage() const override { return false; }
    std::string qrText(const std::string& key) const override;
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
    // 拉取歌词：outLrc 原文（带 [mm:ss.xx] 时间戳），outTr 翻译（可能为空）
    bool getLyric(const std::string& songKey, std::string& outLrc, std::string& outTr, std::string& outErr) override;

    bool downloadToFile(const std::string& url, const std::wstring& destPath, size_t maxBytes = 64u << 20) override;

private:
    bool postForm(const std::wstring& path, const std::string& formBody,
                  std::string& outBody, std::vector<std::string>* outSetCookies = nullptr,
                  std::string* outErr = nullptr);

    mutable std::mutex mu_;
    std::string cookie_;
};

std::string utf8FromWide(const std::wstring& w);
std::wstring wideFromUtf8(const std::string& s);
std::string urlEncode(const std::string& s);

}  // namespace radio
