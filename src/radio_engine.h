#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace radio {

// ---- 版本标识 --------------------------------------------------------------------------------------------------------
// 上游原版为 VideoStarVox/gtavi-netease-radio v0.1.0；
// 本分支（CYBERLEEK 改版）修复歌单解析/200 首上限，新增歌词、悬浮窗显示模式等，故单独编号并加后缀以示区分。
inline constexpr const char* kVersion     = "0.3.6";
inline constexpr const char* kForkTag     = "CYBERLEEK";
inline constexpr const char* kVersionTag  = "v0.3.6-CYBERLEEK";
inline constexpr const char* kForkLabel   = "CYBERLEEK 增强版";
inline constexpr const char* kMaintainer  = "Carlely";

// 保留键：菜单确认/返回用，禁止绑成热键，否则菜单会失灵
inline bool isReservedHotkeyVk(int vk) {
    return vk == 0x0D   // Enter
        || vk == 0x08   // Backspace
        || vk == 0x1B;  // Esc
}

enum TriggerMode {
    TRIG_RADIO_OFF   = 0,  // 关闭游戏电台时播放
    TRIG_ON_DEMAND   = 1,  // ON DEMAND 频道播放
    TRIG_ANY_VEHICLE = 2,  // 任意载具内播放
    TRIG_MANUAL_ONLY = 3,  // 仅手动播放
};

enum PlayMode {
    MODE_LIST_LOOP   = 0,  // 列表循环
    MODE_SHUFFLE     = 1,  // 随机播放
    MODE_SINGLE_LOOP = 2,  // 单曲循环
};

enum QualityLevel {
    QUAL_STANDARD = 0,  // 标准 128k
    QUAL_EXHIGH   = 1,  // 极高 320k
    QUAL_LOSSLESS = 2,  // 无损 FLAC
};

enum PadMode {
    PAD_OFF      = 0,
    PAD_RS_DPAD  = 1,  // 右摇杆按下 + 十字键
    PAD_AX       = 2,  // A 播放暂停 / X 下一首
};

enum CardMode {
    CARD_OFF     = 0,  // 关闭
    CARD_EVENT   = 1,  // 切歌 / 上车时显示，8 秒淡出
    CARD_VEHICLE = 2,  // 载具内保持显示
    CARD_FOOT    = 3,  // 非载具（步行/跑步）时保持显示
    CARD_ALWAYS  = 4,  // 始终显示
};

enum LyricMode {
    LYRIC_OFF   = 0,   // 不显示
    LYRIC_CARD  = 1,   // 卡片内三行
    LYRIC_PANEL = 2,   // 独立面板三行
};

struct LyricLine {
    int64_t     tMs = 0;
    std::string text;
    std::string tr;    // 翻译（可能为空）
};

struct Track {
    int64_t     id = 0;        // 网易云数字 ID（QQ 曲目为 0）
    std::string sid;           // 后端内的唯一标识：网易云为 id 的字符串，QQ 为 songmid
    std::string title;
    std::string artist;
    std::string album;
    std::string coverUrl;
    int64_t     durationMs = 0;
};

struct Playlist {
    std::string id;        // numeric playlist ID, or "daily", "fm", "hot", "new", "soar"
    std::string name;
    std::string coverUrl;
    int         trackCount = 0;
    bool        isSpecial = false;
};

struct AccountInfo {
    bool        loggedIn = false;
    int64_t     uid = 0;
    std::string nickname;
    std::string avatarUrl;
    int         vipType = 0;
};

struct QrCheckResult {
    int         code = 0;  // 800 expired, 801 waiting, 802 confirming, 803 success
    std::string message;
    std::string nickname;
    std::string avatarUrl;
    // 只有「这次轮询刚好完成登录」才为 true；之后前端继续轮询也会返回 803，
    // 但这里必须是 false，否则会反复保存 Cookie、反复拉账号信息。
    bool        justLoggedIn = false;
};

struct Config {
    bool enabled      = true;
    int  provider     = 0;    // 0=网易云音乐 1=QQ音乐
    int  triggerMode  = TRIG_RADIO_OFF;
    int  playMode     = MODE_LIST_LOOP;
    int  quality      = QUAL_EXHIGH;
    int  volume       = 70;
    bool pauseOnExit  = true;
    int  padMode      = PAD_RS_DPAD;
    // 手柄呼出菜单的组合键，存「按钮编号」（0..16，见 standalone_asi.cpp 的 kPadBtnNames）：
    //   padMenuMod = 0  不要求修饰键，触发键单按即可呼出
    //   padMenuKey = 0  关闭手柄呼出菜单（键盘热键不受影响）
    //   两者相同      等价于单键触发
    int  padMenuMod   = 10;   // RB
    int  padMenuKey   = 3;    // 十字键左
    int  cardMode     = CARD_EVENT;
    int  cardPos      = 0;    // 0..5
    int  cardNudgeX   = 0;    // -50..50
    int  cardNudgeY   = 0;    // -50..50
    int  cardSize     = 100;  // 50..200
    int  lyricMode    = LYRIC_CARD;  // 0 关 / 1 卡片内 / 2 独立面板
    // —— 卡片内歌词（独立一套） ——
    int  lyricAlignCard   = 0;    // 0 居中 / 1 靠左 / 2 靠右
    int  lyricFontSizeCard = 100; // 50..200（%）
    int  lyricCardPos = 0;        // 相对播放器：0 下方 / 1 上方
    // —— 独立歌词面板（独立一套） ——
    int  lyricAlignPanel  = 0;    // 0 居中 / 1 靠左 / 2 靠右
    int  lyricFontSizePanel = 100;// 50..200（%）
    int  lyricPos     = -1;   // -1=跟随悬浮窗；0..5=固定停靠位
    int  lyricSize    = 100;  // 50..200
    bool lyricTranslate = true;      // 显示翻译（两套共用）
    bool hideInCutscene = true;  // 过场动画时隐藏
    bool hideWhenPaused = true;  // 游戏暂停菜单时隐藏
    // —— 热键：VK 码 + 修饰键掩码（1=Alt 2=Ctrl 4=Shift） ——
    int  hkMenuVk  = 0x74, hkMenuMod = 0;   // F5
    int  hkPlayVk  = 'P',  hkPlayMod = 1;   // Alt+P
    int  hkNextVk  = 0x27, hkNextMod = 1;   // Alt+→
    int  hkPrevVk  = 0x25, hkPrevMod = 1;   // Alt+←
    int  webPort      = 16380;
    std::string lastPlaylistId = "daily";
};
struct Snapshot {
    bool        playing = false;
    bool        paused  = false;
    bool        userPaused = false;  // 用户手动暂停（上车联动不应自动续播）
    bool        loading = false;
    bool        hasTrack = false;
    Track       currentTrack;
    int         currentIndex = -1;
    int         queueSize = 0;
    std::string currentPlaylistId;
    std::string currentPlaylistName;
    int64_t     posMs = 0;
    int64_t     durMs = 0;
    uint64_t    stampMs = 0;
    std::string artPath;      // local rounded cover PNG path (UTF-8)
    std::string bgPath;       // local blurred glass background PNG path (UTF-8)
    std::string statusHint;   // human-readable Chinese status/error hint
    AccountInfo account;
    Config      config;
    int         activeWebPort = 16380;
    bool        inCar = false;
    int         gameRadioIndex = -999;   // 车内电台索引，-999 表示未采样
    std::string gameRadioText = "未进入载具";

    // 歌词（三行滚动：上一句 / 当前句 / 下一句）
    bool        hasLyric = false;
    bool        lyricLoading = false;
    std::string lyricPrev;
    std::string lyricCur;
    std::string lyricNext;
    std::string lyricTrCur;   // 当前句翻译
};

// Global singleton engine shared by standalone ASI + built-in HTTP web server + standalone Web login tool.
class RadioEngine {
public:
    static RadioEngine& instance();

    // dataDir: e.g. "<Larp>\mods\NetEaseRadio\" (UTF-8). Creates dir, loads cookie.txt & config.ini, starts workers.
    void start(const std::string& dataDir, bool startAudio = true);
    void stop();
    // 热重载接管：由 worker 线程自己收尾（音频 / 网页 / 队列），不能调 stop()，
    // 否则等于让 worker join 自己。
    void shutdownFromWorker();
    // 已被新副本接管的旧实例。脚本若再被调用，应当立刻返回，不要再画一份菜单。
    bool isRetired() const;

    std::string dataDir() const;
    std::string cacheDir() const;
    void log(const std::string& msg);

    // 手动清空缓存目录（封面 + 音频），跳过正在播放的那个音频文件。返回释放的字节数。
    uint64_t clearCache();
    // 缓存当前占用（封面 / 音频 / 总计），供网页控制台显示
    void cacheUsage(uint64_t& artBytes, uint64_t& audioBytes, uint64_t& totalBytes);

    // Toast hook for in-game notifications
    using ToastFn = void(*)(const char* utf8);
    void setToastCallback(ToastFn fn);
    void notify(const std::string& utf8);

    // Game state fed from ViceHook script fiber
    void setGameState(bool inCar, const std::string& radioText, int radioIndex = -999);
    void setActiveWebPort(int port);

    // 后端切换（0=网易云音乐 1=QQ音乐），切换后重载 cookie 与歌单
    int  getProvider() const;
    void setProvider(int provider);
    // 该后端是否存过登录信息（用于切换时判断要不要弹扫码页面）
    bool hasSavedLogin(int provider) const;

    // Account & QR login
    bool qrCreate(std::string& outKey, std::string& outUrl, std::string& outErr);
    // true 表示二维码由服务端直接给 PNG（QQ），前端用 /api/qr/png 取图
    bool qrUsesImage() const;
    bool qrImage(const std::string& key, std::string& outPng, std::string& outErr);
    QrCheckResult qrCheck(const std::string& key);
    bool setRawCookie(const std::string& rawCookie, std::string& outErr);
    void logout();
    void refreshAccountAsync();

    // Playlists & Search
    std::vector<Playlist> getPlaylists();
    std::vector<Track>    getQueue();
    // 分页取队列：上千首的歌单不必每次请求都整队复制一遍，只拷这一页需要的部分
    void getQueuePage(int offset, int limit, std::vector<Track>& outTracks, int& outTotal);
    void loadPlaylistAsync(const std::string& playlistId, bool autoPlay = true);
    void playTrackAt(int index);
    void playSingleTrack(const Track& t);
    std::vector<Track> searchSongs(const std::string& query, std::string& outErr);

    // Playback controls
    void play();
    void pause();
    void togglePlayPause();
    void playByUser();    // 用户主动播放：清除「手动暂停」标记
    void pauseByUser();   // 用户主动暂停：置「手动暂停」标记，自动联动不再续播
    void next(bool fromAutoEnd = false);
    void prev();

    // Config mutations (auto-saved to config.ini)
    Config getConfig();
    void updateConfig(const Config& cfg);
    void setVolume(int pct);
    void setPlayMode(int mode);
    void setQuality(int qual);

    // Snapshot for UI & Web API
    Snapshot getSnapshot();
    const char* iconPath(int idx);  // 0=play, 1=pause, 2=prev, 3=next

private:
    RadioEngine() = default;
    void loadConfig();
    void saveConfig(const Config& cfg);
    void loadCookieFile();
    void saveCookieFile(const std::string& cookie);
    void refreshAccountLocked();
    void loadPlaylistSync(const std::string& playlistId, bool autoPlay);
    void startTrackSync(int index, bool autoPlay, int hopCount);
    void ensureLyricFor(const std::string& sid);   // 按需拉取当前曲目歌词（内存缓存）
    void workerLoop();
};

}  // namespace radio
