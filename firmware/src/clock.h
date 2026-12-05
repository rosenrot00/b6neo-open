#ifndef APP_CLOCK_H
#define APP_CLOCK_H

#include <stdbool.h>
#include <stdint.h>

/* Select GD32F30x IRC8M (8 MHz) as CK_SYS and set AHB/APB dividers to 1.
 * Call with IRQs disabled after board_safe_boot(). False means the clock
 * did not stabilize/switch within a bounded poll; caller must fail closed. */
bool board_clock_irc8m(void);

/* Switch from IRC8M to HXTAL at 8 MHz with a 9× PLL. HCLK and APB2 run at 72
 * MHz, APB1 at 36 MHz. On failure the board stays on or returns to IRC8M. */
bool board_clock_72m(void);

/* TIMER3 receives HCLK at both supported clock setups: at 72 MHz APB1 is
 * divided by two, causing the timer's standard 2x APB1 clock multiplier. */
uint32_t board_timer3_prescaler(void);

/* Polling delay for the display driver at the currently selected HCLK.
 * The ctx argument matches the display callback ABI and is unused. */
void board_delay_ms(void *ctx, uint32_t milliseconds);

#endif
