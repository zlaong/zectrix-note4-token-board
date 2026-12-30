# ESP32-S3 固件编译问题排查指南

## 常见编译错误

### 1. GPIO 引脚未定义错误

**错误信息示例**：
```
error: 'GPIO_NUM_42' was not declared in this scope; did you mean 'GPIO_NUM_4'?
error: 'GPIO_NUM_45' was not declared in this scope; did you mean 'GPIO_NUM_5'?
error: 'GPIO_NUM_47' was not declared in this scope; did you mean 'GPIO_NUM_7'?
error: 'GPIO_NUM_48' was not declared in this scope; did you mean 'GPIO_NUM_8'?
```

**原因**：
- 目标芯片设置错误（设置为 ESP32 而不是 ESP32-S3）
- ESP32 只支持 GPIO 0-39
- ESP32-S3 支持 GPIO 0-48

**解决方案**：
```bash
cd ~/Developer/zectrix-note4-project/firmware
source ~/Developer/esp-idf/export.sh
idf.py set-target esp32s3
idf.py build
```

**验证目标芯片**：
```bash
grep "CONFIG_IDF_TARGET" sdkconfig
# 应该看到：CONFIG_IDF_TARGET="esp32s3"
```

---

### 2. ADC 校准 API 未定义错误

**错误信息示例**：
```
error: 'adc_cali_curve_fitting_config_t' was not declared in this scope
error: 'adc_cali_create_scheme_curve_fitting' was not declared in this scope
```

**原因**：
- ESP32 和 ESP32-S3 的 ADC 校准 API 不同
- ESP32 使用 `curve_fitting`
- ESP32-S3 使用 `line_fitting`

**解决方案**：
同上，设置正确的目标芯片即可自动使用对应的 API。

---

### 3. 编译缓存导致的问题

**症状**：
- 修改代码后编译结果没有变化
- 出现莫名其妙的链接错误

**解决方案**：
```bash
# 清理所有构建产物
idf.py fullclean

# 重新编译
idf.py build
```

---

### 4. Python 环境问题

**错误信息示例**：
```
ModuleNotFoundError: No module named 'xxx'
```

**解决方案**：
```bash
# 重新安装 ESP-IDF Python 依赖
cd ~/Developer/esp-idf
./install.sh

# 重新激活环境
source ~/Developer/esp-idf/export.sh
```

---

### 5. 依赖组件缺失

**错误信息示例**：
```
CMake Error: The following variables are used in this project, but they are set to NOTFOUND
```

**解决方案**：
```bash
# 更新依赖组件
idf.py reconfigure
```

---

## 编译流程检查清单

在每次全新克隆或切换分支后，按以下顺序执行：

1. **激活 ESP-IDF 环境**
   ```bash
   source ~/Developer/esp-idf/export.sh
   ```

2. **设置目标芯片**（首次或目标变更时）
   ```bash
   cd ~/Developer/zectrix-note4-project/firmware
   idf.py set-target esp32s3
   ```

3. **编译固件**
   ```bash
   idf.py build
   ```

4. **验证编译结果**
   - 检查是否有错误或警告
   - 确认生成了 `.bin` 文件：`build/zectrix_token_board.bin`

---

## 调试技巧

### 查看详细编译日志
```bash
idf.py build -v
```

### 只编译特定组件
```bash
idf.py build --cmake-component main
```

### 查看编译配置
```bash
idf.py menuconfig
```

常用配置项：
- **Serial flasher config** → Flash size（确认为 16MB）
- **Component config** → ESP32S3-Specific → Support for external RAM
- **Component config** → Wi-Fi → WiFi Task Core ID

---

## 插上 Mac 认不出串口（/dev/cu.usbmodem* 不出现）

这是轻睡眠的副作用，不是线的问题（换线无效）：ESP32-S3 一进轻睡眠就把
USB Serial/JTAG 的 PHY 关掉，主机看到的是设备反复掉线，枚举永远走不完。
固件现在在「插着电」和「停在设置 → 关于设备」时会拿 NO_LIGHT_SLEEP
锁，正常情况下插线 2 秒内就能枚举出来。

如果刷的是旧固件、串口还是不出现：

1. 进下载模式：按住上键（GPIO0 / BOOT）再插线，松开；这时是 ROM 在跑，
   不会睡，串口一定在。
2. 刷完新固件后正常插拔即可。

## 硬件相关配置

### ZECTRIX Note 4 硬件规格
- **芯片**：ESP32-S3-WROOM-1-N16R8
- **Flash**：16MB
- **PSRAM**：8MB (Octal SPI)
- **主频**：240MHz

### 关键 GPIO 映射
```c
// I2C 总线
#define ZECTRIX_I2C_SDA    GPIO_NUM_47
#define ZECTRIX_I2C_SCL    GPIO_NUM_48

// 音频接口
#define ZECTRIX_AUDIO_BCLK  GPIO_NUM_8
#define ZECTRIX_AUDIO_WS    GPIO_NUM_9
#define ZECTRIX_AUDIO_DOUT  GPIO_NUM_45
#define ZECTRIX_AUDIO_DIN   GPIO_NUM_10
#define ZECTRIX_AUDIO_PA    GPIO_NUM_46
#define ZECTRIX_AUDIO_POWER GPIO_NUM_42

// 按键
#define ZECTRIX_BUTTON_UP   GPIO_NUM_0   (BOOT)
#define ZECTRIX_BUTTON_DOWN GPIO_NUM_14
#define ZECTRIX_BUTTON_OK   GPIO_NUM_21

// 电源控制
#define ZECTRIX_POWER_LED   GPIO_NUM_38
#define ZECTRIX_POWER_LATCH GPIO_NUM_15
```

---

## 获取帮助

### ESP-IDF 官方文档
https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/

### ZECTRIX Wiki
http://wiki.zectrix.com/

### 本地日志
编译错误日志保存在：
```
build/log/idf_py_stderr_output_*
build/log/idf_py_stdout_output_*
```

---

**最后更新**：2024-10-09  
**适用芯片**：ESP32-S3  
**ESP-IDF 版本**：5.4
