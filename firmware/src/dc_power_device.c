#include "dc_power_device.h"

#include "battery_measure.h"
#include "fan_driver.h"
#include "fwdgt.h"
#include "lcd_keys.h"
#include "monotonic.h"
#include "safe_io.h"

enum {
    DC_SAMPLE_INTERVAL_MS = 5u,
    DC_SAMPLE_DEADLINE_MS = 30u,
    PD_RECHECK_MS = 300u,
    PD_VOLTAGE_TOLERANCE_MV = 1500u
};

static PowerStageFeedback output_feedback(const ControlAdcFrame *frame)
{
    return (PowerStageFeedback){
        .input_valid = true, .output_valid = true, .current_valid = true,
        .reverse_current = frame->current_direction == OUTPUT_CURRENT_DISCHARGE,
        .input_mv = frame->input_mv, .output_mv = frame->pack_mv,
        .current_ma = frame->current_ma, .sampled_at_ms = frame->completed_at_ms
    };
}

static bool sample_output(ControlAdcFrame *frame, ProgramRunReport *report)
{
    if (control_adc_sample_dc_output(frame) != CONTROL_ADC_OK) {
        report->adc_value_detail = (uint8_t)frame->value_detail;
        report->adc_value_raw = frame->value_raw;
        report->fault_code = CHARGER_FAULT_MEASUREMENT;
        return false;
    }
    report->input_mv = frame->input_mv;
    report->pack_mv = frame->pack_mv;
    report->current_ma = frame->current_ma;
    report->direction = frame->current_direction;
    return true;
}

static bool dc_pd_contract(const SourceStatusPdPort *port, SourceStatus *source)
{
    return port && source_status_poll_pd(port, source) == SOURCE_STATUS_OK &&
        source_status_is_fresh(source, monotonic_ms()) &&
        source->kind == SOURCE_STATUS_PD_CONTRACT &&
        source->limits.max_voltage_mv >= 12000u && source->limits.max_voltage_mv <= 20000u &&
        source->limits.max_current_ma <= 5000u;
}

static bool supply_budget(const SourceStatus *pd, uint16_t input_mv, uint16_t max_power_w,
                     ProgramRunReport *report, uint32_t *available_mw)
{
    InputLimits limits;
    if (pd) {
        const unsigned contracted_mv = pd->limits.max_voltage_mv;
        if ((unsigned)input_mv + PD_VOLTAGE_TOLERANCE_MV < contracted_mv ||
            input_mv > contracted_mv + PD_VOLTAGE_TOLERANCE_MV) return false;
        limits = pd->limits;
        if (limits.available_power_mw > 80000u) limits.available_power_mw = 80000u;
    } else if (!input_limits_dc_calculate(max_power_w, true, input_mv, &limits)) return false;
    *available_mw = limits.available_power_mw;
    report->input_supply = (InputSample){
        .source = pd ? INPUT_SOURCE_USB_PD : INPUT_SOURCE_DC,
        .voltage_valid = true, .voltage_mv = input_mv,
        .limit_valid = pd != 0, .limit_current_ma = limits.max_current_ma,
        .limit_power_w = (uint16_t)(limits.available_power_mw / 1000u)
    };
    return true;
}

ProgramRunResult run_dc_power(bool hardware_time, bool *watchdog_started,
    FanThermal *thermal, DcPowerSettings settings, uint8_t input_source,
    uint16_t min_input_mv, uint16_t max_input_power_w, const SourceStatusPdPort *pd_port,
    const ProgramRunUi *ui, ProgramRunReport *report)
{
    PowerStage stage = {0};
    ProgramRunResult result = PROGRAM_RUN_REJECTED;
    if (!report) return result;
    *report = (ProgramRunReport){0};
    usb_power_trace_reset(true);
    power_stage_reset(&stage);
    if (!hardware_time || !watchdog_started || !thermal || !board_safe_check()) {
        report->fault_code = CHARGER_FAULT_NOT_READY;
        goto finish;
    }
    if (!dc_power_settings_valid(settings)) {
        report->fault_code = CHARGER_FAULT_SET_POWER;
        goto finish;
    }

    BatterySample battery = {0};
    if (!battery_measure_init() || !battery_read_start_pack(&battery) || !control_adc_init()) {
        report->fault_code = CHARGER_FAULT_MEASUREMENT;
        goto finish;
    }
    if (battery.reversed_polarity) {
        report->fault_code = CHARGER_FAULT_REVERSED_POLARITY;
        goto finish;
    }
    (void)battery_read_passive_cells6_with_floor(&battery, BATTERY_UPDATE_IDLE_CELL_MAX_MV);
    if (battery_passive_mux_faulted()) {
        report->fault_code = CHARGER_FAULT_MEASUREMENT;
        goto finish;
    }
    if (battery.cell_valid_mask || (battery.pack_valid &&
        battery.pack_mv >= BATTERY_UPDATE_IDLE_OUTPUT_MAX_MV)) {
        report->fault_code = CHARGER_FAULT_OUTPUT_LIVE;
        goto finish;
    }

    SourceStatus source;
    const bool use_pd = dc_pd_contract(pd_port, &source);
    if (!power_stage_enter_idle(&stage) || (use_pd && !board_idle_select_usb_pd())) {
        report->fault_code = CHARGER_FAULT_POWER_STAGE;
        goto finish;
    }
    if (use_pd) {
        const uint32_t switched_ms = monotonic_ms();
        while (monotonic_ms() - switched_ms < 10u) {
            if (program_enter_stop_requested(keys_raw_pressed()) || usb_program_stop_requested()) {
                result = PROGRAM_RUN_STOPPED;
                goto finish;
            }
        }
    }

    ControlAdcFrame frame;
    if (!sample_output(&frame, report)) goto finish;
    InputVoltageGuard input;
    if (!input_guard_start(&input, frame.input_mv,
            use_pd ? INPUT_GUARD_MIN_MV :
                     input_guard_minimum(input_source, min_input_mv, frame.input_mv),
            frame.completed_at_ms)) {
        report->fault_code = error_input_fault(input.fault);
        goto finish;
    }
    uint32_t available_mw;
    if (!supply_budget(use_pd ? &source : 0, frame.input_mv, max_input_power_w,
                       report, &available_mw) || !dc_power_budget_allows(settings, available_mw)) {
        report->fault_code = CHARGER_FAULT_SET_POWER;
        goto finish;
    }
    if (!fan_check_active(thermal, monotonic_ms(), frame.input_mv)) {
        report->fault_code = CHARGER_FAULT_TEMPERATURE;
        goto finish;
    }
    if (frame.pack_mv >= BATTERY_UPDATE_IDLE_OUTPUT_MAX_MV || frame.current_ma > 30u) {
        report->fault_code = CHARGER_FAULT_OUTPUT_LIVE;
        goto finish;
    }
    if (!*watchdog_started && !fwdgt_start()) {
        report->fault_code = CHARGER_FAULT_NOT_READY;
        goto finish;
    }
    *watchdog_started = true;
    fwdgt_feed();
    if (!sample_output(&frame, report)) goto finish;
    PowerStageFeedback feedback = output_feedback(&frame);
    if (!power_stage_prepare_dc(&stage, settings, &input, use_pd, &feedback, monotonic_ms())) {
        report->fault_code = CHARGER_FAULT_POWER_STAGE;
        goto finish;
    }

    DcPowerDrive drive = {stage.pwm_mode, stage.control};
    uint32_t last_sample_ms = frame.completed_at_ms;
    uint32_t enabled_ms = 0u;
    uint32_t low_feedback_since_ms = 0u;
    result = PROGRAM_RUN_FAULT;
    for (;;) {
        const uint8_t keys = keys_raw_pressed();
        if (program_enter_stop_requested(keys) || usb_program_stop_requested()) {
            result = PROGRAM_RUN_STOPPED;
            break;
        }
        uint32_t now = monotonic_ms();
        const uint32_t elapsed_ms = now - last_sample_ms;
        if (elapsed_ms < DC_SAMPLE_INTERVAL_MS) {
            if (program_run_poll_ui(ui, keys, now, DC_SAMPLE_INTERVAL_MS - elapsed_ms)) continue;
            report->reason = RUN_REASON_DISPLAY;
            break;
        }
        if (elapsed_ms > DC_SAMPLE_DEADLINE_MS || !power_stage_check(&stage, now)) {
            report->fault_code = CHARGER_FAULT_POWER_STAGE;
            break;
        }
        if (!fan_check_active(thermal, now, frame.input_mv)) {
            report->fault_code = CHARGER_FAULT_TEMPERATURE;
            break;
        }
        if (!sample_output(&frame, report)) break;
        last_sample_ms = frame.completed_at_ms;
        now = monotonic_ms();
        if (!input_guard_sample(&input, frame.input_mv, last_sample_ms)) {
            report->fault_code = error_input_fault(input.fault);
            break;
        }
        if (!supply_budget(use_pd ? &source : 0, frame.input_mv, max_input_power_w,
                           report, &available_mw) ||
            !dc_power_budget_allows(settings, available_mw)) {
            report->fault_code = CHARGER_FAULT_SET_POWER;
            break;
        }
        const bool enabled = stage.dc_enabled;
        if (enabled) {
            if (frame.current_direction == OUTPUT_CURRENT_DISCHARGE &&
                frame.current_ma > DC_POWER_MAX_REVERSE_MA) {
                report->fault_code = CHARGER_FAULT_WRONG_CURRENT;
                break;
            }
            if (frame.pack_mv > settings.voltage_mv + DC_POWER_OVERVOLTAGE_MARGIN_MV ||
                frame.current_ma > dc_power_trip_current(settings.current_ma) ||
                (uint32_t)frame.pack_mv * frame.current_ma > available_mw * 1000u) {
                report->fault_code = CHARGER_FAULT_OUT_OVERLOAD;
                break;
            }
            if (frame.pack_mv < 3000u && frame.current_ma < 100u &&
                (drive.mode == DC_PWM_REVERSE ||
                 (uint32_t)frame.input_mv * drive.control >= 4000u * stage.profile.period)) {
                if (!low_feedback_since_ms) low_feedback_since_ms = now;
                if (now - low_feedback_since_ms >= 100u) {
                    report->fault_code = CHARGER_FAULT_MEASUREMENT;
                    break;
                }
            } else low_feedback_since_ms = 0u;
            uint16_t load_ma = frame.current_direction == OUTPUT_CURRENT_CHARGE ?
                               frame.current_ma : 0u;
            drive = dc_power_drive_step(drive, stage.profile, settings, frame.pack_mv, load_ma);
        } else if (frame.pack_mv >= BATTERY_UPDATE_IDLE_OUTPUT_MAX_MV || frame.current_ma > 30u) {
            report->fault_code = CHARGER_FAULT_OUTPUT_LIVE;
            break;
        }
        feedback = output_feedback(&frame);
        if (!power_stage_update_dc(&stage, drive, &feedback, now)) {
            report->fault_code = CHARGER_FAULT_POWER_STAGE;
            break;
        }
        if (!enabled && stage.dc_enabled) enabled_ms = now;
        report->dc_output_enabled = stage.dc_enabled;
        report->elapsed_ms = stage.dc_enabled ? now - enabled_ms : 0u;
        usb_power_trace_record(enabled ? DC_TRACE_RUNNING : DC_TRACE_STARTING, &frame, drive.control);
        fwdgt_feed();

        if (use_pd && now - source.sampled_at_ms >= PD_RECHECK_MS) {
            SourceStatus fresh;
            if (!dc_pd_contract(pd_port, &fresh) ||
                fresh.limits.max_voltage_mv != source.limits.max_voltage_mv ||
                !dc_power_budget_allows(settings, fresh.limits.available_power_mw)) {
                report->fault_code = CHARGER_FAULT_SUPPLY_VOLTAGE;
                break;
            }
            source = fresh;
        }
        uint16_t ignored_setpoint = 0u;
        if (ui && ui->update &&
            !ui->update(ui->context, &frame, now, report, &ignored_setpoint)) {
            report->reason = RUN_REASON_DISPLAY;
            break;
        }
    }

finish:
    if (!power_stage_stop(&stage) || !board_safe_check()) {
        report->fault_code = CHARGER_FAULT_POWER_STAGE;
        return PROGRAM_RUN_FAULT;
    }
    report->dc_output_enabled = false;
    return result;
}
