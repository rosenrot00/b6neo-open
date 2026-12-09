#ifndef APP_SAFE_IO_H
#define APP_SAFE_IO_H

#include <stdbool.h>
#include <stdint.h>

/* Unconditional hardware off: gate and balancer pins low, TIMER0 outputs and
 * counter disabled, and the four PWM pins returned to inputs when supported.
 * Safe before .data/.bss setup and on every fatal or update exit path. */
void safe_io_disarm(void);

static inline uint32_t balance_port_b(uint8_t mask)
{ return ((mask & 0x1Cu) >> 2u) | ((mask & 0x20u) << 5u); }

static inline uint32_t balance_port_c(uint8_t mask)
{ return (mask & 3u) << 4u; }

/* Change only the bleed latches, with the converter hard-off throughout. */
bool board_balance_only_set(uint8_t previous_mask, uint8_t next_mask);
/* Reset-handler entry point; safe to call before .data/.bss initialization. */
void board_safe_boot(void);
/* Readback check of HARD_OFF only. The caller must fail closed when false.
 * A true result does not validate the pin wiring or external analog paths. */
bool board_safe_check(void);
/* Verify the passive mux selector while requiring the output gate and all
 * bleed switches to remain off. The timer must be hard off or in
 * zero-compare idle. PC2 is bit 0 and PC3 is bit 1. */
bool board_passive_mux_check(uint8_t selector);

/* Enter zero-compare idle only after confirming the 72 MHz clock. The output
 * gate and bleed switches remain off. A failed readback returns the board to
 * hard off. */
bool board_idle_enter(void);
bool board_idle_maintain(void);
bool board_idle_check(void);
void board_idle_exit(void);
/* Select the USB-PD input with PB5 and both PWM compares still low. */
bool board_idle_select_usb_pd(void);
/* Transfer TIMER0 ownership to the separate power-stage driver only from a
 * fully verified IDLE_ZERO state with the requested input gate already set.
 * Success changes no hardware registers;
 * the caller must immediately take over readback and must never call
 * board_idle_maintain() while active. Failure hard-disarms. */
bool board_idle_handoff(bool usb_pd);


#endif
