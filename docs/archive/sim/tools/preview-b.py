#!/usr/bin/env python3
"""
B 方案首页样张（反白圆角分区标题条）。

    python3 sim/tools/preview-b.py

和固件 main/ui.cc 的 BoardApp 用同一套坐标，改版式先在这里看，再往 C 里抄，
避免刷一次机才能看到一个像素错位。
"""

import os
import sys
from math import sqrt


def lround(v):
    return int(v + 0.5) if v >= 0 else -int(-v + 0.5)

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from PIL import Image  # noqa: E402
import preview as P  # noqa: E402

W, H = P.W, P.H
M, RIGHT = 12, 388


def load(name):
    return P.load(name)


def fill_round(img, x, y, w, h, r, black=True):
    """和固件 ZxFillRoundRect 同一套整数算法"""
    px = img.load()
    for row in range(h):
        dy = min(row + 0.5, h - row - 0.5)
        inset = 0
        if r > 0 and dy < r:
            t = r - dy
            inset = lround(r - sqrt(max(0.0, 1.0 * r * r - t * t)))
        for xx in range(x + inset, x + w - inset):
            if 0 <= xx < W and 0 <= y + row < H:
                px[xx, y + row] = 0 if black else 1


def stroke_round(img, x, y, w, h, r, thickness=1):
    fill_round(img, x, y, w, h, r, True)
    fill_round(img, x + thickness, y + thickness, w - thickness * 2, h - thickness * 2,
               max(0, r - thickness), False)


def bar_text(img, t, x, top, s, align="left", white=True):
    """白字：在 1bpp 里就是直接把像素写成纸色"""
    tmp = Image.new("1", (W, H), 1)
    P.draw_text(tmp, t, x, top, s, align)
    px, tx = img.load(), tmp.load()
    for yy in range(H):
        for xx in range(W):
            if tx[xx, yy] == 0:
                px[xx, yy] = 1 if white else 0


def text_ink_bottom(img, t, x, bottom, s, align="left"):
    """让墨迹底边落在 bottom 上（和 ZxTextInk 一致）"""
    lh, bl = t["meta"]["lineHeight"], t["meta"]["baseLine"]
    lowest = -10000
    for ch in s:
        g = t["glyphs"].get(ch)
        if not g:
            continue
        ink = g["h"] - 1
        for i in range(g["h"] - 1, -1, -1):
            if "1" in g["rows"][i]:
                ink = i
                break
        y = (lh - bl) - g["h"] - g["oy"] + ink
        lowest = max(lowest, y)
    if lowest == -10000:
        return
    P.draw_text(img, t, x, bottom - lowest, s, align)


BAYER4 = [[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]


def dither_ink(x, y, level):
    """和固件 DitherInk 同一套整数判据"""
    if level <= 0:
        return True
    if level >= 15:
        return False
    return (15 - level) * 32 > 15 * (2 * BAYER4[y & 3][x & 3] + 1)


def draw_shaded_digits(img, t, x, bottom, s):
    """按 4bpp 覆盖度落点，再用 Bayer 摊成黑白：数字边缘才有「灰」"""
    px = img.load()
    pen = x
    for ch in s:
        g = t["glyphs"].get(ch)
        if not g:
            pen += 8
            continue
        top = bottom - g["h"] + 1
        for yy in range(g["h"]):
            row = g["g"][yy]
            for xx in range(g["w"]):
                lv = int(row[xx], 16) if xx < len(row) else 15
                X, Y = pen + g["ox"] + xx, top + yy
                if 0 <= X < W and 0 <= Y < H and dither_ink(X, Y, lv):
                    px[X, Y] = 0
        pen += round(g["adv"] / 16)
    return pen - x


def shaded_width(t, s):
    return sum(round(t["glyphs"][c]["adv"] / 16) for c in s if c in t["glyphs"])


def render(data, hero_size="48", hero_bottom=94):
    p12 = load("font-zpix12.json")
    t16 = load("font-16.json")
    dh = load("digits-b612.json")
    d22, d36 = dh["22"], dh[hero_size]

    img = Image.new("1", (W, H), 1)
    px = img.load()

    # ── 状态栏（12px 点阵）───────────────────────────────
    d = data["now"] if "now" in data else None
    import datetime
    now = datetime.datetime.now()
    wk = "日一二三四五六"
    date = f"{now.month}/{now.day} 周{wk[(now.weekday() + 1) % 7]}"
    P.draw_text(img, p12, 14, 5, date)

    x = 14 + P.text_width(p12, date) + 10
    for i in range(3):
        if i == 0:
            for yy in range(8, 15):
                for xx in range(x, x + 7):
                    px[xx, yy] = 0
        else:
            stroke_round(img, x, 8, 7, 7, 1)
        x += 12

    P.draw_text(img, p12, 356, 5, f"{now.hour:02d}:{now.minute:02d}", "right")
    # 电池：16px 图标（原厂码位 U+E901 满格）
    P.draw_text(img, t16, 366, 4, "\ue901")
    P.hline(img, 25)

    # ── 01 今日用量 ──────────────────────────────────
    fill_round(img, 12, 30, 376, 22, 6)
    bar_text(img, t16, 20, 33, "01 今日用量")
    month = data["month"]["total"]
    bar_text(img, p12, 380, 35, f"月累计 {P.fmt_tokens(month)}", "right")

    t = data["today"]
    if t["total"] >= 1e8:
        hero, unit = f"{t['total'] / 1e8:.2f}", "亿 token"
    else:
        hero, unit = f"{t['total'] / 1e4:.1f}", "万 token"
    hw = P.draw_digits(img, d36, 14, hero_bottom, hero)
    text_ink_bottom(img, p12, 14 + hw + 8, 91, unit)

    side = t.get("cache", 0) + t.get("input", 0)
    hit = lround(t["cache"] / side * 100) if side else 0
    days = data["month"]["days"]
    idx = next((i for i, v in enumerate(days) if v["d"] == now.day), len(days))
    if idx > 0 and days[idx - 1]["t"] > 0:
        delta = lround((t["total"] - days[idx - 1]["t"]) / days[idx - 1]["t"] * 100)
        P.draw_text(img, p12, 14, 100, f"缓存率 {hit}% \u00b7 较昨日 {delta:+d}%")
    else:
        P.draw_text(img, p12, 14, 100, f"缓存率 {hit}%")

    P.draw_text(img, p12, RIGHT, 56, "API 估值", "right")
    money = f"\u00a5{t['cost']:.2f}"
    P.draw_digits(img, d22, RIGHT - P.digit_width(d22, money), 94, money)
    mc = lround(data["month"]["cost"])
    P.draw_text(img, p12, RIGHT, 100, f"本月 \u00a5{mc:,}", "right")

    # ── 02 小时用量 ──────────────────────────────────
    fill_round(img, 12, 124, 376, 22, 6)
    bar_text(img, t16, 20, 127, "02 小时用量")
    peak = data["peak"]
    peak_lab = f"峰值 {peak['hour']:02d}:00 · {P.fmt_tokens(peak['total'])}"
    bar_text(img, p12, 380, 129, peak_lab, "right")

    hourly = data["hourly"]
    peak_val = max(1, max(hourly))
    mean = sum(hourly) / 24
    left, right, bottom, max_h = 14, 386, 240, 76
    mean_y = lround(bottom - mean / peak_val * max_h)

    for xx in range(left, right, 7):
        for k in range(min(4, right - xx)):
            px[xx + k, mean_y] = 0
    P.draw_text(img, p12, right, mean_y - 18, f"均值 {P.fmt_tokens(mean)}/h", "right")

    def dither_rect(x, y, w, h, level):
        for yy in range(y, y + h):
            for xx in range(x, x + w):
                if 0 <= xx < W and 0 <= yy < H and dither_ink(xx, yy, level):
                    px[xx, yy] = 0

    def bar_width(ratio, slot):
        base = max(2, lround(slot * 0.62))
        if ratio > 0.75:
            return base + 3
        if ratio > 0.50:
            return base + 1
        if ratio > 0.25:
            return base
        return max(2, base - 2)

    slot = (right - left) / 24
    bw = max(2, lround(slot * 0.62))
    for i, v in enumerate(hourly):
        ratio = v / peak_val if peak_val else 0
        w = max(2, bw - 3) if v <= 0 else bar_width(ratio, int(slot))
        bx = lround(left + i * slot + (slot - w) / 2)
        if v <= 0:
            for yy in range(bottom - 1, bottom + 1):
                for xx in range(bx, bx + w):
                    px[xx, yy] = 0
            continue
        bh = max(3, lround(ratio * max_h))
        for yy in range(bottom - bh + 1, bottom + 1):
            for xx in range(bx, bx + w):
                px[xx, yy] = 0
        if i == peak["hour"]:
            cx = bx + w // 2
            for k in range(3):
                for xx in range(cx - (3 - k), cx + (3 - k) + 1):
                    px[xx, bottom - bh - 3 + k] = 0

    P.hline(img, bottom + 2, left, right + 1)
    for hr, lab in ((0, "00"), (6, "06"), (12, "12"), (18, "18"), (23, "23")):
        cx = right if hr == 23 else lround(left + hr * slot + slot / 2)
        P.draw_text(img, p12, cx, 245, lab, "right" if hr == 23 else "center")

    # ── 底栏 ────────────────────────────────────────
    P.hline(img, 271)
    P.draw_text(img, p12, 14, 277, "侧键: 切页 (1/3)")
    P.draw_text(img, p12, RIGHT - 7, 277, "按圆钮: 构成明细", "right")
    # 「›」不在点阵字库里，手画一个 3×5 的箭头
    for ox, oy in ((0, 0), (1, 1), (2, 2), (1, 3), (0, 4)):
        px[RIGHT - 5 + ox, 278 + oy] = 0
    return img


def main():
    data = P.fetch()
    size = sys.argv[1] if len(sys.argv) > 1 else "48"
    bottom = int(sys.argv[2]) if len(sys.argv) > 2 else 94
    img = render(data, size, bottom)
    out = os.path.join(P.OUT, "preview-b.png")
    img.convert("L").resize((W * 2, H * 2), Image.NEAREST).save(out)
    print("wrote", out)


if __name__ == "__main__":
    main()