#ifndef DC_POWER_DEVICE_H
#define DC_POWER_DEVICE_H

#include "discharge_controller.h"
#include "source_status.h"

ProgramRunResult run_dc_power(bool hardware_time, bool *watchdog_started,
    FanThermal *thermal, DcPowerSettings settings, uint8_t input_source,
    uint16_t min_input_mv, uint16_t max_input_power_w, const SourceStatusPdPort *pd_port,
    ProgramRunUiStep ui_step, void *ui_context, ProgramRunReport *report);

#endif
