#!/usr/bin/env python3
"""
生成「字体标尺」用的样张点阵（只在调试固件里用，不进正式包）。

    python3 sim/tools/font-ruler.py

为什么做成图片而不是字库：这一轮只是想让人用眼睛挑字体，
不需要真的换字库。把每种候选按目标字号二值化成一张 1bpp 小图，
固件里直接贴到屏幕上，比接一套新的字库管线快得多，也零风险。

输出：firmware/main/zx_font_ruler.h
"""

import json
import os

from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OUT = os.path.join(ROOT, "firmware/main/zx_font_ruler.h")
LVGL = os.path.join(
    ROOT, "firmware/managed_components/lvgl__lvgl"
)
CJK_OTF = os.path.join(LVGL, "scripts/built_in_font/SourceHanSansSC-Normal.otf")
MONTSERRAT = os.path.join(LVGL, "scripts/built_in_font/Montserrat-Medium.ttf")
MONTSERRAT_BOLD = os.path.join(
    LVGL, "tests/src/test_files/fonts/Montserrat-Bold.ttf"
)

SAMPLE_CJK = "今日用量 缓存命中 87%"
SAMPLE_NUM = "2.74 7.81"   # ¥ 在现用数字字库里没有字模（固件是手画的），所以不参与对比


def render(text, font_path, size, threshold, width, height, baseline):
    """按给定字号渲染 → 按阈值落成 1bpp。threshold 是「多少墨才算黑」。"""
    img = Image.new("L", (width, height), 0)
    draw = ImageDraw.Draw(img)
    font = ImageFont.truetype(font_path, size)
    draw.text((0, baseline), text, font=font, fill=255, anchor="ls")

    rows = []
    box = img.getbbox()
    if box is not None:
        px = img.load()
        for y in range(height):
            line = []
            for x in range(width):
                line.append("1" if px[x, y] >= threshold * 255 else "0")
            rows.append("".join(line).rstrip("0") or "0")
    else:
        rows = ["0"] * height
    return rows


def pack(rows, width, height):
    """行字符串 → 按行打包的 MSB 优先位图（和固件里的字模格式一致）"""
    row_bytes = (width + 7) // 8
    out = bytearray(row_bytes * height)
    for y, line in enumerate(rows):
        for x, ch in enumerate(line):
            if ch != "1":
                continue
            out[y * row_bytes + (x >> 3)] |= 0x80 >> (x & 7)
    return row_bytes, out


def load_json_glyphs(name):
    with open(os.path.join(ROOT, "sim/fonts", name)) as f:
        return json.load(f)


def from_existing(text, table, line_height, base_line):
    """从现用点阵（网页用的那份 JSON）拼出一行样张，保证和真机逐像素一致。

    摆放规则照抄固件 BlitGlyph：
        y0 = top + (line_height - base_line) - h - oy
    """
    glyphs = table["glyphs"]
    width = 320
    rows = [["0"] * width for _ in range(line_height)]
    pen = 0
    for ch in text:
        g = glyphs.get(ch)
        if g is None:
            pen += 8
            continue
        y0 = (line_height - base_line) - g["h"] - g["oy"]
        for y in range(g["h"]):
            src = g["rows"][y]
            for x in range(g["w"]):
                if src[x] != "1":
                    continue
                yy = y0 + y
                xx = pen + g["ox"] + x
                if 0 <= yy < line_height and 0 <= xx < width:
                    rows[yy][xx] = "1"
        pen += round(g["adv"] / 16)
    return ["".join(r).rstrip("0") or "0" for r in rows]


def c_module(samples):
    """samples: [(tag, rows, width, height)] → C 数组"""
    parts = []
    for i, (tag, rows, width, height) in enumerate(samples):
        row_bytes, bits = pack(rows, width, height)
        body = ",\n    ".join(
            ", ".join("0x%02x" % b for b in bits[k : k + 16])
            for k in range(0, len(bits), 16)
        )
        parts.append(
            f"/* {tag} */\nstatic const uint8_t kSample{i}[] = {{\n    {body}\n}};"
        )
    entries = ",\n".join(
        f'    {{"{tag}", kSample{i}, {w}, {h}}}'
        for i, (tag, rows, w, h) in enumerate(samples)
    )
    return "\n".join(parts) + "\n\nstatic const ZxRulerSample kRulerSamples[] = {\n" + entries + "\n};\n"


def main():
    lines = [
        "// 由 sim/tools/font-ruler.py 生成，仅供调试固件使用。",
        "#pragma once",
        "",
        "#include <stdint.h>",
        "",
        "typedef struct {",
        "    const char* tag;",
        "    const uint8_t* bits;",
        "    int w, h;",
        "} ZxRulerSample;",
        "",
    ]

    cjk16 = load_json_glyphs("font-16.json")
    num48 = load_json_glyphs("digits.json")["48"]

    samples = []
    meta = cjk16["meta"]
    # ① 现用：原厂思源黑体 Regular 16px
    samples.append(
        ("A  16px  now", from_existing(SAMPLE_CJK, cjk16, meta["lineHeight"], meta["baseLine"]),
         320, meta["lineHeight"])
    )
    # ② 同尺寸但把笔画补粗（阈值 0.35）：行高不变，只求字更结实
    rows = render(SAMPLE_CJK, CJK_OTF, 16, 0.35, 320, 16, 14)
    samples.append(("B  16px  bold", rows, 320, 16))
    # ③④ 大一号 / 大两号：笔画变成 2px，台阶自然不明显（要重排版面）
    for tag, size in (("C  18px", 18), ("D  20px", 20)):
        rows = render(SAMPLE_CJK, CJK_OTF, size, 0.42, 320, size, size - 2)
        samples.append((tag, rows, 320, size))

    # 数字：现用 Montserrat 48 vs 思源数字 vs Montserrat 加粗
    samples.append(
        ("E  48px  now",
         from_existing(SAMPLE_NUM, num48, num48["lineHeight"], num48["baseLine"]),
         320, num48["lineHeight"])
    )
    samples.append(
        ("F  48px  sans", render(SAMPLE_NUM, CJK_OTF, 48, 0.45, 320, 52, 43), 320, 52)
    )
    samples.append(
        ("G  48px  bold", render(SAMPLE_NUM, MONTSERRAT_BOLD, 48, 0.40, 320, 52, 43), 320, 52)
    )

    with open(OUT, "w") as f:
        f.write("\n".join(lines) + c_module(samples))
    print("wrote", OUT, "samples:", len(samples))


if __name__ == "__main__":
    main()