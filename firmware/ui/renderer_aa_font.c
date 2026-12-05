#include "renderer_bitmap_font.h"

/* 4-bit coverage for printable ASCII and the list font's extra symbols. */
#include "renderer_aa_font_data.inc"
#include "renderer_aa_font_large_data.inc"

uint8_t ui_font_width(UiFont size)
{ return size == UI_FONT_TINY ? 4u :
         size == UI_FONT_LIST || size == UI_FONT_LIST_SELECTED ? 8u : 6u; }

uint8_t ui_font_height(UiFont size)
{ return size == UI_FONT_LIST_SELECTED ? 16u :
         size == UI_FONT_LIST ? 13u :
         size == UI_FONT_CARD ? 10u : size == UI_FONT_MAIN ? 8u : 6u; }

static const uint8_t *glyph_bitmap(UiFont font, unsigned code)
{
    const unsigned last = font == UI_FONT_LIST ? UI_GLYPH_SIGMA : 126u;
    if (code < 32u || code > last) code = '?';
    code -= 32u;
    switch (font) {
    case UI_FONT_LIST_SELECTED: return selected_aa[code];
    case UI_FONT_LIST: return list_aa[code];
    case UI_FONT_CARD: return card_aa[code];
    case UI_FONT_MAIN: return main_aa[code];
    default: return tiny_aa[code];
    }
}

static bool row_has_ink(const uint8_t *pixels, unsigned size)
{
    for (unsigned i = 0u; i < size; ++i)
        if (pixels[i]) return true;
    return false;
}

unsigned ui_font_center_y(UiFont font, unsigned row_y, unsigned row_height,
                          const char *text, unsigned count)
{
    const int font_height = ui_font_height(font);
    const unsigned bytes_per_row = ui_font_width(font) / 2u;
    int top = font_height;
    int bottom = -1;
    for (unsigned i = 0u; i < count; ++i) {
        const uint8_t *glyph = glyph_bitmap(font, (unsigned char)text[i]);
        for (int row = 0; row < top; ++row) {
            if (row_has_ink(glyph + row * bytes_per_row, bytes_per_row)) {
                top = row;
                break;
            }
        }
        for (int row = font_height - 1; row > bottom; --row) {
            if (row_has_ink(glyph + row * bytes_per_row, bytes_per_row)) {
                bottom = row;
                break;
            }
        }
        if (top == 0 && bottom == font_height - 1) break;
    }
    if (bottom < top) return row_y;
    const int ink_height = bottom - top + 1;
    const int inset = ((int)row_height - ink_height + 1) / 2;
    const int y = (int)row_y + inset - top;
    return y > 0 ? (unsigned)y : 0u;
}

static uint8_t coverage(const uint8_t *glyph, unsigned index)
{
    uint8_t byte = glyph[index / 2u];
    return (index & 1u) ? (uint8_t)(byte & 15u)
                        : (uint8_t)(byte >> 4u);
}

uint8_t ui_font_row(UiFont size, char ascii, uint8_t row)
{
    unsigned width = ui_font_width(size);
    if (row >= ui_font_height(size)) return 0u;
    const uint8_t *glyph = glyph_bitmap(size, (unsigned char)ascii);
    uint8_t bits = 0u;
    for (unsigned col = 0u; col < width; ++col)
        if (coverage(glyph, row * width + col) >= 8u)
            bits |= (uint8_t)(1u << (width - 1u - col));
    return bits;
}

static uint16_t blend_rgb565(uint16_t background, uint16_t foreground,
                             unsigned alpha)
{
    if (alpha == 15u) return foreground;
    if (!alpha) return background;
    unsigned inverse = 15u - alpha;
    unsigned red = (((background >> 11u) & 31u) * inverse +
                    ((foreground >> 11u) & 31u) * alpha + 7u) / 15u;
    unsigned green = (((background >> 5u) & 63u) * inverse +
                      ((foreground >> 5u) & 63u) * alpha + 7u) / 15u;
    unsigned blue = ((background & 31u) * inverse +
                     (foreground & 31u) * alpha + 7u) / 15u;
    return (uint16_t)((red << 11u) | (green << 5u) | blue);
}

void ui_glyph_rgb565(UiRgb565Strip *strip, uint8_t x, uint8_t y,
                        char ascii, UiFont size, uint16_t color)
{
    if (!strip || !strip->pixels || !strip->width || !strip->height ||
        strip->stride < strip->width) return;
    unsigned width = ui_font_width(size);
    unsigned height = ui_font_height(size);
    const uint8_t *glyph = glyph_bitmap(size, (unsigned char)ascii);
    for (unsigned row = 0; row < height; ++row) {
        unsigned absolute_y = (unsigned)y + row;
        if (absolute_y < strip->origin_y ||
            absolute_y >= (unsigned)strip->origin_y + strip->height) continue;
        for (unsigned col = 0; col < width; ++col) {
            unsigned absolute_x = (unsigned)x + col;
            if (absolute_x < strip->origin_x ||
                absolute_x >= (unsigned)strip->origin_x + strip->width) continue;
            unsigned alpha = coverage(glyph, row * width + col);
            if (!alpha) continue;
            unsigned local_x = absolute_x - strip->origin_x;
            unsigned local_y = absolute_y - strip->origin_y;
            uint16_t *pixel = &strip->pixels[local_y * strip->stride + local_x];
            *pixel = blend_rgb565(*pixel, color, alpha);
        }
    }
}
