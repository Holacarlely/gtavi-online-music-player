#pragma once

// 轻量 WinHTTP 封装，供各音乐后端共用。
// 与 netease_api.cpp 里既有的 postForm 并存：那边是绑定 music.163.com 的专用实现，
// 这里提供通用的「任意 URL + 任意方法」版本，供 QQ 音乐等后端使用。

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace radio {

struct HttpResult {
    int         status = 0;          // HTTP 状态码，<0 表示底层失败
    std::string body;
    std::vector<std::string> setCookies;
    std::string location;            // Location 响应头
};

// 线程内的 WinHTTP 连接池。
//
// 以前每次请求都 WinHttpOpen + WinHttpConnect，等于每个请求重做一次 TLS 握手，
// 连续几十次接口调用会明显拖慢加载。这里把 session 与 connect 句柄按线程缓存复用：
//   · session  = WinHttpOpen 的结果，key = (直连/代理, User-Agent)
//   · connect  = WinHttpConnect 的结果，key = 上面的 key + host + port
// 每个线程各有一套，天然没有跨线程共享句柄的问题。
//
// 句柄以 void* 暴露，避免把 windows.h / winhttp.h 拖进所有包含者。
class HttpPool {
public:
    static HttpPool& instance();          // thread_local：一个线程一套

    // variant：0 = 直连（不走系统代理），1 = 系统代理
    void* session(int variant, const wchar_t* userAgent);
    void* connect(int variant, const wchar_t* userAgent, const std::wstring& host, unsigned short port);
    // 丢掉某个连接（服务端关掉了空闲连接时重建用）
    void dropConnect(int variant, const wchar_t* userAgent, const std::wstring& host, unsigned short port);
    void closeAll();

private:
    HttpPool();
    ~HttpPool();
    HttpPool(const HttpPool&) = delete;
    HttpPool& operator=(const HttpPool&) = delete;

    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// method: L"GET" / L"POST"
// headers: 额外请求头（不含 Host/Cookie，Cookie 请用 cookie 参数）
bool httpRequest(const std::wstring& method,
                 const std::string& url,
                 const std::string& body,
                 const std::string& contentType,
                 const std::string& cookie,
                 const std::string& referer,
                 HttpResult& out,
                 std::string* outErr);

// 下载到本地文件；先写 <destPath>.part 再改名，避免半截文件被当成缓存命中
bool httpDownload(const std::string& url,
                  const std::wstring& destPath,
                  size_t maxBytes,
                  const std::wstring& referer);

}  // namespace radio
