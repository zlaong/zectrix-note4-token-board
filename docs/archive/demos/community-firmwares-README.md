# 社区固件试用指南

本目录包含社区开发的开源固件，供你试用和学习。

## 📦 已下载的固件

### 1. TRMNL Firmware (v1.8.10) - 信息看板固件

**文件**: `trmnl-zectrix-v1.8.10-merged.bin` (1.6MB)

**功能特点**:
- ✅ 墨水屏信息看板（天气、日历、待办、新闻等）
- ✅ 支持 Web 配置界面
- ✅ 可自定义显示内容和布局
- ✅ 支持 API 推送内容
- ✅ 低功耗待机

**项目地址**: https://github.com/LitoMore/trmnl-firmware/tree/zectrix

**刷写方法**:
```bash
# 方法一：使用 esptool（推荐，最稳定）
~/.espressif/python_env/idf5.4_py3.14_env/bin/esptool.py \
  --chip esp32s3 \
  --port /dev/cu.usbmodem14301 \
  --baud 460800 \
  write_flash 0x0 trmnl-zectrix-v1.8.10-merged.bin

# 方法二：使用浏览器工具
# 1. 打开 https://espressif.github.io/esp-launchpad/
# 2. 连接设备
# 3. 上传 trmnl-zectrix-v1.8.10-merged.bin
# 4. 地址设为 0x0
# 5. 点击 Flash
```

**首次使用**:
1. 刷写完成后设备自动重启
2. 设备会创建一个 Wi-Fi 热点（名称类似 `TRMNL-XXXX`）
3. 手机连接这个热点
4. 浏览器会自动打开配置页面（或手动访问 `http://192.168.4.1`）
5. 配置你的 Wi-Fi 和其他选项
6. 保存后设备重启，连接到你的 Wi-Fi
7. 访问设备 IP 地址打开 Web 管理界面

---

## 🔨 EPD Demo 项目（参考源码）

**位置**: `../zectrix-note4-epd-demo/`

**用途**:
- 完整的墨水屏驱动源码
- 硬件自检代码
- UI 示例和资源转换工具
- 学习和二次开发的最佳参考

**编译方法**:
```bash
cd ~/Developer/zectrix-note4-project/demos/zectrix-note4-epd-demo

# 激活 ESP-IDF 环境
source ~/Developer/esp-idf/export.sh

# 设置目标芯片
idf.py set-target esp32s3

# 编译
idf.py build

# 烧录
idf.py -p /dev/cu.usbmodem14301 flash monitor
```

---

## 🎨 其他社区固件（可选）

### 2. Slate 固件
- **功能**: Web 管理界面，自定义开发框架
- **项目**: 参考 Wiki 社区固件列表

### 3. xiaozhi-zectrix 小智AI助手
- **功能**: AI 助手移植版
- **项目**: 参考 Wiki 社区固件列表

### 4. TransitInk OS
- **功能**: 公交实时信息显示
- **项目**: 参考 Wiki 社区固件列表

**完整列表**: https://wiki.zectrix.com/zh/software/Community-OpenSource-Firmware

---

## ⚠️ 重要提示

1. **刷写前确认**:
   - 你的原厂固件已备份：`../../backups/zectrix_note4_original_backup_20261008_123139.bin`
   - 随时可以恢复到官方固件

2. **刷写社区固件后**:
   - 原厂的 AI 语音功能将不可用
   - 小程序绑定会失效
   - 需要重新配置 Wi-Fi

3. **恢复官方固件**:
   - 方法一：访问 https://cloud.zectrix.com/home/firmware-flash 下载并刷入官方最新固件
   - 方法二：用 esptool 恢复你的完整备份

4. **设备不会变砖**:
   - ESP32-S3 有硬件 ROM Bootloader（擦不掉）
   - 任何时候都可以重新烧录固件
   - 最坏情况就是重新刷一遍

---

## 🚀 快速试用流程

**推荐先试 TRMNL 固件**（功能最完整，用户体验最好）：

```bash
# 1. 进入固件目录
cd ~/Developer/zectrix-note4-project/demos/community-firmwares

# 2. 连接设备（USB）

# 3. 刷写固件
~/.espressif/python_env/idf5.4_py3.14_env/bin/esptool.py \
  --chip esp32s3 \
  --port /dev/cu.usbmodem14301 \
  --baud 460800 \
  write_flash 0x0 trmnl-zectrix-v1.8.10-merged.bin

# 4. 等待刷写完成（约 1-2 分钟）

# 5. 设备自动重启，按照屏幕提示配置 Wi-Fi

# 6. 开始使用！
```

**如果想恢复官方固件**：
```bash
# 方法一：恢复你的备份（包含个性化配置）
~/.espressif/python_env/idf5.4_py3.14_env/bin/esptool.py \
  --chip esp32s3 \
  --port /dev/cu.usbmodem14301 \
  --baud 460800 \
  write_flash 0x0 ../../backups/zectrix_note4_original_backup_20261008_123139.bin

# 方法二：通过云平台刷最新官方固件
# 访问 https://cloud.zectrix.com/home/firmware-flash
```

---

**创建日期**: 2026-10-08  
**设备型号**: ZECTRIX Note 4  
**MAC 地址**: AA:BB:CC:DD:EE:FF
