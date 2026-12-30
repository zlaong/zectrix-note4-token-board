# Wi-Fi 连接测试日志

## 测试目标
验证 ESP32-S3 能够成功连接到 Wi-Fi 网络，并获取 IP 地址。

## 修改内容

### 1. `main.c` (2024-10-09)
- **硬编码 Wi-Fi 凭据**：
  - SSID: `<dev-ssid>`
  - 密码: `<见 sdkconfig.defaults.local>`
- **增强 IP 地址日志**：在 `WIFI_STATE_GOT_IP` 状态下打印完整的网络信息（IP/Netmask/Gateway）
- **添加 `esp_netif.h` 头文件**：用于获取网络接口信息

### 2. `app_config.h` (2024-10-09)
- **更新 WebSocket 服务地址**：
  - 从 `ws://192.168.1.100:3000` 
  - 改为 `ws://192.0.2.17:3000`

## 预期行为

### 正常流程日志输出
```
[main] === ZECTRIX OpenCode 语音助手固件启动 ===
[main] 尝试连接 Wi-Fi: <dev-ssid>
[wifi_manager] wifi_manager 初始化完成
[wifi_manager] WIFI_EVENT_STA_START，发起连接
[main] Wi-Fi 连接中...
[wifi_manager] WIFI_EVENT_STA_CONNECTED
[main] Wi-Fi 已连接（等待获取 IP）
[wifi_manager] IP_EVENT_STA_GOT_IP
[main] ========================================
[main] Wi-Fi 已获取 IP:
[main]   IP:      192.0.2.xxx
[main]   Netmask: 255.255.255.0
[main]   Gateway: 192.0.2.1
[main] ========================================
[main] 准备连接桥接服务: ws://192.0.2.17:3000
```

### 异常情况处理
1. **密码错误**：会看到 `WIFI_EVENT_STA_DISCONNECTED`，然后自动重连（间隔 5 秒）
2. **SSID 不存在**：同样会触发断开事件并重连
3. **DHCP 获取 IP 超时**：会卡在 `WIFI_STATE_CONNECTED` 状态

## 测试步骤

### 1. 设置目标芯片（首次编译必须执行）
```bash
cd ~/Developer/zectrix-note4-project/my-firmware/firmware-src
source ~/Developer/esp-idf/export.sh
idf.py set-target esp32s3
```

**重要**：ZECTRIX Note 4 使用 ESP32-S3 芯片，必须先设置正确的目标。如果编译时出现 GPIO 引脚错误（如 `GPIO_NUM_42` 未定义），说明目标芯片设置错误。

### 2. 编译固件
```bash
idf.py build
```

### 2. 烧录到设备
```bash
# 确认设备串口（通常是 /dev/cu.usbmodem14401）
ls /dev/cu.*

# 烧录
idf.py -p /dev/cu.usbmodem14401 flash
```

### 3. 监控串口输出
```bash
idf.py -p /dev/cu.usbmodem14401 monitor
```

**退出监控**：`Ctrl+]`

### 4. 一键烧录+监控
```bash
idf.py -p /dev/cu.usbmodem14401 flash monitor
```

## 验证清单

- [ ] 编译无错误
- [ ] 固件成功烧录
- [ ] 串口日志显示 Wi-Fi 连接成功
- [ ] 获取到正确的 IP 地址（192.0.2.x 网段）
- [ ] 日志中显示准备连接桥接服务的消息

## 已知问题与注意事项

### 编译问题

#### GPIO 引脚未定义错误
**症状**：编译时报错 `'GPIO_NUM_42' was not declared in this scope`

**原因**：目标芯片设置错误。ESP32 和 ESP32-S3 的 GPIO 引脚定义不同，ESP32 只有 GPIO 0-39，而 ESP32-S3 支持到 GPIO 48。

**解决方案**：
```bash
idf.py set-target esp32s3
idf.py build
```

### 安全性
- **当前硬编码凭据仅用于开发测试**，生产环境应改为：
  1. 首次启动时通过 Captive Portal 配网
  2. 凭据保存到 NVS 加密存储
  3. 使用 `wifi_manager_connect_saved()` 自动连接

### 网络环境
- 确保 ESP32 和桥接服务器（192.0.2.17）在同一局域网
- 如果路由器有 AP 隔离功能，需要关闭
- 防火墙需放行 TCP 3000 端口

### 下一步
- ✅ Wi-Fi 连接验证
- ⏳ WebSocket 客户端实现（ws_client.c）
- ⏳ 桥接服务启动测试（server.js）
- ⏳ 设备到服务器的 echo 测试

---

**测试时间**：2024-10-09  
**测试人员**：Tech Lead  
**设备**：ZECTRIX Note 4 (MAC: AA:BB:CC:DD:EE:FF)
