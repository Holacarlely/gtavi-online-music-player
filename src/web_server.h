#pragma once

namespace radio {

// Lightweight local HTTP/1.1 server (127.0.0.1:16380..16389) serving the Chinese Web UI,
// offline Nayuki QR SVG endpoint, and JSON control API.
class WebServer {
public:
    static WebServer& instance();

    // Starts the HTTP accept thread; returns the bound port (or 0 on failure).
    int start(int preferredPort = 16380);
    void stop();
    // 热重载接管专用：只把监听套接字关掉，让出新副本需要的端口。
    // 不 WSACleanup、不等 worker 退出 —— 这两件事在「进程还活着、只是换了一份
    // 插件」的场景下会把 Winsock 从新副本脚下抽走，比泄漏更危险。
    void releasePort();
    int port() const;

private:
    WebServer() = default;
    void acceptLoop();
    void workerLoop();
    void handleClient(uintptr_t sock);
};

}  // namespace radio
