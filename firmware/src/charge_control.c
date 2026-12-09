#include "charge_control.h"
#include "lithium_logic.h"
#include "../ui/naion_profile.h"

#include <stddef.h>

enum {
    START_CURRENT_MA = 200u,
    MAX_CURRENT_MA = 10000u,
    CURRENT_STEP_MA = 100u,
    MAX_TAP_DELTA_MV = 1000u,
    MAX_CELL_SPREAD_MV = 600u,
    CELL_OVERVOLTAGE_MARGIN_MV = 20u,
    CV_MARGIN_MV = 5u,
    LOW_CURRENT_FINISH_TOLERANCE_MV = 5u,
    CV_ENTER_CHECKS = 12u,
    CV_FINISH_CHECKS = 51u,
    CV_LOW_CURRENT_FINISH_MS = 60000u,
    HOLD_RESTART_MARGIN_MV = 20u,
    HOLD_STOP_MARGIN_MV = 10u,
    HOLD_CHECKS = 12u,
    MAX_CONTROL = 1409u
};

bool charge_control_target_valid(LithiumChemistry chemistry, bool storage,
                                  uint16_t target_cell_mv, uint16_t target_current_ma)
{
    return target_current_ma >= lithium_min_charge_current_ma(chemistry) &&
           target_current_ma <= MAX_CURRENT_MA &&
           target_current_ma % CURRENT_STEP_MA == 0u &&
           lithium_target_valid(chemistry, storage ? LITHIUM_STORAGE : LITHIUM_CHARGE,
                                target_cell_mv);
}

uint16_t charge_control_cell_limit_mv(LithiumChemistry chemistry, uint16_t target_mv)
{
    const LithiumVoltageLimits *limits = lithium_voltage_limits(chemistry);
    if (!limits) return 0u;
    const uint16_t ceiling_mv = target_mv < limits->charge_max_mv ?
        target_mv : limits->charge_max_mv;
    return (uint16_t)(ceiling_mv + CELL_OVERVOLTAGE_MARGIN_MV);
}

uint16_t charge_control_pack_floor_mv(LithiumChemistry chemistry,
    uint8_t cells, bool cell_feedback)
{
    const LithiumVoltageLimits *limits = lithium_voltage_limits(chemistry);
    if (!limits || !cells || cells > 6u) return 0u;
    /* Retain the unloaded OUT threshold above the observed 2.3 V idle
     * voltage. LiIon keeps its existing validated preflight floors. */
    if (chemistry == LITHIUM_LIION) return cells == 1u ? 3500u : 2500u * cells;
    if (chemistry == LITHIUM_NAION) return NAION_CHARGE_FLOOR_MV * cells;
    if (!cell_feedback && cells == 1u) return 3000u;
    return limits->guard_min_mv * cells;
}

uint32_t charge_control_power_current_ma(const ChargeControlPolicy *policy,
                                          uint16_t pack_mv)
{ return pack_mv ? policy->available_power_mw * 1000u / pack_mv : 0u; }

void charge_control_update_power_budget(ChargeControlPolicy *policy, uint32_t power_mw,
                                        uint16_t pack_mv)
{
    if (power_mw == policy->available_power_mw) return;
    policy->available_power_mw = power_mw;
    const uint32_t limit_ma = charge_control_power_current_ma(policy, pack_mv);
    if (policy->requested_ma > limit_ma) {
        policy->requested_ma = (uint16_t)limit_ma;
        policy->rise_checks = 0u;
    }
}

uint16_t charge_control_holding_limit_ma(const ChargeControlPolicy *policy)
{
    return policy->target_current_ma < HOLDING_CHARGE_MAX_MA ?
           policy->target_current_ma : HOLDING_CHARGE_MAX_MA;
}

static uint16_t storage_finish_current(uint16_t target_ma)
{
    const uint16_t finish_ma = target_ma / 5u;
    return finish_ma < 300u ? 300u : finish_ma > 500u ? 500u : finish_ma;
}

bool charge_control_retarget(ChargeControlPolicy *policy, uint16_t current_ma)
{
    if (!policy || policy->holding_phase != CHARGE_HOLDING_OFF ||
        !charge_control_target_valid(policy->chemistry, policy->storage,
                                      policy->target_cell_mv, current_ma)) return false;
    if (current_ma != policy->target_current_ma) {
        policy->target_current_ma = current_ma;
        if (policy->storage) policy->storage_finish_ma = storage_finish_current(current_ma);
        policy->rise_checks = policy->cv_confirmations = policy->balance_checks = 0u;
        policy->low_current_timing = false;
    }
    return true;
}

uint16_t charge_control_pack_limit_for_cells(
    LithiumChemistry chemistry, uint16_t target_mv, bool cell_valid, uint8_t cells)
{
    const LithiumVoltageLimits *limits = lithium_voltage_limits(chemistry);
    if (!limits || !cells || cells > 6u) return 0u;
    if (!cell_valid) return (uint16_t)((target_mv + 30u) * cells);
    const unsigned menu_limit_mv = (target_mv + 500u) * cells;
    const unsigned chemistry_limit_mv = limits->guard_max_mv * cells +
                                        (cells > 1u ? 1000u : 500u);
    return (uint16_t)(menu_limit_mv < chemistry_limit_mv ?
                      menu_limit_mv : chemistry_limit_mv);
}

uint16_t charge_start_control(uint16_t pack_mv, uint16_t input_mv,
                                            bool low_current)
{
    if (input_mv == 0u) return 0u;
    /* Seed the converter 200 mV above the pack reference. Truncate the
     * period-scaled intermediate voltage before calculating the final
     * compare. */
    const uint32_t period = 1439u;
    const uint32_t request_mv = (uint32_t)pack_mv + (low_current ? 0u : 200u);
    uint32_t scaled_mv = request_mv * MAX_CONTROL / period;
    uint32_t control = scaled_mv * period / input_mv;
    if (control < 30u) return 30u;
    if (control > MAX_CONTROL) return MAX_CONTROL;
    return (uint16_t)control;
}

DcPwmMode charge_seed_for_voltage(uint16_t battery_mv,
    uint16_t input_mv, bool low_current, uint16_t *control)
{
    /* The buck-to-boost crossover is input voltage times the maximum compare
     * divided by the timer period. */
    const uint32_t period = 1439u;
    const uint32_t crossover_mv = input_mv * MAX_CONTROL / period;
    uint32_t request_mv = battery_mv + (low_current ? 0u : 200u);
    if (request_mv < crossover_mv) {
        *control = charge_start_control(battery_mv, input_mv,
                                                      low_current);
        return DC_PWM_FORWARD;
    }
    if (request_mv <= crossover_mv + 50u) request_mv = crossover_mv + 100u;
    uint32_t seed = period * (request_mv - crossover_mv) / request_mv;
    if (seed < 30u) seed = 30u;
    if (seed > MAX_CONTROL) seed = MAX_CONTROL;
    *control = (uint16_t)seed;
    return DC_PWM_REVERSE;
}

static ChargeControlFault voltage_fault(
    const ChargeControlFeedback *feedback, LithiumChemistry chemistry, uint16_t target_mv,
    const InputVoltageGuard *input)
{
    if (!feedback || !input_guard_allowed(input, feedback->input_mv))
        return CHARGE_CONTROL_INPUT;
    const unsigned cells = feedback->cells > 1u ? feedback->cells : 1u;
    const uint16_t low_mv = cells > 1u ? feedback->other_cell_mv : feedback->cell_mv;
    const uint16_t sum_mv = cells > 1u ? feedback->cell_sum_mv : feedback->cell_mv;
    const uint16_t floor_mv = charge_control_pack_floor_mv(chemistry, (uint8_t)cells,
                                                            feedback->cell_valid);
    if (!floor_mv || feedback->pack_mv < floor_mv)
        return CHARGE_CONTROL_PACK;
    if (feedback->cell_valid && low_mv * cells < floor_mv)
        return CHARGE_CONTROL_CELL;
    if (feedback->cell_valid &&
        ((uint32_t)feedback->pack_mv + MAX_TAP_DELTA_MV < sum_mv ||
         (uint32_t)sum_mv + MAX_TAP_DELTA_MV < feedback->pack_mv))
        return CHARGE_CONTROL_TAP;
    if (feedback->pack_mv > charge_control_pack_limit_for_cells(
            chemistry, target_mv, feedback->cell_valid, (uint8_t)cells) ||
        (feedback->cell_valid &&
         feedback->cell_mv > charge_control_cell_limit_mv(chemistry, target_mv)))
        return CHARGE_CONTROL_OVERVOLTAGE;
    return CHARGE_CONTROL_NO_FAULT;
}

ChargeControlFault charge_control_preflight(
    const ChargeControlFeedback *feedback, LithiumChemistry chemistry, bool storage,
    uint16_t target_mv,
    uint16_t target_ma, const InputVoltageGuard *input)
{
    if (!charge_control_target_valid(chemistry, storage, target_mv, target_ma))
        return CHARGE_CONTROL_BAD_CONFIG;
    ChargeControlFault fault = voltage_fault(feedback, chemistry, target_mv, input);
    if (fault != CHARGE_CONTROL_NO_FAULT) return fault;
    const unsigned cells = feedback->cells > 1u ? feedback->cells : 1u;
    if (cells > 1u && feedback->cell_valid &&
        feedback->cell_mv > (uint32_t)feedback->other_cell_mv + MAX_CELL_SPREAD_MV)
        return CHARGE_CONTROL_SPREAD;
    const unsigned measured_mv = feedback->cell_valid ?
        (cells > 1u ? feedback->other_cell_mv : feedback->cell_mv) : feedback->pack_mv;
    if (storage) {
        if (measured_mv >= (feedback->cell_valid ? target_mv : target_mv * cells))
            return CHARGE_CONTROL_ALREADY_FULL;
    } else if (measured_mv > (feedback->cell_valid ? target_mv - 10u :
                                            (target_mv - 20u) * cells)) {
        /* Use the lowest detected tap, or OUT when charging without taps. */
        return CHARGE_CONTROL_ALREADY_FULL;
    }
    if (feedback->current_ma > 30u)
        return CHARGE_CONTROL_OVERCURRENT;
    return CHARGE_CONTROL_NO_FAULT;
}

void charge_control_policy_start(ChargeControlPolicy *policy,
                                  LithiumChemistry chemistry, bool storage,
                                  uint32_t now_ms, uint16_t target_mv,
                                  uint16_t target_ma, uint32_t available_power_mw,
                                  bool cell_feedback, const InputVoltageGuard *input)
{
    if (!policy) return;
    *policy = (ChargeControlPolicy){0};
    policy->started_ms = now_ms;
    policy->last_sample_ms = now_ms;
    policy->target_cell_mv = target_mv;
    policy->target_current_ma = target_ma;
    policy->chemistry = chemistry;
    policy->storage = storage;
    if (storage) {
        /* End Storage charging below one fifth of the requested current,
         * bounded to 300–500 mA. */
        policy->storage_finish_ma = storage_finish_current(target_ma);
    }
    policy->available_power_mw = available_power_mw;
    policy->cell_feedback = cell_feedback;
    policy->input = input;
    policy->requested_ma = target_ma < START_CURRENT_MA ? target_ma : START_CURRENT_MA;
    policy->control = 30u;
}

static ChargeControlDecision fail(ChargeControlPolicy *policy,
                                   ChargeControlFault fault)
{
    if (policy) policy->fault = fault;
    return CHARGE_CONTROL_FAULT;
}

static uint8_t cv_checks(uint8_t count, bool over)
{
    if (over) return count < CV_ENTER_CHECKS ? count + 1u : count;
    return count ? count - 1u : 0u;
}

static void hold_wait(ChargeControlPolicy *policy)
{
    policy->holding_phase = CHARGE_HOLDING_WAIT;
    policy->holding_checks = 0u;
    policy->requested_ma = 0u;
    policy->current_seen = false;
    policy->connection_drop = false;
    policy->missing_current_ms = 0u;
}

static ChargeControlDecision complete_charge(ChargeControlPolicy *policy,
                                               uint32_t now_ms)
{
    if (!policy->holding_enabled || (unsigned)policy->chemistry > LITHIUM_LIHV)
        return CHARGE_CONTROL_DONE;
    policy->completion_elapsed_ms = now_ms - policy->started_ms;
    policy->completion_mah = policy->moved_mah;
    policy->last_sample_ms = now_ms;
    policy->cv = false;
    policy->balance_only = false;
    hold_wait(policy);
    return CHARGE_CONTROL_CONTINUE;
}

static void holding_step(ChargeControlPolicy *policy,
                         const ChargeControlFeedback *feedback)
{
    const unsigned cells = feedback->cells > 1u ? feedback->cells : 1u;
    const unsigned measured = !policy->cell_feedback ? feedback->pack_mv :
        cells == 1u ? feedback->cell_mv :
        ((unsigned)feedback->cell_mv + feedback->other_cell_mv) / 2u;
    const unsigned scale = policy->cell_feedback ? 1u : cells;
    const unsigned target = policy->target_cell_mv;
    const bool cell_at_target = policy->cell_feedback && feedback->cell_mv >= target;
    const uint32_t available_ma = charge_control_power_current_ma(policy,
                                                                   feedback->pack_mv);
    uint16_t limit = charge_control_holding_limit_ma(policy);
    if (available_ma < limit) limit = (uint16_t)available_ma;
    if (policy->holding_phase == CHARGE_HOLDING_WAIT) {
        if (!limit || cell_at_target ||
            measured >= (target - HOLD_RESTART_MARGIN_MV) * scale) {
            policy->holding_checks = 0u;
        } else if (++policy->holding_checks >= HOLD_CHECKS) {
            policy->holding_phase = CHARGE_HOLDING_TOP_UP;
            policy->holding_checks = 0u;
            policy->requested_ma = limit < START_CURRENT_MA ? limit : START_CURRENT_MA;
            policy->current_seen = false;
            policy->missing_current_ms = 0u;
            policy->rise_checks = 0u;
        }
        return;
    }
    if (measured > (target - HOLD_STOP_MARGIN_MV) * scale)
        ++policy->holding_checks;
    else policy->holding_checks = 0u;
    if (!limit || cell_at_target || policy->holding_checks >= HOLD_CHECKS) {
        hold_wait(policy);
    } else if (policy->requested_ma >= limit) {
        policy->requested_ma = limit;
        policy->rise_checks = 0u;
    } else if (!policy->holding_checks && policy->current_seen) {
        if (policy->rise_checks < HOLD_CHECKS) ++policy->rise_checks;
        if (policy->rise_checks == HOLD_CHECKS) {
            uint16_t next = policy->requested_ma + 5u;
            policy->requested_ma = next < limit ? next : limit;
        }
    } else policy->rise_checks = 0u;
}

ChargeControlDecision charge_control_policy_step(
    ChargeControlPolicy *policy, const ChargeControlFeedback *feedback,
    uint32_t now_ms)
{
    if (!policy ||
        !charge_control_target_valid(policy->chemistry, policy->storage, policy->target_cell_mv,
                                      policy->target_current_ma) ||
        policy->control < 30u || policy->control > MAX_CONTROL || !policy->input ||
        policy->available_power_mw == 0u || policy->available_power_mw > 200000u)
        return fail(policy, CHARGE_CONTROL_BAD_CONFIG);
    uint32_t delta_ms = now_ms - policy->last_sample_ms;
    if (delta_ms == 0u || delta_ms > 35u)
        return fail(policy, CHARGE_CONTROL_STALE);
    if (feedback && feedback->cell_valid != policy->cell_feedback)
        return fail(policy, CHARGE_CONTROL_CELL);
    ChargeControlFault volts = voltage_fault(feedback, policy->chemistry, policy->target_cell_mv, policy->input);
    if (volts != CHARGE_CONTROL_NO_FAULT) return fail(policy, volts);
    if (feedback->cells > 1u && feedback->cell_valid &&
        feedback->cell_mv > (uint32_t)feedback->other_cell_mv + MAX_CELL_SPREAD_MV) {
        if (++policy->spread_checks > 100u) return fail(policy, CHARGE_CONTROL_SPREAD);
    } else if (policy->spread_checks) --policy->spread_checks;
    uint16_t charge_ma = feedback->current_is_charge ? feedback->current_ma : 0u;
    if (feedback->current_is_discharge && feedback->current_ma > 60u) {
        policy->reverse_current_ms += delta_ms;
        if (policy->reverse_current_ms >= 80u)
            return fail(policy, CHARGE_CONTROL_WRONG_DIRECTION);
    } else policy->reverse_current_ms = 0u;
    if (charge_ma >= 25u) {
        policy->current_seen = true;
        policy->missing_current_ms = 0u;
        policy->connection_drop = false;
    } else if (!policy->balance_only && (policy->requested_ma >= 75u || policy->connection_drop)) {
        /* CV taper may legitimately reach zero. A sudden drop from
         * appreciable current remains suspect even near the voltage limit. */
        if (policy->last_charge_ma >= 75u) policy->connection_drop = true;
        if (!policy->cv || policy->connection_drop) {
            policy->missing_current_ms += delta_ms;
            if (policy->missing_current_ms >= (policy->current_seen ? 250u : 3000u))
                return fail(policy, policy->current_seen ? CHARGE_CONTROL_CONNECTION_BREAK :
                                                CHARGE_CONTROL_NO_CURRENT);
        } else policy->missing_current_ms = 0u;
    } else {
        policy->missing_current_ms = 0u;
        policy->connection_drop = false;
    }
    uint32_t area = ((uint32_t)policy->last_charge_ma + charge_ma) * delta_ms / 2u;
    uint32_t accumulated = policy->capacity_remainder_ma_ms + area;
    policy->moved_mah += accumulated / 3600000u;
    policy->capacity_remainder_ma_ms = accumulated % 3600000u;
    policy->last_charge_ma = charge_ma;
    /* Limits trigger at equality. If both time and capacity expire together,
     * report time first. A zero limit is disabled. */
    if (policy->time_limit_ms && now_ms - policy->started_ms >= policy->time_limit_ms)
        return fail(policy, CHARGE_CONTROL_TIME);
    if (policy->capacity_limit_mah && policy->moved_mah >= policy->capacity_limit_mah)
        return fail(policy, CHARGE_CONTROL_CAPACITY);
    if (policy->holding_phase != CHARGE_HOLDING_OFF) {
        holding_step(policy, feedback);
        policy->last_sample_ms = now_ms;
        return CHARGE_CONTROL_CONTINUE;
    }
    const unsigned cells = feedback->cells > 1u ? feedback->cells : 1u;
    const bool multicell = cells > 1u;
    const bool low_current = policy->target_current_ma == LITHIUM_LOW_CHARGE_MA;
    const bool low_current_pack_only = low_current && !policy->cell_feedback;
    const bool balanced_pack = multicell && policy->cell_feedback;
    /* For pack-only 2–6S, add 10 mV per cell to the OUT crossover. With
     * taps, add 5 mV per cell. */
    const uint32_t cell_cv_mv = (uint32_t)policy->target_cell_mv + CV_MARGIN_MV;
    const uint32_t pack_cv_mv = (cell_cv_mv +
        (multicell && !policy->cell_feedback ? CV_MARGIN_MV : 0u)) * cells;
    const uint32_t cv_mv = policy->cell_feedback ? cell_cv_mv : pack_cv_mv;
    const uint16_t finish_mv = policy->cell_feedback ?
        (multicell ? feedback->other_cell_mv : feedback->cell_mv) : feedback->pack_mv;
    const uint32_t finish_target_mv = multicell && !policy->cell_feedback ?
        pack_cv_mv : policy->target_cell_mv;
    /* OUT can settle right at the CV crossover at 100 mA. Allow a small
     * measurement window once the controller has entered CV. */
    const bool all_at_target = low_current_pack_only ?
        (uint32_t)finish_mv + LOW_CURRENT_FINISH_TOLERANCE_MV >= pack_cv_mv :
        finish_mv > finish_target_mv;
    const bool high_above_finish = balanced_pack && feedback->cell_mv >= policy->target_cell_mv + 10u;
    if (policy->balance_only) {
        /* Keep zero compares while only the bleed shunts are needed. Resume
         * charging if the lowest tap falls below target. */
        if (all_at_target && !high_above_finish) {
            policy->balance_checks = 0u;
            if (++policy->cv_confirmations >= CV_FINISH_CHECKS)
                return complete_charge(policy, now_ms);
        } else if (all_at_target) {
            if (policy->cv_confirmations) --policy->cv_confirmations;
            if (policy->balance_checks) --policy->balance_checks;
        } else if (++policy->balance_checks >= CV_FINISH_CHECKS) {
            policy->balance_only = false;
            policy->balance_checks = 0u;
            policy->cv_confirmations = 0u;
            policy->requested_ma = low_current ? LITHIUM_LOW_CHARGE_MA : 150u;
        }
        policy->last_sample_ms = now_ms;
        return CHARGE_CONTROL_CONTINUE;
    }
    const bool cell_over_target = policy->cell_feedback && feedback->cell_mv > cell_cv_mv;
    const bool pack_over_target = feedback->pack_mv > pack_cv_mv ||
        (low_current_pack_only && feedback->pack_mv == pack_cv_mv);
    if (!policy->cv) {
        /* Count separate consecutive OUT and highest-tap readings before
         * entering constant voltage. */
        policy->cv_cell_checks = cv_checks(policy->cv_cell_checks, cell_over_target);
        policy->cv_pack_checks = cv_checks(policy->cv_pack_checks, pack_over_target);
        policy->cv = policy->cv_cell_checks >= CV_ENTER_CHECKS ||
                policy->cv_pack_checks >= CV_ENTER_CHECKS;
        if (policy->cv) policy->rise_checks = 0u;
    }
    /* Limit current to available output power divided by measured pack
     * voltage. In constant current, add 5 mA per update after 12 eligible
     * frames. */
    uint32_t current_limit = charge_control_power_current_ma(policy, feedback->pack_mv);
    if (current_limit > policy->target_current_ma)
        current_limit = policy->target_current_ma;
    /* Either qualifying counter can enter constant voltage. Regulate against
     * the highest tap if present, otherwise OUT. */
    const uint16_t regulated_mv = policy->cell_feedback ? feedback->cell_mv : feedback->pack_mv;
    const uint16_t cv_deadband_mv = policy->cell_feedback ? 5u : 10u;
    if (low_current && policy->cv && regulated_mv >= cv_mv &&
        policy->requested_ma > 20u) {
        policy->requested_ma -= 5u;
        policy->rise_checks = 0u;
    } else if (low_current && policy->requested_ma > current_limit) {
        policy->requested_ma = (uint16_t)current_limit;
        policy->rise_checks = 0u;
    } else if (policy->cv && regulated_mv > cv_mv + cv_deadband_mv &&
        policy->requested_ma > 150u) {
        policy->requested_ma -= 20u;
        policy->rise_checks = 0u;
    } else if (policy->requested_ma > current_limit + 10u && policy->requested_ma > 100u) {
        policy->requested_ma -= 10u;
        policy->rise_checks = 0u;
    } else if (policy->cv ? (regulated_mv < cv_mv && policy->requested_ma < current_limit)
                     : (policy->requested_ma + 10u < current_limit)) {
        if (policy->rise_checks < CV_ENTER_CHECKS) ++policy->rise_checks;
        if (policy->rise_checks == CV_ENTER_CHECKS) {
            uint16_t raised = policy->requested_ma + 5u;
            policy->requested_ma = raised <= policy->target_current_ma ?
                              raised : policy->target_current_ma;
        }
    } else {
        policy->rise_checks = 0u;
    }
    if (policy->cv && !policy->connection_drop) {
        /* Select the termination current for the pack size, then check the
         * lowest tap or OUT. */
        const bool voltage_override = policy->cell_feedback ?
            finish_mv > policy->target_cell_mv + 5u || feedback->cell_mv > policy->target_cell_mv + 30u :
            feedback->pack_mv > (policy->target_cell_mv + 10u) * cells;
        const bool below_400_override = voltage_override ||
            ((uint32_t)feedback->input_mv + 2000u > feedback->pack_mv &&
             (uint32_t)feedback->pack_mv + 2000u > feedback->input_mv);
        const uint16_t finish_current_ma = policy->storage_finish_ma ?
            policy->storage_finish_ma : multicell ? 200u : 300u;
        const bool finish_eligible = low_current ?
            charge_ma <= LITHIUM_LOW_CHARGE_MA / 2u :
            charge_ma < finish_current_ma ||
            (charge_ma < 400u && below_400_override);
        if (finish_eligible) {
            if (all_at_target && !high_above_finish) {
                policy->balance_checks = 0u;
                if (++policy->cv_confirmations >= CV_FINISH_CHECKS)
                    return complete_charge(policy, now_ms);
            } else if (balanced_pack && all_at_target) {
                if (++policy->balance_checks >= CV_FINISH_CHECKS) {
                    policy->balance_only = true;
                    policy->balance_checks = 0u;
                    policy->cv_confirmations = 0u;
                    policy->last_sample_ms = now_ms;
                    return CHARGE_CONTROL_CONTINUE;
                }
            } else if (!balanced_pack) policy->cv_confirmations = 0u;
        } else {
            if (policy->cv_confirmations) --policy->cv_confirmations;
            if (policy->balance_checks) --policy->balance_checks;
        }

        if (finish_eligible && (!low_current || all_at_target) &&
            (!policy->cell_feedback || charge_ma < 200u)) {
            if (!policy->low_current_timing) {
                policy->low_current_timing = true;
                policy->low_current_since_ms = now_ms;
            }
            if (now_ms - policy->low_current_since_ms >= CV_LOW_CURRENT_FINISH_MS)
                return complete_charge(policy, now_ms);
        } else policy->low_current_timing = false;
    }
    policy->last_sample_ms = now_ms;
    return CHARGE_CONTROL_CONTINUE;
}

bool charge_control_policy_adjust(ChargeControlPolicy *policy, uint16_t charge_ma)
{
    /* Adjust the compare by one count per current update. In constant
     * current, raise it below the setpoint minus 10 mA and lower it above
     * the setpoint plus 50 mA. */
    const uint16_t high_margin = policy->target_current_ma == LITHIUM_LOW_CHARGE_MA ?
        10u : 50u;
    if (charge_ma + 10u < policy->requested_ma) {
        if (policy->control == MAX_CONTROL) {
            policy->fault = CHARGE_CONTROL_SATURATED;
            return false;
        }
        ++policy->control;
    } else if (charge_ma > (uint32_t)policy->requested_ma + high_margin &&
               policy->control > 30u)
        --policy->control;
    return true;
}
