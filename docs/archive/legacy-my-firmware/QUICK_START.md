# ZECTRIX Note 4 固件快速开发指南

## 环境准备（每次新终端窗口都需要执行）

```bash
# 激活 ESP-IDF 环境
source ~/Developer/esp-idf/export.sh

# 进入固件目录
cd ~/Developer/zectrix-note4-project/my-firmware/firmware-src
```

## 常用命令

### 编译
```bash
idf.py build
```

### 清理构建
```bash
idf.py fullclean
```

### 查看设备串口
```bash
ls /dev/cu.*
# 预期输出：/dev/cu.usbmodem14401
```

### 烧录固件
```bash
idf.py -p /dev/cu.usbmodem14401 flash
```

### 监控串口日志
```bash
idf.py -p /dev/cu.usbmodem14401 monitor
```

**退出监控**: `Ctrl+]`

### 一键编译+烧录+监控（推荐）
```bash
idf.py -p /dev/cu.usbmodem14401 flash monitor
```

### 只编译并烧录特定分区
```bash
# 只烧录应用程序（跳过 bootloader 和分区表，加快烧录速度）
idf.py -p /dev/cu.usbmodem14401 app-flash
```

## 当前开发阶段：Wi-Fi 连接测试

### 已完成
- ✅ Wi-Fi 管理器模块 (`wifi_manager.c/h`)
- ✅ 硬编码 Wi-Fi 凭据（SSID: <dev-ssid>）
- ✅ IP 地址获取和日志输出
- ✅ 桥接服务地址配置（192.0.2.17:3000）

### 验证步骤
1. 编译并烧录固件
2. 打开串口监控
3. 观察日志输出，确认：
   - Wi-Fi 连接成功
   - 获取 IP 地址（192.0.2.x）
   - 显示准备连接桥接服务的消息

### 预期日志示例
```
I (1234) main: === ZECTRIX OpenCode 语音助手固件启动 ===
I (1235) main: 尝试连接 Wi-Fi: <dev-ssid>
I (1240) wifi_manager: wifi_manager 初始化完成
I (1245) wifi_manager: WIFI_EVENT_STA_START，发起连接
I (1246) main: Wi-Fi 连接中...
I (2500) wifi_manager: WIFI_EVENT_STA_CONNECTED
I (2501) main: Wi-Fi 已连接（等待获取 IP）
I (3000) wifi_manager: IP_EVENT_STA_GOT_IP
I (3001) main: ========================================
I (3002) main: Wi-Fi 已获取 IP:
I (3003) main:   IP:      192.0.2.123
I (3004) main:   Netmask: 255.255.255.0
I (3005) main:   Gateway: 192.0.2.1
I (3006) main: ========================================
I (3007) main: 准备连接桥接服务: ws://192.0.2.17:3000
```

## 故障排查

### 编译失败
```bash
# 清理后重新编译
idf.py fullclean
idf.py build
```

### 烧录失败
```bash
# 检查串口设备
ls /dev/cu.*

# 手动进入下载模式（同时按住 BOOT 和 RST，先松开 RST 再松开 BOOT）
# 然后重试烧录
```

### Wi-Fi 连接失败
1. 检查 SSID 和密码是否正确
2. 确认路由器没有 MAC 地址过滤
3. 检查路由器是否开启了 AP 隔离
4. 查看串口日志中的具体错误信息

### 无法获取 IP
1. 检查路由器 DHCP 是否开启
2. 尝试重启路由器
3. 检查 IP 地址池是否已满

## 下一步开发

### 第二步：WebSocket 客户端
- 实现 `ws_client.c/h`
- 在 `WIFI_STATE_GOT_IP` 回调中触发连接
- 测试与桥接服务的握手和心跳

### 第三步：音频采集
- 配置 I2S 录音模式
- 长按 BOOT 键触发录音
- 将 PCM 数据通过 WebSocket 发送

### 第四步：桥接服务集成
- 启动 Node.js 服务
- 对接火山 ASR
- 对接 OpenCode HTTP API

## 文件结构参考

```
firmware-src/
├── main/
│   ├── main.c                  # 主入口（当前开发焦点）
│   ├── wifi_manager.c/h        # Wi-Fi 连接管理（已完成）
│   ├── ws_client.h             # WebSocket 客户端（待实现）
│   ├── button_handler.h        # 按键状态机（待实现）
│   ├── app_config.h            # 全局配置
│   └── app_main.cc             # Demo 自检程序（后续移除）
├── components/
│   ├── zectrix_board/          # 硬件抽象层
│   ├── zectrix_epd/            # 墨水屏驱动
│   └── zectrix_demo_ui/        # Demo UI（后续替换）
└── CMakeLists.txt
```

## 有用的链接

- **ESP-IDF 文档**: https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/
- **ZECTRIX Wiki**: http://wiki.zectrix.com/
- **项目 ROADMAP**: `../ROADMAP.md`
- **网络架构决策**: `../NETWORK_DECISION.md`

---

**最后更新**: 2024-10-09  
**当前阶段**: 第一周 - 网络基础（Wi-Fi 连接测试）
