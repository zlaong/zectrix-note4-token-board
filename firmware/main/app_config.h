/**
 * @file app_config.h
 * @brief 全局配置与常量定义
 */

#ifndef APP_CONFIG_H
#define APP_CONFIG_H

// 本地私有配置（真实服务地址/token 等）放在 app_config.local.h，该文件不入库。
#if defined(__has_include)
#if __has_include("app_config.local.h")
#include "app_config.local.h"
#endif
#endif

/* ==================== 设备数据出口 ==================== */

/** NOTE4 数据出口（server/service.py）。可复制 app_config.local.h.example 为 app_config.local.h 填写。 */
#ifndef ZX_SERVER_URL
#define ZX_SERVER_URL           "http://192.0.2.10:8787"
#endif

/** 读令牌：只够拉快照，泄了也改不了数据 */
#ifndef ZX_READ_TOKEN
#define ZX_READ_TOKEN           "replace-with-your-read-token"
#endif

/** 默认同步周期（分钟），设置页可改 */
#define ZX_DEFAULT_SYNC_MIN     10

/* ==================== 网络配置 ==================== */

/** WebSocket 服务端地址（旧语音助手实验项，当前固件不使用） */
#define CONFIG_WS_SERVER_URI    "ws://192.0.2.10:3000"

/** 设备鉴权 Token（生产环境应从 NVS 读取，不要硬编码）*/
#define CONFIG_DEVICE_TOKEN     "your-secret-token-here"

/** 设备唯一标识（使用 MAC 地址生成）*/
#define CONFIG_DEVICE_ID_PREFIX "note4"

/* ==================== Wi-Fi 配置 ==================== */

/** Wi-Fi 重连间隔（毫秒）*/
#define CONFIG_WIFI_RECONNECT_INTERVAL_MS  5000

/** Wi-Fi 最大重试次数（0 表示无限重试）*/
#define CONFIG_WIFI_MAX_RETRY              0

/* ==================== 音频配置 ==================== */

/** I2S 端口号 */
#define CONFIG_I2S_NUM              I2S_NUM_0

/** 采样率（Hz）- 火山 ASR 要求 16kHz */
#define CONFIG_AUDIO_SAMPLE_RATE    16000

/** 位深度（bit）*/
#define CONFIG_AUDIO_BITS_PER_SAMPLE 16

/** 声道数（1=单声道，火山 ASR 要求单声道）*/
#define CONFIG_AUDIO_CHANNELS       1

/** DMA 缓冲区数量 */
#define CONFIG_I2S_DMA_BUF_COUNT    4

/** 每个 DMA 缓冲区大小（采样点数）*/
#define CONFIG_I2S_DMA_BUF_LEN      1024

/** 音频数据包大小（字节）- 发送到服务端的块大小 */
#define CONFIG_AUDIO_CHUNK_SIZE     2048

/* ==================== 按键配置 ==================== */

/** 长按阈值（毫秒）*/
#define CONFIG_BUTTON_LONG_PRESS_MS  500

/** 双击间隔（毫秒）*/
#define CONFIG_BUTTON_DOUBLE_CLICK_MS 500

/** 按键扫描间隔（毫秒）*/
#define CONFIG_BUTTON_SCAN_INTERVAL_MS 20

/* ==================== 显示配置 ==================== */

/** 状态栏高度（像素）*/
#define CONFIG_DISPLAY_STATUS_BAR_HEIGHT  30

/** 日志区域行数 */
#define CONFIG_DISPLAY_LOG_LINES          3

/** 快速刷新阈值（连续快刷几次后做一次全屏清屏）*/
#define CONFIG_DISPLAY_FAST_REFRESH_THRESHOLD 5

/* ==================== WebSocket 配置 ==================== */

/** WebSocket 心跳间隔（秒）*/
#define CONFIG_WS_PING_INTERVAL_SEC  30

/** WebSocket 重连间隔（毫秒）*/
#define CONFIG_WS_RECONNECT_INTERVAL_MS 5000

/** WebSocket 接收缓冲区大小（字节）*/
#define CONFIG_WS_RX_BUFFER_SIZE    4096

/* ==================== 调试配置 ==================== */

/** 启用详细日志（开发阶段打开，生产关闭）*/
#define CONFIG_ENABLE_VERBOSE_LOG   1

/** 模拟转写文本（用于测试，无需真实录音）*/
#define CONFIG_MOCK_TRANSCRIPT      0

#endif // APP_CONFIG_H
