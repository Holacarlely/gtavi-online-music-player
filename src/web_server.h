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
    int port() const;

private:
    WebServer() = default;
    void acceptLoop();
    void workerLoop();
    void handleClient(uintptr_t sock);
};

}  // namespace radio
