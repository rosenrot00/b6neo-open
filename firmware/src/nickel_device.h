#ifndef NICKEL_DEVICE_H
#define NICKEL_DEVICE_H

#include "discharge_controller.h"
#include "nickel_lead_logic.h"
#include "source_status.h"

ProgramRunResult nickel_run(bool hardware_time, bool *watchdog_started,
    FanThermal *thermal, const NickelLeadConfig *config,
    uint8_t input_source, uint16_t min_input_mv, uint16_t max_input_power_w,
    const SourceStatusPdPort *pd_port, ProgramRunUiStep ui_step,
    void *ui_context, ProgramRunReport *report);

#endif
