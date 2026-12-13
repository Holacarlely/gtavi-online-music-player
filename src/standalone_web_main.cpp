// 独立桌面控制台 (NetEaseRadioWeb.exe)：可在不开游戏时提前打开网页扫码登录网易云、保存 Cookie 并试听选歌。
// 共享同一份 Larp\mods\NetEaseRadio\cookie.txt 与 config.ini。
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
#include <cstdio>
#include <string>

#include "netease_api.h"
#include "radio_engine.h"
#include "web_server.h"

namespace {
std::atomic<bool> g_stop{false};
BOOL WINAPI onCtrl(DWORD) {
    g_stop.store(true);
    return TRUE;
}
}

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCtrlHandler(onCtrl, TRUE);

    // Default data directory: same folder as NetEaseRadioWeb.exe (Larp\mods\NetEaseRadio\)
    std::string dataDir;
    bool openBrowser = true;
    int selfTestSecs = 0;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--no-browser") openBrowser = false;
        else if (a == "--dir" && i + 1 < argc) dataDir = argv[++i];
        else if (a == "--selftest" && i + 1 < argc) selfTestSecs = atoi(argv[++i]);
    }
    if (dataDir.empty()) {
        wchar_t exePath[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::wstring p(exePath);
        size_t sl = p.find_last_of(L"\\/");
        dataDir = (sl != std::wstring::npos) ? radio::utf8FromWide(p.substr(0, sl + 1)) : ".\\";
    }

    auto& eng = radio::RadioEngine::instance();
    eng.start(dataDir, true);
    int port = radio::WebServer::instance().start(eng.getConfig().webPort);
    if (port <= 0) {
        printf("[错误] 无法启动本地网页服务（端口 16380-16389 均被占用）。\n");
        eng.stop();
        return 1;
    }

    std::string url = "http://127.0.0.1:" + std::to_string(port);
    printf("============================================================\n");
    printf("  GTA VI 车载电台 %s · 独立网页扫码登录控制台\n", radio::kVersionTag);
    printf("  %s（基于上游原版 v0.1.0 修改 · 维护 %s）\n", radio::kForkLabel, radio::kMaintainer);
    printf("============================================================\n");
    printf("  网页地址: %s\n", url.c_str());
    printf("  数据目录: %s\n", eng.dataDir().c_str());
    printf("  Cookie  : %scookie.txt\n", eng.dataDir().c_str());
    printf("\n  扫码登录并保存 Cookie 后，关闭本窗口再启动游戏即可！\n");
    printf("  (按 Ctrl+C 或直接关闭窗口退出)\n");
    printf("============================================================\n");
    fflush(stdout);

    if (openBrowser) {
        ShellExecuteW(nullptr, L"open", radio::wideFromUtf8(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    if (selfTestSecs > 0) {
        for (int i = 0; i < selfTestSecs * 10 && !g_stop.load(); ++i) Sleep(100);
    } else {
        while (!g_stop.load()) Sleep(200);
    }

    radio::WebServer::instance().stop();
    eng.stop();
    return 0;
}
