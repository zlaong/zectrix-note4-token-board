/**
 * @file button_handler.h
 * @brief 按键检测与事件处理模块
 * 
 * 功能：
 * - 长按、短按、双击检测
 * - 防抖处理
 * - 按键事件回调
 */

#ifndef BUTTON_HANDLER_H
#define BUTTON_HANDLER_H

#include "esp_err.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 按键事件类型
 */
typedef enum {
    BUTTON_EVENT_NONE = 0,
    BUTTON_EVENT_SHORT_PRESS,   /**< 短按（< 500ms）*/
    BUTTON_EVENT_LONG_PRESS,    /**< 长按（> 500ms）*/
    BUTTON_EVENT_DOUBLE_CLICK,  /**< 双击 */
    BUTTON_EVENT_RELEASED,      /**< 释放 */
} button_event_t;

/**
 * @brief 按键 ID
 */
typedef enum {
    BUTTON_BOOT = 0,   /**< BOOT 键（正面圆形键）*/
    BUTTON_UP,         /**< 上翻页键 */
    BUTTON_DOWN,       /**< 下翻页键 */
} button_id_t;

/**
 * @brief 按键事件回调函数
 * 
 * @param button 触发事件的按键 ID
 * @param event 事件类型
 */
typedef void (*button_event_callback_t)(button_id_t button, button_event_t event);

/**
 * @brief 初始化按键处理模块
 * 
 * @param callback 按键事件回调函数
 * @return 
 *    - ESP_OK: 成功
 */
esp_err_t button_handler_init(button_event_callback_t callback);

/**
 * @brief 启动按键扫描任务
 * 
 * @return 
 *    - ESP_OK: 成功
 */
esp_err_t button_handler_start(void);

/**
 * @brief 停止按键扫描任务
 * 
 * @return 
 *    - ESP_OK: 成功
 */
esp_err_t button_handler_stop(void);

#ifdef __cplusplus
}
#endif

#endif // BUTTON_HANDLER_H
