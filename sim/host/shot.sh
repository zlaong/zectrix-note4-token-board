#!/usr/bin/env bash
# 一条命令出全套界面图：看板六屏 + 设置 / Wi-Fi / 配网 / 离线 / 开机等。
# 用的是固件里同一份 ui.cc + 字模，改完版式直接重跑，不用刷机。
set -euo pipefail
cd "$(dirname "$0")/../.."

FW=firmware
OUT=sim/host/out
mkdir -p "$OUT"

# 1. 拿一份最新的设备契约数据（和真机收到的是同一份）
node -e "
import('./usage-hub/src/device-contract.js').then(async m => {
  const fs = await import('node:fs');
  const path = process.env.HOME + '/.cache/zectrix-usage-hub/snapshot.json';
  const raw = JSON.parse(fs.readFileSync(path, 'utf8'));
  fs.writeFileSync('/tmp/device.json', JSON.stringify(m.toDeviceSnapshot(raw)));
});
"

# 2. JSON → C++ 初始化
python3 sim/host/gen_snapshot.py /tmp/device.json sim/host/host_snapshot.h

# 3. 编译并渲染
clang++ -std=c++17 -O1 -w \
  -I sim/host/stub -I sim/host -I "$FW/main" \
  -I "$FW/components/zectrix_demo_ui/include" \
  -I "$FW/components/zectrix_demo_ui/font" \
  -I "$FW/main/vendor" \
  sim/host/host_shot.cpp "$FW/main/ui.cc" "$FW/main/zx_draw.cc" \
  "$FW/main/zx_font_data.c" "$FW/components/zectrix_demo_ui/zectrix_canvas.cc" \
  "$FW/main/vendor/qrcodegen.c" -o sim/host/host_shot

./sim/host/host_shot "$OUT"
python3 sim/host/pnm2png.py "$OUT"
python3 sim/host/export_shots.py   # 同步到 docs/screenshots（README 引用）
