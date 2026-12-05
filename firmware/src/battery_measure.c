#include "battery_measure.h"
#include "calibration_block.h"
#include "clock.h"
#include "safe_io.h"

#include <stdint.h>

/* OUT is ADC7 on PA7. C1–C3 use ADC3, ADC1 and ADC2. Higher taps share ADC2
 * through PC2/PC3. The selector must return to zero after each scan,
 * including on conversion failure. */
enum {
    RCU_APB2EN = 0x40021018u,
    GPIOA_CTL0 = 0x40010800u,
    GPIOC_CTL0 = 0x40011000u,
    GPIOC_BOP = 0x40011010u,
    GPIOC_BC = 0x40011014u,
    ADC0_STAT = 0x40012400u,
    ADC0_CTL1 = 0x40012408u,
    ADC0_SAMPT0 = 0x4001240Cu,
    ADC0_SAMPT1 = 0x40012410u,
    ADC0_RSQ0 = 0x4001242Cu,
    ADC0_RSQ2 = 0x40012434u,
    ADC0_RDATA = 0x4001244Cu,
    CAL_BASE = 0x0807F800u,
    FAN_ADC_CHANNEL = 11u,
    PACK_ADC_CHANNEL = 7u,
    POLARITY_ADC_CHANNEL = 10u
};

#ifdef BATTERY_MEASURE_TEST
extern uint32_t battery_test_read32(uint32_t address);
extern void battery_test_write32(uint32_t address, uint32_t value);
static uint32_t read32(uint32_t address) { return battery_test_read32(address); }
static void write32(uint32_t address, uint32_t value)
{ battery_test_write32(address, value); }
static void settle_mux(void) { }
#else
static uint32_t read32(uint32_t address)
{ return *(volatile const uint32_t *)(uintptr_t)address; }
static void write32(uint32_t address, uint32_t value)
{ *(volatile uint32_t *)(uintptr_t)address = value; }
static void settle_mux(void) { board_delay_ms(0, 1u); }
#endif

static uint32_t factor_bits[8];
static uint8_t valid_factors;
static bool filtered_pack_valid;
static uint16_t filtered_pack_mv;
static bool passive_mux_fault;

static bool factor_q14(uint32_t bits, uint32_t *fixed)
{
    if ((bits >> 31u) || !fixed) return false;
    unsigned exponent = (bits >> 23u) & 0xFFu;
    if (exponent == 0u || exponent == 255u) return false;
    int shift = 136 - (int)exponent;
    if (shift < 0 || shift > 23) return false;
    uint32_t q14 = ((bits & 0x7FFFFFu) | 0x800000u) >> (unsigned)shift;
    if (q14 < 819u || q14 > 32768u) return false;
    *fixed = q14;
    return true;
}

static bool calibrated_mv(uint16_t raw, unsigned factor_index,
                          uint16_t *millivolts)
{
    if (!millivolts || factor_index >= 8u ||
        (valid_factors & (1u << factor_index)) == 0u ||
        raw == 0u || raw > 4095u) return false;
    uint32_t q14;
    if (!factor_q14(factor_bits[factor_index], &q14)) return false;
    /* The stored calibration coefficient expects the ADC count scaled by 16. */
    uint32_t mv = ((uint32_t)raw * q14 + 512u) >> 10u;
    if (mv == 0u || mv > 30000u) return false;
    *millivolts = (uint16_t)mv;
    return true;
}

bool battery_measure_init(void)
{
    valid_factors = 0u;
    filtered_pack_valid = false;
    filtered_pack_mv = 0u;
    passive_mux_fault = false;
    uint32_t block[CALIBRATION_BLOCK_WORDS];
    for (unsigned i = 0u; i < CALIBRATION_BLOCK_WORDS; ++i)
        block[i] = read32(CALIBRATION_BLOCK_ADDRESS + 4u * i);
    if (!calibration_block_valid(block)) return false;
    for (unsigned i = 0u; i < 8u; ++i) {
        factor_bits[i] = block[i];
        uint32_t ignored;
        if (factor_q14(factor_bits[i], &ignored))
            valid_factors |= (uint8_t)(1u << i);
    }
    if ((valid_factors & (1u << 7u)) == 0u) return false;
    write32(RCU_APB2EN, read32(RCU_APB2EN) | (1u << 2u) | (1u << 4u));
    (void)read32(RCU_APB2EN);
    uint32_t mask = (15u << 4u) | (15u << 8u) |
                    (15u << 12u) | (15u << 24u) | (15u << 28u);
    write32(GPIOA_CTL0, read32(GPIOA_CTL0) & ~mask);
    write32(GPIOC_CTL0, read32(GPIOC_CTL0) & ~15u);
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

static bool read_filtered_adc(unsigned channel, uint16_t *raw)
{
    if (!raw || channel > POLARITY_ADC_CHANNEL) return false;
    uint32_t sequence = read32(ADC0_RSQ2);
    const bool polarity = channel == POLARITY_ADC_CHANNEL;
    const uint32_t sample_register = polarity ? ADC0_SAMPT0 : ADC0_SAMPT1;
    uint32_t sample_time = read32(sample_register);
    if ((read32(ADC0_CTL1) & 1u) == 0u ||
        (read32(ADC0_RSQ0) >> 20u) != 0u ||
        (sequence & 31u) != FAN_ADC_CHANNEL) return false;
    unsigned shift = polarity ? 0u : channel * 3u;
    write32(sample_register, (sample_time & ~(7u << shift)) |
                             ((polarity ? 6u : 7u) << shift));
    write32(ADC0_RSQ2, (sequence & ~31u) | channel);
    uint16_t sorted[32];
    bool ok = true;
    for (unsigned i = 0u; i < 36u; ++i) {
        uint16_t value = 0u;
        if (!sample_one(&value)) { ok = false; break; }
        if (i < 4u) continue;
        unsigned used = i - 4u;
        while (used && sorted[used - 1u] > value) {
            sorted[used] = sorted[used - 1u];
            --used;
        }
        sorted[used] = value;
    }
    if (ok) {
        uint32_t sum = 0u;
        for (unsigned i = 8u; i < 24u; ++i) sum += sorted[i];
        *raw = (uint16_t)(sum / 16u);
    }
    write32(ADC0_RSQ2, sequence);
    write32(sample_register, sample_time);
    return ok;
}

bool battery_update_sense_idle(uint16_t *output_mv)
{
    if (!output_mv) return false;
    *output_mv = 0u;
    static const uint8_t channels[4] = {
        PACK_ADC_CHANNEL, 3u, 1u, 2u
    };
    static const uint8_t factors[4] = {7u, 0u, 1u, 2u};
    const uint8_t required = (1u << 7u) | 7u;
    if ((valid_factors & required) != required) return false;

    for (unsigned i = 0u; i < 4u; ++i) {
        uint16_t raw = 0u;
        if (!read_filtered_adc(channels[i], &raw)) return false;
        if (raw == 0u) continue;
        uint16_t mv = 0u;
        uint16_t threshold_mv = i == 0u ?
            BATTERY_UPDATE_IDLE_OUTPUT_MAX_MV :
            BATTERY_UPDATE_IDLE_CELL_MAX_MV;
        if (!calibrated_mv(raw, factors[i], &mv)) return false;
        if (i == 0u) *output_mv = mv;
        if (mv >= threshold_mv) return false;
    }
    return true;
}

static bool sample_pack(BatterySample *sample, uint16_t *raw, uint16_t *mv)
{
    sample->pack_valid = false;
    sample->reversed_polarity = false;
    sample->pack_mv = 0u;
    *mv = 0u;
    if (!(valid_factors & (1u << 7u)) ||
        !read_filtered_adc(PACK_ADC_CHANNEL, raw) ||
        (*raw && !calibrated_mv(*raw, 7u, mv)))
        return false;
    if (*mv >= 300u) {
        sample->pack_valid = true;
        sample->pack_mv = *mv;
    }
    return true;
}

bool battery_read_pack_now(BatterySample *sample)
{
    uint16_t raw, mv;
    return sample && sample_pack(sample, &raw, &mv) && sample->pack_valid;
}

bool battery_read_start_pack(BatterySample *sample)
{
    uint16_t raw, mv;
    if (!sample || !sample_pack(sample, &raw, &mv)) return false;
    const uint16_t filtered = filtered_pack_valid ?
        battery_filter_output_mv(filtered_pack_mv, mv) : mv;
    if (filtered >= BATTERY_POLARITY_MAX_OUTPUT_MV) return true;
    uint16_t polarity_raw;
    if (!read_filtered_adc(POLARITY_ADC_CHANNEL, &polarity_raw)) return false;
    sample->reversed_polarity = battery_polarity_reversed(filtered, raw, polarity_raw);
    return true;
}

bool battery_read_pack(BatterySample *sample)
{
    if (!sample) return false;
    if (!battery_read_pack_now(sample)) {
        filtered_pack_valid = false;
        return false;
    }
    if (filtered_pack_valid)
        filtered_pack_mv = battery_filter_output_mv(filtered_pack_mv, sample->pack_mv);
    else filtered_pack_mv = sample->pack_mv;
    filtered_pack_valid = true;
    sample->pack_mv = filtered_pack_mv;
    return true;
}

static bool read_direct_cells(BatterySample *sample, uint16_t tap_floor_mv)
{
    if (!sample) return false;
    static const uint8_t channel[3] = {3u, 1u, 2u};
    sample->cell_valid_mask = 0u;
    for (unsigned i = 0u; i < 6u; ++i) sample->cell_mv[i] = 0u;
    bool any = false;
    for (unsigned i = 0u; i < 3u; ++i) {
        if ((valid_factors & (1u << i)) == 0u) break;
        uint16_t raw = 0u, mv = 0u;
        if (!read_filtered_adc(channel[i], &raw) ||
            !calibrated_mv(raw, i, &mv)) break;
        /* Later taps cannot become valid after a gap. */
        if (mv < tap_floor_mv || mv > 5000u) break;
        sample->cell_valid_mask |= (uint8_t)(1u << i);
        sample->cell_mv[i] = mv;
        any = true;
    }
    return any;
}

bool battery_read_passive_cells(BatterySample *sample)
{
    return read_direct_cells(sample, 2500u);
}

static void select_mux(unsigned select)
{
    /* Select C4, C5 and C6 with mux positions 2, 3 and 1. Selecting zero
     * explicitly clears both GPIOs. */
    switch (select) {
    case 1u:
        write32(GPIOC_BC, 1u << 3u);
        write32(GPIOC_BOP, 1u << 2u);
        break;
    case 2u:
        write32(GPIOC_BOP, 1u << 3u);
        write32(GPIOC_BC, 1u << 2u);
        break;
    case 3u:
        write32(GPIOC_BOP, 1u << 2u);
        break;
    default:
        write32(GPIOC_BC, (1u << 2u) | (1u << 3u));
        break;
    }
    settle_mux();
}

static bool board_allows_passive_mux(void)
{
    return board_safe_check() || board_idle_check();
}

bool battery_passive_mux_faulted(void)
{
    return passive_mux_fault;
}

static void clear_cells(BatterySample *sample)
{
    sample->cell_valid_mask = 0u;
    for (unsigned i = 0u; i < 6u; ++i) sample->cell_mv[i] = 0u;
}

static bool mux_fault(BatterySample *sample)
{
    /* A failed GPIO/timer readback invalidates the whole measurement and
     * hard-disarms before main can attempt another update or UI draw. */
    safe_io_disarm();
    passive_mux_fault = true;
    clear_cells(sample);
    return false;
}

bool battery_read_passive_cells6_with_floor(BatterySample *sample,
                                             uint16_t tap_floor_mv)
{
    if (!sample) return false;
    if (passive_mux_fault) {
        clear_cells(sample);
        return false;
    }
    if (!board_allows_passive_mux()) return mux_fault(sample);
    if (!read_direct_cells(sample, tap_floor_mv) ||
        (sample->cell_valid_mask & 7u) != 7u)
        return false;
    /* Detect the contiguous tap sequence independently of the OUT
     * measurement. */
    static const uint8_t selectors[3] = {2u, 3u, 1u};
    for (unsigned cell = 3u; cell < 6u; ++cell) {
        if ((valid_factors & (1u << cell)) == 0u) break;
        uint8_t selector = selectors[cell - 3u];
        select_mux(selector);
        if (!board_passive_mux_check(selector))
            return mux_fault(sample);
        /* Discard the first two filtered acquisitions after switching the
         * mux. Keep the third calibrated value without applying a second
         * filter. */
        uint16_t raw = 0u;
        bool sampled = true;
        for (unsigned repeat = 0u; repeat < 3u; ++repeat) {
            if (!read_filtered_adc(2u, &raw)) sampled = false;
            if (!board_passive_mux_check(selector))
                return mux_fault(sample);
            if (!sampled) break;
        }
        uint16_t mv = 0u;
        if (!sampled || !calibrated_mv(raw, cell, &mv) ||
            mv < tap_floor_mv || mv > 5000u)
            break;
        sample->cell_valid_mask |= (uint8_t)(1u << cell);
        sample->cell_mv[cell] = mv;
    }
    select_mux(0u);
    if (!board_allows_passive_mux() ||
        !board_passive_mux_check(0u))
        return mux_fault(sample);
    return sample->cell_valid_mask == 0x3Fu;
}

bool battery_read_passive_cells6(BatterySample *sample)
{
    /* A tap below 2.5 V ends lithium cell detection. */
    return battery_read_passive_cells6_with_floor(sample, 2500u);
}
