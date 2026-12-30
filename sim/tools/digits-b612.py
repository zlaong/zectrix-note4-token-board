#!/usr/bin/env python3
"""
大号数字专用字体：B612（Airbus 座舱屏字体，SIL OFL 1.1）。

    python3 sim/tools/digits-b612.py

为什么数字要单独一套：中文用思源，但思源的数字是给连续文本排的，
48px 二值化后 4 的斜笔、8 的两个圆各切成三四级台阶，屏幕上就是「锯齿」。
B612 是给低分辨率舱内显示屏设计的，字形本身就刻意简化
（4 的斜笔更平、8 的碗更方），同样二值化后台阶明显更少。

每个字形同时出两份：
  rows —— 1bpp（'0'/'1'），局刷和黑白全刷用
  g    —— 4bpp 覆盖度（十六进制字符，0=墨 15=纸），灰阶海报用
两份都从同一张灰度光栅化图导出，所以形状一定对得上。

输出：sim/fonts/digits-b612.json
"""

import json
import os

from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
OUT = os.path.join(ROOT, "sim/fonts/digits-b612.json")

REGULAR = os.path.join(HERE, "B612-Regular.ttf")

CHARS = "0123456789.,%¥:+-/"

# 字号 → (字体文件, 1bpp 阈值)
SPECS = {
    22: (REGULAR, 0.40),
    32: (REGULAR, 0.45),
    48: (REGULAR, 0.45),
}

HEX = "0123456789abcdef"


def render(size, path, threshold):
    """逐字光栅化，同时导出 1bpp 和 4bpp 两份点阵"""
    font = ImageFont.truetype(path, size)
    ascent, descent = font.getmetrics()
    line_height = ascent + descent

    glyphs = {}
    for ch in CHARS:
        box = font.getbbox(ch, anchor="ls")
        w = max(1, box[2] - box[0])
        h = max(1, box[3] - box[1])

        canvas = Image.new("L", (w + 4, h + 4), 0)
        ImageDraw.Draw(canvas).text((2 - box[0], 2 - box[1]), ch, font=font, fill=255,
                                    anchor="ls")

        # 先算 4bpp 覆盖度（0=墨 15=纸），再按阈值切 1bpp
        levels = []
        for y in range(canvas.height):
            row = []
            for x in range(canvas.width):
                v = canvas.getpixel((x, y))
                row.append(15 - round(v / 255 * 15))
            levels.append(row)

        cut = round((1 - threshold) * 15)   # 覆盖度到这个值以上算墨
        bits = [[1 if levels[y][x] <= cut else 0
                 for x in range(canvas.width)] for y in range(canvas.height)]

        # 上下左右的空白统一裁掉，ox 记下横向补偿
        top, bottom = 0, len(bits)
        while top < bottom and 1 not in bits[top]:
            top += 1
        while bottom > top and 1 not in bits[bottom - 1]:
            bottom -= 1
        if top == bottom:
            continue
        left_pad = min(r.index(1) if 1 in r else len(r) for r in bits[top:bottom])
        levels = levels[top:bottom]
        bits = bits[top:bottom]

        rows, grows = [], []
        for b_row, l_row in zip(bits, levels):
            b_cut = b_row[left_pad:]
            l_cut = l_row[left_pad:]
            while b_cut and b_cut[-1] == 0:
                b_cut.pop()
                l_cut.pop()
            if not b_cut:
                b_cut, l_cut = [0], [15]
            rows.append("".join("1" if v else "0" for v in b_cut))
            grows.append("".join(HEX[v] for v in l_cut))

        glyphs[ch] = {
            "w": max(len(r) for r in rows),
            "h": len(rows),
            "adv": round(font.getlength(ch) * 16),
            "ox": box[0] - 2 + left_pad,
            "oy": 0,
            "rows": rows,
            "g": grows,
        }

    return {
        "meta": {
            "source": os.path.basename(path),
            "lineHeight": line_height,
            "baseLine": descent,
            "size": size,
            "count": len(glyphs),
        },
        "glyphs": glyphs,
    }


def main():
    out = {}
    for size, (path, thr) in SPECS.items():
        out[str(size)] = render(size, path, thr)
        print(f"  {size}px {os.path.basename(path)} thr {thr} → {len(out[str(size)]['glyphs'])} 字")
    with open(OUT, "w", encoding="utf-8") as f:
        json.dump(out, f, ensure_ascii=False, separators=(",", ":"))
    print("wrote", OUT, f"{os.path.getsize(OUT) // 1024}KB")


if __name__ == "__main__":
    main()