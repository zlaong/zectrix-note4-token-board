// 由 sim/tools/font-c.js 生成，不要手改。
// 字模来源：sim/fonts/font-zpix12.json / font-16.json / digits-b612.json —— 和设计稿同一份。
#pragma once

#include <stdint.h>

#define ZX_FONT12_LINE_HEIGHT 12
#define ZX_FONT12_BASE_LINE 2
#define ZX_FONT16_LINE_HEIGHT 16
#define ZX_FONT16_BASE_LINE 2
#define ZX_FONT24_LINE_HEIGHT 24
#define ZX_FONT24_BASE_LINE 2
#define ZX_FONT22_LINE_HEIGHT 28
#define ZX_FONT22_BASE_LINE 6
#define ZX_FONT32_LINE_HEIGHT 39
#define ZX_FONT32_BASE_LINE 8
#define ZX_FONT48_LINE_HEIGHT 59
#define ZX_FONT48_BASE_LINE 12

typedef struct {
    uint32_t cp;      // Unicode 码点
    uint8_t w, h;     // 字模宽高
    uint8_t row_bytes;// 每行占几个字节（MSB 在前）
    int8_t ox, oy;    // 相对笔位的偏移
    uint16_t adv;     // 前进宽度，1/16 像素
    uint32_t off;     // 1bpp 位图在本字号 blob 里的偏移
} ZxGlyph;

extern const ZxGlyph kZx12Glyphs[];
extern const unsigned kZx12Count;
extern const uint8_t kZx12Blob[];

extern const ZxGlyph kZx16Glyphs[];
extern const unsigned kZx16Count;
extern const uint8_t kZx16Blob[];

extern const ZxGlyph kZx24Glyphs[];
extern const unsigned kZx24Count;
extern const uint8_t kZx24Blob[];

extern const ZxGlyph kZx22Glyphs[];
extern const unsigned kZx22Count;
extern const uint8_t kZx22Blob[];

extern const ZxGlyph kZx32Glyphs[];
extern const unsigned kZx32Count;
extern const uint8_t kZx32Blob[];

extern const ZxGlyph kZx48Glyphs[];
extern const unsigned kZx48Count;
extern const uint8_t kZx48Blob[];

