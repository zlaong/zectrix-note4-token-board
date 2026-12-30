#ifndef ZECTRIX_EPD_H_
#define ZECTRIX_EPD_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ZECTRIX_EPD_PANEL_WIDTH 400
#define ZECTRIX_EPD_PANEL_HEIGHT 300
#define ZECTRIX_EPD_1BPP_FRAME_BYTES 15000
#define ZECTRIX_EPD_4BPP_FRAME_BYTES 60000

/** Opaque driver instance. All public operations are synchronous. */
typedef struct zectrix_epd_t* zectrix_epd_handle_t;

typedef struct {
    int x;
    int y;
    int width;
    int height;
} zectrix_epd_rect_t;

typedef struct {
    spi_host_device_t spi_host;
    gpio_num_t pin_cs;
    gpio_num_t pin_dc;
    gpio_num_t pin_reset;
    gpio_num_t pin_busy;
    gpio_num_t pin_mosi;
    gpio_num_t pin_sclk;
    gpio_num_t pin_power;
    int spi_clock_hz;
    uint32_t busy_timeout_ms;
    bool initialize_spi_bus;
} zectrix_epd_config_t;

/** Fill config with the pinout used by zectrix-s3-epaper-4.2. */
void zectrix_epd_get_default_config(zectrix_epd_config_t* config);

/** Allocate the driver and configure GPIO/SPI. The panel power stays off. */
esp_err_t zectrix_epd_new(const zectrix_epd_config_t* config,
                          zectrix_epd_handle_t* out_handle);

/** Release the driver. Powers the panel off first when necessary. */
esp_err_t zectrix_epd_del(zectrix_epd_handle_t handle);

/** Enable the external rail, reset SSD2683 and select its OTP waveform. */
esp_err_t zectrix_epd_power_on(zectrix_epd_handle_t handle);

/** Power down SSD2683 and disable the external panel rail. */
esp_err_t zectrix_epd_power_off(zectrix_epd_handle_t handle);

/** True after power_on and before power_off. */
bool zectrix_epd_is_powered(zectrix_epd_handle_t handle);

/**
 * Full-screen black/white refresh.
 *
 * Format: 400x300, row-major, MSB first, 1=white and 0=black.
 * The buffer must contain exactly ZECTRIX_EPD_1BPP_FRAME_BYTES bytes.
 */
esp_err_t zectrix_epd_refresh_full_1bpp(zectrix_epd_handle_t handle,
                                        const uint8_t* framebuffer,
                                        size_t framebuffer_size);

/**
 * Partial black/white refresh.
 *
 * pixels contains a tightly packed rect.width x rect.height bitmap using the
 * same MSB-first, 1=white convention as full refresh. Each source row starts
 * at the next byte. A successful full 1bpp refresh must precede partial use.
 */
esp_err_t zectrix_epd_refresh_partial_1bpp(zectrix_epd_handle_t handle,
                                           const zectrix_epd_rect_t* rect,
                                           const uint8_t* pixels,
                                           size_t pixels_size);

/**
 * Full-screen 16-gray refresh using the calibrated SSD2683 waveform sequence.
 *
 * Format: 400x300, row-major, two pixels per byte, left pixel in the high
 * nibble, 0=black and 15=white. Partial refresh is intentionally unsupported
 * after this call until another full 1bpp refresh establishes a B/W base.
 */
esp_err_t zectrix_epd_refresh_full_4bpp(zectrix_epd_handle_t handle,
                                        const uint8_t* framebuffer,
                                        size_t framebuffer_size);

/**
 * 4-gray (2bpp) refresh using the panel vendor's own four-level waveform.
 *
 * Format: 400x300, two pixels per byte, left pixel in the high nibble,
 * 0=black, 5=dark gray, 10=light gray, 15=white; anything in between is
 * quantized to the nearest of the four.
 *
 * Unlike the 16-gray path this uses one absolute pass: every code drives to a
 * fixed level, so it does not need a white base and does not accumulate. One
 * refresh is roughly 1.2s instead of 7.5s. A non-null rect limits the update to
 * a full-width horizontal band.
 */
esp_err_t zectrix_epd_refresh_gray4(zectrix_epd_handle_t handle,
                                    const zectrix_epd_rect_t* rect,
                                    const uint8_t* framebuffer,
                                    size_t framebuffer_size);

/**
 * Declare the panel's current image to match this 1bpp frame, without driving
 * the panel. Used after a 4-gray refresh when the caller intends to follow up
 * with 1bpp partial refreshes on regions that contain only pure black and
 * white: those pixels really are in the same state a 1bpp render would leave
 * them in, so the transition baseline is valid. Regions holding intermediate
 * gray must not be partially refreshed this way.
 */
esp_err_t zectrix_epd_adopt_1bpp_base(zectrix_epd_handle_t handle,
                                      const uint8_t* framebuffer,
                                      size_t framebuffer_size);

#ifdef __cplusplus
}
#endif

#endif  // ZECTRIX_EPD_H_
