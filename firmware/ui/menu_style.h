#ifndef MENU_STYLE_H
#define MENU_STYLE_H

#include "renderer_bitmap_font.h"

#define MENU_BACKGROUND 0x10c4u
#define MENU_SURFACE    0x1946u
#define MENU_LINE       0x3a8cu
#define MENU_INK        0xf7dfu
#define MENU_MUTED      0xb63au
#define MENU_QUIET      0x84b5u
#define MENU_DISABLED   0x10e4u
#define MENU_DIM_INK    0x7c32u
#define MENU_FOCUS      0x973eu
#define MENU_FOCUS_INK  0x1126u
#define MENU_INFO_BAND  0x21eau

#define MENU_LIST_TOP_INSET 2u
#define MENU_LIST_ROW_PITCH 18u

enum {
    MENU_STATUS_BAR_HEIGHT = 18u,
    MENU_STATUS_TEXT_Y = (MENU_STATUS_BAR_HEIGHT - UI_FONT_LIST_CAP_HEIGHT + 1u) / 2u,
    MENU_FOOTER_TEXT_Y = UI_SCREEN_HEIGHT - MENU_STATUS_TEXT_Y - UI_FONT_LIST_CAP_HEIGHT,
    MENU_FOOTER_ARROW_Y = MENU_FOOTER_TEXT_Y + 4u
};

static inline void menu_vertical_arrow(const UiCanvas *canvas, uint8_t x,
                                      uint8_t y, bool up, uint16_t ink)
{
    for (uint8_t row = 0u; row < 4u; ++row) {
        uint8_t half = up ? row : 3u - row;
        canvas->fill_rect(canvas->ctx, x - half, y + row, 1u + 2u * half, 1u, ink);
    }
}

static inline void menu_scrollbar(const UiCanvas *canvas, unsigned track_y,
                                  unsigned track_height, unsigned first,
                                  unsigned visible, unsigned total)
{
    if (visible == 0u || visible >= total) return;
    const unsigned thumb_height = track_height * visible / total;
    const unsigned thumb_y = track_y +
        (track_height - thumb_height) * first / (total - visible);
    canvas->fill_rect(canvas->ctx, UI_SCREEN_WIDTH - 2u, (uint8_t)track_y,
                      2u, (uint8_t)track_height, MENU_LINE);
    canvas->fill_rect(canvas->ctx, UI_SCREEN_WIDTH - 2u, (uint8_t)thumb_y,
                      2u, (uint8_t)thumb_height, MENU_INK);
}

#endif
