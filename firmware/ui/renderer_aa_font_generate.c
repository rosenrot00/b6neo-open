/* Host-only generator for renderer_aa_font_data.inc and
 * renderer_aa_font_large_data.inc. Requires FreeType.
 * See THIRD_PARTY_NOTICES.md for the source font.
 */
#include "renderer_bitmap_font.h"

#include <ft2build.h>
#include FT_FREETYPE_H

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

enum { FIRST = 32, LAST = 126, OMEGA_CODEPOINT = 0x03A9,
       SIGMA_CODEPOINT = 0x03A3, SAMPLES = 8 };

static double coverage_at(const FT_Bitmap *bitmap, double x, double y)
{
    int ix = (int)floor(x);
    int iy = (int)floor(y);
    double fx = x - (double)ix;
    double fy = y - (double)iy;
    double sum = 0.0;
    for (int yy = 0; yy < 2; ++yy) {
        int row = iy + yy;
        if (row < 0 || row >= (int)bitmap->rows) continue;
        for (int xx = 0; xx < 2; ++xx) {
            int col = ix + xx;
            if (col < 0 || col >= (int)bitmap->width) continue;
            double weight = (xx ? fx : 1.0 - fx) * (yy ? fy : 1.0 - fy);
            sum += weight * bitmap->buffer[row * bitmap->pitch + col] / 255.0;
        }
    }
    return sum;
}

static int glyph(FT_Face face, int code, int width, int height,
                 int source_scale, int baseline, uint8_t *packed)
{
    if (!FT_Get_Char_Index(face, (FT_ULong)code) ||
        FT_Load_Char(face, (FT_ULong)code, FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL))
        return 1;
    const FT_Bitmap *bitmap = &face->glyph->bitmap;
    if (!bitmap->width || !bitmap->rows) return 0;
    if (bitmap->pixel_mode != FT_PIXEL_MODE_GRAY) return 1;
    double native_width = bitmap->width / (double)source_scale;
    double drawn_width = fmin(native_width, width - 0.5);
    double x0 = ((double)width - drawn_width) / 2.0;
    double ascent = face->glyph->bitmap_top / (double)source_scale;
    double descent = bitmap->rows / (double)source_scale - ascent;
    /* Fit tall glyphs to the cell while keeping their baseline aligned. */
    double height_scale = 1.0;
    if (ascent > baseline) height_scale = baseline / ascent;
    if (descent > height - baseline)
        height_scale = fmin(height_scale, (height - baseline) / descent);
    double y0 = baseline - ascent * height_scale;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            double total = 0.0;
            for (int sy = 0; sy < SAMPLES; ++sy) {
                double ty = y + (sy + 0.5) / SAMPLES;
                double by = (ty - y0) * source_scale / height_scale - 0.5;
                for (int sx = 0; sx < SAMPLES; ++sx) {
                    double tx = x + (sx + 0.5) / SAMPLES;
                    double bx = (tx - x0) * bitmap->width / drawn_width - 0.5;
                    total += coverage_at(bitmap, bx, by);
                }
            }
            double normalized = total / (SAMPLES * SAMPLES);
            /* Slightly lift subpixel strokes that RGB565 would otherwise lose. */
            int alpha = (int)lround(15.0 * pow(normalized, 0.82));
            int index = y * width + x;
            if (index & 1) packed[index / 2] |= (uint8_t)alpha;
            else packed[index / 2] = (uint8_t)(alpha << 4);
        }
    }
    return 0;
}

static int generate(FT_Face face, const char *name, int last, int width, int height,
                    int font_pixels, int source_scale, int baseline)
{
    if (FT_Set_Pixel_Sizes(face, 0, (FT_UInt)font_pixels)) return 1;
    int bytes = width * height / 2;
    printf("static const uint8_t %s[%d][%d] = {\n", name, last - FIRST + 1, bytes);
    for (int slot = FIRST; slot <= last; ++slot) {
        uint8_t packed[64] = {0};
        int code = slot == (int)UI_GLYPH_OMEGA ? OMEGA_CODEPOINT :
                   slot == (int)UI_GLYPH_SIGMA ? SIGMA_CODEPOINT : slot;
        if (glyph(face, code, width, height, source_scale, baseline, packed)) {
            fprintf(stderr, "Could not render U+%04X\n", (unsigned)code);
            return 1;
        }
        if (slot == (int)UI_GLYPH_OMEGA) printf("    /* Omega */ {");
        else if (slot == (int)UI_GLYPH_SIGMA) printf("    /* Sigma */ {");
        else printf("    /* %c */ {", slot == '\\' ? '|' : slot);
        for (int i = 0; i < bytes; ++i)
            printf("%s0x%02X", i ? "," : "", packed[i]);
        printf("}%s\n", slot == last ? "" : ",");
    }
    puts("};");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 3 || (argv[2][0] != 's' && argv[2][0] != 'h' &&
                      argv[2][0] != 'l')) {
        fprintf(stderr, "usage: %s /path/to/font.otf super|hint|large\n",
                argv[0]);
        return 2;
    }
    FT_Library library;
    FT_Face face;
    if (FT_Init_FreeType(&library) || FT_New_Face(library, argv[1], 0, &face))
        return 1;
    int source_scale = argv[2][0] == 'h' ? 1 : 4;
    const char *font_name = FT_Get_Postscript_Name(face);
    printf("/* Generated from %s by renderer_aa_font_generate.c (%s). */\n",
           font_name ? font_name : "the input font",
           source_scale == 1 ? "hinted" : "supersampled");
    int failed = argv[2][0] == 'l'
        ? generate(face, "list_aa", UI_GLYPH_SIGMA, 8, 13, 12 * source_scale,
                   source_scale, 10) ||
          generate(face, "selected_aa", LAST, 8, 16, 15 * source_scale,
                   source_scale, 12)
        : generate(face, "card_aa", LAST, 6, 10, 11 * source_scale,
                   source_scale, 8) ||
          generate(face, "main_aa", LAST, 6, 8, 9 * source_scale,
                   source_scale, 6) ||
          generate(face, "tiny_aa", LAST, 4, 6, 6 * source_scale,
                   source_scale, 4);
    FT_Done_Face(face);
    FT_Done_FreeType(library);
    return failed;
}
