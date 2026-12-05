#include "dirty_refresh.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

static uint16_t desired[UI_SCREEN_WIDTH * UI_SCREEN_HEIGHT];
static uint16_t shown[UI_SCREEN_WIDTH * UI_SCREEN_HEIGHT];
static unsigned calls;
static unsigned words_sent;
static int last_x0, last_y0, last_x1, last_y1;
static bool fail_transfer;
static bool refuse_submission;

static int physical(int x0, int y0, int x1, int y1, const uint16_t *pixels,
                    unsigned stride)
{
    assert(x0 >= 0 && x0 <= x1 && x1 < (int)UI_SCREEN_WIDTH);
    assert(y0 >= 0 && y0 <= y1 && y1 < (int)UI_SCREEN_HEIGHT);
    const unsigned width = (unsigned)(x1 - x0 + 1);
    assert(stride >= width);
    ++calls;
    last_x0 = x0;
    last_x1 = x1;
    last_y0 = y0;
    last_y1 = y1;
    for (int y = y0; y <= y1; ++y)
        for (unsigned col = 0u; col < width; ++col)
            shown[(unsigned)y * UI_SCREEN_WIDTH + (unsigned)x0 + col] =
                pixels[(unsigned)(y - y0) * stride + col];
    words_sent += (unsigned)(y1 - y0 + 1) * width;
    return fail_transfer ? -1 : 0;
}

static void render_frame(DirtyLcdStream stream)
{
    calls = words_sent = 0u;
    dirty_begin(stream);
    for (unsigned y = 0u; y < UI_SCREEN_HEIGHT;
         y += LCD_STRIP_HEIGHT)
        assert(dirty_stream(0, (int)y,
                               (int)UI_SCREEN_WIDTH - 1,
                               (int)(y + LCD_STRIP_HEIGHT - 1),
                               desired + y * UI_SCREEN_WIDTH) == 0);
    assert(dirty_end(true));
}

static void frame(void)
{
    render_frame(physical);
    for (unsigned i = 0u;
         i < UI_SCREEN_WIDTH * UI_SCREEN_HEIGHT; ++i)
        assert(shown[i] == desired[i]);
}

static int submit(int x0, int y0, int x1, int y1,
                  const uint16_t *pixels, unsigned stride)
{
    if (refuse_submission) return -1;
    assert(y1 - y0 < (int)LCD_STRIP_HEIGHT);
    return physical(x0, y0, x1, y1, pixels, stride);
}

static void check_queue(void)
{
    dirty_invalidate();
    render_frame(dirty_enqueue);
    assert(calls == 0u && dirty_pending());
    refuse_submission = true;
    assert(!dirty_submit_next(submit));
    assert(dirty_pending() && calls == 0u);
    refuse_submission = false;
    while (dirty_pending()) assert(dirty_submit_next(submit));
    assert(calls == UI_SCREEN_HEIGHT / LCD_STRIP_HEIGHT);

    /* A field crossing a strip boundary queues both parts. A replacement
     * before the first submission uses the newest pixel in the cache. */
    uint16_t field[] = { 1u, 2u };
    assert(dirty_update(dirty_enqueue, 1, 7, 1, 8, field) == 0);
    field[0] = 3u;
    assert(dirty_update(dirty_enqueue, 1, 7, 1, 8, field) == 0);
    field[0] = 4u;
    assert(dirty_submit_next(submit) && dirty_pending());
    assert(last_y0 == 7 && last_y1 == 7 && shown[7u * UI_SCREEN_WIDTH + 1u] == 3u);
    assert(dirty_submit_next(submit) && !dirty_pending());
    assert(last_y0 == 8 && last_y1 == 8 && shown[8u * UI_SCREEN_WIDTH + 1u] == 2u);
}

int main(void)
{
    frame();
    assert(calls == UI_SCREEN_HEIGHT / LCD_STRIP_HEIGHT);
    assert(words_sent == UI_SCREEN_WIDTH * UI_SCREEN_HEIGHT);

    frame();
    assert(calls == 0u && words_sent == 0u);

    desired[20u * UI_SCREEN_WIDTH + 5u] = 0xF800u;
    frame();
    assert(calls == 1u && words_sent == 1u);
    assert(last_x0 == 5 && last_x1 == 5);
    assert(last_y0 == 20 && last_y1 == 20);

    desired[26u * UI_SCREEN_WIDTH + 10u] = 0x07E0u;
    desired[30u * UI_SCREEN_WIDTH + 11u] = 0x001Fu;
    frame();
    assert(calls == 1u && words_sent == 10u);
    assert(last_x0 == 10 && last_x1 == 11);
    assert(last_y0 == 26 && last_y1 == 30);

    /* Active fields share the cache with full frames, including redraw
     * when a field or page later replaces a previously drawn region. */
    const uint16_t field[] = { 0u, 0u, 2u, 3u, 0u, 0u };
    words_sent = calls = 0u;
    assert(dirty_update(physical, 100, 8, 101, 10, field) == 0);
    assert(calls == 1u && words_sent == 2u);
    assert(last_x0 == 100 && last_x1 == 101);
    assert(last_y0 == 9 && last_y1 == 9);
    assert(dirty_update(physical, 100, 8, 101, 10, field) == 0);
    assert(calls == 1u && words_sent == 2u);
    frame();
    assert(calls == 1u && words_sent == 2u);

    fail_transfer = true;
    dirty_begin(physical);
    desired[7] = 0x1234u;
    assert(dirty_stream(0, 0, 159, 7, desired) == -1);
    assert(!dirty_end(true));
    fail_transfer = false;
    frame();
    assert(words_sent == UI_SCREEN_WIDTH * UI_SCREEN_HEIGHT);

    dirty_invalidate();
    frame();
    assert(words_sent == UI_SCREEN_WIDTH * UI_SCREEN_HEIGHT);

    /* A partial draw cannot establish a valid complete-screen cache. */
    dirty_begin(physical);
    assert(dirty_stream(0, 0, 159, 7, desired) == 0);
    assert(!dirty_end(true));
    frame();
    assert(words_sent == UI_SCREEN_WIDTH * UI_SCREEN_HEIGHT);
    check_queue();
    puts("dirty refresh: full, identical, cropped, live, failed, partial passed");
    return 0;
}
