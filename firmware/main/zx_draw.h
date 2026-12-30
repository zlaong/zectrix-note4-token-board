#ifndef ZX_DRAW_H_
#define ZX_DRAW_H_

#include <cstdint>

#include "zectrix_canvas.h"
#include "zx_font_data.h"

/**
 * 文字与几何绘制。
 *
 * 字模来自 zx_font_data.h（由 sim/tools/font-c.js 从网页那份点阵导出来的），
 * 排版公式照搬网页原型的 drawText / drawDigits：
 *   字形顶部 = 行顶 + (行高 - 基线) - 字模高 - oy    （正文）
 *   字形顶部 = 底边 - 字模高 + 1                     （大号数字）
 * 这样网页和真机的每个像素都对得上，改版式必须两边一起改。
 */

enum class ZxFont {
    k12,  // 点阵小字：辅助信息、轴标签、单位
    k16,  // 原厂 16px 点阵：标题与正文
    k24,  // 24px 中文（仅关机页「已关机」三个字）
    k22,  // 以下三档只有数字，用 B612（座舱屏字体，字形简化，二值化后台阶少）
    k32,
    k48,
};

enum class ZxAlign { kLeft, kRight, kCenter };

/**
 * 墨量：kInk 是正文，kSub 是次要信息（单位、轴标签），kHair 是更轻的装饰，
 * kPaper 是「在黑板子上挖白字」。
 * 1bpp 局刷时按中灰分界落成黑/白，所以文字永远不会抖成网点。
 */
enum class ZxMode { kInk, kPaper, kSub, kHair };

/** 模式 → 灰阶墨量（0 黑 … 15 白），和网页原型的 L 色阶一一对应 */
inline uint8_t ZxTone(ZxMode mode) {
    switch (mode) {
        case ZxMode::kPaper: return 15;
        case ZxMode::kSub: return 5;
        case ZxMode::kHair: return 10;
        default: return 0;
    }
}

int ZxTextWidth(ZxFont font, const char* utf8);

int ZxText(ZectrixCanvas* c, ZxFont font, int x, int top, const char* utf8,
           ZxAlign align = ZxAlign::kLeft, ZxMode mode = ZxMode::kInk);

/** 让「墨迹底边」落在 bottom 上（字模盒子比墨迹高，直接用行顶对齐会差几像素） */
int ZxTextInk(ZectrixCanvas* c, ZxFont font, int x, int bottom, const char* utf8,
              ZxAlign align = ZxAlign::kLeft, ZxMode mode = ZxMode::kInk);

/** 文字墨迹的上下边界（相对文字行顶）：给箭头/图标和文字对齐用 */
void ZxTextInkBox(ZxFont font, const char* utf8, int* ink_top, int* ink_bottom);

/** 大号数字：底边对齐，返回占用宽度 */
int ZxDrawDigits(ZectrixCanvas* c, ZxFont font, int x, int bottom, const char* digits);
int ZxDigitWidth(ZxFont font, const char* digits);

/** 某个字符字模的墨迹高度（用来让 ¥ 和数字一样高） */
int ZxGlyphHeight(ZxFont font, const char* utf8);

/** 图标：让字模盒子的左上角正好落在 (x, y) */
void ZxGlyphIcon(ZectrixCanvas* c, const char* utf8Icon, int x, int y, ZxMode mode = ZxMode::kInk);

/**
 * 图标：让字模盒子的**右边**贴在 right 上（各档电池图标宽度差 1px，
 * 左对齐会让右边抖，右对齐才不会看起来没对齐）
 */
void ZxGlyphIconRight(ZectrixCanvas* c, const char* utf8Icon, int right, int y,
                      ZxMode mode = ZxMode::kInk);

/** 点线分隔线：从 x0 画到 x1（不含），左右不到屏幕边缘；2px 墨 + 3px 空 */
void ZxDashedLine(ZectrixCanvas* c, int x0, int x1, int y, int dash = 2, int gap = 3,
                  uint8_t level = 12);

/**
 * 用 4×4 Bayer 网点铺一块「灰」：1bpp 里没有灰阶，只能靠点的疏密。
 * level 0 = 纯墨，15 = 纸，中间是网点。柱状图的深/中/浅三档就靠它。
 */
void ZxDitherRect(ZectrixCanvas* c, int x, int y, int w, int h, uint8_t level);

/** 圆角矩形按灰阶填充（level 0 = 纯黑，15 = 纸） */
void ZxFillRoundRectLevel(ZectrixCanvas* c, int x, int y, int w, int h, int r, uint8_t level);

void ZxFillRoundRect(ZectrixCanvas* c, int x, int y, int w, int h, int r, bool black = true,
                     int rRight = -1);

void ZxStrokeRoundRect(ZectrixCanvas* c, int x, int y, int w, int h, int r, int thickness = 1,
                       int rRight = -1);

/** 两段式环图：主扇区实心，次扇区 50% 网点（1bpp 没有灰阶） */
void ZxDonut(ZectrixCanvas* c, int cx, int cy, int rOuter, int rInner, double mainRatio);

void ZxFocusCorners(ZectrixCanvas* c, int top, int bottom);

/** 手绘 ¥：数字点阵里没有这个字符 */
void ZxDrawYen(ZectrixCanvas* c, int x, int bottomY, int h);

#endif  // ZX_DRAW_H_