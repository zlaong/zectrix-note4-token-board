/**
 * @file assistant_ui.h
 * @brief OpenCode 语音助手 UI 界面
 * 
 * 基于 zectrix_demo_ui 框架，提供语音助手专用的显示界面
 */

#ifndef ASSISTANT_UI_H
#define ASSISTANT_UI_H

#include "esp_err.h"
#include "zectrix_demo_ui.h"
#include "zectrix_epd.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 助手 UI 句柄
 */
typedef struct {
    zectrix_epd_handle_t epd;
    ZectrixDemoUi* ui;
} assistant_ui_handle_t;

/**
 * @brief 初始化助手 UI
 * 
 * @param epd 墨水屏句柄
 * @param handle 输出的 UI 句柄
 * @return esp_err_t 
 */
esp_err_t assistant_ui_init(zectrix_epd_handle_t epd, assistant_ui_handle_t* handle);

/**
 * @brief 显示启动画面
 * 
 * @param handle UI 句柄
 * @return esp_err_t 
 */
esp_err_t assistant_ui_show_splash(assistant_ui_handle_t* handle);

/**
 * @brief 显示 Wi-Fi 连接状态
 * 
 * @param handle UI 句柄
 * @param status 状态文本（如 "Connecting...", "Connected"）
 * @param ssid Wi-Fi SSID
 * @param ip IP 地址字符串（如 "192.0.2.27"）
 * @return esp_err_t 
 */
esp_err_t assistant_ui_show_wifi_status(assistant_ui_handle_t* handle,
                                        const char* status,
                                        const char* ssid,
                                        const char* ip);

/**
 * @brief 显示对话界面
 * 
 * @param handle UI 句柄
 * @param user_text 用户输入文本
 * @param assistant_text 助手回复文本
 * @return esp_err_t 
 */
esp_err_t assistant_ui_show_conversation(assistant_ui_handle_t* handle,
                                         const char* user_text,
                                         const char* assistant_text);

/**
 * @brief 显示录音状态
 * 
 * @param handle UI 句柄
 * @param duration_ms 录音时长（毫秒）
 * @return esp_err_t 
 */
esp_err_t assistant_ui_show_recording(assistant_ui_handle_t* handle,
                                      uint32_t duration_ms);

/**
 * @brief 清空屏幕
 * 
 * @param handle UI 句柄
 * @return esp_err_t 
 */
esp_err_t assistant_ui_clear(assistant_ui_handle_t* handle);

#ifdef __cplusplus
}
#endif

#endif // ASSISTANT_UI_H
