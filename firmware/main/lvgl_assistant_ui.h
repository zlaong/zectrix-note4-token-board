// LVGL UI 适配层 - 替代 assistant_ui
#pragma once

#include <lvgl.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    lv_obj_t* screen;
    lv_obj_t* status_label;
    lv_obj_t* ssid_label;
    lv_obj_t* ip_label;
    lv_obj_t* hint_label;
} lvgl_assistant_ui_t;

// 初始化 LVGL UI
esp_err_t lvgl_assistant_ui_init(lvgl_assistant_ui_t* ui);

// 显示启动画面
void lvgl_assistant_ui_show_splash(lvgl_assistant_ui_t* ui);

// 显示 Wi-Fi 状态
void lvgl_assistant_ui_show_wifi_status(lvgl_assistant_ui_t* ui, 
                                        const char* status,
                                        const char* ssid,
                                        const char* ip);

#ifdef __cplusplus
}
#endif
