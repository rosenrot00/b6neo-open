#include "output_current.h"
#include "calibration_block.h"

#include <stdint.h>

/* ADC0 channel 4 on PA4 reads the bidirectional shunt. The 16× ADC count is
 * compared with factory calibration offset index 12 and scaled using gain
 * index 9. */
enum {
    RCU_APB2EN = 0x40021018u,
    GPIOA_CTL0 = 0x40010800u,
    ADC0_STAT = 0x40012400u,
    ADC0_CTL1 = 0x40012408u,
    ADC0_SAMPT1 = 0x40012410u,
    ADC0_RSQ0 = 0x4001242Cu,
    ADC0_RSQ2 = 0x40012434u,
    ADC0_RDATA = 0x4001244Cu,
    CAL_GAIN = 0x0807F824u,
    CAL_ZERO = 0x0807F830u,
    ADC_CHANNEL_CURRENT = 4u,
    ADC_CHANNEL_FAN = 11u
};

#ifdef OUTPUT_CURRENT_TEST
extern uint32_t output_current_test_read32(uint32_t address);
extern void output_current_test_write32(uint32_t address, uint32_t value);
static uint32_t read32(uint32_t address)
{ return output_current_test_read32(address); }
static void write32(uint32_t address, uint32_t value)
{ output_current_test_write32(address, value); }
#else
static uint32_t read32(uint32_t address)
{ return *(volatile const uint32_t *)(uintptr_t)address; }
static void write32(uint32_t address, uint32_t value)
{ *(volatile uint32_t *)(uintptr_t)address = value; }
#endif

static uint32_t factory_zero_bits;
static uint32_t factory_gain_bits;
static bool calibration_ok;

static void clear_sample(OutputCurrentSample *sample)
{
    sample->raw_valid = false;
    sample->current_valid = false;
    sample->adc_raw = 0u;
    sample->direction = OUTPUT_CURRENT_ZERO;
    sample->current_ma = 0u;
}

static bool positive_float_parts(uint32_t bits, uint32_t *mantissa,
                                 unsigned *exponent)
{
    if ((bits >> 31u) != 0u || !mantissa || !exponent) return false;
    unsigned exp = (bits >> 23u) & 0xFFu;
    if (exp == 0u || exp == 255u) return false;
    *mantissa = (bits & 0x7FFFFFu) | 0x800000u;
    *exponent = exp;
    return true;
}

static bool decode_zero(uint32_t bits, uint32_t *zero)
{
    uint32_t mantissa;
    unsigned exp;
    if (!zero || !positive_float_parts(bits, &mantissa, &exp) ||
        exp > 150u || exp < 127u) return false;
    unsigned right = 150u - exp; /* Float to integer ADC-slot count. */
    if (right == 0u || right > 23u) return false;
    uint32_t value = (mantissa + (1u << (right - 1u))) >> right;
    /* Factory zero is close to ADC midscale 2048 × 16. A wider value might
     * be a corrupt calibration or a saturated shunt amplifier. */
    if (value < 28000u || value > 37500u) return false;
    *zero = value;
    return true;
}

static bool decode_gain_q16(uint32_t bits, uint32_t *gain_q16)
{
    uint32_t mantissa;
    unsigned exp;
    if (!gain_q16 || !positive_float_parts(bits, &mantissa, &exp) ||
        exp > 134u || exp < 111u) return false;
    unsigned right = 134u - exp; /* IEEE float × 65536. */
    if (right == 0u || right > 23u) return false;
    uint32_t value = (mantissa + (1u << (right - 1u))) >> right;
    if (value < 13107u || value > 65536u) return false; /* 0.2..1.0 */
    *gain_q16 = value;
    return true;
}

bool output_current_from_adc(uint16_t adc_raw, uint32_t zero_bits,
                             uint32_t gain_bits, bool pack_valid,
                             uint16_t pack_mv, OutputCurrentSample *sample)
{
    if (!sample) return false;
    clear_sample(sample);
    if (adc_raw == 0u || adc_raw >= 4095u) return false;
    sample->raw_valid = true;
    sample->adc_raw = adc_raw;
    uint32_t zero, gain_q16;
    if (!decode_zero(zero_bits, &zero) ||
        !decode_gain_q16(gain_bits, &gain_q16)) return false;
    uint32_t raw_slot = (uint32_t)adc_raw * 16u;
    uint32_t difference;
    if (raw_slot > zero) {
        sample->direction = OUTPUT_CURRENT_CHARGE;
        difference = raw_slot - zero;
    } else if (raw_slot < zero) {
        sample->direction = OUTPUT_CURRENT_DISCHARGE;
        difference = zero - raw_slot;
    } else {
        sample->current_valid = true;
        return true;
    }
    uint32_t scaled = difference * gain_q16;
    uint32_t milliamps = (scaled + 32768u) >> 16u;
    if (sample->direction == OUTPUT_CURRENT_DISCHARGE) {
        if (!pack_valid || pack_mv == 0u || pack_mv > 30000u) return false;
        /* Discharge compensation uses 1 − (Vpack − 4.2 V) × slope, with
         * slopes of 0.028/V through 9 V and 0.016/V above 9 V. */
        if (pack_mv > 4200u) {
            uint32_t delta = pack_mv - 4200u;
            uint32_t slope = pack_mv > 9000u ? 16u : 28u;
            uint32_t correction = 10000u - (delta * slope + 50u) / 100u;
            /* Apply the factor before rounding to whole mA. Split the
             * Q16 product to keep every intermediate in 32 bits. */
            uint32_t corrected = (scaled >> 16u) * correction +
                (((scaled & 0xFFFFu) * correction + 32768u) >> 16u);
            milliamps = (corrected + 5000u) / 10000u;
        }
    }
    if (milliamps > 13000u) return false;
    sample->current_ma = (uint16_t)milliamps;
    sample->current_valid = true;
    return true;
}

bool output_current_init(void)
{
    calibration_ok = false;
    uint32_t block[CALIBRATION_BLOCK_WORDS];
    for (unsigned i = 0u; i < CALIBRATION_BLOCK_WORDS; ++i)
        block[i] = read32(CALIBRATION_BLOCK_ADDRESS + 4u * i);
    factory_zero_bits = block[12];
    factory_gain_bits = block[9];
    uint32_t ignored;
    if (!calibration_block_valid(block) ||
        !decode_zero(factory_zero_bits, &ignored) ||
        !decode_gain_q16(factory_gain_bits, &ignored)) return false;
    calibration_ok = true;
    write32(RCU_APB2EN, read32(RCU_APB2EN) | (1u << 2u));
    (void)read32(RCU_APB2EN);
    write32(GPIOA_CTL0, read32(GPIOA_CTL0) & ~(15u << 16u));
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
    uint16_t sorted[32];
    for (unsigned i = 0u; i < 36u; ++i) {
        uint16_t value = 0u;
        if (!sample_one(&value)) return false;
        if (i < 4u) continue;
        unsigned used = i - 4u;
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

bool output_current_read(bool pack_valid, uint16_t pack_mv,
                         OutputCurrentSample *sample)
{
    if (!sample) return false;
    clear_sample(sample);
    if (!calibration_ok) return false;
    uint32_t sequence = read32(ADC0_RSQ2);
    uint32_t sample_time = read32(ADC0_SAMPT1);
    if ((read32(ADC0_CTL1) & 1u) == 0u ||
        (read32(ADC0_RSQ0) >> 20u) != 0u ||
        (sequence & 31u) != ADC_CHANNEL_FAN) return false;
    write32(ADC0_SAMPT1, (sample_time & ~(7u << 12u)) | (6u << 12u));
    write32(ADC0_RSQ2, (sequence & ~31u) | ADC_CHANNEL_CURRENT);
    uint16_t raw = 0u;
    bool measured = filtered_raw(&raw);
    write32(ADC0_RSQ2, sequence);
    write32(ADC0_SAMPT1, sample_time);
    if (!measured) return false;
    return output_current_from_adc(raw, factory_zero_bits, factory_gain_bits,
                                   pack_valid, pack_mv, sample);
}
