#ifndef BALANCE_ONLY_H
#define BALANCE_ONLY_H

#include "discharge_controller.h"

ProgramRunResult run_balance_only(bool hardware_time, bool *watchdog_started,
    FanThermal *thermal, LithiumChemistry chemistry,
    InputSample supply, uint8_t input_source,
    uint16_t min_input_mv, uint32_t time_limit_ms,
    const ProgramRunUi *ui, ProgramRunReport *report);

#endif
