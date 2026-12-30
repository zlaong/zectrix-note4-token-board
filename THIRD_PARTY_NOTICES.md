# Third-Party Notices / 第三方组件与字体说明

本项目（除另有说明外）以 MIT License 开源。以下上游项目、组件、字体和
工具保留各自的许可证；使用、修改或再分发时请遵守对应条款。

## 上游硬件参考工程

- **ZECTRIX NOTE4 Reference Demo** — Copyright (c) 2026 Zectrix Lab，
  MIT License。`firmware/components/zectrix_epd/`、
  `zectrix_board/`、`zectrix_demo_ui/` 等内容基于该参考工程；原文见
  `firmware/LICENSE` 与
  `firmware/THIRD_PARTY_NOTICES.md`。

## 开发框架与库

- **ESP-IDF** — Espressif Systems，Apache License 2.0。作为编译依赖使用，
  不随本仓库复制；第三方组件由 ESP-IDF Component Manager 按
  `firmware/dependencies.lock` 下载。
- **esp_codec_dev** — Espressif Systems，随 Component Manager 下载，
  许可证见 `managed_components/espressif__esp_codec_dev/LICENSE`。
- **LVGL** — LVGL Kft.，MIT License（通过 ESP-IDF Component Manager 引入，
  主固件仅使用其字模兜底接口）。
- **QR Code generator library（qrcodegen）** — Project Nayuki，MIT License。
  源码位于 `firmware/main/vendor/qrcodegen.{c,h}`，上游：
  <https://www.nayuki.io/page/qr-code-generator-library>。

## 字体与派生点阵

以下字体的位图被裁切并转换为固件点阵；字体源文件多数不随仓库分发，
需要重新生成字库时请从各自上游获取并遵守其许可证。

- **Source Han Sans SC / 思源黑体** — Adobe，SIL Open Font License 1.1。
  用于 16px / 24px 中文点阵及 LVGL 字模兜底（`components/xiaozhi_fonts/`）。
- **Zpix（最像素）** — SolidZORO，SIL Open Font License 1.1（以上游仓库
  为准）。用于 12px 点阵字。
- **B612** — Airbus，SIL Open Font License 1.1。用于 22 / 32 / 48px 数字，
  许可证副本见 `sim/tools/B612-OFL.txt`。
- **Fusion Pixel / 缝合像素字体** — TakWolf，SIL Open Font License 1.1
  （字体实验对比用，许可证见 `sim/tools/fusion-pixel-OFL.txt`）。
- **Ark Pixel / 方舟像素字体** — TakWolf，SIL Open Font License 1.1
  （字体实验对比用，以上游仓库为准）。
- **TRMNL16 Regular** — Heavyweight Digital Type Foundry，SIL Open Font
  License 1.1。用于上游参考 Demo 的 ASCII 点阵，许可证副本见
  `firmware/licenses/TRMNL_FONT_LICENSE.txt`。

## 演示素材

`firmware/main/assets/` 中的灯塔、雪路、山景等位图来自
ZECTRIX NOTE4 参考 Demo，遵循其 MIT License（Copyright (c) 2026 Zectrix Lab）。

## 未随仓库分发的内容

- `backups/` 下的原厂固件完整镜像仅用于个人设备恢复，未纳入版本控制，
  也不随本项目再分发。
- `sim/tools/*.ttf` 中的字体源文件、`managed_components/` 与
  `firmware/build/` 等本地依赖/构建产物均未纳入版本控制。
