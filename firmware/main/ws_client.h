/**
 * @file ws_client.h
 * @brief WebSocket 客户端模块
 * 
 * 功能：
 * - 连接到远程桥接服务
 * - 发送音频数据和控制消息
 * - 接收转写结果和状态更新
 * - 自动重连和心跳保活
 */

#ifndef WS_CLIENT_H
#define WS_CLIENT_H

#include "esp_err.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief WebSocket 连接状态
 */
typedef enum {
    WS_STATE_DISCONNECTED = 0,
    WS_STATE_CONNECTING,
    WS_STATE_CONNECTED,
    WS_STATE_AUTHENTICATED,
} ws_state_t;

/**
 * @brief WebSocket 消息类型
 */
typedef enum {
    WS_MSG_HELLO = 0,          /**< 握手消息 */
    WS_MSG_PTT_START,          /**< 开始录音 */
    WS_MSG_AUDIO_CHUNK,        /**< 音频数据块 */
    WS_MSG_PTT_STOP,           /**< 停止录音 */
    WS_MSG_GET_PRINTER_STATUS, /**< 请求打印机状态 */
    WS_MSG_STATUS,             /**< 状态更新（服务端→设备）*/
    WS_MSG_TRANSCRIPT_PARTIAL, /**< 部分转写结果 */
    WS_MSG_TRANSCRIPT_FINAL,   /**< 最终转写结果 */
    WS_MSG_ASSISTANT_RESPONSE, /**< AI 回复 */
    WS_MSG_PRINTER_STATUS,     /**< 打印机状态 */
} ws_msg_type_t;

/**
 * @brief WebSocket 消息回调函数
 * 
 * @param msg_type 消息类型
 * @param data 消息数据（JSON 字符串或二进制数据）
 * @param len 数据长度
 */
typedef void (*ws_message_callback_t)(ws_msg_type_t msg_type, const char *data, size_t len);

/**
 * @brief 初始化 WebSocket 客户端
 * 
 * @param uri WebSocket 服务端 URI（例如 "ws://192.168.1.100:3000"）
 * @param callback 消息回调函数
 * @return 
 *    - ESP_OK: 成功
 *    - ESP_FAIL: 失败
 */
esp_err_t ws_client_init(const char *uri, ws_message_callback_t callback);

/**
 * @brief 连接到 WebSocket 服务端
 * 
 * @return 
 *    - ESP_OK: 成功
 */
esp_err_t ws_client_connect(void);

/**
 * @brief 断开连接
 * 
 * @return 
 *    - ESP_OK: 成功
 */
esp_err_t ws_client_disconnect(void);

/**
 * @brief 发送文本消息（JSON）
 * 
 * @param msg_type 消息类型
 * @param json_data JSON 字符串
 * @return 
 *    - ESP_OK: 成功
 */
esp_err_t ws_client_send_text(ws_msg_type_t msg_type, const char *json_data);

/**
 * @brief 发送二进制数据（音频）
 * 
 * @param data 数据指针
 * @param len 数据长度
 * @return 
 *    - ESP_OK: 成功
 */
esp_err_t ws_client_send_binary(const uint8_t *data, size_t len);

/**
 * @brief 获取当前连接状态
 * 
 * @return 连接状态
 */
ws_state_t ws_client_get_state(void);

#ifdef __cplusplus
}
#endif

#endif // WS_CLIENT_H
