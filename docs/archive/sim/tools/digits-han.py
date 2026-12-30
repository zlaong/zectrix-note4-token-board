#!/usr/bin/env python3
"""
大号数字也用思源：40/26/36/22（以及 48/32）都从同一份 OTF 出点阵。

    python3 sim/tools/digits-han.py

为什么不用 Montserrat：设备上原来那两档数字是 LVGL 自带的 Montserrat，
和中文不是一家；既然定了「12px 用点阵、16px 以上全用思源」，
数字也得跟着思源，否则一屏两种字形。

输出：sim/web/digits-han.json（键是字号，值同 digits.json 的单档结构）
"""

import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import importlib.util

_spec = importlib.util.spec_from_file_location(
    "font_small", os.path.join(os.path.dirname(os.path.abspath(__file__)), "font-small.py"))
_fs = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_fs)
CJK_OTF, render_size = _fs.CJK_OTF, _fs.render_size

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
CHARS = "0123456789.,%¥/:+-"

SIZES = (22, 26, 32, 36, 40, 48)


def main():
    out = {}
    for size in SIZES:
        table = render_size(size, CHARS, 0.42, CJK_OTF, None, False)
        out[str(size)] = {"meta": table["meta"], "glyphs": table["glyphs"]}
    path = os.path.join(ROOT, "sim/web/digits-han.json")
    with open(path, "w", encoding="utf-8") as f:
        json.dump(out, f, ensure_ascii=False, separators=(",", ":"))
    print("wrote", path, f"{os.path.getsize(path) // 1024}KB")


if __name__ == "__main__":
    main()