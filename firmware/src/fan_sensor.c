#include "fan_sensor.h"
#include "clock.h"

#include <stdint.h>

enum {
    RCU_CFG0 = 0x40021004u,
    RCU_APB2RST = 0x4002100Cu,
    RCU_APB2EN = 0x40021018u,
    RCU_CFG1 = 0x4002102Cu,
    GPIOC_CTL0 = 0x40011000u,
    ADC0_STAT = 0x40012400u,
    ADC0_CTL0 = 0x40012404u,
    ADC0_CTL1 = 0x40012408u,
    ADC0_SAMPT0 = 0x4001240Cu,
    ADC0_RSQ0 = 0x4001242Cu,
    ADC0_RSQ2 = 0x40012434u,
    ADC0_RDATA = 0x4001244Cu
};

static uint32_t read32(uint32_t address)
{ return *(volatile const uint32_t *)(uintptr_t)address; }

static void write32(uint32_t address, uint32_t value)
{ *(volatile uint32_t *)(uintptr_t)address = value; }

static bool await_clear(uint32_t address, uint32_t mask)
{
    for (unsigned timeout = 0u; timeout < 500000u; ++timeout)
        if ((read32(address) & mask) == 0u) return true;
    return false;
}

bool fan_sensor_init(void)
{
    /* PC1 is ADC channel 11. Keep the ADC clock within its limit even when
     * HCLK runs at 72 MHz. Leave the cell mux GPIOs untouched. */
    write32(RCU_APB2EN, read32(RCU_APB2EN) | (1u << 4u) | (1u << 9u));
    (void)read32(RCU_APB2EN);
    write32(GPIOC_CTL0, read32(GPIOC_CTL0) & ~(15u << 4u));
    write32(RCU_CFG1, read32(RCU_CFG1) & ~(1u << 29u));
    write32(RCU_CFG0, (read32(RCU_CFG0) &
           ~((3u << 14u) | (1u << 28u))) | (2u << 14u));
    uint32_t reset = read32(RCU_APB2RST);
    write32(RCU_APB2RST, reset | (1u << 9u));
    write32(RCU_APB2RST, reset & ~(1u << 9u));

    write32(ADC0_CTL0, 0u);
    write32(ADC0_CTL1, 0u);
    write32(ADC0_SAMPT0, 6u << 3u); /* Channel 11: 71.5 ADC cycles. */
    write32(ADC0_RSQ0, 0u);          /* One conversion. */
    write32(ADC0_RSQ2, 11u);         /* Routine rank 0 = ADC11. */
    write32(ADC0_CTL1, 1u);         /* ADCON */
    board_delay_ms(0, 2u);
    write32(ADC0_CTL1, read32(ADC0_CTL1) | (1u << 3u));
    if (!await_clear(ADC0_CTL1, 1u << 3u)) return false;
    write32(ADC0_CTL1, read32(ADC0_CTL1) | (1u << 2u));
    if (!await_clear(ADC0_CTL1, 1u << 2u)) return false;
    write32(ADC0_CTL1, 1u | (7u << 17u) | (1u << 20u));
    return true;
}

static bool sample_one(uint16_t *sample)
{
    write32(ADC0_STAT, 0u);          /* Clear stale EOC. */
    write32(ADC0_CTL1, read32(ADC0_CTL1) | (1u << 22u));
    for (unsigned timeout = 0u; timeout < 100000u; ++timeout) {
        if ((read32(ADC0_STAT) & (1u << 1u)) != 0u) {
            *sample = (uint16_t)(read32(ADC0_RDATA) & 0xFFFu);
            return true;
        }
    }
    return false;
}

bool fan_sensor_read(uint16_t *adc_raw)
{
    if (!adc_raw) return false;
    uint16_t sorted[32];
    for (unsigned i = 0u; i < 36u; ++i) {
        uint16_t value;
        if (!sample_one(&value)) return false;
        if (i < 4u) continue; /* Discard the first four conversions after selecting the thermistor input. */
        unsigned used = i - 4u;
        while (used && sorted[used - 1u] > value) {
            sorted[used] = sorted[used - 1u];
            --used;
        }
        sorted[used] = value;
    }
    uint32_t sum = 0u;
    for (unsigned i = 8u; i < 24u; ++i) sum += sorted[i];
    *adc_raw = (uint16_t)(sum / 16u);
    return true;
}
