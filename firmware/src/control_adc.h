#ifndef CONTROL_ADC_H
#define CONTROL_ADC_H

#include <stdbool.h>
#include <stdint.h>

#include "output_current.h"

/* ADC0 acquisition for the output controller. The generic sampler is
 * unfiltered. The interleaved sampler filters the pack, cell and shunt
 * channels. The caller owns measurement qualification and output control. */
typedef enum {
    CONTROL_ADC_OK,
    CONTROL_ADC_BAD_ARGUMENT,
    CONTROL_ADC_NOT_READY,
    CONTROL_ADC_CALIBRATION_FAULT,
    CONTROL_ADC_CONVERSION_TIMEOUT,
    CONTROL_ADC_VALUE_FAULT,
    CONTROL_ADC_MUX_UNSAFE,
    CONTROL_ADC_TIMEBASE_FAULT,
    CONTROL_ADC_FRAME_TOO_SLOW,
    /* Charge-start-only partial frame: pack/C1 disagree. A diagnostic
     * current may be present, but the frame is never valid for control.
     * The caller must retry immediately or hard-disarm; never regulate from
     * this frame. Ordinary control_adc_sample still disarms on disagreement. */
    CONTROL_ADC_SUM_RETRY,
    CONTROL_ADC_CELL_OVERVOLTAGE
} ControlAdcStatus;

typedef enum {
    CONTROL_ADC_INPUT,
    CONTROL_ADC_PACK,
    CONTROL_ADC_CELL1,
    CONTROL_ADC_CELL2,
    CONTROL_ADC_CELL3,
    CONTROL_ADC_CELL4,
    CONTROL_ADC_CELL5,
    CONTROL_ADC_CELL6,
    CONTROL_ADC_CURRENT,
    CONTROL_ADC_CHANNEL_COUNT
} ControlAdcChannel;

/* Identifies the individual VALUE_FAULT check without making a failed
 * electrical frame valid for control. A diagnostic value may be partial. */
typedef enum {
    CONTROL_ADC_VALUE_NONE = 0,
    CONTROL_ADC_VALUE_INPUT = 1,
    CONTROL_ADC_VALUE_PACK = 2,
    CONTROL_ADC_VALUE_CELL1 = 3,
    CONTROL_ADC_VALUE_CELL2 = 4,
    CONTROL_ADC_VALUE_CELL3 = 5,
    CONTROL_ADC_VALUE_CELL4 = 6,
    CONTROL_ADC_VALUE_CELL5 = 7,
    CONTROL_ADC_VALUE_CELL6 = 8,
    CONTROL_ADC_VALUE_SUM = 9,
    CONTROL_ADC_VALUE_CURRENT = 10,
    CONTROL_ADC_VALUE_TAP_MASK = 11,
    CONTROL_ADC_VALUE_REVERSED_POLARITY = 12
} ControlAdcValueDetail;

enum { CONTROL_ADC_SCAN_RANKS = 20u };

typedef struct {
    ControlAdcStatus status;
    bool control_qualified;          /* Always false in this implementation. */
    uint8_t cells;
    uint8_t cell_valid_mask;
    uint16_t input_mv;
    uint16_t pack_mv;
    uint16_t cell_mv[6];
    uint16_t unfiltered_pack_mv, unfiltered_cell_mv[6];
    OutputCurrentDirection current_direction;
    uint16_t current_ma;
    /* Peak of the three calibrated PA4 ranks before inter-frame smoothing. */
    uint16_t unfiltered_current_peak_ma;
    bool diagnostic_current_valid;
    /* Capture time before the first ADC trigger for this channel, so an
     * oldest-sample age check cannot be made artificially optimistic. */
    uint32_t first_sample_at_ms[CONTROL_ADC_CHANNEL_COUNT];
    uint32_t first_sample_cycle[CONTROL_ADC_CHANNEL_COUNT];
    uint32_t last_sample_cycle[CONTROL_ADC_CHANNEL_COUNT];
    uint32_t started_at_ms;
    uint32_t completed_at_ms;
    /* Survives fail-closed frame clearing only for VALUE_FAULT. Never use
     * these fields as control feedback or a substitute for status == OK. */
    ControlAdcValueDetail value_detail;
    uint16_t value_raw;
    uint16_t value_pack_mv;
    uint16_t value_cell_mv;
    /* Raw PA4 readings retained for diagnostics. Use the calibrated current
     * fields for feedback. */
    uint16_t current_raw_triplet[3];
    uint16_t scan_raw[CONTROL_ADC_SCAN_RANKS];
    bool scan_raw_valid;
} ControlAdcFrame;

typedef struct {
    uint16_t minimum_mv;
    uint16_t maximum_mv;
    uint16_t sum_mv;
} ControlAdcCellStats;

static inline ControlAdcCellStats control_adc_cell_stats(
    const ControlAdcFrame *frame)
{
    ControlAdcCellStats stats = {0};
    for (unsigned i = 0u; i < 6u; ++i) {
        if (!(frame->cell_valid_mask & (1u << i))) continue;
        uint16_t mv = frame->cell_mv[i];
        if (!stats.minimum_mv || mv < stats.minimum_mv) stats.minimum_mv = mv;
        if (mv > stats.maximum_mv) stats.maximum_mv = mv;
        stats.sum_mv += mv;
    }
    return stats;
}

/* Call after the fan ADC has initialized its one-channel rank. Reads the
 * factory block, checks it and configures PA1–PA7 and PC0 as analog inputs. */
bool control_adc_init(void);

/* Samples input, pack voltage, the requested taps and signed output current.
 * Switching the C4–C6 mux through this entry point requires the output to be
 * idle or off. The scan restores the ADC and mux when finished. */
ControlAdcStatus control_adc_sample(uint8_t cells, ControlAdcFrame *frame);
/* Fast 1S lithium scan. A missing C1 selects pack-only feedback. A
 * detected C2 rejects the frame instead of using a 1S limit on a pack. */
ControlAdcStatus control_adc_sample_discharge_lithium_1s(ControlAdcFrame *frame);
/* Pack-only measurement for nickel programs without balance taps. */
ControlAdcStatus control_adc_sample_pack_only(uint8_t cells, ControlAdcFrame *frame);
/* VIN, OUT and signed shunt feedback for the power supply, including 0 V OUT. */
ControlAdcStatus control_adc_sample_dc_output(ControlAdcFrame *frame);

/* 1S charge-start scan. A pack/C1 mismatch returns a partial retry frame. */
ControlAdcStatus control_adc_sample_charge_start(ControlAdcFrame *frame);
/* Later 1S charge frames use the same trimmed voltage acquisition but
 * retain ordinary immediate fail-closed pack/C1 mismatch handling. */
ControlAdcStatus control_adc_sample_charge(ControlAdcFrame *frame);

/* For 4S-6S, a caller that owns an active power stage may supply a readback
 * callback for each PC2/PC3 mux state. The callback must verify the active
 * timer, gate and selector state and disarm on mismatch. Without it the
 * ordinary sampler still permits only HARD_OFF/IDLE_ZERO mux access. */
typedef bool (*ControlAdcMuxCheck)(void *context, uint8_t selector);
typedef bool (*ControlAdcCurrentStep)(void *context,
    const OutputCurrentSample *current, uint16_t charge_filtered_ma,
    uint16_t discharge_filtered_ma, uint32_t sampled_at_ms);
typedef enum {
    CONTROL_ADC_TAPS_REQUIRED,
    CONTROL_ADC_TAPS_OPTIONAL,
    CONTROL_ADC_TAPS_ABSENT,
    CONTROL_ADC_TAPS_NAION_REQUIRED,
    /* Sample all taps and VIN with the converter off. Pack voltage is their sum. */
    CONTROL_ADC_TAPS_BALANCE_ONLY,
    CONTROL_ADC_TAPS_BALANCE_ONLY_NAION
} ControlAdcTapMode;
/* Single-cell interleaved scan with 20 ranks. Each rank keeps the middle 16
 * of the final 32 conversions. A callback verifies the active stage and
 * selector; without it the scan validates passive mux state. C1 can be
 * absent, but C2 must be absent. */
/* Interleaved scan for up to six taps. The tap mode controls whether the
 * selected taps are required or whether OUT-only sensing is allowed. */
ControlAdcStatus control_adc_scan_single_cell(
    uint8_t cells, ControlAdcFrame *frame, bool first_active,
    ControlAdcMuxCheck check, ControlAdcCurrentStep current_step,
    void *context);
/* OPTIONAL accepts either all selected taps or none. A charge run locks
 * the selected feedback path using REQUIRED or ABSENT after preflight.
 * In the balance-only modes, cells == 0 detects 2–6 contiguous taps. */
ControlAdcStatus control_adc_scan_balance_taps(
    uint8_t cells, ControlAdcTapMode taps, ControlAdcFrame *frame,
    bool first_active, ControlAdcMuxCheck check,
    ControlAdcCurrentStep current_step, void *context);
/* Check each calibrated tap before the current callbacks and voltage filters. */
ControlAdcStatus control_adc_scan_charge_taps(
    uint8_t cells, ControlAdcTapMode taps, uint16_t cell_limit_mv, ControlAdcFrame *frame,
    bool first_active, ControlAdcMuxCheck check,
    ControlAdcCurrentStep current_step, void *context);
ControlAdcStatus control_adc_scan_charge(
    ControlAdcFrame *frame, bool first_active,
    ControlAdcMuxCheck check, ControlAdcCurrentStep current_step,
    void *context);
ControlAdcStatus control_adc_sample_with_mux_check(
    uint8_t cells, ControlAdcMuxCheck check, void *context,
    ControlAdcFrame *frame);

typedef enum {
    ADC_BENCHMARK_PENDING, ADC_BENCHMARK_OK, ADC_BENCHMARK_UNAVAILABLE,
    ADC_BENCHMARK_POLL_FAILED, ADC_BENCHMARK_DMA_FAILED,
    ADC_TRACE_ACTIVE_POLLING, ADC_TRACE_ACTIVE_DMA
} ControlAdcBenchmarkResult;

typedef struct {
    uint32_t polling_cycles, dma_cycles;
    uint16_t max_raw_difference;
    uint8_t sequence, result;
    uint16_t polling_raw[CONTROL_ADC_SCAN_RANKS];
    uint16_t dma_raw[CONTROL_ADC_SCAN_RANKS];
} ControlAdcBenchmark;

/* Compare the complete 20-rank acquisition on the passive mux path. */
void control_adc_benchmark(ControlAdcBenchmark *result);

#endif
