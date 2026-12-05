#include "discharge_control.h"
#include "lithium_logic.h"
#include "run_current.h"

#include <stddef.h>

typedef struct {
    uint16_t floor_mv, ceiling_mv, target_min_mv, target_max_mv;
} CellLimits;

static CellLimits limits_for(DischargeChemistry chemistry)
{
    const LithiumVoltageLimits *limits = lithium_voltage_limits((LithiumChemistry)chemistry);
    if (limits) {
        /* Discharge accepts a pack at the highest selectable charge target,
         * including LiIon at 4.25 V and LiHV at 4.50 V per cell. */
        const uint16_t ceiling = limits->charge_max_mv > limits->guard_max_mv ?
                                 limits->charge_max_mv : limits->guard_max_mv;
        return (CellLimits){limits->guard_min_mv, ceiling, limits->discharge_min_mv,
                            limits->discharge_max_mv};
    }
    if (chemistry == DISCHARGE_CONTROL_NIMH || chemistry == DISCHARGE_CONTROL_NICD)
        return (CellLimits){300u, 2000u, 600u, 1000u};
    if (chemistry == DISCHARGE_CONTROL_PB)
        return (CellLimits){1500u, 3000u, 1800u, 2000u};
    return (CellLimits){0};
}

bool discharge_control_voltage_bounds(
    DischargeChemistry chemistry, uint16_t *floor_mv,
    uint16_t *ceiling_mv)
{
    const CellLimits limits = limits_for(chemistry);
    if (!limits.floor_mv || !floor_mv || !ceiling_mv) return false;
    *floor_mv = limits.floor_mv;
    *ceiling_mv = limits.ceiling_mv;
    return true;
}

bool discharge_control_target_cell_valid(
    DischargeChemistry chemistry, uint16_t target_cell_mv)
{
    const CellLimits limits = limits_for(chemistry);
    return limits.target_min_mv && target_cell_mv >= limits.target_min_mv &&
           target_cell_mv <= limits.target_max_mv &&
           (target_cell_mv - limits.target_min_mv) % 100u == 0u;
}

bool discharge_control_program_target_valid(DischargeChemistry chemistry,
    uint16_t target_cell_mv, bool storage)
{
    if (storage)
        return lithium_target_valid((LithiumChemistry)chemistry, LITHIUM_STORAGE,
                                    target_cell_mv);
    return discharge_control_target_cell_valid(chemistry, target_cell_mv);
}

DischargeControlFault discharge_control_voltage_fault(
    const DischargeControlPolicy *policy,
    const DischargeControlFeedback *feedback)
{
    if (!feedback || !policy) return DISCHARGE_CONTROL_FAULT_BAD_STATE;
    const CellLimits limits = limits_for(policy->chemistry);
    if (!limits.floor_mv) return DISCHARGE_CONTROL_FAULT_BAD_STATE;
    if (feedback->input_mv == 0u ||
        feedback->input_mv > INPUT_GUARD_RUN_MAX_MV)
        return DISCHARGE_CONTROL_FAULT_INPUT;
    const unsigned cells = feedback->cells > 1u ? feedback->cells : 1u;
    const uint16_t high_mv = cells > 1u ? feedback->other_cell_mv :
                                          feedback->cell_mv;
    const uint16_t sum_mv = cells > 1u ? feedback->cell_sum_mv :
                                         feedback->cell_mv;
    const unsigned pack_ceiling_mv = limits.ceiling_mv * cells +
        (cells > 1u ? DISCHARGE_CONTROL_TAP_MAX_DELTA_MV : 0u);
    if (cells > (discharge_uses_lithium_limits(policy->chemistry) ? 6u : 15u))
        return DISCHARGE_CONTROL_FAULT_CELL;
    if (feedback->pack_mv > pack_ceiling_mv) return DISCHARGE_CONTROL_FAULT_PACK_HIGH;
    if (feedback->pack_mv < limits.floor_mv * cells)
        return DISCHARGE_CONTROL_FAULT_PACK;
    if (feedback->cell_valid != policy->cell_feedback ||
        (policy->chemistry == DISCHARGE_CONTROL_NAION && !feedback->cell_valid) ||
        (cells > 1u && !feedback->cell_valid &&
         policy->storage))
        return DISCHARGE_CONTROL_FAULT_CELL;
    if (!feedback->cell_valid) return DISCHARGE_CONTROL_FAULT_NO_FAULT;
    if (feedback->cell_mv < limits.floor_mv ||
        high_mv > limits.ceiling_mv)
        return DISCHARGE_CONTROL_FAULT_CELL;
    if ((uint32_t)feedback->pack_mv +
            DISCHARGE_CONTROL_TAP_MAX_DELTA_MV < sum_mv ||
        (uint32_t)sum_mv +
            DISCHARGE_CONTROL_TAP_MAX_DELTA_MV < feedback->pack_mv)
        return DISCHARGE_CONTROL_FAULT_TAP;
    return DISCHARGE_CONTROL_FAULT_NO_FAULT;
}

static DischargeControlDecision fail(DischargeControlPolicy *policy,
                                       DischargeControlFault reason)
{
    if (policy) policy->fault = reason;
    return DISCHARGE_CONTROL_FAULT;
}

DischargePreflightReason discharge_control_preflight_reason(
    const DischargeControlFeedback *feedback)
{
    return discharge_control_preflight_reason_for(
        feedback, DISCHARGE_CONTROL_LIION);
}

DischargePreflightReason discharge_control_preflight_reason_for(
    const DischargeControlFeedback *feedback,
    DischargeChemistry chemistry)
{
    if (!feedback ||
        feedback->input_mv < INPUT_GUARD_MIN_MV ||
        feedback->input_mv > INPUT_GUARD_START_MAX_MV)
        return DISCHARGE_PREFLIGHT_INPUT;
    return discharge_control_rest_reason(feedback, chemistry);
}

DischargePreflightReason discharge_control_rest_reason(
    const DischargeControlFeedback *feedback,
    DischargeChemistry chemistry)
{
    return discharge_control_rest_reason_for(feedback, chemistry, false);
}

DischargePreflightReason discharge_control_rest_reason_for(
    const DischargeControlFeedback *feedback,
    DischargeChemistry chemistry, bool pack_only)
{
    const CellLimits limits = limits_for(chemistry);
    if (!limits.floor_mv || !feedback) return DISCHARGE_PREFLIGHT_CELL;
    const unsigned cells = feedback->cells > 1u ? feedback->cells : 1u;
    const uint16_t high_mv = cells > 1u ? feedback->other_cell_mv :
                                          feedback->cell_mv;
    const uint16_t sum_mv = cells > 1u ? feedback->cell_sum_mv :
                                         feedback->cell_mv;
    const unsigned pack_ceiling_mv = limits.ceiling_mv * cells +
        (cells > 1u ? DISCHARGE_CONTROL_TAP_MAX_DELTA_MV : 0u);
    if (cells > (discharge_uses_lithium_limits(chemistry) ? 6u : 15u) ||
        feedback->pack_mv < limits.floor_mv * cells ||
        feedback->pack_mv > pack_ceiling_mv)
        return DISCHARGE_PREFLIGHT_PACK;
    if ((!feedback->cell_valid &&
         (chemistry == DISCHARGE_CONTROL_NAION || (cells > 1u && !pack_only))) ||
        (feedback->cell_valid && (feedback->cell_mv < limits.floor_mv ||
        high_mv > limits.ceiling_mv)))
        return DISCHARGE_PREFLIGHT_CELL;
    if (feedback->cell_valid && ((uint32_t)feedback->pack_mv +
            DISCHARGE_CONTROL_TAP_MAX_DELTA_MV < sum_mv ||
        (uint32_t)sum_mv +
            DISCHARGE_CONTROL_TAP_MAX_DELTA_MV < feedback->pack_mv))
        return DISCHARGE_PREFLIGHT_TAP;
    if (feedback->current_ma > 30u) return DISCHARGE_PREFLIGHT_ZERO;
    return DISCHARGE_PREFLIGHT_OK;
}

bool discharge_control_preflight(const DischargeControlFeedback *feedback)
{
    return discharge_control_preflight_reason(feedback) ==
           DISCHARGE_PREFLIGHT_OK;
}

bool discharge_control_target_valid(uint16_t target_ma)
{
    return target_ma >= DISCHARGE_CONTROL_TARGET_MA &&
           target_ma <= DISCHARGE_CONTROL_MAX_TARGET_MA &&
           target_ma % 100u == 0u;
}

uint32_t discharge_control_power_current_ma(uint16_t pack_mv)
{ return pack_mv ? 10000000u / pack_mv : 0u; }

uint16_t discharge_control_control_limit(uint16_t target_ma)
{
    if (!discharge_control_target_valid(target_ma)) return 0u;
    /* Bound the PWM setting as a function of the requested current.
     * Measured-current checks enforce the current limit separately. */
    return (uint16_t)(DISCHARGE_CONTROL_MAX_CONTROL +
                      target_ma - DISCHARGE_CONTROL_TARGET_MA);
}

void discharge_control_policy_start(DischargeControlPolicy *policy,
                                     uint32_t started_ms,
                                     uint16_t target_ma,
                                     uint16_t target_cell_mv)
{
    discharge_control_policy_start_for(policy, started_ms, target_ma,
        target_cell_mv, DISCHARGE_CONTROL_LIION, true);
}

void discharge_control_policy_start_for(DischargeControlPolicy *policy,
    uint32_t started_ms, uint16_t target_ma,
    uint16_t target_cell_mv, DischargeChemistry chemistry,
    bool cell_feedback)
{
    if (!policy) return;
    *policy = (DischargeControlPolicy){0};
    policy->started_ms = started_ms;
    policy->last_sample_ms = started_ms;
    policy->control = DISCHARGE_CONTROL_INITIAL_CONTROL;
    policy->target_ma = target_ma;
    policy->requested_ma = DISCHARGE_CONTROL_TARGET_MA;
    policy->target_cell_mv = target_cell_mv;
    policy->chemistry = chemistry;
    policy->cell_feedback = cell_feedback;
    policy->startup_request_pending = true;
}

DischargeControlDecision discharge_control_policy_step(
    DischargeControlPolicy *policy, const DischargeControlFeedback *feedback,
    uint32_t sampled_ms, uint16_t *next_control)
{
    if (!policy || !next_control ||
        !discharge_control_target_valid(policy->target_ma) ||
        (!policy->measuring_ir &&
         !discharge_control_program_target_valid(policy->chemistry,
            policy->target_cell_mv, policy->storage)) ||
        policy->requested_ma < (policy->finishing ? 30u :
                                DISCHARGE_CONTROL_TARGET_MA) ||
        policy->requested_ma > policy->target_ma)
        return fail(policy, DISCHARGE_CONTROL_FAULT_BAD_STATE);
    DischargeControlFault voltage = discharge_control_voltage_fault(policy, feedback);
    if (voltage != DISCHARGE_CONTROL_FAULT_NO_FAULT) return fail(policy, voltage);
    if (sampled_ms == policy->last_sample_ms ||
        (uint32_t)(sampled_ms - policy->last_sample_ms) > DISCHARGE_CONTROL_SAMPLE_MAX_MS)
        return fail(policy, DISCHARGE_CONTROL_FAULT_STALE_SAMPLE);
    uint32_t elapsed = sampled_ms - policy->started_ms;
    /* The bounded IR pulse has its own current ceiling. */
    const bool regulating_ir = policy->measuring_ir && !policy->startup_request_pending;
    uint32_t by_power_ma = policy->measuring_ir && feedback->cells > 1u ?
        policy->target_ma : discharge_control_power_current_ma(feedback->pack_mv);
    uint16_t ceiling_ma = by_power_ma < policy->target_ma ?
                          (uint16_t)by_power_ma : policy->target_ma;
    if (ceiling_ma < 100u ||
        (!regulating_ir &&
         feedback->current_ma > by_power_ma + DISCHARGE_CONTROL_OVERCURRENT_MARGIN_MA))
        return fail(policy, DISCHARGE_CONTROL_FAULT_POWER);
    if (policy->requested_ma > ceiling_ma)
        policy->requested_ma = ceiling_ma;
    const uint16_t overcurrent_limit_ma = policy->finishing ?
        policy->target_ma : policy->requested_ma;
    if (!regulating_ir && (uint32_t)feedback->current_ma >
        (uint32_t)overcurrent_limit_ma + DISCHARGE_CONTROL_OVERCURRENT_MARGIN_MA)
        return fail(policy, DISCHARGE_CONTROL_FAULT_OVERCURRENT);
    if ((feedback->current_is_charge && feedback->current_ma >= 150u) ||
        (!feedback->current_is_discharge &&
         !feedback->current_is_charge && feedback->current_ma > 30u))
        return fail(policy, DISCHARGE_CONTROL_FAULT_WRONG_DIRECTION);
    uint32_t interval = sampled_ms - policy->last_sample_ms;
    uint16_t discharge_ma = feedback->current_is_discharge ?
                            feedback->current_ma : 0u;
    /* mA * ms / 3,600,000 = mAh. Integrate only fresh, accepted frames and
     * retain the fractional remainder so long runs do not lose capacity. */
    uint32_t area = ((uint32_t)policy->last_discharge_ma + discharge_ma) *
                    interval / 2u;
    uint32_t accumulated = policy->capacity_remainder_ma_ms + area +
                           feedback->balance_area_ma_ms;
    policy->moved_mah += accumulated / 3600000u;
    policy->capacity_remainder_ma_ms = accumulated % 3600000u;
    policy->last_discharge_ma = discharge_ma;
    if (policy->time_limit_ms && elapsed >= policy->time_limit_ms)
        return fail(policy, DISCHARGE_CONTROL_FAULT_TIME);
    if (policy->capacity_limit_mah && policy->moved_mah >= policy->capacity_limit_mah)
        return fail(policy, DISCHARGE_CONTROL_FAULT_CAPACITY);
    const uint16_t live_ceiling = policy->live_target_ma &&
        policy->live_target_ma < ceiling_ma ? policy->live_target_ma : ceiling_ma;
    const uint16_t regulated_mv = discharge_control_feedback_mv(feedback);
    /* End Na-ion discharge as soon as the weakest cell reaches cutoff. */
    if (policy->chemistry == DISCHARGE_CONTROL_NAION && !policy->storage &&
        regulated_mv <= policy->target_cell_mv)
        return DISCHARGE_CONTROL_DONE;
    /* For OUT-only taper, add the per-cell margin before multiplying by cell
     * count. Enter taper 10 mV per cell below that threshold. */
    const uint8_t cells = feedback->cells > 1u ? feedback->cells : 1u;
    const uint16_t taper_mv = policy->cell_feedback ? policy->target_cell_mv :
        (policy->target_cell_mv + (cells > 1u ? 10u : 5u)) * cells;
    const uint16_t enter_taper_mv = policy->cell_feedback ? taper_mv :
                                                         taper_mv - 10u * cells;
    if (!policy->finishing && !policy->measuring_ir) {
        if (regulated_mv < enter_taper_mv) {
            if (++policy->near_target_checks >= 6u) {
                policy->finishing = true;
                policy->finish_checks = 0u;
            }
        } else policy->near_target_checks = 0u;
    }
    if (policy->finishing) {
        if (regulated_mv < taper_mv && policy->requested_ma > 50u)
            policy->requested_ma -= 20u;
        else if (regulated_mv > taper_mv && policy->requested_ma < live_ceiling)
            policy->requested_ma = policy->requested_ma + 10u < live_ceiling ?
                                   policy->requested_ma + 10u : live_ceiling;
        const uint16_t finish_mv = policy->cell_feedback && cells > 1u ?
            feedback->other_cell_mv : regulated_mv;
        const uint16_t finish_ceiling_mv = policy->storage ?
            policy->target_cell_mv + 10u : taper_mv;
        const bool storage_low = policy->storage &&
            regulated_mv + 10u < policy->target_cell_mv;
        if ((finish_mv <= finish_ceiling_mv || storage_low) &&
            feedback->current_ma < 200u &&
            (feedback->cells <= 1u || elapsed >= 5000u)) {
            if (!policy->cell_feedback &&
                (uint32_t)regulated_mv * 4u <= (uint32_t)taper_mv * 3u)
                return fail(policy, DISCHARGE_CONTROL_FAULT_CONNECTION_BREAK);
            if (++policy->finish_checks > 100u)
                return storage_low ? fail(policy, DISCHARGE_CONTROL_FAULT_STORAGE_SPREAD) :
                                     DISCHARGE_CONTROL_DONE;
        } else if (policy->finish_checks)
            --policy->finish_checks;
    }
    if (feedback->current_is_charge && feedback->current_ma > 20u) {
        policy->wrong_direction_ms += interval;
        if (policy->wrong_direction_ms >= 100u)
            return fail(policy, DISCHARGE_CONTROL_FAULT_WRONG_DIRECTION);
        policy->last_sample_ms = sampled_ms;
        *next_control = 0u; /* Keep the zero compares; do not drive against it. */
        return DISCHARGE_CONTROL_CONTINUE;
    } else {
        policy->wrong_direction_ms = 0u;
    }
    if (feedback->current_is_discharge && feedback->current_ma >= 60u)
        policy->current_seen = true;
    if (!policy->measuring_ir && elapsed >= 750u && !policy->current_seen)
        return fail(policy, DISCHARGE_CONTROL_FAULT_NO_CURRENT);
    if (feedback->current_is_discharge &&
        (uint32_t)feedback->current_ma + 20u >= policy->requested_ma &&
        (uint32_t)feedback->current_ma <=
        (uint32_t)policy->requested_ma + 40u) {
        if (UINT32_MAX - policy->good_ms < interval)
            policy->good_ms = UINT32_MAX;
        else
            policy->good_ms += interval;
    }
    if (policy->live_target_ma &&
        (!policy->finishing || policy->requested_ma > live_ceiling))
        policy->requested_ma = run_discharge_current_step(
            policy->requested_ma, live_ceiling, discharge_ma);
    const unsigned step_down_margin_ma = policy->measuring_ir ?
        DISCHARGE_CONTROL_OVERCURRENT_MARGIN_MA : 20u;
    if (policy->live_target_ma && policy->live_target_ma < policy->target_ma &&
        policy->control > discharge_control_control_limit(policy->live_target_ma)) {
        --policy->control;
    } else if ((uint32_t)discharge_ma + 10u < policy->requested_ma) {
        if (policy->control >=
            discharge_control_control_limit(policy->target_ma))
            return fail(policy, DISCHARGE_CONTROL_FAULT_SATURATED);
        ++policy->control;
    } else if (discharge_ma >
               (uint32_t)policy->requested_ma + step_down_margin_ma &&
               policy->control > 30u) {
        --policy->control;
    }
    /* Start at 100 mA, then apply the lower of the user's current request
     * and the power budget after one valid frame. The compare changes by at
     * most one count per frame. */
    if (policy->startup_request_pending) {
        policy->requested_ma = ceiling_ma;
        policy->startup_request_pending = false;
    }
    policy->last_sample_ms = sampled_ms;
    *next_control = policy->control;
    return DISCHARGE_CONTROL_CONTINUE;
}
