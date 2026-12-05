#include "dc_power_control.h"

#include <assert.h>

static uint16_t converter_voltage(DcPwmProfile pwm, DcPowerDrive drive, uint16_t input_mv)
{
    if (drive.mode == DC_PWM_FORWARD)
        return (uint16_t)((uint32_t)input_mv * drive.control / pwm.period);
    return (uint16_t)((uint32_t)input_mv * pwm.max_control / (pwm.period - drive.control));
}

static uint16_t settle(DcPowerSettings settings, unsigned load_ohms, uint16_t input_mv)
{
    DcPwmProfile pwm;
    assert(dc_pwm_profile(0u, &pwm));
    DcPowerDrive drive = {DC_PWM_FORWARD, DC_POWER_MIN_CONTROL};
    for (unsigned step = 0u; step < 1500u; ++step) {
        uint16_t output_mv = converter_voltage(pwm, drive, input_mv);
        uint16_t output_ma = load_ohms ? output_mv / load_ohms : 0u;
        drive = dc_power_drive_step(drive, pwm, settings, output_mv, output_ma);
        assert(drive.control <= pwm.max_control);
    }
    return converter_voltage(pwm, drive, input_mv);
}

int main(void)
{
    DcPowerSettings settings = {12000u, 1000u};
    assert(dc_power_settings_valid(settings));
    assert(!dc_power_settings_valid((DcPowerSettings){12001u, 1000u}));
    assert(!dc_power_budget_allows(settings, 13199u));
    assert(dc_power_budget_allows(settings, 13200u));
    assert(!dc_power_budget_allows((DcPowerSettings){27000u, 10000u}, 200000u));
    assert(dc_power_trip_current(1000u) == 1250u);

    uint16_t mv = settle(settings, 0u, 15500u);
    assert(mv >= 11980u && mv <= 12020u);
    mv = settle(settings, 3u, 15500u);
    assert(mv >= 2940u && mv <= 3062u);
    mv = settle((DcPowerSettings){24000u, 1000u}, 0u, 15500u);
    assert(mv >= 23980u && mv <= 24020u);

    DcPwmProfile pwm;
    assert(dc_pwm_profile(0u, &pwm));
    DcPowerDrive drive = {DC_PWM_REVERSE, 0u};
    drive = dc_power_drive_step(drive, pwm, settings, 15000u, 1500u);
    assert(drive.mode == DC_PWM_FORWARD && drive.control == pwm.max_control);
    return 0;
}
