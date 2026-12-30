#!/usr/bin/env python3
"""
用 Python 直接画 400×300 的页面样张（浏览器不可用时也能出图）。

    python3 sim/tools/preview.py            # 出 v2 首页（小字层 = 方舟像素 12）
    python3 sim/tools/preview.py --small 14 # 小字层换思源 14

数据从本地预览服务 /api/v1/snapshot 取，画完写到 sim/out/preview-*.png。
渲染规则和网页/固件完全一致：字模 JSON 逐像素落点，不做抗锯齿。
"""

import json
import os
import sys
import urllib.request

from PIL import Image

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
WEB = os.path.join(ROOT, "sim/web")
OUT = os.path.join(ROOT, "sim/out")

W, H = 400, 300


def load(name):
    with open(os.path.join(WEB, name)) as f:
        return json.load(f)


def text_width(t, s):
    w = 0
    for ch in s:
        g = t["glyphs"].get(ch)
        w += round(g["adv"] / 16) if g else 6
    return w


def draw_text(img, t, x, top, s, align="left"):
    px = img.load()
    lh, bl = t["meta"]["lineHeight"], t["meta"]["baseLine"]
    pen = x - text_width(t, s) if align == "right" else x
    if align == "center":
        pen = x - round(text_width(t, s) / 2)
    for ch in s:
        g = t["glyphs"].get(ch)
        if not g:
            continue
        y0 = top + (lh - bl) - g["h"] - g["oy"]
        for yy, row in enumerate(g["rows"]):
            for xx in range(g["w"]):
                if xx < len(row) and row[xx] == "1":
                    X, Y = pen + g["ox"] + xx, y0 + yy
                    if 0 <= X < W and 0 <= Y < H:
                        px[X, Y] = 0
        pen += round(g["adv"] / 16)


def draw_digits(img, t, x, bottom, s):
    px = img.load()
    pen = x
    for ch in s:
        g = t["glyphs"].get(ch)
        if not g:
            pen += 8
            continue
        top = bottom - g["h"] + 1
        for yy, row in enumerate(g["rows"]):
            for xx in range(g["w"]):
                if xx < len(row) and row[xx] == "1":
                    X, Y = pen + g["ox"] + xx, top + yy
                    if 0 <= X < W and 0 <= Y < H:
                        px[X, Y] = 0
        pen += round(g["adv"] / 16)
    return pen - x


def digit_width(t, s):
    w = 0
    for ch in s:
        g = t["glyphs"].get(ch)
        w += round(g["adv"] / 16) if g else 8
    return w


def hline(img, y, x0=12, x1=388):
    px = img.load()
    for x in range(x0, x1):
        if 0 <= x < W and 0 <= y < H:
            px[x, y] = 0


def draw_yen(img, x, bottom, h):
    px = img.load()
    wd = 17
    top = bottom - h + 1
    mid = top + round(h * 0.44)
    arm = max(2, mid - top)
    for i in range(arm):
        y = top + i
        dx = round(i * (wd - 4) / (2 * arm))
        for k in range(3):
            for X in (x + dx + k, x + wd - 3 - dx + k):
                if 0 <= X < W and 0 <= Y_OK(y):
                    px[X, y] = 0
    for y in range(mid, bottom + 1):
        for k in range(3):
            X = x + round(wd / 2) - 1 + k
            if 0 <= X < W and 0 <= y < H:
                px[X, y] = 0
    for yy in (mid + 2, mid + 3, mid + 6, mid + 7):
        for X in range(x, x + wd):
            if 0 <= X < W and 0 <= yy < H:
                px[X, yy] = 0


def Y_OK(y):
    return True


def fmt_tokens(n):
    if n >= 1e8:
        return f"{n / 1e8:.2f}亿"
    if n >= 1e4:
        return f"{n / 1e4:.0f}万"
    return str(round(n))


def fetch():
    with urllib.request.urlopen("http://127.0.0.1:8791/api/v1/snapshot", timeout=10) as r:
        return json.load(r)


def main():
    small_name = "font-ark12.json"
    if "--small" in sys.argv:
        v = sys.argv[sys.argv.index("--small") + 1]
        small_name = {"14": "font-14.json", "12": "font-12.json",
                      "zpix": "font-zpix12.json", "ark": "font-ark12.json"}[v]

    t16 = load("font-16o.json")
    t14 = load("font-14.json")
    small = load(small_name)
    digits = load("digits.json")
    d48, d32 = digits["48"], digits["32"]
    data = fetch()

    img = Image.new("1", (W, H), 1)
    px = img.load()

    import datetime
    d = datetime.datetime.now()
    weekday = "日一二三四五六"[d.isoweekday() % 7]
    date_text = f"{d.month}/{d.day} 周{weekday}"
    draw_text(img, t16, 12, 5, date_text)

    x = 12 + text_width(t16, date_text) + 10
    for i in range(3):
        if i == 0:
            for yy in range(10, 17):
                for xx in range(x, x + 7):
                    px[xx, yy] = 0
        else:
            for xx in range(x, x + 7):
                px[xx, 10] = 0
                px[xx, 16] = 0
            for yy in range(10, 17):
                px[x, yy] = 0
                px[x + 6, yy] = 0
        x += 12

    draw_text(img, t16, 388, 5, f"{d.hour:02d}:{d.minute:02d}", "right")
    hline(img, 28, 0, 400)

    def head(y, title, right):
        for yy in range(y, y + 16):
            for xx in range(12, 17):
                px[xx, yy] = 0
        draw_text(img, t16, 23, y, title)   # 16px：14px 在 1bpp 上会断笔
        if right:
            draw_text(img, t16, 388, y, right, "right")
        hline(img, y + 20)

    t = data["today"]
    head(34, "今日用量", f"月总 {fmt_tokens(data['month']['total'])}")

    hero = f"{t['total'] / 1e4:.0f}" if t["total"] < 1e8 else f"{t['total'] / 1e8:.2f}"
    unit = "万" if t["total"] < 1e8 else "亿"
    hw = draw_digits(img, d48, 12, 103, hero)
    draw_text(img, t16, 12 + hw + 6, 87, unit)

    side = (t.get("cache") or 0) + (t.get("input") or 0)
    hit = round(t["cache"] / side * 100) if side else 0
    draw_text(img, small, 12, 108, f"缓存 {hit}%")

    draw_text(img, small, 388, 60, "API 估值", "right")
    md = f"{t['cost']:.2f}"
    mw = digit_width(d32, md)
    draw_yen(img, 388 - mw - 17 - 3, 103, d32["glyphs"]["0"]["h"])
    draw_digits(img, d32, 388 - mw, 103, md)
    draw_text(img, small, 388, 108, f"月 ¥{round(data['month']['cost'])}", "right")

    peak = data["peak"]
    head(126, "小时分布",
         f"峰 {peak['hour']:02d}:00 · {fmt_tokens(peak['total'])}")

    left, right = 12, 388
    slot = (right - left) / 24
    bottom, max_h = 244, 74
    peak_val = max(1, *data["hourly"])
    mean = sum(data["hourly"]) / 24
    mean_y = round(bottom - mean / peak_val * max_h)

    dash_x = left
    while dash_x < right:
        for k in range(4):
            if dash_x + k < W:
                px[dash_x + k, mean_y] = 0
        dash_x += 7
    draw_text(img, small, right, mean_y - 18, f"均 {fmt_tokens(mean)}", "right")

    for i, v in enumerate(data["hourly"]):
        bw = max(2, round(slot * 0.62))
        bx = round(left + i * slot + (slot - bw) / 2)
        if not v:
            for yy in range(bottom - 2, bottom):
                for xx in range(bx, bx + bw):
                    px[xx, yy] = 0
            continue
        bh = max(3, round(v / peak_val * max_h))
        for yy in range(bottom - bh, bottom):
            for xx in range(bx, bx + bw):
                px[xx, yy] = 0
        if i == peak["hour"]:
            # 峰值三角：倒三角，尖朝下压在柱顶
            cx = bx + bw // 2
            for k in range(3):
                for xx in range(cx - (3 - k), cx + (3 - k) + 1):
                    yy = bottom - bh - 4 + k
                    if 0 <= xx < W and 0 <= yy < H:
                        px[xx, yy] = 0

    hline(img, bottom, left, right)
    for hr, lab in ((0, "00"), (6, "06"), (12, "12"), (18, "18"), (23, "23")):
        if hr == 23:
            draw_text(img, small, right, 252, lab, "right")
        else:
            draw_text(img, small, left + hr * slot + slot / 2, 252, lab, "center")

    hline(img, 272)
    draw_text(img, small, 12, 278, "侧键 切页 1/3")
    draw_text(img, small, 388, 278, "圆钮 明细 ›", "right")

    os.makedirs(OUT, exist_ok=True)
    tag = os.path.basename(small_name).replace("font-", "").replace(".json", "")
    path = os.path.join(OUT, f"preview-{tag}.png")
    img.save(path)
    print("wrote", path)


if __name__ == "__main__":
    main()