#include "usb_clock.h"

#include <stdint.h>

enum {
    RCU_CFG0 = 0x40021004u,
    RCU_APB1EN = 0x4002101Cu,
    USBDEN = 1u << 23
};
#define USBDPSC_MASK ((UINT32_C(3) << 22) | (UINT32_C(1) << 31))

#ifdef USB_CLOCK_TEST
extern uint32_t usb_clock_test_read(uint32_t address);
extern void usb_clock_test_write(uint32_t address, uint32_t value);
static uint32_t read32(uint32_t address)
{ return usb_clock_test_read(address); }
static void write32(uint32_t address, uint32_t value)
{ usb_clock_test_write(address, value); }
#else
static uint32_t read32(uint32_t address)
{ return *(volatile const uint32_t *)(uintptr_t)address; }
static void write32(uint32_t address, uint32_t value)
{ *(volatile uint32_t *)(uintptr_t)address = value; }
#endif

bool usb_clock_enable_72m(void)
{
    /* RCU_CFG0 SCSS=PLL and APB1PSC=/2 in the current board_clock_72m.
     * The updater may jump to us with USBDEN still set. Gate it off before
     * replacing the divider; this function is only called at app startup. */
    const uint32_t cfg = read32(RCU_CFG0);
    if ((cfg & 12u) != 8u || (cfg & 0x700u) != 0x400u)
        return false;
    if ((cfg & USBDPSC_MASK) == 0u &&
        (read32(RCU_APB1EN) & USBDEN) != 0u)
        return true;
    if (read32(RCU_APB1EN) & USBDEN)
        write32(RCU_APB1EN, read32(RCU_APB1EN) & ~USBDEN);
    write32(RCU_CFG0, cfg & ~USBDPSC_MASK);
    if ((read32(RCU_CFG0) & USBDPSC_MASK) != 0u)
        return false;
    write32(RCU_APB1EN, read32(RCU_APB1EN) | USBDEN);
    return (read32(RCU_APB1EN) & USBDEN) != 0u;
}

void usb_clock_disable(void)
{
    write32(RCU_APB1EN, read32(RCU_APB1EN) & ~USBDEN);
}
