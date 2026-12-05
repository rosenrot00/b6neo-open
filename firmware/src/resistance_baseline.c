#include "resistance_baseline.h"

enum {
    REST_STABLE_MS = 1000u,
    REST_MAX_SAMPLE_AGE_MS = 250u,
    REST_MAX_CURRENT_MA = 30u,
    REST_PACK_SPREAD_MV = 24u,
    REST_CELL_SPREAD_MV = 8u
};

static uint16_t voltage(const ControlAdcFrame *frame, unsigned index)
{
    return index == 0u ? frame->unfiltered_pack_mv :
                         frame->unfiltered_cell_mv[index - 1u];
}

bool resistance_baseline_update(ResistanceBaseline *baseline,
                                const ControlAdcFrame *frame)
{
    if (frame->status != CONTROL_ADC_OK || frame->cells == 0u ||
        frame->cells > 6u || frame->unfiltered_pack_mv == 0u ||
        frame->current_ma > REST_MAX_CURRENT_MA ||
        frame->unfiltered_current_peak_ma > REST_MAX_CURRENT_MA ||
        (frame->cell_valid_mask && frame->cell_valid_mask != (1u << frame->cells) - 1u)) {
        *baseline = (ResistanceBaseline){0};
        return false;
    }

    bool continues = baseline->cells == frame->cells &&
        baseline->cell_mask == frame->cell_valid_mask &&
        frame->completed_at_ms - baseline->sampled_at_ms <= REST_MAX_SAMPLE_AGE_MS;
    const unsigned last = frame->cell_valid_mask ? frame->cells : 0u;
    if (continues) {
        for (unsigned i = 0u; i <= last; ++i) {
            const uint16_t mv = voltage(frame, i);
            if (mv < baseline->minimum_mv[i]) baseline->minimum_mv[i] = mv;
            if (mv > baseline->maximum_mv[i]) baseline->maximum_mv[i] = mv;
            const unsigned spread = baseline->maximum_mv[i] - baseline->minimum_mv[i];
            if (spread > (i == 0u ? REST_PACK_SPREAD_MV : REST_CELL_SPREAD_MV)) {
                continues = false;
                break;
            }
        }
    }
    if (!continues) {
        baseline->stable_since_ms = frame->completed_at_ms;
        for (unsigned i = 0u; i <= last; ++i)
            baseline->minimum_mv[i] = baseline->maximum_mv[i] = voltage(frame, i);
    }
    baseline->sampled_at_ms = frame->completed_at_ms;
    baseline->cells = frame->cells;
    baseline->cell_mask = frame->cell_valid_mask;
    return continues;
}

bool resistance_baseline_ready(const ResistanceBaseline *baseline, uint32_t now_ms)
{
    return baseline && baseline->cells != 0u &&
        baseline->sampled_at_ms - baseline->stable_since_ms >= REST_STABLE_MS &&
        now_ms - baseline->sampled_at_ms <= REST_MAX_SAMPLE_AGE_MS;
}
