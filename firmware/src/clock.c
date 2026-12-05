#include "clock.h"
#include "safe_io.h"

#include <stdint.h>

enum {
    RCU_CTL       = 0x40021000u,
    RCU_CFG0      = 0x40021004u,
    FMC_WS        = 0x40022000u
};
#define SYST_CSR UINT32_C(0xE000E010)
#define SYST_RVR UINT32_C(0xE000E014)
#define SYST_CVR UINT32_C(0xE000E018)

/* Startup initializes .data before the board clock call. */
static uint32_t hclk_ticks_per_ms = 8000u;

#ifdef CLOCK_TEST
extern uint32_t clock_test_read(uint32_t address);
extern void clock_test_write(uint32_t address, uint32_t value);
static uint32_t read32(uint32_t address)
{ return clock_test_read(address); }
static void write32(uint32_t address, uint32_t value)
{ clock_test_write(address, value); }
#else
static uint32_t read32(uint32_t address)
{ return *(volatile const uint32_t *)(uintptr_t)address; }
static void write32(uint32_t address, uint32_t value)
{ *(volatile uint32_t *)(uintptr_t)address = value; }
#endif

bool board_clock_irc8m(void)
{
    /* Enable the internal oscillator. It is the GD32F30x power-on clock,
     * but a bootloader-to-app jump need not restore power-on RCU state. */
    write32(RCU_CTL, read32(RCU_CTL) | 1u);
    unsigned timeout = 1000000u;
    while ((read32(RCU_CTL) & 2u) == 0u) {
        if (--timeout == 0u) return false;
    }

    /* Switch to IRC8M with the previous APB divisors still in force. This
     * avoids temporarily raising APB1 above its limit if the bootloader was
     * running from a fast PLL. SCSS bits 3:2 confirm the switch. */
    write32(RCU_CFG0, read32(RCU_CFG0) & ~3u);
    timeout = 1000000u;
    while ((read32(RCU_CFG0) & 12u) != 0u) {
        if (--timeout == 0u) return false;
    }

    /* CK_SYS=IRC8M now. AHBPSC[7:4], APB1PSC[10:8], APB2PSC[13:11]
     * all zero select /1, giving an 8 MHz Cortex-M4 HCLK and APB clocks. */
    write32(RCU_CFG0, read32(RCU_CFG0) & ~0x3FF0u);
    if ((read32(RCU_CFG0) & 0x3FFCu) != 0u) return false;
    hclk_ticks_per_ms = 8000u;
    return true;
}

bool board_clock_72m(void)
{
    /* Configure a two-wait-state flash path before switching from IRC8M to
     * the 72 MHz crystal-driven PLL. */
    if ((read32(RCU_CFG0) & 12u) != 0u ||
        hclk_ticks_per_ms != 8000u) return false;
    write32(FMC_WS, read32(FMC_WS) | 0x10u);
    write32(FMC_WS, (read32(FMC_WS) & ~7u) | 2u);
    if ((read32(FMC_WS) & 7u) != 2u) return false;

    /* The updater may have left PLL enabled even though the core has been
     * switched to IRC8M. Disable it before editing PLLSRC/PLLMF. */
    write32(RCU_CTL, read32(RCU_CTL) & ~(1u << 24u));
    unsigned timeout = 1000000u;
    while ((read32(RCU_CTL) & (1u << 25u)) != 0u) {
        if (--timeout == 0u) return false;
    }
    write32(RCU_CTL, read32(RCU_CTL) | (1u << 16u));
    timeout = 1000000u;
    while ((read32(RCU_CTL) & (1u << 17u)) == 0u) {
        if (--timeout == 0u) return false;
    }

    /* HXTAL/1 -> PLL x9; APB1 /2. Clear only the fields owned here. */
    uint32_t cfg = read32(RCU_CFG0);
    cfg = (cfg & ~(0x003F0000u | 0x700u)) |
          0x001D0000u | 0x400u;
    write32(RCU_CFG0, cfg);
    write32(RCU_CTL, read32(RCU_CTL) | (1u << 24u));
    timeout = 1000000u;
    while ((read32(RCU_CTL) & (1u << 25u)) == 0u) {
        if (--timeout == 0u) return false;
    }
    write32(RCU_CFG0, (read32(RCU_CFG0) & ~3u) | 2u);
    timeout = 1000000u;
    while ((read32(RCU_CFG0) & 12u) != 8u) {
        if (--timeout == 0u) {
            /* A failed switch request must not make delay calibration lie. */
            write32(RCU_CFG0, read32(RCU_CFG0) & ~3u);
            timeout = 1000000u;
            while ((read32(RCU_CFG0) & 12u) != 0u) {
                if (--timeout == 0u) for (;;) { }
            }
            return false;
        }
    }
    hclk_ticks_per_ms = 72000u;
    return true;
}

uint32_t board_timer3_prescaler(void)
{
    return hclk_ticks_per_ms == 72000u ? 71u : 7u;
}

void board_delay_ms(void *ctx, uint32_t milliseconds)
{
    (void)ctx;
    if (!milliseconds) return;
    /* SysTick has a 24-bit reload. 8/72 k HCLK ticks = 1 ms.
     * TICKINT stays zero; COUNTFLAG is polled, not interrupted. */
    write32(SYST_CSR, 0u);
    write32(SYST_RVR, hclk_ticks_per_ms - 1u);
    write32(SYST_CVR, 0u);
    write32(SYST_CSR, 5u); /* ENABLE | CLKSOURCE=HCLK */
    while (milliseconds--) {
        uint32_t timeout = 1000000u;
        while ((read32(SYST_CSR) & (1u << 16u)) == 0u) {
            /* Disarm the outputs if the time base stalls. */
            if (--timeout == 0u) {
                board_safe_boot();
                for (;;) { }
            }
        }
    }
    write32(SYST_CSR, 0u);
}
