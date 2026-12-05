#ifndef RESISTANCE_BASELINE_H
#define RESISTANCE_BASELINE_H

#include "control_adc.h"

enum { RESISTANCE_BASELINE_INTERVAL_MS = 100u };

/* Entry zero tracks OUT; entries one through six track the balance taps. */
typedef struct {
    uint32_t stable_since_ms, sampled_at_ms;
    uint16_t minimum_mv[7], maximum_mv[7];
    uint8_t cells, cell_mask;
} ResistanceBaseline;

/* Returns true when the sample extends the same stable window. Invalid
 * readings clear it; a different pack or a voltage change starts a new one. */
bool resistance_baseline_update(ResistanceBaseline *baseline,
                                const ControlAdcFrame *frame);
bool resistance_baseline_ready(const ResistanceBaseline *baseline, uint32_t now_ms);

#endif
