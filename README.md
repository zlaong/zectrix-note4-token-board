# ZECTRIX Note 4 Token Board

![Platform](https://img.shields.io/badge/Platform-ESP32--S3-2C3E50?logo=espressif&logoColor=white)
![Framework](https://img.shields.io/badge/Framework-ESP--IDF%205.4-E7352C)
![Display](https://img.shields.io/badge/Display-400%C3%97300%20E--Paper-111111)
![License](https://img.shields.io/badge/License-MIT-3DA639)
![Status](https://img.shields.io/badge/Status-Personal%20Project-F39C12)

> **ZECTRIX Note 4 Token Board** —— 把一台 ZECTRIX Note 4 墨水屏便签，改成一块「AI 用量看板」：每天扫一眼今天烧了多少 token、花了多少钱，不用打开电脑。断网也能显示上次缓存。

![今日用量](docs/screenshots/02-today.png)

> **非官方项目**：本项目是个人二次开发固件，不是 ZECTRIX 官方固件。刷机前请先备份原厂固件，详见 [固件恢复](#固件恢复与备份)。

---

## 功能特性

- **三张看板**：今日用量、本月用量、模型与设备；每页支持按圆钮下钻到「今日构成 / 逐日账单 / 成本真相」。
- **今日用量**：今日 token、API 估值、24 小时柱状图（峰值标黑）、模型费用构成。
- **本月用量**：月度预算进度、近 28 天热力图、连续活跃天数、28 日均与单日最高。
- **模型与设备**：模型/工具费用排行、设备占比、缓存命中率。
- **顶栏提醒**：低电量、已充满可拔电、未配网 / Wi-Fi 未连接、同步失败时在顶部显示一条提醒；正常时留空。
- **设置与电源**：同步周期（5/10/15/30/60 分钟）、Wi-Fi 管理（最多 5 组、连接/删除/新增）、刷新模式（局刷优先/整屏全刷）、深色模式（整屏反色，设置与刷新参数掉电保存）、关于设备、电源页（重启/关机）；设置分两页，右侧长短竖条 + 页码提示翻页位置。
- **关机画面**：关机后停留在固定画面提示「长按圆钮开机」；电池供电时切断电源锁存，插 USB 时停在关机画面等待开机。
- **离线可用**：最后一次快照存入 NVS，断网开机先显示缓存，网络恢复后自动补数据；同步失败自动退避重试。
- **配网**：手机扫码连接设备热点 `ZECTRIX-XXXX` 打开配置页，电脑/手机均可填写；热点 15 分钟无人使用自动关闭。
- **墨水屏友好**：4 级灰阶看板、1bpp 快速局刷、菜单预渲染 1bpp 遮罩、全局残影预算与定期全刷。
- **省电**：轻睡眠 + tickless idle、Wi-Fi 射频平时休眠、按需唤醒同步、Wi-Fi `MAX_MODEM` 省电档、音频电源轨按需供电。

---

## 界面预览

> 以下图片不是设计稿或手机截图，而是用 `sim/host/host_shot.cpp` 调用固件同一份 `ui.cc`、同一份字模，在主机上逐像素渲染出来的（支持输出灰阶预览与 1bpp 实际效果）。

### 看板

| 今日用量 | 今日构成（明细） | 本月用量 |
| --- | --- | --- |
| ![](docs/screenshots/02-today.png) | ![](docs/screenshots/03-today-detail.png) | ![](docs/screenshots/04-month.png) |

| 逐日账单（明细） | 模型与设备 | 成本真相（明细） |
| --- | --- | --- |
| ![](docs/screenshots/05-month-detail.png) | ![](docs/screenshots/06-models.png) | ![](docs/screenshots/07-models-detail.png) |

### 设置、菜单与电源

| 系统设置 | Wi-Fi 管理 | Wi-Fi 操作菜单 |
| --- | --- | --- |
| ![](docs/screenshots/08-settings.png) | ![](docs/screenshots/09-wifi-list.png) | ![](docs/screenshots/10-wifi-menu.png) |

| 系统菜单 | 操作提示 | 关于设备 |
| --- | --- | --- |
| ![](docs/screenshots/11-drawer.png) | ![](docs/screenshots/12-tip.png) | ![](docs/screenshots/13-about.png) |

| 设置第 2 页 | 电源（重启/关机） | 关机画面 |
| --- | --- | --- |
| ![](docs/screenshots/08b-settings-page2.png) | ![](docs/screenshots/20-power.png) | ![](docs/screenshots/21-shutdown.png) |

暗黑皮肤预览（`docs/screenshots/dark/`）：

| 暗黑首页 | 暗黑设置 | 暗黑菜单 |
| --- | --- | --- |
| ![](docs/screenshots/dark/02-today.png) | ![](docs/screenshots/dark/08-settings.png) | ![](docs/screenshots/dark/11-drawer.png) |

### 开机、离线与配网

| 开机画面 | 离线看板 | Wi-Fi 配网 |
| --- | --- | --- |
| ![](docs/screenshots/01-boot.png) | ![](docs/screenshots/14-offline.png) | ![](docs/screenshots/15-prov.png) |

| 配网失败 | 正在连接 | 连接失败 |
| --- | --- | --- |
| ![](docs/screenshots/16-prov-failed.png) | ![](docs/screenshots/17-connecting.png) | ![](docs/screenshots/18-failed.png) |

> 设计源文件见 `docs/design/`；更多说明见 `docs/`、`firmware/docs/`。

---

## 硬件与运行环境

| 项目 | 规格 |
| --- | --- |
| 主控 | ESP32-S3（16MB Flash / 8MB PSRAM） |
| 屏幕 | 4.2" 电子墨水屏，400 × 300，SSD2683，支持 1bpp / 4bpp 灰阶 |
| 交互 | 三个实体键：上、下、圆钮（确认） |
| 网络 | 2.4GHz Wi-Fi（支持多组已保存网络） |
| 电源 | 电池 + USB-C 充电；充电状态、充满检测、低电量保护 |
| 外设 | RTC（PCF8563）、ES8311 音频（固件暂未启用）、NFC（默认关电） |
| 固件框架 | ESP-IDF 5.4+（C++17 / C） |
| 数据服务 | `server/`（Python 标准库快照服务）+ `usage-hub/`（Node.js，Node ≥ 22.5） |

---

## 快速开始

### 1. 编译并烧录固件

```bash
# 激活 ESP-IDF（按本机安装路径修改）
source ~/esp/esp-idf/export.sh

cd firmware
cp main/app_config.local.h.example main/app_config.local.h   # 填入自己的数据服务地址与只读 token
idf.py build

# 串口按实际设备修改
idf.py -p /dev/cu.usbmodem2101 flash monitor
```

首次构建会通过 ESP-IDF Component Manager 下载依赖（见 `dependencies.lock`）。
本地 Wi-Fi 凭据、调试配置放在未入库的 `sdkconfig` / `sdkconfig.defaults.local` 中。

> 日常更新只烧应用分区即可保留 NVS 中的 Wi-Fi 配置：
> `esptool.py --chip esp32s3 -p <串口> -b 460800 write_flash 0x10000 build/zectrix_token_board.bin`

### 2. 首次配网与使用

1. 没有已保存 Wi-Fi 时，设备自动打开配网热点（屏幕显示二维码）。
2. 手机扫码连接热点 `ZECTRIX-XXXX`，浏览器打开配置页，填写家里的 **2.4GHz Wi-Fi**。
3. 连接成功后设备自动拉取快照；以后开机自动连接，断网则显示最后一次缓存。
4. 顶栏出现「未配网 / Wi-Fi 未连接 / 同步失败」时，可长按圆钮打开系统菜单 → 系统设置 → Wi-Fi 网络处理。

### 3. 主机端渲染预览（无需烧录）

```bash
# 方式 A：一键生成假数据并渲染全部页面（需要 Node 与 node_modules 可用）
bash sim/host/shot.sh

# 方式 B：手动编译渲染器（已有 sim/host/host_snapshot.h 时）
cd firmware
clang++ -std=c++17 -O1 \
  -I ../../sim/host/stub -I ../../sim/host -I main \
  -I components/zectrix_demo_ui/include -I components/zectrix_demo_ui/font -I main/vendor \
  ../../sim/host/host_shot.cpp main/ui.cc main/zx_draw.cc main/zx_font_data.c \
  components/zectrix_demo_ui/zectrix_canvas.cc main/vendor/qrcodegen.c \
  -o ../../sim/host/host_shot
../../sim/host/host_shot ../../sim/host/out
python3 ../../sim/host/pnm2png.py ../../sim/host/out
python3 ../../sim/host/export_shots.py   # 同步到 docs/screenshots
```

渲染器会同时输出 `<页面>.pgm`（灰阶预览）和 `<页面>.bw.pgm`（1bpp 实际效果）。
`sim/host/out/`、`sim/host/host_snapshot.h`、`sim/host/host_shot` 为生成物，已忽略不入库。

### 4. 重新生成字库

固件字库是按界面实际用到的字符裁剪出来的，**改文案后需要重新生成**，否则新字会缺字：

```bash
node sim/tools/font-dump.js   # 扫描固件源码，生成 font-16.json
node sim/tools/font-c.js      # 生成 zx_font_data.c/.h，并自检缺字
```

12px 点阵来自 Zpix，24px 关机文案来自思源黑体：需要先生成
`sim/fonts/font-zpix12.json` / `font-24.json`（`python3 sim/tools/font-small.py`，
字体源文件不随仓库分发，可从各字体上游获取，见 [第三方组件与字体](#第三方组件与字体)）。

### 5. 数据服务

- **设备快照出口**：`server/` 提供 `POST/GET /api/v1/snapshot` 与 `/health`，只用 Python 标准库；安装脚本为 `server/install.sh`（systemd 沙箱部署）。
- **数据聚合与推送**：`usage-hub/` 读取 `token-hub` 生成的快照，负责渲染设备包、蓝牙推送和推送云端；详见 `usage-hub/README.md`。
- 设备端默认服务器地址与只读 token 在 `firmware/main/app_config.h`，本地真实配置写在未入库的 `firmware/main/app_config.local.h`（可复制 `app_config.local.h.example`）；请勿把私有配置提交到仓库。

---

## 按键操作

只有三个键：**上**、**下**、**圆钮**。

| 场景 | 操作 |
| --- | --- |
| 看板三页 | 短按圆钮切换三页；短按下键进入当前页明细；长按下键立即刷新；长按圆钮打开/关闭系统菜单；上键暂不动作 |
| 明细页 | 短按圆钮切到下一张主页面并返回页层；短按上键返回当前主页面；长按下键刷新；长按圆钮打开/关闭系统菜单 |
| 系统菜单 | 上/下选择「Token 看板 / 系统设置」；圆钮确认；长按圆钮关闭 |
| 设置首页 | 上/下循环选择；圆钮切换数值或进入下一级；长按圆钮返回看板 |
| Wi-Fi 管理 | 上/下循环选择（含「添加新网络」）；圆钮打开「连接 / 删除」菜单或开始配网；长按任意键关闭操作菜单/返回设置 |
| 电源页 | 上/下选择「重启设备 / 关机」；圆钮执行；长按圆钮返回设置 |
| 配网页 | 长按圆钮放弃配网并返回看板 |
| 连接失败页 | 长按任意键重新配网 |
| 已关机 | 长按圆钮开机（电池供电时由硬件电源键唤醒；USB 供电时停在关机画面等待） |

---

## 省电与刷新策略

墨水屏本身不耗电，耗电的是「不停地醒来干活」。固件做了以下取舍：

| 项目 | 现在的做法 |
| --- | --- |
| 同步失败重试 | 1 → 2 → 4 → 8 → 10 分钟退避，成功后归零 |
| 开机连不上 Wi-Fi | 有凭据只尝试连接，不自动开热点；连不上进离线看板 |
| 密码错误 | 连续 3 次认证失败后停止自动重连，等用户修改网络 |
| 断线重连 | 2 → 4 → 8 → 16 → 32 → 60 秒退避，每 4 次才扫描一次周围 Wi-Fi |
| Wi-Fi 待机 | 平时停射频省电，仅在到点同步或手动刷新时唤醒，结束后立刻休眠；使用 `WIFI_PS_MAX_MODEM` |
| CPU 空闲 | 轻睡眠 + tickless idle，80/160MHz 调频；刷屏时由 EPD 驱动持有 PM 锁 |
| 按键轮询 | 40ms/次，消抖窗口 40ms；长按 1.5 秒 |
| 音频电源轨 | 平时关闭，I2C 访问时按需抬起，3 秒无访问自动放下 |
| NFC | 开机后立即关电（当前固件不用） |
| 灰阶帧缓冲 | 60KB 4bpp 帧放 PSRAM，不占内部 RAM |
| 刷新策略 | 真实变化像素 >35% 走全刷；其余走局刷，连续 8 次 / 累计 3 屏 / 包围框限制 / 30 分钟定期全刷控制残影；看板页使用 4 级灰阶局部带刷；菜单为预渲染 1bpp 遮罩 |
| 时钟刷新 | 10 分钟限频；按键/同步/切页时立即重画 |
| 配网热点 | 15 分钟无人提交自动关闭射频 |
| 电池保护 | 连续 2 分钟电量 ≤3% 关机；插电时不按虚高电压计算百分比；拔电 10 秒后重新估算 |

---

## 目录结构

```text
firmware/                      ESP-IDF 固件工程
  main/
    app_main.cc                主循环、按键状态机、刷屏策略、省电
    ui.cc                      所有界面绘制
    zx_draw.cc / zx_font_data.c 点阵绘制与字库
    zx_net.cc / zx_portal.cc   Wi-Fi 档案、连接/重连、快照拉取、配网热点
    zx_battery.cc              电量日志与睡眠统计
    app_config.h               公共默认配置（私有配置放 app_config.local.h，不入库）
  components/zectrix_epd/      墨水屏驱动（灰阶、局刷、PM 锁）
  components/zectrix_board/    板级外设（ADC、充电状态、RTC、音频、按键）
  docs/                        上游参考 Demo 的硬件/驱动文档（保留参考）
  README.md / README_zh.md     上游参考 Demo 说明（保留参考）
server/                        快照 HTTP 服务（service.py + install.sh）
usage-hub/                     快照渲染、蓝牙推送与云端推送
sim/host/                      主机端截图渲染器、1:1 像素预览
sim/tools/                     字库生成工具
sim/fonts/                     字库 JSON 源文件
docs/
  design/                      SVG 设计源文件
  screenshots/                 README 界面截图
  archive/                     历史文档、旧原型与旧脚本（仅存档，不再维护）
  RECOVERY_GUIDE.md            固件恢复指南
  TROUBLESHOOTING.md           编译/刷机问题排查
  ZECTRIX_NOTE4_QUICKSTART.md  硬件上手说明
backups/                       原厂固件备份（本地文件，不入库）
```

---

## 开源许可与版权

### 本项目

- 本项目新增的固件界面、控制逻辑、主机端工具、服务端脚本与文档：
  **MIT License**，Copyright (c) 2026 **zlaong**，见根目录 [`LICENSE`](LICENSE)。
- 本项目基于 **ZECTRIX NOTE4 Reference Demo** 二次开发；`firmware/`
  中的板级驱动、墨水屏驱动、画布与字库兜底等部分来自 Zectrix Lab 的开源参考工程，
  保留其 **MIT License**（Copyright (c) 2026 Zectrix Lab），见
  [`firmware/LICENSE`](firmware/LICENSE)。

### 第三方组件与字体

完整清单见 [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) 与
[`firmware/THIRD_PARTY_NOTICES.md`](firmware/THIRD_PARTY_NOTICES.md)，主要包括：

- **ESP-IDF / esp_codec_dev** — Espressif Systems，各自开源许可证（通过 ESP-IDF Component Manager 引入）
- **LVGL** — MIT License
- **QR Code generator library (qrcodegen)** — Project Nayuki，MIT License
- **字体点阵** — 思源黑体、Zpix、B612、Fusion Pixel、Ark Pixel、TRMNL16，均遵循各自开放字体许可证（多为 SIL Open Font License 1.1）

### 安全与免责声明

- 本项目为个人非官方项目，与 ZECTRIX 官方无关，不提供任何明示或暗示的保修。
- 刷写第三方固件存在风险；请先按 [固件恢复与备份](#固件恢复与备份) 备份原厂固件。
- 仓库内置的是占位数据服务地址与令牌；真实配置放在本地 `firmware/main/app_config.local.h`，请勿提交私有地址、令牌或 Wi-Fi 凭据。
- 原厂固件完整备份（`backups/`）仅用于个人设备恢复，不随本项目开源分发。

---

## 固件恢复与备份

- 原厂完整镜像（本地保留，不入库）：`backups/zectrix_note4_original_backup_20261008_123139.bin`（16MB）
- 恢复整片备份（会覆盖 NVS 中的 Wi-Fi 配置）：

  ```bash
  esptool.py --chip esp32s3 -p <串口> -b 460800 write_flash 0x0 <备份文件>
  ```

- 官方固件云平台：<https://iot.zectrix.com/>
- 详细步骤与注意事项见 [`docs/RECOVERY_GUIDE.md`](docs/RECOVERY_GUIDE.md)、[`docs/ZECTRIX_NOTE4_QUICKSTART.md`](docs/ZECTRIX_NOTE4_QUICKSTART.md)。

---

## 标签 / Topics

`esp32-s3` · `esp-idf` · `e-paper` · `ssd2683` · `zectrix-note4` · `token-usage` · `ai-cost` · `dashboard` · `mit-license`
