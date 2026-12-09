#include "control_adc.h"
#include "../ui/naion_profile.h"

#include "calibration_block.h"
#include "battery_measure.h"
#include "clock.h"
#include "input_measure.h"
#include "monotonic.h"
#include "safe_io.h"

#include <stdint.h>

enum {
    RCU_APB2EN = 0x40021018u,
    GPIOA_CTL0 = 0x40010800u,
    GPIOC_CTL0 = 0x40011000u,
    GPIOC_BOP = 0x40011010u,
    GPIOC_BC = 0x40011014u,
    ADC0_STAT = 0x40012400u,
    ADC0_CTL0 = 0x40012404u,
    ADC0_CTL1 = 0x40012408u,
    ADC0_SAMPT0 = 0x4001240Cu,
    ADC0_SAMPT1 = 0x40012410u,
    ADC0_RSQ0 = 0x4001242Cu,
    ADC0_RSQ2 = 0x40012434u,
    ADC0_RDATA = 0x4001244Cu,
    DWT_CYCCNTENA = 1u,
    DWT_NOCYCCNT = 1u << 25u,
    ADC_EOC = 1u << 1u,
    ADC_SWRCST = 1u << 22u,
    ADC_ADCON = 1u,
    FAN_RANK = 11u,
    MAX_FRAME_MS = 10u,
    CONVERSION_POLLS = 100000u
};

#define DWT_CTRL UINT32_C(0xE0001000)
#define DWT_CYCCNT UINT32_C(0xE0001004)

#ifdef CONTROL_ADC_TEST
extern uint32_t control_adc_test_read32(uint32_t address);
extern void control_adc_test_write32(uint32_t address, uint32_t value);
extern uint32_t control_adc_test_now_ms(void);
extern void control_adc_test_delay_ms(uint32_t milliseconds);
static uint32_t read32(uint32_t address)
{ return control_adc_test_read32(address); }
static void write32(uint32_t address, uint32_t value)
{ control_adc_test_write32(address, value); }
static uint32_t now_ms(void) { return control_adc_test_now_ms(); }
static void delay_ms(uint32_t ms) { control_adc_test_delay_ms(ms); }
#else
static uint32_t read32(uint32_t address)
{ return *(volatile const uint32_t *)(uintptr_t)address; }
static void write32(uint32_t address, uint32_t value)
{ *(volatile uint32_t *)(uintptr_t)address = value; }
static uint32_t now_ms(void) { return monotonic_ms(); }
static void delay_ms(uint32_t ms) { board_delay_ms(0, ms); }
#endif

static uint32_t factor_bits[8];
static uint32_t current_gain_bits;
static uint32_t current_zero_bits;
static bool ready;

/* Charge and discharge current magnitudes have separate filter histories. */
static uint16_t scan_charge_filtered_ma;
static uint16_t scan_discharge_filtered_ma;
static bool scan_current_filter_primed;
static uint16_t scan_pack_filtered_mv;
static uint16_t scan_cell_filtered_mv[6];
static bool scan_voltage_filter_primed;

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

static bool calibrated_mv(uint16_t raw, unsigned index, uint16_t *mv)
{
    if (!mv || raw == 0u || raw > 4095u || index >= 8u) return false;
    uint32_t q14 = 0u;
    if (!factor_q14(factor_bits[index], &q14)) return false;
    uint32_t scaled = ((uint32_t)raw * q14 + 512u) >> 10u;
    if (scaled < 1u || scaled > 30000u) return false;
    *mv = (uint16_t)scaled;
    return true;
}

static bool balance_tap_mv(uint16_t raw, unsigned cell,
                           uint16_t tap_floor_mv, uint16_t *mv)
{
    *mv = 0u;
    if (raw == 0u) return true;
    if (!calibrated_mv(raw, cell, mv) || *mv > 5000u) return false;
    if (*mv < tap_floor_mv) *mv = 0u;
    return true;
}

static bool adc_ready(void)
{
    uint32_t ctrl = read32(DWT_CTRL);
    uint32_t adc_ctrl = read32(ADC0_CTL1);
    const uint32_t fan_adc_ctrl = ADC_ADCON | (7u << 17u) | (1u << 20u);
    return (ctrl & (DWT_CYCCNTENA | DWT_NOCYCCNT)) ==
           DWT_CYCCNTENA &&
           read32(ADC0_CTL0) == 0u &&
           (adc_ctrl & ~ADC_SWRCST) == fan_adc_ctrl &&
           (read32(ADC0_RSQ0) >> 20u) == 0u &&
           (read32(ADC0_RSQ2) & 31u) == FAN_RANK;
}

bool control_adc_init(void)
{
    ready = false;
    scan_charge_filtered_ma = 0u;
    scan_discharge_filtered_ma = 0u;
    scan_current_filter_primed = false;
    scan_pack_filtered_mv = 0u;
    for (unsigned i = 0u; i < 6u; ++i) scan_cell_filtered_mv[i] = 0u;
    scan_voltage_filter_primed = false;
    uint32_t block[CALIBRATION_BLOCK_WORDS];
    for (unsigned i = 0u; i < CALIBRATION_BLOCK_WORDS; ++i)
        block[i] = read32(CALIBRATION_BLOCK_ADDRESS + 4u * i);
    if (!calibration_block_valid(block)) return false;
    for (unsigned i = 0u; i < 8u; ++i) {
        uint32_t ignored;
        if (!factor_q14(block[i], &ignored)) return false;
        factor_bits[i] = block[i];
    }
    current_gain_bits = block[9];
    current_zero_bits = block[12];
    /* The existing current converter validates zero/gain on a real reading.
     * Until then, even a valid checksum is not proof of their accuracy. */
    write32(RCU_APB2EN, read32(RCU_APB2EN) | (1u << 2u) | (1u << 4u));
    (void)read32(RCU_APB2EN);
    /* PA1–PA7 and PC0 are ADC inputs. Preserve the PC2/PC3 tap selector. */
    const uint32_t pa_analog = 0xFFFFFFF0u;
    const uint32_t pc_analog = 0xFu;
    write32(GPIOA_CTL0, read32(GPIOA_CTL0) & ~pa_analog);
    write32(GPIOC_CTL0, read32(GPIOC_CTL0) & ~pc_analog);
    ready = adc_ready();
    return ready;
}

static ControlAdcStatus stop(ControlAdcFrame *frame, ControlAdcStatus status)
{
    /* A control caller may already have an active output, even for 1S-3S
     * where the balance mux is not switched. Any invalid electrical frame
     * must remove the gate/PWM before the caller can examine the status. */
    safe_io_disarm();
    uint8_t cells = frame->cells;
    ControlAdcValueDetail detail = frame->value_detail;
    uint16_t raw = frame->value_raw;
    uint16_t pack_mv = frame->value_pack_mv;
    uint16_t cell_mv = frame->value_cell_mv;
    uint16_t current_raw_triplet[3] = {
        frame->current_raw_triplet[0], frame->current_raw_triplet[1],
        frame->current_raw_triplet[2]
    };
    bool current_valid = frame->diagnostic_current_valid;
    uint16_t current_ma = frame->current_ma;
    OutputCurrentDirection current_direction = frame->current_direction;
    *frame = (ControlAdcFrame){0};
    frame->cells = cells;
    frame->status = status;
    frame->diagnostic_current_valid = current_valid;
    frame->current_ma = current_ma;
    frame->current_direction = current_direction;
    for (unsigned i = 0u; i < 3u; ++i)
        frame->current_raw_triplet[i] = current_raw_triplet[i];
    if (status == CONTROL_ADC_VALUE_FAULT || status == CONTROL_ADC_CELL_OVERVOLTAGE) {
        frame->value_detail = detail;
        frame->value_raw = raw;
        frame->value_pack_mv = pack_mv;
        frame->value_cell_mv = cell_mv;
    }
    return status;
}

static ControlAdcStatus value_fault(ControlAdcFrame *frame,
                                    ControlAdcValueDetail detail,
                                    uint16_t raw)
{
    frame->value_detail = detail;
    frame->value_raw = raw;
    frame->value_pack_mv = frame->pack_mv;
    frame->value_cell_mv = frame->cell_mv[0];
    return stop(frame, CONTROL_ADC_VALUE_FAULT);
}

static ControlAdcStatus unsafe_mux(ControlAdcFrame *frame)
{
    return stop(frame, CONTROL_ADC_MUX_UNSAFE);
}

static bool one_conversion(uint16_t *raw)
{
    write32(ADC0_STAT, 0u);
    write32(ADC0_CTL1, read32(ADC0_CTL1) | ADC_SWRCST);
    for (unsigned timeout = 0u; timeout < CONVERSION_POLLS; ++timeout) {
        if ((read32(ADC0_STAT) & ADC_EOC) != 0u) {
            *raw = (uint16_t)(read32(ADC0_RDATA) & 0xFFFu);
            return true;
        }
    }
    return false;
}

static uint16_t median3(uint16_t a, uint16_t b, uint16_t c)
{
    if (a > b) { uint16_t tmp = a; a = b; b = tmp; }
    if (b > c) { uint16_t tmp = b; b = c; c = tmp; }
    if (a > b) b = a;
    return b;
}

enum { BURST_SAMPLES = 36, DISCARD_SAMPLES = 4, FILTER_SAMPLES = 32 };

enum {
    RCU_AHBEN = 0x40021014u,
    ADC0_RSQ1 = 0x40012430u,
    DMA0_INTF = 0x40020000u,
    DMA0_INTC = 0x40020004u,
    DMA0_CH0_CTL = 0x40020008u,
    DMA0_CH0_CNT = 0x4002000Cu,
    DMA0_CH0_PADDR = 0x40020010u,
    DMA0_CH0_MADDR = 0x40020014u,
    DMA0_CLOCK = 1u,
    DMA_ENABLE = 1u,
    DMA_MEMORY_INCREMENT = 1u << 7u,
    DMA_HALFWORD = (1u << 8u) | (1u << 10u),
    DMA_HIGH_PRIORITY = 2u << 12u,
    DMA_CH0_FLAGS = 15u,
    DMA_CH0_COMPLETE = 2u,
    DMA_CH0_ERROR = 8u,
    ADC_SCAN = 1u << 8u,
    ADC_DMA_REQUEST = 1u << 8u,
    ADC_SEQUENCE_LENGTH_SHIFT = 20u,
    ADC_SEQUENCE_LENGTH_MASK = 15u << ADC_SEQUENCE_LENGTH_SHIFT,
    ADC_DMA_SEQUENCE_SAMPLES = 12u,
    ADC_DMA_SEQUENCE_TIMEOUT_CYCLES = 72000u,
    ADC_DMA_SEQUENCE_POLLS = 24000u
};

_Static_assert(BURST_SAMPLES % ADC_DMA_SEQUENCE_SAMPLES == 0,
               "ADC DMA sequences must fill the filter buffer exactly");

static bool wait_for_dma_sequence(unsigned remaining)
{
    const uint32_t started = read32(DWT_CYCCNT);
    for (unsigned poll = 0u; poll < ADC_DMA_SEQUENCE_POLLS; ++poll) {
        const uint32_t flags = read32(DMA0_INTF);
        if (flags & DMA_CH0_ERROR) return false;
        const uint32_t count = read32(DMA0_CH0_CNT);
        if (remaining ? count == remaining : count == 0u && (flags & DMA_CH0_COMPLETE))
            return true;
        if (count < remaining ||
            read32(DWT_CYCCNT) - started >= ADC_DMA_SEQUENCE_TIMEOUT_CYCLES)
            return false;
    }
    return false;
}

static bool adc_dma_burst(volatile uint16_t samples[BURST_SAMPLES])
{
    write32(RCU_AHBEN, read32(RCU_AHBEN) | DMA0_CLOCK);
    (void)read32(RCU_AHBEN);
    if (read32(DMA0_CH0_CTL) & DMA_ENABLE) return false;

    const uint32_t ctl0 = read32(ADC0_CTL0);
    const uint32_t ctl1 = read32(ADC0_CTL1) & ~ADC_SWRCST;
    const uint32_t sequence0 = read32(ADC0_RSQ0);
    const uint32_t sequence1 = read32(ADC0_RSQ1);
    const uint32_t sequence2 = read32(ADC0_RSQ2);
    const uint32_t channel = sequence2 & 31u;
    const uint32_t six_slots = channel * 0x02108421u;

    write32(DMA0_INTC, DMA_CH0_FLAGS);
    write32(DMA0_CH0_PADDR, ADC0_RDATA);
#ifdef CONTROL_ADC_TEST
    extern void control_adc_test_dma_buffer(volatile uint16_t *buffer);
    control_adc_test_dma_buffer(samples);
#else
    write32(DMA0_CH0_MADDR, (uint32_t)(uintptr_t)samples);
    __asm__ volatile ("dmb" ::: "memory");
#endif
    write32(DMA0_CH0_CNT, BURST_SAMPLES);
    write32(DMA0_CH0_CTL, DMA_MEMORY_INCREMENT | DMA_HALFWORD |
                         DMA_HIGH_PRIORITY | DMA_ENABLE);
    write32(ADC0_CTL0, ctl0 | ADC_SCAN);
    write32(ADC0_RSQ0, (sequence0 & ~ADC_SEQUENCE_LENGTH_MASK) |
              ((ADC_DMA_SEQUENCE_SAMPLES - 1u) << ADC_SEQUENCE_LENGTH_SHIFT));
    write32(ADC0_RSQ1, six_slots);
    write32(ADC0_RSQ2, six_slots);

    /* Three triggered sequences avoid a free-running conversion crossing a
     * rank boundary or sampling the next balance mux position. */
    const uint32_t dma_ctl1 = ctl1 | ADC_DMA_REQUEST;
    write32(ADC0_CTL1, dma_ctl1);
    bool complete = true;
    for (unsigned remaining = BURST_SAMPLES; remaining != 0u;) {
        remaining -= ADC_DMA_SEQUENCE_SAMPLES;
        write32(ADC0_STAT, 0u);
        write32(ADC0_CTL1, dma_ctl1 | ADC_SWRCST);
        if (!wait_for_dma_sequence(remaining)) {
            complete = false;
            break;
        }
    }
    /* A timeout can leave a conversion in flight. Stop the ADC before
     * restoring its shared fan-channel configuration in that case. */
    write32(ADC0_CTL1, complete ? ctl1 : ctl1 & ~ADC_ADCON);
    write32(DMA0_CH0_CTL, 0u);
    write32(DMA0_INTC, DMA_CH0_FLAGS);
    write32(ADC0_RSQ2, sequence2);
    write32(ADC0_RSQ1, sequence1);
    write32(ADC0_RSQ0, sequence0);
    write32(ADC0_CTL0, ctl0);
    write32(ADC0_STAT, 0u);
    if (!complete) write32(ADC0_CTL1, ctl1);
#ifndef CONTROL_ADC_TEST
    __asm__ volatile ("dmb" ::: "memory");
#endif
    return complete;
}
static const bool use_adc_dma = true;

static void insert_sample(uint16_t sorted[FILTER_SAMPLES], unsigned used,
                           uint16_t value)
{
    while (used && sorted[used - 1u] > value) {
        sorted[used] = sorted[used - 1u];
        --used;
    }
    sorted[used] = value;
}

static bool trimmed_burst(uint16_t *raw, bool dma)
{
    uint16_t sorted[FILTER_SAMPLES];
    if (dma) {
        volatile uint16_t samples[BURST_SAMPLES];
        if (!adc_dma_burst(samples)) return false;
        for (unsigned i = DISCARD_SAMPLES; i < BURST_SAMPLES; ++i)
            insert_sample(sorted, i - DISCARD_SAMPLES, samples[i] & 0xFFFu);
    } else
    {
        for (unsigned i = 0u; i < BURST_SAMPLES; ++i) {
            uint16_t value = 0u;
            if (!one_conversion(&value)) return false;
            if (i >= DISCARD_SAMPLES) insert_sample(sorted, i - DISCARD_SAMPLES, value);
        }
    }
    uint32_t sum = 0u;
    for (unsigned i = 8u; i < 24u; ++i) sum += sorted[i];
    *raw = (uint16_t)(sum / 16u);
    return true;
}

static bool trimmed_voltage(uint16_t *raw)
{
    uint16_t sorted[6];
    for (unsigned i = 0u; i < 8u; ++i) {
        uint16_t value = 0u;
        if (!one_conversion(&value)) return false;
        if (i < 2u) continue;
        unsigned used = i - 2u;
        while (used && sorted[used - 1u] > value) {
            sorted[used] = sorted[used - 1u];
            --used;
        }
        sorted[used] = value;
    }
    *raw = (uint16_t)(((uint32_t)sorted[1] + sorted[2] +
                       sorted[3] + sorted[4] + 2u) / 4u);
    return true;
}

static ControlAdcStatus read_channel(ControlAdcFrame *frame,
                                     ControlAdcChannel slot,
                                     unsigned adc_channel,
                                     uint16_t *raw, bool robust_voltage)
{
    uint32_t sequence = read32(ADC0_RSQ2);
    uint32_t sample_time = read32(ADC0_SAMPT1);
    if ((sequence & 31u) != FAN_RANK || adc_channel > 9u || !raw)
        return CONTROL_ADC_NOT_READY;
    unsigned shift = 3u * adc_channel;
    unsigned sample_code = (slot == CONTROL_ADC_INPUT ||
                            slot == CONTROL_ADC_CURRENT) ? 6u : 7u;
    write32(ADC0_SAMPT1, (sample_time & ~(7u << shift)) |
                         (sample_code << shift));
    write32(ADC0_RSQ2, (sequence & ~31u) | adc_channel);
    frame->first_sample_at_ms[slot] = now_ms();
    frame->first_sample_cycle[slot] = read32(DWT_CYCCNT);
    bool ok = true;
    bool robust_current = slot == CONTROL_ADC_CURRENT && frame->cells <= 1u;
    if (robust_voltage && (slot == CONTROL_ADC_PACK ||
                           slot == CONTROL_ADC_CELL1)) {
        ok = trimmed_voltage(raw);
    } else
    if (robust_current) {
        ok = trimmed_burst(raw, use_adc_dma);
    } else
    {
        uint16_t samples[3] = {0};
        for (unsigned i = 0u; i < 4u; ++i) {
            uint16_t value = 0u;
            if (!one_conversion(&value)) { ok = false; break; }
            if (i != 0u) samples[i - 1u] = value;
        }
        if (ok) *raw = median3(samples[0], samples[1], samples[2]);
    }
    frame->last_sample_cycle[slot] = read32(DWT_CYCCNT);
    write32(ADC0_RSQ2, sequence);
    write32(ADC0_SAMPT1, sample_time);
    if (!ok) return CONTROL_ADC_CONVERSION_TIMEOUT;
    if (frame->first_sample_cycle[slot] == frame->last_sample_cycle[slot])
        return CONTROL_ADC_TIMEBASE_FAULT;
    if ((uint32_t)(now_ms() - frame->started_at_ms) > MAX_FRAME_MS)
        return CONTROL_ADC_FRAME_TOO_SLOW;
    return CONTROL_ADC_OK;
}

static void select_mux(unsigned selector)
{
    /* Set both selector bits explicitly before sampling C4, C5 or C6. The
     * scan must also work after an interrupted conversion. */
    write32(GPIOC_BC, (1u << 2u) | (1u << 3u));
    if (selector != 0u) {
        write32(GPIOC_BOP, ((selector & 1u) ? (1u << 2u) : 0u) |
                           ((selector & 2u) ? (1u << 3u) : 0u));
        delay_ms(1u);
    }
}

static bool mux_allowed(ControlAdcMuxCheck check, void *context,
                        uint8_t selector)
{
    return check ? check(context, selector) :
                   board_passive_mux_check(selector);
}

static ControlAdcStatus read_mux_cell(ControlAdcFrame *frame,
    unsigned cell, uint16_t *raw, ControlAdcMuxCheck check, void *context)
{
    static const uint8_t selector[3] = {2u, 3u, 1u};
    unsigned selected = selector[cell - 3u];
    select_mux(selected);
    if (!mux_allowed(check, context, (uint8_t)selected)) {
        return CONTROL_ADC_MUX_UNSAFE;
    }
    ControlAdcStatus status = read_channel(
        frame, (ControlAdcChannel)(CONTROL_ADC_CELL1 + cell), 2u, raw,
        false);
    bool selected_safe = mux_allowed(check, context, (uint8_t)selected);
    select_mux(0u);
    if (!selected_safe || !mux_allowed(check, context, 0u)) {
        return CONTROL_ADC_MUX_UNSAFE;
    }
    return status;
}

typedef enum {
    SAMPLE_STANDARD,
    SAMPLE_CHARGE_START,
    SAMPLE_CHARGE,
    SAMPLE_DISCHARGE_LITHIUM_1S
} SampleMode;

static ControlAdcStatus sample_with_mux_check(
    uint8_t cells, ControlAdcMuxCheck check, void *context,
    ControlAdcFrame *frame, SampleMode mode)
{
    if (!frame) {
        safe_io_disarm();
        return CONTROL_ADC_BAD_ARGUMENT;
    }
    *frame = (ControlAdcFrame){0};
    frame->cells = cells;
    if (cells < 1u || cells > 6u)
        return stop(frame, CONTROL_ADC_BAD_ARGUMENT);
    if (!ready || !adc_ready())
        return stop(frame, CONTROL_ADC_NOT_READY);
    if (cells > 3u && !mux_allowed(check, context, 0u))
        return unsafe_mux(frame);
    const bool allow_charge_start_retry = mode == SAMPLE_CHARGE_START;
    const bool robust_voltage = allow_charge_start_retry || mode == SAMPLE_CHARGE;
    const bool optional_tap = mode == SAMPLE_DISCHARGE_LITHIUM_1S;
    frame->started_at_ms = now_ms();
    uint16_t raw = 0u;
    ControlAdcStatus status = read_channel(frame, CONTROL_ADC_INPUT, 5u,
                                           &raw, false);
    if (status != CONTROL_ADC_OK) return stop(frame, status);
    if (!input_voltage_from_adc(raw, factor_bits[6], &frame->input_mv) ||
        frame->input_mv == 0u)
        return value_fault(frame, CONTROL_ADC_VALUE_INPUT, raw);

    status = read_channel(frame, CONTROL_ADC_PACK, 7u, &raw,
                          robust_voltage);
    if (status != CONTROL_ADC_OK) return stop(frame, status);
    if (!calibrated_mv(raw, 7u, &frame->pack_mv) ||
        frame->pack_mv < 300u)
        return value_fault(frame, CONTROL_ADC_VALUE_PACK, raw);

    static const uint8_t cell_channel[3] = {3u, 1u, 2u};
    const unsigned direct_cells = optional_tap ? 2u : cells;
    for (unsigned cell = 0u; cell < direct_cells && cell < 3u; ++cell) {
        status = read_channel(frame,
                              (ControlAdcChannel)(CONTROL_ADC_CELL1 + cell),
                              cell_channel[cell], &raw, robust_voltage);
        if (status != CONTROL_ADC_OK) return stop(frame, status);
        if (optional_tap) {
            uint16_t mv;
            if (!balance_tap_mv(raw, cell, 2500u, &mv) ||
                (cell == 1u && mv != 0u))
                return value_fault(frame,
                    (ControlAdcValueDetail)(CONTROL_ADC_VALUE_CELL1 + cell), raw);
            if (mv != 0u) {
                frame->cell_mv[0] = mv;
                frame->cell_valid_mask = 1u;
            }
            continue;
        }
        if (!calibrated_mv(raw, cell, &frame->cell_mv[cell]) ||
            frame->cell_mv[cell] < 300u || frame->cell_mv[cell] > 5000u)
            return value_fault(frame,
                (ControlAdcValueDetail)(CONTROL_ADC_VALUE_CELL1 + cell),
                raw);
        frame->cell_valid_mask |= (uint8_t)(1u << cell);
    }

    for (unsigned cell = 3u; cell < cells; ++cell) {
        if (!mux_allowed(check, context, 0u)) return unsafe_mux(frame);
        status = read_mux_cell(frame, cell, &raw, check, context);
        if (status != CONTROL_ADC_OK) return stop(frame, status);
        if (!calibrated_mv(raw, cell, &frame->cell_mv[cell]) ||
            frame->cell_mv[cell] < 300u || frame->cell_mv[cell] > 5000u)
            return value_fault(frame,
                (ControlAdcValueDetail)(CONTROL_ADC_VALUE_CELL1 + cell),
                raw);
        frame->cell_valid_mask |= (uint8_t)(1u << cell);
    }

    /* On the first active charge scans, measure current before the pack/C1
     * sum guard. Previously F55.9 ended the frame before any active-current
     * reading, leaving the reported D value from before startup. A high or
     * reverse current still disarms immediately; a mismatched voltage frame
     * remains unusable for regulation. */
    bool current_sampled = false;
    if (allow_charge_start_retry && cells == 1u) {
        status = read_channel(frame, CONTROL_ADC_CURRENT, 4u, &raw, false);
        if (status != CONTROL_ADC_OK) return stop(frame, status);
        OutputCurrentSample early_current = {0};
        if (!output_current_from_adc(raw, current_zero_bits,
                                     current_gain_bits, true,
                                     frame->pack_mv, &early_current) ||
            !early_current.current_valid)
            return value_fault(frame, CONTROL_ADC_VALUE_CURRENT, raw);
        frame->current_direction = early_current.direction;
        frame->current_ma = early_current.current_ma;
        frame->diagnostic_current_valid = true;
        current_sampled = true;
        if (early_current.current_ma > 250u ||
            (early_current.direction == OUTPUT_CURRENT_DISCHARGE &&
             early_current.current_ma > 30u))
            return value_fault(frame, CONTROL_ADC_VALUE_CURRENT, raw);
    }

    uint32_t sum_mv = 0u;
    for (unsigned cell = 0u; cell < cells; ++cell)
        sum_mv += frame->cell_mv[cell];
    /* Require OUT and the tap sum to agree within 1 V before accepting a
     * preflight frame. This catches an open main lead or an invalid tap
     * before output is enabled. */
    if (frame->cell_valid_mask && (sum_mv + 1000u < frame->pack_mv ||
        sum_mv > (uint32_t)frame->pack_mv + 1000u)) {
        if (allow_charge_start_retry && cells == 1u) {
            /* Keep this invalid frame only long enough for the charge caller
             * to take up to two back-to-back scans. */
            frame->value_detail = CONTROL_ADC_VALUE_SUM;
            frame->value_pack_mv = frame->pack_mv;
            frame->value_cell_mv = frame->cell_mv[0];
            frame->status = CONTROL_ADC_SUM_RETRY;
            return CONTROL_ADC_SUM_RETRY;
        }
        return value_fault(frame, CONTROL_ADC_VALUE_SUM, 0u);
    }

    if (!current_sampled) {
        status = read_channel(frame, CONTROL_ADC_CURRENT, 4u, &raw, false);
        if (status != CONTROL_ADC_OK) return stop(frame, status);
        OutputCurrentSample current = {0};
        if (!output_current_from_adc(raw, current_zero_bits,
                                     current_gain_bits, true, frame->pack_mv,
                                     &current) || !current.current_valid)
            return value_fault(frame, CONTROL_ADC_VALUE_CURRENT, raw);
        frame->current_direction = current.direction;
        frame->current_ma = current.current_ma;
    }
    frame->completed_at_ms = now_ms();
    if ((uint32_t)(frame->completed_at_ms - frame->started_at_ms) >
        MAX_FRAME_MS) return stop(frame, CONTROL_ADC_FRAME_TOO_SLOW);
    if (!adc_ready()) return stop(frame, CONTROL_ADC_NOT_READY);
    frame->status = CONTROL_ADC_OK;
    frame->control_qualified = false;
    frame->unfiltered_pack_mv = frame->pack_mv;
    for (unsigned i = 0u; i < cells; ++i)
        frame->unfiltered_cell_mv[i] = frame->cell_mv[i];
    if (cells == 1u && mode == SAMPLE_STANDARD) {
        scan_pack_filtered_mv = frame->pack_mv;
        scan_cell_filtered_mv[0] = frame->cell_mv[0];
        scan_voltage_filter_primed = true;
        scan_charge_filtered_ma = frame->current_direction ==
            OUTPUT_CURRENT_CHARGE ? frame->current_ma : 0u;
        scan_discharge_filtered_ma = frame->current_direction ==
            OUTPUT_CURRENT_DISCHARGE ? frame->current_ma : 0u;
        scan_current_filter_primed = true;
    }
    return CONTROL_ADC_OK;
}

ControlAdcStatus control_adc_sample_with_mux_check(
    uint8_t cells, ControlAdcMuxCheck check, void *context,
    ControlAdcFrame *frame)
{
    return sample_with_mux_check(cells, check, context, frame, SAMPLE_STANDARD);
}

ControlAdcStatus control_adc_sample_charge_start(ControlAdcFrame *frame)
{
    return sample_with_mux_check(1u, 0, 0, frame, SAMPLE_CHARGE_START);
}

ControlAdcStatus control_adc_sample_charge(ControlAdcFrame *frame)
{
    return sample_with_mux_check(1u, 0, 0, frame, SAMPLE_CHARGE);
}

static ControlAdcStatus sample_output(uint8_t cells, ControlAdcFrame *frame)
{
    if (!frame) {
        safe_io_disarm();
        return CONTROL_ADC_BAD_ARGUMENT;
    }
    *frame = (ControlAdcFrame){.cells = cells};
    if (cells > 15u) return stop(frame, CONTROL_ADC_BAD_ARGUMENT);
    if (!ready || !adc_ready()) return stop(frame, CONTROL_ADC_NOT_READY);
    frame->started_at_ms = now_ms();
    uint16_t raw = 0u;
    ControlAdcStatus status = read_channel(frame, CONTROL_ADC_INPUT, 5u,
                                           &raw, false);
    if (status != CONTROL_ADC_OK) return stop(frame, status);
    if (!input_voltage_from_adc(raw, factor_bits[6], &frame->input_mv) ||
        !frame->input_mv)
        return value_fault(frame, CONTROL_ADC_VALUE_INPUT, raw);
    status = read_channel(frame, CONTROL_ADC_PACK, 7u, &raw, true);
    if (status != CONTROL_ADC_OK) return stop(frame, status);
    if ((raw && !calibrated_mv(raw, 7u, &frame->pack_mv)) ||
        (cells && frame->pack_mv < 300u))
        return value_fault(frame, CONTROL_ADC_VALUE_PACK, raw);
    status = read_channel(frame, CONTROL_ADC_CURRENT, 4u, &raw, false);
    if (status != CONTROL_ADC_OK) return stop(frame, status);
    OutputCurrentSample current = {0};
    /* The shunt is measurable even when unloaded OUT is at zero volts.
     * Discharge compensation is unity throughout this voltage range. */
    uint16_t shunt_reference_mv = frame->pack_mv ? frame->pack_mv : 1u;
    if (!output_current_from_adc(raw, current_zero_bits, current_gain_bits,
                                 true, shunt_reference_mv, &current) ||
        !current.current_valid)
        return value_fault(frame, CONTROL_ADC_VALUE_CURRENT, raw);
    frame->current_direction = current.direction;
    frame->current_ma = current.current_ma;
    frame->completed_at_ms = now_ms();
    if ((uint32_t)(frame->completed_at_ms - frame->started_at_ms) > MAX_FRAME_MS)
        return stop(frame, CONTROL_ADC_FRAME_TOO_SLOW);
    if (!adc_ready()) return stop(frame, CONTROL_ADC_NOT_READY);
    frame->status = CONTROL_ADC_OK;
    return CONTROL_ADC_OK;
}

ControlAdcStatus control_adc_sample_pack_only(uint8_t cells, ControlAdcFrame *frame)
{
    if (cells) return sample_output(cells, frame);
    if (frame) *frame = (ControlAdcFrame){0};
    return frame ? stop(frame, CONTROL_ADC_BAD_ARGUMENT) : sample_output(0u, frame);
}

ControlAdcStatus control_adc_sample_dc_output(ControlAdcFrame *frame)
{
    return sample_output(0u, frame);
}

ControlAdcStatus control_adc_sample_discharge_lithium_1s(ControlAdcFrame *frame)
{
    return sample_with_mux_check(1u, 0, 0, frame, SAMPLE_DISCHARGE_LITHIUM_1S);
}

typedef struct {
    uint8_t mux;
    uint8_t channel;
} AdcScanSlot;

/* Three current ranks on PA4 are interleaved with voltage measurements.
 * ADC6 remains in the sequence for timing and diagnostics.
 * Their positions determine the sample spacing and the balance mux sequence. */
static const AdcScanSlot control_scan_slots[CONTROL_ADC_SCAN_RANKS] = {
    {0u, 3u}, {0u, 1u}, {0u, 2u},
    {2u, 2u}, {2u, 2u}, {2u, 2u},
    {3u, 2u}, {3u, 2u}, {3u, 2u},
    {1u, 2u}, {1u, 2u}, {1u, 2u},
    {0u, 4u}, {0u, 5u}, {0u, 11u}, {0u, 7u},
    {0u, 4u}, {0u, 6u}, {0u, 4u}, {0u, 10u}
};

static ControlAdcStatus acquire_scan_slot(ControlAdcFrame *frame,
    ControlAdcChannel slot, uint8_t channel, uint8_t sample_code,
    bool dma, uint16_t *raw)
{
    uint32_t sequence = read32(ADC0_RSQ2);
    uint32_t sample_address = channel < 10u ? ADC0_SAMPT1 : ADC0_SAMPT0;
    uint32_t sample_time = read32(sample_address);
    unsigned shift = 3u * (channel < 10u ? channel : channel - 10u);
    if ((sequence & 31u) != FAN_RANK || channel > 11u || !raw)
        return CONTROL_ADC_NOT_READY;
    write32(sample_address, (sample_time & ~(7u << shift)) |
                           ((uint32_t)sample_code << shift));
    write32(ADC0_RSQ2, (sequence & ~31u) | channel);
    if (slot < CONTROL_ADC_CHANNEL_COUNT) {
        frame->first_sample_at_ms[slot] = now_ms();
        frame->first_sample_cycle[slot] = read32(DWT_CYCCNT);
    }
    bool ok = trimmed_burst(raw, dma);
    if (slot < CONTROL_ADC_CHANNEL_COUNT)
        frame->last_sample_cycle[slot] = read32(DWT_CYCCNT);
    write32(ADC0_RSQ2, sequence);
    write32(sample_address, sample_time);
    return ok ? CONTROL_ADC_OK : CONTROL_ADC_CONVERSION_TIMEOUT;
}

static void select_scan_tap(uint8_t selector)
{
    /* PC3 is high for C4/C5. PC2 is high for C5/C6. */
    if (selector == 2u) {
        write32(GPIOC_BC, 1u << 2u);
        write32(GPIOC_BOP, 1u << 3u);
    } else if (selector == 3u) {
        write32(GPIOC_BOP, 1u << 2u);
    } else if (selector == 1u) {
        write32(GPIOC_BC, 1u << 3u);
    } else {
        write32(GPIOC_BC, (1u << 2u) | (1u << 3u));
    }
}

static bool prepare_scan_mux(uint8_t *selected, uint8_t selector, unsigned rank,
                             ControlAdcMuxCheck check, void *context)
{
    if (*selected == selector) return true;
    select_scan_tap(selector);
    *selected = selector;
    if (!mux_allowed(check, context, selector)) return false;
    if (rank < 12u) {
        /* Let the analog selector settle before sampling a switched tap. */
        for (volatile unsigned settle = 0u; settle < 100u; ++settle) { }
    }
    return true;
}

static uint32_t time_passive_scan(bool dma, uint16_t raw[CONTROL_ADC_SCAN_RANKS])
{
    ControlAdcFrame frame = {0};
    uint8_t selected = 0u;
    bool valid = true;
    const uint32_t start = read32(DWT_CYCCNT);
    for (unsigned rank = 0u; rank < CONTROL_ADC_SCAN_RANKS; ++rank) {
        const AdcScanSlot entry = control_scan_slots[rank];
        if (!prepare_scan_mux(&selected, entry.mux, rank, 0, 0) ||
            acquire_scan_slot(&frame, CONTROL_ADC_CHANNEL_COUNT, entry.channel,
                              rank < 12u ? 7u : 6u, dma, &raw[rank]) != CONTROL_ADC_OK ||
            (selected && !board_passive_mux_check(selected))) {
            valid = false;
            break;
        }
    }
    select_scan_tap(0u);
    return valid && board_passive_mux_check(0u) && adc_ready() ?
        read32(DWT_CYCCNT) - start : 0u;
}

void control_adc_benchmark(ControlAdcBenchmark *result)
{
    if (!result) return;
    if (!board_passive_mux_check(0u) || !control_adc_init()) return;
    if (result->sequence & 1u) {
        result->polling_cycles = time_passive_scan(false, result->polling_raw);
        if (result->polling_cycles)
            result->dma_cycles = time_passive_scan(true, result->dma_raw);
    } else {
        result->dma_cycles = time_passive_scan(true, result->dma_raw);
        if (result->dma_cycles)
            result->polling_cycles = time_passive_scan(false, result->polling_raw);
    }
    if (!result->dma_cycles || !result->polling_cycles) {
        result->result = result->dma_cycles ||
            (!result->polling_cycles && (result->sequence & 1u)) ?
            ADC_BENCHMARK_POLL_FAILED : ADC_BENCHMARK_DMA_FAILED;
        return;
    }
    for (unsigned rank = 0u; rank < CONTROL_ADC_SCAN_RANKS; ++rank) {
        const unsigned polling = result->polling_raw[rank];
        const unsigned dma = result->dma_raw[rank];
        const unsigned difference = polling >= dma ? polling - dma : dma - polling;
        if (difference > result->max_raw_difference)
            result->max_raw_difference = (uint16_t)difference;
    }
    result->result = ADC_BENCHMARK_OK;
}

static bool sample_current_rank(ControlAdcFrame *frame, uint16_t raw,
    uint16_t pack_mv, OutputCurrentSample *current)
{
    if (!output_current_from_adc(raw, current_zero_bits, current_gain_bits,
                                 true, pack_mv, current) ||
        !current->current_valid) return false;
    if (current->current_ma > frame->unfiltered_current_peak_ma)
        frame->unfiltered_current_peak_ma = current->current_ma;
    const uint16_t charge = current->direction == OUTPUT_CURRENT_CHARGE ?
                            current->current_ma : 0u;
    const uint16_t discharge = current->direction == OUTPUT_CURRENT_DISCHARGE ?
                               current->current_ma : 0u;
    if (!scan_current_filter_primed) {
        scan_charge_filtered_ma = charge;
        scan_discharge_filtered_ma = discharge;
        scan_current_filter_primed = true;
    } else {
        scan_charge_filtered_ma = (scan_charge_filtered_ma + charge) / 2u;
        scan_discharge_filtered_ma = (scan_discharge_filtered_ma + discharge) / 2u;
    }
    frame->current_direction = current->direction;
    frame->current_ma = current->direction == OUTPUT_CURRENT_CHARGE ?
        scan_charge_filtered_ma : current->direction == OUTPUT_CURRENT_DISCHARGE ?
        scan_discharge_filtered_ma : 0u;
    frame->diagnostic_current_valid = true;
    return true;
}

static ControlAdcStatus scan_balance_taps(
    uint8_t cells, ControlAdcTapMode taps, uint16_t cell_limit_mv, ControlAdcFrame *frame,
    bool first_active, ControlAdcMuxCheck check,
    ControlAdcCurrentStep current_step, void *context)
{
    if (!frame) {
        safe_io_disarm();
        return CONTROL_ADC_BAD_ARGUMENT;
    }
    *frame = (ControlAdcFrame){0};
    frame->cells = cells;
    const bool naion_only = taps == CONTROL_ADC_TAPS_BALANCE_ONLY_NAION;
    const bool naion = naion_only || taps == CONTROL_ADC_TAPS_NAION_REQUIRED;
    const bool balance_only = naion_only || taps == CONTROL_ADC_TAPS_BALANCE_ONLY;
    const bool detect_cells = balance_only && cells == 0u;
    if (cells > 6u || (!cells && !detect_cells) ||
        (balance_only && (cells == 1u || first_active || check || current_step)))
        return stop(frame, CONTROL_ADC_BAD_ARGUMENT);
    const uint8_t requested_mask = (uint8_t)((1u << cells) - 1u);
    const bool taps_required = naion || balance_only || taps == CONTROL_ADC_TAPS_REQUIRED;
    const uint16_t tap_floor_mv = naion ? NAION_TAP_PRESENT_MV : 2500u;
    /* Distinguish an undervoltage tap from a disconnected one before locking
     * the detected count. Never silently drop a measurable low end cell. */
    const uint16_t absent_below_mv = balance_only ? 300u : tap_floor_mv;
    if (!ready || !adc_ready() || (current_step && !check))
        return stop(frame, CONTROL_ADC_NOT_READY);
    if (!mux_allowed(check, context, 0u)) return unsafe_mux(frame);
    frame->started_at_ms = now_ms();
    uint16_t current_raw[3] = {0u};
    uint16_t pack_raw = 0u;
    uint16_t raw_cell_sum_mv = 0u;
    uint8_t selected_mux = 0u;
    uint8_t current_count = 0u;
    ControlAdcStatus status = CONTROL_ADC_OK;
    enum { FIRST_CURRENT_RANK = 12u, INPUT_RANK = 13u };
    const unsigned ranks = balance_only ? INPUT_RANK + 1u : CONTROL_ADC_SCAN_RANKS;
    for (unsigned rank = 0u; rank < ranks; ++rank) {
        if (balance_only && rank == FIRST_CURRENT_RANK) continue;
        AdcScanSlot entry = control_scan_slots[rank];
        if (!prepare_scan_mux(&selected_mux, entry.mux, rank, check, context)) {
            status = CONTROL_ADC_MUX_UNSAFE;
            break;
        }
        uint16_t raw = 0u;
        ControlAdcChannel slot = CONTROL_ADC_CHANNEL_COUNT;
        /* ROM repeats the muxed taps three times; the final rank in
         * each group is the value that remains in its result slot. */
        static const uint8_t cell_rank[6] = {0u, 1u, 2u, 5u, 8u, 11u};
        unsigned cell = 0u;
        while (cell < 6u && rank != cell_rank[cell]) ++cell;
        if (cell < 6u) slot = (ControlAdcChannel)(CONTROL_ADC_CELL1 + cell);
        else if (rank == 12u || rank == 16u || rank == 18u)
            slot = CONTROL_ADC_CURRENT;
        else if (rank == INPUT_RANK) slot = CONTROL_ADC_INPUT;
        else if (rank == 15u) slot = CONTROL_ADC_PACK;
        status = acquire_scan_slot(frame, slot, entry.channel,
                                rank < 12u ? 7u : 6u, use_adc_dma, &raw);
        if (status != CONTROL_ADC_OK) break;
        frame->scan_raw[rank] = raw;
        if ((balance_only || naion || cells > 1u) && selected_mux &&
            !mux_allowed(check, context, selected_mux)) {
            status = CONTROL_ADC_MUX_UNSAFE;
            break;
        }
        if (cell < 6u && (balance_only || naion || cells > 1u || cell < 2u)) {
            uint16_t cell_mv;
            if (!balance_tap_mv(raw, cell, absent_below_mv, &cell_mv) ||
                (balance_only && cell_mv && cell_mv < tap_floor_mv) ||
                (!detect_cells && ((cell >= cells && cell_mv) ||
                                   (cell < cells && taps_required && !cell_mv)))) {
                status = value_fault(frame,
                    (ControlAdcValueDetail)(CONTROL_ADC_VALUE_CELL1 + cell), raw);
                break;
            }
            if (cell_limit_mv && cell_mv > cell_limit_mv) {
                frame->value_detail = (ControlAdcValueDetail)(CONTROL_ADC_VALUE_CELL1 + cell);
                frame->value_raw = raw;
                frame->value_cell_mv = cell_mv;
                status = CONTROL_ADC_CELL_OVERVOLTAGE;
                break;
            }
            if (cell_mv != 0u) {
                frame->cell_mv[cell] = cell_mv;
                raw_cell_sum_mv += cell_mv;
                frame->cell_valid_mask |= (uint8_t)(1u << cell);
            }
        } else if (rank == 12u || rank == 16u || rank == 18u) {
            if (rank == 12u &&
                (taps == CONTROL_ADC_TAPS_ABSENT ? frame->cell_valid_mask != 0u :
                 frame->cell_valid_mask != 0u &&
                 frame->cell_valid_mask != requested_mask)) {
                status = value_fault(frame, CONTROL_ADC_VALUE_TAP_MASK,
                                     frame->cell_valid_mask);
                break;
            }
            current_raw[current_count] = raw;
            frame->current_raw_triplet[current_count++] = raw;
            if (current_step) {
                OutputCurrentSample current = {0};
                const uint16_t pack_mv = scan_voltage_filter_primed ?
                    scan_pack_filtered_mv : raw_cell_sum_mv;
                if (!sample_current_rank(frame, raw, pack_mv, &current) ||
                    !current_step(context, &current, scan_charge_filtered_ma,
                                  scan_discharge_filtered_ma, now_ms())) {
                    if (current.current_valid) frame->current_ma = current.current_ma;
                    status = value_fault(frame, CONTROL_ADC_VALUE_CURRENT, raw);
                    break;
                }
            }
        } else if (rank == INPUT_RANK) {
            if (!input_voltage_from_adc(raw, factor_bits[6],
                                        &frame->input_mv) || !frame->input_mv) {
                status = value_fault(frame, CONTROL_ADC_VALUE_INPUT, raw);
                break;
            }
        } else if (rank == 15u) {
            pack_raw = raw;
            bool valid_pack = calibrated_mv(raw, 7u, &frame->pack_mv);
            if (check && (!valid_pack || frame->pack_mv < 300u)) {
                status = value_fault(frame, CONTROL_ADC_VALUE_PACK, raw);
                break;
            }
        } else if (rank == 19u && !check) {
            const uint16_t filtered_pack = scan_voltage_filter_primed ?
                battery_filter_output_mv(scan_pack_filtered_mv, frame->pack_mv) :
                frame->pack_mv;
            if (battery_polarity_reversed(filtered_pack, pack_raw, raw)) {
                status = value_fault(frame, CONTROL_ADC_VALUE_REVERSED_POLARITY, raw);
                break;
            }
            if (frame->pack_mv < 300u) {
                status = value_fault(frame, CONTROL_ADC_VALUE_PACK, pack_raw);
                break;
            }
        }
        if ((uint32_t)(now_ms() - frame->started_at_ms) > 25u) {
            status = CONTROL_ADC_FRAME_TOO_SLOW;
            break;
        }
    }
    select_scan_tap(0u);
    if (status != CONTROL_ADC_OK || !mux_allowed(check, context, 0u))
        return stop(frame, status == CONTROL_ADC_OK ?
                    CONTROL_ADC_MUX_UNSAFE : status);
    if (balance_only) {
        if (detect_cells) {
            cells = battery_cell_count(frame->cell_valid_mask);
            if (cells < 2u)
                return value_fault(frame, CONTROL_ADC_VALUE_TAP_MASK, frame->cell_valid_mask);
            frame->cells = cells;
        } else if (frame->cell_valid_mask != requested_mask)
            return value_fault(frame, CONTROL_ADC_VALUE_TAP_MASK, frame->cell_valid_mask);
        for (unsigned i = 0u; i < cells; ++i)
            frame->unfiltered_cell_mv[i] = frame->cell_mv[i];
        frame->pack_mv = raw_cell_sum_mv;
        frame->unfiltered_pack_mv = raw_cell_sum_mv;
        frame->completed_at_ms = now_ms();
        frame->status = CONTROL_ADC_OK;
        return CONTROL_ADC_OK;
    }
    if (current_count != 3u || !frame->pack_mv || !frame->input_mv)
        return stop(frame, CONTROL_ADC_NOT_READY);
    frame->unfiltered_pack_mv = frame->pack_mv;
    if (!scan_voltage_filter_primed) {
        scan_pack_filtered_mv = frame->pack_mv;
    } else {
        /* Weight the prior OUT reading by 80% and each prior tap reading by
         * 50%. */
        scan_pack_filtered_mv = battery_filter_output_mv(scan_pack_filtered_mv, frame->pack_mv);

    }
    frame->pack_mv = scan_pack_filtered_mv;
    uint32_t sum_mv = 0u;
    for (unsigned i = 0u; i < cells; ++i) {
        if (!(frame->cell_valid_mask & (1u << i))) continue;
        frame->unfiltered_cell_mv[i] = frame->cell_mv[i];
        if (scan_voltage_filter_primed && !naion)
            frame->cell_mv[i] = (uint16_t)(
                ((uint32_t)scan_cell_filtered_mv[i] + frame->cell_mv[i] + 1u) /
                2u);
        scan_cell_filtered_mv[i] = frame->cell_mv[i];
        sum_mv += frame->cell_mv[i];
    }
    scan_voltage_filter_primed = true;
    for (unsigned i = 0u; !current_step && i < 3u; ++i) {
        OutputCurrentSample current = {0};
        if (!sample_current_rank(frame, current_raw[i], frame->pack_mv, &current))
            return value_fault(frame, CONTROL_ADC_VALUE_CURRENT,
                               current_raw[i]);
    }
    /* At rest, check the main lead against the taps before arming. At low
     * pack voltages the normal 1-V tolerance can mask an open main lead. */
    const uint16_t sum_tolerance_mv = naion && !check ? 250u : 1000u;
    const uint16_t checked_pack_mv = naion && !check ? frame->unfiltered_pack_mv : frame->pack_mv;
    if (frame->cell_valid_mask &&
        (sum_mv + sum_tolerance_mv < checked_pack_mv ||
         sum_mv > (uint32_t)checked_pack_mv + sum_tolerance_mv)) {
        if (first_active && cells == 1u) {
            frame->value_detail = CONTROL_ADC_VALUE_SUM;
            frame->value_pack_mv = frame->pack_mv;
            frame->value_cell_mv = frame->cell_mv[0];
            frame->status = CONTROL_ADC_SUM_RETRY;
            return CONTROL_ADC_SUM_RETRY;
        }
        frame->pack_mv = checked_pack_mv;
        return value_fault(frame, CONTROL_ADC_VALUE_SUM, 0u);
    }
    frame->completed_at_ms = now_ms();
    frame->status = CONTROL_ADC_OK;
    frame->scan_raw_valid = check != 0;
    return CONTROL_ADC_OK;
}

ControlAdcStatus control_adc_scan_balance_taps(
    uint8_t cells, ControlAdcTapMode taps, ControlAdcFrame *frame,
    bool first_active, ControlAdcMuxCheck check,
    ControlAdcCurrentStep current_step, void *context)
{
    return scan_balance_taps(cells, taps, 0u, frame, first_active, check,
                             current_step, context);
}

ControlAdcStatus control_adc_scan_charge_taps(
    uint8_t cells, ControlAdcTapMode taps, uint16_t cell_limit_mv, ControlAdcFrame *frame,
    bool first_active, ControlAdcMuxCheck check,
    ControlAdcCurrentStep current_step, void *context)
{
    return scan_balance_taps(cells, taps, cell_limit_mv, frame, first_active, check,
                             current_step, context);
}

ControlAdcStatus control_adc_scan_single_cell(
    uint8_t cells, ControlAdcFrame *frame, bool first_active,
    ControlAdcMuxCheck check, ControlAdcCurrentStep current_step,
    void *context)
{
    return control_adc_scan_balance_taps(cells,
        cells > 1u ? CONTROL_ADC_TAPS_REQUIRED : CONTROL_ADC_TAPS_OPTIONAL,
        frame, first_active, check, current_step, context);
}

ControlAdcStatus control_adc_scan_charge(
    ControlAdcFrame *frame, bool first_active,
    ControlAdcMuxCheck check, ControlAdcCurrentStep current_step,
    void *context)
{
    return control_adc_scan_single_cell(1u, frame, first_active,
                                   check, current_step, context);
}

ControlAdcStatus control_adc_sample(uint8_t cells, ControlAdcFrame *frame)
{
    return control_adc_sample_with_mux_check(cells, 0, 0, frame);
}
