#include "zx_net.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "app_config.h"
#include "zx_portal.h"
#include "cJSON.h"
#include "esp_event.h"
#include "esp_timer.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

// 本地调试用：main/zx_debug.h 存在时才有内容（不进仓库）。
// 作用是开机扫一圈，按前缀认出目标 Wi-Fi，把账号密码写进 NVS，
// 这样不依赖手机配网也能验证「连接 → 对时 → 拉快照 → 渲染」整条链路。
#if defined(__has_include)
#if __has_include("zx_debug.h")
#include "zx_debug.h"
#define ZX_HAS_DEBUG_CREDS 1
#endif
#endif
#ifndef ZX_HAS_DEBUG_CREDS
#define ZX_HAS_DEBUG_CREDS 0
#endif

namespace {

constexpr const char* kTag = "zxnet";
constexpr const char* kNvsNamespace = "zxwifi";
constexpr const char* kNvsSsid = "ssid";
constexpr const char* kNvsPass = "pass";

constexpr int kBitConnected = BIT0;
constexpr int kBitFailed = BIT1;
constexpr int kBitDisconnected = BIT2;
constexpr int kBitScanDone = BIT3;

// 档案相关的小工具定义在下面；重连任务先用到，先声明。
int PickSavedProfile(bool scan, char* ssid, int ssid_len, char* pass, int pass_len,
                     bool report_progress = false);
esp_err_t ApplyStaConfig(const char* ssid, const char* pass);

// 断线自动重连：只有「成功连上过」才开，避免配网/密码错时无限重试把电耗光。
// 退避 2 → 4 → 8 → 16 → 32 → 60 秒封顶，重新拿到 IP 就归零。
constexpr uint32_t kReconnectMinMs = 2u * 1000u;
constexpr uint32_t kReconnectMaxMs = 60u * 1000u;

EventGroupHandle_t g_events = nullptr;
// 连接等待期间的「已等 N 秒」回调：界面拿它画真进度，网络层不认识 UI
void (*g_connect_tick)(void*, int) = nullptr;
void* g_connect_tick_ctx = nullptr;
esp_netif_t* g_sta_netif = nullptr;
esp_netif_t* g_ap_netif = nullptr;
bool g_portal_running = false;
// 射频是不是被我们主动关掉了（省电）。关掉期间事件里的「断线重连」不能动，
// 不然它会立刻把 Wi-Fi 又拉起来，白省一场。
bool g_radio_suspended = false;
bool g_manual_connect = false;  // 用户主动切网/配网期间，忽略旧连接的断开事件
bool g_auto_reconnect = false;
bool g_reconnect_pending = false;
uint32_t g_reconnect_delay_ms = kReconnectMinMs;
uint32_t g_reconnect_fails = 0;
int g_last_reason = 0;  // 最近一次 STA 断线原因（0=还没失败过 / 已连上）
int g_auth_fail_streak = 0;  // 连续「密码不对」的次数：够多就先停手，别拿错密码硬撞
ZxNet* g_net = nullptr;

void ReconnectTask(void*) {
    const uint32_t delay_ms = g_reconnect_delay_ms;
    ESP_LOGW(kTag, "Wi-Fi 断线，%u 秒后自动重连", static_cast<unsigned>(delay_ms / 1000));
    vTaskDelay(pdMS_TO_TICKS(delay_ms));
    g_reconnect_pending = false;
    // 等待期间可能已经靠别的路径连上了，别再补一刀把连接打断；
    // 也可能是我们自己为了省电关了射频，别偷偷又开起来。
    if (g_radio_suspended || g_net == nullptr || g_net->IsConnected()) {
        vTaskDelete(nullptr);
        return;
    }
    // 连续失败几次就重新扫一遍：可能换了房间，或者另一个已保存的网络开了。
    // 扫描每 4 次才做一次，扫完也只连一个，不会因为存了多组就多耗电。
    ++g_reconnect_fails;
    if (g_reconnect_fails % 4 == 0) {
        char ssid[33] = {};
        char pass[65] = {};
        if (PickSavedProfile(true, ssid, sizeof(ssid), pass, sizeof(pass)) >= 0) {
            if (ApplyStaConfig(ssid, pass) != ESP_OK) {
                ESP_LOGW(kTag, "自动重连切换配置失败");
            }
        }
    }
    esp_wifi_connect();
    g_reconnect_delay_ms =
        g_reconnect_delay_ms >= kReconnectMaxMs ? kReconnectMaxMs : g_reconnect_delay_ms * 2;
    vTaskDelete(nullptr);
}

void WifiEventHandler(void*, esp_event_base_t base, int32_t id, void* data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        if (g_events != nullptr) xEventGroupSetBits(g_events, kBitScanDone);
        return;
    }
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (!g_manual_connect) esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        // 我们自己关射频省电，不算「断线」：不记原因、不重连、不弹掉线日志
        if (g_radio_suspended) {
            return;
        }
        // 主动切网时，旧连接被我们断开是预期动作；等它断干净再配新网络
        if (g_manual_connect) {
            if (g_events != nullptr) xEventGroupSetBits(g_events, kBitDisconnected);
            return;
        }
        const auto* ev = static_cast<wifi_event_sta_disconnected_t*>(data);
        g_last_reason = ev != nullptr ? ev->reason : 0;
        // 把「为什么连不上」说清楚：密码错和压根没搜到，用户要做的事完全不同
        const char* why = "其它原因";
        bool auth_problem = false;
        switch (ev != nullptr ? ev->reason : -1) {
            case WIFI_REASON_NO_AP_FOUND: why = "没搜到这个 Wi-Fi（5G 热点不支持）"; break;
            case WIFI_REASON_AUTH_FAIL:
            case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
            case WIFI_REASON_HANDSHAKE_TIMEOUT:
                why = "密码不对";
                auth_problem = true;
                break;
            case WIFI_REASON_ASSOC_FAIL: why = "路由器拒绝接入"; break;
            case WIFI_REASON_BEACON_TIMEOUT: why = "信号断了"; break;
            default: break;
        }
        // 密码错就别死磕：拿错密码反复重试既连不上也白耗电，等用户改完网络再试
        g_auth_fail_streak = auth_problem ? g_auth_fail_streak + 1 : 0;
        if (auth_problem && g_auth_fail_streak >= 3) {
            g_auto_reconnect = false;
            ESP_LOGE(kTag, "连续 %d 次密码不对，暂停自动重连（改网络或重启后会再试）",
                     g_auth_fail_streak);
        }
        ESP_LOGW(kTag, "Wi-Fi 断开：%s（reason=%d，ssid=%.32s）", why, ev != nullptr ? ev->reason : -1,
                 ev != nullptr ? reinterpret_cast<const char*>(ev->ssid) : "");
        if (g_events != nullptr) xEventGroupSetBits(g_events, kBitFailed);
        // 热点开着时不抢 STA：用户正在配网，STA 的重连会和新凭据打架
        if (g_auto_reconnect && !g_portal_running && !g_reconnect_pending) {
            g_reconnect_pending = true;
            if (g_net != nullptr) g_net->set_state(ZxNetState::kConnecting);
            xTaskCreate(ReconnectTask, "wifi_reconnect", 6144, nullptr, 4, nullptr);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_AP_STAIPASSIGNED) {
        ESP_LOGI(kTag, "配网页：手机已拿到 IP");
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const auto* ev = static_cast<ip_event_got_ip_t*>(data);
        ESP_LOGI(kTag, "拿到 IP %s", ip4addr_ntoa(reinterpret_cast<const ip4_addr_t*>(&ev->ip_info.ip)));
        g_auto_reconnect = true;
        g_reconnect_pending = false;
        g_reconnect_fails = 0;
        g_reconnect_delay_ms = kReconnectMinMs;
        g_last_reason = 0;
        g_auth_fail_streak = 0;
        if (g_net != nullptr) g_net->set_state(ZxNetState::kConnected);
        if (g_events != nullptr) xEventGroupSetBits(g_events, kBitConnected);
    }
}

bool NvsRead(const char* key, char* out, size_t len) {
    nvs_handle_t h = 0;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &h) != ESP_OK) return false;
    size_t size = len;
    const esp_err_t err = nvs_get_str(h, key, out, &size);
    nvs_close(h);
    return err == ESP_OK && out[0] != '\0';
}

#if ZX_HAS_DEBUG_CREDS
// 只有「本地调试自动配网」会写 NVS；正式固件里不带这段，免得留一个没人用的写入口
bool NvsWrite(const char* key, const char* value) {
    nvs_handle_t h = 0;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &h) != ESP_OK) return false;
    const esp_err_t err = nvs_set_str(h, key, value);
    if (err == ESP_OK) nvs_commit(h);
    nvs_close(h);
    return err == ESP_OK;
}
#endif

// ---------------- Wi-Fi 档案（最多 5 组） ----------------
// NVS 里是 ssid0..4 / pass0..4，第 0 组 = 最近连上的。
// 多个账号本身不耗电；耗电的是「挨个去连」，所以连接侧只扫一次、只连一个。

int LoadProfiles(char ssids[][33], char passes[][65]) {
    int n = 0;
    for (int i = 0; i < ZX_WIFI_MAX_PROFILES; ++i) {
        char key[16] = {};
        snprintf(key, sizeof(key), "ssid%d", i);
        if (!NvsRead(key, ssids[i], 33)) break;
        snprintf(key, sizeof(key), "pass%d", i);
        passes[i][0] = 0;
        NvsRead(key, passes[i], 65);  // 开放网络没有密码，读不到就是空串
        ++n;
    }
    return n;
}

bool WriteProfiles(char ssids[][33], char passes[][65], int n) {
    nvs_handle_t h = 0;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &h) != ESP_OK) return false;
    for (int i = 0; i < ZX_WIFI_MAX_PROFILES; ++i) {
        char key[16] = {};
        snprintf(key, sizeof(key), "ssid%d", i);
        nvs_erase_key(h, key);
        snprintf(key, sizeof(key), "pass%d", i);
        nvs_erase_key(h, key);
    }
    esp_err_t err = ESP_OK;
    for (int i = 0; i < n && err == ESP_OK; ++i) {
        char key[16] = {};
        snprintf(key, sizeof(key), "ssid%d", i);
        err = nvs_set_str(h, key, ssids[i]);
        if (err == ESP_OK) {
            snprintf(key, sizeof(key), "pass%d", i);
            err = nvs_set_str(h, key, passes[i]);
        }
    }
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err == ESP_OK;
}

esp_err_t ApplyStaConfig(const char* ssid, const char* pass) {
    wifi_config_t sta = {};
    // 结构体是 { } 初始化的，按字节拷贝即可；超长由 strnlen 截断
    memcpy(sta.sta.ssid, ssid, strnlen(ssid, sizeof(sta.sta.ssid)));
    memcpy(sta.sta.password, pass, strnlen(pass, sizeof(sta.sta.password)));
    // 门槛别卡在 WPA2：家里路由器近年多是 WPA2/WPA3 混合（甚至 WPA3 优先），
    // 卡死 WPA2 会握手超时，表现就是「密码明明对，就是连不上」。
    sta.sta.threshold.authmode = WIFI_AUTH_OPEN;
    sta.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    sta.sta.pmf_cfg.capable = true;
    sta.sta.pmf_cfg.required = false;
    return esp_wifi_set_config(WIFI_IF_STA, &sta);
}

/**
 * SNTP 对时只起一次。每次重连都 esp_netif_sntp_init 会返回 INVALID_STATE、
 * 还会让日志里全是「已经初始化过」的噪音，对时服务本身也只需要一份。
 */
void StartSntpOnce() {
    static bool started = false;
    if (started) return;
    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("ntp.aliyun.com");
    if (esp_netif_sntp_init(&sntp) == ESP_OK) started = true;
}

/**
 * 挑一组要连的：扫一遍，只在「已保存」的里挑信号最好的那个。
 * 一个都没扫到就退回第 0 组（可能是隐藏网络），反正只连一个。
 */
int PickSavedProfile(bool scan, char* ssid, int ssid_len, char* pass, int pass_len,
                     bool report_progress) {
    char ssids[ZX_WIFI_MAX_PROFILES][33] = {};
    char passes[ZX_WIFI_MAX_PROFILES][65] = {};
    const int n = LoadProfiles(ssids, passes);
    if (n == 0) return -1;

    int best = 0;
    if (scan) {
        wifi_scan_config_t cfg = {};
        cfg.show_hidden = false;
        static wifi_ap_record_t recs[32];
        uint16_t num = 32;
        bool scan_ok = false;
        if (report_progress && g_connect_tick != nullptr) {
            // 扫描也要好几秒，不能干等着让进度条停在 0；期间逐秒回调界面。
            xEventGroupClearBits(g_events, kBitScanDone);
            if (esp_wifi_scan_start(&cfg, false) == ESP_OK) {
                const int64_t start_us = esp_timer_get_time();
                int reported = -1;
                for (;;) {
                    const EventBits_t bits = xEventGroupWaitBits(
                        g_events, kBitScanDone, pdFALSE, pdFALSE, pdMS_TO_TICKS(200));
                    const int elapsed =
                        static_cast<int>((esp_timer_get_time() - start_us) / 1000000);
                    if (elapsed > reported) {
                        reported = elapsed;
                        g_connect_tick(g_connect_tick_ctx, elapsed);
                    }
                    if ((bits & kBitScanDone) != 0) {
                        scan_ok = esp_wifi_scan_get_ap_records(&num, recs) == ESP_OK;
                        break;
                    }
                    if (elapsed >= 10) {
                        esp_wifi_scan_stop();
                        break;
                    }
                }
            }
        } else {
            scan_ok = esp_wifi_scan_start(&cfg, true) == ESP_OK &&
                      esp_wifi_scan_get_ap_records(&num, recs) == ESP_OK;
        }
        if (scan_ok) {
            int best_rssi = -128;
            wifi_auth_mode_t best_auth = WIFI_AUTH_OPEN;
            for (int i = 0; i < n; ++i) {
                for (int j = 0; j < num; ++j) {
                    if (recs[j].ssid[0] == 0 ||
                        strcmp(reinterpret_cast<char*>(recs[j].ssid), ssids[i]) != 0) {
                        continue;
                    }
                    if (recs[j].rssi > best_rssi) {
                        best = i;
                        best_rssi = recs[j].rssi;
                        best_auth = recs[j].authmode;
                    }
                }
            }
            if (best_rssi > -128) {
                // 认证方式一起打出来：3=WPA2、6=WPA3、4=WPA/WPA2 混合，连不上时能对照
                ESP_LOGI(kTag, "扫到已保存的 %s（%d dBm，认证 %d）", ssids[best], best_rssi,
                         static_cast<int>(best_auth));
            } else {
                ESP_LOGW(kTag, "没扫到任何已保存的 Wi-Fi，退回最近用的 %s", ssids[0]);
            }
        }
    }
    snprintf(ssid, ssid_len, "%s", ssids[best]);
    snprintf(pass, pass_len, "%s", passes[best]);
    return best;
}

/** 老固件只存了 ssid/pass 两个 key：开机第一次顺手迁到第 0 组，免得用户重配 */
void EnsureStoreMigrated() {
    static bool done = false;
    if (done) return;
    done = true;

    char old_ssid[33] = {};
    if (!NvsRead(kNvsSsid, old_ssid, sizeof(old_ssid))) return;
    if (ZxWifiStoreCount() > 0) return;

    char old_pass[65] = {};
    NvsRead(kNvsPass, old_pass, sizeof(old_pass));
    ZxWifiStoreSave(old_ssid, old_pass);

    nvs_handle_t h = 0;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_key(h, kNvsSsid);
        nvs_erase_key(h, kNvsPass);
        nvs_commit(h);
        nvs_close(h);
    }
    ESP_LOGI(kTag, "Wi-Fi 档案已从旧格式迁移");
}

// ---------------- 快照解析 ----------------
double Num(const cJSON* obj, const char* key) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsNumber(item) ? item->valuedouble : 0;
}

const char* Str(const cJSON* obj, const char* key) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsString(item) ? item->valuestring : "";
}

void ParseSnapshot(const char* json, ZxSnapshot* out) {
    cJSON* root = cJSON_Parse(json);
    if (root == nullptr) return;

    out->at = static_cast<int64_t>(Num(root, "at"));

    const cJSON* today = cJSON_GetObjectItemCaseSensitive(root, "today");
    if (today != nullptr) {
        out->today_total = Num(today, "total");
        out->today_cost = Num(today, "cost");
        out->today_cache = Num(today, "cache");
        out->today_input = Num(today, "input");
        out->today_output = Num(today, "output");
        out->today_events = static_cast<int>(Num(today, "events"));
        out->today_prev = Num(today, "prev");
    }

    const cJSON* hourly = cJSON_GetObjectItemCaseSensitive(root, "hourly");
    if (cJSON_IsArray(hourly)) {
        int i = 0;
        const cJSON* v = nullptr;
        cJSON_ArrayForEach(v, hourly) {
            if (i >= 24) break;
            out->hourly[i++] = cJSON_IsNumber(v) ? v->valuedouble : 0;
        }
    }

    const cJSON* peak = cJSON_GetObjectItemCaseSensitive(root, "peak");
    if (peak != nullptr) {
        out->peak_hour = static_cast<int>(Num(peak, "hour"));
        out->peak_total = Num(peak, "total");
    }

    const cJSON* month = cJSON_GetObjectItemCaseSensitive(root, "month");
    if (month != nullptr) {
        out->month_total = Num(month, "total");
        out->month_cost = Num(month, "cost");
        out->month_cache = Num(month, "cache");
        out->month_input = Num(month, "input");
        out->month_output = Num(month, "output");
        out->month_budget = Num(month, "budget");
        const cJSON* days = cJSON_GetObjectItemCaseSensitive(month, "days");
        out->day_count = 0;
        if (cJSON_IsArray(days)) {
            const cJSON* d = nullptr;
            cJSON_ArrayForEach(d, days) {
                if (out->day_count >= ZX_MAX_DAYS) break;
                out->days[out->day_count].d = static_cast<uint8_t>(Num(d, "d"));
                out->days[out->day_count].t = Num(d, "t");
                out->day_count++;
            }
        }
    }

    out->recent_count = 0;
    const cJSON* recent = cJSON_GetObjectItemCaseSensitive(root, "recent");
    if (cJSON_IsArray(recent)) {
        const cJSON* r = nullptr;
        cJSON_ArrayForEach(r, recent) {
            if (out->recent_count >= ZX_MAX_RECENT) break;
            ZxRecent& dst = out->recent[out->recent_count++];
            dst.d = static_cast<uint8_t>(Num(r, "d"));
            dst.m = static_cast<uint8_t>(Num(r, "m"));
            dst.t = Num(r, "t");
            dst.c = Num(r, "c");
            snprintf(dst.model, sizeof(dst.model), "%s", Str(r, "model"));
        }
    }

    out->node_count = 0;
    const cJSON* nodes = cJSON_GetObjectItemCaseSensitive(root, "nodes");
    if (cJSON_IsArray(nodes)) {
        const cJSON* n = nullptr;
        cJSON_ArrayForEach(n, nodes) {
            if (out->node_count >= ZX_MAX_NODES) break;
            ZxNode& dst = out->nodes[out->node_count++];
            snprintf(dst.label, sizeof(dst.label), "%s", Str(n, "label"));
            dst.today = Num(n, "today");
            dst.share = Num(n, "share");
            dst.month = Num(n, "month");
            dst.cost = Num(n, "cost");
            dst.cost_month = Num(n, "costMonth");
            dst.events = static_cast<int>(Num(n, "events"));
            snprintf(dst.tool, sizeof(dst.tool), "%s", Str(n, "tool"));
        }
    }

    out->model_count = 0;
    const cJSON* models = cJSON_GetObjectItemCaseSensitive(root, "models");
    if (cJSON_IsArray(models)) {
        const cJSON* m = nullptr;
        cJSON_ArrayForEach(m, models) {
            if (out->model_count >= ZX_MAX_MODELS) break;
            ZxNameValue& dst = out->models[out->model_count++];
            snprintf(dst.label, sizeof(dst.label), "%s", Str(m, "name"));
            dst.total = Num(m, "total");
            dst.cost = Num(m, "cost");
            dst.cache = static_cast<int>(Num(m, "cache"));
        }
    }

    out->month_model_count = 0;
    const cJSON* month_models = cJSON_GetObjectItemCaseSensitive(root, "monthModels");
    if (cJSON_IsArray(month_models)) {
        const cJSON* m = nullptr;
        cJSON_ArrayForEach(m, month_models) {
            if (out->month_model_count >= ZX_MAX_MODELS) break;
            ZxNameValue& dst = out->month_models[out->month_model_count++];
            snprintf(dst.label, sizeof(dst.label), "%s", Str(m, "name"));
            dst.total = Num(m, "total");
            dst.cost = Num(m, "cost");
            dst.cache = static_cast<int>(Num(m, "cache"));
        }
    }

    out->tool_count = 0;
    const cJSON* tools = cJSON_GetObjectItemCaseSensitive(root, "tools");
    if (cJSON_IsArray(tools)) {
        const cJSON* t = nullptr;
        cJSON_ArrayForEach(t, tools) {
            if (out->tool_count >= ZX_MAX_TOOLS) break;
            ZxNameValue& dst = out->tools[out->tool_count++];
            snprintf(dst.label, sizeof(dst.label), "%s", Str(t, "label"));
            dst.total = Num(t, "total");
        }
    }

    cJSON_Delete(root);
}

}  // namespace

// ---------------- Wi-Fi 档案的对外接口 ----------------
bool ZxWifiStoreSave(const char* ssid, const char* pass) {
    if (ssid == nullptr || ssid[0] == 0) return false;

    char ssids[ZX_WIFI_MAX_PROFILES][33] = {};
    char passes[ZX_WIFI_MAX_PROFILES][65] = {};
    const int n = LoadProfiles(ssids, passes);

    // 同名的先剔掉（改密码也走这条路），其余整体后挪一位，新的放第 0 组
    char kept_ssids[ZX_WIFI_MAX_PROFILES][33] = {};
    char kept_passes[ZX_WIFI_MAX_PROFILES][65] = {};
    int m = 0;
    for (int i = 0; i < n; ++i) {
        if (strcmp(ssids[i], ssid) == 0) continue;
        memcpy(kept_ssids[m], ssids[i], sizeof(ssids[i]));
        memcpy(kept_passes[m], passes[i], sizeof(passes[i]));
        ++m;
    }
    if (m > ZX_WIFI_MAX_PROFILES - 1) m = ZX_WIFI_MAX_PROFILES - 1;

    char out_ssids[ZX_WIFI_MAX_PROFILES][33] = {};
    char out_passes[ZX_WIFI_MAX_PROFILES][65] = {};
    snprintf(out_ssids[0], sizeof(out_ssids[0]), "%s", ssid);
    snprintf(out_passes[0], sizeof(out_passes[0]), "%s", pass != nullptr ? pass : "");
    for (int i = 0; i < m; ++i) {
        memcpy(out_ssids[i + 1], kept_ssids[i], sizeof(out_ssids[i + 1]));
        memcpy(out_passes[i + 1], kept_passes[i], sizeof(out_passes[i + 1]));
    }
    return WriteProfiles(out_ssids, out_passes, m + 1);
}

bool ZxWifiStorePromote(const char* ssid) {
    char ssids[ZX_WIFI_MAX_PROFILES][33] = {};
    char passes[ZX_WIFI_MAX_PROFILES][65] = {};
    const int n = LoadProfiles(ssids, passes);

    int found = -1;
    for (int i = 0; i < n; ++i) {
        if (strcmp(ssids[i], ssid) == 0) {
            found = i;
            break;
        }
    }
    if (found <= 0) return found == 0;

    char one_ssid[33] = {};
    char one_pass[65] = {};
    memcpy(one_ssid, ssids[found], sizeof(one_ssid));
    memcpy(one_pass, passes[found], sizeof(one_pass));
    for (int i = found; i > 0; --i) {
        memcpy(ssids[i], ssids[i - 1], sizeof(ssids[i]));
        memcpy(passes[i], passes[i - 1], sizeof(passes[i]));
    }
    memcpy(ssids[0], one_ssid, sizeof(ssids[0]));
    memcpy(passes[0], one_pass, sizeof(passes[0]));
    return WriteProfiles(ssids, passes, n);
}

bool ZxWifiStoreRemove(const char* ssid) {
    if (ssid == nullptr || ssid[0] == 0) return false;
    char ssids[ZX_WIFI_MAX_PROFILES][33] = {};
    char passes[ZX_WIFI_MAX_PROFILES][65] = {};
    const int n = LoadProfiles(ssids, passes);

    int m = 0;
    for (int i = 0; i < n; ++i) {
        if (strcmp(ssids[i], ssid) == 0) continue;
        memcpy(ssids[m], ssids[i], sizeof(ssids[i]));
        memcpy(passes[m], passes[i], sizeof(passes[i]));
        ++m;
    }
    if (m == n) return false;  // 本来就没有这一组
    return WriteProfiles(ssids, passes, m);
}

int ZxWifiStoreCount() {
    char ssids[ZX_WIFI_MAX_PROFILES][33] = {};
    char passes[ZX_WIFI_MAX_PROFILES][65] = {};
    return LoadProfiles(ssids, passes);
}

bool ZxWifiStoreGet(int index, char* ssid, int ssid_len, char* pass, int pass_len) {
    if (index < 0 || ssid == nullptr) return false;
    char ssids[ZX_WIFI_MAX_PROFILES][33] = {};
    char passes[ZX_WIFI_MAX_PROFILES][65] = {};
    const int n = LoadProfiles(ssids, passes);
    if (index >= n) return false;
    snprintf(ssid, ssid_len, "%s", ssids[index]);
    if (pass != nullptr) snprintf(pass, pass_len, "%s", passes[index]);
    return true;
}

void ZxWifiStoreClear() {
    nvs_handle_t h = 0;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_erase_all(h);
    nvs_commit(h);
    nvs_close(h);
}

// ---------------- 对外接口 ----------------
esp_err_t ZxNet::Init() {
    g_net = this;
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    if (err != ESP_OK) return err;

    ESP_ERROR_CHECK(esp_netif_init());
    // 默认事件循环必须先建：esp_netif_create_default_wifi_sta 会往它上面挂 Wi-Fi 事件
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    g_events = xEventGroupCreate();

    g_sta_netif = esp_netif_create_default_wifi_sta();
    if (g_sta_netif == nullptr) return ESP_FAIL;

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                        &WifiEventHandler, nullptr, nullptr));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                        &WifiEventHandler, nullptr, nullptr));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_AP_STAIPASSIGNED,
                                                        &WifiEventHandler, nullptr, nullptr));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    // 看板十分钟才同步一次，不需要低延迟：让 Wi-Fi 尽量睡到最深一档，
    // 断网待机时的底电流能明显降下来（MAX_MODEM 只影响响应延迟）。
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_MAX_MODEM));

    set_state(HasCredentials() ? ZxNetState::kConnecting : ZxNetState::kNoCredentials);

    // 开机把「存了哪几组」打出来：配网出问题时要能一眼看出是不是名字存歪了
    EnsureStoreMigrated();
    const int saved = ZxWifiStoreCount();
    for (int i = 0; i < saved; ++i) {
        char one[33] = {};
        char pw[65] = {};
        if (ZxWifiStoreGet(i, one, sizeof(one), pw, sizeof(pw))) {
            ESP_LOGI(kTag, "已保存网络 %d/%d：%s（%u 字节，密码 %u 位）", i + 1, saved, one,
                     static_cast<unsigned>(strlen(one)), static_cast<unsigned>(strlen(pw)));
        }
    }
    return ESP_OK;
}

bool ZxNet::HasCredentials() {
    EnsureStoreMigrated();
    return ZxWifiStoreCount() > 0;
}

void ZxNet::GetSsid(char* out, int len) {
    EnsureStoreMigrated();
    if (!ZxWifiStoreGet(0, out, len, nullptr, 0)) out[0] = 0;
}

bool ZxNet::DebugAutoProvision() {
#if ZX_HAS_DEBUG_CREDS
    wifi_scan_config_t cfg = {};
    cfg.show_hidden = true;
    if (esp_wifi_scan_start(&cfg, true) != ESP_OK) {
        ESP_LOGE(kTag, "[debug] 扫描失败");
        return false;
    }
    uint16_t num = 32;
    static wifi_ap_record_t recs[32];
    if (esp_wifi_scan_get_ap_records(&num, recs) != ESP_OK) return false;

    char found[33] = {};
    for (int i = 0; i < num; ++i) {
        const char* name = reinterpret_cast<const char*>(recs[i].ssid);
        ESP_LOGI(kTag, "[debug] 扫描 %d: %s rssi=%d 信道=%d", i, name, recs[i].rssi,
                 recs[i].primary);
        if (found[0] == 0 &&
            strncmp(name, ZX_DEBUG_SSID_PREFIX, strlen(ZX_DEBUG_SSID_PREFIX)) == 0) {
            // 直接按字节拷 SSID 原始内容，不经过任何拼接/编码
            memcpy(found, name, strnlen(name, sizeof(found) - 1));
        }
    }
    if (found[0] == 0) {
        ESP_LOGW(kTag, "[debug] 没扫到名字以「%s」开头的 Wi-Fi", ZX_DEBUG_SSID_PREFIX);
        return false;
    }
    if (!NvsWrite(kNvsSsid, found) || !NvsWrite(kNvsPass, ZX_DEBUG_PASS)) return false;
    ESP_LOGI(kTag, "[debug] 已写入 Wi-Fi：%s（%u 字节）", found,
             static_cast<unsigned>(strlen(found)));
    return true;
#else
    return false;
#endif
}

esp_err_t ZxNet::StartPortal() {
    if (g_portal_running) return ESP_OK;

    if (g_ap_netif == nullptr) {
        g_ap_netif = esp_netif_create_default_wifi_ap();
        if (g_ap_netif == nullptr) return ESP_FAIL;
    }

    // 必须停在 APSTA：只切 AP 会把 STA 的驱动状态弄丢，后面连家里 Wi-Fi 会失败
    // 平时射频是关着的（省电），开热点前先把它拉起来
    if (g_radio_suspended) {
        g_radio_suspended = false;
        g_reconnect_pending = false;
        esp_wifi_start();
    }
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));

    uint8_t mac[6] = {};
    esp_wifi_get_mac(WIFI_IF_STA, mac);
    wifi_config_t ap = {};
    snprintf(reinterpret_cast<char*>(ap.ap.ssid), sizeof(ap.ap.ssid), "ZECTRIX-%02X%02X",
             mac[4], mac[5]);
    ap.ap.ssid_len = strlen(reinterpret_cast<char*>(ap.ap.ssid));
    ap.ap.channel = 6;
    ap.ap.max_connection = 4;
    ap.ap.authmode = WIFI_AUTH_OPEN;
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
    ESP_LOGI(kTag, "配网热点已开：%s", ap.ap.ssid);

    // 把设备自己作为 DNS 发给手机，否则手机解析不了任何域名
    esp_netif_ip_info_t ap_ip = {};
    if (esp_netif_get_ip_info(g_ap_netif, &ap_ip) == ESP_OK) {
        esp_netif_dns_info_t dns = {};
        dns.ip.type = ESP_IPADDR_TYPE_V4;
        dns.ip.u_addr.ip4.addr = ap_ip.ip.addr;
        esp_netif_set_dns_info(g_ap_netif, ESP_NETIF_DNS_MAIN, &dns);
        ESP_LOGI(kTag, "配网 DNS 指向 " IPSTR, IP2STR(&ap_ip.ip));
    }

    g_portal_running = true;
    ZxPortalStart();

    set_state(ZxNetState::kPortalRunning);
    return ESP_OK;
}

void ZxNet::GetApSsid(char* out, int len) {
    uint8_t mac[6] = {};
    esp_wifi_get_mac(WIFI_IF_STA, mac);
    snprintf(out, len, "ZECTRIX-%02X%02X", mac[4], mac[5]);
}

bool ZxNet::PortalRunning() const { return g_portal_running; }

void ZxNet::StopPortal() {
    g_portal_running = false;
    ZxPortalStop();
    esp_wifi_set_mode(WIFI_MODE_STA);
    // 热点关掉时如果还没连上，把重连链重新拉起来：
    // 配网期间被 g_portal_running 挡掉的重连，不能就这么断在半路。
    if (g_auto_reconnect && state_ != ZxNetState::kConnected && !g_reconnect_pending) {
        g_reconnect_pending = true;
        g_reconnect_delay_ms = kReconnectMinMs;
        xTaskCreate(ReconnectTask, "wifi_reconnect", 6144, nullptr, 4, nullptr);
    }
}

bool ZxNet::TakePortalSubmission(char* ssid, int ssid_len, char* pass, int pass_len) {
    return ZxPortalTakeSubmission(ssid, ssid_len, pass, pass_len);
}

esp_err_t ZxNet::Connect(int timeout_ms) {
    EnsureStoreMigrated();
    // 配过几组就扫一遍，只连「已保存且信号最好」的那一个：
    // 不挨个盲试——多组账号才不会因此多耗电。一个都没扫到就退回最近用的那组
    // （可能是隐藏网络），仍然只连一个。
    char ssid[33] = {};
    char pass[65] = {};
    if (PickSavedProfile(true, ssid, sizeof(ssid), pass, sizeof(pass), true) < 0) {
        return ESP_ERR_NOT_FOUND;
    }
    return ConnectWithCreds(ssid, pass, timeout_ms);
}

esp_err_t ZxNet::ConnectTo(const char* ssid, int timeout_ms) {
    EnsureStoreMigrated();
    if (ssid == nullptr || ssid[0] == 0) return ESP_ERR_INVALID_ARG;

    // 用户在配网页刚填的那一组：直接连它，不要再按「信号最好」挑成别的网络
    char ssids[ZX_WIFI_MAX_PROFILES][33] = {};
    char passes[ZX_WIFI_MAX_PROFILES][65] = {};
    const int n = LoadProfiles(ssids, passes);
    for (int i = 0; i < n; ++i) {
        if (strcmp(ssids[i], ssid) == 0) return ConnectWithCreds(ssids[i], passes[i], timeout_ms);
    }
    return ESP_ERR_NOT_FOUND;
}

esp_err_t ZxNet::ConnectWithCreds(const char* ssid, const char* pass, int timeout_ms) {
    // 只要用户配过网就允许重连：开机这一次连不上（路由器没开 / 离得远），
    // 也要能在网络恢复后自己连回去，而不是一直离线到重启。
    g_auto_reconnect = true;
    g_reconnect_delay_ms = kReconnectMinMs;
    g_auth_fail_streak = 0;  // 用户刚改/刚选过，重新给几次机会

    const ZxNetState prev_state = state_;
    set_state(ZxNetState::kConnecting);
    xEventGroupClearBits(g_events, kBitConnected | kBitFailed | kBitDisconnected);
    g_manual_connect = true;

    // 省电模式会把射频 stop 掉；切网前先拉起来。
    // 注意：这里不切 WIFI_MODE_STA。配网时我们是 APSTA，
    // 直接关掉 AP 会把手机正在读的那条响应掐断（浏览器报错）。
    esp_err_t err = ESP_OK;
    const bool was_suspended = g_radio_suspended;
    if (was_suspended) {
        g_radio_suspended = false;
        g_reconnect_pending = false;
        g_last_reason = 0;
        err = esp_wifi_start();
        if (err == ESP_OK) esp_wifi_set_ps(WIFI_PS_MAX_MODEM);
    } else {
        // 已经从 A 网连着（或正在连）：先断开，否则 set_config 会报「还在连接」
        xEventGroupClearBits(g_events, kBitDisconnected);
        esp_wifi_disconnect();
        if (prev_state == ZxNetState::kConnected) {
            xEventGroupWaitBits(g_events, kBitDisconnected, pdFALSE, pdFALSE,
                                pdMS_TO_TICKS(500));
        }
    }
    if (err != ESP_OK) {
        g_manual_connect = false;
        set_state(ZxNetState::kFailed);
        ESP_LOGW(kTag, "切网前启动射频失败：%s", esp_err_to_name(err));
        return err;
    }

    esp_err_t cfg_err = ESP_ERR_INVALID_STATE;
    for (int attempt = 0; attempt < 10; ++attempt) {
        cfg_err = ApplyStaConfig(ssid, pass);
        if (cfg_err != ESP_ERR_WIFI_STATE) break;
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    if (cfg_err == ESP_OK) {
        err = esp_wifi_connect();
        if (err != ESP_OK) cfg_err = err;
    }
    g_manual_connect = false;
    if (cfg_err != ESP_OK) {
        set_state(ZxNetState::kFailed);
        ESP_LOGW(kTag, "配置新 Wi-Fi 失败：%s", esp_err_to_name(cfg_err));
        return cfg_err;
    }

    // 扫描完马上同步一次界面：即使握手不到 1 秒就成功，也能看到已等待的时间
    if (g_connect_tick != nullptr) g_connect_tick(g_connect_tick_ctx, 0);

    // 一秒一醒：把「已经等了几秒」交给界面，让进度条走的是真时间而不是编的数字。
    // 时间用 esp_timer 量：刷屏本身要几百毫秒，不能靠循环次数当秒表。
    const int64_t start_us = esp_timer_get_time();
    int reported_s = -1;
    EventBits_t bits = 0;
    for (;;) {
        bits = xEventGroupWaitBits(g_events, kBitConnected | kBitFailed, pdFALSE, pdFALSE,
                                   pdMS_TO_TICKS(1000));
        if ((bits & (kBitConnected | kBitFailed)) != 0) break;
        const int elapsed_s = static_cast<int>((esp_timer_get_time() - start_us) / 1000000);
        if (elapsed_s > reported_s) {
            reported_s = elapsed_s;
            if (g_connect_tick != nullptr) g_connect_tick(g_connect_tick_ctx, elapsed_s);
        }
        if (elapsed_s * 1000 >= timeout_ms) break;
    }
    if ((bits & kBitConnected) != 0) {
        set_state(ZxNetState::kConnected);
        ZxWifiStorePromote(ssid);  // 连上了就把它提到第 0 组，下次优先
        StartSntpOnce();
#if ZX_HAS_DEBUG_CREDS
        // 调试：连上之后照样把配网 HTTP 挂在 80 端口，方便从局域网用 curl
        // 直接验证「页面渲染 + 表单提交解析」，不用手机、不用切热点。
        char ip[20] = {};
        GetIp(ip, sizeof(ip));
        ESP_LOGI(kTag, "[debug] 调试配网页已开：http://%s/", ip);
        ZxPortalStart();
#endif
        return ESP_OK;
    }

    set_state(ZxNetState::kFailed);
    esp_wifi_disconnect();
    ESP_LOGW(kTag, "连接 %s 超时", ssid);
    return ESP_FAIL;
}

void ZxNet::SetConnectTick(void (*tick)(void*, int), void* ctx) {
    g_connect_tick = tick;
    g_connect_tick_ctx = ctx;
}

bool ZxNet::IsConnected() {
    return state_ == ZxNetState::kConnected;
}

void ZxNet::SuspendRadio() {
    if (g_radio_suspended) return;
    // 配网热点开着时别关：AP 和 STA 共用射频，关了手机就掉线
    if (g_portal_running) return;
    if (state_ == ZxNetState::kNoCredentials) return;
    // 先把标记立起来，再断开：断线事件是异步的，晚一步就会被当成「掉线」重连
    g_radio_suspended = true;
    esp_wifi_disconnect();
    esp_wifi_stop();
    // 注意：state_ 保持 kConnected。这张屏上显示的是上次同步到的数据，
    // 状态栏没必要在两次同步之间闪成「掉线」；真连不上时下一个同步周期会改状态。
    ESP_LOGI(kTag, "Wi-Fi 已休眠（下次同步前唤醒）");
}

bool ZxNet::ResumeRadio(int timeout_ms) {
    if (g_portal_running) return state_ == ZxNetState::kConnected;
    if (state_ == ZxNetState::kNoCredentials) return false;
    const bool waking = g_radio_suspended;
    if (!waking && state_ == ZxNetState::kConnected) return true;

    if (waking) {
        g_radio_suspended = false;
        g_reconnect_pending = false;
        g_last_reason = 0;
        xEventGroupClearBits(g_events, kBitConnected | kBitFailed);
        set_state(ZxNetState::kConnecting);
        if (esp_wifi_start() != ESP_OK) {
            ESP_LOGE(kTag, "唤醒 Wi-Fi 失败");
            set_state(ZxNetState::kFailed);
            return false;
        }
        // stop/start 之后省电档可能回到默认，重新压到最深一档
        esp_wifi_set_ps(WIFI_PS_MAX_MODEM);
        // esp_wifi_start 会触发 STA_START，事件处理里自动发 connect
    } else {
        // 没休眠但已经掉线：补一次连接，别让这次同步就这么空过去
        g_last_reason = 0;
        xEventGroupClearBits(g_events, kBitConnected | kBitFailed);
        set_state(ZxNetState::kConnecting);
        esp_wifi_connect();
    }

    const int64_t start_us = esp_timer_get_time();
    for (;;) {
        const EventBits_t bits = xEventGroupWaitBits(g_events, kBitConnected | kBitFailed,
                                                     pdFALSE, pdFALSE, pdMS_TO_TICKS(500));
        if ((bits & kBitConnected) != 0) return true;
        if ((esp_timer_get_time() - start_us) / 1000 >= timeout_ms) break;
    }
    ESP_LOGW(kTag, "唤醒 Wi-Fi 超时（%d ms）", timeout_ms);
    set_state(ZxNetState::kFailed);
    return false;
}

const char* ZxNet::FailHint() {
    if (state_ == ZxNetState::kConnected) return "";
    switch (g_last_reason) {
        case WIFI_REASON_NO_AP_FOUND: return "没搜到这个 Wi-Fi（5G 热点不支持）";
        case WIFI_REASON_AUTH_FAIL:
        case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
        case WIFI_REASON_HANDSHAKE_TIMEOUT: return "密码不对，请重新输入";
        case WIFI_REASON_ASSOC_FAIL: return "路由器拒绝接入";
        case WIFI_REASON_BEACON_TIMEOUT: return "信号断了，靠近路由器试试";
        default: return "";
    }
}

void ZxNet::GetIp(char* out, int len) {
    esp_netif_ip_info_t ip = {};
    if (g_sta_netif != nullptr && esp_netif_get_ip_info(g_sta_netif, &ip) == ESP_OK) {
        snprintf(out, len, IPSTR, IP2STR(&ip.ip));
    } else {
        snprintf(out, len, "-");
    }
}

namespace {
char g_rx[8192];
int g_rx_len = 0;

esp_err_t HttpEventHandler(esp_http_client_event_t* ev) {
    if (ev->event_id == HTTP_EVENT_ON_DATA && ev->data_len > 0) {
        const int room = static_cast<int>(sizeof(g_rx)) - g_rx_len - 1;
        const int n = ev->data_len < room ? ev->data_len : room;
        if (n > 0) {
            memcpy(g_rx + g_rx_len, ev->data, n);
            g_rx_len += n;
        }
    }
    return ESP_OK;
}
}  // namespace

bool ZxNet::FetchSnapshot(ZxSnapshot* out, int timeout_ms) {
    g_rx_len = 0;

    esp_http_client_config_t cfg = {};
    cfg.url = ZX_SERVER_URL "/api/v1/snapshot";
    cfg.event_handler = &HttpEventHandler;
    cfg.timeout_ms = timeout_ms;
    cfg.disable_auto_redirect = true;

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (client == nullptr) return false;
    esp_http_client_set_header(client, "Authorization", "Bearer " ZX_READ_TOKEN);

    const esp_err_t err = esp_http_client_perform(client);
    const int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK || status != 200 || g_rx_len <= 0) {
        ESP_LOGW(kTag, "拉快照失败 err=%s http=%d len=%d", esp_err_to_name(err), status, g_rx_len);
        return false;
    }
    g_rx[g_rx_len] = 0;
    ParseSnapshot(g_rx, out);
    ESP_LOGI(kTag, "快照 %d 字节", g_rx_len);
    return true;
}