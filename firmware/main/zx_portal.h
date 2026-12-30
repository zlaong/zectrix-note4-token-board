#ifndef ZX_PORTAL_H_
#define ZX_PORTAL_H_

#include <cstdbool>

#include "esp_err.h"

/**
 * 配网门户：SoftAP 上的 DNS 劫持 + 极简 HTTP 服务。
 *
 * 为什么不用 esp_http_server：原厂固件（备份里那份）是自己写的 HTTP 服务，
 * 而且对三个「门户探测地址」回 302 跳转，而不是回 200 一个页面。
 * 我们照做之后 iOS 的登录浮层才认得这是门户页。
 *
 *   /hotspot-detect.html      iOS
 *   /generate_204             Android
 *   /connectivity-check.html  Windows
 *   /ncsi.txt                 Windows
 *   /library/test/success.html iOS 旧版
 */
esp_err_t ZxPortalStart();
void ZxPortalStop();

/** 手机提交的 Wi-Fi 账号密码；取走即清空 */
bool ZxPortalTakeSubmission(char* ssid, int ssid_len, char* pass, int pass_len);

#endif  // ZX_PORTAL_H_