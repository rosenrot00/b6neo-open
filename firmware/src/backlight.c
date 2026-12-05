#include "backlight.h"
#include "clock.h"

#include <stdint.h>

/* TIMER3 channel 0 drives PB6 at 5 kHz. Low, Medium and High use 20%, 50%
 * and 90% duty. The prescaler compensates for the 8 MHz clock fallback. PB7
 * is reserved for the fan. */
enum {
    RCU_APB1RST = 0x40021010u,
    RCU_APB1EN = 0x4002101Cu,
    RCU_APB2EN = 0x40021018u,
    GPIOB_CTL0 = 0x40010C00u,
    GPIOB_BOP = 0x40010C10u,
    TIMER3 = 0x40000800u,
    TIMER_CTL0 = 0x00u,
    TIMER_SWEVG = 0x14u,
    TIMER_CHCTL0 = 0x18u,
    TIMER_CHCTL2 = 0x20u,
    TIMER_PSC = 0x28u,
    TIMER_CAR = 0x2Cu,
    TIMER_CH0CV = 0x34u,
    TIMER3_RCU_BIT = 1u << 2u,
    PB6 = 1u << 6u
};

static uint32_t read32(uint32_t address)
{ return *(volatile const uint32_t *)(uintptr_t)address; }

static void write32(uint32_t address, uint32_t value)
{ *(volatile uint32_t *)(uintptr_t)address = value; }

int backlight_on(BacklightLevel level)
{
    if (level != BACKLIGHT_LOW && level != BACKLIGHT_MID &&
        level != BACKLIGHT_HIGH) return 0;

    write32(RCU_APB2EN, read32(RCU_APB2EN) | (1u << 3u));
    write32(RCU_APB1EN, read32(RCU_APB1EN) | TIMER3_RCU_BIT);
    (void)read32(RCU_APB1EN);

    /* Hold PB6 low until its dedicated PWM is configured. */
    write32(GPIOB_BOP, PB6 << 16u);
    write32(GPIOB_CTL0, (read32(GPIOB_CTL0) & ~(15u << 24u)) |
                         (2u << 24u));

    uint32_t rst = read32(RCU_APB1RST);
    write32(RCU_APB1RST, rst | TIMER3_RCU_BIT);
    write32(RCU_APB1RST, rst & ~TIMER3_RCU_BIT);
    write32(TIMER3 + TIMER_CTL0, 0u);
    write32(TIMER3 + TIMER_CHCTL2, 0u);
    /* CH0 PWM mode 0 (110), compare preload, active-high polarity. */
    write32(TIMER3 + TIMER_CHCTL0, 0x68u);
    write32(TIMER3 + TIMER_PSC, board_timer3_prescaler());
    write32(TIMER3 + TIMER_CAR, 199u);
    write32(TIMER3 + TIMER_CH0CV, (199u * (uint32_t)level) / 100u);
    write32(TIMER3 + TIMER_SWEVG, 1u);

    /* The 50 MHz setting is the GPIO output drive speed. The PWM remains at
     * 5 kHz. */
    write32(GPIOB_CTL0, (read32(GPIOB_CTL0) & ~(15u << 24u)) |
                         (11u << 24u));
    write32(TIMER3 + TIMER_CHCTL2, 1u); /* CH0 enable */
    write32(TIMER3 + TIMER_CTL0, 1u);   /* counter enable */
    return 1;
}

void backlight_off(void)
{
    write32(RCU_APB2EN, read32(RCU_APB2EN) | (1u << 3u));
    write32(RCU_APB1EN, read32(RCU_APB1EN) | TIMER3_RCU_BIT);
    (void)read32(RCU_APB1EN);
    write32(TIMER3 + TIMER_CHCTL2, read32(TIMER3 + TIMER_CHCTL2) & ~1u);
    write32(TIMER3 + TIMER_CTL0, read32(TIMER3 + TIMER_CTL0) & ~1u);
    write32(GPIOB_BOP, PB6 << 16u);
    write32(GPIOB_CTL0, (read32(GPIOB_CTL0) & ~(15u << 24u)) |
                         (2u << 24u));
}
