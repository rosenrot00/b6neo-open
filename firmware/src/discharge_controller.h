#ifndef DISCHARGE_CONTROL_DEVICE_H
#define DISCHARGE_CONTROL_DEVICE_H

#include <stdbool.h>
#include <stdint.h>

#include "fan_thermal.h"
#include "error_messages.h"
#include "discharge_control.h"
#include "output_current.h"
#include "control_adc.h"
#include "input_measure.h"
#include "lithium_logic.h"
#include "power_stage.h"
#include "resistance_baseline.h"
#include "run_current.h"

typedef enum {
    PROGRAM_RUN_REJECTED,
    PROGRAM_RUN_DONE,
    PROGRAM_RUN_STOPPED,
    PROGRAM_RUN_FAULT
} ProgramRunResult;

typedef enum {
    RUN_REASON_NONE = 0,
    RUN_REASON_MODE = 1,
    RUN_REASON_CLOCK = 2,
    RUN_REASON_THERMAL = 3,
    RUN_REASON_TARGET = 4,
    RUN_REASON_KEY = 5,
    RUN_REASON_SAFE_STATE = 6,
    RUN_REASON_ADC_INIT = 7,
    RUN_REASON_CELL_MASK = 8,
    /* 9–13 are shared with DischargePreflightReason. */
    RUN_REASON_IDLE = 14,
    RUN_REASON_PWM_PROFILE = 15,
    RUN_REASON_WATCHDOG = 16,
    RUN_REASON_STAGE_QUALIFY = 17,
    RUN_REASON_STAGE_BEGIN = 18,
    RUN_REASON_RUNNING = 19,
    /* ADC status in the first/second frame is encoded as 20/30 + status. */
    RUN_REASON_OFF_FAULT = 40,
    RUN_REASON_STAGE_UPDATE = 71,
    RUN_REASON_TICK_LATE = 72,
    RUN_REASON_DISPLAY = 73,
    RUN_REASON_IR_CURRENT = 75,
    RUN_REASON_IR_READING = 76,
    RUN_REASON_IR_DWELL = 77,
    RUN_REASON_PD_CONTRACT = 78,
    RUN_REASON_BALANCER = 79,
    RUN_REASON_CAPACITY_LIMIT = 91,
    RUN_REASON_TIME_LIMIT = 92,
    RUN_REASON_STORAGE_SPREAD = DISCHARGE_CONTROL_FAULT_STORAGE_SPREAD,
    RUN_REASON_BALANCE_CONNECTION = 94,
    RUN_REASON_CHARGE_SPREAD = 95, /* Shared with ChargeControlFault. */
    RUN_REASON_SET_POWER = 98
} ProgramRunReason;

typedef struct {
    uint32_t time_ms;
    uint16_t capacity_mah;
} ProgramRunLimits;

typedef struct {
    ProgramRunReason reason;
    ChargerFault fault_code;
    InputSample input_supply;
    uint16_t input_mv;
    uint16_t pack_mv;
    uint16_t cell_mv;
    uint16_t current_ma;
    uint32_t elapsed_ms;
    uint32_t moved_mah;
    uint32_t charged_mah, discharged_mah;
    bool capacity_valid;
    uint8_t bleed_mask;
    uint16_t average_bleed_ma;
    uint8_t balance_pulse_mask, balance_pulse_ms, balance_cycle_ms;
    bool ir_valid;
    uint16_t ir_cell_mohm;
    uint8_t ir_cell_mask;
    uint16_t ir_cells_mohm[6];
    uint16_t ir_pack_reference_mv;
    uint8_t ir_detail;
    OutputCurrentDirection direction;
    OutputCurrentDirection requested_direction;
    bool nickel_rest;
    bool dc_output_enabled;
    RunCurrent run_current;
    uint16_t live_charge_ma, live_discharge_ma; /* Accepted user setpoints. */
    uint8_t adc_value_detail;
    uint8_t adc_repeat_count;
    uint16_t adc_value_raw;
    uint16_t adc_value_pack_mv;
    uint16_t adc_value_cell_mv;
    uint16_t adc_current_raw_triplet[3];
} ProgramRunReport;

typedef struct {
    void *context;
    /* Publish a valid ADC frame and stage update. A nonzero new_current_ma
     * requests an in-session setpoint. */
    bool (*update)(void *context, const ControlAdcFrame *frame, uint32_t now_ms,
                   const ProgramRunReport *report, uint16_t *new_current_ma);
    /* Advance input and display work between control updates. */
    bool (*poll)(void *context, uint8_t raw_keys, uint32_t now_ms);
} ProgramRunUi;

/* Leave the last two timer ticks for the controller. Returning false lets
 * the caller stop and disarm the output before reporting a display fault. */
static inline bool program_run_poll_ui(const ProgramRunUi *ui, uint8_t raw_keys,
                                       uint32_t now_ms, uint32_t remaining_ms)
{
    return remaining_ms < 3u || !ui || !ui->poll ||
           ui->poll(ui->context, raw_keys, now_ms);
}

bool program_enter_stop_requested(uint8_t pressed);

typedef enum {
    DISCHARGE_TRACE_PREFLIGHT,
    DISCHARGE_TRACE_IR_BASELINE,
    DISCHARGE_TRACE_IR_PULSE,
    DISCHARGE_TRACE_IR_RECOVERY,
    DISCHARGE_TRACE_RUNNING,
    DISCHARGE_TRACE_IR_PEAK,
    CHARGE_TRACE_PREFLIGHT = 0,
    CHARGE_TRACE_ZERO_COMPARE = 1,
    CHARGE_TRACE_FIRST_ACTIVE = 2,
    CHARGE_TRACE_RUNNING = 3,
    CHARGE_TRACE_ADC_FAULT = 4,
    CHARGE_TRACE_CURRENT_RANK = 5,
    CHARGE_TRACE_IR_BASELINE = 6,
    CHARGE_TRACE_IR_PULSE = 7,
    CHARGE_TRACE_IR_RECOVERY = 8,
    CHARGE_TRACE_HOLDING = 9,
    NICKEL_TRACE_CHARGE = 20,
    NICKEL_TRACE_DISCHARGE = 21,
    NICKEL_TRACE_REST = 22,
    NICKEL_TRACE_TRICKLE = 23,
    DC_TRACE_STARTING = 24,
    DC_TRACE_RUNNING = 25
} PowerTracePhase;

bool usb_program_stop_requested(void);
void usb_power_trace_reset(bool charge);
void usb_power_trace_record(PowerTracePhase phase,
    const ControlAdcFrame *frame, uint16_t control);

typedef enum {
    RESISTANCE_MANUAL,
    RESISTANCE_BEFORE_CHARGE,
    RESISTANCE_BEFORE_DISCHARGE
} ResistancePurpose;

void sample_idle_resistance_baseline(ResistanceBaseline *baseline,
    DischargeChemistry chemistry, uint8_t cells, uint8_t cell_mask);

ProgramRunResult measure_program_resistance(PowerStage *stage, DcPwmProfile profile,
    FanThermal *thermal, DischargeChemistry chemistry,
    uint16_t target_cell_mv, bool cell_feedback, ControlAdcFrame *frame,
    InputVoltageGuard *input, ResistancePurpose purpose,
    const ResistanceBaseline *idle_baseline, ProgramRunReport *report);

ProgramRunResult select_storage_direction(bool hardware_time, bool watchdog_started,
    DischargeChemistry chemistry, uint8_t cells, uint16_t target_mv,
    LithiumDirection *direction,
    ProgramRunReport *report);
bool confirm_storage_direction(const ControlAdcFrame *frame,
    uint16_t target_mv, LithiumDirection expected, ProgramRunResult *result,
    ProgramRunReport *report);

/* Run discharge with exclusive ownership of TIMER0 and the power stage.
 * Continuous mode accepts ENTER or USB STOP. The timed test also ends at
 * its fixed duration. The UI callback may write one bounded LCD region
 * between regulation frames. */
ProgramRunResult run_discharge_program(bool hardware_time,
    bool *watchdog_started, FanThermal *thermal,
    DischargeChemistry chemistry,
    uint8_t cells, uint16_t target_cell_mv, uint16_t target_current_ma, bool storage,
    bool resistance_only,
    uint8_t input_source, uint16_t min_input_mv, ProgramRunLimits limits,
    const ResistanceBaseline *idle_baseline,
    const ProgramRunUi *ui, ProgramRunReport *report);

#endif
