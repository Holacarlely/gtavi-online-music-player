// 网易云车载电台独立版 (NetEaseRadio.asi) — 完全脱离 Kerosene，直接基于轻量级 ViceHook 运行。
// - 内置 http://127.0.0.1:16380 中文网页控制台：网易云 App 扫码登录、持久化保存 Cookie、选歌单/每日推荐/私人 FM/搜歌；
// - 内置 Windows Media Foundation (MFPlay) 音频直连播放器：无需打开网易云桌面客户端即可车内听歌；
// - 自带游戏内独立中文菜单（按 F5 或 手柄 RB+十字键左呼出）与网易云红毛玻璃悬浮歌曲卡片。
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifndef WINVER
#define WINVER 0x0A00
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <shellapi.h>

#include <atomic>
#include <math.h>
#include <mutex>
#include <queue>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

#include "natives.h"  // ViceHook SDK (main.h: scriptRegister, keyboardHandlerRegister, drawRect/drawText/drawImage)
#include "netease_api.h"
#include "radio_engine.h"
#include "web_server.h"

namespace {

constexpr int kOnDemandIndex = 140;  // 1.0.2.1 车内电台轮盘 ON DEMAND 槽位

// 交流群信息：加载提示、日志、网页控制台页脚都从这里取
constexpr const char* kQqGroup     = "914538555";
constexpr const char* kQqGroupName = "雷奥尼达州旅游指南";

const char* const kTriggerNames[4] = {"关闭游戏电台时", "ON DEMAND 频道", "任意载具内", "仅手动控制"};
const char* const kPlayModeNames[3] = {"列表循环", "随机播放", "单曲循环"};
const char* const kQualityNames[3] = {"标准 128k", "极高 320k", "无损 FLAC"};
const char* const kPadNames[3]     = {"关闭", "右摇杆按下 + 十字键", "A 播放暂停 / X 下一首"};
const char* const kCardNames[5]    = {"关闭", "切歌/上车时显示", "载具内保持显示", "非载具时显示", "始终显示"};
const char* const kLyricNames[3]   = {"关闭", "卡片内三行", "独立面板"};
const char* const kLyricPosNames[7] = {"跟随悬浮窗(宽度同卡片)", "右上角", "左上角", "顶部居中", "右下角", "左下角", "底部居中"};
const char* const kLyricAlignNames[3] = {"居中", "靠左", "靠右"};
const char* const kLyricCardPosNames[2] = {"播放器下方", "播放器上方"};
const char* const kPosNames[6]     = {"右上角", "左上角", "顶部居中", "右下角", "左下角", "底部居中"};

// —— 热键名称 ——
std::string vkName(int vk) {
    if (vk >= VK_F1 && vk <= VK_F24) return "F" + std::to_string(vk - VK_F1 + 1);
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return std::string(1, static_cast<char>(vk));
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return "小键盘" + std::to_string(vk - VK_NUMPAD0);
    switch (vk) {
        case VK_UP: return "↑";       case VK_DOWN: return "↓";
        case VK_LEFT: return "←";     case VK_RIGHT: return "→";
        case VK_SPACE: return "空格"; case VK_TAB: return "Tab";
        case VK_RETURN: return "回车"; case VK_BACK: return "退格";
        case VK_INSERT: return "Insert"; case VK_DELETE: return "Delete";
        case VK_HOME: return "Home";   case VK_END: return "End";
        case VK_PRIOR: return "PageUp"; case VK_NEXT: return "PageDown";
        case VK_OEM_3: return "`";     case VK_OEM_MINUS: return "-";
        case VK_OEM_PLUS: return "=";  case VK_OEM_4: return "[";
        case VK_OEM_6: return "]";     case VK_OEM_5: return "\\";
        case VK_OEM_1: return ";";     case VK_OEM_7: return "'";
        case VK_OEM_COMMA: return ","; case VK_OEM_PERIOD: return ".";
        case VK_OEM_2: return "/";
        default: break;
    }
    char buf[16];
    snprintf(buf, sizeof buf, "VK_%d", vk);
    return buf;
}

std::string hkName(int vk, int mod) {
    std::string s;
    if (mod & 2) s += "Ctrl+";
    if (mod & 1) s += "Alt+";
    if (mod & 4) s += "Shift+";
    return s + vkName(vk);
}

// 手柄状态（布局与 ViceHook 的 VhPad 一致：XINPUT_GAMEPAD_* 按钮位 + 0..255 扳机 + 摇杆）
struct Pad { unsigned short buttons; unsigned char lt, rt; short lx, ly, rx, ry; };
typedef BOOL (*GetPadFn)(Pad*);
GetPadFn g_getPad = nullptr;
constexpr unsigned short kUp = 0x0001, kDown = 0x0002, kLeft = 0x0004, kRight = 0x0008;
constexpr unsigned short kStart = 0x0010, kBack = 0x0020;
constexpr unsigned short kLS = 0x0040, kRS = 0x0080;
constexpr unsigned short kLB = 0x0100, kRB = 0x0200;
constexpr unsigned short kA = 0x1000, kB = 0x2000, kX = 0x4000, kY = 0x8000;

// —— 手柄按钮编号 ——
// 配置里存的是这个小整数（不是掩码），ini 能手写、网页下拉也好对应。
//   0 无/关闭 · 1-4 十字键上下左右 · 5-8 A B X Y · 9-10 LB RB
//   11-12 LS RS · 13-14 LT RT（扳机，模拟量）· 15-16 START BACK
constexpr int kPadCodeCount = 17;
constexpr int kPadCodeLT = 13, kPadCodeRT = 14;
constexpr unsigned char kPadTrigDown = 128;   // 扳机 0..255，过半算按下

const char* const kPadBtnNames[kPadCodeCount] = {
    "无",
    "十字键 上", "十字键 下", "十字键 左", "十字键 右",
    "A", "B", "X", "Y",
    "LB", "RB",
    "LS 摇杆按下", "RS 摇杆按下",
    "LT 扳机", "RT 扳机",
    "START", "BACK",
};

// 组合键里有没有用到扳机：用到就在菜单底部提示一句，扳机在游戏里是油门/刹车
bool padComboUsesTrigger(int modCode, int keyCode) {
    return modCode == kPadCodeLT || modCode == kPadCodeRT ||
           keyCode == kPadCodeLT || keyCode == kPadCodeRT;
}

unsigned short padBtnMask(int code) {
    switch (code) {
        case 1:  return kUp;     case 2:  return kDown;
        case 3:  return kLeft;   case 4:  return kRight;
        case 5:  return kA;      case 6:  return kB;
        case 7:  return kX;      case 8:  return kY;
        case 9:  return kLB;     case 10: return kRB;
        case 11: return kLS;     case 12: return kRS;
        case 15: return kStart;  case 16: return kBack;
        default: return 0;       // 0 / 13 / 14：扳机不在按钮位里，另算
    }
}

// 某个按钮编号在「这一帧」的按下状态与按下沿。
// 扳机走模拟量阈值，其余走 buttons 位掩码。
struct PadEdge { bool down = false; bool pressed = false; };
PadEdge padEdgeOf(int code, const Pad& now, const Pad& prev) {
    PadEdge e;
    if (code <= 0 || code >= kPadCodeCount) return e;
    if (code == kPadCodeLT) {
        e.down    = now.lt > kPadTrigDown;
        e.pressed = e.down && prev.lt <= kPadTrigDown;
        return e;
    }
    if (code == kPadCodeRT) {
        e.down    = now.rt > kPadTrigDown;
        e.pressed = e.down && prev.rt <= kPadTrigDown;
        return e;
    }
    const unsigned short m = padBtnMask(code);
    if (!m) return e;
    e.down    = (now.buttons & m) != 0;
    e.pressed = e.down && (prev.buttons & m) == 0;
    return e;
}

// 菜单内操作用的键（十字键四向 + A 确认 + B 返回）。
// 单键呼出不能选它们，否则菜单打开后这个键既开关菜单又做菜单操作，没法用；
// 带修饰键的组合不受影响——组合要求修饰键按住，单独按触发键仍是菜单操作。
bool padCodeIsMenuOp(int code) {
    return code >= 1 && code <= 6;
}

// 这一帧新按下的第一个键（0 = 没有）。用于捕获热键。
int firstPressedCode(const Pad& now, const Pad& prev) {
    const unsigned short p = now.buttons & ~prev.buttons;
    if (p) {
        for (int code = 1; code < kPadCodeCount; ++code) {
            const unsigned short m = padBtnMask(code);
            if (m && (p & m)) return code;
        }
    }
    if (now.lt > kPadTrigDown && prev.lt <= kPadTrigDown) return kPadCodeLT;
    if (now.rt > kPadTrigDown && prev.rt <= kPadTrigDown) return kPadCodeRT;
    return 0;
}

// 当前仍按住、且不是 except 的第一个键（0 = 没有）。用作捕获到的修饰键。
int firstHeldCode(const Pad& now, int except) {
    for (int code = 1; code < kPadCodeCount; ++code) {
        if (code == except) continue;
        const unsigned short m = padBtnMask(code);
        if (m && (now.buttons & m)) return code;
    }
    if (except != kPadCodeLT && now.lt > kPadTrigDown) return kPadCodeLT;
    if (except != kPadCodeRT && now.rt > kPadTrigDown) return kPadCodeRT;
    return 0;
}

// 组合键的可读文案，菜单和提示都用它
std::string padComboText(int modCode, int keyCode) {
    if (keyCode <= 0) return "已关闭";
    if (keyCode >= kPadCodeCount) return "已关闭";
    if (modCode <= 0 || modCode == keyCode) return std::string(kPadBtnNames[keyCode]) + "（单键）";
    if (modCode >= kPadCodeCount) return kPadBtnNames[keyCode];
    return std::string(kPadBtnNames[modCode]) + " + " + kPadBtnNames[keyCode];
}

HMODULE g_hModule = nullptr;
std::atomic<bool> g_exiting{false};

// 键盘事件队列（由 ViceHook 键盘回调入队，scriptMain 每帧消费）
enum KeyEvt { KE_TOGGLE_MENU, KE_UP, KE_DOWN, KE_LEFT, KE_RIGHT, KE_ENTER, KE_BACK, KE_ALT_PLAY, KE_ALT_NEXT, KE_ALT_PREV,
              KE_CAPTURED, KE_CAP_CANCEL, KE_CAP_REJECT };
std::mutex g_keyMu;
std::queue<KeyEvt> g_keyQueue;

// 热键槽：0 菜单 / 1 播放暂停 / 2 下一首 / 3 上一首；每帧从配置同步
struct HotkeySlot {
    std::atomic<int> vk{0};
    std::atomic<int> mod{0};
};
HotkeySlot g_hk[4];
std::atomic<int> g_captureTarget{-1};   // -1 未在捕获；0..3 捕获目标
std::atomic<int> g_capVk{0};
std::atomic<int> g_capMod{0};

// 手柄热键捕获：进入后等玩家按下单键或组合键，全部松开时落盘
std::atomic<bool> g_padCapture{false};
std::atomic<int>  g_padCapMod{0};
std::atomic<int>  g_padCapKey{0};
std::atomic<bool> g_padCapHasKey{false};
std::atomic<uint64_t> g_padCapStartMs{0};

void syncHotkeys(const radio::Config& c) {
    g_hk[0].vk.store(c.hkMenuVk); g_hk[0].mod.store(c.hkMenuMod);
    g_hk[1].vk.store(c.hkPlayVk); g_hk[1].mod.store(c.hkPlayMod);
    g_hk[2].vk.store(c.hkNextVk); g_hk[2].mod.store(c.hkNextMod);
    g_hk[3].vk.store(c.hkPrevVk); g_hk[3].mod.store(c.hkPrevMod);
}

void pushKey(KeyEvt e) {
    std::lock_guard<std::mutex> lk(g_keyMu);
    if (g_keyQueue.size() < 32) g_keyQueue.push(e);
}

void onKeyboard(DWORD key, WORD /*repeats*/, BYTE /*scanCode*/, BOOL /*isExtended*/,
                BOOL isWithAlt, BOOL /*wasDownBefore*/, BOOL isUpNow) {
    if (isUpNow) return;

    // 修饰键状态（回调只给 Alt，Ctrl/Shift 自己查）
    int mod = 0;
    if (isWithAlt || (GetAsyncKeyState(VK_MENU) & 0x8000)) mod |= 1;
    if (GetAsyncKeyState(VK_CONTROL) & 0x8000) mod |= 2;
    if (GetAsyncKeyState(VK_SHIFT) & 0x8000) mod |= 4;

    // 捕获模式：下一个非修饰键即绑定目标
    if (g_captureTarget.load() >= 0) {
        if (key == VK_ESCAPE) { pushKey(KE_CAP_CANCEL); return; }
        if (key == VK_MENU || key == VK_CONTROL || key == VK_SHIFT || key == VK_CAPITAL ||
            key == VK_LWIN || key == VK_RWIN) return;   // 纯修饰键不算
        if (radio::isReservedHotkeyVk(static_cast<int>(key))) { pushKey(KE_CAP_REJECT); return; }
        g_capVk.store(static_cast<int>(key));
        g_capMod.store(mod);
        pushKey(KE_CAPTURED);
        return;
    }

    for (int i = 0; i < 4; ++i) {
        if (static_cast<int>(key) == g_hk[i].vk.load() && mod == g_hk[i].mod.load()) {
            pushKey(i == 0 ? KE_TOGGLE_MENU
                  : i == 1 ? KE_ALT_PLAY
                  : i == 2 ? KE_ALT_NEXT : KE_ALT_PREV);
            return;
        }
    }

    if (key == VK_UP || key == VK_NUMPAD8)    pushKey(KE_UP);
    else if (key == VK_DOWN || key == VK_NUMPAD2)  pushKey(KE_DOWN);
    else if (key == VK_LEFT || key == VK_NUMPAD4)  pushKey(KE_LEFT);
    else if (key == VK_RIGHT || key == VK_NUMPAD6) pushKey(KE_RIGHT);
    else if (key == VK_RETURN || key == VK_NUMPAD5) pushKey(KE_ENTER);
    else if (key == VK_BACK || key == VK_ESCAPE || key == VK_NUMPAD0) pushKey(KE_BACK);
}

// 纹理缓存（ViceHook 不支持释放纹理，同一路径只加载一次）
struct ArtTex { char path[260]; int tex; };
ArtTex g_arts[128];
int g_artCount = 0;

float g_W = 2560, g_H = 1440;
uint64_t g_lastWinMs = 0;
uint64_t g_showUntilMs = 0;
uint64_t g_previewUntilMs = 0;

bool g_menuOpen = false;
int  g_menuSel = 0;
int  g_plSelIdx = 0;  // 菜单“切换歌单”行当前选中的歌单下标
constexpr int kMenuRowMax = 14;

// 二级菜单页面
enum MenuPage { MP_MAIN = 0, MP_WINDOW = 1, MP_LINK = 2 };
int g_menuPage = MP_MAIN;

// 当前后端（0=网易云音乐 1=QQ音乐）。界面标题与配色都跟着它走，
// 每次绘制时从快照同步，切换后端后不用重启就生效。
int g_provider = 0;
inline uint32_t accentMain() { return g_provider == 1 ? 0x31C27C : 0xEC4141; }  // 主色
inline uint32_t accentDeep() { return g_provider == 1 ? 0x1B9E5A : 0xC21822; }  // 顶栏深色
inline const char* brandName() {
    return g_provider == 1 ? "QQ音乐车载电台" : "网易云车载电台";
}
inline const char* brandShort() { return g_provider == 1 ? "QQ音乐" : "网易云"; }

// 悬浮窗页的行 ID（按歌词样式动态显隐）
enum {
    W_CARDMODE = 0, W_CARDPOS, W_CARDSIZE, W_LYRICMODE,
    W_CARD_FONT, W_CARD_POS, W_CARD_ALIGN,
    W_PANEL_FONT, W_PANEL_ALIGN, W_PANEL_POS, W_PANEL_SIZE,
    W_TRANS, W_HIDECUT, W_HIDEPAUSE, W_PREVIEW, W_CLEARCACHE
};

std::vector<int> windowRows(const radio::Config& c) {
    std::vector<int> v;
    v.push_back(W_CARDMODE);
    v.push_back(W_CARDPOS);
    v.push_back(W_CARDSIZE);
    v.push_back(W_LYRICMODE);
    if (c.lyricMode == radio::LYRIC_CARD) {
        v.push_back(W_CARD_FONT);
        v.push_back(W_CARD_POS);
        v.push_back(W_CARD_ALIGN);
        v.push_back(W_TRANS);
    } else if (c.lyricMode == radio::LYRIC_PANEL) {
        v.push_back(W_PANEL_FONT);
        v.push_back(W_PANEL_ALIGN);
        v.push_back(W_PANEL_POS);
        v.push_back(W_PANEL_SIZE);
        v.push_back(W_TRANS);
    }
    v.push_back(W_HIDECUT);
    v.push_back(W_HIDEPAUSE);
    v.push_back(W_PREVIEW);
    v.push_back(W_CLEARCACHE);
    return v;
}

int menuRowCount(int page, const radio::Config& c) {
    switch (page) {
        case MP_MAIN:   return 13;
        case MP_WINDOW: return static_cast<int>(windowRows(c).size());
        case MP_LINK:   return 10;
        default:        return 0;
    }
}

bool g_inCar = false;
bool g_wanted = false;
bool g_played = false;
bool g_ride = false;
bool g_wantRaw = false;   // 未去抖的原始判定
int  g_wantSame = 0;      // 连续一致的次数
bool g_cutscene = false;  // 过场动画中
bool g_gamePaused = false;// 游戏暂停菜单中
int  g_lastGameTimer = -1;
int  g_pauseTicks = 0;
int  g_lastRidx = -999;
int  g_lastWantLogged = -1;
bool g_lastWantStable = false;
bool g_pausedByExit = false;   // 本次暂停是"下车自动暂停"造成的，上车应恢复
// 上一帧的完整手柄状态：判「刚按下」需要比上一帧，扳机还要比模拟量，所以整份存着
Pad  g_prevPad{};
int64_t g_lastTrackId = -1;
bool g_lastPlaying = false;

void showCardMs(uint64_t ms = 6000) { g_showUntilMs = GetTickCount64() + ms; }
bool mediaHere() { return g_inCar && (g_wanted || g_ride); }

void openWebBrowser() {
    int port = radio::WebServer::instance().port();
    if (port <= 0) port = 16380;
    std::wstring url = L"http://127.0.0.1:" + std::to_wstring(port);
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    std::string msg = std::string(brandShort()) + "电台：已在浏览器打开控制台 http://127.0.0.1:" + std::to_string(port);
    showNotification(msg.c_str());
}

// ---- 游戏窗口尺寸 ----------------------------------------------------------------------------------------------------

struct FindWin { DWORD pid; long area; float w, h; };
BOOL CALLBACK enumWin(HWND h, LPARAM l) {
    auto* f = reinterpret_cast<FindWin*>(l);
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != f->pid || !IsWindowVisible(h)) return TRUE;
    RECT r{};
    if (!GetClientRect(h, &r)) return TRUE;
    long a = (r.right - r.left) * (r.bottom - r.top);
    if (a > f->area) { f->area = a; f->w = float(r.right - r.left); f->h = float(r.bottom - r.top); }
    return TRUE;
}
void readWindow() {
    FindWin f{GetCurrentProcessId(), 0, 0, 0};
    EnumWindows(enumWin, reinterpret_cast<LPARAM>(&f));
    if (f.area > 0 && f.w > 100 && f.h > 100) { g_W = f.w; g_H = f.h; }
}

// ---- 像素坐标绘制辅助 ------------------------------------------------------------------------------------------------

float g_alpha = 1.0f;
uint32_t col(uint32_t rgb, float a = 1.0f) {
    float v = a * g_alpha * 255.0f + 0.5f;
    return (rgb << 8) | static_cast<uint32_t>(v < 1.0f ? 1.0f : (v > 255.0f ? 255.0f : v));
}
void rectPx(float x, float y, float w, float h, uint32_t c) {
    float x0 = floorf(x + 0.5f), y0 = floorf(y + 0.5f), x1 = floorf(x + w + 0.5f), y1 = floorf(y + h + 0.5f);
    if (x1 <= x0 || y1 <= y0) return;
    drawRect(x0 / g_W, y0 / g_H, (x1 - x0) / g_W, (y1 - y0) / g_H, c);
}
void imagePx(int tex, float x, float y, float w, float h, float a) {
    float x0 = floorf(x + 0.5f), y0 = floorf(y + 0.5f);
    drawImage(tex, x0 / g_W, y0 / g_H, floorf(w + 0.5f) / g_W, floorf(h + 0.5f) / g_H, a * g_alpha);
}
void roundPx(float x, float y, float w, float h, float r, uint32_t c) {
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    int rows = static_cast<int>(ceilf(r));
    for (int i = 0; i < rows; ++i) {
        float dy = r - (i + 0.5f);
        float in = r - sqrtf(r * r - dy * dy > 0 ? r * r - dy * dy : 0);
        rectPx(x + in, y + i, w - 2 * in, 1, c);
        rectPx(x + in, y + h - i - 1, w - 2 * in, 1, c);
    }
    rectPx(x, y + rows, w, h - 2 * rows, c);
}
void triPx(float x, float y, float w, float h, int dir, uint32_t c) {
    int cols = static_cast<int>(ceilf(w));
    for (int i = 0; i < cols; ++i) {
        float hh = h * (1.0f - (i + 0.5f) / w);
        float cx = dir > 0 ? x + i : x + w - i - 1;
        rectPx(cx, y + (h - hh) / 2, 1, hh, c);
    }
}
void textPx(const char* t, float x, float y, float size, uint32_t c, int align) {
    drawText(t, x / g_W, y / g_H, size / g_H, c, align);
}

int utf8Decode(const char* s, uint32_t& cp) {
    unsigned char c0 = static_cast<unsigned char>(s[0]);
    if (c0 < 0x80) { cp = c0; return 1; }
    if ((c0 & 0xE0) == 0xC0 && s[1]) { cp = ((c0 & 0x1Fu) << 6) | (static_cast<unsigned char>(s[1]) & 0x3Fu); return 2; }
    if ((c0 & 0xF0) == 0xE0 && s[1] && s[2]) {
        cp = ((c0 & 0x0Fu) << 12) | ((static_cast<unsigned char>(s[1]) & 0x3Fu) << 6) | (static_cast<unsigned char>(s[2]) & 0x3Fu);
        return 3;
    }
    if ((c0 & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
        cp = ((c0 & 0x07u) << 18) | ((static_cast<unsigned char>(s[1]) & 0x3Fu) << 12) |
             ((static_cast<unsigned char>(s[2]) & 0x3Fu) << 6) | (static_cast<unsigned char>(s[3]) & 0x3Fu);
        return 4;
    }
    cp = c0;
    return 1;
}

bool isWideGlyph(uint32_t cp) {
    return (cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x2E80 && cp <= 0xA4CF) ||
           (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF) ||
           (cp >= 0xFE10 && cp <= 0xFE6F) || (cp >= 0xFF00 && cp <= 0xFF60) ||
           (cp >= 0xFFE0 && cp <= 0xFFE6) || (cp >= 0x20000 && cp <= 0x3FFFF) ||
           (cp >= 0x3000 && cp <= 0x303F);
}

void clipWidth(char* dst, size_t cap, const char* src, int maxCols) {
    if (!cap) return;
    if (!src || !src[0]) { dst[0] = '\0'; return; }
    size_t i = 0, cutByte = 0;
    int cols = 0;
    int budget = maxCols > 3 ? maxCols - 3 : maxCols;
    bool overflow = false;
    while (src[i]) {
        uint32_t cp = 0;
        int step = utf8Decode(src + i, cp);
        int w = isWideGlyph(cp) ? 2 : 1;
        if (cols + w > maxCols) { overflow = true; break; }
        cols += w;
        i += static_cast<size_t>(step);
        if (cols <= budget) cutByte = i;
    }
    if (!overflow && i < cap) { memcpy(dst, src, i); dst[i] = '\0'; return; }
    size_t keep = overflow ? cutByte : i;
    if (keep + 4 > cap) {
        keep = cap > 4 ? cap - 4 : 0;
        while (keep > 0 && (static_cast<unsigned char>(src[keep]) & 0xC0) == 0x80) --keep;
    }
    memcpy(dst, src, keep);
    if (cap >= 4) memcpy(dst + keep, "...", 4);
    else dst[keep] = '\0';
}

// ---- 歌词超长时左右滑动（跑马灯） ------------------------------------------------------------------------------------
// ViceHook 只提供 drawText/drawRect，没有裁剪区，所以滚动按整字符窗口推进：
// 放得下就整句显示；放不下就从左往右滑到末尾，停一下再滑回开头。

struct GlyphRun {
    std::vector<size_t> at;   // 字符起始字节偏移
    std::vector<int> len;     // 字符字节长度
    std::vector<int> wid;     // 列宽（半角 1 / 全角 2）
    std::vector<int> col;     // 字符起始列
    int totalCols = 0;
};

void buildRun(const char* s, GlyphRun& r) {
    r.at.clear(); r.len.clear(); r.wid.clear(); r.col.clear(); r.totalCols = 0;
    if (!s) return;
    size_t i = 0;
    int c = 0;
    while (s[i]) {
        uint32_t cp = 0;
        const int step = utf8Decode(s + i, cp);
        const int w = isWideGlyph(cp) ? 2 : 1;
        r.at.push_back(i); r.len.push_back(step); r.wid.push_back(w); r.col.push_back(c);
        c += w;
        i += static_cast<size_t>(step);
    }
    r.totalCols = c;
}

// 给定可用像素宽度与字号，算能放几个半角列
int colsForPx(float availPx, float sizePx) {
    if (sizePx <= 0.5f) return 8;
    int c = static_cast<int>(availPx / (sizePx * 0.56f));
    return c < 8 ? 8 : c;
}

struct Marquee {
    std::string key;      // 当前文本，用于检测换句后归位
    int off = 0;          // 起始列偏移
    bool done = false;    // 已经滑到句尾，停住不再动
    uint64_t last = 0;
    uint64_t hold = 0;
};

std::string runSlice(const char* s, const GlyphRun& r, int colStart, int maxCols) {
    std::string out;
    const int n = static_cast<int>(r.at.size());
    int si = 0;
    for (int i = 0; i < n; ++i) { if (r.col[i] <= colStart) si = i; else break; }
    int used = 0;
    for (int i = si; i < n; ++i) {
        if (used + r.wid[i] > maxCols) break;
        out.append(s + r.at[i], static_cast<size_t>(r.len[i]));
        used += r.wid[i];
    }
    return out;
}

std::string marqueeText(Marquee& m, const char* src, int maxCols, int stepMs) {
    if (!src || !src[0] || maxCols < 4) return std::string(src ? src : "");
    const uint64_t now = GetTickCount64();
    GlyphRun r;
    buildRun(src, r);
    const int n = static_cast<int>(r.at.size());
    if (n == 0) return std::string();

    if (r.totalCols <= maxCols) {          // 放得下：整句显示
        m.key.clear(); m.off = 0; m.done = false; m.hold = 0;
        return std::string(src);
    }
    if (m.key != src) { m.key = src; m.off = 0; m.done = false; m.last = now; m.hold = now + 600; }

    // 当前起点能显示的列数 -> 最大可滚动偏移
    int si = 0;
    for (int i = 0; i < n; ++i) { if (r.col[i] <= m.off) si = i; else break; }
    int used = 0;
    for (int i = si; i < n; ++i) { if (used + r.wid[i] > maxCols) break; used += r.wid[i]; }
    int maxOff = r.totalCols - used;
    if (maxOff < 0) maxOff = 0;

    // 单向滚动：从左滑到右（句尾露出来）就停住，不来回摆
    if (!m.done && now >= m.hold && now - m.last >= static_cast<uint64_t>(stepMs)) {
        m.last = now;
        int nc = -1;
        for (int i = 0; i < n; ++i) if (r.col[i] > m.off) { nc = r.col[i]; break; }
        if (nc < 0 || nc >= maxOff) {
            m.off = maxOff;
            m.done = true;
        } else {
            m.off = nc;
        }
    }
    if (m.off < 0) m.off = 0;
    if (m.off > maxOff) m.off = maxOff;
    return runSlice(src, r, m.off, maxCols);
}

void fmtTime(char* out, size_t cap, int64_t ms) {
    if (ms < 0) ms = 0;
    int64_t s = ms / 1000;
    if (s >= 3600) snprintf(out, cap, "%lld:%02lld:%02lld", (long long)(s / 3600), (long long)((s / 60) % 60), (long long)(s % 60));
    else snprintf(out, cap, "%lld:%02lld", (long long)(s / 60), (long long)(s % 60));
}

int artTexture(const std::string& path) {
    if (path.empty()) return -1;
    for (int i = 0; i < g_artCount; ++i)
        if (strcmp(g_arts[i].path, path.c_str()) == 0) return g_arts[i].tex;
    if (g_artCount >= 128) return -1;
    ArtTex& a = g_arts[g_artCount++];
    snprintf(a.path, sizeof a.path, "%s", path.c_str());
    a.tex = createTexture(path.c_str());
    return a.tex;
}

// ---- 网易云红毛玻璃悬浮歌曲卡片 --------------------------------------------------------------------------------------

void cardRect(const radio::Snapshot& snap, float& x, float& y, float& w, float& h);
float lyricCardBlockH(const radio::Config& c);
float lyricPanelH(const radio::Config& c);

// 卡片内 / 面板内当前句的滚动状态（各自独立，避免切形态时互相干扰）
static Marquee g_mqCardCur;
static Marquee g_mqPanelCur;

// 悬浮窗当前是否应当显示。卡片与独立歌词面板共用此判定，保证两者同进同退。
// 例外：卡片模式为「关闭」时没有悬浮窗可跟随，此时面板独立显示（仍受总开关/过场/暂停约束）。
bool cardVisible(const radio::Snapshot& snap) {
    const uint64_t now = GetTickCount64();
    if (now < g_previewUntilMs) return true;          // 菜单里的预览
    if (!snap.config.enabled) return false;
    if (snap.config.cardMode == radio::CARD_OFF) return false;
    if (snap.config.hideInCutscene && g_cutscene) return false;
    if (snap.config.hideWhenPaused && g_gamePaused) return false;
    switch (snap.config.cardMode) {
        case radio::CARD_EVENT:   return g_inCar && now < g_showUntilMs;
        case radio::CARD_VEHICLE: return g_inCar;
        case radio::CARD_FOOT:    return !g_inCar;
        case radio::CARD_ALWAYS:  return true;
        default: return false;
    }
}

void drawCard(const radio::Snapshot& snap) {
    const uint64_t now = GetTickCount64();
    const bool preview = now < g_previewUntilMs;

    g_provider = snap.config.provider;   // 配色跟着当前后端走（放在 return 之前，隐藏时也同步）
    if (!cardVisible(snap)) return;   // 预览也由 cardVisible 统一放行，避免两处规则漂移

    g_alpha = 1.0f;
    if (!preview && snap.config.cardMode == radio::CARD_EVENT && g_showUntilMs > now && (g_showUntilMs - now) < 400) {
        g_alpha = static_cast<float>(g_showUntilMs - now) / 400.0f;
    }

    const float s = (g_H / 1080.0f) * (snap.config.cardSize / 100.0f);
    const bool lyricInCard = (snap.config.lyricMode == radio::LYRIC_CARD);
    const float lyricBlockH = lyricCardBlockH(snap.config);
    const bool lyricAbove = lyricInCard && (snap.config.lyricCardPos == 1);
    float x = 0, y = 0, W = 0, H = 0;
    cardRect(snap, x, y, W, H);
    const float contentOff = lyricAbove ? lyricBlockH : 0.0f;   // 歌词在上方时播放器下移
    auto X  = [&](float px) { return x + px * s; };
    auto Y  = [&](float px) { return y + px * s; };
    auto YP = [&](float px) { return y + (px + contentOff) * s; };

    const bool hasTrack = snap.hasTrack;
    const int bg = hasTrack ? artTexture(snap.bgPath) : -1;
    if (bg >= 0) {
        imagePx(bg, x, y, W, H, 1.0f);
    } else {
        roundPx(x, y, W, H, 8 * s, col(0x1C1315, 0.96f));
        rectPx(x + 8 * s, y, W - 16 * s, 2.5f * s, col(accentMain(), 0.90f));
    }

    const int tex = hasTrack ? artTexture(snap.artPath) : -1;
    if (tex >= 0) {
        imagePx(tex, X(12), YP(12), 88 * s, 88 * s, 1.0f);
    } else {
        roundPx(X(12), YP(12), 88 * s, 88 * s, 6 * s, col(accentMain(), 0.16f));
        roundPx(X(36), YP(36), 40 * s, 40 * s, 20 * s, col(accentMain(), 0.80f));
        roundPx(X(49), YP(49), 14 * s, 14 * s, 7 * s, col(0x1C1315, 0.95f));
    }

    const float tx = X(112), tw = 256;
    char title[260], artist[160];
    const char* rawTitle = hasTrack ? snap.currentTrack.title.c_str() : brandName();
    std::string fallbackSub;
    if (!hasTrack) fallbackSub = snap.loading ? "正在缓冲音频..." : "未选择歌单 · 按 F5 选择";
    std::string subText = hasTrack ? (snap.loading ? "正在缓冲..." : snap.currentTrack.artist) : fallbackSub;
    if (hasTrack && !snap.loading && !snap.playing) subText += " · 已暂停";
    const char* rawSub = subText.c_str();
    clipWidth(title, sizeof title, rawTitle, static_cast<int>(tw / (16.0f * 0.56f)));
    clipWidth(artist, sizeof artist, rawSub, static_cast<int>(tw / (13.5f * 0.54f)));
    textPx(title, tx, YP(14), 16 * s, col(0xFFFFFF), 0);
    textPx(artist, tx, YP(37), 13.5f * s, col(0xFFFFFF, 0.74f), 0);

    const float cx = X(112 + tw / 2), cy = YP(70);
    static int icons[4] = {-2, -2, -2, -2};
    auto& eng = radio::RadioEngine::instance();
    if (icons[0] == -2 && eng.iconPath(0)[0]) {
        for (int i = 0; i < 4; ++i) icons[i] = createTexture(eng.iconPath(i));
    }
    const int btn = icons[snap.playing ? 1 : 0];
    if (btn >= 0 && icons[2] >= 0 && icons[3] >= 0) {
        imagePx(icons[2], cx - 51 * s, cy - 7 * s, 14 * s, 14 * s, 0.84f);
        imagePx(icons[3], cx + 37 * s, cy - 7 * s, 14 * s, 14 * s, 0.84f);
        imagePx(btn, cx - 16 * s, cy - 16 * s, 32 * s, 32 * s, 1.0f);
    } else {
        uint32_t grey = col(0xFFFFFF, 0.84f);
        rectPx(cx - 50 * s, cy - 6 * s, 2.5f * s, 12 * s, grey);
        triPx(cx - 47 * s, cy - 6 * s, 9 * s, 12 * s, -1, grey);
        triPx(cx + 38 * s, cy - 6 * s, 9 * s, 12 * s, 1, grey);
        rectPx(cx + 47.5f * s, cy - 6 * s, 2.5f * s, 12 * s, grey);
        roundPx(cx - 16 * s, cy - 16 * s, 32 * s, 32 * s, 16 * s, col(accentMain()));
        if (snap.playing) {
            rectPx(cx - 5 * s, cy - 6 * s, 3.5f * s, 12 * s, col(0xFFFFFF));
            rectPx(cx + 1.5f * s, cy - 6 * s, 3.5f * s, 12 * s, col(0xFFFFFF));
        } else {
            triPx(cx - 3.5f * s, cy - 6.5f * s, 10 * s, 13 * s, 1, col(0xFFFFFF));
        }
    }

    const float by = YP(97), bx0 = X(146), bx1 = X(334);
    float frac = 0;
    if (hasTrack && snap.durMs > 0) {
        int64_t pos = snap.posMs;
        if (pos > snap.durMs) pos = snap.durMs;
        frac = static_cast<float>(pos) / static_cast<float>(snap.durMs);
        char a[16], b[16];
        fmtTime(a, sizeof a, pos);
        fmtTime(b, sizeof b, snap.durMs);
        textPx(a, X(140), YP(91), 11 * s, col(0xFFFFFF, 0.70f), 2);
        textPx(b, X(340), YP(91), 11 * s, col(0xFFFFFF, 0.70f), 0);
    }
    roundPx(bx0, by, bx1 - bx0, 4 * s, 2 * s, col(0xFFFFFF, 0.25f));
    if (frac > 0) roundPx(bx0, by, (bx1 - bx0) * frac, 4 * s, 2 * s, col(accentMain()));

    // 卡片内三行歌词：上一句（暗）/ 当前句（高亮）/ 下一句（暗）
    if (lyricInCard) {
        const float fs = snap.config.lyricFontSizeCard / 100.0f;
        const int al = snap.config.lyricAlignCard;
        const float lx = (al == 0) ? X(190) : (al == 1 ? X(14) : X(366));
        const int ta = (al == 0) ? 1 : (al == 1 ? 0 : 2);
        const float y0l = Y(lyricAbove ? 6 : 116);

        // 行高随字号等比放大，字号 >100% 也不会重叠
        const float h1 = 11.5f * fs * 1.5f * s;
        const float h2 = 15.0f * fs * 1.5f * s;
        const float h4 = 10.5f * fs * 1.5f * s;

        char l1[200], l3[200], l4[200];
        const char* cur = snap.hasLyric ? snap.lyricCur.c_str()
                                       : (snap.lyricLoading ? "歌词加载中…" : "暂无歌词");
        // 可用宽度 = 卡片左右内边距之间（X(14)…X(366)），按字号算能放几列，放不下就滑动
        const float availPx = 352.0f * s;
        clipWidth(l1, sizeof l1, snap.lyricPrev.c_str(), colsForPx(availPx, 11.5f * fs * s));
        clipWidth(l3, sizeof l3, snap.lyricNext.c_str(), colsForPx(availPx, 11.5f * fs * s));
        const std::string l2 = marqueeText(g_mqCardCur, cur, colsForPx(availPx, 15.0f * fs * s), 110);
        textPx(l1, lx, y0l,          11.5f * fs * s, col(0xFFFFFF, 0.40f), ta);
        textPx(l2.c_str(), lx, y0l + h1,     15.0f * fs * s, col(0xFF6B6B, 1.0f), ta);
        textPx(l3, lx, y0l + h1 + h2, 11.5f * fs * s, col(0xFFFFFF, 0.40f), ta);
        if (snap.config.lyricTranslate && !snap.lyricTrCur.empty()) {
            clipWidth(l4, sizeof l4, snap.lyricTrCur.c_str(), colsForPx(availPx, 10.5f * fs * s));
            textPx(l4, lx, y0l + h1 + h2 + h1, 10.5f * fs * s, col(0xFFFFFF, 0.55f), ta);
        }
    }
}

// ---- 独立歌词面板（三行滚动，位置与缩放独立于歌曲卡片） --------------------------------------------------------------

// 卡片内歌词块高度（随字号增长，避免大字号时挤压重叠）
float lyricCardBlockH(const radio::Config& c) {
    if (c.lyricMode != radio::LYRIC_CARD) return 0.0f;
    const float fs = c.lyricFontSizeCard / 100.0f;
    float h = 11.5f * fs * 1.5f + 15.0f * fs * 1.5f + 11.5f * fs * 1.5f;
    if (c.lyricTranslate) h += 10.5f * fs * 1.5f;
    return h + 14.0f;
}

// 独立歌词面板高度
float lyricPanelH(const radio::Config& c) {
    const float fs = c.lyricFontSizePanel / 100.0f;
    float h = 20.0f * fs * 1.5f + 30.0f * fs * 1.5f + 20.0f * fs * 1.5f;
    if (c.lyricTranslate) h += 15.0f * fs * 1.5f;
    return h + 18.0f;
}

// 计算悬浮窗矩形，供歌词面板跟随定位复用
void cardRect(const radio::Snapshot& snap, float& x, float& y, float& w, float& h) {
    const float s = (g_H / 1080.0f) * (snap.config.cardSize / 100.0f);
    w = 380 * s;
    h = (112 + lyricCardBlockH(snap.config)) * s;
    const float margin = 28 * s;
    switch (snap.config.cardPos) {
        case 0: x = g_W - margin - w; y = margin; break;
        case 1: x = margin;           y = margin; break;
        case 2: x = (g_W - w) / 2;    y = margin; break;
        case 3: x = g_W - margin - w; y = g_H - margin - h; break;
        case 4: x = margin;           y = g_H - margin - h; break;
        default: x = (g_W - w) / 2;   y = g_H - margin - h; break;
    }
    x += g_W * snap.config.cardNudgeX / 100.0f;
    y += g_H * snap.config.cardNudgeY / 100.0f;
}

void drawLyricPanel(const radio::Snapshot& snap) {
    if (snap.config.lyricMode != radio::LYRIC_PANEL) return;
    // 与悬浮窗完全同进同退：悬浮窗因任何原因不显示（关闭模式 / 总开关 / 过场 / 暂停 / 当前模式下不该出现），
    // 歌词面板一起消失。cardVisible() 已包含上述全部判定，这里不再单独判断，避免两处规则漂移。
    if (!cardVisible(snap)) return;

    const float s = (g_H / 1080.0f) * (snap.config.lyricSize / 100.0f);
    const float H = lyricPanelH(snap.config) * s, margin = 40 * s;
    float W = 900 * s;
    float x = 0, y = 0;

    if (snap.config.lyricPos < 0) {
        // 跟随悬浮窗：宽度与左右边界完全对齐卡片。
        // 面板比卡片宽会把文字推到卡片外（右上角卡片最明显），所以这里直接取卡片宽度，
        // 三种对齐都只在卡片范围内生效，既不出卡片也不出屏幕。
        float cx0 = 0, cy0 = 0, cw = 0, ch = 0;
        cardRect(snap, cx0, cy0, cw, ch);
        W = cw;
        x = cx0;
        if (cy0 + ch / 2 < g_H / 2) y = cy0 + ch + 10 * s;
        else                        y = cy0 - H - 10 * s;
        if (y < margin) y = margin;
        if (y + H > g_H - margin) y = g_H - margin - H;
    } else {
        switch (snap.config.lyricPos) {
            case 0: x = g_W - margin - W; y = margin; break;
            case 1: x = margin;           y = margin; break;
            case 2: x = (g_W - W) / 2;    y = margin; break;
            case 3: x = g_W - margin - W; y = g_H - margin - H; break;
            case 4: x = margin;           y = g_H - margin - H; break;
            default: x = (g_W - W) / 2;   y = g_H - margin - H; break;
        }
    }

    g_alpha = 1.0f;
    {
        // 与卡片一致的淡出：切歌/上车提示即将结束时同步渐隐
        const uint64_t nowMs = GetTickCount64();
        if (snap.config.cardMode == radio::CARD_EVENT && g_showUntilMs > nowMs && (g_showUntilMs - nowMs) < 400)
            g_alpha = static_cast<float>(g_showUntilMs - nowMs) / 400.0f;
    }
    auto Y = [&](float px) { return y + px * s; };
    const float fs = snap.config.lyricFontSizePanel / 100.0f;
    const int al = snap.config.lyricAlignPanel;
    // 左右锚点按面板实际宽度算（跟随悬浮窗时面板宽度 = 卡片宽度）
    const float pad = 12 * s;
    const float lx = (al == 0) ? (x + W / 2) : (al == 1 ? (x + pad) : (x + W - pad));
    const int ta = (al == 0) ? 1 : (al == 1 ? 0 : 2);
    const float y0l = Y(9);

    const float h1 = 20.0f * fs * 1.5f * s;
    const float h2 = 30.0f * fs * 1.5f * s;

    char l1[260], l3[260], l4[260];
    const char* cur = snap.hasLyric ? snap.lyricCur.c_str()
                                   : (snap.lyricLoading ? "歌词加载中…" : "暂无歌词");
    // 可用宽度取面板内边距之间，放得下整句显示，放不下左右滑动
    const float availPx = W - 2 * pad;
    clipWidth(l1, sizeof l1, snap.lyricPrev.c_str(), colsForPx(availPx, 20 * fs * s));
    clipWidth(l3, sizeof l3, snap.lyricNext.c_str(), colsForPx(availPx, 20 * fs * s));
    const std::string l2 = marqueeText(g_mqPanelCur, cur, colsForPx(availPx, 30 * fs * s), 110);

    textPx(l1, lx, y0l,            20 * fs * s, col(0xFFFFFF, 0.38f), ta);
    textPx(l2.c_str(), lx, y0l + h1,       30 * fs * s, col(0xFF6B6B, 1.0f), ta);
    textPx(l3, lx, y0l + h1 + h2,  20 * fs * s, col(0xFFFFFF, 0.38f), ta);
    if (snap.config.lyricTranslate && !snap.lyricTrCur.empty()) {
        clipWidth(l4, sizeof l4, snap.lyricTrCur.c_str(), colsForPx(availPx, 15 * fs * s));
        textPx(l4, lx, y0l + h1 + h2 + h1, 15 * fs * s, col(0xFFFFFF, 0.52f), ta);
    }
}

// ---- 独立游戏内中文菜单 (F5 / RB+十字键左，完全脱离 Kerosene) --------------------------------------------------------

void drawCaptureHint() {
    if (g_captureTarget.load() < 0) return;
    const float s = g_H / 1080.0f;
    const char* msg = "按下新键绑定 · 回车/退格不可用 · Esc 取消";
    const float w = 420 * s, h = 62 * s;
    const float x = (g_W - w) / 2;
    const float y = g_H * 0.80f;
    roundPx(x, y, w, h, 10 * s, col(0x141218, 0.95f));
    rectPx(x, y, 4 * s, h, col(accentMain(), 1.0f));
    textPx(msg, x + w / 2 + 2 * s, y + 21 * s, 18 * s, col(0xFFFFFF), 1);
}

void drawStandaloneMenu(const radio::Snapshot& snap, const std::vector<radio::Playlist>& pls) {
    if (!g_menuOpen) return;
    g_provider = snap.config.provider;   // 标题与配色跟着当前后端走
    g_alpha = 1.0f;

    const float s = g_H / 1080.0f;
    const float W = 430 * s;
    const float x = 36 * s;
    const float y0 = 36 * s;
    const float hdrH = 66 * s;
    const float rowH = 31 * s;
    const float footH = 64 * s;
    const int rows = menuRowCount(g_menuPage, snap.config);
    const float totalH = hdrH + rows * rowH + footH;

    // 面板背景
    roundPx(x, y0, W, totalH, 10 * s, col(0x141218, 0.94f));
    // 网易云红顶栏
    roundPx(x, y0, W, hdrH, 10 * s, col(accentDeep(), 0.96f));
    rectPx(x, y0 + hdrH - 10 * s, W, 10 * s, col(accentDeep(), 0.96f));

    const char* pageTitle = brandName();
    if (g_menuPage == MP_WINDOW) pageTitle = "悬浮窗与歌词";
    else if (g_menuPage == MP_LINK) pageTitle = "车载联动 · 手柄 · 热键";

    textPx(pageTitle, x + 16 * s, y0 + 12 * s, 21 * s, col(0xFFFFFF), 0);
    // 版本标识：区分上游原版（v0.1.0）与本改版
    textPx(radio::kVersionTag, x + 16 * s + 172 * s, y0 + 19 * s, 11.5f * s, col(0xFFD9D9, 0.90f), 0);
    std::string accLine = snap.account.loggedIn
        ? ("已登录：" + snap.account.nickname + (snap.account.vipType > 0 ? " [VIP]" : ""))
        : "未登录 · 回车打开网页扫码登录";
    char accBuf[128];
    clipWidth(accBuf, sizeof accBuf, accLine.c_str(), 38);
    textPx(accBuf, x + 16 * s, y0 + 40 * s, 13 * s, col(0xFFE6E6, 0.92f), 0);
    const std::string closeHint = (g_menuPage == MP_MAIN)
        ? (hkName(snap.config.hkMenuVk, snap.config.hkMenuMod) + " 关闭")
        : std::string("Backspace 返回");
    textPx(closeHint.c_str(), x + W - 14 * s, y0 + 16 * s, 12.5f * s, col(0xFFFFFF, 0.80f), 2);

    if (g_plSelIdx >= static_cast<int>(pls.size())) g_plSelIdx = 0;
    std::string selPlName = pls.empty() ? "正在加载..." : pls[static_cast<size_t>(g_plSelIdx)].name;

    const char* labels[kMenuRowMax] = {nullptr};
    char vals[kMenuRowMax][96];
    memset(vals, 0, sizeof vals);

    if (g_menuPage == MP_MAIN) {
        labels[0] = "打开网页扫码登录 / 选歌控制台";
        labels[1] = "音乐平台（←→切换）";
        labels[2] = "播放 / 暂停";
        labels[3] = "下一首";
        labels[4] = "上一首";
        labels[5] = "切换歌单（←→选择，回车加载）";
        labels[6] = "播放模式";
        labels[7] = "电台音量";
        labels[8] = "音频音质";
        labels[9] = "下车 / 切台自动暂停";
        labels[10] = "悬浮窗与歌词 >";
        labels[11] = "车载联动 / 手柄 / 热键 >";
        labels[12] = "预览悬浮窗（8 秒）";

        snprintf(vals[0], sizeof vals[0], "127.0.0.1:%d >", snap.activeWebPort);
        snprintf(vals[1], sizeof vals[1], "< %s >",
                 snap.config.provider == radio::PROV_QQ ? "QQ音乐" : "网易云音乐");
        snprintf(vals[2], sizeof vals[2], "%s · %s", snap.loading ? "缓冲中..." : (snap.playing ? "正在播放" : "已暂停"),
                 hkName(snap.config.hkPlayVk, snap.config.hkPlayMod).c_str());
        snprintf(vals[3], sizeof vals[3], "%s", hkName(snap.config.hkNextVk, snap.config.hkNextMod).c_str());
        snprintf(vals[4], sizeof vals[4], "%s", hkName(snap.config.hkPrevVk, snap.config.hkPrevMod).c_str());
        {
            char plClip[72];
            clipWidth(plClip, sizeof plClip, selPlName.c_str(), 18);
            snprintf(vals[5], sizeof vals[5], "< %s >", plClip);
        }
        snprintf(vals[6], sizeof vals[6], "< %s >", kPlayModeNames[snap.config.playMode]);
        snprintf(vals[7], sizeof vals[7], "< %d%% >", snap.config.volume);
        snprintf(vals[8], sizeof vals[8], "< %s >", kQualityNames[snap.config.quality]);
        snprintf(vals[9], sizeof vals[9], "%s", snap.config.pauseOnExit ? "开启" : "关闭");
        snprintf(vals[10], sizeof vals[10], "进入 >");
        snprintf(vals[11], sizeof vals[11], "进入 >");
        snprintf(vals[12], sizeof vals[12], "点击预览");
    } else if (g_menuPage == MP_WINDOW) {
        const auto rows = windowRows(snap.config);
        const int n = static_cast<int>(rows.size()) < kMenuRowMax ? static_cast<int>(rows.size()) : kMenuRowMax;
        for (int i = 0; i < n; ++i) {
            switch (rows[static_cast<size_t>(i)]) {
                case W_CARDMODE:
                    labels[i] = "悬浮窗显示模式";
                    snprintf(vals[i], sizeof vals[i], "< %s >", kCardNames[snap.config.cardMode]);
                    break;
                case W_CARDPOS:
                    labels[i] = "悬浮窗停靠位置";
                    snprintf(vals[i], sizeof vals[i], "< %s >", kPosNames[snap.config.cardPos]);
                    break;
                case W_CARDSIZE:
                    labels[i] = "悬浮窗缩放比例";
                    snprintf(vals[i], sizeof vals[i], "< %d%% >", snap.config.cardSize);
                    break;
                case W_LYRICMODE:
                    labels[i] = "歌词显示形式";
                    snprintf(vals[i], sizeof vals[i], "< %s >", kLyricNames[snap.config.lyricMode]);
                    break;
                case W_CARD_FONT:
                    labels[i] = "卡片歌词字号";
                    snprintf(vals[i], sizeof vals[i], "< %d%% >", snap.config.lyricFontSizeCard);
                    break;
                case W_CARD_POS:
                    labels[i] = "卡片歌词位置";
                    snprintf(vals[i], sizeof vals[i], "< %s >", kLyricCardPosNames[snap.config.lyricCardPos ? 1 : 0]);
                    break;
                case W_CARD_ALIGN:
                    labels[i] = "卡片歌词对齐";
                    snprintf(vals[i], sizeof vals[i], "< %s >", kLyricAlignNames[std::max(0, std::min(2, snap.config.lyricAlignCard))]);
                    break;
                case W_PANEL_FONT:
                    labels[i] = "歌词面板字号";
                    snprintf(vals[i], sizeof vals[i], "< %d%% >", snap.config.lyricFontSizePanel);
                    break;
                case W_PANEL_ALIGN:
                    labels[i] = "歌词面板对齐";
                    snprintf(vals[i], sizeof vals[i], "< %s >", kLyricAlignNames[std::max(0, std::min(2, snap.config.lyricAlignPanel))]);
                    break;
                case W_PANEL_POS:
                    labels[i] = "歌词面板位置";
                    snprintf(vals[i], sizeof vals[i], "< %s >", kLyricPosNames[std::max(0, std::min(6, snap.config.lyricPos + 1))]);
                    break;
                case W_PANEL_SIZE:
                    labels[i] = "歌词面板缩放";
                    snprintf(vals[i], sizeof vals[i], "< %d%% >", snap.config.lyricSize);
                    break;
                case W_TRANS:
                    labels[i] = "歌词翻译";
                    snprintf(vals[i], sizeof vals[i], "< %s >", snap.config.lyricTranslate ? "开启" : "关闭");
                    break;
                case W_HIDECUT:
                    labels[i] = "过场动画时隐藏";
                    snprintf(vals[i], sizeof vals[i], "< %s >", snap.config.hideInCutscene ? "开启" : "关闭");
                    break;
                case W_HIDEPAUSE:
                    labels[i] = "游戏暂停时隐藏";
                    snprintf(vals[i], sizeof vals[i], "< %s >", snap.config.hideWhenPaused ? "开启" : "关闭");
                    break;
                case W_PREVIEW:
                    labels[i] = "预览悬浮窗（8 秒）";
                    snprintf(vals[i], sizeof vals[i], "点击预览");
                    break;
                case W_CLEARCACHE:
                    labels[i] = "清空缓存（封面+音频）";
                    snprintf(vals[i], sizeof vals[i], "回车执行");
                    break;
            }
        }
    } else {
        labels[0] = "启用车载电台联动";
        labels[1] = "车内自动播放触发方式";
        labels[2] = "手柄车内快捷键";
        labels[3] = "热键：呼出菜单";
        labels[4] = "热键：播放 / 暂停";
        labels[5] = "热键：下一首";
        labels[6] = "热键：上一首";
        labels[7] = "手柄呼出菜单（回车重设）";
        labels[8] = "关闭手柄呼出菜单";
        labels[9] = "恢复默认热键";

        snprintf(vals[0], sizeof vals[0], "%s", snap.config.enabled ? "开启" : "关闭");
        snprintf(vals[1], sizeof vals[1], "< %s >", kTriggerNames[snap.config.triggerMode]);
        snprintf(vals[2], sizeof vals[2], "< %s >", kPadNames[snap.config.padMode]);
        snprintf(vals[3], sizeof vals[3], "< %s >", hkName(snap.config.hkMenuVk, snap.config.hkMenuMod).c_str());
        snprintf(vals[4], sizeof vals[4], "< %s >", hkName(snap.config.hkPlayVk, snap.config.hkPlayMod).c_str());
        snprintf(vals[5], sizeof vals[5], "< %s >", hkName(snap.config.hkNextVk, snap.config.hkNextMod).c_str());
        snprintf(vals[6], sizeof vals[6], "< %s >", hkName(snap.config.hkPrevVk, snap.config.hkPrevMod).c_str());
        if (g_padCapture.load()) {
            // 正在等玩家按键：把这一行换成实时提示，别让人以为卡住了
            snprintf(vals[7], sizeof vals[7], "%s",
                     g_padCapHasKey.load() ? "松开即保存…" : "请按键…（B 取消）");
        } else {
            snprintf(vals[7], sizeof vals[7], "%s",
                     padComboText(snap.config.padMenuMod, snap.config.padMenuKey).c_str());
        }
        snprintf(vals[8], sizeof vals[8], "%s", snap.config.padMenuKey > 0 ? "回车关闭" : "已关闭");
        snprintf(vals[9], sizeof vals[9], "回车执行");
    }

    if (g_menuSel >= rows) g_menuSel = 0;
    for (int i = 0; i < rows; ++i) {
        const float ry = y0 + hdrH + i * rowH;
        const bool sel = (i == g_menuSel);
        if (sel) {
            rectPx(x + 4 * s, ry + 1 * s, W - 8 * s, rowH - 2 * s, col(accentMain(), 0.30f));
            rectPx(x + 4 * s, ry + 1 * s, 3.5f * s, rowH - 2 * s, col(accentMain(), 1.0f));
        }
        uint32_t lc = sel ? col(0xFFFFFF, 1.0f) : col(0xDCD8E4, 0.90f);
        uint32_t vc = sel ? col(0xFF9C9C, 1.0f) : col(0x9E98AC, 0.92f);
        if (labels[i]) textPx(labels[i], x + 16 * s, ry + 7 * s, 14 * s, lc, 0);
        textPx(vals[i], x + W - 14 * s, ry + 7 * s, 13.5f * s, vc, 2);
    }

    // 底部实时状态栏
    const float fy = y0 + hdrH + rows * rowH;
    rectPx(x + 10 * s, fy, W - 20 * s, 1 * s, col(0xFFFFFF, 0.14f));
    std::string nowLine = snap.hasTrack
        ? ("曲目：" + snap.currentTrack.artist + " - " + snap.currentTrack.title)
        : ("状态：" + snap.statusHint);
    char nowClip[160];
    clipWidth(nowClip, sizeof nowClip, nowLine.c_str(), 44);
    textPx(nowClip, x + 14 * s, fy + 10 * s, 13 * s, col(0xFFFFFF, 0.88f), 0);

    char subLine[200];
    const bool onPadMenuRow = (g_menuPage == MP_LINK && g_menuSel == 7);
    if (g_padCapture.load()) {
        snprintf(subLine, sizeof subLine, "按住修饰键再按触发键，全部松开即保存；B 取消");
        textPx(subLine, x + 14 * s, fy + 34 * s, 12 * s, col(0xFFC24A, 0.95f), 0);
    } else if (onPadMenuRow && padComboUsesTrigger(snap.config.padMenuMod, snap.config.padMenuKey)) {
        // 选了扳机就在这一行提醒一句：扳机在游戏里是油门 / 刹车，拿来开菜单会顺带踩下去
        snprintf(subLine, sizeof subLine, "注意：扳机是油门 / 刹车，拿来开菜单会顺带踩下去");
        textPx(subLine, x + 14 * s, fy + 34 * s, 12 * s, col(0xFFC24A, 0.95f), 0);
    } else {
        snprintf(subLine, sizeof subLine, "电台：%s   |   ↑↓选择  ←→调整  回车确认", snap.gameRadioText.c_str());
        textPx(subLine, x + 14 * s, fy + 34 * s, 12 * s, col(0xA6A0B5, 0.85f), 0);
    }
}

void handleMenuAction(int sel, int dir, const std::vector<radio::Playlist>& pls) {
    // dir: 0=Enter, -1=Left, +1=Right
    auto& eng = radio::RadioEngine::instance();
    radio::Config cfg = eng.getConfig();
    bool cfgChanged = false;
    const uint64_t now = GetTickCount64();
    auto preview = [&]() { g_previewUntilMs = now + 8000; };

    if (g_menuPage == MP_MAIN) {
        switch (sel) {
            case 0:
                if (dir == 0) openWebBrowser();
                break;
            case 1: {
                // 左右键切换平台；回车等同于打开控制台
                if (dir == 0) { openWebBrowser(); break; }
                const int np = (cfg.provider == radio::PROV_QQ) ? radio::PROV_NETEASE : radio::PROV_QQ;
                eng.setProvider(np);
                g_provider = np;
                // 目标平台没有存过登录信息，直接把扫码页面弹出来
                if (!eng.hasSavedLogin(np)) {
                    showNotification((std::string(brandShort()) + "电台：尚未登录，已打开扫码页面").c_str());
                    openWebBrowser();
                } else {
                    showNotification((std::string(brandShort()) + "电台：已切换音乐平台").c_str());
                }
                break;
            }
            case 2:
                if (dir == 0) { eng.togglePlayPause(); if (g_inCar) g_ride = true; showCardMs(); }
                break;
            case 3:
                if (dir == 0) { eng.next(false); showCardMs(); }
                break;
            case 4:
                if (dir == 0) { eng.prev(); showCardMs(); }
                break;
            case 5:
                if (!pls.empty()) {
                    if (dir != 0) {
                        g_plSelIdx = (g_plSelIdx + dir + static_cast<int>(pls.size())) % static_cast<int>(pls.size());
                    } else {
                        const auto& p = pls[static_cast<size_t>(g_plSelIdx)];
                        eng.loadPlaylistAsync(p.id, true);
                        showNotification((std::string(brandShort()) + "电台：正在加载歌单「" + p.name + "」").c_str());
                        showCardMs(7000);
                    }
                }
                break;
            case 6:
                cfg.playMode = (cfg.playMode + (dir == 0 ? 1 : dir) + 3) % 3;
                cfgChanged = true;
                break;
            case 7: {
                int step = (dir == 0) ? 5 : (dir * 5);
                cfg.volume = cfg.volume + step;
                if (cfg.volume < 0) cfg.volume = 0;
                if (cfg.volume > 100) cfg.volume = 100;
                cfgChanged = true;
                break;
            }
            case 8:
                cfg.quality = (cfg.quality + (dir == 0 ? 1 : dir) + 3) % 3;
                cfgChanged = true;
                break;
            case 9:
                cfg.pauseOnExit = !cfg.pauseOnExit;
                cfgChanged = true;
                break;
            case 10:
                if (dir == 0) { g_menuPage = MP_WINDOW; g_menuSel = 0; }
                break;
            case 11:
                if (dir == 0) { g_menuPage = MP_LINK; g_menuSel = 0; }
                break;
            case 12:
                if (dir == 0) preview();
                break;
        }
    } else if (g_menuPage == MP_WINDOW) {
        const auto rows = windowRows(cfg);
        const int rid = (sel >= 0 && sel < static_cast<int>(rows.size())) ? rows[static_cast<size_t>(sel)] : -1;
        switch (rid) {
            case W_CARDMODE:
                cfg.cardMode = (cfg.cardMode + (dir == 0 ? 1 : dir) + 5) % 5;
                cfgChanged = true;
                if (cfg.cardMode == radio::CARD_OFF) g_previewUntilMs = 0;   // 关闭时立即隐藏
                break;
            case W_CARDPOS:
                cfg.cardPos = (cfg.cardPos + (dir == 0 ? 1 : dir) + 6) % 6;
                cfgChanged = true; preview();
                break;
            case W_CARDSIZE: {
                int step = (dir == 0) ? 10 : (dir * 10);
                cfg.cardSize += step;
                if (cfg.cardSize < 50) cfg.cardSize = 50;
                if (cfg.cardSize > 200) cfg.cardSize = 200;
                cfgChanged = true; preview();
                break;
            }
            case W_LYRICMODE:
                cfg.lyricMode = (cfg.lyricMode + (dir == 0 ? 1 : dir) + 3) % 3;
                cfgChanged = true; preview();
                break;
            case W_CARD_FONT: {
                int step = (dir == 0) ? 10 : (dir * 10);
                cfg.lyricFontSizeCard += step;
                if (cfg.lyricFontSizeCard < 50) cfg.lyricFontSizeCard = 50;
                if (cfg.lyricFontSizeCard > 200) cfg.lyricFontSizeCard = 200;
                cfgChanged = true; preview();
                break;
            }
            case W_CARD_POS:
                cfg.lyricCardPos = (cfg.lyricCardPos + (dir == 0 ? 1 : dir) + 2) % 2;
                cfgChanged = true; preview();
                break;
            case W_CARD_ALIGN:
                cfg.lyricAlignCard = (cfg.lyricAlignCard + (dir == 0 ? 1 : dir) + 3) % 3;
                cfgChanged = true; preview();
                break;
            case W_PANEL_FONT: {
                int step = (dir == 0) ? 10 : (dir * 10);
                cfg.lyricFontSizePanel += step;
                if (cfg.lyricFontSizePanel < 50) cfg.lyricFontSizePanel = 50;
                if (cfg.lyricFontSizePanel > 200) cfg.lyricFontSizePanel = 200;
                cfgChanged = true; preview();
                break;
            }
            case W_PANEL_ALIGN:
                cfg.lyricAlignPanel = (cfg.lyricAlignPanel + (dir == 0 ? 1 : dir) + 3) % 3;
                cfgChanged = true; preview();
                break;
            case W_PANEL_POS: {
                int idx = cfg.lyricPos + 1;                       // -1..5 → 0..6
                idx = (idx + (dir == 0 ? 1 : dir) + 7) % 7;
                cfg.lyricPos = idx - 1;
                cfgChanged = true; preview();
                break;
            }
            case W_PANEL_SIZE: {
                int step = (dir == 0) ? 10 : (dir * 10);
                cfg.lyricSize += step;
                if (cfg.lyricSize < 50) cfg.lyricSize = 50;
                if (cfg.lyricSize > 200) cfg.lyricSize = 200;
                cfgChanged = true; preview();
                break;
            }
            case W_TRANS:
                cfg.lyricTranslate = !cfg.lyricTranslate;
                cfgChanged = true; preview();
                break;
            case W_HIDECUT:
                cfg.hideInCutscene = !cfg.hideInCutscene;
                cfgChanged = true;
                break;
            case W_HIDEPAUSE:
                cfg.hideWhenPaused = !cfg.hideWhenPaused;
                cfgChanged = true;
                break;
            case W_PREVIEW:
                if (dir == 0) preview();
                break;
            case W_CLEARCACHE:
                if (dir == 0) {
                    uint64_t freed = eng.clearCache();
                    char msg[128];
                    snprintf(msg, sizeof msg, "已清空缓存，释放 %.1f MB", static_cast<double>(freed) / 1048576.0);
                    showNotification(msg);
                }
                break;
        }
    } else {
        switch (sel) {
            case 0:
                cfg.enabled = !cfg.enabled;
                cfgChanged = true;
                break;
            case 1:
                cfg.triggerMode = (cfg.triggerMode + (dir == 0 ? 1 : dir) + 4) % 4;
                cfgChanged = true;
                break;
            case 2:
                cfg.padMode = (cfg.padMode + (dir == 0 ? 1 : dir) + 3) % 3;
                cfgChanged = true;
                break;
            case 3: case 4: case 5: case 6:
                if (dir == 0) {
                    g_captureTarget.store(sel - 3);
                    showNotification("请按下要绑定的新键，Esc 取消");
                }
                break;
            case 7:   // 手柄呼出菜单：回车进入捕获，等玩家按组合键（菜单保持打开，能看到结果）
                if (dir == 0) {
                    g_captureTarget.store(-1);
                    g_padCapMod.store(0);
                    g_padCapKey.store(0);
                    g_padCapHasKey.store(false);
                    g_padCapture.store(true);
                    g_padCapStartMs.store(GetTickCount64());
                }
                break;
            case 8:   // 关闭手柄呼出菜单（键盘热键不受影响）
                if (dir == 0) {
                    if (cfg.padMenuKey <= 0) {
                        showNotification("手柄呼出菜单已经是关闭状态");
                    } else {
                        cfg.padMenuMod = 0;
                        cfg.padMenuKey = 0;
                        cfgChanged = true;
                        showNotification("已关闭手柄呼出菜单，键盘热键不受影响");
                    }
                }
                break;
            case 9:
                if (dir == 0) {
                    cfg.hkMenuVk = 0x74; cfg.hkMenuMod = 0;   // F5
                    cfg.hkPlayVk = 'P';  cfg.hkPlayMod = 1;   // Alt+P
                    cfg.hkNextVk = 0x27; cfg.hkNextMod = 1;   // Alt+→
                    cfg.hkPrevVk = 0x25; cfg.hkPrevMod = 1;   // Alt+←
                    cfg.padMenuMod = 10; cfg.padMenuKey = 3;  // RB + 十字键左
                    cfgChanged = true;
                    showNotification("热键已恢复默认");
                }
                break;
        }
    }

    if (cfgChanged) eng.updateConfig(cfg);
}

bool safeNow() {
    if (!PLAYER::PLAYER_PED_ID().valid()) return false;
    if (DLC::GET_IS_LOADING_SCREEN_ACTIVE()) return false;
    if (!CAM::IS_SCREEN_FADED_IN()) return false;
    return true;
}

std::string resolveDataDir() {
    wchar_t modPath[MAX_PATH]{};
    // ViceHook shadow-copies .asi plugins into %TEMP%\ViceHook\<pid>-N\, whereas ViceHook.dll itself
    // always stays loaded directly from the real Larp\mods\ directory on H:.
    HMODULE anchor = GetModuleHandleW(L"ViceHook.dll");
    if (!anchor) anchor = g_hModule;
    if (anchor && GetModuleFileNameW(anchor, modPath, MAX_PATH) > 0) {
        std::wstring p(modPath);
        size_t sl = p.find_last_of(L"\\/");
        if (sl != std::wstring::npos) {
            return radio::utf8FromWide(p.substr(0, sl + 1) + L"NetEaseRadio\\");
        }
    }
    return "NetEaseRadio\\";
}

void scriptMain() {
    auto& eng = radio::RadioEngine::instance();
    // 被新副本接管过的旧实例：ViceHook 若还留着它的脚本注册，每帧都会调到这里。
    // 直接返回，免得旧副本又画一份菜单、又抢一遍输入。
    if (eng.isRetired()) return;
    eng.setToastCallback([](const char* utf8) { showNotification(utf8); });
    eng.start(resolveDataDir(), true);
    g_provider = eng.getConfig().provider;   // 启动时就按已保存的后端决定标题与配色
    int port = radio::WebServer::instance().start(eng.getConfig().webPort);

    if (HMODULE vh = GetModuleHandleW(L"ViceHook.dll")) {
        g_getPad = reinterpret_cast<GetPadFn>(GetProcAddress(vh, "getPadState"));
    }

    char initMsg[256];
    snprintf(initMsg, sizeof initMsg,
             "%s %s（%s）已加载 — 按 F5 打开菜单，网页控制台 http://127.0.0.1:%d | 交流群 %s「%s」",
             brandName(), radio::kVersionTag, radio::kForkLabel, port, kQqGroup, kQqGroupName);
    logLine(initMsg);

    // 左下角提示：先报版本（方便一眼确认跑的是哪一版），再报交流群。
    // 两条会堆叠显示，最多同时挂三条。
    {
        char toastMsg[128];
        snprintf(toastMsg, sizeof toastMsg, "%s %s 已加载（F5 菜单）", brandName(), radio::kVersionTag);
        showNotification(toastMsg);
        snprintf(toastMsg, sizeof toastMsg, "QQ群 %s「%s」", kQqGroup, kQqGroupName);
        showNotification(toastMsg);
    }

    uint64_t lastPollMs = 0;
    while (!g_exiting.load()) {
        const uint64_t now = GetTickCount64();
        if (now - g_lastWinMs > 2000) {
            g_lastWinMs = now;
            readWindow();
        }

        const radio::Snapshot snap = eng.getSnapshot();
        const std::vector<radio::Playlist> pls = eng.getPlaylists();
        syncHotkeys(snap.config);

        // 1. 消费键盘队列
        while (true) {
            KeyEvt ev{};
            {
                std::lock_guard<std::mutex> lk(g_keyMu);
                if (g_keyQueue.empty()) break;
                ev = g_keyQueue.front();
                g_keyQueue.pop();
            }
            if (ev == KE_CAPTURED) {
                const int t = g_captureTarget.exchange(-1);
                if (t >= 0) {
                    const int vk = g_capVk.load();
                    const int md = g_capMod.load();
                    radio::Config c = snap.config;
                    if (t == 0)      { c.hkMenuVk = vk; c.hkMenuMod = md; }
                    else if (t == 1) { c.hkPlayVk = vk; c.hkPlayMod = md; }
                    else if (t == 2) { c.hkNextVk = vk; c.hkNextMod = md; }
                    else             { c.hkPrevVk = vk; c.hkPrevMod = md; }
                    eng.updateConfig(c);
                    syncHotkeys(c);
                    char msg[128];
                    snprintf(msg, sizeof msg, "热键已绑定：%s", hkName(vk, md).c_str());
                    showNotification(msg);
                }
                continue;
            }
            if (ev == KE_CAP_CANCEL) {
                g_captureTarget.store(-1);
                if (g_padCapture.load()) {          // Esc 同时取消手柄热键捕获
                    g_padCapture.store(false);
                    g_padCapHasKey.store(false);
                }
                showNotification("已取消热键设置");
                continue;
            }
            if (ev == KE_CAP_REJECT) {
                showNotification("回车 / 退格 / Esc 保留给菜单，请换一个键");
                continue;      // 保持捕获状态，等下一个键
            }
            if (ev == KE_TOGGLE_MENU) {
                // 正在等手柄按键时按 F5：先退出捕获，免得菜单开着却收不到手柄导航
                if (g_padCapture.load()) {
                    g_padCapture.store(false);
                    g_padCapHasKey.store(false);
                }
                g_menuOpen = !g_menuOpen;
                if (g_menuOpen) { g_menuPage = MP_MAIN; g_menuSel = 0; }
            } else if (ev == KE_ALT_PLAY) {
                eng.togglePlayPause();
                if (g_inCar) g_ride = true;
                showCardMs();
            } else if (ev == KE_ALT_NEXT) {
                eng.next(false);
                showCardMs();
            } else if (ev == KE_ALT_PREV) {
                eng.prev();
                showCardMs();
            } else if (g_menuOpen) {
                {
                    const int rows = menuRowCount(g_menuPage, snap.config);
                    if (ev == KE_UP)   g_menuSel = (g_menuSel - 1 + rows) % rows;
                    if (ev == KE_DOWN) g_menuSel = (g_menuSel + 1) % rows;
                }
                if (ev == KE_LEFT)  handleMenuAction(g_menuSel, -1, pls);
                if (ev == KE_RIGHT) handleMenuAction(g_menuSel, +1, pls);
                if (ev == KE_ENTER) handleMenuAction(g_menuSel, 0, pls);
                if (ev == KE_BACK) {
                    if (g_menuPage != MP_MAIN) { g_menuPage = MP_MAIN; g_menuSel = 0; }
                    else { g_menuOpen = false; g_captureTarget.store(-1); }
                }
            }
        }

        // 2. 处理手柄输入（呼出菜单的组合键可配置；菜单开启时导航；车内快捷键切歌）
        if (g_getPad) {
            Pad p{};
            if (g_getPad(&p)) {
                const Pad prev = g_prevPad;
                const unsigned short cur = p.buttons;
                const unsigned short pressed = cur & ~prev.buttons;
                g_prevPad = p;

                // —— 手柄热键捕获态 ——
                // 按下的第一个键记为触发键，此时仍按住的其它键记为修饰键，全部松开时保存。
                // B 不参与绑定（菜单里要用），所以捕获态下按 B 就是取消。
                if (g_padCapture.load()) {
                    blockGameInput(VH_BLOCK_PAD_NAV);   // 捕获期间别让游戏跟着响应
                    if (GetTickCount64() - g_padCapStartMs.load() > 15000) {
                        g_padCapture.store(false);
                        g_padCapHasKey.store(false);
                        showNotification("手柄热键设置超时，已取消");
                    } else if (pressed & kB) {
                        g_padCapture.store(false);
                        g_padCapHasKey.store(false);
                        showNotification("已取消手柄热键设置");
                    } else {
                        // 每来一个新的按下沿就刷新一次：最后按下的当触发键，此时仍按住的当修饰键。
                        // 这样「先按住 RB 再按左」会得到 RB + 左，而不是把 RB 当成触发键。
                        const int code = firstPressedCode(p, prev);
                        if (code > 0 && code != kB) {
                            g_padCapKey.store(code);
                            g_padCapMod.store(firstHeldCode(p, code));
                            g_padCapHasKey.store(true);
                        } else if (g_padCapHasKey.load() && cur == 0 &&
                                   p.lt <= kPadTrigDown && p.rt <= kPadTrigDown) {
                            // 全部松开，可以落盘了
                            const int m = g_padCapMod.load();
                            const int k = g_padCapKey.load();
                            if (m == 0 && padCodeIsMenuOp(k)) {
                                // 单键 + 菜单操作键：绑了之后菜单里就没法用它了，让玩家补一个肩键
                                showNotification("这个键菜单里要用，请再按住一个肩键（如 RB + A）");
                                g_padCapHasKey.store(false);
                            } else {
                                radio::Config c = snap.config;
                                c.padMenuMod = m;
                                c.padMenuKey = k;
                                eng.updateConfig(c);
                                g_padCapture.store(false);
                                g_padCapHasKey.store(false);
                                const std::string txt = "手柄菜单键已绑定：" + padComboText(m, k);
                                showNotification(txt.c_str());
                            }
                        }
                    }
                } else {
                    // 呼出菜单：触发键的按下沿 + 修饰键按住（修饰键 0 表示单键直接呼出）。
                    // 菜单开着时这个组合照样生效，所以同一个键既能开也能关，跟 F5 一致。
                    bool hotkeyHit = false;
                    const int modCode = snap.config.padMenuMod;
                    const int keyCode = snap.config.padMenuKey;
                    if (keyCode > 0 && keyCode < kPadCodeCount) {
                        const PadEdge keyEdge = padEdgeOf(keyCode, p, prev);
                        if (keyEdge.pressed) {
                            const bool modOk = (modCode <= 0) || padEdgeOf(modCode, p, prev).down;
                            hotkeyHit = modOk;
                        }
                    }

                    if (hotkeyHit) {
                        g_menuOpen = !g_menuOpen;
                        if (g_menuOpen) { g_menuPage = MP_MAIN; g_menuSel = 0; }
                    } else if (g_menuOpen) {
                        {
                            const int rows = menuRowCount(g_menuPage, snap.config);
                            if (pressed & kUp)   g_menuSel = (g_menuSel - 1 + rows) % rows;
                            if (pressed & kDown) g_menuSel = (g_menuSel + 1) % rows;
                        }
                        if (pressed & kLeft)  handleMenuAction(g_menuSel, -1, pls);
                        if (pressed & kRight) handleMenuAction(g_menuSel, +1, pls);
                        if (pressed & kA)     handleMenuAction(g_menuSel, 0, pls);
                        if (pressed & kB) {
                            if (g_menuPage != MP_MAIN) { g_menuPage = MP_MAIN; g_menuSel = 0; }
                            else { g_menuOpen = false; g_captureTarget.store(-1); }
                        }
                    } else if (snap.config.enabled && g_inCar && snap.config.padMode != radio::PAD_OFF) {
                        if (snap.config.padMode == radio::PAD_RS_DPAD) {
                            if (cur & kRS) {
                                blockGameInput(VH_BLOCK_PAD_NAV);
                                if (pressed & kUp)    { eng.togglePlayPause(); g_played = true; g_ride = true; showCardMs(); }
                                if (pressed & kRight) { eng.next(false); showCardMs(); }
                                if (pressed & kLeft)  { eng.prev(); showCardMs(); }
                            }
                        } else if (snap.config.padMode == radio::PAD_AX && mediaHere()) {
                            if (pressed & kA) { eng.togglePlayPause(); g_played = true; g_ride = true; showCardMs(); }
                            if (pressed & kX) { eng.next(false); showCardMs(); }
                        }
                    }
                }   // 捕获态 / 正常输入
            } else {
                g_prevPad = Pad{};
            }
        }

        if (g_menuOpen) {
            blockGameInput(VH_BLOCK_KEYBOARD | VH_BLOCK_PAD_NAV);
        }

        // 3. 切歌/播放状态变化时自动弹出卡片
        int64_t curTid = snap.hasTrack ? snap.currentTrack.id : -1;
        if (curTid != g_lastTrackId || snap.playing != g_lastPlaying) {
            g_lastTrackId = curTid;
            g_lastPlaying = snap.playing;
            if (mediaHere()) showCardMs();
        }

        // 4. 每 250ms 检查载具与游戏电台状态
        if (now - lastPollMs >= 250) {
            lastPollMs = now;
            if (safeNow()) {
                bool inCar = PED::IS_PED_IN_ANY_VEHICLE(PLAYER::PLAYER_PED_ID(), FALSE, FALSE, FALSE) != FALSE;
                bool wasInCar = g_inCar;
                g_inCar = inCar;

                int ridx = -1;
                bool rOff = false, rOnDemand = false;
                std::string radioTxt = "步行中";
                if (inCar) {
                    ridx = AUDIO::GET_PLAYER_RADIO_STATION_INDEX();
                    rOff = (ridx < 0 || ridx > 254);
                    rOnDemand = (ridx == kOnDemandIndex);
                    if (rOnDemand) radioTxt = "ON DEMAND 频道";
                    else if (rOff) radioTxt = "车内电台已关闭";
                    else radioTxt = "游戏电台 #" + std::to_string(ridx);
                }
                eng.setGameState(inCar, radioTxt, inCar ? ridx : -999);
                if (inCar && ridx != g_lastRidx) {
                    g_lastRidx = ridx;
                    eng.log("Radio index -> " + std::to_string(ridx) +
                            (rOff ? " (off)" : "") + (rOnDemand ? " (onDemand)" : ""));
                }

                // 过场动画 / 游戏暂停菜单检测（SDK 无 IS_CUTSCENE_ACTIVE / IS_PAUSE_MENU_ACTIVE，用替代信号）
                g_cutscene = (CAM::IS_GAMEPLAY_CAM_RENDERING() == FALSE) || (CAM::IS_SCREEN_FADED_OUT() != FALSE);
                {
                    int gt = MISC::GET_GAME_TIMER();
                    if (gt == g_lastGameTimer) {
                        if (g_pauseTicks < 1000) ++g_pauseTicks;
                    } else {
                        g_lastGameTimer = gt;
                        g_pauseTicks = 0;
                    }
                    g_gamePaused = (g_pauseTicks >= 8);   // 游戏时间连续约 2 秒不走 → 判定暂停
                }

                if (wasInCar && !inCar && g_ride && !g_wanted) {
                    if (snap.config.enabled && snap.config.pauseOnExit && snap.playing) {
                        eng.pause();
                        g_pausedByExit = true;
                    }
                    g_ride = false;
                }

                if (!snap.config.enabled) {
                    g_wanted = false;
                    g_played = false;
                    g_wantRaw = false;
                    g_wantSame = 0;
                } else {
                    // 上次是"下车自动暂停"→ 这次上车直接恢复，不受电台索引判定影响
                    if (inCar && !wasInCar && g_pausedByExit) {
                        if (snap.config.triggerMode != radio::TRIG_MANUAL_ONLY && !snap.userPaused && !snap.playing) {
                            eng.play();
                            g_played = true;
                            g_ride = true;
                        }
                        g_pausedByExit = false;
                    }

                    bool want = false;
                    if (inCar) {
                        if (snap.config.triggerMode == radio::TRIG_RADIO_OFF) want = rOff;
                        else if (snap.config.triggerMode == radio::TRIG_ON_DEMAND) want = rOnDemand;
                        else if (snap.config.triggerMode == radio::TRIG_ANY_VEHICLE) want = true;
                    }
                    // 上下车瞬间电台索引会抖一下，要求连续 3 次(约 750ms)一致才生效，
                    // 否则会出现"刚响一声又停"的假动作
                    if (want != g_wantRaw) {
                        g_wantRaw = want;
                        g_wantSame = 1;
                    } else if (g_wantSame < 3) {
                        ++g_wantSame;
                    }
                    const bool wantStable = (g_wantSame >= 3) ? g_wantRaw : g_wanted;

                    {
                        const int w = want ? 1 : 0;
                        if (w != g_lastWantLogged || wantStable != g_lastWantStable) {
                            g_lastWantLogged = w;
                            g_lastWantStable = wantStable;
                            radio::RadioEngine::instance().log(
                                std::string("Trigger: want=") + (want ? "1" : "0") +
                                " stable=" + (wantStable ? "1" : "0") +
                                " inCar=" + (inCar ? "1" : "0") +
                                " ridx=" + std::to_string(ridx) +
                                " rOff=" + (rOff ? "1" : "0") +
                                " onDemand=" + (rOnDemand ? "1" : "0") +
                                " played=" + (g_played ? "1" : "0") +
                                " playing=" + (snap.playing ? "1" : "0") +
                                " userPaused=" + (snap.userPaused ? "1" : "0"));
                        }
                    }

                    if (wantStable && !g_wanted) {
                        g_played = false;
                        showCardMs(8000);
                    }
                    if (wantStable) {
                        if (!g_played) {
                            g_played = true;
                            g_ride = true;
                            // 用户手动暂停过就不自动续播（按播放键/切歌/选歌才会解除）
                            if (!snap.playing && !snap.userPaused) eng.play();
                        }
                    } else if (g_wanted) {
                        if (snap.config.pauseOnExit && snap.playing) {
                            eng.pause();
                            if (!inCar) g_pausedByExit = true;
                        }
                        g_ride = false;
                    }
                    g_wanted = wantStable;
                }
            }
        }

        // 5. 绘制歌曲卡片与独立菜单
        drawCard(snap);
        drawLyricPanel(snap);
        drawStandaloneMenu(snap, pls);
        drawCaptureHint();

        scriptWait(0);
    }
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID /*lpReserved*/) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        g_hModule = hModule;

        // 把本模块钉死在进程里，让 ViceHook 的 FreeLibrary 永远卸载不掉它。
        //
        // ViceHook 的 Insert 重载会卸载旧模块再加载新的。但游戏侧还留着指向旧模块
        // 的引用（脚本回调、键盘回调等），模块一消失，那些引用迟早会跳进已经
        // 变回 int3 填充的地址 —— 实测两次崩溃都停在游戏镜像的同一处 int3，
        // 转储里也只看到新的一份 NetEaseRadio.asi，旧的那份已经没了。
        //
        // 钉住之后重载仍然「生效」：新副本照常加载、照常接管（音频和网页端口
        // 由旧副本主动让出），只是旧副本的代码页不再被回收，也就没有悬空引用。
        // 代价是每次重载会多留一份几十 KB 的模块映像，进程退出时一起释放。
        HMODULE pinned = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(hModule), &pinned);

        g_exiting.store(false);
        scriptRegister(hModule, scriptMain);
        keyboardHandlerRegister(onKeyboard);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_exiting.store(true);
        keyboardHandlerUnregister(onKeyboard);
        scriptUnregister(hModule);
        radio::WebServer::instance().stop();
        radio::RadioEngine::instance().stop();
    }
    return TRUE;
}
