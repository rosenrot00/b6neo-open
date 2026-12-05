#include "resistance_baseline.h"

#include <assert.h>
#include <stdio.h>

static ResistanceBaseline stable_pack(ControlAdcFrame *frame)
{
    ResistanceBaseline baseline = {0};
    const uint32_t first_ms = frame->completed_at_ms;
    assert(!resistance_baseline_update(&baseline, frame));
    assert(!resistance_baseline_ready(&baseline, first_ms));
    for (unsigned i = 1u; i <= 10u; ++i) {
        frame->completed_at_ms += RESISTANCE_BASELINE_INTERVAL_MS;
        assert(resistance_baseline_update(&baseline, frame));
    }
    assert(resistance_baseline_ready(&baseline, frame->completed_at_ms));
    return baseline;
}

int main(void)
{
    ControlAdcFrame frame = {
        .status = CONTROL_ADC_OK, .cells = 4u, .cell_valid_mask = 15u,
        .unfiltered_pack_mv = 13200u,
        .unfiltered_cell_mv = {3300u, 3300u, 3300u, 3300u},
        .completed_at_ms = UINT32_MAX - 500u
    };
    ResistanceBaseline baseline = stable_pack(&frame);
    assert(resistance_baseline_ready(&baseline, frame.completed_at_ms + 150u));
    assert(!resistance_baseline_ready(&baseline, frame.completed_at_ms + 251u));
    frame.completed_at_ms += 100u;
    frame.unfiltered_cell_mv[2] += 4u;
    assert(resistance_baseline_update(&baseline, &frame));
    frame.completed_at_ms += 100u;
    frame.unfiltered_cell_mv[2] -= 5u;
    assert(resistance_baseline_update(&baseline, &frame));
    frame.completed_at_ms += 100u;
    frame.unfiltered_cell_mv[2] += 10u;
    assert(!resistance_baseline_update(&baseline, &frame));
    assert(!resistance_baseline_ready(&baseline, frame.completed_at_ms));

    baseline = stable_pack(&frame);
    frame.cell_valid_mask = 0u;
    assert(!resistance_baseline_update(&baseline, &frame));
    baseline = stable_pack(&frame);
    frame.current_ma = 6u;
    frame.unfiltered_current_peak_ma = 31u;
    assert(!resistance_baseline_update(&baseline, &frame));
    assert(baseline.cells == 0u);
    frame.unfiltered_current_peak_ma = 0u;
    baseline = stable_pack(&frame);
    frame.completed_at_ms += 260u;
    assert(!resistance_baseline_update(&baseline, &frame));
    assert(!resistance_baseline_ready(&baseline, frame.completed_at_ms));
    baseline = stable_pack(&frame);
    frame.unfiltered_pack_mv -= 25u;
    assert(!resistance_baseline_update(&baseline, &frame));
    frame.status = CONTROL_ADC_VALUE_FAULT;
    assert(!resistance_baseline_update(&baseline, &frame));
    assert(baseline.cells == 0u);
    puts("resistance_baseline_test: ok");
    return 0;
}
