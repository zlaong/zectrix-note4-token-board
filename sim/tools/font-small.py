#!/usr/bin/env python3
"""
从思源黑体 OTF 生成 16 / 14 / 12px 三档 1bpp 点阵，给网页做「字号标尺」。

    python3 sim/tools/font-small.py

为什么要生成：固件现在只有原厂给的 16px 一档中文点阵。想知道 12px 在
1bpp 上还能不能读，只能真的二值化出来看，靠估没有意义。

输出：sim/fonts/font-16o.json / font-14.json / font-12.json
（16o = 同一 OTF 生成，用来校准：它和原厂 16px 的差距就是「生成器」本身的水分）
"""

import json
import os
from glob import glob

from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
LVGL = os.path.join(ROOT, "firmware/managed_components/lvgl__lvgl")
CJK_OTF = os.path.join(LVGL, "scripts/built_in_font/SourceHanSansSC-Normal.otf")
# 12px 点阵体（专为小字号设计），只用来对比「同一字号换字体」能不能救
ZPIX = os.path.join(os.path.dirname(__file__), "zpix.ttf")
# 缝合像素字体 12px（SIL OFL 1.1），专为小字号设计；mono 模式渲染，一个像素都不含糊
FUSION12 = os.path.join(os.path.dirname(__file__), "fusion-pixel-12.ttf")
# 方舟像素 12px（SIL OFL 1.1），同一套字形统一设计，覆盖我们全部 637 个字
ARK12 = os.path.join(os.path.dirname(__file__), "ark-pixel-12.ttf")

# 标尺上要出现的字：页面里真实用过的字 + 常用界面词
FIXED = (
    "今日用量月累计费用缓存率命中峰值小时明细设置刷新本约机器模型工具输入输出剩余同步"
    "数据停在更新于切页按圆钮等量万token亿日均最高单分钟版本连接信号强中弱"
)
PUNCT = "，。：、！？（）·—…“”‘’《》¥%+-–/"


def chars_to_render():
    found = set(FIXED) | set(PUNCT)
    # 认字范围：网页原型 + 固件界面源码。以前只扫网页，改成首页后
    # 「较昨日」只在 ui.cc 里出现，12px 表就漏了这个字。
    sources = glob(os.path.join(ROOT, "sim/fonts/*.html")) + glob(
        os.path.join(ROOT, "firmware/main/ui.cc"))
    for f in sources:
        with open(f, encoding="utf-8") as fh:
            for ch in fh.read():
                if "\u3400" <= ch <= "\u9fff":
                    found.add(ch)
    ascii_ = "".join(chr(c) for c in range(0x20, 0x7f))
    return ascii_ + "".join(sorted(found))


def render_size(size, chars, threshold, path=CJK_OTF, name=None, mono=False):
    font = ImageFont.truetype(path, size)
    if name in ("zpix", "fusion", "ark"):
        ascent, descent = font.getmetrics()
        line_height, base_line = ascent + descent, descent
    else:
        ascent = size - 2
        line_height, base_line = size, 2
    glyphs = {}

    for ch in chars:
        if ch == " ":
            adv = max(4, round(font.getlength(" ") or size * 0.35))
            glyphs[ch] = {"w": 1, "h": 1, "adv": adv * 16, "ox": 0, "oy": 0, "rows": ["0"]}
            continue

        pad = 8
        if mono:
            # 像素字体：直接画在 1bpp 画布上，不让 FreeType 做任何抗锯齿
            raw = Image.new("1", (size * 3 + pad * 2, size * 2 + pad * 2), 0)
            ImageDraw.Draw(raw).text((pad, pad + ascent), ch, font=font, fill=1, anchor="ls")
            img = raw.convert("L")
        else:
            img = Image.new("L", (size * 3 + pad * 2, size * 2 + pad * 2), 0)
            ImageDraw.Draw(img).text((pad, pad + ascent), ch, font=font, fill=255, anchor="ls")
        box = img.getbbox()
        if box is None:
            glyphs[ch] = {"w": 1, "h": 1, "adv": round(font.getlength(ch)) * 16,
                          "ox": 0, "oy": 0, "rows": ["0"]}
            continue

        x0, y0, x1, y1 = box
        w, h = x1 - x0, y1 - y0
        px = img.load()
        rows = []
        for y in range(y0, y1):
            rows.append("".join("1" if px[x, y] >= threshold * 255 else "0"
                                for x in range(x0, x1)))
        # 空行尾去掉不影响渲染，但体积小一半
        rows = [r.rstrip("0") or "0" for r in rows]
        adv = max(1, round(font.getlength(ch)))
        glyphs[ch] = {
            "w": w, "h": h, "adv": adv * 16, "ox": x0 - pad,
            "oy": ascent - h - (y0 - pad), "rows": rows,
        }

    return {
        "meta": {"source": name or "SourceHanSansSC-Normal.otf", "lineHeight": line_height,
                 "baseLine": base_line, "size": size, "count": len(glyphs), "icons": 0},
        "glyphs": glyphs,
    }


def main():
    chars = chars_to_render()
    jobs = [
        (16, "font-16o.json", 0.42, CJK_OTF, None),
        (20, "font-20.json", 0.42, CJK_OTF, None),
        (24, "font-24.json", 0.42, CJK_OTF, None),
        (14, "font-14.json", 0.40, CJK_OTF, None),
        (12, "font-12.json", 0.30, CJK_OTF, None),
    ]
    jobs = [j + (False,) for j in jobs]
    if os.path.exists(ZPIX):
        jobs.append((12, "font-zpix12.json", 0.30, ZPIX, "zpix", True))
    if os.path.exists(FUSION12):
        jobs.append((12, "font-fusion12.json", 0.50, FUSION12, "fusion", True))
    if os.path.exists(ARK12):
        jobs.append((12, "font-ark12.json", 0.50, ARK12, "ark", True))
    for size, name, thr, path, tag, mono in jobs:
        table = render_size(size, chars, thr, path, tag, mono)
        out = os.path.join(ROOT, "sim/fonts", name)
        with open(out, "w", encoding="utf-8") as f:
            json.dump(table, f, ensure_ascii=False, separators=(",", ":"))
        print(f"{name}: {size}px, {len(table['glyphs'])} glyphs, {os.path.getsize(out)//1024}KB")


if __name__ == "__main__":
    main()