#ifndef PROGRAM_SCREEN_H
#define PROGRAM_SCREEN_H

#include <stdbool.h>
#include <stdint.h>
#include "usb_hid_hw.h"
#include "../ui/renderer.h"
#include "input_measure.h"
#include "battery_measure.h"
#include "output_current.h"
#include "ir_measure.h"
#include "run_current.h"
#include "error_messages.h"

typedef enum {
    PROGRAM_SCREEN_SETUP, PROGRAM_SCREEN_ACTIVITY, PROGRAM_SCREEN_CELLS,
    PROGRAM_SCREEN_LIMITS
} ProgramScreenPage;
enum {
    PROGRAM_EXTRA_FIELD_DISCHARGE_CURRENT = PROGRAM_FIELD_COUNT,
    PROGRAM_EXTRA_FIELD_DISCHARGE_TARGET,
    PROGRAM_EXTRA_FIELD_LIMITS,
    PROGRAM_EXTRA_FIELD_BACK,
    PROGRAM_EXTRA_FIELD_CYCLE_COUNT,
    PROGRAM_EXTRA_FIELD_CYCLE_REST,
    PROGRAM_EXTRA_FIELD_DC_VOLTAGE,
    PROGRAM_EXTRA_FIELD_DC_CURRENT
};
typedef enum {
    PROGRAM_ACTION_NONE,
    PROGRAM_ACTION_START,
    PROGRAM_ACTION_STOP,
    PROGRAM_ACTION_SETTINGS,
    PROGRAM_ACTION_MEASURE_IR
} ProgramActionRequest;

/* Only the controller may acknowledge a program state. A key press merely
 * queues START or STOP; it never marks the hardware as running. */
typedef enum {
    PROGRAM_STATUS_IDLE,
    PROGRAM_STATUS_STARTING,
    PROGRAM_STATUS_CHARGING,
    PROGRAM_STATUS_DISCHARGING,
    PROGRAM_STATUS_STOPPING,
    PROGRAM_STATUS_REST,
    PROGRAM_STATUS_DONE,
    PROGRAM_STATUS_STOPPED,
    PROGRAM_STATUS_REJECTED,
    PROGRAM_STATUS_FAULT,
    PROGRAM_STATUS_DC_ON,
    PROGRAM_STATUS_BALANCING
} ProgramStatus;
typedef enum {
    PROGRAM_CONNECTION_OK,
    PROGRAM_CONNECTION_OUT_MISSING,
    PROGRAM_CONNECTION_BALANCER_MISSING,
    PROGRAM_CONNECTION_TAP_COUNT,
    PROGRAM_CONNECTION_TAP_VOLTAGE
} ProgramConnectionIssue;
typedef enum {
    RESISTANCE_RESULT_NONE,
    RESISTANCE_RESULT_DONE,
    RESISTANCE_RESULT_FAILED,
    RESISTANCE_RESULT_ABORTED
} ResistanceMeasurementOutcome;

/* Read-only USB-PD telemetry. These values never authorize an output. */
typedef enum {
    PD_TELEMETRY_UNTESTED,
    PD_TELEMETRY_CONTRACT,
    PD_TELEMETRY_NO_CONTRACT,
    PD_TELEMETRY_IO_ERROR,
    PD_TELEMETRY_SLOW_READ,
    PD_TELEMETRY_HELD
} PdTelemetryState;

typedef struct {
    PdTelemetryState state;
    uint16_t contract_mv;
    uint16_t contract_ma;
    uint16_t available_power_w;
} PdTelemetry;

/* UI preferences for one chemistry. They do not grant permission to run a
 * charger output; the independent controller must validate them again. */
typedef struct {
    uint8_t cells;
    uint8_t mode; /* ProgramMode value, validated for the chemistry on restore. */
    uint16_t charge_current_ma;
    uint16_t discharge_current_ma;
    int16_t charge_target_mv;
    int16_t storage_target_mv;
    int16_t discharge_target_mv;
} ProgramScreenProfile;

typedef struct {
    uint8_t selected_chemistry; /* BatteryChemistry value. */
    uint8_t cycle_count, cycle_rest_min; /* Shared by the nickel programs. */
    uint16_t dc_voltage_mv, dc_current_ma;
    ProgramScreenProfile chemistry[BATTERY_CHEM_COUNT];
} ProgramScreenProfiles;

typedef enum {
    PROFILE_NONE,
    PROFILE_SELECTED_CHEMISTRY,
    PROFILE_CELLS,
    PROFILE_MODE,
    PROFILE_CHARGE_CURRENT,
    PROFILE_DISCHARGE_CURRENT,
    PROFILE_CHARGE_TARGET,
    PROFILE_STORAGE_TARGET,
    PROFILE_DISCHARGE_TARGET,
    PROFILE_CYCLE_COUNT,
    PROFILE_CYCLE_REST,
    PROFILE_DC_VOLTAGE,
    PROFILE_DC_CURRENT
} ProfileField;

typedef struct {
    ProfileField field;
    BatteryChemistry chemistry;
    int32_t value;
} ProfileChange;

typedef struct {
    uint32_t id;
    uint16_t current_ma;
} CurrentSetpointRequest;

/* Display/key model; program state comes only from the external controller. */
typedef struct {
    ProgramScreenPage page;
    BatteryChemistry chemistry;
    ProgramMode mode;
    uint8_t cells, focus, digit_part, frame;
    int16_t target_mv;
    uint16_t current_ma;
    int32_t draft;
    bool editing, running;
    bool balance_meter_only;
    ProgramStatus program_status;
    uint8_t fault_code;
    bool fault_pending;
    ProgramConnectionIssue connection_issue;
    uint16_t connection_out_mv, connection_sum_mv;
    uint8_t connection_taps;
    uint8_t last_run_reason;
    uint16_t last_run_current_ma;
    uint32_t last_run_elapsed_ms;
    uint16_t last_run_input_mv;
    uint16_t last_run_pack_mv;
    uint16_t last_run_cell_mv;
    OutputCurrentDirection last_run_direction;
    uint8_t last_run_adc_value_detail;
    uint8_t last_run_adc_repeat_count;
    uint16_t last_run_adc_value_raw;
    uint16_t last_run_adc_value_pack_mv;
    uint16_t last_run_adc_value_cell_mv;
    uint16_t last_run_adc_current_raw_triplet[3];
    uint8_t last_run_ir_detail;
    ProgramActionRequest action_request;
    bool moved_mah_valid;
    uint32_t moved_mah;
    uint32_t elapsed_ms;
    bool last_transfer_discharge;
    InputSample input;
    uint16_t input_cutoff_mv;
    PdTelemetry pd;
    BatterySample battery;
    uint8_t bleed_mask;
    uint16_t average_bleed_ma;
    OutputCurrentSample output_current;
    /* Valid only for the presently connected pack and confirmed profile. */
    uint8_t ir_cell_valid_mask;
    uint16_t ir_cell_mohm[6];
    uint16_t ir_pack_reference_mv;
    uint16_t ir_pack_mohm; /* Pack measured at OUT without balance taps. */
    ResistanceMeasurementOutcome ir_outcome;
    uint32_t cells_header_started_ms;
    bool cells_header_alternating;
    bool cells_header_show_ir;
    bool ir_available;
    bool ir_request_pending;
    bool ir_connection_confirmed;
    bool ir_auto_issued;
    uint8_t ir_present_streak;
    uint8_t ir_absent_streak;
    bool ir_measuring;
    uint8_t ir_hold_percent;
    bool dc_power_selected;
    uint16_t dc_voltage_mv;
    uint16_t dc_current_ma;
    bool debug_enabled;
    uint8_t debug_raw_keys;
    uint32_t debug_loop_count;
    UsbHidStartTrace debug_usb_trace;
    int16_t targets[BATTERY_CHEM_COUNT][3];
    uint16_t currents[BATTERY_CHEM_COUNT][2];
    uint8_t profile_cells[BATTERY_CHEM_COUNT];
    uint8_t profile_modes[BATTERY_CHEM_COUNT];
    uint8_t cycle_count, cycle_rest_min;
    ProfileChange profile_change;
    CurrentSetpointRequest live_current_request;
    RunCurrent run_current;
    bool live_current_pending;
    bool live_current_queued;
    bool storage_error;
} ProgramScreen;


void program_screen_init(ProgramScreen *state);
void program_screen_key(ProgramScreen *state, Key key);
void program_screen_key_with_repeat(ProgramScreen *state, Key key, bool repeated);
void program_screen_long_enter(ProgramScreen *state);
/* Consume one key request. STOP must be applied to the power stage before
 * painting another frame; START requires independent preflight/qualification. */
ProgramActionRequest program_screen_take_action_request(ProgramScreen *state);
void program_screen_set_program_status(ProgramScreen *state, ProgramStatus status);
void program_screen_report_fault(ProgramScreen *state, ProgramStatus status, uint8_t code);
ChargerFault program_screen_check_connection(ProgramScreen *state, const BatterySample *sample,
                                   bool inspect_taps, bool require_taps);
void program_screen_set_moved_mah(ProgramScreen *state, bool valid, uint32_t moved_mah);
void program_screen_get_profiles(const ProgramScreen *state, ProgramScreenProfiles *profiles);
/* Rejects invalid chemistry-specific values and active/editor state. */
bool program_screen_apply_profiles(ProgramScreen *state, const ProgramScreenProfiles *profiles);
/* Returns only confirmed changed fields, never drafts or navigation. */
bool program_screen_take_profile_change(ProgramScreen *state, ProfileChange *change);
/* The displayed setpoint follows the controller acknowledgement.
 * The controller reports accepted edits for the idle-time profile save. */
bool program_screen_take_current_request(ProgramScreen *state, CurrentSetpointRequest *request);
void program_screen_set_run_current(ProgramScreen *state, const RunCurrent *current);
bool program_screen_ack_current_request(ProgramScreen *state, uint32_t id,
                                   bool accepted, uint16_t applied_ma);
/* Visible on the program screen until the next key event. */
void program_screen_set_storage_error(ProgramScreen *state, bool error);
void program_screen_tick(ProgramScreen *state);
void program_screen_set_input(ProgramScreen *state, const InputSample *sample);
void program_screen_set_pd_telemetry(ProgramScreen *state,
                                const PdTelemetry *telemetry);
uint8_t program_screen_cell_count(const ProgramScreen *screen);
void program_screen_set_battery(ProgramScreen *state, const BatterySample *sample);
bool program_screen_update_balance_meter(ProgramScreen *state, bool external_input_present);
/* Show completed cell values or a terminal failure/abort; NULL clears IR. */
void program_screen_set_ir_result(ProgramScreen *state, const IrOutput *result);
void program_screen_set_active_ir_pack(ProgramScreen *state, uint16_t pack_mohm,
                                  uint16_t reference_mv);
uint32_t program_screen_sum_cell_ir(const ProgramScreen *state);
void program_screen_update_cells_header(ProgramScreen *state, uint32_t now_ms);
bool program_screen_set_active_ir_cells(ProgramScreen *state, uint8_t mask,
                                   const uint16_t cells_mohm[6]);
bool program_screen_set_active_ir_result(ProgramScreen *state, uint16_t cell_mohm);
void program_screen_clear_ir_result(ProgramScreen *state);
/* The hardware supervisor may enable the request after pack-specific and
 * board qualification. Two complete samples confirm a new connection before
 * one automatic request is emitted. It is false at boot/disconnection. */
void program_screen_set_ir_available(ProgramScreen *state, bool available);
bool program_screen_can_measure_ir(const ProgramScreen *state);
bool program_screen_ir_ready(const ProgramScreen *state);
/* Consumes one automatic connection request; never drives hardware. */
bool program_screen_take_ir_request(ProgramScreen *state);
void program_screen_set_output_current(ProgramScreen *state,
                                  const OutputCurrentSample *sample);
void program_screen_select_dc_power(ProgramScreen *state, bool on, uint16_t voltage_mv,
                            uint16_t current_ma);
/* Optional diagnostic overlay; normal rendering stays unchanged until set. */
void program_screen_set_debug(ProgramScreen *state, uint8_t raw_keys,
                         uint32_t loop_count);
/* Format the Activity battery voltage for both full and partial redraws. */
bool program_screen_format_activity_voltage(const ProgramScreen *state,
                                       char *value, unsigned size);
void program_screen_render(const ProgramScreen *state, const UiCanvas *canvas);
bool program_screen_draw_ir_footer(const ProgramScreen *state, uint16_t *pixels,
                                   uint32_t capacity, LcdPixelStream stream);
/* Draw exactly one 160x8 strip. An active 10-ms supervisor can interleave
 * its sensor/regulator tick with display work instead of blocking for a
 * complete 160x128 repaint. The caller must still measure the strip cost. */
bool program_screen_draw_strip(const ProgramScreen *state, uint8_t y,
                          uint16_t *strip_pixels, uint32_t strip_capacity,
                          LcdPixelStream stream);
bool program_screen_draw(const ProgramScreen *state, uint16_t *strip_pixels,
                    uint32_t strip_capacity, LcdPixelStream stream);

#endif
