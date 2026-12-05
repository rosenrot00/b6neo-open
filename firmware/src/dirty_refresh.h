#ifndef APP_DIRTY_REFRESH_H
#define APP_DIRTY_REFRESH_H

#include <stdbool.h>

#include "../ui/renderer.h"

/* Stride is the distance in pixels between consecutive source rows. */
typedef int (*DirtyLcdStream)(int x0, int y0, int x1_inclusive,
                                 int y1_inclusive, const uint16_t *pixels,
                                 unsigned stride);

/* Device-only LCD stream filter. begin() / end() enclose one complete
 * top-to-bottom render. Pass dirty_stream as the renderer's callback.
 * A single exact 160x128 RGB565 cache lives in .bss (40,960 bytes).
 * This module is non-reentrant; the firmware has one cooperative GUI loop. */
void dirty_begin(DirtyLcdStream physical_stream);
int dirty_stream(int x0, int y0, int x1_inclusive, int y1_inclusive,
                    const uint16_t *pixels);
/* Applies a packed rectangle outside a complete render using the same cache.
 * Cropping is enabled once a complete render has established the cache. */
int dirty_update(DirtyLcdStream physical_stream, int x0, int y0,
                    int x1_inclusive, int y1_inclusive, const uint16_t *pixels);
/* A failed or incomplete frame invalidates the cache. */
bool dirty_end(bool render_ok);
void dirty_invalidate(void);

/* Use as the render callback to defer physical output and coalesce updates.
 * The submit callback must copy or consume the pixels before returning. */
int dirty_enqueue(int x0, int y0, int x1, int y1,
                  const uint16_t *pixels, unsigned stride);
bool dirty_submit_next(DirtyLcdStream submit);
bool dirty_pending(void);

#endif
