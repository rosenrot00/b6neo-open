#include "input_measure.h"
#include "calibration_block.h"

#include <stdint.h>

enum {
    RCU_APB2EN = 0x40021018u,
    GPIOA_CTL0 = 0x40010800u,
    ADC0_STAT = 0x40012400u,
    ADC0_CTL1 = 0x40012408u,
    ADC0_SAMPT1 = 0x40012410u,
    ADC0_RSQ0 = 0x4001242Cu,
    ADC0_RSQ2 = 0x40012434u,
    ADC0_RDATA = 0x4001244Cu,
    CAL_INPUT_FACTOR = 0x0807F818u,
    ADC_CHANNEL_INPUT = 5u,
    ADC_CHANNEL_FAN = 11u,
    ADC_SAMPLES = 36u,
    ADC_DISCARD = 4u,
    ADC_SORTED = 32u
};

#ifdef INPUT_MEASURE_TEST
extern uint32_t input_test_read32(uint32_t address);
extern void input_test_write32(uint32_t address, uint32_t value);
static uint32_t read32(uint32_t address) { return input_test_read32(address); }
static void write32(uint32_t address, uint32_t value)
{ input_test_write32(address, value); }
#else
static uint32_t read32(uint32_t address)
{ return *(volatile const uint32_t *)(uintptr_t)address; }
static void write32(uint32_t address, uint32_t value)
{ *(volatile uint32_t *)(uintptr_t)address = value; }
#endif

static uint32_t calibration_bits;
static bool calibration_ok;

static bool factor_q14(uint32_t bits, uint32_t *fixed)
{
    if ((bits >> 31u) || !fixed) return false;
    unsigned exponent = (bits >> 23u) & 0xFFu;
    if (exponent == 0u || exponent == 255u) return false;
    int shift = 136 - (int)exponent; /* mantissa * 2^(exp_unbiased-9) */
    if (shift < 0 || shift > 23) return false;
    uint32_t q14 = ((bits & 0x7FFFFFu) | 0x800000u) >> (unsigned)shift;
    /* A 20 V factory calibration of the 12-bit ADC must be positive and
     * finite. Leave generous headroom for analogue board tolerances. */
    if (q14 < 819u || q14 > 32768u) return false; /* 0.05 .. 2.0 */
    *fixed = q14;
    return true;
}

bool input_voltage_from_adc(uint16_t adc_raw, uint32_t factor_bits,
                            uint16_t *millivolts)
{
    if (!millivolts || adc_raw == 0u || adc_raw > 4095u) return false;
    uint32_t q14;
    if (!factor_q14(factor_bits, &q14)) return false;
    /* Each filtered ADC count is scaled by 16. The Q14 coefficient retains
     * that scale without floating-point arithmetic. */
    uint32_t value = ((uint32_t)adc_raw * q14 + 512u) >> 10u;
    if (value > 30000u) return false;
    *millivolts = (uint16_t)value;
    return true;
}

bool input_init(void)
{
    uint32_t block[CALIBRATION_BLOCK_WORDS];
    for (unsigned i = 0u; i < CALIBRATION_BLOCK_WORDS; ++i)
        block[i] = read32(CALIBRATION_BLOCK_ADDRESS + 4u * i);
    calibration_bits = block[6];
    uint32_t q14;
    calibration_ok = calibration_block_valid(block) &&
                     factor_q14(calibration_bits, &q14);
    if (!calibration_ok) return false;

    /* Input voltage is sampled on PA5/ADC5 using calibration factor 6. */
    write32(RCU_APB2EN, read32(RCU_APB2EN) | (1u << 2u));
    (void)read32(RCU_APB2EN);
    write32(GPIOA_CTL0, read32(GPIOA_CTL0) & ~(15u << 20u));
    return true;
}

static bool sample_one(uint16_t *sample)
{
    write32(ADC0_STAT, 0u);
    write32(ADC0_CTL1, read32(ADC0_CTL1) | (1u << 22u));
    for (unsigned timeout = 0u; timeout < 100000u; ++timeout) {
        if ((read32(ADC0_STAT) & (1u << 1u)) != 0u) {
            *sample = (uint16_t)(read32(ADC0_RDATA) & 0xFFFu);
            return true;
        }
    }
    return false;
}

static bool filtered_raw(uint16_t *raw)
{
    uint16_t sorted[ADC_SORTED];
    for (unsigned i = 0u; i < ADC_SAMPLES; ++i) {
        uint16_t value;
        if (!sample_one(&value)) return false;
        if (i < ADC_DISCARD) continue;
        unsigned used = i - ADC_DISCARD;
        while (used && sorted[used - 1u] > value) {
            sorted[used] = sorted[used - 1u];
            --used;
        }
        sorted[used] = value;
    }
    uint32_t sum = 0u;
    for (unsigned i = 8u; i < 24u; ++i) sum += sorted[i];
    *raw = (uint16_t)(sum / 16u);
    return true;
}

bool input_read(InputSample *sample)
{
    if (!sample) return false;
    *sample = (InputSample){0};
    if (!calibration_ok) return false;
    /* No concurrent ADC client exists: main.c calls each sampler in its
     * polling loop. Refuse to act if fan_sensor.c has not initialized ADC0. */
    uint32_t sequence = read32(ADC0_RSQ2);
    uint32_t sample_time = read32(ADC0_SAMPT1);
    if ((read32(ADC0_CTL1) & 1u) == 0u ||
        (read32(ADC0_RSQ0) >> 20u) != 0u ||
        (sequence & 31u) != ADC_CHANNEL_FAN) return false;

    write32(ADC0_SAMPT1, (sample_time & ~(7u << 15u)) | (6u << 15u));
    write32(ADC0_RSQ2, (sequence & ~31u) | ADC_CHANNEL_INPUT);
    uint16_t raw = 0u, millivolts = 0u;
    bool ok = filtered_raw(&raw) &&
              input_voltage_from_adc(raw, calibration_bits, &millivolts);
    write32(ADC0_RSQ2, sequence);
    write32(ADC0_SAMPT1, sample_time);
    if (!ok) return false;
    sample->voltage_valid = true;
    sample->voltage_mv = millivolts;
    return true;
}
