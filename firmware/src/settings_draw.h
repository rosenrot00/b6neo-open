#ifndef APP_SETTINGS_DRAW_H
#define APP_SETTINGS_DRAW_H

#include <stdbool.h>
#include <stdint.h>

#include "../ui/renderer.h"
#include "../ui/settings_page.h"

bool settings_draw(const SettingsState *settings,
                      uint16_t *strip_pixels, uint32_t strip_capacity_pixels,
                      LcdPixelStream stream);

#endif
