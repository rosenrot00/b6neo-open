#include "input_limits.h"

#include <stdint.h>

static void clear_limits(InputLimits *limits)
{
    limits->source = INPUT_LIMITS_UNKNOWN;
    limits->contract_valid = false;
    limits->max_voltage_mv = 0u;
    limits->max_current_ma = 0u;
    limits->negotiated_power_mw = 0u;
    limits->available_power_mw = 0u;
    limits->configured_max_power_w = 0u;
}

bool input_limits_pd_parse(const uint8_t *status, size_t length,
                           InputLimits *limits)
{
    if (!limits) return false;
    clear_limits(limits);
    if (!status || length < INPUT_PD_STATUS_BYTES ||
        (status[16] & 1u) == 0u || (status[17] & 1u) == 0u)
        return false;

    /* PD status bytes 19 and 20 encode voltage in 100 mV units and current
     * in 50 mA units. Decode both before selecting an input path. */
    uint32_t voltage_mv = (uint32_t)status[19] * 100u;
    uint32_t current_ma = (uint32_t)status[20] * 50u;
    if (voltage_mv <= 4900u || voltage_mv >= 22000u ||
        current_ma == 0u || current_ma >= 6000u)
        return false;

    uint32_t negotiated_mw = voltage_mv * current_ma / 1000u;
    uint32_t available_mw = negotiated_mw * 8u / 10u;
    if (available_mw > 100000u) available_mw = 100000u;
    limits->source = INPUT_LIMITS_USB_PD;
    limits->contract_valid = true;
    limits->max_voltage_mv = (uint16_t)voltage_mv;
    limits->max_current_ma = (uint16_t)current_ma;
    limits->negotiated_power_mw = negotiated_mw;
    limits->available_power_mw = available_mw;
    return true;
}

bool input_limits_dc_calculate(uint16_t configured_max_power_w,
                               bool input_voltage_valid,
                               uint16_t input_voltage_mv,
                               InputLimits *limits)
{
    if (!limits) return false;
    clear_limits(limits);
    /* The configured DC power ceiling spans 100–200 W. The caller validates
     * the input source and reading. */
    if (configured_max_power_w < 100u || configured_max_power_w > 200u ||
        !input_voltage_valid || input_voltage_mv < 10000u ||
        input_voltage_mv > 30000u)
        return false;
    /* Estimate available DC power as (12 A × VIN − 2 W) × 0.98, subject to
     * the configured ceiling. */
    uint32_t source_mw = 12u * (uint32_t)input_voltage_mv;
    if (source_mw <= 2000u) return false;
    source_mw = ((source_mw - 2000u) * 98u) / 100u;
    uint32_t setting_mw = (uint32_t)configured_max_power_w * 1000u;
    if (source_mw > setting_mw) source_mw = setting_mw;
    if (source_mw > 200000u) source_mw = 200000u;
    limits->source = INPUT_LIMITS_DC_SETTING;
    limits->configured_max_power_w = configured_max_power_w;
    limits->available_power_mw = source_mw;
    return true;
}

enum {
    INPUT_MAX_CHANGE_MV = 4000u,
    INPUT_REFERENCE_BAND_MV = 1000u,
    INPUT_REFERENCE_CHECK_MS = 20000u
};

uint16_t input_guard_minimum(uint8_t input_source, uint16_t configured_min_mv,
                            uint16_t input_mv)
{
    /* Battery mode uses the configured input cutoff. PSA100 takes the
     * measured input minus 2 V in its supported voltage range. */
    if (input_source == 1u) return configured_min_mv;
    if (input_source == 2u && input_mv >= 18000u && input_mv < 22000u)
        return input_mv - 2000u;
    return INPUT_GUARD_MIN_MV;
}

bool input_guard_start(InputVoltageGuard *input,
    uint16_t input_mv, uint16_t minimum_mv, uint32_t now_ms)
{
    *input = (InputVoltageGuard){0};
    if (input_mv > INPUT_GUARD_START_MAX_MV) {
        input->fault = INPUT_GUARD_HIGH;
        return false;
    }
    if (input_mv < INPUT_GUARD_MIN_MV || input_mv < minimum_mv) {
        input->fault = INPUT_GUARD_LOW;
        return false;
    }
    *input = (InputVoltageGuard){
        .checked_ms = now_ms, .reference_mv = input_mv, .previous_mv = input_mv,
        .minimum_running_mv = minimum_mv < INPUT_GUARD_MIN_MV ?
            INPUT_GUARD_MIN_MV : minimum_mv
    };
    return true;
}

bool input_guard_allowed(const InputVoltageGuard *input,
    uint16_t input_mv)
{
    /* Check absolute overvoltage, a rise from the last reading and a drop
     * from the latched reference separately. */
    return input && input->reference_mv != 0u &&
        input_mv >= input->minimum_running_mv &&
        input_mv <= INPUT_GUARD_RUN_MAX_MV &&
        (uint32_t)input_mv <= (uint32_t)input->previous_mv + INPUT_MAX_CHANGE_MV &&
        (uint32_t)input_mv + INPUT_MAX_CHANGE_MV >= input->reference_mv;
}

bool input_guard_sample(InputVoltageGuard *input,
    uint16_t input_mv, uint32_t now_ms)
{
    if (!input) return false;
    input->fault = INPUT_GUARD_OK;
    if (!input_guard_allowed(input, input_mv)) {
        input->fault = input_mv > INPUT_GUARD_RUN_MAX_MV ||
            (uint32_t)input_mv > (uint32_t)input->previous_mv + INPUT_MAX_CHANGE_MV ?
            INPUT_GUARD_HIGH : INPUT_GUARD_LOW;
        return false;
    }
    /* Compare against the input reference every 20 seconds. Refresh the
     * reference within 1 V and flag changes over 1 V inside the 4 V window. */
    if ((uint32_t)(now_ms - input->checked_ms) >= INPUT_REFERENCE_CHECK_MS) {
        int32_t change_mv = (int32_t)input_mv - input->reference_mv;
        if (change_mv < 0) change_mv = -change_mv;
        if (change_mv <= INPUT_REFERENCE_BAND_MV)
            input->reference_mv = input_mv;
        else if (change_mv <= INPUT_MAX_CHANGE_MV) {
            input->fault = INPUT_GUARD_CHANGED;
            return false;
        }
        input->checked_ms = now_ms;
    }
    input->previous_mv = input_mv;
    return true;
}
