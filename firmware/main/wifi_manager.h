/**
 * @file wifi_manager.h
 * @brief Wi-Fi 连接管理模块
 * 
 * 功能：
 * - Wi-Fi Station 模式连接
 * - 自动重连机制
 * - 事件通知（连接成功、断开等）
 * - NVS 存储 Wi-Fi 凭据
 */

#ifndef WIFI_MANAGER_H
#define WIFI_MANAGER_H

#include "esp_err.h"
#include "esp_event.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Wi-Fi 连接状态
 */
typedef enum {
    WIFI_STATE_DISCONNECTED = 0,  /**< 未连接 */
    WIFI_STATE_CONNECTING,         /**< 连接中 */
    WIFI_STATE_CONNECTED,          /**< 已连接 */
    WIFI_STATE_GOT_IP,             /**< 已获取 IP */
    WIFI_STATE_RECONNECTING,       /**< 重连中 */
} wifi_state_t;

/**
 * @brief Wi-Fi 事件回调函数类型
 * 
 * @param event Wi-Fi 事件 ID
 * @param event_data 事件数据
 */
typedef void (*wifi_event_callback_t)(wifi_state_t state, void *event_data);

/**
 * @brief 初始化 Wi-Fi 管理器
 * 
 * @return 
 *    - ESP_OK: 初始化成功
 *    - ESP_FAIL: 初始化失败
 */
esp_err_t wifi_manager_init(void);

/**
 * @brief 连接到 Wi-Fi 网络
 * 
 * @param ssid Wi-Fi SSID
 * @param password Wi-Fi 密码
 * @return 
 *    - ESP_OK: 连接命令发送成功
 *    - ESP_ERR_INVALID_ARG: 参数无效
 */
esp_err_t wifi_manager_connect(const char *ssid, const char *password);

/**
 * @brief 断开 Wi-Fi 连接
 * 
 * @return 
 *    - ESP_OK: 成功
 */
esp_err_t wifi_manager_disconnect(void);

/**
 * @brief 获取当前 Wi-Fi 连接状态
 * 
 * @return 当前状态
 */
wifi_state_t wifi_manager_get_state(void);

/**
 * @brief 注册 Wi-Fi 状态变化回调
 * 
 * @param callback 回调函数
 * @return 
 *    - ESP_OK: 成功
 */
esp_err_t wifi_manager_register_callback(wifi_event_callback_t callback);

/**
 * @brief 从 NVS 读取并连接到上次保存的 Wi-Fi
 * 
 * @return 
 *    - ESP_OK: 成功
 *    - ESP_ERR_NOT_FOUND: NVS 中没有保存的 Wi-Fi
 */
esp_err_t wifi_manager_connect_saved(void);

/**
 * @brief 保存 Wi-Fi 凭据到 NVS
 * 
 * @param ssid Wi-Fi SSID
 * @param password Wi-Fi 密码
 * @return 
 *    - ESP_OK: 成功
 */
esp_err_t wifi_manager_save_credentials(const char *ssid, const char *password);

#ifdef __cplusplus
}
#endif

#endif // WIFI_MANAGER_H
