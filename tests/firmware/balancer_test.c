#include "balancer.h"

#include <assert.h>
#include <stdio.h>

static void test_discharge_duty(void)
{
    DischargeBalancer state = {.off_steps = 90u};
    uint16_t cells[6] = {3300u, 3290u, 3195u, 3196u};
    DischargeBalanceTarget target = {
        .target_cell_mv = 3200u, .requested_ma = 1000u, .main_limit_ma = 800u,
        .main_measured_ma = 770u, .temperature_decic = 350
    };
    assert(balancer_discharge_step(&state, cells, 4u, target, 3850u).mask == 0u);
    assert(balancer_discharge_step(&state, cells, 4u, target, 4000u).mask == 0u);
    assert(state.off_steps == 79u && state.selected_mask == 3u);
    assert(balancer_discharge_step(&state, cells, 4u, target, 4700u).mask == 0u);
    assert(state.off_steps == 78u);
    assert(balancer_discharge_step(&state, cells, 4u, target, 4780u).mask == 0u);
    DischargeBalanceOutput output = balancer_discharge_step(&state, cells, 4u,
                                                            target, 4790u);
    assert(output.mask == 3u && output.estimated_ma == 303u);
    cells[0] = 3196u;
    cells[1] = 3195u;
    assert(balancer_discharge_step(&state, cells, 4u, target, 5000u).mask == 0u);
    assert(state.selected_mask == 1u);
    assert(balancer_discharge_step(&state, cells, 4u, target, 5990u).mask == 1u);
    assert(balancer_discharge_step(&state, cells, 1u, target, 5990u).mask == 0u);

    state = (DischargeBalancer){.off_steps = 90u};
    target.taper = true;
    assert(balancer_discharge_step(&state, cells, 4u, target, 100u).mask == 0u);
    assert(state.off_steps == 79u);
    target.temperature_decic = 660;
    assert(balancer_discharge_step(&state, cells, 4u, target, 200u).mask == 0u);
    assert(state.off_steps == 90u);
}

int main(void)
{
    test_discharge_duty();
    const uint16_t cell_mv[6] = {4190u, 4210u, 4180u, 4220u, 4195u, 4170u};
    assert(balancer_lithium_step(LITHIUM_LIION, cell_mv, 6u, 4200u, false, 200u, 400, 10u).active_mask == 0u);
    assert(balancer_lithium_step(LITHIUM_LIION, cell_mv, 6u, 4200u, false, 200u, 400, 11u).active_mask == 0x1Fu);
    const ChargeBalanceOutput off_slice = balancer_lithium_step(
        LITHIUM_LIION, cell_mv, 6u, 4200u, false, 200u, 400, 10u);
    assert(off_slice.selected_mask == 0x1Fu && off_slice.active_mask == 0u);
    const uint16_t low_cells[6] = {3990u, 3999u, 3950u, 0u, 0u, 0u};
    assert(balancer_lithium_step(LITHIUM_LIION, low_cells, 3u, 4200u, false, 200u, 400, 99u).active_mask == 0u);
    const uint16_t storage_cells[6] = {3790u, 3804u, 3780u, 0u, 0u, 0u};
    assert(balancer_lithium_step(LITHIUM_LIION, storage_cells, 3u, 3800u, true, 200u, 400, 99u).active_mask == 3u);
    const uint16_t life_cells[6] = {3500u, 3510u, 3540u};
    assert(balancer_lithium_step(LITHIUM_LIFE, life_cells, 3u, 3650u,
                                     false, 200u, 400, 99u).active_mask == 6u);
    assert(balancer_lithium_step(LITHIUM_LIPO, life_cells, 3u, 4200u,
                                     false, 200u, 400, 99u).active_mask == 0u);
    const uint16_t sodium_cells[6] = {3370u, 3380u, 3410u};
    assert(balancer_lithium_step(LITHIUM_NAION, sodium_cells, 3u,
                                     3450u, false, 200u, 400, 99u).active_mask == 6u);
    puts("charge and discharge balancer duty and cell selection passed");
    return 0;
}
