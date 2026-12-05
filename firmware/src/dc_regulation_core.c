#include "dc_regulation_core.h"

#include <stdint.h>

static bool profile_valid(DcPwmProfile profile)
{
    return (profile.period == 1439u && profile.max_control == 1409u) ||
           (profile.period == 7199u && profile.max_control == 7169u) ||
           (profile.period == 359u && profile.max_control == 329u);
}

bool dc_pwm_profile(unsigned index, DcPwmProfile *profile)
{
    if (!profile) return false;
    if (index == 0u) {
        profile->period = 1439u;
        profile->max_control = 1409u;
    } else if (index == 1u) {
        profile->period = 7199u;
        profile->max_control = 7169u;
    } else if (index == 2u) {
        profile->period = 359u;
        profile->max_control = 329u;
    } else return false;
    return true;
}

bool dc_start_request_mv(bool pd_source_latched,
                         bool output_voltage_valid,
                         uint16_t measured_output_mv,
                         uint16_t target_voltage_mv,
                         uint16_t *request_mv)
{
    if (!request_mv || target_voltage_mv < 5000u ||
        target_voltage_mv > 27000u ||
        (pd_source_latched &&
         (!output_voltage_valid || measured_output_mv > 34000u)))
        return false;
    *request_mv = pd_source_latched
        ? (measured_output_mv <= 5000u
            ? 5000u : (uint16_t)(measured_output_mv + 1000u))
        : (uint16_t)(target_voltage_mv / 2u);
    return true;
}

bool dc_reserve_step(DcReserveState *state, bool temperature_valid,
                     uint16_t temperature_deci_c,
                     uint32_t available_power_mw)
{
    if (!state || !temperature_valid || temperature_deci_c > 1100u ||
        available_power_mw < 5000u || available_power_mw > 200000u ||
        state->reserved_power_mw > available_power_mw)
        return false;
    /* Above 80 °C, increase the power reserve by 3 W if there is at least 5
     * W of margin. Below 78 °C, reduce it by 3 W down to zero. */
    if (temperature_deci_c > 800u) {
        if (state->reserved_power_mw + 5000u < available_power_mw)
            state->reserved_power_mw += 3000u;
    } else if (temperature_deci_c < 780u) {
        if (state->reserved_power_mw <= 3000u)
            state->reserved_power_mw = 0u;
        else
            state->reserved_power_mw -= 3000u;
    }
    return true;
}

DcPwmPlan dc_pwm_map(DcPwmProfile profile, DcPwmMode mode,
                     uint16_t control)
{
    DcPwmPlan plan = {0};
    if (!profile_valid(profile)) return plan;
    if (mode == DC_PWM_FORWARD) {
        if (control > profile.max_control)
            control = profile.max_control;
        plan.compare_0 = profile.max_control;
        plan.compare_1 = control;
    } else if (mode == DC_PWM_REVERSE) {
        if (control > profile.max_control)
            control = profile.max_control;
        plan.compare_0 = (uint16_t)(profile.period - control);
        plan.compare_1 = profile.max_control;
    } else if (mode == DC_PWM_ZERO_CHANNEL &&
               control <= profile.period) {
        plan.compare_0 = control;
        plan.compare_1 = 0u;
    } else return plan;
    plan.valid = true;
    plan.hardware_enable = false;
    return plan;
}

bool dc_inner_seed(DcInnerState *state, DcPwmProfile profile,
                   DcPwmMode mode, DcInnerLoop loop, uint16_t control)
{
    if (!state || !profile_valid(profile) ||
        (mode != DC_PWM_FORWARD && mode != DC_PWM_REVERSE) ||
        (loop != DC_INNER_CURRENT && loop != DC_INNER_VOLTAGE) ||
        control > profile.max_control) return false;
    state->profile = profile;
    state->mode = mode;
    state->loop = loop;
    state->control = control;
    state->high_count = 0u;
    state->zero_count = 0u;
    state->loop_count = 0u;
    state->previous_error = 0;
    state->older_error = 0;
    return true;
}

/* An arithmetic right shift rounds negative values down. */
static int32_t arithmetic_shift_10(int32_t value)
{
    if (value >= 0) return value / 1024;
    return -((-value + 1023) / 1024);
}

static int32_t correction(DcInnerState *state, uint16_t target,
                          uint16_t measured)
{
    if (state->loop == DC_INNER_CURRENT)
        return target <= measured ? 1 : -1;
    int32_t error = (int32_t)target - (int32_t)measured;
    int32_t scaled = 30 * (error - state->previous_error) +
                     15 * error +
                     10 * (error - 2 * state->previous_error +
                           state->older_error);
    int32_t delta = arithmetic_shift_10(scaled);
    if (delta < -5) delta = -5;
    if (delta > 5) delta = 5;
    state->older_error = state->previous_error;
    state->previous_error = error;
    return delta;
}

static void apply_correction(DcInnerState *state, uint16_t target,
                             uint16_t measured)
{
    int32_t next = (int32_t)state->control +
                   correction(state, target, measured);
    /* Keep the derived compare within the PWM range. */
    if (next < 0) next = 30;
    if (next > 32767) next = state->profile.max_control;
    state->control = (uint16_t)next;
    if (state->control > state->profile.max_control) {
        state->control = state->profile.max_control;
        state->zero_count = 0u;
        if (state->high_count < 2u) ++state->high_count;
        if (state->high_count > 1u && state->mode == DC_PWM_FORWARD) {
            state->mode = DC_PWM_REVERSE;
            state->control = 0u;
        }
    } else if (state->mode == DC_PWM_REVERSE) {
        if (state->control == 0u) {
            state->high_count = 0u;
            if (state->zero_count < 2u) ++state->zero_count;
            if (state->zero_count > 1u) {
                state->mode = DC_PWM_FORWARD;
                state->control = state->profile.max_control;
            }
        } else state->zero_count = 0u;
    } else if (state->control == 30u) {
        state->high_count = 0u;
        state->zero_count = 0u;
    }
}

static DcInnerPlan empty_plan(DcInnerFault fault)
{
    DcInnerPlan plan;
    plan.valid = false;
    plan.correction_valid = false;
    plan.fault = fault;
    plan.hardware_enable = false;
    plan.loop = DC_INNER_CURRENT;
    plan.control_target = 0u;
    plan.measured = 0u;
    plan.pwm.valid = false;
    plan.pwm.hardware_enable = false;
    plan.pwm.compare_0 = 0u;
    plan.pwm.compare_1 = 0u;
    return plan;
}

DcInnerPlan dc_inner_step(DcInnerState *state,
                          const DcInnerFeedback *feedback)
{
    if (!state || !profile_valid(state->profile) ||
        (state->mode != DC_PWM_FORWARD && state->mode != DC_PWM_REVERSE) ||
        (state->loop != DC_INNER_CURRENT && state->loop != DC_INNER_VOLTAGE) ||
        state->control > state->profile.max_control)
        return empty_plan(DC_INNER_BAD_STATE);
    if (!feedback || feedback->target_mv < 5000u ||
        feedback->target_mv > 27000u || feedback->target_ma < 1000u ||
        feedback->target_ma > 10000u || feedback->measured_mv > 34000u ||
        feedback->measured_ma > 13000u ||
        feedback->available_power_mw > 200000u)
        return empty_plan(DC_INNER_BAD_INPUT);
    if (feedback->available_power_mw <= feedback->reserved_power_mw)
        return empty_plan(DC_INNER_SOURCE_LIMIT);

    uint32_t budget_mw = feedback->available_power_mw -
                         feedback->reserved_power_mw;
    DcInnerPlan plan = empty_plan(DC_INNER_NO_FAULT);
    plan.valid = true;
    if (state->loop == DC_INNER_CURRENT) {
        bool change_loop = false;
        if ((uint32_t)feedback->measured_mv <=
            (uint32_t)feedback->target_mv + 100u) {
            state->loop_count = 0u;
            if ((uint32_t)feedback->measured_mv + 200u <
                feedback->target_mv &&
                (uint32_t)feedback->measured_ma + 100u >
                feedback->target_ma &&
                feedback->measured_ma <
                (uint32_t)feedback->target_ma + 100u)
                change_loop = true;
        } else {
            if (state->loop_count < 7u) ++state->loop_count;
            if (state->loop_count > 6u) change_loop = true;
        }
        if (change_loop) {
            state->loop = DC_INNER_VOLTAGE;
            state->loop_count = 0u;
            plan.loop = state->loop;
            return plan; /* Skip one correction while switching converter modes. */
        }
    } else {
        if ((uint32_t)feedback->measured_ma <=
            (uint32_t)feedback->target_ma + 50u)
            state->loop_count = 0u;
        else {
            if (state->loop_count < 3u) ++state->loop_count;
            if (state->loop_count > 2u) {
                state->loop = DC_INNER_CURRENT;
                state->loop_count = 0u;
            }
        }
    }

    uint32_t target;
    uint16_t measured;
    if (state->loop == DC_INNER_CURRENT) {
        target = budget_mw * 1000u / feedback->target_mv;
        if (target > feedback->target_ma) target = feedback->target_ma;
        measured = feedback->measured_ma;
        if (target < 1000u) return empty_plan(DC_INNER_SOURCE_LIMIT);
    } else {
        target = feedback->target_mv;
        if (feedback->measured_ma > 500u) {
            uint32_t by_power = budget_mw * 1000u /
                                feedback->measured_ma;
            if (target > by_power) target = by_power;
        }
        measured = feedback->measured_mv;
        if (target < 5000u) return empty_plan(DC_INNER_SOURCE_LIMIT);
    }
    plan.loop = state->loop;
    plan.control_target = (uint16_t)target;
    plan.measured = measured;
    apply_correction(state, plan.control_target, plan.measured);
    plan.pwm = dc_pwm_map(state->profile, state->mode, state->control);
    plan.correction_valid = plan.pwm.valid;
    return plan;
}
