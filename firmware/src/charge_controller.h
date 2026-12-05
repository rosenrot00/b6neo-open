#ifndef CHARGE_CONTROL_DEVICE_H
#define CHARGE_CONTROL_DEVICE_H

#include "discharge_controller.h"
#include "source_status.h"

/* Lithium charge path for a bidirectional emulator with independent
 * current limits, cutoff and a monitored series shunt. */
ProgramRunResult run_charge_program(bool hardware_time,
    bool *watchdog_started, FanThermal *thermal,
    uint8_t cells, uint16_t target_cell_mv, uint16_t target_current_ma,
    LithiumChemistry chemistry, LithiumMode mode, bool holding_voltage,
    uint8_t input_source, uint16_t min_input_mv,
    uint16_t max_input_power_w, ProgramRunLimits limits,
    const SourceStatusPdPort *pd_port,
    const ResistanceBaseline *idle_baseline,
    ProgramRunUiStep ui_step, void *ui_context,
    ProgramRunReport *report);

#endif
