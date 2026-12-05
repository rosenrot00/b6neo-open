#ifndef DC_POWER_CONTROL_H
#define DC_POWER_CONTROL_H

#include "dc_regulation_core.h"

enum {
    DC_POWER_MIN_MV = 5000u,
    DC_POWER_MAX_MV = 27000u,
    DC_POWER_MIN_MA = 1000u,
    DC_POWER_MAX_MA = 10000u,
    DC_POWER_STEP = 100u,
    DC_POWER_MIN_CONTROL = 30u,
    DC_POWER_MAX_CONTROL_STEP = 5u,
    DC_POWER_OVERVOLTAGE_MARGIN_MV = 1000u,
    DC_POWER_MAX_REVERSE_MA = 60u
};

typedef struct {
    uint16_t voltage_mv, current_ma;
} DcPowerSettings;

typedef struct {
    DcPwmMode mode;
    uint16_t control;
} DcPowerDrive;

bool dc_power_settings_valid(DcPowerSettings settings);
bool dc_power_budget_allows(DcPowerSettings settings, uint32_t available_mw);
uint16_t dc_power_trip_current(uint16_t limit_ma);
DcPowerDrive dc_power_drive_step(DcPowerDrive drive, DcPwmProfile profile,
    DcPowerSettings settings, uint16_t output_mv, uint16_t output_ma);

#endif
