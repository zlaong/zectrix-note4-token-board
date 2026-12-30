#include "zx_portal.h"

#include <netinet/in.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include <cstring>

#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "zx_net.h"

namespace {

constexpr const char* kTag = "portal";

bool g_running = false;
TaskHandle_t g_dns_task = nullptr;
TaskHandle_t g_http_task = nullptr;
char g_ap_ip[16] = "192.168.4.1";

portMUX_TYPE g_lock = portMUX_INITIALIZER_UNLOCKED;
bool g_submitted = false;
char g_ssid[33] = {};
char g_pass[65] = {};

// ---------- 附近 Wi-Fi 列表 ----------
// 原厂的做法：配网页里直接列出来让你点，避免在手机上手打 SSID
constexpr int kMaxAps = 16;
char g_ap_names[kMaxAps][33] = {};
int g_ap_count = 0;
int8_t g_ap_rssi[kMaxAps] = {};
portMUX_TYPE g_scan_lock = portMUX_INITIALIZER_UNLOCKED;

/** Wi-Fi 名里可能有 & < >，直接塞进 HTML 会把页面搞坏 */
void HtmlEscape(const char* src, char* out, int len) {
    int o = 0;
    for (const char* p = src; *p != 0 && o < len - 8; ++p) {
        if (*p == '&') { memcpy(out + o, "&amp;", 5); o += 5; }
        else if (*p == '<') { memcpy(out + o, "&lt;", 4); o += 4; }
        else if (*p == '>') { memcpy(out + o, "&gt;", 4); o += 4; }
        else out[o++] = *p;
    }
    out[o] = 0;
}

/** 阻塞扫一圈，结果进缓存。只在没有手机连着的时候调（扫描会短暂离开本信道） */
void ScanNetworks() {
    wifi_scan_config_t cfg = {};
    cfg.show_hidden = false;
    if (esp_wifi_scan_start(&cfg, true) != ESP_OK) {
        ESP_LOGW(kTag, "扫描失败");
        return;
    }
    uint16_t num = kMaxAps;
    static wifi_ap_record_t recs[kMaxAps];
    if (esp_wifi_scan_get_ap_records(&num, recs) != ESP_OK) return;

    // 去重（同名 AP 多个 BSSID 只留信号最好的一个），按信号从强到弱排
    char names[kMaxAps][33] = {};
    int8_t rssi[kMaxAps] = {};
    int count = 0;
    for (int i = 0; i < num; ++i) {
        if (recs[i].ssid[0] == 0) continue;
        bool dup = false;
        for (int k = 0; k < count; ++k) {
            if (strcmp(names[k], reinterpret_cast<char*>(recs[i].ssid)) == 0) {
                if (recs[i].rssi > rssi[k]) rssi[k] = recs[i].rssi;
                dup = true;
                break;
            }
        }
        if (dup || count >= kMaxAps) continue;
        snprintf(names[count], sizeof(names[count]), "%s", recs[i].ssid);
        rssi[count] = recs[i].rssi;
        count++;
    }
    for (int i = 0; i < count; ++i) {
        for (int j = i + 1; j < count; ++j) {
            if (rssi[j] > rssi[i]) {
                char t[33];
                memcpy(t, names[i], sizeof(t));
                memcpy(names[i], names[j], sizeof(t));
                memcpy(names[j], t, sizeof(t));
                const int8_t r = rssi[i];
                rssi[i] = rssi[j];
                rssi[j] = r;
            }
        }
    }

    portENTER_CRITICAL(&g_scan_lock);
    g_ap_count = count;
    for (int i = 0; i < count; ++i) {
        snprintf(g_ap_names[i], sizeof(g_ap_names[i]), "%s", names[i]);
        g_ap_rssi[i] = rssi[i];
    }
    portEXIT_CRITICAL(&g_scan_lock);
    ESP_LOGI(kTag, "扫描到 %d 个 Wi-Fi", count);
}


const char* kSavedPage =
    "<!doctype html><html><head><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"></head>"
    "<body style=\"font-family:sans-serif;padding:24px;line-height:1.7\">"
    "<h3>已保存</h3><p>设备正在连接你家的 Wi-Fi。<br>"
    "<b>手机提示热点断开是正常的</b>，可以关掉本页。</p></body></html>";

void UrlDecode(char* s) {
    char* out = s;
    for (char* p = s; *p != 0; ++p) {
        if (*p == '+') {
            *out++ = ' ';
        } else if (*p == '%' && p[1] != 0 && p[2] != 0) {
            const char hex[3] = {p[1], p[2], 0};
            *out++ = static_cast<char>(strtol(hex, nullptr, 16));
            p += 2;
        } else {
            *out++ = *p;
        }
    }
    *out = 0;
}

void SendAll(int fd, const char* data, int len) {
    int sent = 0;
    while (sent < len) {
        const int n = send(fd, data + sent, len - sent, 0);
        if (n <= 0) return;
        sent += n;
    }
}

/** 200 + 页面 */
/** 往固定缓冲里追加，绝不越界：配网页最多 16 个 SSID，硬拼会写爆 4KB 页面 */
void AppendFmt(char* out, int len, int* o, const char* fmt, ...) {
    if (*o < 0 || *o >= len - 1) return;
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(out + *o, len - *o, fmt, ap);
    va_end(ap);
    if (n > 0) *o += n;
}

/** 把附近 Wi-Fi 拼成 <option>，页面其它部分固定 */
int BuildPage(char* out, int len) {
    int count = 0;
    portENTER_CRITICAL(&g_scan_lock);
    count = g_ap_count;
    portEXIT_CRITICAL(&g_scan_lock);

    int o = snprintf(out, len,
                     "<!doctype html><html><head><meta charset=\"utf-8\">"
                     "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
                     "<title>NOTE4 配网</title></head>"
                     "<body style=\"font-family:sans-serif;padding:20px\">"
                     "<h3>连接 Wi-Fi</h3><p style=\"color:#666\">只支持 2.4G 频段</p>");
    if (o < 0) o = 0;
    if (o >= len - 1) return o;

    // 已保存的几组：手机上和设备设置页都能删
    const int saved = ZxWifiStoreCount();
    AppendFmt(out, len, &o, "<p style=\"margin-bottom:4px\">已保存的网络（%d/%d）</p>",
              saved, ZX_WIFI_MAX_PROFILES);
    if (saved == 0) {
        AppendFmt(out, len, &o, "<p style=\"color:#888;font-size:14px\">还没有</p>");
    } else {
        for (int i = 0; i < saved; ++i) {
            char one[33] = {};
            if (!ZxWifiStoreGet(i, one, sizeof(one), nullptr, 0)) continue;
            char safe[200] = {};
            HtmlEscape(one, safe, sizeof(safe));
            AppendFmt(out, len, &o,
                      "<p style=\"margin:2px 0\">%s "
                      "<a style=\"color:#c33;font-size:13px;margin-left:10px\" "
                      "href=\"/forget?i=%d\">删除</a></p>",
                      safe, i);
        }
    }

    AppendFmt(out, len, &o, "<hr style=\"margin:18px 0;border:0;border-top:1px solid #ddd\">"
              "<form method=\"POST\" action=\"/save\">"
              "<p>选择附近的 Wi-Fi</p>"
              "<p><select name=\"pick\" style=\"width:100%%;padding:10px;font-size:16px\">"
              "<option value=\"\">— 手动输入 —</option>");
    for (int i = 0; i < count; ++i) {
        // 一次只留一个名字的转义结果：16 个全放栈上要 3KB，配网线程会顶不住
        char safe[200] = {};
        portENTER_CRITICAL(&g_scan_lock);
        HtmlEscape(g_ap_names[i], safe, sizeof(safe));
        portEXIT_CRITICAL(&g_scan_lock);
        AppendFmt(out, len, &o, "<option>%s</option>", safe);
    }
    AppendFmt(out, len, &o,
              "</select></p>"
              "<p>或者手打名称<br><input name=\"ssid\" style=\"width:100%%;padding:10px;font-size:16px\"></p>"
              "<p>密码<br><input name=\"pass\" type=\"password\" "
              "style=\"width:100%%;padding:10px;font-size:16px\"></p>"
              "<p><button type=\"submit\" style=\"width:100%%;padding:14px;font-size:16px\">"
              "保存并连接</button></p></form>"
              "<p style=\"font-size:13px\"><a href=\"/rescan\">重新扫描</a>");
    if (count == 0) AppendFmt(out, len, &o, "　（没扫到，可能太远了）");
    AppendFmt(out, len, &o, "</p></body></html>");
    return o;
}

void SendPage(int fd, const char* html) {
    char head[256];
    const int body_len = static_cast<int>(strlen(html));
    const int head_len = snprintf(head, sizeof(head),
                                  "HTTP/1.1 200 OK\r\n"
                                  "Content-Type: text/html; charset=utf-8\r\n"
                                  "Content-Length: %d\r\n"
                                  "Cache-Control: no-store\r\n"
                                  "Connection: close\r\n"
                                  "\r\n",
                                  body_len);
    SendAll(fd, head, head_len);
    SendAll(fd, html, body_len);
}

/** 302 跳转到配网页：这是让 iOS/Android 认出「这里有门户」的标准做法 */
void SendRedirect(int fd) {
    char resp[256];
    const int len = snprintf(resp, sizeof(resp),
                             "HTTP/1.1 302 Found\r\n"
                             "Location: http://%s/\r\n"
                             "Content-Length: 0\r\n"
                             "Cache-Control: no-store\r\n"
                             "Connection: close\r\n"
                             "\r\n",
                             g_ap_ip);
    SendAll(fd, resp, len);
}

bool IsProbePath(const char* path) {
    static const char* kProbes[] = {
        "/hotspot-detect.html",
        "/generate_204",
        "/gen_204",
        "/connectivity-check.html",
        "/ncsi.txt",
        "/library/test/success.html",
        "/success.txt",
    };
    for (const char* p : kProbes) {
        if (strncmp(path, p, strlen(p)) == 0) return true;
    }
    return false;
}

/** 解析 application/x-www-form-urlencoded 的 body */
void TakeCredentials(const char* body) {
    char buf[512];
    snprintf(buf, sizeof(buf), "%s", body);

    // 注意：中文 SSID 一个汉字编码成 9 个字符（%E5%B0%8F），
    // 所以必须先在「编码态」用大缓冲区接住，就地解码（解码只会变短），
    // 再按字节上限存进 33 字节的那个坑里。
    char picked[256] = {};
    char typed[256] = {};
    char pass[256] = {};
    for (char* pair = strtok(buf, "&"); pair != nullptr; pair = strtok(nullptr, "&")) {
        if (strncmp(pair, "pick=", 5) == 0) {
            snprintf(picked, sizeof(picked), "%s", pair + 5);
        } else if (strncmp(pair, "ssid=", 5) == 0) {
            snprintf(typed, sizeof(typed), "%s", pair + 5);
        } else if (strncmp(pair, "pass=", 5) == 0) {
            snprintf(pass, sizeof(pass), "%s", pair + 5);
        }
    }
    UrlDecode(picked);
    UrlDecode(typed);
    UrlDecode(pass);

    // 下拉里选了就用手选的那个，否则用手打的
    const char* ssid = picked[0] != 0 ? picked : typed;

    if (ssid[0] == 0) {
        ESP_LOGW(kTag, "表单里没有解析到 Wi-Fi 名称，忽略这次提交");
        return;
    }

    // 写成一组「Wi-Fi 档案」：最多留 5 组，新配的排最前，下次开机也优先它。
    ZxWifiStoreSave(ssid, pass);

    // Wi-Fi 规范里 SSID 最多 32 字节、密码最多 64 字节，按字节截断
    portENTER_CRITICAL(&g_lock);
    const size_t sn = strnlen(ssid, sizeof(g_ssid) - 1);
    memcpy(g_ssid, ssid, sn);
    g_ssid[sn] = 0;
    const size_t pn = strnlen(pass, sizeof(g_pass) - 1);
    memcpy(g_pass, pass, pn);
    g_pass[pn] = 0;
    g_submitted = true;
    portEXIT_CRITICAL(&g_lock);
    ESP_LOGI(kTag, "收到配网信息 ssid=%s", ssid);
}

void HandleClient(int fd) {
    static char req[2048];
    int len = 0;

    // 读到头部结束
    while (len < static_cast<int>(sizeof(req) - 1)) {
        const int n = recv(fd, req + len, sizeof(req) - 1 - len, 0);
        if (n <= 0) break;
        len += n;
        req[len] = 0;
        if (strstr(req, "\r\n\r\n") != nullptr) break;
    }
    if (len <= 0) return;

    char method[8] = {};
    char path[128] = {};
    if (sscanf(req, "%7s %127s", method, path) != 2) return;

    ESP_LOGI(kTag, "%s %s", method, path);

    if (strcmp(method, "POST") == 0 && strncmp(path, "/save", 5) == 0) {
        char* head_end = strstr(req, "\r\n\r\n");
        if (head_end == nullptr) {
            SendPage(fd, kSavedPage);
            return;
        }
        char* body = head_end + 4;
        int body_have = len - static_cast<int>(body - req);

        // Content-Length 大小写都认（不同浏览器写法不一致）
        int body_need = 0;
        for (char* p = req; *p != 0; ++p) {
            if (strncasecmp(p, "content-length:", 15) == 0) {
                body_need = atoi(p + 15);
                break;
            }
        }
        if (body_need < 0 || body_need > 400) body_need = 0;

        // 头尾分两次到达时要把 body 补齐，否则拿到的是空串
        while (body_have < body_need && len < static_cast<int>(sizeof(req) - 1)) {
            const int n = recv(fd, req + len, sizeof(req) - 1 - len, 0);
            if (n <= 0) break;
            len += n;
            req[len] = 0;
            body_have += n;
        }
        if (len < static_cast<int>(sizeof(req) - 1)) req[len] = 0;

        ESP_LOGI(kTag, "POST body(%d/%d): %.200s", body_have, body_need, body);
        TakeCredentials(body);
        SendPage(fd, kSavedPage);
        return;
    }

    if (IsProbePath(path)) {
        SendRedirect(fd);
        return;
    }

    if (strncmp(path, "/forget", 7) == 0) {
        int index = 0;
        const char* q = strstr(path, "i=");
        if (q != nullptr) index = atoi(q + 2);
        char one[33] = {};
        if (ZxWifiStoreGet(index, one, sizeof(one), nullptr, 0)) {
            ZxWifiStoreRemove(one);
            ESP_LOGI(kTag, "配网页删除已保存网络：%s", one);
        }
        SendRedirect(fd);
        return;
    }

    if (strncmp(path, "/rescan", 7) == 0) {
        // 先扫再跳，回到页面时列表已经是新的（扫描约 2 秒，页面等一下可以接受）
        ScanNetworks();
        SendRedirect(fd);
        return;
    }

    if (strcmp(path, "/") != 0 && strncmp(path, "/index", 6) != 0) {
        SendRedirect(fd);
        return;
    }

    // 16 个 SSID + 5 组已保存，最坏情况要 5KB 上下，给到 8KB 留余量
    static char page[8192];
    BuildPage(page, sizeof(page));
    SendPage(fd, page);
}

void HttpTask(void*) {
    const int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) {
        g_http_task = nullptr;
        vTaskDelete(nullptr);
        return;
    }
    int yes = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(80);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(listen_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0 ||
        listen(listen_fd, 4) < 0) {
        ESP_LOGE(kTag, "HTTP 监听失败");
        close(listen_fd);
        g_http_task = nullptr;
        vTaskDelete(nullptr);
        return;
    }
    ESP_LOGI(kTag, "配网网页已监听 80");

    while (g_running) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(listen_fd, &set);
        timeval tv = {0, 300000};
        if (select(listen_fd + 1, &set, nullptr, nullptr, &tv) <= 0) continue;

        sockaddr_in peer = {};
        socklen_t peer_len = sizeof(peer);
        const int fd = accept(listen_fd, reinterpret_cast<sockaddr*>(&peer), &peer_len);
        if (fd < 0) continue;

        timeval rcv = {3, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &rcv, sizeof(rcv));
        HandleClient(fd);
        shutdown(fd, SHUT_WR);
        close(fd);
    }

    close(listen_fd);
    g_http_task = nullptr;
    vTaskDelete(nullptr);
}

/** 所有域名都解析到设备自己，手机才会把任意网址都打到我们这里 */
void DnsTask(void*) {
    const int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) {
        g_dns_task = nullptr;
        vTaskDelete(nullptr);
        return;
    }
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(53);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        close(sock);
        g_dns_task = nullptr;
        vTaskDelete(nullptr);
        return;
    }
    ESP_LOGI(kTag, "DNS 劫持已就绪");

    static uint8_t packet[512];
    static uint8_t reply[512];
    uint32_t self_ip = 0;
    esp_netif_ip_info_t ip = {};
    if (esp_netif_get_ip_info(esp_netif_get_handle_from_ifkey("WIFI_AP_DEF"), &ip) == ESP_OK) {
        self_ip = ip.ip.addr;
    }

    while (g_running) {
        timeval tv = {0, 300000};
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        sockaddr_in from = {};
        socklen_t from_len = sizeof(from);
        const int n = recvfrom(sock, packet, sizeof(packet), 0, reinterpret_cast<sockaddr*>(&from), &from_len);
        if (n < 13) continue;

        int q_end = 12;
        while (q_end < n && packet[q_end] != 0) {
            if ((packet[q_end] & 0xC0) == 0xC0) { q_end += 2; break; }
            q_end += packet[q_end] + 1;
        }
        if (q_end >= n) continue;
        q_end += 1;
        if (q_end + 4 > n) continue;
        const uint16_t qtype = static_cast<uint16_t>((packet[q_end] << 8) | packet[q_end + 1]);
        q_end += 4;

        memcpy(reply, packet, q_end);
        // 计数位必须清零：请求里的 EDNS0 附加记录我们不回，留着计数会让手机判定响应损坏
        reply[2] = static_cast<uint8_t>(0x84 | (packet[2] & 0x01));
        reply[3] = 0x80;
        reply[6] = 0x00;
        reply[7] = 0x00;
        reply[8] = 0x00;
        reply[9] = 0x00;
        reply[10] = 0x00;
        reply[11] = 0x00;
        int len = q_end;

        if (qtype == 1 && len + 16 <= static_cast<int>(sizeof(reply))) {
            reply[7] = 0x01;  // ANCOUNT = 1
            uint8_t* a = reply + len;
            *a++ = 0xC0; *a++ = 0x0C;
            *a++ = 0x00; *a++ = 0x01;
            *a++ = 0x00; *a++ = 0x01;
            *a++ = 0x00; *a++ = 0x00; *a++ = 0x00; *a++ = 0x3C;
            *a++ = 0x00; *a++ = 0x04;
            memcpy(a, &self_ip, 4);
            a += 4;
            len = static_cast<int>(a - reply);
        }
        sendto(sock, reply, len, 0, reinterpret_cast<sockaddr*>(&from), from_len);
    }

    close(sock);
    g_dns_task = nullptr;
    vTaskDelete(nullptr);
}

}  // namespace

esp_err_t ZxPortalStart() {
    if (g_running) return ESP_OK;

    esp_netif_ip_info_t ip = {};
    if (esp_netif_get_ip_info(esp_netif_get_handle_from_ifkey("WIFI_AP_DEF"), &ip) == ESP_OK) {
        snprintf(g_ap_ip, sizeof(g_ap_ip), IPSTR, IP2STR(&ip.ip));
    }

    g_running = true;
    ScanNetworks();  // 先扫好再开网页，页面一打开就有列表
    xTaskCreate(&HttpTask, "zx_http", 5120, nullptr, 5, &g_http_task);
    xTaskCreate(&DnsTask, "zx_dns", 4096, nullptr, 4, &g_dns_task);
    return ESP_OK;
}

void ZxPortalStop() {
    g_running = false;
    vTaskDelay(pdMS_TO_TICKS(500));
}

bool ZxPortalTakeSubmission(char* ssid, int ssid_len, char* pass, int pass_len) {
    bool got = false;
    portENTER_CRITICAL(&g_lock);
    if (g_submitted) {
        snprintf(ssid, ssid_len, "%s", g_ssid);
        snprintf(pass, pass_len, "%s", g_pass);
        g_submitted = false;
        got = true;
    }
    portEXIT_CRITICAL(&g_lock);
    return got;
}