#ifndef APP_LCD_KEYS_H
#define APP_LCD_KEYS_H

#include <stdbool.h>
#include <stdint.h>

/* Raw GPIO pins. Their physical + / - / ENTER labels need device validation. */
enum {
    RAW_KEY_PC14 = 1u << 0,
    RAW_KEY_PA10 = 1u << 1,
    RAW_KEY_PC15 = 1u << 2
};

typedef void (*DelayMsCallback)(void *context, uint32_t milliseconds);

typedef struct {
    /* Supported panel IDs. */
    uint8_t id;
    bool ready;
} Lcd;

/* Initialize the LCD bus and key GPIOs. A recognized panel is cleared before
 * PA15 is asserted. The caller supplies a millisecond delay. */
bool lcd_init(Lcd *lcd, DelayMsCallback delay_ms, void *delay_context);

/* Diagnostic only: initialize one known controller variant without an ID
 * read and display a solid RGB565 color with PA15 asserted. */
bool lcd_probe_color(Lcd *lcd, uint8_t panel_id, uint16_t color,
                        DelayMsCallback delay_ms, void *delay_context);

/* Streams an inclusive RGB565 rectangle within the 160x128 display.
 * Stride is in pixels. The backing storage may be reused on return. */
bool lcd_write_rect(const Lcd *lcd, uint8_t x0, uint8_t y0,
                       uint8_t x1, uint8_t y1, const uint16_t *pixels,
                       unsigned stride);
bool lcd_fill_rect(const Lcd *lcd, uint8_t x0, uint8_t y0,
                      uint8_t x1, uint8_t y1, uint16_t color);

/* Submit at most one render strip. The caller may reuse its pixels on
 * return. Service finishes the window or repairs it with a GPIO write. */
bool lcd_submit_rect(const Lcd *lcd, uint8_t x0, uint8_t y0,
                     uint8_t x1, uint8_t y1, const uint16_t *pixels,
                     unsigned stride);
bool lcd_service_rect(const Lcd *lcd);
bool lcd_rect_pending(void);
void lcd_cancel_rect(void);

/* Active-low raw key levels. This routine does not debounce or assign the
 * three pins to physical key labels. */
uint8_t keys_raw_pressed(void);

#endif
