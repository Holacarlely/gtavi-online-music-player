#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifndef WINVER
#define WINVER 0x0A00
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <queue>
#include <random>
#include <sstream>
#include <thread>

#include "audio_player.h"
#include "music_provider.h"
#include "netease_api.h"
#include "radio_engine.h"
#include "web_server.h"

namespace radio {

// ---- LRC 解析 --------------------------------------------------------------------------------------------------------

// 解析 "[mm:ss.xx]" 时间戳，i 指向 '['，成功后 i 移到 ']' 之后
static bool parseLrcStamp(const std::string& s, size_t& i, int64_t& outMs) {
    if (i >= s.size() || s[i] != '[') return false;
    size_t j = i + 1;
    size_t st = j;
    while (j < s.size() && s[j] >= '0' && s[j] <= '9') ++j;
    if (j == st) return false;
    int mm = atoi(s.substr(st, j - st).c_str());
    if (j >= s.size() || s[j] != ':') return false;
    ++j; st = j;
    while (j < s.size() && s[j] >= '0' && s[j] <= '9') ++j;
    if (j == st) return false;
    int ss = atoi(s.substr(st, j - st).c_str());
    int frac = 0, digits = 0;
    if (j < s.size() && (s[j] == '.' || s[j] == ':')) {
        ++j; st = j;
        while (j < s.size() && s[j] >= '0' && s[j] <= '9') ++j;
        std::string f = s.substr(st, j - st);
        digits = static_cast<int>(f.size());
        frac = atoi(f.c_str());
    }
    if (j >= s.size() || s[j] != ']') return false;
    ++j;
    int64_t ms = frac;
    for (int k = digits; k < 3; ++k) ms *= 10;     // 两位小数 → 毫秒
    for (int k = digits; k > 3; --k) ms /= 10;
    outMs = static_cast<int64_t>(mm) * 60000 + static_cast<int64_t>(ss) * 1000 + ms;
    i = j;
    return true;
}

static std::string trimCopy(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}

// 把带时间戳的歌词文本拆成 {时间, 文本, 翻译} 列表，按时间排序
static std::vector<LyricLine> parseLrc(const std::string& lrc, const std::string& tr) {
    std::map<int64_t, std::string> trMap;
    auto collect = [](const std::string& src, std::vector<std::pair<int64_t, std::string>>& out) {
        size_t p = 0;
        while (p < src.size()) {
            size_t e = src.find('\n', p);
            if (e == std::string::npos) e = src.size();
            std::string line = src.substr(p, e - p);
            p = e + 1;
            size_t i = 0;
            std::vector<int64_t> stamps;
            int64_t t = 0;
            while (i < line.size() && parseLrcStamp(line, i, t)) stamps.push_back(t);
            if (stamps.empty()) continue;
            std::string text = trimCopy(line.substr(i));
            for (int64_t x : stamps) out.emplace_back(x, text);
        }
    };

    std::vector<std::pair<int64_t, std::string>> trItems;
    collect(tr, trItems);
    for (auto& kv : trItems) trMap[kv.first] = kv.second;

    std::vector<std::pair<int64_t, std::string>> items;
    collect(lrc, items);
    std::stable_sort(items.begin(), items.end(),
                     [](const std::pair<int64_t, std::string>& a, const std::pair<int64_t, std::string>& b) {
                         return a.first < b.first;
                     });

    std::vector<LyricLine> out;
    out.reserve(items.size());
    for (auto& kv : items) {
        LyricLine L;
        L.tMs = kv.first;
        L.text = kv.second;
        auto it = trMap.find(kv.first);
        if (it != trMap.end()) L.tr = it->second;
        // 网易云会为间奏 / 开头插入空文本行，直接丢掉：空行留着会让面板闪成一片空白，
        // 丢掉后间奏期间会自然停留在上一句，符合常见播放器的表现。
        if (L.text.empty() && L.tr.empty()) continue;
        out.push_back(std::move(L));
    }
    return out;
}

namespace {

// 缓存上限：封面 100MB、音频 400MB，超过都按最久未用淘汰，只删超出部分
constexpr uint64_t kArtCacheMaxBytes   = 100ull * 1024 * 1024;
constexpr uint64_t kAudioCacheMaxBytes = 400ull * 1024 * 1024;

void ensureDirTree(const std::wstring& dir) {
    if (dir.empty()) return;
    size_t pos = 0;
    if (dir.size() >= 2 && dir[1] == L':') pos = 3;
    while ((pos = dir.find(L'\\', pos)) != std::wstring::npos) {
        CreateDirectoryW(dir.substr(0, pos).c_str(), nullptr);
        ++pos;
    }
    CreateDirectoryW(dir.c_str(), nullptr);
}

// 把文件的最后写入时间刷成"现在"，让缓存淘汰能按最近使用排序
void touchFile(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    SYSTEMTIME st{};
    FILETIME ft{};
    GetSystemTime(&st);
    SystemTimeToFileTime(&st, &ft);
    SetFileTime(h, nullptr, nullptr, &ft);
    CloseHandle(h);
}

// 缓存目录里指定前缀的文件超过上限时，从最久未使用的开始删，只删超出部分。
// 删除失败（文件正被播放器占用）就跳过，不会中断。
uint64_t pruneByPrefix(const std::wstring& dir, const wchar_t* prefix, uint64_t maxBytes) {
    if (dir.empty()) return 0;
    struct Item {
        std::wstring path;
        uint64_t size;
        FILETIME ft;
    };
    std::vector<Item> items;
    uint64_t total = 0;
    WIN32_FIND_DATAW fd{};
    HANDLE hf = FindFirstFileW((dir + prefix + L"*").c_str(), &fd);
    if (hf == INVALID_HANDLE_VALUE) return 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        Item it;
        it.path = dir + fd.cFileName;
        it.size = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
        it.ft = fd.ftLastWriteTime;
        total += it.size;
        items.push_back(std::move(it));
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);
    if (total <= maxBytes) return 0;

    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) {
        return CompareFileTime(&a.ft, &b.ft) < 0;   // 旧的排前面
    });
    uint64_t freed = 0;
    for (const auto& it : items) {
        if (total <= maxBytes) break;
        if (DeleteFileW(it.path.c_str())) {
            total -= it.size;
            freed += it.size;
        }
    }
    return freed;
}

// 封面缓存：100MB 上限，只统计 art-*（不含正在播放的音频）
void pruneArtCache(const std::wstring& dir, uint64_t maxBytes) {
    pruneByPrefix(dir, L"art-", maxBytes);
}

// 音频缓存：400MB 上限，只统计 aud-*
void pruneAudioCache(const std::wstring& dir, uint64_t maxBytes) {
    pruneByPrefix(dir, L"aud-", maxBytes);
}

std::string normalizeDir(std::string d) {
    for (auto& c : d) if (c == '/') c = '\\';
    if (!d.empty() && d.back() != '\\') d.push_back('\\');
    return d;
}

std::string readTextFile(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    DWORD sz = GetFileSize(h, nullptr);
    std::string out;
    if (sz > 0 && sz < (4u << 20)) {
        out.resize(sz);
        DWORD rd = 0;
        if (ReadFile(h, &out[0], sz, &rd, nullptr)) out.resize(rd);
        else out.clear();
    }
    CloseHandle(h);
    return out;
}

void writeTextFile(const std::wstring& path, const std::string& content) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD wr = 0;
    if (!content.empty()) WriteFile(h, content.data(), static_cast<DWORD>(content.size()), &wr, nullptr);
    CloseHandle(h);
}

struct EngineState {
    std::mutex mu;
    std::string dataDir;
    std::string cacheDir;
    std::wstring cacheDirW;
    std::shared_ptr<IMusicApi> api;   // 当前后端（网易云 / QQ音乐）
    int provider = 0;
    AudioPlayer audio;
    bool useAudio = true;

    Config config;
    AccountInfo account;
    std::vector<Playlist> playlists;
    std::vector<Track> queue;
    int currentIndex = -1;
    std::string currentPlaylistId;
    std::string currentPlaylistName;
    bool loading = false;
    bool audioLoaded = false;
    bool userPaused = false;   // 用户手动暂停；自动联动不得覆盖
    std::vector<LyricLine> lyric;                              // 当前曲目的歌词
    std::map<std::string, std::vector<LyricLine>> lyricCache;  // 按曲目标识缓存，切回来不重拉
    std::string lyricTrackId;                                  // lyric 对应的曲目标识
    bool lyricLoading = false;
    int64_t apiDurMs = 0;
    std::string artPath;
    std::string bgPath;
    std::string statusHint = "正在初始化...";
    int activeWebPort = 16380;
    bool inCar = false;
    int gameRadioIndex = -999;
    std::string gameRadioText = "步行中";

    RadioEngine::ToastFn toastFn = nullptr;
    int audioSlot = 0;
    std::wstring curAudioPath;                                        // 当前正在播放的音频缓存文件
    int artWrites = 0;                                                // 本次会话新写了几张封面，用于定期瘦身
    std::map<std::string, std::pair<std::string, std::string>> artCache;  // sid -> (cover, bg)
    std::mt19937 rng{std::random_device{}()};

    std::mutex qMu;
    std::condition_variable qCv;
    std::queue<std::function<void()>> tasks;
    std::atomic<bool> running{false};
    // 已经被新副本接管过了。置位后本副本彻底退休，start() 再来也不接手，
    // 避免 ViceHook 万一又调一次脚本时把它重新拉起来。
    std::atomic<bool> retired{false};
    std::atomic<uint64_t> playGen{0};
    // 平台代次：每次切换后端 +1。加载任务用它判断自己是不是已经过时，
    // 避免切换瞬间在途的旧平台结果把新会话的队列污染掉。
    std::atomic<uint64_t> providerGen{0};
    std::thread worker;
};

EngineState& S() {
    static EngineState s;
    return s;
}

// ---------------------------------------------------------------------------
// 热重载接管
//
// ViceHook 的 Insert 不是「卸载再加载」，而是把 .asi 再复制一份到新的影子目录
// （%TEMP%\ViceHook\<pid>-N\）然后 LoadLibrary。路径变了，Windows 就当它是另一个
// 模块 —— 旧的那份既不卸载也不释放，DllMain(DLL_PROCESS_DETACH) 永远等不到。
// 结果：旧副本的 MFPlay 一直放着，新副本又自动播放，两首歌叠在一起；旧副本还
// 占着网页端口，F5 菜单则因为脚本被注销而失效。
//
// 这里用三个命名对象解决：
//   Local\NetEaseRadio.Instance  互斥体，只要进程里还活着一份插件它就存在
//   Local\NetEaseRadio.Takeover  新副本 -> 旧副本：请让位
//   Local\NetEaseRadio.Released  旧副本 -> 新副本：音频和端口都放掉了
// 新副本启动时先握手，旧副本由 worker 线程轮询到信号后自己收尾。
// ---------------------------------------------------------------------------
HANDLE g_instMutex  = nullptr;
HANDLE g_takeoverEv = nullptr;
HANDLE g_releasedEv = nullptr;

bool takeoverSignalled() {
    return g_takeoverEv && WaitForSingleObject(g_takeoverEv, 0) == WAIT_OBJECT_0;
}

// 取一份后端实例的安全副本。
// 切换平台时旧的实例会被替换掉，如果调用方一直握着裸指针，
// 复位瞬间就可能用到已释放的对象（use-after-free）。
std::shared_ptr<IMusicApi> apiCopy() {
    auto& st = S();
    std::lock_guard<std::mutex> lk(st.mu);
    return st.api;
}

void postTask(std::function<void()> fn) {
    auto& st = S();
    {
        std::lock_guard<std::mutex> lk(st.qMu);
        if (!st.running.load()) return;
        st.tasks.push(std::move(fn));
    }
    st.qCv.notify_one();
}

std::vector<Playlist> buildBuiltinPlaylists(const IMusicApi* api, bool loggedIn, const std::vector<Playlist>& userLists) {
    std::vector<Playlist> out;
    if (api) {
        for (const auto& p : api->headPlaylists(loggedIn)) out.push_back(p);
    } else if (loggedIn) {
        out.push_back({"daily", "每日推荐歌曲", "", 30, true});
        out.push_back({"fm", "私人 FM", "", 0, true});
    }
    for (const auto& p : userLists) out.push_back(p);
    if (api) {
        for (const auto& p : api->chartPlaylists()) out.push_back(p);
    }
    return out;
}

}  // namespace

RadioEngine& RadioEngine::instance() {
    static RadioEngine inst;
    return inst;
}

// 日志超过这个大小就滚动一次，只保留一个备份（NetEaseRadio.log.1），
// 避免长期使用后无限增长。
static constexpr DWORD kLogRotateBytes = 1u << 20;   // 1 MB

// 取真实的系统版本（GetVersionEx 在没有清单时会谎报 6.2，这里直接问 ntdll）
std::string osVersionString() {
    struct OsVerInfo {
        ULONG dwOSVersionInfoSize;
        ULONG dwMajorVersion;
        ULONG dwMinorVersion;
        ULONG dwBuildNumber;
        ULONG dwPlatformId;
        WCHAR szCSDVersion[128];
    } vi{};
    vi.dwOSVersionInfoSize = sizeof vi;
    if (HMODULE nt = GetModuleHandleW(L"ntdll.dll")) {
        using RtlGetVersionFn = LONG(WINAPI*)(OsVerInfo*);
        auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(nt, "RtlGetVersion"));
        if (fn) fn(&vi);
    }
    SYSTEM_INFO si{};
    GetNativeSystemInfo(&si);
    char buf[128];
    snprintf(buf, sizeof buf, "Windows %lu.%lu.%lu %s",
             vi.dwMajorVersion, vi.dwMinorVersion, vi.dwBuildNumber,
             si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64 ? "x64" : "x86");
    return buf;
}

void RadioEngine::log(const std::string& msg) {
    auto& st = S();
    if (st.dataDir.empty()) return;
    SYSTEMTIME t{};
    GetLocalTime(&t);
    char prefix[64];
    // 带上日期：日志跨天累积，只有时分秒分不清是哪一次运行
    snprintf(prefix, sizeof prefix, "[%02d-%02d %02d:%02d:%02d.%03d] ",
             t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    std::string line = std::string(prefix) + msg + "\r\n";
    std::wstring path = wideFromUtf8(st.dataDir + "NetEaseRadio.log");

    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad) &&
        fad.nFileSizeHigh == 0 && fad.nFileSizeLow > kLogRotateBytes) {
        std::wstring bak = path + L".1";
        MoveFileExW(path.c_str(), bak.c_str(), MOVEFILE_REPLACE_EXISTING);
    }

    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD wr = 0;
        WriteFile(h, line.data(), static_cast<DWORD>(line.size()), &wr, nullptr);
        CloseHandle(h);
    }
}

void RadioEngine::setToastCallback(ToastFn fn) {
    std::lock_guard<std::mutex> lk(S().mu);
    S().toastFn = fn;
}

void RadioEngine::notify(const std::string& utf8) {
    ToastFn fn = nullptr;
    {
        std::lock_guard<std::mutex> lk(S().mu);
        fn = S().toastFn;
    }
    if (fn) fn(utf8.c_str());
}

std::string RadioEngine::dataDir() const {
    std::lock_guard<std::mutex> lk(S().mu);
    return S().dataDir;
}

std::string RadioEngine::cacheDir() const {
    std::lock_guard<std::mutex> lk(S().mu);
    return S().cacheDir;
}

uint64_t RadioEngine::clearCache() {
    auto& st = S();
    std::wstring dir, keep;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        dir = st.cacheDirW;
        keep = st.curAudioPath;      // 正在播的那个文件不能删，否则播放会断
        st.artCache.clear();
        st.lyricCache.clear();
    }
    if (dir.empty()) return 0;

    uint64_t freed = 0;
    WIN32_FIND_DATAW fd{};
    HANDLE hf = FindFirstFileW((dir + L"*").c_str(), &fd);
    if (hf == INVALID_HANDLE_VALUE) return 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring p = dir + fd.cFileName;
        if (!keep.empty() && p == keep) continue;
        uint64_t sz = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
        if (DeleteFileW(p.c_str())) freed += sz;
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);
    log("Cache cleared by user: " + std::to_string(freed) + " bytes");
    return freed;
}

void RadioEngine::cacheUsage(uint64_t& artBytes, uint64_t& audioBytes, uint64_t& totalBytes) {
    artBytes = audioBytes = totalBytes = 0;
    std::wstring dir;
    {
        std::lock_guard<std::mutex> lk(S().mu);
        dir = S().cacheDirW;
    }
    if (dir.empty()) return;
    WIN32_FIND_DATAW fd{};
    HANDLE hf = FindFirstFileW((dir + L"*").c_str(), &fd);
    if (hf == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        uint64_t sz = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
        totalBytes += sz;
        if (wcsncmp(fd.cFileName, L"art-", 4) == 0) artBytes += sz;
        else if (wcsncmp(fd.cFileName, L"aud-", 4) == 0) audioBytes += sz;
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);
}

void RadioEngine::start(const std::string& dataDirIn, bool startAudio) {
    auto& st = S();
    if (st.retired.load()) return;
    if (st.running.exchange(true)) return;

    // 热重载的第二份副本：先让旧副本把音频和网页端口交出来再往下走。
    // 只有检测到旧副本才会等待，正常启动零延迟。
    int takeover = 0;   // 0 = 没有旧副本 · 1 = 旧副本已让位 · 2 = 旧副本没回应
    if (!g_instMutex) {
        g_instMutex = CreateMutexW(nullptr, FALSE, L"Local\\NetEaseRadio.Instance");
        const bool hadOld = g_instMutex && GetLastError() == ERROR_ALREADY_EXISTS;
        g_takeoverEv = CreateEventW(nullptr, TRUE, FALSE, L"Local\\NetEaseRadio.Takeover");
        g_releasedEv = CreateEventW(nullptr, TRUE, FALSE, L"Local\\NetEaseRadio.Released");
        if (hadOld && g_takeoverEv && g_releasedEv) {
            SetEvent(g_takeoverEv);
            takeover = (WaitForSingleObject(g_releasedEv, 3000) == WAIT_OBJECT_0) ? 1 : 2;
            ResetEvent(g_takeoverEv);
            ResetEvent(g_releasedEv);
        }
    }

    {
        std::lock_guard<std::mutex> lk(st.mu);
        st.dataDir = normalizeDir(dataDirIn);
        st.cacheDir = st.dataDir + "cache\\";
        st.cacheDirW = wideFromUtf8(st.cacheDir);
        st.useAudio = startAudio;
        ensureDirTree(wideFromUtf8(st.dataDir));
        ensureDirTree(st.cacheDirW);
        // 音频槽位是本次会话的临时文件，启动时清掉。
        // 封面（art-*）跨会话保留，只按总量上限淘汰，避免每次进游戏都要重新下载。
        WIN32_FIND_DATAW fd{};
        HANDLE hf = FindFirstFileW((st.cacheDirW + L"cur_*").c_str(), &fd);
        if (hf != INVALID_HANDLE_VALUE) {
            do { DeleteFileW((st.cacheDirW + fd.cFileName).c_str()); } while (FindNextFileW(hf, &fd));
            FindClose(hf);
        }
        pruneArtCache(st.cacheDirW, kArtCacheMaxBytes);
    }

    loadConfig();
    loadCookieFile();
    log("NetEaseRadio Standalone engine started. dataDir=" + st.dataDir);
    if (takeover == 1) log("Reload: previous instance released audio and web port, took over.");
    else if (takeover == 2) log("Reload: previous instance did not answer within 3s, continuing anyway.");
    // 启动快照：别人发日志过来时，先看这一段就能知道版本、系统、平台与关键设置
    {
        Config cfg = getConfig();
        const char* pname = (st.provider == PROV_QQ) ? "QQ音乐" : "网易云音乐";
        static const char* kQual[] = {"标准 128k", "极高 320k", "无损 FLAC"};
        static const char* kMode[] = {"列表循环", "单曲循环", "随机播放"};
        char snap[512];
        snprintf(snap, sizeof snap,
                 "==== %s | %s | %s | 音质=%s | 音量=%d | 模式=%s | 自动暂停=%d | 菜单热键=%d | 手柄菜单=%d+%d",
                 kVersionTag, osVersionString().c_str(), pname,
                 kQual[cfg.quality >= 0 && cfg.quality < 3 ? cfg.quality : 0],
                 cfg.volume,
                 kMode[cfg.playMode >= 0 && cfg.playMode < 3 ? cfg.playMode : 0],
                 cfg.pauseOnExit ? 1 : 0, cfg.hkMenuVk, cfg.padMenuMod, cfg.padMenuKey);
        log(snap);
        log(std::string("Cookie: ") + (st.provider == PROV_QQ ? "cookie_qq.txt" : "cookie.txt") +
            (hasSavedLogin(st.provider) ? "（已保存）" : "（未登录）"));
    }

    if (startAudio) {
        st.audio.init(st.cacheDirW, [this]() {
            postTask([this]() { this->next(true); });
        });
        st.audio.setVolume(getConfig().volume);
    }

    st.worker = std::thread([this]() { this->workerLoop(); });

    // Initial account & playlist bootstrap
    postTask([this]() {
        this->refreshAccountLocked();
        Config cfg = this->getConfig();
        std::string targetPl = cfg.lastPlaylistId;
        bool loggedIn = false;
        {
            std::lock_guard<std::mutex> lk(S().mu);
            loggedIn = S().account.loggedIn;
        }
        if (targetPl.empty() || (!loggedIn && (targetPl == "daily" || targetPl == "fm"))) {
            targetPl = loggedIn ? "daily" : "3778678";
        }
        this->loadPlaylistSync(targetPl, false);
    });
}

void RadioEngine::stop() {
    auto& st = S();
    if (!st.running.exchange(false)) return;
    st.playGen.fetch_add(1);
    st.qCv.notify_all();
    if (st.worker.joinable()) st.worker.join();
    if (st.useAudio) st.audio.shutdown();
    log("NetEaseRadio engine stopped.");
}

bool RadioEngine::isRetired() const { return S().retired.load(); }

void RadioEngine::shutdownFromWorker() {
    auto& st = S();
    st.retired.store(true);
    st.playGen.fetch_add(1);
    log("Reload: giving way to the new instance.");

    // 这里刻意只做「停播」和「让端口」，不做 shutdown() / stop()。
    // MFPlay 播放器和它的回调是在脚本线程的 COM 单元里建的，worker 线程跨线程
    // 把它们 Release 掉，一旦和 MF 自己的回调赛跑，崩的是游戏进程（实测
    // 0x80000003）。模块本来就永远不会被 ViceHook 卸载，留着这些对象无害。
    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (st.useAudio) st.audio.stop();
    WebServer::instance().releasePort();
    if (SUCCEEDED(hrCom)) CoUninitialize();

    {
        std::lock_guard<std::mutex> lk(st.qMu);
        std::queue<std::function<void()>>().swap(st.tasks);
    }
    st.running.store(false);
    if (g_releasedEv) SetEvent(g_releasedEv);
    log("Reload: released audio and web port. This copy stays inert.");
    // 自己退自己：不能让 stop() 再来 join 当前线程
    st.worker.detach();
}

void RadioEngine::workerLoop() {
    auto& st = S();
    while (true) {
        std::function<void()> fn;
        {
            std::unique_lock<std::mutex> lk(st.qMu);
            // 200ms 醒一次，用来检查有没有新副本要求接管
            st.qCv.wait_for(lk, std::chrono::milliseconds(200),
                            [&]() { return !st.running.load() || !st.tasks.empty(); });
            if (!st.running.load() && st.tasks.empty()) break;
            if (!st.tasks.empty()) {
                fn = std::move(st.tasks.front());
                st.tasks.pop();
            }
        }
        if (takeoverSignalled()) {
            shutdownFromWorker();
            return;
        }
        if (fn) {
            // 异常必须留下痕迹，否则崩溃前的最后线索就没了
            try {
                fn();
            } catch (const std::exception& e) {
                log(std::string("Worker task failed: ") + e.what());
            } catch (...) {
                log("Worker task failed: unknown exception");
            }
        }
    }
}

namespace {

// 保留键（回车/退格/Esc）不能当热键，遇到就还原该项默认值
void sanitizeHotkeys(Config& c) {
    if (isReservedHotkeyVk(c.hkMenuVk)) { c.hkMenuVk = 0x74; c.hkMenuMod = 0; }
    if (isReservedHotkeyVk(c.hkPlayVk)) { c.hkPlayVk = 'P';  c.hkPlayMod = 1; }
    if (isReservedHotkeyVk(c.hkNextVk)) { c.hkNextVk = 0x27; c.hkNextMod = 1; }
    if (isReservedHotkeyVk(c.hkPrevVk)) { c.hkPrevVk = 0x25; c.hkPrevMod = 1; }
}

}  // namespace

void RadioEngine::loadConfig() {
    auto& st = S();
    std::string txt = readTextFile(wideFromUtf8(st.dataDir + "config.ini"));
    Config c;
    std::istringstream iss(txt);
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq);
        std::string v = line.substr(eq + 1);
        auto trimS = [](std::string s) {
            size_t a = 0, b = s.size();
            while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
            while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) --b;
            return s.substr(a, b - a);
        };
        k = trimS(k);
        v = trimS(v);
        if (k == "enabled") c.enabled = (v != "0" && v != "false");
        else if (k == "provider") c.provider = (atoi(v.c_str()) == 1 ? 1 : 0);
        else if (k == "trigger_mode") c.triggerMode = std::max(0, std::min(3, atoi(v.c_str())));
        else if (k == "play_mode") c.playMode = std::max(0, std::min(2, atoi(v.c_str())));
        else if (k == "quality") c.quality = std::max(0, std::min(2, atoi(v.c_str())));
        else if (k == "volume") c.volume = std::max(0, std::min(100, atoi(v.c_str())));
        else if (k == "pause_on_exit") c.pauseOnExit = (v != "0" && v != "false");
        else if (k == "pad_mode") c.padMode = std::max(0, std::min(2, atoi(v.c_str())));
        else if (k == "pad_menu_mod") c.padMenuMod = std::max(0, std::min(16, atoi(v.c_str())));
        else if (k == "pad_menu_key") c.padMenuKey = std::max(0, std::min(16, atoi(v.c_str())));
        else if (k == "card_mode") c.cardMode = std::max(0, std::min(4, atoi(v.c_str())));
        else if (k == "card_pos") c.cardPos = std::max(0, std::min(5, atoi(v.c_str())));
        else if (k == "card_nudge_x") c.cardNudgeX = std::max(-50, std::min(50, atoi(v.c_str())));
        else if (k == "card_nudge_y") c.cardNudgeY = std::max(-50, std::min(50, atoi(v.c_str())));
        else if (k == "card_size") c.cardSize = std::max(50, std::min(200, atoi(v.c_str())));
        else if (k == "lyric_mode") c.lyricMode = std::max(0, std::min(2, atoi(v.c_str())));
        else if (k == "lyric_align") { int a = std::max(0, std::min(2, atoi(v.c_str()))); c.lyricAlignCard = a; c.lyricAlignPanel = a; }
        else if (k == "lyric_font_size") { int f = std::max(50, std::min(200, atoi(v.c_str()))); c.lyricFontSizeCard = f; c.lyricFontSizePanel = f; }
        else if (k == "lyric_align_card") c.lyricAlignCard = std::max(0, std::min(2, atoi(v.c_str())));
        else if (k == "lyric_align_panel") c.lyricAlignPanel = std::max(0, std::min(2, atoi(v.c_str())));
        else if (k == "lyric_font_card") c.lyricFontSizeCard = std::max(50, std::min(200, atoi(v.c_str())));
        else if (k == "lyric_font_panel") c.lyricFontSizePanel = std::max(50, std::min(200, atoi(v.c_str())));
        else if (k == "lyric_card_pos") c.lyricCardPos = std::max(0, std::min(1, atoi(v.c_str())));
        else if (k == "lyric_translate") c.lyricTranslate = (v != "0" && v != "false");
        else if (k == "lyric_pos") c.lyricPos = std::max(-1, std::min(5, atoi(v.c_str())));
        else if (k == "lyric_size") c.lyricSize = std::max(50, std::min(200, atoi(v.c_str())));
        else if (k == "hide_cutscene") c.hideInCutscene = (v != "0" && v != "false");
        else if (k == "hide_paused") c.hideWhenPaused = (v != "0" && v != "false");
        else if (k == "hk_menu_vk") { int n = atoi(v.c_str()); if (n >= 8 && n <= 255) c.hkMenuVk = n; }
        else if (k == "hk_menu_mod") c.hkMenuMod = std::max(0, std::min(7, atoi(v.c_str())));
        else if (k == "hk_play_vk") { int n = atoi(v.c_str()); if (n >= 8 && n <= 255) c.hkPlayVk = n; }
        else if (k == "hk_play_mod") c.hkPlayMod = std::max(0, std::min(7, atoi(v.c_str())));
        else if (k == "hk_next_vk") { int n = atoi(v.c_str()); if (n >= 8 && n <= 255) c.hkNextVk = n; }
        else if (k == "hk_next_mod") c.hkNextMod = std::max(0, std::min(7, atoi(v.c_str())));
        else if (k == "hk_prev_vk") { int n = atoi(v.c_str()); if (n >= 8 && n <= 255) c.hkPrevVk = n; }
        else if (k == "hk_prev_mod") c.hkPrevMod = std::max(0, std::min(7, atoi(v.c_str())));
        else if (k == "web_port") { int p = atoi(v.c_str()); if (p >= 1024 && p <= 65000) c.webPort = p; }
        else if (k == "last_playlist_id" && !v.empty()) c.lastPlaylistId = v;
    }
    sanitizeHotkeys(c);
    {
        std::lock_guard<std::mutex> lk(st.mu);
        st.config = c;
        st.provider = c.provider;
        if (!st.api) st.api = std::shared_ptr<IMusicApi>(createProvider(c.provider));
    }
    if (txt.empty()) saveConfig(c);
}

void RadioEngine::saveConfig(const Config& c) {
    std::ostringstream oss;
    oss << "[netease_radio]\r\n"
        << "enabled=" << (c.enabled ? 1 : 0) << "\r\n"
        << "provider=" << c.provider << "\r\n"
        << "trigger_mode=" << c.triggerMode << "\r\n"
        << "play_mode=" << c.playMode << "\r\n"
        << "quality=" << c.quality << "\r\n"
        << "volume=" << c.volume << "\r\n"
        << "pause_on_exit=" << (c.pauseOnExit ? 1 : 0) << "\r\n"
        << "pad_mode=" << c.padMode << "\r\n"
        << "pad_menu_mod=" << c.padMenuMod << "\r\n"
        << "pad_menu_key=" << c.padMenuKey << "\r\n"
        << "card_mode=" << c.cardMode << "\r\n"
        << "card_pos=" << c.cardPos << "\r\n"
        << "card_nudge_x=" << c.cardNudgeX << "\r\n"
        << "card_nudge_y=" << c.cardNudgeY << "\r\n"
        << "card_size=" << c.cardSize << "\r\n"
        << "lyric_mode=" << c.lyricMode << "\r\n"
        << "lyric_align_card=" << c.lyricAlignCard << "\r\n"
        << "lyric_align_panel=" << c.lyricAlignPanel << "\r\n"
        << "lyric_font_card=" << c.lyricFontSizeCard << "\r\n"
        << "lyric_font_panel=" << c.lyricFontSizePanel << "\r\n"
        << "lyric_card_pos=" << c.lyricCardPos << "\r\n"
        << "lyric_translate=" << (c.lyricTranslate ? 1 : 0) << "\r\n"
        << "lyric_pos=" << c.lyricPos << "\r\n"
        << "lyric_size=" << c.lyricSize << "\r\n"
        << "hide_cutscene=" << (c.hideInCutscene ? 1 : 0) << "\r\n"
        << "hide_paused=" << (c.hideWhenPaused ? 1 : 0) << "\r\n"
        << "hk_menu_vk=" << c.hkMenuVk << "\r\n"
        << "hk_menu_mod=" << c.hkMenuMod << "\r\n"
        << "hk_play_vk=" << c.hkPlayVk << "\r\n"
        << "hk_play_mod=" << c.hkPlayMod << "\r\n"
        << "hk_next_vk=" << c.hkNextVk << "\r\n"
        << "hk_next_mod=" << c.hkNextMod << "\r\n"
        << "hk_prev_vk=" << c.hkPrevVk << "\r\n"
        << "hk_prev_mod=" << c.hkPrevMod << "\r\n"
        << "web_port=" << c.webPort << "\r\n"
        << "last_playlist_id=" << c.lastPlaylistId << "\r\n";
    writeTextFile(wideFromUtf8(S().dataDir + "config.ini"), oss.str());
}

// 每个后端各自保存登录态，切换后端不会互相覆盖
std::string cookieFileName(int provider) {
    return provider == PROV_QQ ? "cookie_qq.txt" : "cookie.txt";
}

void RadioEngine::loadCookieFile() {
    auto& st = S();
    std::string ck = readTextFile(wideFromUtf8(st.dataDir + cookieFileName(st.provider)));
    while (!ck.empty() && (ck.back() == '\r' || ck.back() == '\n' || ck.back() == ' ')) ck.pop_back();
    if (!ck.empty()) {
        auto api = apiCopy();
        if (api) api->setCookie(ck);
        log(std::string("Loaded saved cookie from ") + cookieFileName(st.provider) +
            " (" + std::to_string(ck.size()) + " bytes)");
    }
}

void RadioEngine::saveCookieFile(const std::string& cookie) {
    auto& st = S();
    writeTextFile(wideFromUtf8(st.dataDir + cookieFileName(st.provider)), cookie);
    log(std::string("Saved cookie to ") + cookieFileName(st.provider) +
        " (" + std::to_string(cookie.size()) + " bytes)");
}

void RadioEngine::setGameState(bool inCar, const std::string& radioText, int radioIndex) {
    std::lock_guard<std::mutex> lk(S().mu);
    S().inCar = inCar;
    S().gameRadioText = radioText;
    S().gameRadioIndex = radioIndex;
}

void RadioEngine::setActiveWebPort(int port) {
    std::lock_guard<std::mutex> lk(S().mu);
    S().activeWebPort = port;
}

int RadioEngine::getProvider() const {
    std::lock_guard<std::mutex> lk(S().mu);
    return S().provider;
}

bool RadioEngine::hasSavedLogin(int provider) const {
    auto& st = S();
    std::string dir;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        dir = st.dataDir;
    }
    if (dir.empty()) return false;
    std::string ck = readTextFile(wideFromUtf8(dir + cookieFileName(provider)));
    return !ck.empty();
}

void RadioEngine::setProvider(int provider) {
    if (provider != PROV_NETEASE && provider != PROV_QQ) provider = PROV_NETEASE;
    auto& st = S();
    {
        std::lock_guard<std::mutex> lk(st.mu);
        if (st.provider == provider) return;
    }
    // 换后端等同于换一个全新的会话：停播、清队列、重建 api 实例。
    // 代次 +1：所有在途的加载任务都会发现自己过时，结果直接丢弃，
    // 不会再把旧平台的曲目写进新会话的队列。
    st.providerGen.fetch_add(1);
    st.playGen.fetch_add(1);          // 取消在途的播放流程
    st.audio.stop();
    {
        std::lock_guard<std::mutex> lk(st.mu);
        st.provider = provider;
        st.config.provider = provider;
        st.api = std::shared_ptr<IMusicApi>(createProvider(provider));
        st.queue.clear();
        st.currentIndex = -1;
        st.currentPlaylistId.clear();
        st.currentPlaylistName.clear();
        st.audioLoaded = false;
        st.loading = false;            // 否则界面会一直卡在「正在加载」
        st.lyricLoading = false;
        st.account = AccountInfo{};
        st.lyric.clear();
        st.lyricCache.clear();
        st.lyricTrackId.clear();
        st.artCache.clear();
        st.artPath.clear();
        st.bgPath.clear();
        st.playlists.clear();
        st.statusHint = "正在切换音乐源...";
    }
    saveConfig(getConfig());
    {
        auto api = apiCopy();
        log(std::string("Switching music provider to ") + (api ? api->displayName() : "未知"));
    }
    loadCookieFile();
    postTask([this]() {
        this->refreshAccountLocked();
        bool loggedIn = false;
        std::string curPl;
        {
            std::lock_guard<std::mutex> lk(S().mu);
            loggedIn = S().account.loggedIn;
            curPl = S().currentPlaylistId;
        }
        if (loggedIn && curPl.empty()) this->loadPlaylistSync("daily", false);
    });
}

bool RadioEngine::qrCreate(std::string& outKey, std::string& outUrl, std::string& outErr) {
    auto api = apiCopy();
    if (!api) { outErr = "音乐源未初始化"; return false; }
    if (!api->qrCreateKey(outKey, outErr)) return false;
    outUrl = api->qrText(outKey);
    return true;
}

bool RadioEngine::qrUsesImage() const {
    auto api = apiCopy();
    return api && api->qrUsesImage();
}

bool RadioEngine::qrImage(const std::string& key, std::string& outPng, std::string& outErr) {
    auto api = apiCopy();
    if (!api) { outErr = "音乐源未初始化"; return false; }
    return api->qrImagePng(key, outPng, outErr);
}

QrCheckResult RadioEngine::qrCheck(const std::string& key) {
    std::vector<std::string> setCookies;
    QrCheckResult res;
    auto api = apiCopy();
    if (!api) { res.code = -1; res.message = "音乐源未初始化"; return res; }
    res = api->qrCheck(key, setCookies);
    // 只在真正完成登录的那一次落盘并刷新账号，
    // 后续轮询同样返回 803，但不必重复保存 Cookie 和拉账号信息。
    if (res.code == 803 && res.justLoggedIn) {
        std::string fullCk = api->getCookie();
        saveCookieFile(fullCk);
        refreshAccountAsync();
    }
    return res;
}

bool RadioEngine::setRawCookie(const std::string& rawCookie, std::string& outErr) {
    if (rawCookie.empty()) {
        outErr = "Cookie 不能为空";
        return false;
    }
    auto api = apiCopy();
    if (!api) { outErr = "音乐源未初始化"; return false; }
    api->setCookie(rawCookie);
    AccountInfo acc = api->getAccount();
    if (!acc.loggedIn) {
        outErr = std::string("Cookie 无效或已过期（未获取到") + api->displayName() +
                 "账号信息，请确认包含 " + api->cookieHint() + "）";
        return false;
    }
    saveCookieFile(api->getCookie());
    refreshAccountAsync();
    return true;
}

void RadioEngine::logout() {
    auto& st = S();
    {
        auto api = apiCopy();
        if (api) api->setCookie("");
    }
    DeleteFileW(wideFromUtf8(st.dataDir + cookieFileName(st.provider)).c_str());
    {
        std::lock_guard<std::mutex> lk(st.mu);
        st.account = AccountInfo{};
        st.playlists = buildBuiltinPlaylists(apiCopy().get(), false, {});
        // 退出登录后不该还在放歌
        st.queue.clear();
        st.currentIndex = -1;
        st.currentPlaylistId.clear();
        st.currentPlaylistName.clear();
        st.audioLoaded = false;
        st.loading = false;
        st.statusHint = "已退出登录，请网页扫码重新登录";
    }
    st.audio.stop();
    log(std::string("Logged out and removed ") + cookieFileName(st.provider));
}

void RadioEngine::refreshAccountAsync() {
    postTask([this]() {
        this->refreshAccountLocked();
        bool loggedIn = false;
        std::string curPl;
        {
            std::lock_guard<std::mutex> lk(S().mu);
            loggedIn = S().account.loggedIn;
            curPl = S().currentPlaylistId;
        }
        if (loggedIn && (curPl.empty() || curPl == "3778678")) {
            this->loadPlaylistSync("daily", false);
        }
    });
}

void RadioEngine::refreshAccountLocked() {
    auto& st = S();
    const uint64_t myGen = st.providerGen.load();
    auto api = apiCopy();
    if (!api) return;
    AccountInfo acc = api->getAccount();
    std::vector<Playlist> userLists;
    if (acc.loggedIn) {
        userLists = api->getUserPlaylists(acc.uid);
    }
    // 平台中途换过就丢弃，避免把旧平台的账号信息写进新会话
    if (st.providerGen.load() != myGen) {
        log("Discard stale account refresh: provider changed");
        return;
    }
    if (acc.loggedIn) {
        log("Logged in as: " + acc.nickname + " (uid=" + std::to_string(acc.uid) + ", playlists=" + std::to_string(userLists.size()) + ")");
    } else {
        log("Not logged in (guest mode with public charts)");
    }
    auto merged = buildBuiltinPlaylists(api.get(), acc.loggedIn, userLists);
    {
        std::lock_guard<std::mutex> lk(st.mu);
        st.account = acc;
        st.playlists = std::move(merged);
        if (acc.loggedIn) {
            st.statusHint = "已登录：" + acc.nickname;
        } else {
            st.statusHint = "未登录（按 F5 打开网页扫码登录）";
        }
    }
    if (acc.loggedIn) {
        notify(std::string(api->displayName()) + "：已登录账号「" + acc.nickname + "」");
    }
}

std::vector<Playlist> RadioEngine::getPlaylists() {
    std::lock_guard<std::mutex> lk(S().mu);
    return S().playlists;
}

std::vector<Track> RadioEngine::getQueue() {
    std::lock_guard<std::mutex> lk(S().mu);
    return S().queue;
}

void RadioEngine::getQueuePage(int offset, int limit, std::vector<Track>& outTracks, int& outTotal) {
    std::lock_guard<std::mutex> lk(S().mu);
    const std::vector<Track>& q = S().queue;
    outTotal = static_cast<int>(q.size());
    outTracks.clear();
    if (offset < 0) offset = 0;
    if (limit <= 0 || offset >= outTotal) return;
    size_t end = static_cast<size_t>(offset) + static_cast<size_t>(limit);
    if (end > q.size()) end = q.size();
    outTracks.assign(q.begin() + offset, q.begin() + end);
}

void RadioEngine::loadPlaylistAsync(const std::string& playlistId, bool autoPlay) {
    postTask([this, playlistId, autoPlay]() {
        this->loadPlaylistSync(playlistId, autoPlay);
    });
}

void RadioEngine::loadPlaylistSync(const std::string& playlistId, bool autoPlay) {
    auto& st = S();
    // 记录本次加载属于哪个平台代次，结束时校验
    const uint64_t myGen = st.providerGen.load();
    {
        std::lock_guard<std::mutex> lk(st.mu);
        st.loading = true;
        if (autoPlay) st.userPaused = false;   // 用户主动加载并播放
        st.statusHint = "正在加载歌单...";
    }

    std::vector<Track> tracks;
    std::string plName;
    std::string err;
    bool ok = false;

    auto api = apiCopy();
    if (!api) {
        std::lock_guard<std::mutex> lk(st.mu);
        st.loading = false;
        st.statusHint = "音乐源未初始化";
        return;
    }
    if (playlistId == "daily") {
        plName = "每日推荐歌曲";
        ok = api->getDailyRecommend(tracks, err);
    } else if (playlistId == "fm") {
        plName = "私人 FM";
        ok = api->getPersonalFM(tracks, err);
    } else {
        ok = api->getPlaylistTracks(playlistId, plName, tracks, err);
        // 接口没回歌单名（QQ 音乐的用户歌单就是这种），用侧栏里已有的名字补上
        if (ok && plName.empty()) {
            std::lock_guard<std::mutex> lk(st.mu);
            for (const auto& pl : st.playlists) {
                if (pl.id == playlistId) { plName = pl.name; break; }
            }
        }
        if (plName.empty()) plName = "歌单";
    }

    // 平台已经换过：这次加载是旧后端发起的，结果直接丢弃，
    // 否则会把旧平台的曲目写进新会话的队列（切换后一直「正在加载」的元凶）
    if (st.providerGen.load() != myGen) {
        log("Discard stale playlist load (" + playlistId + "): provider changed");
        return;
    }

    if (!ok || tracks.empty()) {
        std::lock_guard<std::mutex> lk(st.mu);
        st.loading = false;
        st.statusHint = err.empty() ? "歌单为空或加载失败" : err;
        log("loadPlaylist failed (" + playlistId + "): " + st.statusHint);
        return;
    }

    int startIdx = 0;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        st.queue = std::move(tracks);
        st.currentPlaylistId = playlistId;
        st.currentPlaylistName = plName;
        st.currentIndex = 0;
        st.audioLoaded = false;
        st.loading = false;
        st.config.lastPlaylistId = playlistId;
        if (st.config.playMode == MODE_SHUFFLE && st.queue.size() > 1) {
            std::uniform_int_distribution<int> dist(0, static_cast<int>(st.queue.size()) - 1);
            startIdx = dist(st.rng);
            st.currentIndex = startIdx;
        }
        st.statusHint = "已加载：" + plName + "（" + std::to_string(st.queue.size()) + " 首）";
        saveConfig(st.config);
    }
    log("Loaded playlist '" + plName + "' (" + playlistId + "), tracks=" + std::to_string(S().queue.size()));

    if (autoPlay) {
        startTrackSync(startIdx, true, 0);
    }
}

void RadioEngine::playTrackAt(int index) {
    postTask([this, index]() {
        {
            std::lock_guard<std::mutex> lk(S().mu);
            S().userPaused = false;
        }
        this->startTrackSync(index, true, 0);
    });
}

void RadioEngine::playSingleTrack(const Track& t) {
    postTask([this, t]() {
        auto& st = S();
        int idx = 0;
        {
            std::lock_guard<std::mutex> lk(st.mu);
            st.userPaused = false;
            bool found = false;
            for (size_t i = 0; i < st.queue.size(); ++i) {
                if (st.queue[i].sid == t.sid) { idx = static_cast<int>(i); found = true; break; }
            }
            if (!found) {
                st.queue.insert(st.queue.begin(), t);
                idx = 0;
                if (st.currentPlaylistName.empty()) st.currentPlaylistName = "搜索播放";
            }
        }
        this->startTrackSync(idx, true, 0);
    });
}

std::vector<Track> RadioEngine::searchSongs(const std::string& query, std::string& outErr) {
    std::vector<Track> tracks;
    {
        auto api = apiCopy();
        if (!api) { outErr = "音乐源未初始化"; return {}; }
        api->searchSongs(query, tracks, outErr);
    }
    return tracks;
}

void RadioEngine::ensureLyricFor(const std::string& trackId) {
    if (trackId.empty()) return;
    auto& st = S();
    {
        std::lock_guard<std::mutex> lk(st.mu);
        if (st.lyricTrackId == trackId) return;   // 已是当前曲目
        st.lyricTrackId = trackId;
        auto it = st.lyricCache.find(trackId);
        if (it != st.lyricCache.end()) {
            st.lyric = it->second;                // 命中缓存，不重复请求
            st.lyricLoading = false;
            return;
        }
        st.lyric.clear();
        st.lyricLoading = true;
    }

    std::string lrc, tr, err;
    bool ok = false;
    {
        auto api = apiCopy();
        if (api) ok = api->getLyric(trackId, lrc, tr, err);
    }
    std::vector<LyricLine> lines;
    if (ok && !lrc.empty()) lines = parseLrc(lrc, tr);

    std::lock_guard<std::mutex> lk(st.mu);
    if (st.lyricTrackId != trackId) return;       // 期间已切歌，丢弃本次结果
    if (st.lyricCache.size() > 60) st.lyricCache.clear();   // 简单上限，避免无限增长
    st.lyricCache[trackId] = lines;
    st.lyric = std::move(lines);
    st.lyricLoading = false;
}

void RadioEngine::startTrackSync(int index, bool autoPlay, int hopCount) {
    auto& st = S();
    const uint64_t gen = st.playGen.fetch_add(1) + 1;

    Track track;
    int quality = QUAL_EXHIGH;
    int vol = 70;
    int qSize = 0;
    int provider = 0;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        qSize = static_cast<int>(st.queue.size());
        provider = st.provider;
        if (qSize == 0) {
            st.loading = false;
            st.statusHint = "播放列表为空，请先在网页端选择歌单";
            return;
        }
        if (index < 0) index = (index % qSize + qSize) % qSize;
        if (index >= qSize) index = index % qSize;
        st.currentIndex = index;
        track = st.queue[static_cast<size_t>(index)];
        quality = st.config.quality;
        vol = st.config.volume;
        st.loading = true;
        st.apiDurMs = track.durationMs;
        st.statusHint = "正在缓冲：" + track.title;
    }

    // 拉取该曲目歌词（命中缓存则立即返回）
    ensureLyricFor(track.sid);

    // QQ 音乐里大量曲目要会员才能取流，跳过的次数要比网易云放宽，
    // 否则榜单里连一半都放不出来就停了。
    const int hopLimit = (provider == PROV_QQ) ? 20 : 5;

    // 1. Fetch & render album cover (up to 64 unique tracks per session for ViceHook texture budget)
    std::string covPath, bgPath;
    bool needCover = false, pruneNow = false;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        auto it = st.artCache.find(track.sid);
        if (it != st.artCache.end()) {
            covPath = it->second.first;
            bgPath = it->second.second;
        } else if (st.artCache.size() < 64) {
            // 磁盘上已有就复用（跨会话保留），不再重复下载；顺手刷新时间戳，淘汰时按最近使用排序
            std::wstring covW = st.cacheDirW + L"art-" + wideFromUtf8(track.sid) + L"-cover.png";
            if (GetFileAttributesW(covW.c_str()) != INVALID_FILE_ATTRIBUTES) {
                std::wstring bgW = st.cacheDirW + L"art-" + wideFromUtf8(track.sid) + L"-bg.png";
                covPath = utf8FromWide(covW);
                bgPath = (GetFileAttributesW(bgW.c_str()) != INVALID_FILE_ATTRIBUTES) ? utf8FromWide(bgW) : "";
                touchFile(covW);                       // 两张一起刷新，避免淘汰时把配对拆开
                if (!bgPath.empty()) touchFile(bgW);
                st.artCache[track.sid] = {covPath, bgPath};
            } else if (!track.coverUrl.empty()) {
                needCover = true;
            }
        }
    }
    if (needCover) {
        std::wstring rawImg = st.cacheDirW + L"raw_cover.jpg";
        std::string url = track.coverUrl;
        // 网易云封面支持 param 参数直接取小图；QQ 封面本身已是 300x300，不需要追加
        if (st.provider == PROV_NETEASE && url.find('?') == std::string::npos) url += "?param=240y240";
        auto api = apiCopy();
        if (api && api->downloadToFile(url, rawImg, 4u << 20)) {
            std::wstring covW = st.cacheDirW + L"art-" + wideFromUtf8(track.sid) + L"-cover.png";
            std::wstring bgW  = st.cacheDirW + L"art-" + wideFromUtf8(track.sid) + L"-bg.png";
            if (st.audio.buildCoverAndBg(rawImg, covW, bgW)) {
                covPath = utf8FromWide(covW);
                bgPath = (GetFileAttributesW(bgW.c_str()) != INVALID_FILE_ATTRIBUTES) ? utf8FromWide(bgW) : "";
                {
                    std::lock_guard<std::mutex> lk(st.mu);
                    st.artCache[track.sid] = {covPath, bgPath};
                    pruneNow = (++st.artWrites % 20 == 0);   // 每 20 张检查一次总量
                }
            }
            DeleteFileW(rawImg.c_str());
        }
    }
    if (pruneNow) pruneArtCache(st.cacheDirW, kArtCacheMaxBytes);
    if (st.playGen.load() != gen) return;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        st.artPath = covPath;
        st.bgPath = bgPath;
    }

    // 2. Fetch playable audio URL
    std::string audioUrl, audioType, err;
    int64_t urlDurMs = 0;
    auto apiPtr = apiCopy();
    if (!apiPtr || !apiPtr->getSongUrl(track.sid, quality, audioUrl, urlDurMs, audioType, err)) {
        log("No audio URL for '" + track.title + "' (id=" + track.sid + "): " + err);
        if (hopCount < hopLimit && qSize > 1 && st.playGen.load() == gen) {
            startTrackSync((index + 1) % qSize, autoPlay, hopCount + 1);
            return;
        }
        std::lock_guard<std::mutex> lk(st.mu);
        st.loading = false;
        st.statusHint = err;
        return;
    }
    if (st.playGen.load() != gen) return;

    // 3. 音频缓存：按曲目 ID 落盘（aud-<id>.<ext>），命中就直接播，省一次下载
    std::wstring ext = L".mp3";
    if (audioType == "flac") ext = L".flac";
    else if (audioType == "m4a" || audioType == "aac") ext = L".m4a";
    std::wstring localAudio = st.cacheDirW + L"aud-" + wideFromUtf8(track.sid) + ext;
    if (GetFileAttributesW(localAudio.c_str()) != INVALID_FILE_ATTRIBUTES) {
        touchFile(localAudio);                     // 命中缓存，刷新时间戳（淘汰按最近使用）
    } else {
        // 先下到 .part，成功后再改名，避免中途退出留下半截文件被下次当成完整缓存
        std::wstring partFile = localAudio + L".part";
        DeleteFileW(partFile.c_str());
        auto apiPtr = apiCopy();
        bool ok = apiPtr && apiPtr->downloadToFile(audioUrl, partFile, 80u << 20);
        if (ok) ok = (MoveFileExW(partFile.c_str(), localAudio.c_str(), MOVEFILE_REPLACE_EXISTING) != 0);
        if (!ok) {
            DeleteFileW(partFile.c_str());
            log("Audio download failed for '" + track.title + "'");
            if (hopCount < hopLimit && qSize > 1 && st.playGen.load() == gen) {
                startTrackSync((index + 1) % qSize, autoPlay, hopCount + 1);
                return;
            }
            std::lock_guard<std::mutex> lk(st.mu);
            st.loading = false;
            st.statusHint = "音频下载失败，请检查网络";
            return;
        }
        pruneAudioCache(st.cacheDirW, kAudioCacheMaxBytes);
    }
    if (st.playGen.load() != gen) return;

    // 4. Load into MFPlay & play
    bool loaded = true;
    if (st.useAudio) {
        {
            std::lock_guard<std::mutex> lk(st.mu);
            st.curAudioPath = localAudio;          // 手动清缓存时跳过正在播的这个文件
        }
        loaded = st.audio.loadAndPlay(localAudio, autoPlay, vol);
    }
    {
        std::lock_guard<std::mutex> lk(st.mu);
        st.loading = false;
        st.audioLoaded = loaded;
        if (urlDurMs > 0) st.apiDurMs = urlDurMs;
        st.statusHint = loaded ? (autoPlay ? "正在播放" : "已暂停") : "本地音频解码器加载失败";
    }
    log("Track ready: " + track.artist + " - " + track.title + " (" + audioType + ", loaded=" + (loaded ? "1" : "0") + ")");
}

void RadioEngine::play() {
    postTask([this]() {
        auto& st = S();
        bool loaded = false;
        int idx = 0;
        int qSize = 0;
        std::string lastPl;
        {
            std::lock_guard<std::mutex> lk(st.mu);
            loaded = st.audioLoaded;
            idx = st.currentIndex >= 0 ? st.currentIndex : 0;
            qSize = static_cast<int>(st.queue.size());
            lastPl = st.config.lastPlaylistId;
        }
        if (loaded && st.useAudio) {
            st.audio.play();
            std::lock_guard<std::mutex> lk(st.mu);
            st.statusHint = "正在播放";
        } else if (qSize > 0) {
            startTrackSync(idx, true, 0);
        } else {
            loadPlaylistSync(lastPl.empty() ? "3778678" : lastPl, true);
        }
    });
}

void RadioEngine::pause() {
    postTask([this]() {
        auto& st = S();
        if (st.useAudio) st.audio.pause();
        std::lock_guard<std::mutex> lk(st.mu);
        st.statusHint = "已暂停";
    });
}

void RadioEngine::playByUser() {
    {
        std::lock_guard<std::mutex> lk(S().mu);
        S().userPaused = false;
    }
    play();
}

void RadioEngine::pauseByUser() {
    {
        std::lock_guard<std::mutex> lk(S().mu);
        S().userPaused = true;
    }
    pause();
}

void RadioEngine::togglePlayPause() {
    auto& st = S();
    if (st.useAudio && st.audio.isPlaying()) pauseByUser();
    else playByUser();
}

void RadioEngine::next(bool fromAutoEnd) {
    postTask([this, fromAutoEnd]() {
        auto& st = S();
        int idx = 0, qSize = 0, mode = MODE_LIST_LOOP;
        std::string plId;
        {
            std::lock_guard<std::mutex> lk(st.mu);
            st.userPaused = false;
            idx = st.currentIndex;
            qSize = static_cast<int>(st.queue.size());
            mode = st.config.playMode;
            plId = st.currentPlaylistId;
        }
        if (qSize == 0) {
            loadPlaylistSync("3778678", true);
            return;
        }
        int nextIdx = idx;
        if (fromAutoEnd && mode == MODE_SINGLE_LOOP) {
            nextIdx = idx < 0 ? 0 : idx;
        } else if (plId == "fm" && idx + 1 >= qSize) {
            // Auto-refill Personal FM!
            loadPlaylistSync("fm", true);
            return;
        } else if (mode == MODE_SHUFFLE && qSize > 1) {
            std::lock_guard<std::mutex> lk(st.mu);
            std::uniform_int_distribution<int> dist(0, qSize - 1);
            do { nextIdx = dist(st.rng); } while (nextIdx == idx);
        } else {
            nextIdx = (idx + 1) % qSize;
        }
        startTrackSync(nextIdx, true, 0);
    });
}

void RadioEngine::prev() {
    postTask([this]() {
        auto& st = S();
        int idx = 0, qSize = 0;
        {
            std::lock_guard<std::mutex> lk(st.mu);
            st.userPaused = false;
            idx = st.currentIndex;
            qSize = static_cast<int>(st.queue.size());
        }
        if (qSize == 0) return;
        int prevIdx = (idx - 1 + qSize) % qSize;
        startTrackSync(prevIdx, true, 0);
    });
}

Config RadioEngine::getConfig() {
    std::lock_guard<std::mutex> lk(S().mu);
    return S().config;
}

void RadioEngine::updateConfig(const Config& in) {
    auto& st = S();
    Config cfg = in;
    sanitizeHotkeys(cfg);          // 网页端传什么都挡住保留键
    {
        std::lock_guard<std::mutex> lk(st.mu);
        st.config = cfg;
    }
    if (st.useAudio) st.audio.setVolume(cfg.volume);
    saveConfig(cfg);
}

void RadioEngine::setVolume(int pct) {
    pct = std::max(0, std::min(100, pct));
    Config c = getConfig();
    c.volume = pct;
    updateConfig(c);
}

void RadioEngine::setPlayMode(int mode) {
    Config c = getConfig();
    c.playMode = std::max(0, std::min(2, mode));
    updateConfig(c);
}

void RadioEngine::setQuality(int qual) {
    Config c = getConfig();
    c.quality = std::max(0, std::min(2, qual));
    updateConfig(c);
}

Snapshot RadioEngine::getSnapshot() {
    auto& st = S();
    Snapshot out;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        out.loading = st.loading;
        out.currentIndex = st.currentIndex;
        out.queueSize = static_cast<int>(st.queue.size());
        if (st.currentIndex >= 0 && st.currentIndex < out.queueSize) {
            out.hasTrack = true;
            out.currentTrack = st.queue[static_cast<size_t>(st.currentIndex)];
        }
        out.currentPlaylistId = st.currentPlaylistId;
        out.currentPlaylistName = st.currentPlaylistName;
        out.artPath = st.artPath;
        out.bgPath = st.bgPath;
        out.statusHint = st.statusHint;
        out.userPaused = st.userPaused;
        out.account = st.account;
        out.config = st.config;
        out.activeWebPort = st.activeWebPort;
        out.inCar = st.inCar;
        out.gameRadioIndex = st.gameRadioIndex;
        out.gameRadioText = st.gameRadioText;
        out.durMs = st.apiDurMs;
        out.lyricLoading = st.lyricLoading;
        out.hasLyric = !st.lyric.empty();
    }
    if (st.useAudio) {
        out.playing = st.audio.isPlaying();
        out.paused = st.audio.isPaused();
        out.posMs = st.audio.getPositionMs();
        int64_t mfDur = st.audio.getDurationMs();
        if (mfDur > 0) out.durMs = mfDur;
    }

    // 三行歌词：上一句 / 当前句 / 下一句（按播放进度二分定位）
    {
        std::lock_guard<std::mutex> lk(st.mu);
        if (!st.lyric.empty()) {
            const auto& L = st.lyric;
            size_t lo = 0, hi = L.size();
            while (lo < hi) {                       // 找第一个 tMs > posMs 的位置
                size_t mid = (lo + hi) / 2;
                if (L[mid].tMs <= out.posMs) lo = mid + 1;
                else hi = mid;
            }
            size_t cur = (lo == 0) ? 0 : lo - 1;    // 当前句
            if (cur > 0) out.lyricPrev = L[cur - 1].text;
            out.lyricCur = L[cur].text.empty() ? L[cur].tr : L[cur].text;   // 只有翻译时也别留空
            if (cur + 1 < L.size()) out.lyricNext = L[cur + 1].text;
            if (out.config.lyricTranslate) out.lyricTrCur = L[cur].tr;
        }
    }
    out.stampMs = GetTickCount64();
    return out;
}

const char* RadioEngine::iconPath(int idx) {
    return S().audio.iconPath(idx);
}

}  // namespace radio
