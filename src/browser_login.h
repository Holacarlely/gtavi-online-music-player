#pragma once

// QQ 互联的 oauth2.0/authorize 要求「来自带 CSRF 令牌的页面」，纯 HTTP 拿不到该令牌。
// 这里用系统自带的 Edge/Chrome 以无窗口模式走完最后一步：
//   1. 打开带 ptsigx 的 check_sig 地址（浏览器会完成登录，种下完整 cookie）
//   2. 在页面里提交 authorize 表单
//   3. 通过 CDP 的 Network.getAllCookies 取回 cookie
//   4. 立刻关闭浏览器、清理临时 profile
// 全程无窗口，用户侧看到的仍然只是网页控制台里的二维码。

#include <string>

namespace radio {

// sigUrl: ptqrlogin 返回的 check_sig 地址
// initialCookie: 可选的初始 cookie（形如 "a=1; b=2"）
// outCookie: 成功时返回浏览器里的 cookie（只保留 qq.com / y.qq.com 相关项）
bool browserFetchQqCookies(const std::string& sigUrl,
                           const std::string& initialCookie,
                           std::string& outCookie,
                           std::string& outErr);

}  // namespace radio
