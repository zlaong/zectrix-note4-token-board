# ZECTRIX Note 4 固件恢复指南

如果你的设备固件出现问题，本指南提供三种恢复方案。

---

## ⚠️ 日常刷自研固件：只写应用分区，别碰 NVS

Wi-Fi 的 SSID 和密码存在 **NVS 分区（0x9000）**里，和固件包是两个分区。日常更新固件只要写应用分区：

```bash
esptool.py --chip esp32s3 --port /dev/cu.usbmodem14401 --baud 921600 \
  write_flash 0x10000 zectrix_token_board.bin
```

刷完重启会直接用原来的 Wi-Fi，不需要重新配网。下面这些操作会把 Wi-Fi 配置弄丢，除非确实要重置，别用：

| 操作 | 后果 |
|---|---|
| `write_flash 0x0 <整片备份>` | 整片覆盖，NVS 回到备份时的状态 |
| `erase_flash` / `erase_region 0x9000 ...` | 清空 NVS（还会清掉出厂校准数据，别碰） |
| `idf.py erase-flash` | 同上 |

---

## 🚨 紧急恢复方案

### 方案一：恢复本地备份（推荐）

**适用场景**：想恢复到备份时的状态，包含所有配置和数据

**步骤**：

1. 连接设备到电脑（USB Type-C）

2. 使用 esptool 恢复：
```bash
~/.espressif/python_env/idf5.4_py3.14_env/bin/esptool.py \
  --chip esp32s3 \
  --port /dev/cu.usbmodem14401 \
  --baud 460800 \
  write_flash 0x0 ~/Developer/zectrix-note4-project/backups/zectrix_note4_original_backup_20261008_123139.bin
```

3. 等待写入完成（约 3-5 分钟）

4. 设备自动重启，恢复完成

---

### 方案二：官方云平台刷最新固件（最简单）

**适用场景**：想升级到最新官方固件，或本地备份丢失

**步骤**：

1. 访问 **极趣云平台**：https://iot.zectrix.com/

2. 登录你的账号（小程序绑定的账号）

3. 进入"设备管理" → 找到你的设备

4. 点击"本地升级"或"固件升级"

5. 选择固件文件（平台会提供最新版本）：
   - ✅ 可以勾选"保留设备配置"（保留 Wi-Fi 等设置）
   - ✅ 可以下载固件到本地备份

6. 点击"开始升级"

7. 等待完成，设备自动重启

**或者使用浏览器刷写工具**：

1. 从云平台下载固件文件（.bin）

2. 使用浏览器工具刷写：
   - ESP Launchpad: https://espressif.github.io/esp-launchpad/
   - ZECTRIX 固件更新工具: https://zectrix.com/en/firmware-updater.html
   - ESP32Tool: https://jason2866.github.io/esp32tool

---

### 方案三：社区开源固件（兜底方案）

**适用场景**：官方固件无法获取，或想尝试开源固件

**推荐社区固件**：

#### 1. TRMNL Firmware (zectrix 分支)
- **项目地址**：https://github.com/LitoMore/trmnl-firmware/tree/zectrix
- **最新版本**：https://github.com/LitoMore/trmnl-firmware/releases/tag/zectrix-v1.8.10
- **功能**：墨水屏信息看板，支持自定义内容推送

#### 2. zectrix-note4-epd-demo
- **项目地址**：https://github.com/itopinion/zectrix-note4-epd-demo
- **功能**：完整的驱动参考，硬件自检，示例 UI

#### 3. Slate 固件
- **功能**：Web 管理界面，自定义开发框架

**刷写社区固件**：

1. 从 GitHub 下载固件的 `.bin` 文件

2. 使用浏览器工具或命令行刷写：
```bash
~/.espressif/python_env/idf5.4_py3.14_env/bin/esptool.py \
  --chip esp32s3 \
  --port /dev/cu.usbmodem14401 \
  --baud 460800 \
  write_flash 0x0 community_firmware.bin
```

---

## 🛡️ ESP32-S3 不会真正"变砖"

**好消息**：ESP32-S3 芯片有硬件级的 ROM Bootloader（无法擦除），所以：

- ✅ 即使 Flash 完全擦除，芯片仍能进入下载模式
- ✅ 可以随时通过 USB 重新烧录任何固件
- ✅ 硬件本身不会损坏

**进入下载模式**（如果设备无法识别）：

1. 按住 **BOOT 键**（正面圆形按键）
2. 按一下 **RESET 键**（左侧针孔，用牙签按）
3. 松开 BOOT 键
4. 设备进入下载模式，电脑会重新识别

---

## 📋 固件版本记录

| 日期 | 版本 | 来源 | 文件路径 | SHA-256 |
|------|------|------|----------|---------|
| 2026-10-08 | v3.6.5 (备份) | 原厂 | `backups/zectrix_note4_original_backup_20261008_123139.bin` | `5b0afda9018e32eef9ac2f55398b7176630040af0e2647661adf91ad7b41558f` |

---

## ⚠️ 注意事项

1. **刷写前检查固件文件**：
   - 文件大小应该是 16MB（16,777,216 字节）或接近这个值
   - 确认文件来源可靠

2. **保持 USB 连接稳定**：
   - 刷写过程中不要拔掉 USB 线
   - 不要关闭电脑或进入休眠

3. **刷写后第一次启动较慢**：
   - 等待 10-30 秒让系统初始化
   - 墨水屏可能会刷新多次

4. **刷写社区固件后**：
   - 原厂的 AI 语音功能可能不可用
   - 小程序绑定可能失效
   - 需要重新配置 Wi-Fi

---

## 📞 获取帮助

- **官方 Wiki**：http://wiki.zectrix.com/
- **官方云平台**：https://iot.zectrix.com/
- **社区固件列表**：http://wiki.zectrix.com/zh/software/Community-OpenSource-Firmware
- **GitHub Issues**：在对应的开源项目提问

---

**最后更新**：2026-10-08  
**设备型号**：ZECTRIX Note 4  
**MAC 地址**：AA:BB:CC:DD:EE:FF
