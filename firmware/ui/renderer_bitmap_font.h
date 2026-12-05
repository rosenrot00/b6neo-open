#ifndef UI_RENDERER_BITMAP_FONT_H
#define UI_RENDERER_BITMAP_FONT_H

#include "renderer.h"

/* Single-byte symbols used by the display's list font. */
#define UI_GLYPH_OMEGA 127u
#define UI_GLYPH_SIGMA 128u

/* Visible pixel height of top-aligned list glyphs without descenders. */
#define UI_FONT_LIST_CAP_HEIGHT 11u

/* Thresholded glyph row; bit width is ui_font_width(font), with the
 * leftmost pixel at bit width-1. Bitmap and AA implementations share this API.
 */
uint8_t ui_font_row(UiFont font, char ascii, uint8_t row);
uint8_t ui_font_width(UiFont font);
uint8_t ui_font_height(UiFont font);

/* Align the visible glyphs, including descenders, to the middle of a row. */
unsigned ui_font_center_y(UiFont font, unsigned row_y, unsigned row_height,
                          const char *text, unsigned count);

/* A caller-owned RGB565 rectangle in absolute 160 x 128 screen coordinates.
 * stride is in pixels; origin is the screen position of pixels[0]. The device
 * may provide a 160 x 8 strip and flush it after rendering. No allocation.
 */
typedef struct {
    uint16_t *pixels;
    uint16_t stride;
    uint8_t origin_x, origin_y, width, height;
} UiRgb565Strip;

/* Draw only glyph pixels that intersect the strip. The AA implementation
 * blends partial coverage with the existing RGB565 background pixel. Safe to
 * call for a glyph wholly outside the strip. Caller fills the background.
 */
void ui_glyph_rgb565(UiRgb565Strip *strip, uint8_t x, uint8_t y,
                        char ascii, UiFont font, uint16_t color);

#endif
