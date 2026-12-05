#include "settings_draw.h"

#include "../ui/renderer_bitmap_font.h"

static void fill_rect(void *ctx, uint8_t x, uint8_t y,
                      uint8_t width, uint8_t height, uint16_t color)
{
    UiRgb565Strip *strip = (UiRgb565Strip *)ctx;
    if (!strip || !strip->pixels || !width || !height ||
        strip->stride < strip->width) return;
    unsigned left = x, top = y;
    unsigned right = (unsigned)x + width;
    unsigned bottom = (unsigned)y + height;
    unsigned strip_right = (unsigned)strip->origin_x + strip->width;
    unsigned strip_bottom = (unsigned)strip->origin_y + strip->height;
    if (left < strip->origin_x) left = strip->origin_x;
    if (top < strip->origin_y) top = strip->origin_y;
    if (right > strip_right) right = strip_right;
    if (bottom > strip_bottom) bottom = strip_bottom;
    if (left >= right || top >= bottom) return;
    for (unsigned row = top; row < bottom; ++row) {
        unsigned offset = (row - strip->origin_y) * strip->stride;
        for (unsigned col = left; col < right; ++col)
            strip->pixels[offset + col - strip->origin_x] = color;
    }
}

static void glyph(void *ctx, uint8_t x, uint8_t y, char ascii,
                  UiFont font, uint16_t color)
{
    ui_glyph_rgb565((UiRgb565Strip *)ctx, x, y, ascii, font, color);
}

bool settings_draw(const SettingsState *settings,
                      uint16_t *strip_pixels, uint32_t strip_capacity_pixels,
                      LcdPixelStream stream)
{
    if (!settings || !strip_pixels || !stream ||
        strip_capacity_pixels < LCD_STRIP_PIXELS) return false;
    UiRgb565Strip strip = {
        .pixels = strip_pixels,
        .stride = UI_SCREEN_WIDTH,
        .origin_x = 0u,
        .origin_y = 0u,
        .width = UI_SCREEN_WIDTH,
        .height = LCD_STRIP_HEIGHT,
    };
    UiCanvas canvas = { .ctx = &strip,
                          .fill_rect = fill_rect,
                          .glyph = glyph };
    for (unsigned y = 0u; y < UI_SCREEN_HEIGHT;
         y += LCD_STRIP_HEIGHT) {
        strip.origin_y = (uint8_t)y;
        for (unsigned i = 0u; i < LCD_STRIP_PIXELS; ++i)
            strip_pixels[i] = UI_COLOR_BACKGROUND;
        settings_render(settings, &canvas);
        if (stream(0, (int)y, (int)UI_SCREEN_WIDTH - 1,
                   (int)y + (int)LCD_STRIP_HEIGHT - 1, strip_pixels) != 0)
            return false;
    }
    return true;
}
