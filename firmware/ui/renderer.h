#ifndef UI_RENDERER_H
#define UI_RENDERER_H

#include "charger_ui.h"

/* Native LCD dimensions in pixels. */
#define UI_SCREEN_WIDTH 160u
#define UI_SCREEN_HEIGHT 128u
#define LCD_STRIP_HEIGHT 8u
#define LCD_STRIP_PIXELS (UI_SCREEN_WIDTH * LCD_STRIP_HEIGHT)
#define UI_COLOR_BACKGROUND 0x0863u
#define UI_COLOR_CARD       0x224Au
#define UI_COLOR_SELECTED   0xB3E3u
#define UI_COLOR_STOP       0xA9A4u

/* A stream consumes the RGB565 pixels for an inclusive rectangle before
 * returning. The renderer reuses the strip for subsequent transfers. */
typedef int (*LcdPixelStream)(int x0, int y0, int x1_inclusive,
                             int y1_inclusive, const uint16_t *pixels);

typedef enum {
    UI_FONT_MAIN, /* bitmap 5 x 7, AA 6 x 8; advance 6 */
    UI_FONT_TINY, /* bitmap 3 x 5, AA 4 x 6; advance 4 */
    UI_FONT_CARD, /* AA card face 6 x 10; advance 6 */
    UI_FONT_LIST, /* AA menu face 8 x 13; advance 8 */
    UI_FONT_LIST_SELECTED /* AA selected face 8 x 16; advance 8 */
} UiFont;

/* RGB565 drawing calls supplied by a future LCD/host backend.
 * Coordinates are absolute and all rectangles/glyphs stay within 160 x 128.
 * Glyphs are opaque only where their pixels are set; the renderer fills the
 * background first. Fonts must support printable ASCII (including *<>).
 */
typedef struct {
    void *ctx;
    void (*fill_rect)(void *ctx, uint8_t x, uint8_t y,
                      uint8_t width, uint8_t height, uint16_t rgb565);
    void (*glyph)(void *ctx, uint8_t x, uint8_t y, char ascii,
                  UiFont font, uint16_t rgb565);
} UiCanvas;

/* Pure draw operation generation: no key handling, charging, USB or flash. */
void ui_render_160x128(const UiView *view, const UiCanvas *canvas);

#endif
