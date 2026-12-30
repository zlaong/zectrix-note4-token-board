/**
 * @file bailian_client.h
 * @brief 百炼 LLM 客户端（HTTP + SSE 流式）
 */

#ifndef BAILIAN_CLIENT_H_
#define BAILIAN_CLIENT_H_

#include "esp_err.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief SSE 事件回调函数
 * @param content 接收到的增量文本（delta.content）
 * @param is_done 是否为最后一块（收到 [DONE] 或连接关闭）
 * @param user_data 用户自定义数据
 */
typedef void (*bailian_sse_callback_t)(const char* content, bool is_done, void* user_data);

/**
 * @brief 初始化百炼客户端
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t bailian_client_init(void);

/**
 * @brief 发送文本到百炼 LLM，流式接收回复
 * @param text 用户输入文本
 * @param callback SSE 事件回调（每收到一块就调用一次）
 * @param user_data 传递给回调的自定义数据
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t bailian_client_send_text(const char* text, 
                                    bailian_sse_callback_t callback,
                                    void* user_data);

#ifdef __cplusplus
}
#endif

#endif  // BAILIAN_CLIENT_H_
