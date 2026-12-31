#ifndef ZECTRIX_CANVAS_H_
#define ZECTRIX_CANVAS_H_

#include <array>
#include <cstddef>
#include <cstdint>

#include "zectrix_epd.h"

class ZectrixCanvas {
public:
    static constexpr int kWidth = ZECTRIX_EPD_PANEL_WIDTH;
    static constexpr int kHeight = ZECTRIX_EPD_PANEL_HEIGHT;
    static constexpr int kStride = kWidth / 8;

    void Clear(bool white = true);
    void Pixel(int x, int y, bool black);
    void FillRect(int x, int y, int width, int height, bool black);
    void Rect(int x, int y, int width, int height, bool black = true);
    void Line(int x0, int y0, int x1, int y1, bool black = true);
    void Text(int x, int y, const char* text, int scale = 1,
              bool inverted = false);
    void TextCentered(int y, const char* text, int scale = 1,
                      bool inverted = false);
    int TextWidth(const char* text, int scale = 1) const;

    uint8_t* data() { return pixels_.data(); }
    const uint8_t* data() const { return pixels_.data(); }
    size_t size() const { return pixels_.size(); }

    /**
     * 灰阶缓冲（400×300，两个像素一字节，高半字节是左边的像素，0=黑 15=白）。
     * 只有接上缓冲之后才会同步写灰阶；不接就只画 1bpp，行为和以前完全一样。
     * 缓冲由调用方提供（App 里一块静态内存），画布自己不管它的生命周期。
     */
    void SetGrayBuffer(uint8_t* buffer) { gray_ = buffer; }
    const uint8_t* gray() const { return gray_; }

    /** 带墨量的落点：0 = 墨黑，15 = 纸白，中间是灰。同时同步 1bpp 平面（按 8 分界） */
    void PixelLevel(int x, int y, uint8_t level);
    void FillRectLevel(int x, int y, int width, int height, uint8_t level);
    /** 整幅反色：1bpp 逐字节取反，4bpp 每个像素 15-level 取反（用于暗黑皮肤） */
    void Invert();

private:
    void WriteGray(int x, int y, uint8_t level);

    std::array<uint8_t, ZECTRIX_EPD_1BPP_FRAME_BYTES> pixels_ = {};
    uint8_t* gray_ = nullptr;
};

#endif  // ZECTRIX_CANVAS_H_
