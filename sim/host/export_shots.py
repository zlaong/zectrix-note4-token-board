#!/usr/bin/env python3
"""把 host_shot 渲出的界面图放进 docs/screenshots（README 引用这里）。

流程只有两步：
    ./sim/host/host_shot sim/host/out   # 渲染
    python3 sim/host/pnm2png.py sim/host/out
    python3 sim/host/export_shots.py    # 导出给 README

为什么单独挑一版：host_shot 会同时出灰阶（.png）和 1bpp（.bw.png）两份，
README 里统一用灰阶那份 —— 和真机上「全刷」看到的效果一致。
"""
import os
import shutil
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
SRC = os.path.join(ROOT, "sim", "host", "out")
DST = os.path.join(ROOT, "docs", "screenshots")

# 与 host_shot.cpp 里的顺序一一对应；这里只列要进 README 的屏
SHOTS = [
    "01-boot",
    "02-today",
    "03-today-detail",
    "04-month",
    "05-month-detail",
    "06-models",
    "07-models-detail",
    "08-settings",
    "09-wifi-list",
    "10-wifi-menu",
    "11-drawer",
    "12-tip",
    "13-about",
    "14-offline",
    "15-prov",
    "16-prov-failed",
    "17-connecting",
    "18-failed",
    "19-battery",
    "20-power",
    "21-shutdown",
]

# 暗黑皮肤预览（host_shot 额外输出的 -dark 版本）
DARK_SHOTS = [
    "02-today",
    "04-month",
    "06-models",
    "08-settings",
    "08b-settings-page2",
    "11-drawer",
    "17-connecting",
    "20-power",
]


def main() -> int:
    os.makedirs(DST, exist_ok=True)
    missing = []
    for name in SHOTS:
        src = os.path.join(SRC, f"{name}.png")
        if not os.path.exists(src):
            missing.append(name)
            continue
        shutil.copyfile(src, os.path.join(DST, f"{name}.png"))
        print(f"✓ docs/screenshots/{name}.png")
    dark_dst = os.path.join(DST, "dark")
    os.makedirs(dark_dst, exist_ok=True)
    for name in DARK_SHOTS:
        src = os.path.join(SRC, f"{name}-dark.png")
        if os.path.exists(src):
            shutil.copyfile(src, os.path.join(dark_dst, f"{name}.png"))
            print(f"✓ docs/screenshots/dark/{name}.png")
        else:
            missing.append(f"{name}-dark")
    if missing:
        print(f"⚠ 还没渲染：{', '.join(missing)}", file=sys.stderr)
        print("  → 先跑 ./sim/host/host_shot sim/host/out && python3 sim/host/pnm2png.py sim/host/out", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())