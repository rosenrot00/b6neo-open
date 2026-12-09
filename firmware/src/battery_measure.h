#ifndef BATTERY_MEASURE_H
#define BATTERY_MEASURE_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool pack_valid;
    bool reversed_polarity;
    uint16_t pack_mv;
    uint8_t cell_valid_mask;
    uint16_t cell_mv[6];
} BatterySample;

/* A valid series connection starts at C1 and has no missing taps. */
static inline uint8_t battery_cell_count(uint8_t mask)
{
    uint8_t cells = 0u;
    while (mask & 1u) {
        ++cells;
        mask >>= 1u;
    }
    return !mask && cells <= 6u ? cells : 0u;
}

enum {
    BATTERY_UPDATE_IDLE_OUTPUT_MAX_MV = 2500u,
    BATTERY_UPDATE_IDLE_CELL_MAX_MV = 300u,
    BATTERY_UPDATE_CONFIRM_OUTPUT_MIN_MV = 300u,
    BATTERY_POLARITY_MAX_OUTPUT_MV = 2000u
};

/* Read factory coefficients and prepare PA1–PA3, PA6/PA7 and PC0 as analog
 * inputs. ADC0 remains owned by the cooperative polling loop. */
bool battery_measure_init(void);

/* OUT measurement with an 80% previous, 20% new low-pass filter. */
bool battery_read_pack(BatterySample *sample);
/* A fresh OUT measurement without updating the display averaging state. */
bool battery_read_pack_now(BatterySample *sample);
/* Sample OUT before START and check ADC10 when the filtered OUT is low.
 * A missing pack is a successful measurement with pack_valid clear. */
bool battery_read_start_pack(BatterySample *sample);

static inline uint16_t battery_filter_output_mv(uint16_t previous, uint16_t measured)
{
    return (uint16_t)((4u * (uint32_t)previous + measured + 2u) / 5u);
}

static inline bool battery_polarity_reversed(uint16_t filtered_out_mv,
                                            uint16_t out_raw, uint16_t polarity_raw)
{
    return filtered_out_mv < BATTERY_POLARITY_MAX_OUTPUT_MV &&
           (uint32_t)polarity_raw > (uint32_t)out_raw + 1250u;
}

/* Update-mode voltage gate. This board's ADC reports about 2.3 V with the
 * output unplugged: a fresh pack-channel reading below 2.5 V and C1-C3 below
 * 0.3 V is treated as idle. ADC/calibration uncertainty returns false. It
 * cannot prove physical disconnection or the state of C4-C6. */
bool battery_update_sense_idle(uint16_t *output_mv);

/* The first three balance channels need no PC2/PC3 switching. */
bool battery_read_passive_cells(BatterySample *sample);

/* Read C1–C6 without energizing the output. Validity bits describe the
 * contiguous taps detected independently of OUT. The return value is true
 * only when all six taps are valid. Check the latched mux fault before
 * continuing after any scan. */
bool battery_read_passive_cells6(BatterySample *sample);
bool battery_read_passive_cells6_with_floor(BatterySample *sample,
                                             uint16_t tap_floor_mv);
bool battery_passive_mux_faulted(void);

#endif
