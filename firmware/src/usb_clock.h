#ifndef USB_CLOCK_H
#define USB_CLOCK_H

#include <stdbool.h>

/* For a verified 72 MHz PLL and 36 MHz APB1 only. Enables the GD32F303
 * USBD peripheral clock at PLL/1.5 = 48 MHz. Does not attach USB or
 * touch any charger output. */
bool usb_clock_enable_72m(void);
void usb_clock_disable(void);

#endif
