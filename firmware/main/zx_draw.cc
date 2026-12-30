#include "zx_draw.h"

#include <cmath>
#include <cstring>

#include "lvgl.h"

// 原厂那份完整字库（GB2312 6763 字）已经编译在 xiaozhi_fonts 里了。
// 我们自己的点阵表只挑了界面用到的 737 个字符，遇到生僻字（比如 Wi-Fi 名里的
// 「马」「山」）会画成空白。这里直接问 LVGL 要一个字模当兜底，不再另造一套字库。
extern "C" {
extern const lv_font_t SourceHanSansSC_Regular_slim;
}

namespace {

/** UTF-8 解码：返回码点和消耗的字节数 */
uint32_t DecodeUtf8(const unsigned char* p, size_t* used) {
    const unsigned char c = p[0];
    if ((c & 0x80) == 0) { *used = 1; return c; }
    if ((c & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
        *used = 2;
        return ((c & 0x1Fu) << 6) | (p[1] & 0x3Fu);
    }
    if ((c & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        *used = 3;
        return ((c & 0x0Fu) << 12) | ((p[1] & 0x3Fu) << 6) | (p[2] & 0x3Fu);
    }
    if ((c & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 &&
        (p[3] & 0xC0) == 0x80) {
        *used = 4;
        return ((c & 0x07u) << 18) | ((p[1] & 0x3Fu) << 12) | ((p[2] & 0x3Fu) << 6) |
               (p[3] & 0x3Fu);
    }
    *used = 1;
    return '?';
}

struct FontInfo {
    const ZxGlyph* glyphs;
    const unsigned* count;
    const uint8_t* blob;
    int line_height;
    int base_line;
};

FontInfo Describe(ZxFont font) {
    switch (font) {
        case ZxFont::k12:
            return {kZx12Glyphs, &kZx12Count, kZx12Blob, ZX_FONT12_LINE_HEIGHT,
                    ZX_FONT12_BASE_LINE};
        case ZxFont::k24:
            return {kZx24Glyphs, &kZx24Count, kZx24Blob, ZX_FONT24_LINE_HEIGHT,
                    ZX_FONT24_BASE_LINE};
        case ZxFont::k22:
            return {kZx22Glyphs, &kZx22Count, kZx22Blob, ZX_FONT22_LINE_HEIGHT,
                    ZX_FONT22_BASE_LINE};
        case ZxFont::k32:
            return {kZx32Glyphs, &kZx32Count, kZx32Blob, ZX_FONT32_LINE_HEIGHT,
                    ZX_FONT32_BASE_LINE};
        case ZxFont::k48:
            return {kZx48Glyphs, &kZx48Count, kZx48Blob, ZX_FONT48_LINE_HEIGHT,
                    ZX_FONT48_BASE_LINE};
        case ZxFont::k16:
        default:
            return {kZx16Glyphs, &kZx16Count, kZx16Blob, ZX_FONT16_LINE_HEIGHT,
                    ZX_FONT16_BASE_LINE};
    }
}

/**
 * 4×4 Bayer 网点表：把 16 级墨量摊在 1bpp 上。
 *
 * 1bpp 只有黑白两档，曲线二值化后必然一格一格跳。与其硬切，
 * 不如让边缘像素按覆盖度「漏点」——远看是渐变的边，近看是网点，
 * 这就是印刷业一直在用的调幅加网，也是墨水屏上唯一不用灰阶就能拿到灰的做法。
 */
constexpr uint8_t kBayer4[4][4] = {
    {0, 8, 2, 10},
    {12, 4, 14, 6},
    {3, 11, 1, 9},
    {15, 7, 13, 5},
};

/** level 0 = 纯墨，15 = 纸。按屏幕绝对坐标取阈值，相邻字形共用同一张网 */
inline bool DitherInk(int x, int y, uint8_t level) {
    if (level <= 0) return true;
    if (level >= 15) return false;
    const int coverage = 15 - level;
    // coverage/15 > (bayer+0.5)/16  →  整数版，两端都不漏
    return coverage * 32 > 15 * (2 * kBayer4[y & 3][x & 3] + 1);
}

const ZxGlyph* FindGlyph(const FontInfo& f, uint32_t cp) {
    unsigned lo = 0;
    unsigned hi = *f.count;
    while (lo < hi) {
        const unsigned mid = (lo + hi) / 2;
        if (f.glyphs[mid].cp == cp) return &f.glyphs[mid];
        if (f.glyphs[mid].cp < cp) lo = mid + 1;
        else hi = mid;
    }
    return nullptr;
}

void BlitGlyph(ZectrixCanvas* c, const FontInfo& f, const ZxGlyph& g, int pen_x, int top,
               ZxMode mode) {
    const int y0 = top + (f.line_height - f.base_line) - g.h - g.oy;
    const uint8_t* bmp = f.blob + g.off;
    for (int row = 0; row < g.h; ++row) {
        const uint8_t* line = bmp + static_cast<size_t>(row) * g.row_bytes;
        for (int col = 0; col < g.w; ++col) {
            if ((line[col >> 3] & (0x80 >> (col & 7))) == 0) continue;
            c->PixelLevel(pen_x + g.ox + col, y0 + row, ZxTone(mode));
        }
    }
}

/** 兜底字宽：排版算宽度时用，和真正绘制保持一致 */
bool FallbackAdvance(uint32_t cp, int* advance) {
    lv_font_glyph_dsc_t d = {};
    if (!lv_font_get_glyph_dsc(&SourceHanSansSC_Regular_slim, &d, cp, 0)) return false;
    *advance = static_cast<int>(std::lround(d.adv_w / 16.0));
    if (*advance <= 0) *advance = 8;
    return true;
}

/** 兜底：从原厂那份完整字库里取一个 16px 字模，直接画到画布上 */
bool DrawFallbackGlyph(ZectrixCanvas* c, int pen_x, int top, uint32_t cp, ZxMode mode,
                       int* advance) {
    lv_font_glyph_dsc_t d = {};
    if (!lv_font_get_glyph_dsc(&SourceHanSansSC_Regular_slim, &d, cp, 0)) return false;
    if (d.box_w == 0 || d.box_h == 0) return false;
    *advance = static_cast<int>(std::lround(d.adv_w / 16.0));
    if (*advance <= 0) *advance = static_cast<int>(d.box_w);

    // 直接调字体自己的取位图回调，要原始 1bpp 数据。
    // 注意不能走 lv_font_get_glyph_bitmap：它会把 req_raw_bitmap 清掉，
    // 然后往一个我们没提供的 draw_buf 里写（之前就是这么崩的）。
    d.req_raw_bitmap = 1;
    if (d.resolved_font == nullptr || d.resolved_font->get_glyph_bitmap == nullptr) return false;
    const auto* bmp = static_cast<const uint8_t*>(d.resolved_font->get_glyph_bitmap(&d, nullptr));
    if (bmp == nullptr) return false;

    // 和自家字库同一套公式：墨迹顶 = 行顶 + (行高-基线) - 字模高 + ofs_y
    const int y0 = top + (ZX_FONT16_LINE_HEIGHT - ZX_FONT16_BASE_LINE) - d.box_h + d.ofs_y;
    const int stride = d.stride != 0 ? d.stride : (d.box_w + 7) / 8;
    for (int row = 0; row < d.box_h; ++row) {
        const uint8_t* line = bmp + static_cast<size_t>(row) * stride;
        for (int col = 0; col < d.box_w; ++col) {
            if ((line[col >> 3] & (0x80 >> (col & 7))) == 0) continue;
            c->PixelLevel(pen_x + d.ofs_x + col, y0 + row, ZxTone(mode));
        }
    }
    return true;
}

/** 字模最下面一行为墨迹的行号（用来做底边对齐） */
int InkBottomRow(const FontInfo& f, const ZxGlyph& g) {
    const uint8_t* bmp = f.blob + g.off;
    for (int row = g.h - 1; row >= 0; --row) {
        const uint8_t* line = bmp + static_cast<size_t>(row) * g.row_bytes;
        for (int col = 0; col < g.w; ++col) {
            if ((line[col >> 3] & (0x80 >> (col & 7))) != 0) return row;
        }
    }
    return g.h - 1;
}

/** 字模最右一列的墨迹列号（图标自带空白边，按外框对齐会有视觉偏差） */
int InkRightCol(const FontInfo& f, const ZxGlyph& g) {
    const uint8_t* bmp = f.blob + g.off;
    for (int col = g.w - 1; col >= 0; --col) {
        for (int row = 0; row < g.h; ++row) {
            const uint8_t* line = bmp + static_cast<size_t>(row) * g.row_bytes;
            if ((line[col >> 3] & (0x80 >> (col & 7))) != 0) return col;
        }
    }
    return g.w - 1;
}

}  // namespace

int ZxTextWidth(ZxFont font, const char* utf8) {
    if (utf8 == nullptr) return 0;
    const FontInfo f = Describe(font);
    double width = 0;
    const unsigned char* p = reinterpret_cast<const unsigned char*>(utf8);
    while (*p != 0) {
        size_t used = 0;
        const uint32_t cp = DecodeUtf8(p, &used);
        const ZxGlyph* g = FindGlyph(f, cp);
        if (g != nullptr) {
            width += g->adv / 16.0;
        } else {
            int adv = 0;
            // 兜底字库只有 16px 这一档，大号数字不走兜底
            if (font != ZxFont::k16 || !FallbackAdvance(cp, &adv)) adv = 8;
            width += adv;
        }
        p += used;
    }
    return static_cast<int>(std::lround(width));
}

int ZxText(ZectrixCanvas* c, ZxFont font, int x, int top, const char* utf8, ZxAlign align,
           ZxMode mode) {
    if (c == nullptr || utf8 == nullptr) return 0;
    const FontInfo f = Describe(font);
    const int width = ZxTextWidth(font, utf8);
    int pen_x = align == ZxAlign::kRight ? x - width
              : align == ZxAlign::kCenter ? x - width / 2
                                          : x;

    const unsigned char* p = reinterpret_cast<const unsigned char*>(utf8);
    while (*p != 0) {
        size_t used = 0;
        const uint32_t cp = DecodeUtf8(p, &used);
        const ZxGlyph* g = FindGlyph(f, cp);
        if (g == nullptr) {
            int adv = 0;
            if (font == ZxFont::k16 && DrawFallbackGlyph(c, pen_x, top, cp, mode, &adv)) {
                pen_x += adv;
            } else {
                pen_x += 8;
            }
        } else {
            BlitGlyph(c, f, *g, pen_x, top, mode);
            pen_x += static_cast<int>(std::lround(g->adv / 16.0));
        }
        p += used;
    }
    return width;
}

int ZxTextInk(ZectrixCanvas* c, ZxFont font, int x, int bottom, const char* utf8, ZxAlign align,
              ZxMode mode) {
    if (utf8 == nullptr) return 0;
    const FontInfo f = Describe(font);
    const int base = f.line_height - f.base_line;

    // 先算出「行顶为 0 时墨迹最低点」，再整体平移，让墨迹底边落在 bottom 上
    int lowest = -10000;
    const unsigned char* p = reinterpret_cast<const unsigned char*>(utf8);
    while (*p != 0) {
        size_t used = 0;
        const uint32_t cp = DecodeUtf8(p, &used);
        const ZxGlyph* g = FindGlyph(f, cp);
        if (g != nullptr) {
            const int y = base - g->h - g->oy + InkBottomRow(f, *g);
            if (y > lowest) lowest = y;
        }
        p += used;
    }
    if (lowest == -10000) return 0;
    return ZxText(c, font, x, bottom - lowest, utf8, align, mode);
}

void ZxTextInkBox(ZxFont font, const char* utf8, int* ink_top, int* ink_bottom) {
    if (ink_top == nullptr || ink_bottom == nullptr) return;
    *ink_top = 0;
    *ink_bottom = 0;
    if (utf8 == nullptr || utf8[0] == 0) return;

    const FontInfo f = Describe(font);
    const int base = f.line_height - f.base_line;
    bool any = false;
    int hi = 0;
    int lo = 0;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(utf8); *p != 0;) {
        size_t used = 0;
        const uint32_t cp = DecodeUtf8(p, &used);
        p += used;
        const ZxGlyph* g = FindGlyph(f, cp);
        if (g == nullptr) continue;
        const int y0 = base - g->h - g->oy;
        const uint8_t* bmp = f.blob + g->off;
        for (int row = 0; row < g->h; ++row) {
            const uint8_t* line = bmp + static_cast<size_t>(row) * g->row_bytes;
            bool ink = false;
            for (int col = 0; col < g->w && !ink; ++col) {
                ink = (line[col >> 3] & (0x80 >> (col & 7))) != 0;
            }
            if (!ink) continue;
            const int y = y0 + row;
            if (!any) {
                hi = y;
                lo = y;
                any = true;
            } else {
                if (y < hi) hi = y;
                if (y > lo) lo = y;
            }
        }
    }
    if (!any) return;
    *ink_top = hi;
    *ink_bottom = lo;
}

int ZxDrawDigits(ZectrixCanvas* c, ZxFont font, int x, int bottom, const char* digits) {
    if (c == nullptr || digits == nullptr) return 0;
    const FontInfo f = Describe(font);
    int pen_x = x;
    const unsigned char* p = reinterpret_cast<const unsigned char*>(digits);
    while (*p != 0) {
        size_t used = 0;
        const uint32_t cp = DecodeUtf8(p, &used);
        const ZxGlyph* g = FindGlyph(f, cp);
        if (g == nullptr) {
            pen_x += 8;
        } else {
            // 数字按「底边对齐」画，不走正文的基线公式
            const int top = bottom - g->h + 1;
            const uint8_t* bmp = f.blob + g->off;
            for (int row = 0; row < g->h; ++row) {
                const uint8_t* line = bmp + static_cast<size_t>(row) * g->row_bytes;
                for (int col = 0; col < g->w; ++col) {
                    if ((line[col >> 3] & (0x80 >> (col & 7))) == 0) continue;
                    c->Pixel(pen_x + g->ox + col, top + row, true);
                }
            }
            pen_x += static_cast<int>(std::lround(g->adv / 16.0));
        }
        p += used;
    }
    return pen_x - x;
}

int ZxGlyphHeight(ZxFont font, const char* utf8) {
    if (utf8 == nullptr) return 0;
    const FontInfo f = Describe(font);
    size_t used = 0;
    const uint32_t cp = DecodeUtf8(reinterpret_cast<const unsigned char*>(utf8), &used);
    const ZxGlyph* g = FindGlyph(f, cp);
    return g != nullptr ? g->h : 0;
}

int ZxDigitWidth(ZxFont font, const char* digits) {
    if (digits == nullptr) return 0;
    const FontInfo f = Describe(font);
    double width = 0;
    const unsigned char* p = reinterpret_cast<const unsigned char*>(digits);
    while (*p != 0) {
        size_t used = 0;
        const uint32_t cp = DecodeUtf8(p, &used);
        const ZxGlyph* g = FindGlyph(f, cp);
        if (g != nullptr) {
            width += g->adv / 16.0;
        } else {
            int adv = 0;
            // 兜底字库只有 16px 这一档，大号数字不走兜底
            if (font != ZxFont::k16 || !FallbackAdvance(cp, &adv)) adv = 8;
            width += adv;
        }
        p += used;
    }
    return static_cast<int>(std::lround(width));
}

void ZxGlyphIcon(ZectrixCanvas* c, const char* utf8Icon, int x, int y, ZxMode mode) {
    if (c == nullptr || utf8Icon == nullptr) return;
    const FontInfo f = Describe(ZxFont::k16);
    size_t used = 0;
    const uint32_t cp = DecodeUtf8(reinterpret_cast<const unsigned char*>(utf8Icon), &used);
    const ZxGlyph* g = FindGlyph(f, cp);
    if (g == nullptr) return;
    // 让字模盒子的左上角落在 (x, y)：反推需要的「行顶」。
    // 注意符号：ZxText/BlitGlyph 会把 (行高-基线-字模高-oy) 再加一次，
    // 这里必须是减号，否则偏移会被叠加两遍（之前图标整体低了 4~6px）。
    const int top = y - (f.line_height - f.base_line) + g->h + g->oy;
    ZxText(c, ZxFont::k16, x - g->ox, top, utf8Icon, ZxAlign::kLeft, mode);
}

void ZxGlyphIconRight(ZectrixCanvas* c, const char* utf8Icon, int right, int y, ZxMode mode) {
    if (c == nullptr || utf8Icon == nullptr) return;
    const FontInfo f = Describe(ZxFont::k16);
    size_t used = 0;
    const uint32_t cp = DecodeUtf8(reinterpret_cast<const unsigned char*>(utf8Icon), &used);
    const ZxGlyph* g = FindGlyph(f, cp);
    if (g == nullptr) return;
    // 按「墨迹最右一列」贴齐 right：图标字模右侧常带 1~2px 空白，
    // 按外框对齐会让它和旁边的文字看起来忽远忽近。
    const int ink_right = InkRightCol(f, *g);
    ZxGlyphIcon(c, utf8Icon, right - ink_right - 1 - g->ox, y, mode);
}

void ZxDashedLine(ZectrixCanvas* c, int x0, int x1, int y, int dash, int gap,
                  uint8_t level) {
    if (dash <= 0) dash = 1;
    if (gap < 0) gap = 0;
    for (int x = x0; x < x1; x += dash + gap) {
        const int w = std::min(dash, x1 - x);
        c->FillRectLevel(x, y, w, 1, level);
    }
}

void ZxDitherRect(ZectrixCanvas* c, int x, int y, int w, int h, uint8_t level) {
    if (c == nullptr) return;
    if (level <= 0) {
        c->FillRect(x, y, w, h, true);
        return;
    }
    if (level >= 15) return;
    for (int row = 0; row < h; ++row) {
        for (int col = 0; col < w; ++col) {
            const int px = x + col;
            const int py = y + row;
            if (DitherInk(px, py, level)) c->Pixel(px, py, true);
        }
    }
}

void ZxFillRoundRect(ZectrixCanvas* c, int x, int y, int w, int h, int r, bool black, int rRight) {
    const int rr = rRight < 0 ? r : rRight;
    for (int row = 0; row < h; ++row) {
        int inset_l = 0;
        int inset_r = 0;
        const double dy = std::min(row + 0.5, h - row - 0.5);
        if (r > 0 && dy < r) {
            const double t = r - dy;
            inset_l = static_cast<int>(std::lround(r - std::sqrt(std::max(0.0, 1.0 * r * r - t * t))));
        }
        if (rr > 0 && dy < rr) {
            const double t = rr - dy;
            inset_r = static_cast<int>(std::lround(rr - std::sqrt(std::max(0.0, 1.0 * rr * rr - t * t))));
        }
        c->FillRect(x + inset_l, y + row, w - inset_l - inset_r, 1, black);
    }
}

/** 圆角矩形按灰阶填充：圆角算法和 ZxFillRoundRect 一样，只是落点带墨量 */
void ZxFillRoundRectLevel(ZectrixCanvas* c, int x, int y, int w, int h, int r,
                          uint8_t level) {
    for (int row = 0; row < h; ++row) {
        int inset_l = 0;
        int inset_r = 0;
        const double dy = std::min(row + 0.5, h - row - 0.5);
        if (r > 0 && dy < r) {
            const double t = r - dy;
            inset_l = static_cast<int>(std::lround(r - std::sqrt(std::max(0.0, 1.0 * r * r - t * t))));
            inset_r = inset_l;
        }
        c->FillRectLevel(x + inset_l, y + row, w - inset_l - inset_r, 1, level);
    }
}

void ZxStrokeRoundRect(ZectrixCanvas* c, int x, int y, int w, int h, int r, int thickness,
                       int rRight) {
    const int rr = rRight < 0 ? r : rRight;
    ZxFillRoundRect(c, x, y, w, h, r, true, rr);
    ZxFillRoundRect(c, x + thickness, y + thickness, w - thickness * 2, h - thickness * 2,
                    std::max(0, r - thickness), false, std::max(0, rr - thickness));
}

void ZxDonut(ZectrixCanvas* c, int cx, int cy, int rOuter, int rInner, double mainRatio) {
    const double start = -M_PI / 2;
    const double two_pi = M_PI * 2;
    const double split = mainRatio * two_pi;
    const double gap = 2.0 / std::max(1, rOuter);

    for (int y = -rOuter; y <= rOuter; ++y) {
        for (int x = -rOuter; x <= rOuter; ++x) {
            const double d2 = static_cast<double>(x) * x + static_cast<double>(y) * y;
            if (d2 > rOuter * rOuter || d2 < rInner * rInner) continue;
            double norm = std::atan2(static_cast<double>(y), static_cast<double>(x)) - start;
            norm = std::fmod(norm, two_pi);
            if (norm < 0) norm += two_pi;
            const double diff = std::min(std::fabs(norm - split), two_pi - std::fabs(norm - split));
            const bool near_edge = diff < gap || (mainRatio < 0.999 && std::fabs(norm - two_pi) < gap);
            if (near_edge) continue;
            // 主占比落在实心弧里；剩下的部分只留内外两条细圈，
            // 也就是「没填满的轨道」，不用网点也不用浅灰。
            if (norm < split) c->Pixel(cx + x, cy + y, true);
        }
    }
    // 内外圈描一圈实线，网点边缘才不会毛毛的
    for (int a = 0; a < 360; ++a) {
        const double rad = a * M_PI / 180.0;
        c->Pixel(cx + static_cast<int>(std::lround(std::cos(rad) * rOuter)),
                 cy + static_cast<int>(std::lround(std::sin(rad) * rOuter)), true);
        c->Pixel(cx + static_cast<int>(std::lround(std::cos(rad) * rInner)),
                 cy + static_cast<int>(std::lround(std::sin(rad) * rInner)), true);
    }
}

void ZxFocusCorners(ZectrixCanvas* c, int top, int bottom) {
    constexpr int kLeft = 4;
    constexpr int kRight = ZectrixCanvas::kWidth - 6;
    constexpr int kArm = 9;
    // 四角各两条短线：移动焦点只改这 32 个像素，局刷代价最小
    c->FillRect(kLeft, top, kArm, 1, true);
    c->FillRect(kLeft, top, 1, kArm, true);
    c->FillRect(kRight - kArm, top, kArm, 1, true);
    c->FillRect(kRight, top, 1, kArm, true);
    c->FillRect(kLeft, bottom, kArm, 1, true);
    c->FillRect(kLeft, bottom - kArm, 1, kArm, true);
    c->FillRect(kRight - kArm, bottom, kArm, 1, true);
    c->FillRect(kRight, bottom - kArm, 1, kArm, true);
}

void ZxDrawYen(ZectrixCanvas* c, int x, int bottomY, int h) {
    const int w = 17;
    const int top = bottomY - h + 1;
    const int mid_y = top + static_cast<int>(std::lround(h * 0.44));
    const int arm = std::max(2, mid_y - top);
    for (int i = 0; i < arm; ++i) {
        const int y = top + i;
        const int dx = static_cast<int>(std::lround(static_cast<double>(i) * (w - 4) / (2 * arm)));
        c->FillRect(x + dx, y, 3, 1, true);
        c->FillRect(x + w - 3 - dx, y, 3, 1, true);
    }
    c->FillRect(x + w / 2 - 1, mid_y, 3, bottomY - mid_y + 1, true);
    c->FillRect(x, mid_y + 2, w, 2, true);
    c->FillRect(x, mid_y + 6, w, 2, true);
}