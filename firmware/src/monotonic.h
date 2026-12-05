#ifndef APP_MONOTONIC_H
#define APP_MONOTONIC_H

#include <stdbool.h>
#include <stdint.h>

/* Start the DWT counter after setting HCLK. Pass 72000 cycles per
 * millisecond at 72 MHz, or 8000 on the 8 MHz fallback. Return whether the
 * hardware counter advances. */
bool monotonic_init(uint32_t cycles_per_ms);

/* Milliseconds since init. Call at least once per CYCCNT wrap interval
 * (about 59 seconds at 72 MHz) for unambiguous elapsed time. */
uint32_t monotonic_ms(void);

/* If DWT is unavailable, the main loop may advance a software fallback
 * by known blocking delays. This cannot account for rendering time and is
 * intended only to keep key input usable on an unsupported core. */
void monotonic_advance_ms(uint32_t milliseconds);

#endif
