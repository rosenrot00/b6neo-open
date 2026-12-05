#ifndef APP_BACKLIGHT_H
#define APP_BACKLIGHT_H

/* The backlight uses TIMER3 channel 0 on PB6. PB7 remains available for the
 * fan. */
typedef enum {
    BACKLIGHT_LOW = 20,
    BACKLIGHT_MID = 50,
    BACKLIGHT_HIGH = 90
} BacklightLevel;

/* Requires the 8 MHz IRC8M clock established by board_clock_irc8m().
 * Starts a 5 kHz active-high PWM; returns false for an unsupported level. */
int backlight_on(BacklightLevel level);
void backlight_off(void);

#endif
