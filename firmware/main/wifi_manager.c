/**
 * @file wifi_manager.c
 * @brief Wi-Fi 连接管理模块实现
 *
 * 实现要点：
 *   - esp_wifi Station 模式连接
 *   - NVS 存储/读取 Wi-Fi 凭据（namespace: "wifi_cfg"）
 *   - 自动重连（断线后延时重试，CONFIG_WIFI_RECONNECT_INTERVAL_MS）
 *   - 通过回调把状态变化通知给上层（main.c）
 *
 * TODO（后续完善，当前为可编译的最小实现）：
 *   - 失败次数超过 CONFIG_WIFI_MAX_RETRY 后的处理策略（当前为无限重试）
 *   - 配网流程（Captive Portal / BLE provisioning），当前要求硬编码或已有 NVS 凭据
 */

#include "wifi_manager.h"

#include <string.h>

#include "app_config.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "nvs.h"

static const char *TAG = "wifi_manager";

#define WIFI_NVS_NAMESPACE "wifi_cfg"
#define WIFI_NVS_KEY_SSID "ssid"
#define WIFI_NVS_KEY_PASS "password"

static wifi_state_t s_state = WIFI_STATE_DISCONNECTED;
static wifi_event_callback_t s_callback = NULL;
static esp_netif_t *s_netif = NULL;
static bool s_wifi_initialized = false;

static void notify_state(wifi_state_t state, void *event_data) {
    s_state = state;
    if (s_callback) {
        s_callback(state, event_data);
    }
}

/**
 * @brief 延时重连任务（断线后调用）
 */
static void reconnect_task(void *arg) {
    vTaskDelay(pdMS_TO_TICKS(CONFIG_WIFI_RECONNECT_INTERVAL_MS));
    notify_state(WIFI_STATE_RECONNECTING, NULL);
    esp_wifi_connect();
    vTaskDelete(NULL);
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                                int32_t event_id, void *event_data) {
    if (event_base == WIFI_EVENT) {
        switch (event_id) {
            case WIFI_EVENT_STA_START:
                ESP_LOGI(TAG, "WIFI_EVENT_STA_START，发起连接");
                notify_state(WIFI_STATE_CONNECTING, NULL);
                esp_wifi_connect();
                break;

            case WIFI_EVENT_STA_CONNECTED:
                ESP_LOGI(TAG, "WIFI_EVENT_STA_CONNECTED");
                notify_state(WIFI_STATE_CONNECTED, event_data);
                break;

            case WIFI_EVENT_STA_DISCONNECTED:
                ESP_LOGW(TAG, "WIFI_EVENT_STA_DISCONNECTED，%d 毫秒后重连",
                         CONFIG_WIFI_RECONNECT_INTERVAL_MS);
                notify_state(WIFI_STATE_DISCONNECTED, event_data);
                // 用独立任务做延时重连，避免在事件回调里直接阻塞/递归调用
                xTaskCreate(reconnect_task, "wifi_reconnect", 2048, NULL, 5, NULL);
                break;

            default:
                break;
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ESP_LOGI(TAG, "IP_EVENT_STA_GOT_IP");
        notify_state(WIFI_STATE_GOT_IP, event_data);
    }
}

esp_err_t wifi_manager_init(void) {
    if (s_wifi_initialized) {
        return ESP_OK;
    }

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_netif = esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                &wifi_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                &wifi_event_handler, NULL));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());

    s_wifi_initialized = true;
    ESP_LOGI(TAG, "wifi_manager 初始化完成");
    return ESP_OK;
}

esp_err_t wifi_manager_connect(const char *ssid, const char *password) {
    if (ssid == NULL || strlen(ssid) == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    wifi_config_t wifi_config = {0};
    strlcpy((char *)wifi_config.sta.ssid, ssid, sizeof(wifi_config.sta.ssid));
    if (password != NULL) {
        strlcpy((char *)wifi_config.sta.password, password,
                sizeof(wifi_config.sta.password));
    }
    wifi_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;

    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));

    ESP_LOGI(TAG, "正在连接 SSID: %s", ssid);
    notify_state(WIFI_STATE_CONNECTING, NULL);
    return esp_wifi_connect();
}

esp_err_t wifi_manager_disconnect(void) {
    return esp_wifi_disconnect();
}

wifi_state_t wifi_manager_get_state(void) {
    return s_state;
}

esp_err_t wifi_manager_register_callback(wifi_event_callback_t callback) {
    s_callback = callback;
    return ESP_OK;
}

esp_err_t wifi_manager_save_credentials(const char *ssid, const char *password) {
    nvs_handle_t handle;
    esp_err_t err = nvs_open(WIFI_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "打开 NVS 失败: %s", esp_err_to_name(err));
        return err;
    }

    err = nvs_set_str(handle, WIFI_NVS_KEY_SSID, ssid);
    if (err == ESP_OK) {
        err = nvs_set_str(handle, WIFI_NVS_KEY_PASS, password);
    }
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }

    nvs_close(handle);
    return err;
}

esp_err_t wifi_manager_connect_saved(void) {
    nvs_handle_t handle;
    esp_err_t err = nvs_open(WIFI_NVS_NAMESPACE, NVS_READONLY, &handle);
    if (err != ESP_OK) {
        // NVS 里还没有这个 namespace，视为"未保存凭据"
        return ESP_ERR_NOT_FOUND;
    }

    char ssid[33] = {0};
    char password[65] = {0};
    size_t ssid_len = sizeof(ssid);
    size_t pass_len = sizeof(password);

    err = nvs_get_str(handle, WIFI_NVS_KEY_SSID, ssid, &ssid_len);
    if (err == ESP_OK) {
        err = nvs_get_str(handle, WIFI_NVS_KEY_PASS, password, &pass_len);
    }
    nvs_close(handle);

    if (err != ESP_OK) {
        return ESP_ERR_NOT_FOUND;
    }

    return wifi_manager_connect(ssid, password);
}
