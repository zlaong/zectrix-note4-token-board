/**
 * @file bailian_client.c
 * @brief 百炼 LLM 客户端实现（HTTP + SSE 流式）
 */

#include "bailian_client.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "cJSON.h"
#include <string.h>

static const char *TAG = "bailian";

// 百炼服务配置
#define BAILIAN_HOST "https://dk-ai.dkzsxt.com"
#define BAILIAN_PATH "/v1/chat/completions"
#define BAILIAN_MODEL "qwen-plus"
#define BAILIAN_SYSTEM_PROMPT "你是 ZECTRIX Note 4 设备上的语音助手，请用简洁友好的方式回答用户问题。回答控制在 50 字以内。"

// SSE 解析上下文
typedef struct {
    bailian_sse_callback_t callback;
    void* user_data;
    char line_buffer[1024];  // 当前行缓冲
    size_t line_len;         // 当前行长度
} sse_context_t;

esp_err_t bailian_client_init(void) {
    ESP_LOGI(TAG, "百炼客户端初始化");
    return ESP_OK;
}

/**
 * @brief 解析 SSE 数据行
 * @param line 完整的一行（不含 \n）
 * @param ctx SSE 上下文
 */
static void parse_sse_line(const char* line, sse_context_t* ctx) {
    // SSE 格式：data: {"choices":[{"delta":{"content":"文本"}}]}
    if (strncmp(line, "data: ", 6) != 0) {
        return;
    }
    
    const char* json_str = line + 6;
    
    // 检查是否为结束标记
    if (strcmp(json_str, "[DONE]") == 0) {
        ESP_LOGI(TAG, "收到 SSE [DONE] 标记");
        if (ctx->callback) {
            ctx->callback(NULL, true, ctx->user_data);
        }
        return;
    }
    
    // 解析 JSON
    cJSON* root = cJSON_Parse(json_str);
    if (!root) {
        ESP_LOGW(TAG, "JSON 解析失败: %s", json_str);
        return;
    }
    
    // 提取 choices[0].delta.content
    cJSON* choices = cJSON_GetObjectItem(root, "choices");
    if (choices && cJSON_IsArray(choices)) {
        cJSON* first = cJSON_GetArrayItem(choices, 0);
        if (first) {
            cJSON* delta = cJSON_GetObjectItem(first, "delta");
            if (delta) {
                cJSON* content = cJSON_GetObjectItem(delta, "content");
                if (content && cJSON_IsString(content)) {
                    const char* text = content->valuestring;
                    if (text && strlen(text) > 0) {
                        ESP_LOGI(TAG, "收到内容: %s", text);
                        if (ctx->callback) {
                            ctx->callback(text, false, ctx->user_data);
                        }
                    }
                }
            }
        }
    }
    
    cJSON_Delete(root);
}

/**
 * @brief HTTP 响应事件处理器
 */
static esp_err_t http_event_handler(esp_http_client_event_t *evt) {
    sse_context_t* ctx = (sse_context_t*)evt->user_data;
    
    switch (evt->event_id) {
        case HTTP_EVENT_ON_DATA:
            if (!esp_http_client_is_chunked_response(evt->client)) {
                ESP_LOGW(TAG, "非 chunked 响应，不支持 SSE");
                break;
            }
            
            // 逐字节处理，按行解析 SSE 事件
            for (int i = 0; i < evt->data_len; i++) {
                char c = ((char*)evt->data)[i];
                
                if (c == '\n') {
                    // 行结束，解析这一行
                    ctx->line_buffer[ctx->line_len] = '\0';
                    if (ctx->line_len > 0) {
                        parse_sse_line(ctx->line_buffer, ctx);
                    }
                    ctx->line_len = 0;
                } else if (c != '\r') {  // 跳过 \r
                    if (ctx->line_len < sizeof(ctx->line_buffer) - 1) {
                        ctx->line_buffer[ctx->line_len++] = c;
                    }
                }
            }
            break;
            
        case HTTP_EVENT_ON_FINISH:
            ESP_LOGI(TAG, "HTTP 请求完成");
            // 处理最后一行（如果没有以 \n 结尾）
            if (ctx->line_len > 0) {
                ctx->line_buffer[ctx->line_len] = '\0';
                parse_sse_line(ctx->line_buffer, ctx);
            }
            // 通知结束
            if (ctx->callback) {
                ctx->callback(NULL, true, ctx->user_data);
            }
            break;
            
        case HTTP_EVENT_ERROR:
            ESP_LOGE(TAG, "HTTP 请求错误");
            if (ctx->callback) {
                ctx->callback(NULL, true, ctx->user_data);
            }
            break;
            
        default:
            break;
    }
    
    return ESP_OK;
}

esp_err_t bailian_client_send_text(const char* text, 
                                    bailian_sse_callback_t callback,
                                    void* user_data) {
    if (!text) {
        return ESP_ERR_INVALID_ARG;
    }
    
    ESP_LOGI(TAG, "发送文本到百炼: %s", text);
    
    // 构造请求体 JSON
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "model", BAILIAN_MODEL);
    cJSON_AddBoolToObject(root, "stream", true);
    cJSON_AddNumberToObject(root, "temperature", 0.7);
    cJSON_AddStringToObject(root, "response_language", "zh");
    cJSON_AddStringToObject(root, "project_id", "zectrix_voice_assistant");
    
    cJSON* messages = cJSON_CreateArray();
    
    // system 消息
    cJSON* system_msg = cJSON_CreateObject();
    cJSON_AddStringToObject(system_msg, "role", "system");
    cJSON_AddStringToObject(system_msg, "content", BAILIAN_SYSTEM_PROMPT);
    cJSON_AddItemToArray(messages, system_msg);
    
    // user 消息
    cJSON* user_msg = cJSON_CreateObject();
    cJSON_AddStringToObject(user_msg, "role", "user");
    cJSON_AddStringToObject(user_msg, "content", text);
    cJSON_AddItemToArray(messages, user_msg);
    
    cJSON_AddItemToObject(root, "messages", messages);
    
    char* post_data = cJSON_PrintUnformatted(root);
    if (!post_data) {
        cJSON_Delete(root);
        return ESP_ERR_NO_MEM;
    }
    
    ESP_LOGI(TAG, "请求体: %s", post_data);
    
    // SSE 解析上下文
    sse_context_t sse_ctx = {
        .callback = callback,
        .user_data = user_data,
        .line_len = 0
    };
    
    // 配置 HTTP 客户端（使用 ESP-IDF 证书包验证）
    esp_http_client_config_t config = {
        .url = BAILIAN_HOST BAILIAN_PATH,
        .method = HTTP_METHOD_POST,
        .event_handler = http_event_handler,
        .user_data = &sse_ctx,
        .timeout_ms = 30000,
        .buffer_size = 2048,
        .buffer_size_tx = 2048,
        .crt_bundle_attach = esp_crt_bundle_attach,  // 使用内置证书包
        .is_async = false
    };
    
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        free(post_data);
        cJSON_Delete(root);
        return ESP_FAIL;
    }
    
    // 设置请求头
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(client, post_data, strlen(post_data));
    
    // 执行请求（阻塞直到完成）
    esp_err_t err = esp_http_client_perform(client);
    
    if (err == ESP_OK) {
        int status = esp_http_client_get_status_code(client);
        ESP_LOGI(TAG, "HTTP 状态码: %d", status);
        if (status != 200) {
            err = ESP_FAIL;
        }
    } else {
        ESP_LOGE(TAG, "HTTP 请求失败: %s", esp_err_to_name(err));
    }
    
    esp_http_client_cleanup(client);
    free(post_data);
    cJSON_Delete(root);
    
    return err;
}
