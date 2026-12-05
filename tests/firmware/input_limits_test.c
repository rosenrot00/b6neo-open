#include "input_limits.h"

#include <assert.h>
#include <stdint.h>

int main(void)
{
    uint8_t frame[INPUT_PD_STATUS_BYTES] = {0};
    InputLimits limits;
    frame[16] = 1u;
    frame[17] = 1u;
    frame[19] = 200u; /* 20.0 V PD contract. */
    frame[20] = 100u; /* 5.0 A advertised maximum. */
    assert(input_limits_pd_parse(frame, sizeof(frame), &limits));
    assert(limits.source == INPUT_LIMITS_USB_PD && limits.contract_valid);
    assert(limits.max_voltage_mv == 20000u);
    assert(limits.max_current_ma == 5000u);
    assert(limits.negotiated_power_mw == 100000u);
    assert(limits.available_power_mw == 80000u);
    assert(!limits.configured_max_power_w);

    frame[16] = 0u;
    assert(!input_limits_pd_parse(frame, sizeof(frame), &limits));
    assert(!limits.contract_valid && limits.available_power_mw == 0u);
    frame[16] = 1u;
    assert(!input_limits_pd_parse(frame, sizeof(frame) - 1u, &limits));
    frame[20] = 0u;
    assert(!input_limits_pd_parse(frame, sizeof(frame), &limits));
    frame[20] = 100u;
    frame[19] = 40u; /* Invalid negotiated voltage. */
    assert(!input_limits_pd_parse(frame, sizeof(frame), &limits));
    frame[19] = 200u;
    frame[20] = 120u; /* Reject a 6 A contract. */
    assert(!input_limits_pd_parse(frame, sizeof(frame), &limits));

    frame[19] = 50u;
    frame[20] = 10u;
    assert(input_limits_pd_parse(frame, sizeof(frame), &limits));
    assert(limits.max_voltage_mv == 5000u && limits.max_current_ma == 500u);
    frame[17] = 0u;
    assert(!input_limits_pd_parse(frame, sizeof(frame), &limits));

    InputVoltageGuard guard;
    assert(!input_guard_start(&guard, 5000u, INPUT_GUARD_MIN_MV, 0u));
    assert(guard.fault == INPUT_GUARD_LOW);
    assert(!input_guard_start(&guard, 28001u, INPUT_GUARD_MIN_MV, 0u));
    assert(guard.fault == INPUT_GUARD_HIGH);
    assert(input_guard_start(&guard, 14000u, 12000u, 0u));
    assert(input_guard_sample(&guard, 12000u, 50u));
    assert(!input_guard_sample(&guard, 11999u, 60u) && guard.fault == INPUT_GUARD_LOW);
    assert(!input_guard_sample(&guard, 31000u, 70u) && guard.fault == INPUT_GUARD_HIGH);
    assert(!input_guard_sample(&guard, 12700u, 20000u) && guard.fault == INPUT_GUARD_CHANGED);
    assert(input_guard_start(&guard, 11000u, INPUT_GUARD_MIN_MV, 0u));
    guard.minimum_running_mv = INPUT_PD_MIN_INPUT_MV;
    assert(input_guard_allowed(&guard, 7500u));
    assert(!input_guard_allowed(&guard, 7499u));

    assert(input_limits_dc_calculate(200u, true, 20000u, &limits));
    assert(limits.source == INPUT_LIMITS_DC_SETTING);
    assert(!limits.contract_valid && limits.max_current_ma == 0u);
    assert(limits.configured_max_power_w == 200u);
    assert(limits.available_power_mw == 200000u); /* Ceiling wins. */
    assert(input_limits_dc_calculate(200u, true, 10000u, &limits));
    assert(limits.available_power_mw == 115640u); /* (12*10V-2W)*0.98 */
    assert(input_limits_dc_calculate(100u, true, 10000u, &limits));
    assert(limits.available_power_mw == 100000u);
    assert(input_limits_dc_calculate(200u, true, 15500u, &limits));
    assert(limits.available_power_mw == 180320u);
    assert(input_limits_dc_calculate(200u, true, 14750u, &limits));
    assert(limits.available_power_mw == 171500u);
    assert(input_limits_dc_calculate(100u, true, 15500u, &limits));
    assert(limits.available_power_mw == 100000u);
    assert(!input_limits_dc_calculate(200u, false, 20000u, &limits));
    assert(limits.source == INPUT_LIMITS_UNKNOWN);
    assert(!input_limits_dc_calculate(250u, true, 20000u, &limits));
    return 0;
}
