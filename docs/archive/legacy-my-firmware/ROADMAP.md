# ZECTRIX Note 4 个人定制固件开发路线图

基于 `zectrix-note4-epd-demo` 构建的个人定制固件，目标是打造一个可扩展的个人信息中心和 AI 编程助手。

---

## 第一阶段：OpenCode 语音助手（最小可行版本）

### 目标功能
- 长按 BOOT 键录音
- 音频通过 WebSocket 上传到桌面服务
- 桌面服务调用 ASR（火山引擎）+ OpenCode
- 结果回传并在墨水屏显示

### 需要新增的模块

#### 1. Wi-Fi 配网与连接管理
**现状**：epd-demo 没有网络功能  
**要做的**：
- 引入 ESP-IDF 的 `esp_wifi` 组件
- 实现 Captive Portal 配网（首次启动创建 AP，手机连接后配置 Wi-Fi）
- Wi-Fi 连接状态机（连接、重连、断线处理）
- NVS 存储 Wi-Fi 凭据

**参考代码**（ESP-IDF examples）：
- `examples/wifi/getting_started/station`
- `examples/provisioning/wifi_prov_mgr`

**关键 API**：
```c
esp_wifi_init()
esp_wifi_set_mode(WIFI_MODE_STA)
esp_wifi_connect()
esp_event_handler_register(WIFI_EVENT, ...)
```

**坑点**：
- ESP32-S3 的 Wi-Fi 和 BLE 共享一个射频，同时用会有冲突
- NVS 分区要在 `partitions.csv` 里预留（默认就有，检查大小够不够）

---

#### 2. WebSocket 客户端
**现状**：epd-demo 没有 WebSocket  
**要做的**：
- 连接到桌面服务的 WebSocket 端点（例如 `ws://192.168.1.100:3000`）
- 实现心跳保活（定时发 ping 帧）
- 断线自动重连
- 二进制数据发送（音频流）和文本接收（转写结果、状态更新）

**ESP-IDF 组件**：
- `esp_websocket_client`（官方组件，文档：https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-reference/protocols/esp_websocket_client.html）

**关键 API**：
```c
esp_websocket_client_init(&config)
esp_websocket_client_start(client)
esp_websocket_client_send_bin(client, data, len, portMAX_DELAY)
esp_websocket_register_events(client, WEBSOCKET_EVENT_DATA, ...)
```

**协议设计**（建议 JSON 格式）：
```javascript
// 设备 -> 桌面
{ "type": "hello", "device_id": "note4_80456b36c274" }
{ "type": "ptt_start", "timestamp": 1728451200 }
{ "type": "audio_chunk", "data": "<base64>" }  // 或直接二进制帧
{ "type": "ptt_stop", "duration_ms": 3500 }

// 桌面 -> 设备
{ "type": "transcript_partial", "text": "帮我写一个..." }
{ "type": "transcript_final", "text": "帮我写一个排序算法" }
{ "type": "assistant_response", "text": "好的，这是快速排序的实现..." }
{ "type": "status", "phase": "thinking", "message": "AI 正在思考..." }
```

**坑点**：
- WebSocket 握手需要 HTTP Upgrade，确保桌面端正确处理
- ESP32-S3 内存有限（PSRAM 8MB 但速度慢），音频缓冲区不要开太大
- 二进制数据发送时注意字节序（小端）

---

#### 3. 音频采集（I2S + ES8311）
**现状**：epd-demo 有 ES8311 音频编解码器驱动，但只做了初始化，没有实际录音  
**要做的**：
- 配置 I2S 为录音模式（从 ES8311 读取 PCM 数据）
- 采样率 16kHz，16-bit，单声道（火山 ASR 标准格式）
- 实现环形缓冲区，边录边发（降低延迟）
- 按键触发录音开始/结束

**关键代码参考**（vibecoding-plus 的 `lan_mic_app.cc`）：
```c
// I2S 配置（录音模式）
i2s_config_t i2s_config = {
    .mode = I2S_MODE_MASTER | I2S_MODE_RX,
    .sample_rate = 16000,
    .bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT,
    .channel_format = I2S_CHANNEL_FMT_ONLY_LEFT,
    .communication_format = I2S_COMM_FORMAT_STAND_I2S,
    .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
    .dma_buf_count = 4,
    .dma_buf_len = 1024,
};

i2s_driver_install(I2S_NUM_0, &i2s_config, 0, NULL);
i2s_set_pin(I2S_NUM_0, &pin_config);

// 录音循环
size_t bytes_read;
uint8_t buffer[2048];
while (recording) {
    i2s_read(I2S_NUM_0, buffer, sizeof(buffer), &bytes_read, portMAX_DELAY);
    // 发送到 WebSocket
    ws_send_audio_chunk(buffer, bytes_read);
}
```

**ES8311 寄存器配置**：
- epd-demo 里已经有 `es8311.c`，检查是否配置了 ADC 通道
- 确认麦克风增益设置合理（寄存器 `ES8311_ADC_REG17`）

**坑点**：
- I2S DMA 缓冲区大小影响延迟和 CPU 占用，建议 `dma_buf_count=4, dma_buf_len=1024`
- ES8311 的时钟源要和 I2S 同步，检查 `MCLK` 配置
- 录音时如果同时刷新墨水屏（SPI 占用），可能导致 I2S DMA underrun，注意任务优先级

---

#### 4. 按键状态机（长按检测）
**现状**：epd-demo 有按键驱动（`components/zectrix_board/buttons.c`），但只有简单的按下/释放事件  
**要做的**：
- 实现长按检测（例如 BOOT 键按住超过 500ms 触发录音）
- 双击检测（未来可能用到）
- 防抖处理

**建议实现**：
```c
typedef enum {
    BTN_EVENT_NONE,
    BTN_EVENT_SHORT_PRESS,   // 按下后 < 500ms 释放
    BTN_EVENT_LONG_PRESS,    // 按住 > 500ms
    BTN_EVENT_DOUBLE_CLICK,  // 500ms 内连续两次短按
} button_event_t;

// 在 FreeRTOS 任务里轮询
button_event_t detect_button_event(gpio_num_t pin) {
    static uint32_t press_start_ms = 0;
    static uint32_t last_release_ms = 0;
    static bool is_pressed = false;
    
    bool current = !gpio_get_level(pin);  // 假设低电平有效
    uint32_t now_ms = xTaskGetTickCount() * portTICK_PERIOD_MS;
    
    if (current && !is_pressed) {
        // 按下
        press_start_ms = now_ms;
        is_pressed = true;
    } else if (!current && is_pressed) {
        // 释放
        uint32_t duration = now_ms - press_start_ms;
        is_pressed = false;
        
        if (duration > 500) {
            return BTN_EVENT_LONG_PRESS;
        } else {
            // 检测双击
            if ((now_ms - last_release_ms) < 500) {
                last_release_ms = 0;  // 重置
                return BTN_EVENT_DOUBLE_CLICK;
            }
            last_release_ms = now_ms;
            return BTN_EVENT_SHORT_PRESS;
        }
    } else if (is_pressed && (now_ms - press_start_ms) > 500) {
        // 仍在按住，已经超过长按阈值（只触发一次）
        static bool long_press_fired = false;
        if (!long_press_fired) {
            long_press_fired = true;
            return BTN_EVENT_LONG_PRESS;
        }
    }
    
    return BTN_EVENT_NONE;
}
```

---

#### 5. 墨水屏显示状态投影
**现状**：epd-demo 有完整的墨水屏 API（`zectrix_epd` 组件）和 Canvas 绘图工具  
**要做的**：
- 设计信息布局（状态行 + 对话内容 + 日志）
- 实时更新显示（接收到桌面推送的状态后刷新屏幕）
- 优化刷新策略（局部刷新 vs 全屏刷新）

**布局建议**（400x300 像素）：
```
┌────────────────────────────────────┐
│ [状态] Listening...        [电量]  │  ← 顶部状态栏
├────────────────────────────────────┤
│ User: 帮我写一个快速排序            │  ← 用户输入
│                                    │
│ AI: 好的，这是一个标准的快速排序    │  ← AI 回复（滚动显示）
│ 实现...                            │
│                                    │
├────────────────────────────────────┤
│ [12:34] OpenCode session started   │  ← 底部日志（3 行）
│ [12:35] Transcription: 0.8s        │
│ [12:35] AI response received       │
└────────────────────────────────────┘
```

**刷新策略**：
- 状态变化频繁（"Listening" → "Transcribing" → "Thinking"）→ 使用 **A2 模式（快速但有残影）**
- 对话内容更新 → 使用 **GC16 模式（慢但清晰）**
- 每 5 次快速刷新后做一次全屏清屏，避免残影累积

**API 调用**（参考 epd-demo 的 `docs/EPD_API.md`）：
```c
// 更新状态栏
zectrix_epd_draw_text(canvas, 10, 10, "Listening...", font);
zectrix_epd_partial_refresh(0, 0, 400, 30);  // 只刷新顶部

// 更新对话内容
zectrix_epd_fill_rect(canvas, 0, 30, 400, 240, EPD_COLOR_WHITE);  // 清空对话区
zectrix_epd_draw_text_wrapped(canvas, 10, 40, ai_response, font, 380);
zectrix_epd_full_refresh();  // 全屏刷新
```

---

#### 6. 桥接服务（Node.js / Python）- **运行在远程开发机上**
**现状**：无，需要从零写  
**部署位置**：**远程开发机**（和 OpenCode、MQTT 在同一台机器）  
**要做的**：
- WebSocket 服务端（监听设备连接，接收音频数据）
- 调用火山引擎 ASR API（你之前 chat_ui 项目有经验，直接复用代码）
- 调用 OpenCode HTTP API（`opencode serve --port 4096`）
- 调用 MQTT 订阅拓竹打印机状态
- 把 OpenCode 的结果和打印机状态通过 WebSocket 推回设备

**网络架构**（Tailscale 虚拟局域网）：
- **初期方案**：本地 Mac 开启 Tailscale Subnet Router，ESP32 用局域网 IP 通信
  ```bash
  # 本地 Mac 执行
  sudo tailscale up --advertise-routes=192.168.x.0/24
  ```
- **长期方案**：ESP32 运行 MicroLink Tailscale 客户端，直接成为 tailnet 成员

详见：`NETWORK_DECISION.md`

**技术选型**：
- **Node.js**（推荐）：`ws` 包做 WebSocket，`axios` 或 `fetch` 调 HTTP
- **Python**：`websockets` 库，`aiohttp` 调 HTTP

**架构伪代码**（Node.js）：
```javascript
const WebSocket = require('ws');
const { spawn } = require('child_process');
const fetch = require('node-fetch');
const mqtt = require('mqtt');

// 1. 启动 OpenCode HTTP 服务（后台常驻）
const opencode = spawn('opencode', ['serve', '--port', '4096']);

// 2. 连接拓竹打印机 MQTT
const mqttClient = mqtt.connect('mqtt://localhost:1883');
mqttClient.subscribe('device/01S12345678/report');
let printerStatus = {};
mqttClient.on('message', (topic, message) => {
    printerStatus = JSON.parse(message.toString());
});

// 3. WebSocket 服务端（监听 0.0.0.0:3000，通过 Tailscale 可访问）
const wss = new WebSocket.Server({ host: '0.0.0.0', port: 3000 });

wss.on('connection', (ws) => {
    console.log('设备已连接');
    
    let audioBuffer = Buffer.alloc(0);
    let sessionId = null;
    
    ws.on('message', async (data) => {
        const msg = JSON.parse(data);
        
        if (msg.type === 'hello') {
            // 简单鉴权（生产环境应该用 HMAC-SHA256）
            if (msg.token !== process.env.DEVICE_TOKEN) {
                ws.close(4001, 'Unauthorized');
                return;
            }
            console.log(`设备 ID: ${msg.device_id}`);
            ws.send(JSON.stringify({ type: 'hello_ack' }));
        }
        
        if (msg.type === 'ptt_start') {
            audioBuffer = Buffer.alloc(0);
            ws.send(JSON.stringify({ type: 'status', message: 'Recording...' }));
        }
        
        if (msg.type === 'audio_chunk') {
            audioBuffer = Buffer.concat([audioBuffer, Buffer.from(msg.data, 'base64')]);
        }
        
        if (msg.type === 'ptt_stop') {
            // 4. 调用火山 ASR
            ws.send(JSON.stringify({ type: 'status', message: 'Transcribing...' }));
            const transcript = await callVolcASR(audioBuffer);
            ws.send(JSON.stringify({ type: 'transcript_final', text: transcript }));
            
            // 5. 调用 OpenCode
            ws.send(JSON.stringify({ type: 'status', message: 'Thinking...' }));
            
            if (!sessionId) {
                const res = await fetch('http://localhost:4096/session', { method: 'POST' });
                sessionId = (await res.json()).id;
            }
            
            await fetch(`http://localhost:4096/session/${sessionId}/prompt_async`, {
                method: 'POST',
                headers: { 'Content-Type': 'application/json' },
                body: JSON.stringify({ prompt: transcript })
            });
            
            // 6. 订阅 SSE 事件流
            const eventSource = new EventSource(`http://localhost:4096/event?session_id=${sessionId}`);
            eventSource.addEventListener('message.part.updated', (e) => {
                const data = JSON.parse(e.data);
                ws.send(JSON.stringify({ 
                    type: 'assistant_response', 
                    text: data.text 
                }));
            });
            
            eventSource.addEventListener('turn.completed', () => {
                ws.send(JSON.stringify({ type: 'status', message: 'Done' }));
                eventSource.close();
            });
        }
        
        if (msg.type === 'get_printer_status') {
            // 推送拓竹打印机状态
            ws.send(JSON.stringify({ 
                type: 'printer_status', 
                progress: printerStatus.mc_percent || 0,
                nozzle_temp: printerStatus.nozzle_temper || 0
            }));
        }
    });
});

async function callVolcASR(audioBuffer) {
    // 你之前 chat_ui 项目的火山 ASR 代码在这里
    // 返回识别出的文本
}
```

**部署方式**：
```bash
# 在远程开发机上
cd ~/zectrix-bridge-service
npm install ws node-fetch mqtt eventsource

# 使用 systemd 或 pm2 让服务常驻
pm2 start bridge.js --name zectrix-bridge
pm2 save
pm2 startup
```

**坑点**：
- OpenCode 的 SSE 端点可能要求特定的 `Accept` 头，参考官方 SDK 实现
- 火山 ASR 对音频格式有严格要求（PCM16，16kHz，单声道），设备端发送前确认格式正确
- WebSocket 心跳机制：30 秒没收到消息就关闭连接，避免僵尸连接
- 鉴权：初期可以用简单的共享 token（`process.env.DEVICE_TOKEN`），生产环境建议 HMAC-SHA256 + 时间戳防重放

---

### 开发顺序建议

**第一周：网络基础**
1. 在 epd-demo 基础上添加 Wi-Fi 连接（先硬编码 SSID/密码，能连上就行）
2. 实现 WebSocket 客户端，连接到本地测试服务端（用 Node.js 写个简单的 echo server）
3. 测试心跳和重连逻辑

**第二周：音频采集**
4. 配置 I2S + ES8311 录音，能采集到 PCM 数据
5. 长按 BOOT 键触发录音，数据通过 WebSocket 发送到桌面
6. 桌面端收到音频后保存为 `.wav` 文件，用 `ffplay` 播放验证音质

**第三周：ASR 对接**
7. 桌面端调用火山 ASR，把识别结果打印到终端
8. 把识别结果通过 WebSocket 发回设备
9. 设备接收到文本后显示在墨水屏上

**第四周：OpenCode 集成**
10. 桌面端启动 `opencode serve`，实现 HTTP API 调用
11. SSE 事件流解析，实时推送 AI 回复到设备
12. 优化墨水屏显示逻辑（状态切换、对话历史滚动）

---

## 第二阶段：拓竹打印机状态监控

### 需求分析
拓竹（Bambu Lab）打印机提供 MQTT 接口，可以实时获取打印进度、温度、剩余时间等信息。

### 技术要点
- **MQTT 客户端**：ESP-IDF 的 `esp_mqtt` 组件
- **JSON 解析**：`cJSON` 库（ESP-IDF 自带）
- **数据订阅**：`device/{serial}/report`（打印机状态主题）

### 实现思路
```c
esp_mqtt_client_handle_t client = esp_mqtt_client_init(&mqtt_cfg);
esp_mqtt_client_subscribe(client, "device/01S12345678/report", 0);

// 回调函数
void mqtt_event_handler(esp_mqtt_event_handle_t event) {
    if (event->event_id == MQTT_EVENT_DATA) {
        cJSON *json = cJSON_Parse(event->data);
        int progress = cJSON_GetObjectItem(json, "mc_percent")->valueint;
        int nozzle_temp = cJSON_GetObjectItem(json, "nozzle_temper")->valueint;
        
        // 更新墨水屏显示
        update_printer_status_display(progress, nozzle_temp);
        cJSON_Delete(json);
    }
}
```

---

## 第三阶段：可扩展架构

### 目标
支持多种"模式"切换，每个模式是一个独立的功能模块（OpenCode 助手、拓竹监控、天气看板、待办提醒等）。

### 架构设计
- **模式管理器**：`app_mode_manager.c`
- **每个模式一个组件**：`components/mode_opencode`、`components/mode_bambu`、`components/mode_weather`
- **按键切换**：短按上/下键切换模式，长按 BOOT 执行当前模式的主动作

### 组件接口规范
```c
typedef struct {
    const char *name;
    void (*init)(void);
    void (*deinit)(void);
    void (*on_button)(button_event_t event);
    void (*on_network_data)(const char *data, size_t len);
    void (*update_display)(zectrix_canvas_t *canvas);
} app_mode_t;

// 注册模式
void mode_manager_register(const app_mode_t *mode);
void mode_manager_switch_to(const char *mode_name);
```

---

## 资源与参考

### ESP-IDF 文档
- Wi-Fi: https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-guides/wifi.html
- WebSocket: https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-reference/protocols/esp_websocket_client.html
- I2S: https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-reference/peripherals/i2s.html
- MQTT: https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-reference/protocols/mqtt.html

### 硬件参考
- ZECTRIX Wiki: http://wiki.zectrix.com/
- EPD API: `zectrix-note4-epd-demo/docs/EPD_API.md`
- ES8311 数据手册: https://www.everest-semi.com/pdf/ES8311%20PB.pdf

### 对比参考项目
- vibecoding-plus: https://github.com/MaydayV/vibecoding-plus
- TRMNL Firmware: https://github.com/LitoMore/trmnl-firmware/tree/zectrix

---

## 当前状态
- [x] 硬件验证（设备连接、固件备份、官方固件刷写测试）
- [x] 项目结构搭建（`zectrix-note4-project/` 目录，包含备份、工具、文档）
- [x] epd-demo 克隆（完整驱动参考代码）
- [x] vibecoding-plus 克隆（业务逻辑参考）
- [ ] **第一阶段开发中** ← 你在这里

---

**最后更新**：2026-10-09  
**设备**：ZECTRIX Note 4 (MAC: AA:BB:CC:DD:EE:FF)  
**当前固件**：官方 v3.6.5
