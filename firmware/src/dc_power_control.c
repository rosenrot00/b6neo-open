#include "dc_power_control.h"

bool dc_power_settings_valid(DcPowerSettings settings)
{
    return settings.voltage_mv >= DC_POWER_MIN_MV &&
           settings.voltage_mv <= DC_POWER_MAX_MV &&
           settings.voltage_mv % DC_POWER_STEP == 0u &&
           settings.current_ma >= DC_POWER_MIN_MA &&
           settings.current_ma <= DC_POWER_MAX_MA &&
           settings.current_ma % DC_POWER_STEP == 0u;
}

bool dc_power_budget_allows(DcPowerSettings settings, uint32_t available_mw)
{
    return dc_power_settings_valid(settings) && available_mw <= 200000u &&
        (uint32_t)settings.voltage_mv * (settings.current_ma + 100u) <= available_mw * 1000u;
}

uint16_t dc_power_trip_current(uint16_t limit_ma)
{
    /* Allow the current loop to recover from a small overshoot while
     * stopping fast if the actual load is well beyond its setpoint. */
    return (uint16_t)(limit_ma + limit_ma / 4u);
}

static int bounded_correction(int error, int deadband, int divisor)
{
    if (error >= -deadband && error <= deadband) return 0;
    int correction = error / divisor;
    if (!correction) return error > 0 ? 1 : -1;
    if (correction > (int)DC_POWER_MAX_CONTROL_STEP) return DC_POWER_MAX_CONTROL_STEP;
    if (correction < -(int)DC_POWER_MAX_CONTROL_STEP) return -(int)DC_POWER_MAX_CONTROL_STEP;
    return correction;
}

DcPowerDrive dc_power_drive_step(DcPowerDrive drive, DcPwmProfile profile,
    DcPowerSettings settings, uint16_t output_mv, uint16_t output_ma)
{
    /* Both converter regions increase output as the control value rises.
     * Let whichever limit requires less drive control the power stage. */
    const int voltage_step = bounded_correction((int)settings.voltage_mv - output_mv, 20, 55);
    const int current_step = bounded_correction((int)settings.current_ma - output_ma, 20, 50);
    const int next = drive.control + (voltage_step < current_step ? voltage_step : current_step);
    const uint16_t minimum = drive.mode == DC_PWM_FORWARD ? DC_POWER_MIN_CONTROL : 0u;
    if (next > profile.max_control)
        return drive.mode == DC_PWM_FORWARD && drive.control == profile.max_control
            ? (DcPowerDrive){DC_PWM_REVERSE, 0u}
            : (DcPowerDrive){drive.mode, profile.max_control};
    if (next < minimum)
        return drive.mode == DC_PWM_REVERSE && drive.control == 0u
            ? (DcPowerDrive){DC_PWM_FORWARD, profile.max_control}
            : (DcPowerDrive){drive.mode, minimum};
    drive.control = (uint16_t)next;
    return drive;
}
