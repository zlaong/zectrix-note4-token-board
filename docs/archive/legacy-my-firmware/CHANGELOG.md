# 固件开发变更日志

## [未发布] - 2024-10-09

### 第一阶段：Wi-Fi 连接验证

#### 新增
- **Wi-Fi 管理器模块** (`wifi_manager.c/h`)
  - Station 模式连接
  - 自动重连机制（断线后 5 秒重试）
  - 事件回调通知上层应用
  - NVS 存储 Wi-Fi 凭据
  
- **主程序入口** (`main.c`)
  - NVS 初始化
  - Wi-Fi 状态监听回调
  - IP 地址获取和格式化输出
  - 硬编码测试凭据（开发阶段）

- **全局配置** (`app_config.h`)
  - 网络配置（WebSocket 服务地址、设备 Token）
  - Wi-Fi 参数（重连间隔、最大重试次数）
  - 音频参数（采样率、位深、声道数）
  - 按键配置（长按/双击阈值）
  - 显示配置（状态栏高度、日志行数）

#### 修改
- **main.c** (L73-84)
  - 硬编码 Wi-Fi 凭据：SSID `<dev-ssid>`，密码 `<见 sdkconfig.defaults.local>`
  - 增强 IP 获取日志，打印完整网络信息（IP/Netmask/Gateway）

- **app_config.h** (L15)
  - 更新 WebSocket 服务地址：`ws://192.0.2.17:3000`

#### 技术细节
- **Wi-Fi 连接流程**：
  1. `wifi_manager_init()` → 初始化 Wi-Fi 驱动和事件循环
  2. `wifi_manager_connect(ssid, password)` → 设置 SSID/密码并发起连接
  3. 事件回调通知状态变化：
     - `WIFI_STATE_CONNECTING` → 连接中
     - `WIFI_STATE_CONNECTED` → 已连接（等待 DHCP）
     - `WIFI_STATE_GOT_IP` → 获取 IP 成功
     - `WIFI_STATE_DISCONNECTED` → 断开（触发自动重连）

- **自动重连机制**：
  - 使用独立 FreeRTOS 任务 `reconnect_task` 实现延时重连
  - 避免在事件回调中直接阻塞或递归调用
  - 当前配置为无限重试（`CONFIG_WIFI_MAX_RETRY = 0`）

#### 待完成
- [ ] Captive Portal 配网界面（首次启动引导用户输入 Wi-Fi）
- [ ] NVS 加密存储凭据
- [ ] Wi-Fi 连接失败的错误处理和用户提示
- [ ] 移除硬编码凭据，改为从 NVS 读取

---

## 开发路线图

### 第一周：网络基础 ✅ 进行中
- [x] Wi-Fi 连接管理实现
- [x] 硬编码测试凭据
- [ ] WebSocket 客户端实现
- [ ] 设备与桥接服务握手测试

### 第二周：音频采集
- [ ] I2S + ES8311 录音配置
- [ ] 长按 BOOT 键触发录音
- [ ] PCM 数据通过 WebSocket 发送
- [ ] 桌面端保存 WAV 文件验证音质

### 第三周：ASR 对接
- [ ] 桥接服务调用火山 ASR
- [ ] 识别结果回传设备
- [ ] 墨水屏显示转写文本

### 第四周：OpenCode 集成
- [ ] 桥接服务对接 OpenCode HTTP API
- [ ] SSE 事件流解析
- [ ] 实时推送 AI 回复到设备
- [ ] 墨水屏优化显示（状态切换、对话滚动）

---

## 文件变更清单

```
修改:
  my-firmware/firmware-src/main/main.c
  my-firmware/firmware-src/main/app_config.h

新增:
  my-firmware/firmware-src/main/wifi_manager.c
  my-firmware/firmware-src/main/wifi_manager.h
  my-firmware/WIFI_TEST_LOG.md
  my-firmware/QUICK_START.md
  my-firmware/CHANGELOG.md
```

---

## 编译与测试

### 编译命令
```bash
cd ~/Developer/zectrix-note4-project/my-firmware/firmware-src
source ~/Developer/esp-idf/export.sh
idf.py build
```

### 烧录与监控
```bash
idf.py -p /dev/cu.usbmodem14401 flash monitor
```

### 预期结果
- 设备成功连接到 Wi-Fi：`<dev-ssid>`
- 获取 IP 地址：`192.0.2.x`
- 日志显示准备连接桥接服务：`ws://192.0.2.17:3000`

---

**维护者**: Tech Lead  
**设备**: ZECTRIX Note 4 (ESP32-S3)  
**最后更新**: 2024-10-09
