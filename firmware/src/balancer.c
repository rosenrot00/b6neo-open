#include "balancer.h"
#include "../ui/naion_profile.h"

enum { BLEED_RESISTANCE_TENTHS_OHM = 75u };

uint16_t balancer_bleed_current_ma(const uint16_t cell_mv[BALANCER_MAX_CELLS],
                                   uint8_t mask)
{
    uint32_t total_mv = 0u;
    for (unsigned cell = 0u; cell < BALANCER_MAX_CELLS; ++cell)
        if (mask & (1u << cell)) total_mv += cell_mv[cell];
    return (uint16_t)((10u * total_mv + BLEED_RESISTANCE_TENTHS_OHM / 2u) /
                      BLEED_RESISTANCE_TENTHS_OHM);
}

ChargerFault balancer_only_mask(LithiumChemistry chemistry,
    const uint16_t cell_mv[BALANCER_MAX_CELLS], uint8_t cells,
    uint8_t valid_mask, uint8_t selected, uint8_t *mask)
{
    enum { MAX_SPREAD_MV = 600u, START_DELTA_MV = 40u, STOP_DELTA_MV = 20u };
    /* Stop at or above each profile's factory discharge cutoff. */
    static const uint16_t floor_mv[] = {
        [LITHIUM_LIPO] = 3300u, [LITHIUM_LIION] = 3200u, [LITHIUM_LIFE] = 2900u,
        [LITHIUM_LIHV] = 3400u, [LITHIUM_NAION] = NAION_DISCHARGE_DEFAULT_MV
    };
    *mask = 0u;
    const LithiumVoltageLimits *limits = lithium_voltage_limits(chemistry);
    if (!limits) return CHARGER_FAULT_BATTERY_TYPE;
    const uint16_t max_mv = chemistry == LITHIUM_LIPO ? 4200u : limits->guard_max_mv;
    if (cells < 2u || cells > BALANCER_MAX_CELLS) return CHARGER_FAULT_CELL;
    if (valid_mask != (1u << cells) - 1u) return CHARGER_FAULT_BALANCE;
    uint16_t low = UINT16_MAX, high = 0u;
    for (unsigned i = 0u; i < cells; ++i) {
        const uint16_t mv = cell_mv[i];
        if (mv < floor_mv[chemistry] || mv > max_mv) return CHARGER_FAULT_CELL;
        if (mv < low) low = mv;
        if (mv > high) high = mv;
    }
    if (high > low + MAX_SPREAD_MV) return CHARGER_FAULT_CELL_SPREAD;
    for (unsigned i = 0u; i < cells; ++i) {
        const uint8_t bit = (uint8_t)(1u << i);
        const unsigned delta = cell_mv[i] - low;
        if (delta >= START_DELTA_MV || ((selected & bit) && delta > STOP_DELTA_MV))
            *mask |= bit;
    }
    return CHARGER_FAULT_NONE;
}

static uint8_t balance_off_steps(int off_steps, int16_t temperature_decic)
{
    if (temperature_decic > 600) {
        int thermal = (temperature_decic - 600) / 3;
        off_steps += thermal > 44 ? 44 : thermal;
    }
    if (off_steps < 10) return 10u;
    if (off_steps > 90) return 90u;
    return (uint8_t)off_steps;
}

ChargeBalanceOutput balancer_lithium_step(LithiumChemistry chemistry,
    const uint16_t cell_mv[6], uint8_t cells,
    uint16_t target_mv, bool storage, uint16_t charge_ma, int16_t temperature_decic,
    uint8_t phase)
{
    /* Cell voltage at which charge balancing can begin for each chemistry. */
    static const uint16_t balance_start_mv[] = {
        4000u, 4000u, 3500u, 4000u, 0u, 0u, 0u, 3300u
    };
    if (!cell_mv || !lithium_voltage_limits(chemistry) ||
        cells < 2u || cells > 6u || phase >= 100u) return (ChargeBalanceOutput){0};
    uint16_t minimum = UINT16_MAX;
    uint16_t maximum = 0u;
    for (unsigned i = 0u; i < cells; ++i) {
        uint16_t mv = cell_mv[i];
        if (mv < 2500u || mv > 5000u) return (ChargeBalanceOutput){0};
        if (mv < minimum) minimum = mv;
        if (mv > maximum) maximum = mv;
    }
    /* Estimate the bleed current across 7.5 ohms. Each duty window starts
     * with its off portion. */
    unsigned charge_duty = (uint32_t)charge_ma * 10u * BLEED_RESISTANCE_TENTHS_OHM / maximum;
    if (charge_duty > 44u) charge_duty = 44u;
    int off_steps = maximum - minimum > 30 ? 0 : 100 - (int)charge_duty;
    uint8_t mask = 0u;
    for (unsigned i = 0u; i < cells; ++i) {
        const uint16_t mv = cell_mv[i];
        if ((storage || mv > balance_start_mv[chemistry]) &&
            (mv > minimum + 8u || mv > target_mv + 5u))
            mask |= (uint8_t)(1u << i);
    }
    const bool on = phase > balance_off_steps(off_steps, temperature_decic);
    return (ChargeBalanceOutput){.selected_mask = mask, .active_mask = on ? mask : 0u};
}

DischargeBalanceOutput balancer_discharge_step(DischargeBalancer *state,
    const uint16_t cell_mv[BALANCER_MAX_CELLS], uint8_t cells,
    DischargeBalanceTarget target, uint32_t elapsed_ms)
{
    DischargeBalanceOutput output = {0};
    if (!state || !cell_mv || cells < 2u || cells > BALANCER_MAX_CELLS)
        return output;

    if (elapsed_ms - state->duty_updated_ms >= 100u) {
        state->duty_updated_ms = elapsed_ms;
        int off_steps = 100;
        int shortfall = (int)target.requested_ma - target.main_limit_ma;
        if (target.taper ||
            (shortfall > 0 && elapsed_ms >= 4000u && target.main_measured_ma > 100u)) {
            int on_steps = shortfall > 0 ? shortfall / 10 : 0;
            off_steps -= on_steps > 56 ? 56 : on_steps;
            if ((int32_t)target.main_measured_ma + state->current_correction_ma >=
                target.requested_ma) {
                state->current_correction_ma -= 10;
                if (state->off_step_trim < 40) ++state->off_step_trim;
            } else {
                state->current_correction_ma += 10;
                if (state->off_step_trim > -40) --state->off_step_trim;
            }
            off_steps += state->off_step_trim;
        }
        state->off_steps = balance_off_steps(off_steps, target.temperature_decic);
    }

    const bool off = (elapsed_ms / 10u) % 100u <= state->off_steps;
    uint8_t selected = state->selected_mask & ((1u << cells) - 1u);
    uint16_t minimum = UINT16_MAX, maximum = 0u;
    for (unsigned i = 0u; i < cells; ++i) {
        uint16_t mv = cell_mv[i];
        if (off) {
            if (mv > target.target_cell_mv) selected |= (uint8_t)(1u << i);
            else if ((uint32_t)mv + 4u < target.target_cell_mv)
                selected &= (uint8_t)~(1u << i);
        }
        if (mv < minimum) minimum = mv;
        if (mv > maximum) maximum = mv;
    }
    state->selected_mask = selected;
    if (off) return output;
    output.mask = selected;
    /* Estimate the capacity contribution as 70% of the midpoint cell
     * voltage divided by the nominal 7.5-ohm bleed resistance. */
    if (selected)
        output.estimated_ma = (uint16_t)((minimum + maximum) * 7u /
                                         (2u * BLEED_RESISTANCE_TENTHS_OHM));
    return output;
}
