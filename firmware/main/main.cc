/**
 * @file main.c
 * @brief ZECTRIX OpenCode 语音助手固件 - 主入口
 *
 * 当前阶段：集成 LVGL 中文显示支持
 *   - 初始化 NVS（Wi-Fi 凭据存储依赖）
 *   - 初始化 LVGL 和墨水屏显示
 *   - 初始化并连接 Wi-Fi
 *   - 支持完整中文显示（思源黑体）
 */

#include "esp_err.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "nvs_flash.h"
#include <cstdio>
#include <cstring>

#include "app_config.h"
#include "wifi_manager.h"
#include "zectrix_epd.h"
#include "zectrix_board.h"
#include "lvgl_assistant_ui.h"
#include "esp_lvgl_port.h"
#include "lvgl.h"
#include "bailian_client.h"

static const char *TAG = "main";
static zectrix_epd_handle_t epd_handle = NULL;
static lvgl_assistant_ui_t lvgl_ui = {};

// 墨水屏帧缓冲：LVGL 渲染结果转换为 1bpp（1=白，0=黑）后写入 epd_frame，
// 刷新任务再拷贝到 epd_tx_frame 发送，避免刷屏期间被 LVGL 改写
static uint8_t* epd_frame = NULL;
static uint8_t* epd_tx_frame = NULL;
static uint8_t* epd_prev_frame = NULL;  // 上一帧，用于差异分析
static SemaphoreHandle_t epd_frame_mutex = NULL;
static TaskHandle_t epd_refresh_task_handle = NULL;
static const uint8_t EPD_BW_THRESHOLD = 200;

static inline bool rgb565_is_white(uint16_t c) {
    uint8_t r = (uint8_t)((((c >> 11) & 0x1F) * 255 + 15) / 31);
    uint8_t g = (uint8_t)((((c >> 5) & 0x3F) * 255 + 31) / 63);
    uint8_t b = (uint8_t)(((c & 0x1F) * 255 + 15) / 31);
    uint16_t y = (uint16_t)((77 * r + 150 * g + 29 * b) >> 8);
    return y >= EPD_BW_THRESHOLD;
}

// LVGL 刷新回调：只做 RGB565 -> 1bpp 转换，最后一块到达后通知刷新任务
static void epd_flush_callback(lv_display_t* disp, const lv_area_t* area, uint8_t* px_map) {
    const uint16_t* src = (const uint16_t*)px_map;
    const int src_w = area->x2 - area->x1 + 1;
    const int bytes_per_row = ZECTRIX_EPD_PANEL_WIDTH / 8;

    xSemaphoreTake(epd_frame_mutex, portMAX_DELAY);
    for (int y = area->y1; y <= area->y2; y++) {
        if (y < 0 || y >= ZECTRIX_EPD_PANEL_HEIGHT) continue;
        const uint16_t* row = src + (y - area->y1) * src_w;
        for (int x = area->x1; x <= area->x2; x++) {
            if (x < 0 || x >= ZECTRIX_EPD_PANEL_WIDTH) continue;
            uint8_t* p = &epd_frame[y * bytes_per_row + (x >> 3)];
            uint8_t mask = (uint8_t)(0x80 >> (x & 7));
            if (rgb565_is_white(row[x - area->x1])) *p |= mask;
            else *p &= (uint8_t)~mask;
        }
    }
    xSemaphoreGive(epd_frame_mutex);

    if (lv_display_flush_is_last(disp) && epd_refresh_task_handle) {
        xTaskNotifyGive(epd_refresh_task_handle);
    }
    lv_display_flush_ready(disp);
}

// 计算两帧之间的差异区域（返回包含所有变化像素的最小矩形）
static zectrix_epd_rect_t calculate_diff_rect(const uint8_t* prev, const uint8_t* curr) {
    const int bytes_per_row = ZECTRIX_EPD_PANEL_WIDTH / 8;
    int min_x = ZECTRIX_EPD_PANEL_WIDTH, max_x = -1;
    int min_y = ZECTRIX_EPD_PANEL_HEIGHT, max_y = -1;
    size_t diff_bits = 0;

    for (int y = 0; y < ZECTRIX_EPD_PANEL_HEIGHT; y++) {
        const uint8_t* p = prev + y * bytes_per_row;
        const uint8_t* c = curr + y * bytes_per_row;
        for (int xb = 0; xb < bytes_per_row; xb++) {
            uint8_t diff = p[xb] ^ c[xb];
            if (diff != 0) {
                diff_bits += __builtin_popcount(diff);
                int x_base = xb * 8;
                if (x_base < min_x) min_x = x_base;
                int x_end = x_base + 7;
                if (x_end > max_x) max_x = x_end;
                if (y < min_y) min_y = y;
                if (y > max_y) max_y = y;
            }
        }
    }

    zectrix_epd_rect_t rect = {0};
    if (diff_bits > 0) {
        rect.x = (min_x / 8) * 8;  // 对齐到字节边界
        rect.y = min_y;
        rect.width = ((max_x + 8) / 8) * 8 - rect.x;
        rect.height = max_y - min_y + 1;
        ESP_LOGI(TAG, "差异分析：%zu bits 变化 (%.2f%%), 区域 (%d,%d) %dx%d",
                 diff_bits, diff_bits * 100.0f / (ZECTRIX_EPD_PANEL_WIDTH * ZECTRIX_EPD_PANEL_HEIGHT),
                 rect.x, rect.y, rect.width, rect.height);
    }
    return rect;
}

// 墨水屏刷新任务：智能选择全刷或局部刷新
static void epd_refresh_task(void* arg) {
    int partial_count = 0;
    bool first_refresh_done = false;  // 首次必须全刷
    TickType_t last_full_refresh = xTaskGetTickCount();
    const TickType_t PERIODIC_FULL_INTERVAL = pdMS_TO_TICKS(5 * 60 * 1000);  // 5 分钟
    const float FORCE_FULL_RATIO = 0.12f;  // 差异 > 12% 强制全刷
    const int MAX_PARTIAL_BEFORE_FULL = 3;  // 最多连续 3 次局部刷新

    while (1) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        vTaskDelay(pdMS_TO_TICKS(50));  // 防抖：等待 50ms 合并连续更新
        ulTaskNotifyTake(pdTRUE, 0);

        xSemaphoreTake(epd_frame_mutex, portMAX_DELAY);
        memcpy(epd_tx_frame, epd_frame, ZECTRIX_EPD_1BPP_FRAME_BYTES);
        xSemaphoreGive(epd_frame_mutex);

        TickType_t now = xTaskGetTickCount();
        bool force_full = !first_refresh_done || (now - last_full_refresh) >= PERIODIC_FULL_INTERVAL;

        zectrix_epd_rect_t diff = calculate_diff_rect(epd_prev_frame, epd_tx_frame);
        if (diff.width == 0 || diff.height == 0) {
            ESP_LOGI(TAG, "无变化，跳过刷新");
            continue;
        }

        float diff_ratio = (diff.width * diff.height) * 1.0f / (ZECTRIX_EPD_PANEL_WIDTH * ZECTRIX_EPD_PANEL_HEIGHT);
        if (!force_full && diff_ratio < FORCE_FULL_RATIO && partial_count < MAX_PARTIAL_BEFORE_FULL) {
            // 局部刷新
            const int bytes_per_row = (diff.width + 7) / 8;
            uint8_t* partial_buf = (uint8_t*)malloc(bytes_per_row * diff.height);
            if (partial_buf) {
                const int src_bytes_per_row = ZECTRIX_EPD_PANEL_WIDTH / 8;
                for (int y = 0; y < diff.height; y++) {
                    memcpy(partial_buf + y * bytes_per_row,
                           epd_tx_frame + (diff.y + y) * src_bytes_per_row + diff.x / 8,
                           bytes_per_row);
                }
                int64_t t0 = esp_timer_get_time();
                esp_err_t ret = zectrix_epd_refresh_partial_1bpp(epd_handle, &diff, partial_buf,
                                                                  bytes_per_row * diff.height);
                free(partial_buf);
                if (ret == ESP_OK) {
                    partial_count++;
                    ESP_LOGI(TAG, "局部刷新完成 (%d/%d)，耗时 %lld ms", partial_count,
                             MAX_PARTIAL_BEFORE_FULL, (esp_timer_get_time() - t0) / 1000);
                    memcpy(epd_prev_frame, epd_tx_frame, ZECTRIX_EPD_1BPP_FRAME_BYTES);
                    continue;  // 成功则跳过全刷
                } else {
                    ESP_LOGW(TAG, "局部刷新失败: %s，回退全刷", esp_err_to_name(ret));
                    force_full = true;
                }
            } else {
                ESP_LOGW(TAG, "局部缓冲区分配失败，回退全刷");
                force_full = true;
            }
        } else {
            force_full = true;
        }

        if (force_full) {
            int64_t t0 = esp_timer_get_time();
            esp_err_t ret = zectrix_epd_refresh_full_1bpp(epd_handle, epd_tx_frame,
                                                          ZECTRIX_EPD_1BPP_FRAME_BYTES);
            if (ret == ESP_OK) {
                partial_count = 0;
                first_refresh_done = true;
                last_full_refresh = now;
                ESP_LOGI(TAG, "全屏刷新完成，耗时 %lld ms", (esp_timer_get_time() - t0) / 1000);
            } else {
                ESP_LOGE(TAG, "全屏刷新失败: %s", esp_err_to_name(ret));
            }
        }

        memcpy(epd_prev_frame, epd_tx_frame, ZECTRIX_EPD_1BPP_FRAME_BYTES);
    }
}

// UI 更新消息类型
typedef enum {
    UI_UPDATE_SPLASH,
    UI_UPDATE_WIFI_STATUS,
    UI_UPDATE_CONVERSATION,
    UI_UPDATE_RECORDING,
    UI_UPDATE_AI_RESPONSE  // 新增：AI 流式回复
} ui_update_type_t;

// UI 更新队列消息
typedef struct {
    ui_update_type_t type;
    union {
        struct {
            char status[32];
            char ssid[32];
            char ip[32];
        } wifi_status;
        struct {
            uint32_t duration_ms;
        } recording;
        struct {
            char text[256];  // AI 回复文本片段
            bool is_done;    // 是否为最后一块
        } ai_response;
    } data;
} ui_update_msg_t;

static QueueHandle_t ui_update_queue = NULL;

/**
 * @brief UI 刷新任务（独立任务，拥有足够的栈空间）
 */
static void ui_refresh_task(void* arg) {
    ui_update_msg_t msg;
    
    ESP_LOGI(TAG, "UI 刷新任务启动");
    
    while (1) {
        // 等待 UI 更新消息
        if (xQueueReceive(ui_update_queue, &msg, portMAX_DELAY) == pdTRUE) {
            if (!lvgl_ui.screen) {
                ESP_LOGW(TAG, "LVGL UI 未初始化，跳过更新");
                continue;
            }
            
            ESP_LOGI(TAG, "UI 任务：处理更新请求，类型 %d", msg.type);
            
            // LVGL 操作需要加锁
            lvgl_port_lock(0);
            
            switch (msg.type) {
                case UI_UPDATE_SPLASH:
                    lvgl_assistant_ui_show_splash(&lvgl_ui);
                    break;
                    
                case UI_UPDATE_WIFI_STATUS:
                    lvgl_assistant_ui_show_wifi_status(&lvgl_ui, 
                                                  msg.data.wifi_status.status,
                                                  msg.data.wifi_status.ssid,
                                                  msg.data.wifi_status.ip[0] ? msg.data.wifi_status.ip : NULL);
                    break;
                    
                case UI_UPDATE_AI_RESPONSE:
                    // TODO: 实现 AI 回复显示（追加文本到界面）
                    ESP_LOGI(TAG, "AI 回复: %s (done=%d)", msg.data.ai_response.text, msg.data.ai_response.is_done);
                    break;
                    
                case UI_UPDATE_RECORDING:
                    // TODO: 实现录音状态显示
                    break;
                    
                default:
                    ESP_LOGW(TAG, "未知的 UI 更新类型: %d", msg.type);
                    break;
            }
            
            lvgl_port_unlock();
            
            ESP_LOGI(TAG, "UI 任务：更新完成");
        }
    }
}

/**
 * @brief 发送 UI 更新请求（非阻塞）
 */
static void request_ui_update(const ui_update_msg_t* msg) {
    if (ui_update_queue) {
        if (xQueueSend(ui_update_queue, msg, 0) != pdTRUE) {
            ESP_LOGW(TAG, "UI 更新队列已满，丢弃更新请求");
        }
    }
}

/**
 * @brief 百炼 SSE 事件回调（在 HTTP 客户端线程中调用）
 */
static void bailian_sse_callback(const char* content, bool is_done, void* user_data) {
    ui_update_msg_t msg = {
        .type = UI_UPDATE_AI_RESPONSE
    };
    
    if (content) {
        snprintf(msg.data.ai_response.text, sizeof(msg.data.ai_response.text), "%s", content);
    } else {
        msg.data.ai_response.text[0] = '\0';
    }
    msg.data.ai_response.is_done = is_done;
    
    request_ui_update(&msg);
}

/**
 * @brief 百炼请求任务（独立任务，避免阻塞主循环）
 */
static void bailian_request_task(void* param) {
    ESP_LOGI(TAG, "开始发送请求到百炼...");
    esp_err_t ret = bailian_client_send_text("你好", bailian_sse_callback, NULL);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "百炼请求失败: %s", esp_err_to_name(ret));
    }
    vTaskDelete(NULL);
}

/**
 * @brief Wi-Fi 状态变化回调（占位实现）
 *
 * TODO: 后续在这里触发 ws_client_connect()，
 * 把"联网成功"和"开始连桥接服务"串联起来
 */
static void on_wifi_state_changed(wifi_state_t state, void *event_data) {
    switch (state) {
        case WIFI_STATE_DISCONNECTED:
            ESP_LOGW(TAG, "Wi-Fi 已断开");
            break;
        case WIFI_STATE_CONNECTING: {
            ESP_LOGI(TAG, "Wi-Fi 连接中...");
            // 发送 UI 更新请求
            ui_update_msg_t msg = {
                .type = UI_UPDATE_WIFI_STATUS
            };
            snprintf(msg.data.wifi_status.status, sizeof(msg.data.wifi_status.status), "Connecting...");
            snprintf(msg.data.wifi_status.ssid, sizeof(msg.data.wifi_status.ssid), CONFIG_APP_WIFI_SSID);
            msg.data.wifi_status.ip[0] = '\0';
            request_ui_update(&msg);
            break;
        }
        case WIFI_STATE_CONNECTED:
            ESP_LOGI(TAG, "Wi-Fi 已连接（等待获取 IP）");
            break;
        case WIFI_STATE_GOT_IP: {
            // 获取并打印 IP 地址
            esp_netif_ip_info_t ip_info;
            esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
            if (netif && esp_netif_get_ip_info(netif, &ip_info) == ESP_OK) {
                ESP_LOGI(TAG, "========================================");
                ESP_LOGI(TAG, "Wi-Fi 已获取 IP:");
                ESP_LOGI(TAG, "  IP:      " IPSTR, IP2STR(&ip_info.ip));
                ESP_LOGI(TAG, "  Netmask: " IPSTR, IP2STR(&ip_info.netmask));
                ESP_LOGI(TAG, "  Gateway: " IPSTR, IP2STR(&ip_info.gw));
                ESP_LOGI(TAG, "========================================");
                ESP_LOGI(TAG, "准备连接桥接服务: %s", CONFIG_WS_SERVER_URI);
                
                // 发送 UI 更新请求
                ui_update_msg_t msg = {
                    .type = UI_UPDATE_WIFI_STATUS
                };
                snprintf(msg.data.wifi_status.status, sizeof(msg.data.wifi_status.status), "Connected");
                snprintf(msg.data.wifi_status.ssid, sizeof(msg.data.wifi_status.ssid), CONFIG_APP_WIFI_SSID);
                snprintf(msg.data.wifi_status.ip, sizeof(msg.data.wifi_status.ip), IPSTR, IP2STR(&ip_info.ip));
                request_ui_update(&msg);
            } else {
                ESP_LOGE(TAG, "无法获取 IP 信息");
            }
            // TODO: ws_client_connect();
            break;
        }
        case WIFI_STATE_RECONNECTING:
            ESP_LOGW(TAG, "Wi-Fi 重连中...");
            break;
        default:
            break;
    }
}

extern "C" void app_main(void) {
    ESP_LOGI(TAG, "=== ZECTRIX OpenCode 语音助手固件启动 ===");

    // 1. 初始化 NVS（Wi-Fi 凭据、设备 Token 等都存在这里）
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS 分区需要擦除重建");
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    ESP_LOGI(TAG, "NVS 初始化成功");
    
    // 2. 初始化硬件板（GPIO、电源等）
    ESP_LOGI(TAG, "开始初始化硬件板...");
    ZectrixBoard board;
    ret = board.Init();
    ESP_LOGI(TAG, "硬件板 Init() 返回: %s (%d)", esp_err_to_name(ret), ret);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "硬件板初始化失败: %s", esp_err_to_name(ret));
        ESP_LOGE(TAG, "跳过硬件板，继续执行...");
        // 暂时不退出，继续执行
        // return;
    } else {
        ESP_LOGI(TAG, "硬件板初始化成功");
    }
    
    // 3. 初始化墨水屏
    ESP_LOGI(TAG, "开始初始化墨水屏...");
    zectrix_epd_config_t epd_config = {};
    zectrix_epd_get_default_config(&epd_config);
    ret = zectrix_epd_new(&epd_config, &epd_handle);
    ESP_LOGI(TAG, "墨水屏 Init() 返回: %s (%d)", esp_err_to_name(ret), ret);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "墨水屏初始化失败: %s", esp_err_to_name(ret));
        ESP_LOGE(TAG, "跳过墨水屏，继续执行...");
        // 暂时不退出，继续执行
        // return;
    } else {
        ESP_LOGI(TAG, "墨水屏初始化成功");
        
        // 上电墨水屏并初始化控制器
        ESP_LOGI(TAG, "启动墨水屏电源...");
        ret = zectrix_epd_power_on(epd_handle);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "墨水屏上电失败: %s", esp_err_to_name(ret));
        } else {
            ESP_LOGI(TAG, "墨水屏上电成功，控制器已就绪");
        }
        
        // 4. 初始化 LVGL
        ESP_LOGI(TAG, "开始初始化 LVGL...");
        
        lv_init();
        
        const lvgl_port_cfg_t lvgl_cfg = ESP_LVGL_PORT_INIT_CONFIG();
        ESP_ERROR_CHECK(lvgl_port_init(&lvgl_cfg));
        
        lvgl_port_lock(0);
        
        // 创建 LVGL 显示对象（不使用 esp_lcd，而是自定义刷新回调）
        lv_disp_t* disp = lv_display_create(400, 300);
        
        // 分配显示缓冲区：LVGL 渲染缓冲（RGB565，100 行）+ 三份 1bpp 墨水屏帧
        const size_t lvgl_buf_bytes = 400 * 100 * sizeof(uint16_t);
        uint8_t *buf1 = (uint8_t*)heap_caps_malloc(lvgl_buf_bytes, MALLOC_CAP_SPIRAM);
        epd_frame = (uint8_t*)heap_caps_malloc(ZECTRIX_EPD_1BPP_FRAME_BYTES, MALLOC_CAP_SPIRAM);
        epd_tx_frame = (uint8_t*)heap_caps_malloc(ZECTRIX_EPD_1BPP_FRAME_BYTES, MALLOC_CAP_SPIRAM);
        epd_prev_frame = (uint8_t*)heap_caps_malloc(ZECTRIX_EPD_1BPP_FRAME_BYTES, MALLOC_CAP_SPIRAM);
        epd_frame_mutex = xSemaphoreCreateMutex();
        if (buf1 == NULL || epd_frame == NULL || epd_tx_frame == NULL || epd_prev_frame == NULL || epd_frame_mutex == NULL) {
            ESP_LOGE(TAG, "显示缓冲区分配失败");
            lvgl_port_unlock();
        } else {
            memset(epd_frame, 0xFF, ZECTRIX_EPD_1BPP_FRAME_BYTES);
            memset(epd_prev_frame, 0xFF, ZECTRIX_EPD_1BPP_FRAME_BYTES);
            
            // 先创建刷新任务，确保在 LVGL 开始渲染前就绪
            xTaskCreatePinnedToCore(epd_refresh_task, "epd_refresh", 4096, NULL, 3,
                                    &epd_refresh_task_handle, 1);
            vTaskDelay(pdMS_TO_TICKS(100));  // 等待任务启动
            ESP_LOGI(TAG, "墨水屏刷新任务已创建");
            
            lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
            lv_display_set_buffers(disp, buf1, NULL, lvgl_buf_bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
            
            // 设置刷新回调函数
            lv_display_set_flush_cb(disp, epd_flush_callback);
            
            lvgl_port_unlock();
            
            ESP_LOGI(TAG, "LVGL 显示设备创建成功");
            
            // 5. 初始化 LVGL UI
            ret = lvgl_assistant_ui_init(&lvgl_ui);
            if (ret != ESP_OK) {
                ESP_LOGE(TAG, "LVGL UI 初始化失败: %s", esp_err_to_name(ret));
            } else {
                ESP_LOGI(TAG, "LVGL UI 初始化成功");
                
                // 6. 创建 UI 更新队列和任务
                ui_update_queue = xQueueCreate(5, sizeof(ui_update_msg_t));
                if (ui_update_queue == NULL) {
                    ESP_LOGE(TAG, "UI 更新队列创建失败");
                } else {
                    ESP_LOGI(TAG, "UI 更新队列创建成功");
                    
                    // 创建 UI 刷新任务（栈大小 8KB，优先级 5）
                    BaseType_t task_ret = xTaskCreate(
                        ui_refresh_task,
                        "ui_refresh",
                        8192,  // 栈大小 8KB
                        NULL,
                        5,     // 优先级
                        NULL
                    );
                    
                    if (task_ret != pdPASS) {
                        ESP_LOGE(TAG, "UI 刷新任务创建失败");
                    } else {
                        ESP_LOGI(TAG, "UI 刷新任务创建成功");
                        
                        // 7. 显示启动画面
                        ESP_LOGI(TAG, "显示启动画面...");
                        ui_update_msg_t splash_msg = {
                            .type = UI_UPDATE_SPLASH
                        };
                        request_ui_update(&splash_msg);
                        vTaskDelay(pdMS_TO_TICKS(2000));  // 显示 2 秒
                    }
                }
            }
        }
    }

    // 8. 初始化 Wi-Fi 管理器
    ESP_LOGI(TAG, "开始初始化 Wi-Fi 管理器...");
    ESP_ERROR_CHECK(wifi_manager_init());
    ESP_ERROR_CHECK(wifi_manager_register_callback(on_wifi_state_changed));

    // 9. 连接 Wi-Fi（开发阶段凭据来自 sdkconfig.defaults.local）
    if (CONFIG_APP_WIFI_SSID[0] == '\0') {
        ESP_LOGW(TAG, "未配置 CONFIG_APP_WIFI_SSID，跳过自动连接");
    } else {
        ESP_LOGI(TAG, "尝试连接 Wi-Fi: %s", CONFIG_APP_WIFI_SSID);
        ret = wifi_manager_connect(CONFIG_APP_WIFI_SSID, CONFIG_APP_WIFI_PASSWORD);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "Wi-Fi 连接命令发送失败: %s", esp_err_to_name(ret));
        }
    }
    
    // 可选：连接成功后保存到 NVS，下次启动自动连接
    // wifi_manager_save_credentials(ssid, password);

    // 10. 初始化百炼客户端
    ESP_LOGI(TAG, "初始化百炼客户端...");
    ESP_ERROR_CHECK(bailian_client_init());

    // 11. 主循环：监听 BOOT 按钮并处理百炼请求
    ESP_LOGI(TAG, "进入主循环，等待 BOOT 按钮点击...");
    while (1) {
        ZectrixButtonEvent btn_evt;
        if (board.WaitButton(&btn_evt, pdMS_TO_TICKS(1000)) == ESP_OK) {
            if (btn_evt.button == ZectrixButton::kOk && 
                btn_evt.action == ZectrixButtonAction::kClick) {
                ESP_LOGI(TAG, "BOOT 按钮点击，发送测试消息到百炼");
                xTaskCreate(bailian_request_task, "bailian_req", 8192, NULL, 5, NULL);
            }
        }
    }
}
