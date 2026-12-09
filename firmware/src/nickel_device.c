#include "nickel_device.h"

#include "control_adc.h"
#include "charge_control.h"
#include "fan_driver.h"
#include "fwdgt.h"
#include "lcd_keys.h"
#include "monotonic.h"
#include "safe_io.h"


static PowerStageFeedback stage_feedback(const ControlAdcFrame *frame)
{
    return (PowerStageFeedback){
        .input_valid = true, .output_valid = true, .current_valid = true,
        .input_mv = frame->input_mv, .output_mv = frame->pack_mv,
        .current_ma = frame->current_ma, .sampled_at_ms = frame->completed_at_ms
    };
}

static uint16_t available_charge_current(uint32_t power_mw, uint16_t pack_mv)
{
    if (!pack_mv) return 0u;
    uint32_t current = power_mw * 1000u / pack_mv;
    return current > 10000u ? 10000u : (uint16_t)current;
}

static ChargerFault nickel_fault_code(NickelLeadOutput state)
{
    if (state.scan_fault_code) return (ChargerFault)state.scan_fault_code;
    switch (state.fault) {
    case NICKEL_LEAD_BAD_CONFIG: return CHARGER_FAULT_BATTERY_TYPE;
    case NICKEL_LEAD_INPUT_FAULT: return CHARGER_FAULT_SUPPLY_VOLTAGE;
    case NICKEL_LEAD_PACK_LOW: return CHARGER_FAULT_OUT_LOW;
    case NICKEL_LEAD_PACK_HIGH: return CHARGER_FAULT_OUT_OVERLOAD;
    case NICKEL_LEAD_OVERCURRENT: return CHARGER_FAULT_OVERLOAD;
    case NICKEL_LEAD_TEMPERATURE_FAULT: return CHARGER_FAULT_TEMPERATURE;
    case NICKEL_LEAD_TIME_LIMIT: return CHARGER_FAULT_TIME;
    case NICKEL_LEAD_CAPACITY_LIMIT: return CHARGER_FAULT_CAPACITY;
    default: return CHARGER_FAULT_MEASUREMENT;
    }
}

ProgramRunResult nickel_run(bool hardware_time, bool *watchdog_started,
    FanThermal *thermal, const NickelLeadConfig *config,
    uint8_t input_source, uint16_t min_input_mv, uint16_t max_input_power_w,
    const SourceStatusPdPort *pd_port, const ProgramRunUi *ui,
    ProgramRunReport *report)
{
    ProgramRunResult result = PROGRAM_RUN_REJECTED;
    PowerStage stage = {0};
    SourceStatusPdRefresh pd_refresh = {0};
    NickelLeadProgram program;
    ControlAdcFrame frame = {0};
    InputVoltageGuard input = {0};
    DcPwmProfile charge_profile = {0}, discharge_profile = {0};
    uint32_t now = monotonic_ms();
    if (!report) return result;
    *report = (ProgramRunReport){0};
    usb_power_trace_reset(true);
    if (!hardware_time || !watchdog_started || !nickel_lead_config_valid(config) ||
        !thermal ||
        !fan_thermal_charge_allowed(thermal, now) ||
        max_input_power_w < 100u || max_input_power_w > 200u ||
        !dc_pwm_profile(0u, &charge_profile) ||
        !dc_pwm_profile(1u, &discharge_profile)) {
        report->reason = RUN_REASON_MODE;
        return result;
    }
    if (!board_safe_check() || keys_raw_pressed()) {
        report->reason = RUN_REASON_SAFE_STATE;
        return result;
    }
    power_stage_reset(&stage);
    if (!control_adc_init() ||
        control_adc_sample_pack_only(config->cells, &frame) != CONTROL_ADC_OK) {
        report->reason = RUN_REASON_ADC_INIT;
        goto finish;
    }
    uint16_t minimum = input_guard_minimum(input_source, min_input_mv,
                                          frame.input_mv);
    if (!input_guard_start(&input, frame.input_mv, minimum,
                         frame.completed_at_ms)) {
        report->fault_code = error_input_fault(input.fault);
        report->reason = RUN_REASON_PD_CONTRACT;
        goto finish;
    }
    const bool lead = config->chemistry == NICKEL_LEAD_PB;
    if (frame.pack_mv < (lead ? 1500u : 300u) * config->cells ||
        frame.pack_mv > (lead ? 3000u : 2000u) * config->cells ||
        frame.current_ma > 30u) {
        report->reason = (ProgramRunReason)DISCHARGE_PREFLIGHT_PACK;
        goto finish;
    }
    if (!power_stage_enter_idle(&stage)) {
        report->reason = RUN_REASON_IDLE;
        goto finish;
    }
    SourceStatus pd = {0};
    const bool use_pd = pd_port &&
        source_status_poll_pd(pd_port, &pd) == SOURCE_STATUS_OK &&
        source_status_is_fresh(&pd, monotonic_ms()) &&
        pd.kind == SOURCE_STATUS_PD_CONTRACT;
    bool pd_selected = false;
    if (use_pd && config->mode != NICKEL_LEAD_CYCLE_DISCHARGE_CHARGE &&
        config->mode != NICKEL_LEAD_DISCHARGE) {
        if (!board_idle_select_usb_pd()) {
            report->reason = RUN_REASON_PD_CONTRACT;
            goto finish;
        }
        pd_selected = true;
        uint32_t switched_ms = monotonic_ms();
        while ((uint32_t)(monotonic_ms() - switched_ms) < 10u) {
            if ((keys_raw_pressed() & RAW_KEY_PC15) ||
                usb_program_stop_requested()) {
                result = PROGRAM_RUN_STOPPED;
                goto finish;
            }
        }
        if (control_adc_sample_pack_only(config->cells, &frame) != CONTROL_ADC_OK ||
            !input_guard_start(&input, frame.input_mv, INPUT_GUARD_MIN_MV,
                              frame.completed_at_ms)) {
            report->fault_code = error_input_fault(input.fault);
            report->reason = RUN_REASON_PD_CONTRACT;
            goto finish;
        }
        input.minimum_running_mv = INPUT_PD_MIN_INPUT_MV;
    }
    report->input_supply.source = pd_selected ? INPUT_SOURCE_USB_PD : INPUT_SOURCE_DC;
    if (pd_selected) {
        report->input_supply.limit_valid = true;
        report->input_supply.limit_current_ma = pd.limits.max_current_ma;
        report->input_supply.limit_power_w =
            (uint16_t)(pd.limits.available_power_mw / 1000u);
    }
    if (!*watchdog_started) {
        if (!fwdgt_start()) {
            report->reason = RUN_REASON_WATCHDOG;
            goto finish;
        }
        *watchdog_started = true;
    }
    NickelLeadOutput state = nickel_lead_start(&program, config);
    if (state.phase == NICKEL_LEAD_FAULT) {
        report->reason = RUN_REASON_MODE;
        goto finish;
    }
    uint32_t last_sample = monotonic_ms();
    const uint32_t started_ms = last_sample;
    uint32_t last_model_ms = started_ms;
    uint32_t charge_started = 0u;
    uint32_t trickle_missing_ms = 0u;
    uint8_t boost_checks = 0u;
    NickelLeadDirection last_active_direction =
        config->mode == NICKEL_LEAD_CYCLE_DISCHARGE_CHARGE ?
        NICKEL_LEAD_OUTPUT_DISCHARGE : NICKEL_LEAD_OUTPUT_CHARGE;
    result = PROGRAM_RUN_FAULT;
    for (;;) {
        const uint8_t keys = keys_raw_pressed();
        if (program_enter_stop_requested(keys) || usb_program_stop_requested()) {
            result = PROGRAM_RUN_STOPPED;
            break;
        }
        now = monotonic_ms();
        if (pd_selected && !source_status_refresh_pd(pd_port, &pd_refresh, &pd, now)) {
            report->reason = RUN_REASON_PD_CONTRACT;
            break;
        }
        const uint32_t elapsed_ms = now - last_sample;
        if (elapsed_ms < 10u) {
            if (program_run_poll_ui(ui, keys, now, 10u - elapsed_ms)) continue;
            report->reason = RUN_REASON_DISPLAY;
            break;
        }
        if (elapsed_ms > 25u) {
            report->reason = RUN_REASON_TICK_LATE;
            break;
        }
        last_sample = now;
        if (!fan_check_active(thermal, now, frame.input_mv)) {
            report->reason = RUN_REASON_THERMAL;
            break;
        }
        ControlAdcStatus adc = control_adc_sample_pack_only(config->cells, &frame);
        if (adc != CONTROL_ADC_OK) {
            report->reason = RUN_REASON_ADC_INIT;
            report->adc_value_detail = frame.value_detail;
            break;
        }
        now = frame.completed_at_ms;
        if (!input_guard_sample(&input, frame.input_mv, frame.completed_at_ms)) {
            report->fault_code = error_input_fault(input.fault);
            report->reason = (ProgramRunReason)DISCHARGE_CONTROL_FAULT_INPUT;
            break;
        }
        report->input_mv = frame.input_mv;
        report->pack_mv = frame.pack_mv;
        report->current_ma = frame.current_ma;
        report->direction = frame.current_direction;
        report->input_supply.source = pd_selected ? INPUT_SOURCE_USB_PD :
                                                    INPUT_SOURCE_DC;
        report->input_supply.limit_valid = pd_selected;
        if (pd_selected) {
            report->input_supply.limit_current_ma = pd.limits.max_current_ma;
            report->input_supply.limit_power_w = (uint16_t)(pd.limits.available_power_mw / 1000u);
        }
        InputLimits dc_limits = {0};
        uint32_t power_mw = pd_selected ? pd.limits.available_power_mw : 0u;
        if (!pd_selected) {
            if (!input_limits_dc_calculate(max_input_power_w, true,
                                           frame.input_mv, &dc_limits)) {
                report->reason = RUN_REASON_SET_POWER;
                break;
            }
            power_mw = dc_limits.available_power_mw;
        }
        NickelLeadMeasurement measurement = {
            .input_valid = true, .pack_valid = true, .current_valid = true,
            .temperature_valid = true, .available_current_valid = true,
            .input_mv = frame.input_mv, .pack_mv = frame.pack_mv,
            .output_current_ma =
                (program.phase == NICKEL_LEAD_DISCHARGE_CC ?
                    frame.current_direction == OUTPUT_CURRENT_DISCHARGE :
                    frame.current_direction == OUTPUT_CURRENT_CHARGE) ?
                    frame.current_ma : 0u,
            .available_charge_ma = available_charge_current(power_mw,
                                                             frame.pack_mv),
            .device_temp_decic = thermal->temperature_decic
        };
        if (stage.mode == POWER_STAGE_CHARGE &&
            frame.current_direction == OUTPUT_CURRENT_DISCHARGE &&
            frame.current_ma > 150u)
            measurement.external_fault_code = CHARGER_FAULT_WRONG_CURRENT;
        const bool was_trickle = state.phase == NICKEL_LEAD_TRICKLE;
        if (was_trickle && stage.mode == POWER_STAGE_CHARGE &&
            !stage.awaiting_first_correction) {
            if (state.current_setpoint_ma >= 75u && measurement.output_current_ma < 25u) {
                if (!trickle_missing_ms) trickle_missing_ms = now;
                else if (now - trickle_missing_ms >= 3000u)
                    measurement.external_fault_code = CHARGER_FAULT_NO_CURRENT;
            } else trickle_missing_ms = 0u;
            if (frame.current_ma > NICKEL_TRICKLE_OVERCURRENT_MA)
                measurement.external_fault_code = CHARGER_FAULT_OVERLOAD;
        } else trickle_missing_ms = 0u;
        if (stage.mode == POWER_STAGE_DISCHARGE &&
            frame.current_direction == OUTPUT_CURRENT_CHARGE &&
            frame.current_ma > 150u)
            measurement.external_fault_code = CHARGER_FAULT_WRONG_CURRENT;
        if ((uint32_t)(now - last_model_ms) > 30u) {
            report->reason = RUN_REASON_TICK_LATE;
            break;
        }
        while ((uint32_t)(now - last_model_ms) >= 10u) {
            state = nickel_lead_tick_10ms(&program, &measurement);
            last_model_ms += 10u;
            if (state.phase == NICKEL_LEAD_FAULT ||
                state.phase == NICKEL_LEAD_DONE ||
                (!was_trickle && state.phase == NICKEL_LEAD_TRICKLE))
                break;
        }
        const bool trickle = state.phase == NICKEL_LEAD_TRICKLE;
        if (state.direction != NICKEL_LEAD_OUTPUT_OFF)
            last_active_direction = state.direction;
        report->requested_direction =
            state.direction == NICKEL_LEAD_OUTPUT_CHARGE ? OUTPUT_CURRENT_CHARGE :
            state.direction == NICKEL_LEAD_OUTPUT_DISCHARGE ?
                OUTPUT_CURRENT_DISCHARGE : OUTPUT_CURRENT_ZERO;
        report->nickel_rest = state.phase == NICKEL_LEAD_REST;
        report->elapsed_ms = program.trickle_started_ticks ?
            10u * program.trickle_started_ticks : now - started_ms;
        report->moved_mah = last_active_direction ==
            NICKEL_LEAD_OUTPUT_DISCHARGE ?
            state.discharged_mah : state.charged_mah;
        report->charged_mah = program.charged_mah;
        report->discharged_mah = state.discharged_mah;
        report->capacity_valid = true;
        if (state.phase == NICKEL_LEAD_FAULT) {
            report->fault_code = nickel_fault_code(state);
            report->reason = RUN_REASON_RUNNING;
            break;
        }
        if (state.phase == NICKEL_LEAD_DONE) {
            result = PROGRAM_RUN_DONE;
            break;
        }
        PowerStageMode wanted = state.direction == NICKEL_LEAD_OUTPUT_CHARGE ?
            POWER_STAGE_CHARGE : state.direction == NICKEL_LEAD_OUTPUT_DISCHARGE ?
            POWER_STAGE_DISCHARGE : POWER_STAGE_HARD_OFF;
        if (wanted == POWER_STAGE_HARD_OFF || !state.current_setpoint_ma) {
            bool was_active = stage.mode == POWER_STAGE_CHARGE ||
                              stage.mode == POWER_STAGE_DISCHARGE;
            if (was_active &&
                (!power_stage_stop(&stage) || !board_safe_check())) {
                report->reason = RUN_REASON_OFF_FAULT;
                break;
            }
            if (was_active && trickle &&
                (!power_stage_enter_idle(&stage) ||
                 (pd_selected && !board_idle_select_usb_pd()))) {
                report->reason = RUN_REASON_IDLE;
                break;
            }
            if (was_active && pd_selected && !trickle) {
                source_status_cancel_pd(pd_port, &pd_refresh);
                pd_selected = false;
                if (control_adc_sample_pack_only(config->cells, &frame) !=
                        CONTROL_ADC_OK ||
                    !input_guard_start(&input, frame.input_mv,
                        input_guard_minimum(input_source, min_input_mv,
                                           frame.input_mv), frame.completed_at_ms)) {
                    report->reason = RUN_REASON_PD_CONTRACT;
                    break;
                }
                now = frame.completed_at_ms;
                report->input_mv = frame.input_mv;
                report->input_supply.source = INPUT_SOURCE_DC;
                report->input_supply.limit_valid = false;
            }
            charge_started = 0u;
        } else if (stage.mode != wanted) {
            if ((stage.mode != POWER_STAGE_HARD_OFF &&
                 stage.mode != POWER_STAGE_IDLE_ZERO &&
                 !power_stage_stop(&stage)) ||
                (stage.mode == POWER_STAGE_HARD_OFF &&
                 !power_stage_enter_idle(&stage))) {
                report->reason = RUN_REASON_IDLE;
                break;
            }
            if (wanted == POWER_STAGE_CHARGE && use_pd && !pd_selected) {
                if (source_status_poll_pd(pd_port, &pd) != SOURCE_STATUS_OK ||
                    !board_idle_select_usb_pd()) {
                    report->reason = RUN_REASON_PD_CONTRACT;
                    break;
                }
                pd_selected = true;
                uint32_t switched_ms = monotonic_ms();
                while ((uint32_t)(monotonic_ms() - switched_ms) < 10u) {
                    if (program_enter_stop_requested(keys_raw_pressed()) ||
                        usb_program_stop_requested()) {
                        result = PROGRAM_RUN_STOPPED;
                        goto finish;
                    }
                }
                if (control_adc_sample_pack_only(config->cells, &frame) !=
                        CONTROL_ADC_OK ||
                    !input_guard_start(&input, frame.input_mv,
                                      INPUT_GUARD_MIN_MV,
                                      frame.completed_at_ms)) {
                    report->reason = RUN_REASON_PD_CONTRACT;
                    break;
                }
                now = frame.completed_at_ms;
                input.minimum_running_mv = INPUT_PD_MIN_INPUT_MV;
                report->input_mv = frame.input_mv;
                report->input_supply.source = INPUT_SOURCE_USB_PD;
                report->input_supply.limit_valid = true;
            }
            bool qualified;
            if (wanted == POWER_STAGE_CHARGE) {
                ChargeStageConfig evidence = {
                    .pd_contract_verified = pd_selected,
                    .dc_input_verified = !pd_selected,
                    .nickel = !lead, .lead = lead, .cells = config->cells,
                    .target_current_ma = trickle ? NICKEL_TRICKLE_CURRENT_MA :
                                               program.config.charge_current_ma,
                    .target_cell_mv = config->lead_target_cell_mv,
                    .input = &input
                };
                qualified = power_stage_qualify_charge(&stage,
                                                                  &evidence, now);
            } else {
                DischargeStageConfig evidence = {
                    .input = &input,
                    .target_current_ma = program.config.discharge_current_ma,
                    .chemistry = lead ? DISCHARGE_CONTROL_PB :
                        config->chemistry == NICKEL_LEAD_NIMH ?
                        DISCHARGE_CONTROL_NIMH : DISCHARGE_CONTROL_NICD,
                    .cells = config->cells
                };
                qualified = power_stage_qualify_discharge(&stage, &evidence, now);
            }
            PowerStageFeedback feedback = stage_feedback(&frame);
            if (!qualified || !power_stage_begin(&stage, wanted, discharge_profile,
                    wanted == POWER_STAGE_CHARGE ? DC_PWM_FORWARD :
                                                   DC_PWM_ZERO_CHANNEL,
                    30u, &feedback, now)) {
                report->reason = RUN_REASON_STAGE_BEGIN;
                break;
            }
            charge_started = wanted == POWER_STAGE_CHARGE ? now : 0u;
            boost_checks = 0u;
        } else {
            PowerStageFeedback feedback = stage_feedback(&frame);
            if (stage.awaiting_first_correction) {
                if (trickle && frame.current_ma > 30u) {
                    report->reason = (ProgramRunReason)CHARGE_CONTROL_OVERCURRENT;
                    break;
                }
                if (wanted == POWER_STAGE_DISCHARGE) {
                    if (!power_stage_apply(&stage, DC_PWM_ZERO_CHANNEL, 31u,
                                           &feedback, now)) {
                        report->reason = RUN_REASON_STAGE_UPDATE;
                        break;
                    }
                } else if ((uint32_t)(now - charge_started) < 400u) {
                    if (!power_stage_hold_zero(&stage, &feedback, now)) {
                        report->reason = RUN_REASON_STAGE_UPDATE;
                        break;
                    }
                } else {
                    uint16_t seed = 0u;
                    DcPwmMode mode = DC_PWM_FORWARD;
                    if (trickle && config->cells == 1u)
                        seed = charge_start_control(frame.pack_mv, frame.input_mv, true);
                    else
                        mode = charge_seed_for_voltage(frame.pack_mv,
                                                       frame.input_mv, trickle, &seed);
                    if (!power_stage_charge_activate_mode(&stage, charge_profile,
                            mode, seed, &feedback, now)) {
                        report->reason = RUN_REASON_STAGE_UPDATE;
                        break;
                    }
                }
            } else {
                uint16_t control = stage.control;
                DcPwmMode mode = stage.pwm_mode;
                const uint16_t measured = frame.current_direction ==
                    (wanted == POWER_STAGE_CHARGE ? OUTPUT_CURRENT_CHARGE :
                                                      OUTPUT_CURRENT_DISCHARGE) ?
                    frame.current_ma : 0u;
                const bool discharging = wanted == POWER_STAGE_DISCHARGE;
                uint16_t drive_ma = state.current_setpoint_ma;
                if (!discharging && pd_selected && drive_ma > measurement.available_charge_ma)
                    drive_ma = measurement.available_charge_ma;
                const uint16_t max_control = discharging ?
                    discharge_control_control_limit(stage.qualified_current_ma) :
                    stage.profile.max_control;
                if (discharging && program.live_discharge && control >
                    discharge_control_control_limit(program.config.discharge_current_ma)) {
                    --control;
                } else if (measured + 10u < drive_ma) {
                    if (wanted == POWER_STAGE_CHARGE &&
                        mode == DC_PWM_FORWARD &&
                        control == charge_profile.max_control &&
                        config->cells > 1u) {
                        if (++boost_checks >= 21u) {
                            mode = DC_PWM_REVERSE;
                            control = 30u;
                            boost_checks = 0u;
                        }
                    } else if (control < max_control) ++control;
                } else if (measured > (uint32_t)drive_ma + 20u &&
                           control > 30u) --control;
                if (!power_stage_apply(&stage, mode, control, &feedback, now)) {
                    report->reason = RUN_REASON_STAGE_UPDATE;
                    break;
                }
            }
        }
        usb_power_trace_record(trickle ? NICKEL_TRACE_TRICKLE :
            wanted == POWER_STAGE_CHARGE ?
            NICKEL_TRACE_CHARGE : wanted == POWER_STAGE_DISCHARGE ?
            NICKEL_TRACE_DISCHARGE : NICKEL_TRACE_REST,
            &frame, stage.control);
        fwdgt_feed();
        const bool charging = wanted == POWER_STAGE_CHARGE;
        const bool discharging = wanted == POWER_STAGE_DISCHARGE;
        const bool adjustable = !trickle && (charging || discharging) &&
                                state.current_setpoint_ma &&
                                !stage.awaiting_first_correction;
        const uint16_t goal_ma = charging ? program.config.charge_current_ma :
                                           program.config.discharge_current_ma;
        report->run_current = (RunCurrent){
            .target_ma = trickle ? state.current_setpoint_ma :
                         charging || discharging ? goal_ma : 0u,
            .min_ma = !adjustable ? 0u : charging ? 200u : 100u,
            .max_ma = !adjustable ? 0u : charging ? 10000u : 2000u,
            .limit = trickle ? RUN_LIMIT_TRICKLE :
                !charging && !discharging ? RUN_LIMIT_REST :
                state.phase == NICKEL_LEAD_CHARGE_CV ? RUN_LIMIT_PACK_VOLTAGE :
                state.phase == NICKEL_LEAD_CHARGE_STARTUP ? RUN_LIMIT_WARMUP :
                charging && measurement.available_charge_ma < goal_ma &&
                    state.current_setpoint_ma >= measurement.available_charge_ma ?
                    (pd_selected ? RUN_LIMIT_PD : RUN_LIMIT_DC) :
                charging && stage.control == stage.profile.max_control &&
                    frame.current_ma + 10u < state.current_setpoint_ma ?
                    RUN_LIMIT_PWM :
                state.current_setpoint_ma != goal_ma || stage.awaiting_first_correction ?
                    RUN_LIMIT_RAMP : RUN_LIMIT_SETPOINT
        };
        uint16_t new_current_ma = 0u;
        if (ui && ui->update &&
            !ui->update(ui->context, &frame, now, report, &new_current_ma)) {
            report->reason = RUN_REASON_DISPLAY;
            break;
        }
        if (adjustable && new_current_ma >= report->run_current.min_ma &&
            new_current_ma <= report->run_current.max_ma && new_current_ma % 100u == 0u &&
            new_current_ma != goal_ma) {
            if (charging) {
                nickel_lead_retarget_charge(&program, new_current_ma);
                report->live_charge_ma = new_current_ma;
            } else {
                program.config.discharge_current_ma = new_current_ma;
                program.live_discharge = true;
                report->live_discharge_ma = new_current_ma;
            }
        }
        if (discharging && program.live_discharge &&
            program.current_setpoint_ma <= program.config.discharge_current_ma &&
            stage.qualified_current_ma != program.config.discharge_current_ma)
            (void)power_stage_track_current(&stage,
                program.config.discharge_current_ma, frame.current_ma);
    }
finish:
    if (!power_stage_stop(&stage) || !board_safe_check()) {
        source_status_cancel_pd(pd_port, &pd_refresh);
        report->fault_code = CHARGER_FAULT_POWER_STAGE;
        report->reason = RUN_REASON_OFF_FAULT;
        return PROGRAM_RUN_FAULT;
    }
    source_status_cancel_pd(pd_port, &pd_refresh);
    if (*watchdog_started) fwdgt_feed();
    if (result == PROGRAM_RUN_DONE || result == PROGRAM_RUN_STOPPED)
        report->reason = RUN_REASON_NONE;
    return result;
}
