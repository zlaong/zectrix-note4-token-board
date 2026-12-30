// 主机端只需要「原厂兜底字库」的几个符号；界面里用不到的字本来就不该出现。
#pragma once
#include <stdint.h>

typedef struct _lv_font_t lv_font_t;
typedef struct _lv_font_glyph_dsc_t lv_font_glyph_dsc_t;

struct _lv_font_t {
    const void *(*get_glyph_bitmap)(const lv_font_glyph_dsc_t *, void *);
};

struct _lv_font_glyph_dsc_t {
    const lv_font_t *resolved_font;
    void *bitmap;
    uint16_t adv_w;
    uint16_t box_w;
    uint16_t box_h;
    int16_t ofs_x;
    int16_t ofs_y;
    uint8_t bpp;
    uint8_t is_placeholder;
    uint8_t req_raw_bitmap;
    uint8_t stride;
};

bool lv_font_get_glyph_dsc(const lv_font_t *font, lv_font_glyph_dsc_t *dsc, uint32_t letter,
                           uint32_t letter_next);