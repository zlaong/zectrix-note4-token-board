# ZECTRIX Note 4 开发快速上手指南

## 📋 目录
1. [硬件准备](#硬件准备)
2. [ESP-IDF 环境配置](#esp-idf-环境配置)
3. [连接设备](#连接设备)
4. [方案选择](#方案选择)
5. [方案一：社区 Demo 快速验证](#方案一社区-demo-快速验证)
6. [方案二：从零开始开发](#方案二从零开始开发)
7. [常见问题](#常见问题)

---

## 硬件准备

### ZECTRIX Note 4 硬件规格
- **主控**: ESP32-S3 N16R8 (双核 @ 240MHz)
- **存储**: 16MB Flash / 8MB PSRAM
- **显示**: 4.2" E-Ink 墨水屏 (400×300, SSD2683)
- **音频**: ES8311 + 麦克风 + 扬声器
- **其他**: PCF8563 RTC, NFC, USB Type-C

### 需要准备的物品
- ✅ ZECTRIX Note 4 设备
- ✅ USB Type-C 数据线（支持数据传输）
- ✅ macOS/Linux/Windows 电脑
- ✅ 已安装 ESP-IDF 开发环境

---

## ESP-IDF 环境配置

### 1. 激活 ESP-IDF 环境
```bash
# 进入 ESP-IDF 目录
cd ~/Developer/esp-idf

# 激活环境（macOS/Linux）
source export.sh

# 或者为了方便，可以添加别名到 ~/.zshrc 或 ~/.bashrc
alias get_idf='. $HOME/Developer/esp-idf/export.sh'
```

### 2. 设置目标芯片
```bash
# 设置为 ESP32-S3
idf.py set-target esp32s3
```

### 3. 验证环境
```bash
# 查看 ESP-IDF 版本
idf.py --version

# 应该输出类似：ESP-IDF v5.x.x
```

---

## 连接设备

### 1. 物理连接
1. 使用 USB Type-C 线连接 ZECTRIX Note 4 到电脑
2. 设备会自动上电（如果没有，按住电源键）

### 2. 查找串口设备
```bash
# macOS
ls /dev/cu.usbserial-* /dev/cu.usbmodem*

# Linux
ls /dev/ttyUSB* /dev/ttyACM*

# 记录下串口号，例如：/dev/cu.usbmodem14201
```

### 3. 设置串口权限（Linux 用户）
```bash
# 添加当前用户到 dialout 组
sudo usermod -a -G dialout $USER

# 重新登录或重启终端使权限生效
```

---

## 方案选择

根据你的需求选择：

| 方案 | 适合场景 | 难度 | 时间 |
|------|---------|------|------|
| **方案一** | 快速验证硬件，学习驱动代码 | ⭐⭐ | 30分钟 |
| **方案二** | 完全自定义开发 | ⭐⭐⭐⭐ | 2-3小时 |

**建议**: 先走方案一验证硬件正常，再进行方案二的自定义开发。

---

## 方案一：社区 Demo 快速验证

使用官方提供的 `zectrix-note4-epd-demo` 项目快速验证。

### 1. 克隆 Demo 项目
```bash
# 在工作目录创建项目文件夹
cd ~/Developer
git clone https://github.com/itopinion/zectrix-note4-epd-demo.git
cd zectrix-note4-epd-demo
```

### 2. 配置项目
```bash
# 激活 ESP-IDF 环境（如果还没激活）
source ~/Developer/esp-idf/export.sh

# 设置目标芯片
idf.py set-target esp32s3

# 可选：打开配置菜单（调整 Wi-Fi、串口波特率等）
idf.py menuconfig
# 按 Q 退出，按 Y 保存
```

### 3. 编译项目
```bash
# 全量编译
idf.py build

# 预期输出：
# Project build complete. To flash, run:
# idf.py -p (PORT) flash
```

### 4. 烧录固件
```bash
# 替换 PORT 为你的串口号
idf.py -p /dev/cu.usbmodem14201 flash

# 或者使用自动检测端口
idf.py flash
```

### 5. 查看串口输出
```bash
# 烧录完成后立即监视串口
idf.py -p /dev/cu.usbmodem14201 monitor

# 或者烧录+监视一步完成
idf.py -p /dev/cu.usbmodem14201 flash monitor

# 退出监视：Ctrl + ]
```

### 6. 预期效果
- ✅ 串口输出启动日志
- ✅ 墨水屏显示测试图案或界面
- ✅ 硬件自检通过（音频、Wi-Fi、RTC、电池、LED、按键、NFC）

---

## 方案二：从零开始开发

基于 ESP-IDF 创建全新项目。

### 1. 创建项目结构
```bash
# 创建项目目录
cd ~/Developer
mkdir zectrix-custom-project
cd zectrix-custom-project

# 创建基本结构
mkdir -p main components
```

### 2. 创建 CMakeLists.txt（项目根目录）
```bash
cat > CMakeLists.txt << 'EOF'
cmake_minimum_required(VERSION 3.16)
project(zectrix-app C CXX ASM)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(zectrix-app)
EOF
```

### 3. 创建 main/CMakeLists.txt
```bash
cat > main/CMakeLists.txt << 'EOF'
idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
)
EOF
```

### 4. 创建 main/main.c（Hello World 示例）
```bash
cat > main/main.c << 'EOF'
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_system.h"
#include "esp_log.h"

static const char *TAG = "ZECTRIX";

void app_main(void)
{
    ESP_LOGI(TAG, "=================================");
    ESP_LOGI(TAG, "  ZECTRIX Note 4 启动成功!");
    ESP_LOGI(TAG, "  ESP32-S3 运行中...");
    ESP_LOGI(TAG, "=================================");
    
    int count = 0;
    while (1) {
        ESP_LOGI(TAG, "运行计数: %d", count++);
        vTaskDelay(pdMS_TO_TICKS(1000));  // 延迟 1 秒
    }
}
EOF
```

### 5. 编译、烧录、运行
```bash
# 设置目标
idf.py set-target esp32s3

# 编译
idf.py build

# 烧录并监视
idf.py -p /dev/cu.usbmodem14201 flash monitor
```

### 6. 添加墨水屏驱动（后续步骤）

如果需要控制墨水屏，可以：

**选项 A**: 从 `zectrix-note4-epd-demo` 复制驱动
```bash
# 复制墨水屏驱动组件
cp -r ~/Developer/zectrix-note4-epd-demo/components/zectrix_epd \
      ~/Developer/zectrix-custom-project/components/
```

**选项 B**: 使用社区开源固件的驱动代码
- TRMNL Firmware: https://github.com/LitoMore/trmnl-firmware/tree/zectrix
- Slate Firmware: 参考社区固件列表

---

## 常见问题

### Q1: 找不到串口设备？
```bash
# 检查设备是否连接
ls /dev/cu.* /dev/ttyUSB* /dev/ttyACM*

# macOS 可能需要安装驱动
# 通常 ESP32-S3 使用原生 USB，无需额外驱动

# 检查 USB 线是否支持数据传输（不是只充电线）
```

### Q2: 编译报错 "target not set"？
```bash
# 确保设置了目标芯片
idf.py set-target esp32s3
```

### Q3: 烧录失败 "Failed to connect"？
```bash
# 方法 1：进入下载模式
# 1. 按住 BOOT 键
# 2. 按一下 RESET 键
# 3. 松开 BOOT 键
# 4. 执行 idf.py flash

# 方法 2：擦除 Flash 后重试
idf.py -p /dev/cu.usbmodem14201 erase-flash
idf.py -p /dev/cu.usbmodem14201 flash
```

### Q4: 墨水屏不显示？
- 检查是否调用了屏幕初始化代码
- 确认使用的是正确的驱动（SSD2683 控制器）
- 参考 `zectrix-note4-epd-demo` 的初始化流程

### Q5: 如何使用音频、NFC、RTC 等外设？
- 参考 `zectrix-note4-epd-demo` 的硬件自检代码
- 查看 ZECTRIX Wiki: http://wiki.zectrix.com/
- 音频：ES8311 编解码器
- NFC：NT3H2111/2211
- RTC：PCF8563

---

## 下一步学习建议

### 1. 阅读官方文档
- ZECTRIX Wiki: http://wiki.zectrix.com/
- ESP-IDF 编程指南: https://docs.espressif.com/projects/esp-idf/

### 2. 参考社区项目
- GitHub 搜索: `zectrix note4`
- 社区开源固件列表: http://wiki.zectrix.com/zh/software/Community-OpenSource-Firmware

### 3. 功能开发路线
```
阶段 1: Hello World ✅
  └─ 串口输出验证

阶段 2: 基础外设
  ├─ 按键检测
  ├─ LED 控制
  └─ RTC 时间读取

阶段 3: 墨水屏显示
  ├─ 全屏刷新
  ├─ 局部刷新
  └─ 灰度显示

阶段 4: 网络功能
  ├─ Wi-Fi 连接
  ├─ HTTP 客户端
  └─ API 调用

阶段 5: 高级功能
  ├─ 语音录制/播放
  ├─ NFC 读写
  └─ 低功耗休眠
```

---

## 🎉 完成！

现在你已经具备了 ZECTRIX Note 4 的基础开发能力。

**推荐起步流程**:
1. ✅ 运行方案一，验证硬件
2. ✅ 修改 Demo 代码，理解驱动
3. ✅ 创建自己的项目（方案二）
4. ✅ 逐步添加需要的功能

祝开发顺利！有问题随时问我 🚀
