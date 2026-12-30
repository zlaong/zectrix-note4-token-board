#include "lvgl_assistant_ui.h"
#include "esp_log.h"
#include <string.h>

static const char* TAG = "lvgl_ui";

// 外部字体声明（在 xiaozhi_fonts 中定义）
LV_FONT_DECLARE(SourceHanSansSC_Regular_slim);

esp_err_t lvgl_assistant_ui_init(lvgl_assistant_ui_t* ui) {
    if (ui == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    
    // 创建一个全屏的基础对象
    ui->screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(ui->screen, lv_color_white(), 0);
    
    // 创建标签（占位，后续显示时再设置内容）
    ui->status_label = lv_label_create(ui->screen);
    lv_obj_set_style_text_font(ui->status_label, &SourceHanSansSC_Regular_slim, 0);
    lv_obj_set_style_text_color(ui->status_label, lv_color_black(), 0);
    lv_obj_set_pos(ui->status_label, 20, 60);
    
    ui->ssid_label = lv_label_create(ui->screen);
    lv_obj_set_style_text_font(ui->ssid_label, &SourceHanSansSC_Regular_slim, 0);
    lv_obj_set_style_text_color(ui->ssid_label, lv_color_black(), 0);
    lv_obj_set_pos(ui->ssid_label, 20, 85);
    
    ui->ip_label = lv_label_create(ui->screen);
    lv_obj_set_style_text_font(ui->ip_label, &SourceHanSansSC_Regular_slim, 0);
    lv_obj_set_style_text_color(ui->ip_label, lv_color_black(), 0);
    lv_obj_set_pos(ui->ip_label, 20, 110);
    
    ui->hint_label = lv_label_create(ui->screen);
    lv_obj_set_style_text_font(ui->hint_label, &SourceHanSansSC_Regular_slim, 0);
    lv_obj_set_style_text_color(ui->hint_label, lv_color_black(), 0);
    lv_obj_set_pos(ui->hint_label, 20, 260);
    
    ESP_LOGI(TAG, "LVGL UI 初始化成功");
    return ESP_OK;
}

void lvgl_assistant_ui_show_splash(lvgl_assistant_ui_t* ui) {
    if (ui == NULL || ui->screen == NULL) {
        return;
    }
    
    ESP_LOGI(TAG, "显示启动画面");
    
    lv_scr_load(ui->screen);
    
    // 清空所有标签
    lv_label_set_text(ui->status_label, "");
    lv_label_set_text(ui->ssid_label, "");
    lv_label_set_text(ui->ip_label, "");
    
    // 显示启动信息
    lv_label_set_text(ui->hint_label, "OpenCode 语音助手\n正在启动...");
    lv_obj_center(ui->hint_label);
    
    // 标记整个屏幕需要重绘
    lv_obj_invalidate(ui->screen);
    
    ESP_LOGI(TAG, "启动画面已设置，等待 LVGL 刷新");
}

void lvgl_assistant_ui_show_wifi_status(lvgl_assistant_ui_t* ui,
                                        const char* status,
                                        const char* ssid,
                                        const char* ip) {
    if (ui == NULL || ui->screen == NULL) {
        return;
    }
    
    lv_scr_load(ui->screen);
    
    // 显示 Wi-Fi 状态
    char buf[128];
    
    if (status) {
        snprintf(buf, sizeof(buf), "WiFi: %s", status);
        lv_label_set_text(ui->status_label, buf);
    }
    
    if (ssid) {
        snprintf(buf, sizeof(buf), "网络: %s", ssid);
        lv_label_set_text(ui->ssid_label, buf);
    }
    
    if (ip) {
        snprintf(buf, sizeof(buf), "IP: %s", ip);
        lv_label_set_text(ui->ip_label, buf);
    }
    
    lv_label_set_text(ui->hint_label, "准备就绪\n长按 BOOT 键开始录音");
    
    // 标记整个屏幕需要重绘
    lv_obj_invalidate(ui->screen);
    
    ESP_LOGI(TAG, "更新 Wi-Fi 状态显示: %s, %s, %s", 
             status ? status : "-", 
             ssid ? ssid : "-", 
             ip ? ip : "-");
}
