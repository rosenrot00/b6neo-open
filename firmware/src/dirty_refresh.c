#include "dirty_refresh.h"

#include <stdint.h>

enum { WIDTH = UI_SCREEN_WIDTH, HEIGHT = UI_SCREEN_HEIGHT };

static uint16_t previous[WIDTH * HEIGHT];
static uint32_t seen_rows[HEIGHT / 32u];
static DirtyLcdStream physical;
static bool cache_valid;
static bool frame_active;
static bool frame_failed;

enum { BANDS = HEIGHT / LCD_STRIP_HEIGHT };
typedef struct { uint8_t x0, y0, x1, y1; } DirtyBand;
static DirtyBand queued[BANDS];
static uint16_t queued_bands;

int dirty_enqueue(int x0, int y0, int x1, int y1,
                  const uint16_t *pixels, unsigned stride)
{
    (void)pixels;
    (void)stride;
    const unsigned first = (unsigned)y0 / LCD_STRIP_HEIGHT;
    const unsigned last = (unsigned)y1 / LCD_STRIP_HEIGHT;
    for (unsigned i = first; i <= last; ++i) {
        const unsigned top = i * LCD_STRIP_HEIGHT;
        DirtyBand band = {
            (uint8_t)x0, (uint8_t)(i == first ? (unsigned)y0 : top),
            (uint8_t)x1,
            (uint8_t)(i == last ? (unsigned)y1 : top + LCD_STRIP_HEIGHT - 1u)
        };
        const unsigned bit = 1u << i;
        if (queued_bands & bit) {
            const DirtyBand old = queued[i];
            if (old.x0 < band.x0) band.x0 = old.x0;
            if (old.y0 < band.y0) band.y0 = old.y0;
            if (old.x1 > band.x1) band.x1 = old.x1;
            if (old.y1 > band.y1) band.y1 = old.y1;
        }
        queued[i] = band;
        queued_bands |= bit;
    }
    return 0;
}

bool dirty_submit_next(DirtyLcdStream submit)
{
    if (!queued_bands) return true;
    const unsigned band_index = (unsigned)__builtin_ctz((unsigned)queued_bands);
    const DirtyBand band = queued[band_index];
    if (submit(band.x0, band.y0, band.x1, band.y1,
               previous + (unsigned)band.y0 * WIDTH + band.x0, WIDTH) != 0)
        return false;
    queued_bands &= ~(1u << band_index);
    return true;
}

bool dirty_pending(void) { return queued_bands != 0u; }

void dirty_begin(DirtyLcdStream physical_stream)
{
    physical = physical_stream;
    frame_active = physical_stream != 0;
    frame_failed = !frame_active;
    for (unsigned i = 0u; i < HEIGHT / 32u; ++i)
        seen_rows[i] = 0u;
}

int dirty_update(DirtyLcdStream physical_stream, int x0, int y0,
                    int x1, int y1, const uint16_t *pixels)
{
    if (!physical_stream || !pixels || x0 < 0 || y0 < 0 ||
        x1 < x0 || x1 >= WIDTH || y1 < y0 || y1 >= HEIGHT)
        return -1;
    const unsigned width = (unsigned)(x1 - x0 + 1);
    const unsigned height = (unsigned)(y1 - y0 + 1);
    uint16_t *const cached = previous + (unsigned)y0 * WIDTH + (unsigned)x0;
    unsigned left = 0u, right = width - 1u;
    unsigned top = 0u, bottom = height - 1u;
    if (cache_valid) {
        left = width;
        right = 0u;
        top = height;
        bottom = 0u;
        for (unsigned row = 0u; row < height; ++row) {
            const uint16_t *src = pixels + row * width;
            const uint16_t *old = cached + row * WIDTH;
            unsigned first = 0u;
            while (first < width && src[first] == old[first]) ++first;
            if (first == width) continue;
            unsigned last = width - 1u;
            while (last > first && src[last] == old[last]) --last;
            if (first < left) left = first;
            if (last > right) right = last;
            if (top == height) top = row;
            bottom = row;
        }
        if (top == height) return 0;
    }

    for (unsigned row = top; row <= bottom; ++row) {
        uint16_t *dst = cached + row * WIDTH;
        const uint16_t *src = pixels + row * width;
        for (unsigned col = left; col <= right; ++col)
            dst[col] = src[col];
    }
    /* The queue can now submit the latest pixels even after the caller
     * reuses its render buffer. Synchronous streams use the same image. */
    const int result = physical_stream(x0 + (int)left, y0 + (int)top,
        x0 + (int)right, y0 + (int)bottom, cached + top * WIDTH + left, WIDTH);
    if (result != 0) cache_valid = false;
    return result;
}

int dirty_stream(int x0, int y0, int x1, int y1, const uint16_t *pixels)
{
    if (!frame_active || frame_failed || x0 != 0 || x1 != WIDTH - 1) {
        frame_failed = true;
        return -1;
    }
    int rc = dirty_update(physical, x0, y0, x1, y1, pixels);
    if (rc != 0) {
        frame_failed = true;
        return rc;
    }
    for (unsigned y = (unsigned)y0; y <= (unsigned)y1; ++y)
        seen_rows[y / 32u] |= 1u << (y % 32u);
    return 0;
}

bool dirty_end(bool render_ok)
{
    bool complete = frame_active && !frame_failed && render_ok;
    for (unsigned i = 0u; i < HEIGHT / 32u; ++i)
        complete = complete && seen_rows[i] == UINT32_MAX;
    cache_valid = complete;
    frame_active = false;
    physical = 0;
    return complete;
}

void dirty_invalidate(void)
{
    cache_valid = false;
}
