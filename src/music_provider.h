#pragma once

// 音乐后端抽象层。
// 网易云与 QQ 音乐共用同一套播放/歌单/歌词/登录流程，差异全部收敛到这里：
//   - 二维码：网易云返回一段文本（前端编成二维码），QQ 直接返回 PNG
//   - 曲目标识：网易云用数字 id，QQ 用字符串 mid —— 统一走 Track::sid
//   - 接口地址与返回结构：各后端自行解析
// RadioEngine 只依赖本接口，不感知具体后端。

#include "radio_engine.h"

#include <string>
#include <vector>

namespace radio {

enum Provider {
    PROV_NETEASE = 0,
    PROV_QQ      = 1,
};

class IMusicApi {
public:
    virtual ~IMusicApi() = default;

    // ---- 元信息 ----
    virtual const char* id() const = 0;            // "netease" / "qq"，用于日志与配置
    virtual const char* displayName() const = 0;   // 界面显示名
    virtual const char* cookieHint() const = 0;    // 手填 Cookie 时的占位提示
    virtual const wchar_t* referer() const = 0;    // 下载音源时的 Referer

    // ---- 登录态 ----
    virtual void setCookie(const std::string& cookieStr) = 0;
    virtual std::string getCookie() const = 0;
    virtual void mergeSetCookies(const std::vector<std::string>& setCookieHeaders) = 0;

    // ---- 扫码登录 ----
    virtual bool qrCreateKey(std::string& outKey, std::string& outErr) = 0;
    // true = 二维码由服务端直接给图（QQ）；false = 前端把 qrText() 编成二维码（网易云）
    virtual bool qrUsesImage() const { return false; }
    virtual std::string qrText(const std::string& key) const { return std::string(); }
    virtual bool qrImagePng(const std::string& key, std::string& outPng, std::string& outErr) {
        (void)key; (void)outPng; (void)outErr;
        return false;
    }
    virtual QrCheckResult qrCheck(const std::string& key, std::vector<std::string>& outSetCookies) = 0;

    // ---- 数据 ----
    virtual AccountInfo getAccount() = 0;
    virtual std::vector<Playlist> getUserPlaylists(int64_t uid) = 0;
    // 内置歌单分两段插入：head 在用户歌单之前，chart 在其后
    virtual std::vector<Playlist> headPlaylists(bool loggedIn) const = 0;
    virtual std::vector<Playlist> chartPlaylists() const = 0;
    virtual bool getPlaylistTracks(const std::string& playlistId, std::string& outName,
                                   std::vector<Track>& outTracks, std::string& outErr) = 0;
    virtual bool getDailyRecommend(std::vector<Track>& outTracks, std::string& outErr) = 0;
    virtual bool getPersonalFM(std::vector<Track>& outTracks, std::string& outErr) = 0;
    virtual bool searchSongs(const std::string& query, std::vector<Track>& outTracks, std::string& outErr) = 0;

    // songKey 即 Track::sid
    virtual bool getSongUrl(const std::string& songKey, int qualityLevel, std::string& outUrl,
                            int64_t& outDurMs, std::string& outType, std::string& outErr) = 0;
    virtual bool getLyric(const std::string& songKey, std::string& outLrc, std::string& outTr,
                          std::string& outErr) = 0;

    virtual bool downloadToFile(const std::string& url, const std::wstring& destPath,
                                size_t maxBytes = 64u << 20) = 0;
};

// 按 Provider 创建实例；调用方负责 delete
IMusicApi* createProvider(int provider);

}  // namespace radio
