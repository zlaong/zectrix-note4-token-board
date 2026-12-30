/**
 * @file assistant_ui.cc
 * @brief OpenCode 语音助手 UI 实现
 */

#include "assistant_ui.h"
#include <cstdio>
#include <cstring>
#include "esp_log.h"
#include "zectrix_canvas.h"

static const char* TAG = "assistant_ui";

esp_err_t assistant_ui_init(zectrix_epd_handle_t epd, assistant_ui_handle_t* handle) {
    if (!epd || !handle) {
        return ESP_ERR_INVALID_ARG;
    }

    handle->epd = epd;
    handle->ui = new ZectrixDemoUi(epd);
    
    if (!handle->ui) {
        ESP_LOGE(TAG, "无法分配 UI 对象");
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "助手 UI 初始化成功");
    return ESP_OK;
}

esp_err_t assistant_ui_show_splash(assistant_ui_handle_t* handle) {
    if (!handle || !handle->ui) {
        return ESP_ERR_INVALID_ARG;
    }

    ZectrixCanvas& canvas = handle->ui->canvas();
    canvas.Clear(true);  // 白色背景

    // 绘制标题
    canvas.TextCentered(80, "ZECTRIX Note 4", 2, false);
    canvas.TextCentered(110, "OpenCode Assistant", 1, false);
    
    // 绘制版本信息
    canvas.TextCentered(250, "Initializing...", 1, false);

    return handle->ui->RefreshFull();
}

esp_err_t assistant_ui_show_wifi_status(assistant_ui_handle_t* handle,
                                        const char* status,
                                        const char* ssid,
                                        const char* ip) {
    if (!handle || !handle->ui) {
        return ESP_ERR_INVALID_ARG;
    }

    ZectrixCanvas& canvas = handle->ui->canvas();
    canvas.Clear(true);

    // 顶部标题栏
    canvas.FillRect(0, 0, 400, 40, true);
    canvas.TextCentered(12, "OpenCode Assistant", 1, true);

    // Wi-Fi 状态
    char line[64];
    snprintf(line, sizeof(line), "WiFi: %s", status ? status : "Unknown");
    canvas.Text(20, 60, line, 1, false);

    // SSID（支持中文显示）
    if (ssid) {
        snprintf(line, sizeof(line), "SSID: %s", ssid);
        canvas.Text(20, 85, line, 1, false);
    }

    // IP 地址
    if (ip) {
        snprintf(line, sizeof(line), "IP: %s", ip);
        canvas.Text(20, 110, line, 2, false);
    }

    // 底部提示
    canvas.TextCentered(260, "Ready for voice input", 1, false);
    canvas.TextCentered(280, "Long press BOOT", 1, false);

    return handle->ui->RefreshFull();
}

esp_err_t assistant_ui_show_conversation(assistant_ui_handle_t* handle,
                                         const char* user_text,
                                         const char* assistant_text) {
    if (!handle || !handle->ui) {
        return ESP_ERR_INVALID_ARG;
    }

    ZectrixCanvas& canvas = handle->ui->canvas();
    canvas.Clear(true);

    // 顶部标题栏
    canvas.FillRect(0, 0, 400, 30, true);
    canvas.TextCentered(8, "Conversation", 1, true);

    // 用户输入区域
    canvas.Text(10, 45, "You:", 1, false);
    if (user_text) {
        // TODO: 实现文本自动换行
        canvas.Text(10, 65, user_text, 1, false);
    }

    // 分隔线
    canvas.Line(10, 120, 390, 120, true);

    // 助手回复区域
    canvas.Text(10, 135, "Assistant:", 1, false);
    if (assistant_text) {
        // TODO: 实现文本自动换行
        canvas.Text(10, 155, assistant_text, 1, false);
    }

    return handle->ui->RefreshFull();
}

esp_err_t assistant_ui_show_recording(assistant_ui_handle_t* handle,
                                      uint32_t duration_ms) {
    if (!handle || !handle->ui) {
        return ESP_ERR_INVALID_ARG;
    }

    ZectrixCanvas& canvas = handle->ui->canvas();
    canvas.Clear(true);

    // 居中显示录音图标（用文字模拟）
    canvas.TextCentered(100, "RECORDING", 3, false);

    // 显示时长
    char time_str[32];
    snprintf(time_str, sizeof(time_str), "%lu.%lu s", 
             (unsigned long)(duration_ms / 1000), 
             (unsigned long)((duration_ms % 1000) / 100));
    canvas.TextCentered(160, time_str, 2, false);

    // 提示
    canvas.TextCentered(250, "Release BOOT to stop", 1, false);

    // 使用快速刷新（部分刷新）
    zectrix_epd_rect_t rect = {0, 100, 400, 180};
    return handle->ui->RefreshPartial(rect);
}

esp_err_t assistant_ui_clear(assistant_ui_handle_t* handle) {
    if (!handle || !handle->ui) {
        return ESP_ERR_INVALID_ARG;
    }

    return handle->ui->ClearDisplay();
}
