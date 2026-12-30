#!/usr/bin/env python3
"""把固件/网页的状态栏按字模几何画成 PNG，用来核对对齐。

几何规则和 zx_draw.cc / index.html 完全一致：
  墨迹顶 = top + (lineHeight - baseLine) - h - oy
  ZxGlyphIcon(x, y)      → 图标外框左上角落在 (x, y)
  ZxGlyphIconRight(r, y) → 图标外框右边贴在 r 上
"""
import json
import sys
from PIL import Image

ROOT = __file__.rsplit('/sim/tools/', 1)[0]
FONT = json.load(open(ROOT + '/sim/web/font-16.json'))
LINE_H, BASE_LINE = 16, 2
W, H = 400, 24
M = 12
RIGHT = W - M
BATTERY = ['\ue901', '\ue902', '\ue903', '\ue904', '\ue905']
CHARGING = '\ue90c'
WIFI = '\ue90e'


def glyph(ch):
    return FONT['glyphs'].get(ch)


def text_width(s):
    return round(sum(glyph(c)['adv'] / 16 for c in s if glyph(c)))


def draw_text(px, x, top, s):
    pen = x
    for ch in s:
        g = glyph(ch)
        if not g:
            pen += 8
            continue
        y0 = top + (LINE_H - BASE_LINE) - g['h'] - g['oy']
        for r, row in enumerate(g['rows']):
            for c, bit in enumerate(row):
                if bit == '1':
                    px[pen + g['ox'] + c, y0 + r] = 255
        pen += round(g['adv'] / 16)


def draw_icon(px, ch, x, y):
    g = glyph(ch)
    if not g:
        return
    top = y - (LINE_H - BASE_LINE) + g['h'] + g['oy']
    draw_text(px, x - g['ox'], top, ch)


def ink_right_col(ch):
    g = glyph(ch)
    cols = [c for c in range(g['w']) if any(r[c] == '1' for r in g['rows'])]
    return max(cols)


def draw_icon_right(px, ch, right, y):
    """墨迹最右一列贴齐 right（和固件 ZxGlyphIconRight 一致）"""
    g = glyph(ch)
    draw_icon(px, ch, right - ink_right_col(ch) - 1 - g['ox'], y)


def battery_icon(pct, charging):
    if charging:
        return CHARGING
    if pct > 80:
        return BATTERY[0]
    if pct > 60:
        return BATTERY[1]
    if pct > 40:
        return BATTERY[2]
    if pct > 20:
        return BATTERY[3]
    return BATTERY[4]


def render(path, pct=87, charging=False, wifi=True, clock='15:02', date='11/19 周三'):
    img = Image.new('L', (W, H), 0)
    px = img.load()
    draw_text(px, M, 4, date)

    gap = 10
    right_edge = RIGHT
    draw_icon_right(px, battery_icon(pct, charging), right_edge, 8)
    right_edge -= 16 + gap
    if wifi:
        draw_icon_right(px, WIFI, right_edge, 7)
        right_edge -= 14 + gap
    draw_text(px, right_edge - text_width(clock), 4, clock)

    img.resize((W * 4, H * 4), Image.NEAREST).save(path)
    print('saved', path)


if __name__ == '__main__':
    render(sys.argv[1] if len(sys.argv) > 1 else '/tmp/statusbar.png')
    render('/tmp/statusbar_charging.png', pct=45, charging=True)
    render('/tmp/statusbar_low.png', pct=10)