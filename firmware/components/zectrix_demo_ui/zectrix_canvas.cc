#include "zectrix_canvas.h"

#include <algorithm>
#include <cstdlib>

#include "zectrix_ascii_font_8x16.h"
#include "zectrix_chinese_font_16x16.h"

// UTF-8 解码：返回 Unicode 码点和消耗的字节数
static uint32_t DecodeUtf8(const unsigned char* text, size_t* bytes_consumed) {
    if (text == nullptr || bytes_consumed == nullptr) {
        *bytes_consumed = 0;
        return 0;
    }
    
    unsigned char c = text[0];
    
    // ASCII (0xxxxxxx)
    if ((c & 0x80) == 0) {
        *bytes_consumed = 1;
        return c;
    }
    
    // 2 字节 (110xxxxx 10xxxxxx)
    if ((c & 0xE0) == 0xC0 && (text[1] & 0xC0) == 0x80) {
        *bytes_consumed = 2;
        return ((c & 0x1F) << 6) | (text[1] & 0x3F);
    }
    
    // 3 字节 (1110xxxx 10xxxxxx 10xxxxxx) - 中文通常在这里
    if ((c & 0xF0) == 0xE0 && (text[1] & 0xC0) == 0x80 && (text[2] & 0xC0) == 0x80) {
        *bytes_consumed = 3;
        return ((c & 0x0F) << 12) | ((text[1] & 0x3F) << 6) | (text[2] & 0x3F);
    }
    
    // 4 字节 (11110xxx 10xxxxxx 10xxxxxx 10xxxxxx)
    if ((c & 0xF8) == 0xF0 && (text[1] & 0xC0) == 0x80 && 
        (text[2] & 0xC0) == 0x80 && (text[3] & 0xC0) == 0x80) {
        *bytes_consumed = 4;
        return ((c & 0x07) << 18) | ((text[1] & 0x3F) << 12) | 
               ((text[2] & 0x3F) << 6) | (text[3] & 0x3F);
    }
    
    // 无效的 UTF-8 序列
    *bytes_consumed = 1;
    return '?';
}

// 查找中文字形
static const ChineseGlyph* FindChineseGlyph(uint32_t unicode) {
    for (size_t i = 0; i < kChineseFontCount; ++i) {
        if (kChineseFont16x16[i].unicode == unicode) {
            return &kChineseFont16x16[i];
        }
    }
    return nullptr;
}

void ZectrixCanvas::Clear(bool white) {
    pixels_.fill(white ? 0xff : 0x00);
    if (gray_ != nullptr) {
        std::fill_n(gray_, ZECTRIX_EPD_4BPP_FRAME_BYTES, static_cast<uint8_t>(white ? 0xFF : 0x00));
    }
}

void ZectrixCanvas::WriteGray(int x, int y, uint8_t level) {
    if (gray_ == nullptr || x < 0 || x >= kWidth || y < 0 || y >= kHeight) {
        return;
    }
    const size_t index = (static_cast<size_t>(y) * kWidth + x) / 2;
    const uint8_t nibble = static_cast<uint8_t>(level & 0x0F);
    if ((x & 1) == 0) {
        gray_[index] = static_cast<uint8_t>((gray_[index] & 0x0F) | (nibble << 4));
    } else {
        gray_[index] = static_cast<uint8_t>((gray_[index] & 0xF0) | nibble);
    }
}

void ZectrixCanvas::PixelLevel(int x, int y, uint8_t level) {
    // 1bpp 平面：0~12 都算墨，13 以上算纸。
    // 拿不准的时候宁可落成墨——黑白帧上「字看不出来」比「多一块黑」严重得多。
    Pixel(x, y, level <= 12);
    WriteGray(x, y, level);
}

void ZectrixCanvas::FillRectLevel(int x, int y, int width, int height, uint8_t level) {
    FillRect(x, y, width, height, level <= 12);
    if (gray_ == nullptr) return;
    const int left = std::max(0, x);
    const int top = std::max(0, y);
    const int right = std::min(kWidth, x + width);
    const int bottom = std::min(kHeight, y + height);
    for (int yy = top; yy < bottom; ++yy) {
        for (int xx = left; xx < right; ++xx) WriteGray(xx, yy, level);
    }
}

void ZectrixCanvas::Invert() {
    for (uint8_t& byte : pixels_) byte = static_cast<uint8_t>(~byte);
    if (gray_ != nullptr) {
        for (size_t i = 0; i < ZECTRIX_EPD_4BPP_FRAME_BYTES; ++i) {
            const uint8_t v = gray_[i];
            const uint8_t hi = static_cast<uint8_t>(15 - (v >> 4));
            const uint8_t lo = static_cast<uint8_t>(15 - (v & 0x0F));
            gray_[i] = static_cast<uint8_t>((hi << 4) | lo);
        }
    }
}

void ZectrixCanvas::Pixel(int x, int y, bool black) {
    if (x < 0 || x >= kWidth || y < 0 || y >= kHeight) {
        return;
    }
    uint8_t& byte = pixels_[static_cast<size_t>(y) * kStride + x / 8];
    const uint8_t mask = static_cast<uint8_t>(1U << (7 - (x & 7)));
    if (black) {
        byte &= static_cast<uint8_t>(~mask);
    } else {
        byte |= mask;
    }
    WriteGray(x, y, black ? 0 : 15);
}

void ZectrixCanvas::FillRect(int x, int y, int width, int height,
                             bool black) {
    const int left = std::max(0, x);
    const int top = std::max(0, y);
    const int right = std::min(kWidth, x + width);
    const int bottom = std::min(kHeight, y + height);
    for (int py = top; py < bottom; ++py) {
        for (int px = left; px < right; ++px) {
            Pixel(px, py, black);
        }
    }
}

void ZectrixCanvas::Rect(int x, int y, int width, int height, bool black) {
    Line(x, y, x + width - 1, y, black);
    Line(x, y + height - 1, x + width - 1, y + height - 1, black);
    Line(x, y, x, y + height - 1, black);
    Line(x + width - 1, y, x + width - 1, y + height - 1, black);
}

void ZectrixCanvas::Line(int x0, int y0, int x1, int y1, bool black) {
    const int dx = std::abs(x1 - x0);
    const int sx = x0 < x1 ? 1 : -1;
    const int dy = -std::abs(y1 - y0);
    const int sy = y0 < y1 ? 1 : -1;
    int error = dx + dy;
    while (true) {
        Pixel(x0, y0, black);
        if (x0 == x1 && y0 == y1) {
            break;
        }
        const int twice = error * 2;
        if (twice >= dy) {
            error += dy;
            x0 += sx;
        }
        if (twice <= dx) {
            error += dx;
            y0 += sy;
        }
    }
}

void ZectrixCanvas::Text(int x, int y, const char* text, int scale,
                         bool inverted) {
    if (text == nullptr || scale <= 0) {
        return;
    }
    
    int cursor_x = x;
    const unsigned char* cursor = reinterpret_cast<const unsigned char*>(text);
    
    while (*cursor != '\0') {
        size_t bytes_consumed = 0;
        uint32_t unicode = DecodeUtf8(cursor, &bytes_consumed);
        
        if (bytes_consumed == 0) {
            break;  // 解码失败
        }
        
        // 尝试渲染中文字符
        if (unicode > 0x7F) {
            const ChineseGlyph* glyph = FindChineseGlyph(unicode);
            if (glyph != nullptr) {
                // 渲染 16x16 中文字符
                const int char_width = 16;
                const int char_height = 16;
                
                if (inverted) {
                    FillRect(cursor_x, y, char_width * scale, char_height * scale, true);
                }
                
                for (int row = 0; row < char_height; ++row) {
                    for (int col = 0; col < char_width; ++col) {
                        // 每行 2 字节（16 位）
                        const int byte_index = row * 2 + col / 8;
                        const int bit_index = 7 - (col % 8);
                        const bool set = (glyph->bitmap[byte_index] & (1 << bit_index)) != 0;
                        
                        if (!set && !inverted) {
                            continue;
                        }
                        
                        FillRect(cursor_x + col * scale, y + row * scale,
                                scale, scale, inverted ? !set : true);
                    }
                }
                
                cursor_x += char_width * scale;
                cursor += bytes_consumed;
                continue;
            }
            // 中文字符未找到，显示为 '?'
            unicode = '?';
        }
        
        // 渲染 ASCII 字符（包括未找到的中文字符替换为 '?'）
        if (unicode < 0x20 || unicode > 0x7E) {
            unicode = '?';
        }
        
        const size_t glyph_index = unicode - 0x20;
        const uint16_t* glyph = kZectrixAsciiFont8x16[glyph_index];
        const int glyph_width = kZectrixAsciiFontWidths[glyph_index];
        
        if (inverted) {
            FillRect(cursor_x, y, glyph_width * scale, 16 * scale, true);
        }
        
        for (int row = 0; row < 16; ++row) {
            for (int column = 0; column < glyph_width; ++column) {
                const bool set = (glyph[row] & (1U << (15 - column))) != 0;
                if (!set && !inverted) {
                    continue;
                }
                FillRect(cursor_x + column * scale, y + row * scale,
                        scale, scale, inverted ? !set : true);
            }
        }
        
        cursor_x += glyph_width * scale;
        cursor += bytes_consumed;
    }
}

void ZectrixCanvas::TextCentered(int y, const char* text, int scale,
                                 bool inverted) {
    Text((kWidth - TextWidth(text, scale)) / 2, y, text, scale, inverted);
}

int ZectrixCanvas::TextWidth(const char* text, int scale) const {
    if (text == nullptr || scale <= 0) {
        return 0;
    }

    int width = 0;
    for (const unsigned char* cursor =
             reinterpret_cast<const unsigned char*>(text);
         *cursor != '\0'; ++cursor) {
        unsigned char code = *cursor;
        if (code < 0x20 || code > 0x7e) {
            code = '?';
        }
        width += kZectrixAsciiFontWidths[code - 0x20] * scale;
    }
    return width;
}
