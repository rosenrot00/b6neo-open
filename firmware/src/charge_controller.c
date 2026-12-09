#include "charge_controller.h"

#include "balancer.h"
#include "control_adc.h"
#include "charge_control.h"
#include "fan_driver.h"
#include "fwdgt.h"
#include "lcd_keys.h"
#include "monotonic.h"
#include "power_stage.h"
#include "safe_io.h"


static ChargeControlFeedback policy_feedback(const ControlAdcFrame *frame)
{
    const ControlAdcCellStats cells = control_adc_cell_stats(frame);
    return (ChargeControlFeedback){
        .input_mv = frame->input_mv,
        .pack_mv = frame->pack_mv,
        .cell_mv = cells.maximum_mv,
        .other_cell_mv = cells.minimum_mv,
        .cell_sum_mv = cells.sum_mv,
        .cells = frame->cells,
        .current_ma = frame->current_ma,
        .cell_valid = (frame->cell_valid_mask & 1u) != 0u,
        .current_is_charge =
            frame->current_direction == OUTPUT_CURRENT_CHARGE,
        .current_is_discharge =
            frame->current_direction == OUTPUT_CURRENT_DISCHARGE
    };
}

static PowerStageFeedback stage_feedback(const ControlAdcFrame *frame)
{
    return (PowerStageFeedback){
        .input_valid = true,
        .output_valid = true,
        .current_valid = true,
        .battery_absent = false,
        .input_mv = frame->input_mv,
        .output_mv = frame->pack_mv,
        .current_ma = frame->current_ma,
        .sampled_at_ms = frame->completed_at_ms
    };
}

static void record_frame(ProgramRunReport *report,
                         const ControlAdcFrame *frame)
{
    report->input_mv = frame->input_mv;
    report->pack_mv = frame->pack_mv;
    report->cell_mv = frame->cell_mv[0];
    report->current_ma = frame->current_ma;
    report->direction = frame->current_direction;
}

static void record_adc_fault(ProgramRunReport *report,
                             const ControlAdcFrame *frame)
{
    if (frame->status == CONTROL_ADC_CELL_OVERVOLTAGE)
        report->fault_code = CHARGER_FAULT_CELL;
    report->adc_value_detail = (uint8_t)frame->value_detail;
    report->adc_value_raw = frame->value_raw;
    report->adc_value_pack_mv = frame->value_pack_mv;
    report->adc_value_cell_mv = frame->value_cell_mv;
    for (unsigned i = 0u; i < 3u; ++i)
        report->adc_current_raw_triplet[i] = frame->current_raw_triplet[i];
    if (frame->diagnostic_current_valid) {
        report->current_ma = frame->current_ma;
        report->direction = frame->current_direction;
    }
}

static ProgramRunReason charge_adc_reason(const ControlAdcFrame *frame,
    unsigned offset, ControlAdcStatus status)
{
    if (status == CONTROL_ADC_CELL_OVERVOLTAGE)
        return (ProgramRunReason)CHARGE_CONTROL_OVERVOLTAGE;
    if (frame->value_detail == CONTROL_ADC_VALUE_TAP_MASK ||
        (frame->value_detail >= CONTROL_ADC_VALUE_CELL1 &&
         frame->value_detail <= CONTROL_ADC_VALUE_CELL6))
        return RUN_REASON_BALANCE_CONNECTION;
    return (ProgramRunReason)(offset + (unsigned)status);
}

static void record_charge_scan(const ControlAdcFrame *frame,
    ControlAdcStatus status, PowerTracePhase phase, uint16_t control)
{
    if (status == CONTROL_ADC_OK) {
        usb_power_trace_record(phase, frame, control);
        return;
    }
    /* Failed frames have diagnostic values only. Zero means the ADC path
     * did not supply the field. None of these values go into regulation. */
    const uint32_t now = monotonic_ms();
    ControlAdcFrame partial = {
        .started_at_ms = now, .completed_at_ms = now,
        .input_mv = frame->input_mv, .pack_mv = frame->value_pack_mv,
        .cell_mv = {frame->value_cell_mv}
    };
    if (frame->diagnostic_current_valid) {
        partial.current_ma = frame->current_ma;
        partial.current_direction = frame->current_direction;
    }
    usb_power_trace_record(CHARGE_TRACE_ADC_FAULT, &partial, control);
}

typedef struct {
    PowerStage *stage;
    ChargeControlPolicy *policy;
    PowerStageFeedback stage_sample;
    ChargeControlFeedback feedback;
    ProgramRunReason fault;
    bool trace_ranks;
    uint8_t converter_edge_checks;
} ChargeRankLoop;

static bool charge_mux_check(void *context, uint8_t selector)
{
    ChargeRankLoop *loop = context;
    return power_stage_active_mux_check(loop->stage, selector,
                                        monotonic_ms());
}

static bool charge_current_step(void *context, const OutputCurrentSample *current,
    uint16_t charge_filtered_ma, uint16_t discharge_filtered_ma, uint32_t sampled_at_ms)
{
    (void)discharge_filtered_ma;
    ChargeRankLoop *loop = context;
    if (loop->trace_ranks) {
        ControlAdcFrame sample = {
            .started_at_ms = sampled_at_ms, .completed_at_ms = sampled_at_ms,
            .input_mv = loop->feedback.input_mv, .pack_mv = loop->feedback.pack_mv,
            .cell_mv = {loop->feedback.cell_mv}, .current_ma = current->current_ma,
            .current_direction = current->direction
        };
        usb_power_trace_record(CHARGE_TRACE_CURRENT_RANK, &sample,
                               loop->stage->control);
    }
    if ((uint32_t)(sampled_at_ms - loop->stage_sample.sampled_at_ms) > 30u) {
        loop->fault = (ProgramRunReason)CHARGE_CONTROL_STALE;
        return false;
    }
    const bool low_current = loop->policy->target_current_ma == LITHIUM_LOW_CHARGE_MA;
    /* On a downward retarget the regulator first reduces PWM. Apply the
     * 100 mA program's guard once a fresh frame fits that stage envelope. */
    if ((loop->stage->qualified_current_ma == LITHIUM_LOW_CHARGE_MA &&
         current->current_ma > LOW_CURRENT_CHARGE_FAULT_MA) ||
        (loop->policy->holding_phase == CHARGE_HOLDING_TOP_UP &&
         current->current_ma > loop->stage->qualified_current_ma +
                               HOLDING_CHARGE_OVERCURRENT_MARGIN_MA)) {
        loop->fault = (ProgramRunReason)CHARGE_CONTROL_OVERCURRENT;
        return false;
    }
    /* Do not raise the compare against reverse current while the outer
     * policy distinguishes a switching transient from a sustained fault. */
    if (current->direction == OUTPUT_CURRENT_DISCHARGE && current->current_ma > 60u)
        return true;
    if (sampled_at_ms == loop->stage->last_feedback_ms) return true;
    DcPwmMode mode = loop->stage->pwm_mode;
    ChargeControlPolicy *policy = loop->policy;
    if (loop->feedback.cells > 1u &&
        mode == DC_PWM_FORWARD && policy->control == loop->stage->profile.max_control &&
        charge_filtered_ma + 10u < policy->requested_ma) {
        /* Switch to boost after 21 updates at the buck limit. */
        if (++loop->converter_edge_checks >= 21u) {
            mode = DC_PWM_REVERSE;
            policy->control = 30u;
            loop->converter_edge_checks = 0u;
        }
    } else if (loop->feedback.cells > 1u && mode == DC_PWM_REVERSE &&
        policy->control == 30u &&
        charge_filtered_ma > (uint32_t)policy->requested_ma +
                             (low_current ? 10u : 50u)) {
        if (++loop->converter_edge_checks >= 2u) {
            mode = DC_PWM_FORWARD;
            policy->control = loop->stage->profile.max_control;
            loop->converter_edge_checks = 0u;
        }
    } else {
        loop->converter_edge_checks = 0u;
        if (!charge_control_policy_adjust(policy, charge_filtered_ma)) {
            loop->fault = (ProgramRunReason)policy->fault;
            return false;
        }
    }
    PowerStageFeedback sample = loop->stage_sample;
    sample.current_ma = current->current_ma;
    sample.sampled_at_ms = sampled_at_ms;
    if (!power_stage_apply(loop->stage, mode, policy->control,
                           &sample, sampled_at_ms)) {
        loop->fault = RUN_REASON_STAGE_UPDATE;
        return false;
    }
    return true;
}

static ProgramRunReason update_holding_stage(ChargeRankLoop *loop,
    const ChargeStageConfig *evidence, DcPwmProfile profile,
    DcPwmProfile recovery_profile, const ControlAdcFrame *frame,
    uint32_t *dwell_started_ms, uint32_t now_ms)
{
    PowerStage *stage = loop->stage;
    ChargeControlPolicy *policy = loop->policy;
    if (policy->holding_phase == CHARGE_HOLDING_WAIT) {
        if (stage->mode == POWER_STAGE_IDLE_ZERO) return RUN_REASON_NONE;
        if (!power_stage_stop(stage) || !power_stage_enter_idle(stage))
            return RUN_REASON_OFF_FAULT;
        if (evidence->pd_contract_verified && !board_idle_select_usb_pd())
            return RUN_REASON_PD_CONTRACT;
        return RUN_REASON_NONE;
    }
    if (stage->mode != POWER_STAGE_IDLE_ZERO) {
        if (stage->mode != POWER_STAGE_CHARGE) return RUN_REASON_STAGE_UPDATE;
        if (!stage->awaiting_first_correction) return RUN_REASON_NONE;
    }

    PowerStageFeedback sample = stage_feedback(frame);
    sample.current_ma = frame->unfiltered_current_peak_ma;
    if (sample.current_ma > 30u) return (ProgramRunReason)CHARGE_CONTROL_OVERCURRENT;
    if (stage->mode == POWER_STAGE_IDLE_ZERO) {
        ChargeStageConfig holding = *evidence;
        holding.target_current_ma = charge_control_holding_limit_ma(policy);
        if (!power_stage_qualify_charge(stage, &holding, now_ms))
            return RUN_REASON_STAGE_QUALIFY;
        if (!power_stage_begin(stage, POWER_STAGE_CHARGE, recovery_profile,
                              DC_PWM_FORWARD, 30u, &sample, now_ms))
            return RUN_REASON_STAGE_BEGIN;
        *dwell_started_ms = now_ms;
        loop->converter_edge_checks = 0u;
    } else if (now_ms - *dwell_started_ms < 400u) {
        if (!power_stage_hold_zero(stage, &sample, now_ms))
            return RUN_REASON_STAGE_UPDATE;
    } else {
        uint16_t seed;
        const uint16_t pack_mv = policy->cell_feedback ?
            loop->feedback.cell_sum_mv : frame->pack_mv;
        DcPwmMode pwm_mode = DC_PWM_FORWARD;
        if (frame->cells == 1u)
            seed = charge_start_control(pack_mv, frame->input_mv, true);
        else pwm_mode = charge_seed_for_voltage(pack_mv, frame->input_mv, true, &seed);
        if (!power_stage_charge_activate_mode(stage, profile, pwm_mode,
                                              seed, &sample, now_ms))
            return RUN_REASON_STAGE_UPDATE;
        policy->control = seed;
    }
    return RUN_REASON_NONE;
}

ProgramRunResult run_charge_program(bool hardware_time,
    bool *watchdog_started, FanThermal *thermal,
    uint8_t cells, uint16_t target_cell_mv, uint16_t target_current_ma,
    LithiumChemistry chemistry, LithiumMode mode, bool holding_voltage,
    uint8_t input_source, uint16_t min_input_mv,
    uint16_t max_input_power_w, ProgramRunLimits limits,
    const SourceStatusPdPort *pd_port,
    const ResistanceBaseline *idle_baseline,
    const ProgramRunUi *ui, ProgramRunReport *report)
{
    PowerStage stage = {0};
    ChargeRankLoop rank_loop = {.stage = &stage};
    SourceStatusPdRefresh pd_refresh = {0};
    ProgramRunResult result = PROGRAM_RUN_REJECTED;
    uint32_t now = monotonic_ms();
    if (!report) return result;
    *report = (ProgramRunReport){0};
    usb_power_trace_reset(true);
    if (!hardware_time || !watchdog_started) {
        report->reason = RUN_REASON_CLOCK;
        return result;
    }
    if (max_input_power_w < 100u || max_input_power_w > 200u ||
        max_input_power_w % 5u != 0u) {
        report->reason = RUN_REASON_SET_POWER;
        return result;
    }
    if (!thermal || !thermal->sample_valid || thermal->hot_or_fault ||
        thermal->temperature_decic > 600 ||
        (uint32_t)(now - thermal->last_sample_ms) > 1500u) {
        report->reason = RUN_REASON_THERMAL;
        return result;
    }
    const bool storage = mode == LITHIUM_STORAGE;
    if (!cells || cells > 6u ||
        (mode != LITHIUM_CHARGE && mode != LITHIUM_BALANCE_CHARGE && !storage) ||
        !charge_control_target_valid(chemistry, storage, target_cell_mv,
                                      target_current_ma)) {
        report->reason = (ProgramRunReason)CHARGE_CONTROL_BAD_CONFIG;
        return result;
    }
    if (keys_raw_pressed() != 0u || !board_safe_check()) {
        report->reason = RUN_REASON_SAFE_STATE;
        return result;
    }
    power_stage_reset(&stage);
    if (power_stage_mode(&stage) != POWER_STAGE_HARD_OFF ||
        !control_adc_init()) {
        report->reason = RUN_REASON_ADC_INIT;
        goto finish;
    }
    ControlAdcFrame frame = {0};
    const bool naion = chemistry == LITHIUM_NAION;
    const uint16_t cell_limit_mv = charge_control_cell_limit_mv(chemistry, target_cell_mv);
    ControlAdcStatus adc_status = control_adc_scan_charge_taps(cells,
        naion ? CONTROL_ADC_TAPS_NAION_REQUIRED : CONTROL_ADC_TAPS_OPTIONAL,
        cell_limit_mv, &frame, false, 0, 0, 0);
    record_charge_scan(&frame, adc_status, CHARGE_TRACE_PREFLIGHT, 0u);
    if (adc_status != CONTROL_ADC_OK) {
        record_adc_fault(report, &frame);
        report->reason = charge_adc_reason(&frame, 20u, adc_status);
        goto finish;
    }
    record_frame(report, &frame);
    InputVoltageGuard input;
    const uint16_t floor_mv = input_guard_minimum(input_source, min_input_mv,
                                                 frame.input_mv);
    if (!input_guard_start(&input, frame.input_mv, floor_mv, frame.completed_at_ms)) {
        report->reason = (ProgramRunReason)CHARGE_CONTROL_INPUT;
        report->fault_code = input.fault == INPUT_GUARD_HIGH ? CHARGER_FAULT_INPUT_MAXIMUM :
            floor_mv > INPUT_GUARD_MIN_MV ? CHARGER_FAULT_INPUT_MINIMUM : CHARGER_FAULT_INPUT_LOW;
        goto finish;
    }
    ChargeControlFeedback feedback = policy_feedback(&frame);
    const bool cell_feedback = feedback.cell_valid;
    const bool balance_lead_required = naion || mode == LITHIUM_BALANCE_CHARGE ||
                                      (storage && cells > 1u);
    if (balance_lead_required && !cell_feedback) {
        report->reason = RUN_REASON_BALANCE_CONNECTION;
        goto finish;
    }
    const ControlAdcTapMode taps = naion ? CONTROL_ADC_TAPS_NAION_REQUIRED :
        cell_feedback ? CONTROL_ADC_TAPS_REQUIRED : CONTROL_ADC_TAPS_ABSENT;
    if (storage && !confirm_storage_direction(&frame, target_cell_mv,
            LITHIUM_OUTPUT_CHARGE, &result, report)) goto finish;
    ChargeControlFault preflight = charge_control_preflight(
        &feedback, chemistry, storage, target_cell_mv, target_current_ma, &input);
    if (preflight != CHARGE_CONTROL_NO_FAULT) {
        report->reason = (ProgramRunReason)preflight;
        goto finish;
    }
    if (!power_stage_enter_idle(&stage)) {
        report->reason = RUN_REASON_IDLE;
        goto finish;
    }
    DcPwmProfile profile = {0};
    DcPwmProfile recovery_profile = {0};
    if (!dc_pwm_profile(0u, &profile) ||
        !dc_pwm_profile(1u, &recovery_profile)) {
        report->reason = RUN_REASON_PWM_PROFILE;
        goto finish;
    }
    if (!*watchdog_started) {
        if (!fwdgt_start()) {
            report->reason = RUN_REASON_WATCHDOG;
            goto finish;
        }
        *watchdog_started = true;
    }
    fwdgt_feed();
    adc_status = control_adc_scan_charge_taps(cells, taps, cell_limit_mv, &frame, false, 0, 0, 0);
    record_charge_scan(&frame, adc_status, CHARGE_TRACE_PREFLIGHT, 0u);
    if (adc_status != CONTROL_ADC_OK) {
        record_adc_fault(report, &frame);
        report->reason = charge_adc_reason(&frame, 30u, adc_status);
        goto finish;
    }
    record_frame(report, &frame);
    if (!input_guard_sample(&input, frame.input_mv, frame.completed_at_ms)) {
        report->reason = (ProgramRunReason)CHARGE_CONTROL_INPUT;
        report->fault_code = error_input_fault(input.fault);
        goto finish;
    }
    feedback = policy_feedback(&frame);
    if (feedback.cell_valid != cell_feedback) {
        report->reason = RUN_REASON_CELL_MASK;
        goto finish;
    }
    preflight = charge_control_preflight(&feedback, chemistry, storage, target_cell_mv,
                                           target_current_ma, &input);
    if (preflight != CHARGE_CONTROL_NO_FAULT) {
        report->reason = (ProgramRunReason)preflight;
        goto finish;
    }
    const bool low_current = target_current_ma == LITHIUM_LOW_CHARGE_MA;
    /* Na-ion has no universal current/pulse rating. Avoid the inherited
     * 2-A lithium IR pulse until a cell-specific rating is available. */
    if (chemistry != LITHIUM_NAION) {
        ProgramRunResult ir_result = measure_program_resistance(&stage, recovery_profile,
            thermal, (DischargeChemistry)chemistry, target_cell_mv, cell_feedback,
            &frame, &input, RESISTANCE_BEFORE_CHARGE, idle_baseline, report);
        if (ir_result != PROGRAM_RUN_DONE) {
            result = ir_result;
            goto finish;
        }
    }
    SourceStatus pd_source;
    /* Select the PD path once the sink is ready, including at 5 V. The next
     * ADC frame verifies the selected path. */
    const bool use_pd = pd_port &&
        source_status_poll_pd(pd_port, &pd_source) == SOURCE_STATUS_OK &&
        source_status_is_fresh(&pd_source, monotonic_ms()) &&
        pd_source.kind == SOURCE_STATUS_PD_CONTRACT;
    if (use_pd) {
        if (!board_idle_select_usb_pd()) {
            report->reason = RUN_REASON_PD_CONTRACT;
            goto finish;
        }
        uint32_t switched_ms = monotonic_ms();
        while ((uint32_t)(monotonic_ms() - switched_ms) < 10u) {
            if ((keys_raw_pressed() & RAW_KEY_PC15) ||
                usb_program_stop_requested()) {
                result = PROGRAM_RUN_STOPPED;
                goto finish;
            }
        }
    }
    adc_status = control_adc_scan_charge_taps(cells, taps, cell_limit_mv, &frame, false, 0, 0, 0);
    record_charge_scan(&frame, adc_status, CHARGE_TRACE_IR_RECOVERY, 0u);
    if (adc_status != CONTROL_ADC_OK) {
        record_adc_fault(report, &frame);
        report->reason = charge_adc_reason(&frame, 50u, adc_status);
        goto finish;
    }
    record_frame(report, &frame);
    feedback = policy_feedback(&frame);
    /* The current filter still contains samples from the IR pulse. Check all
     * three fresh shunt readings for zero current and allow the filter to
     * settle during the dwell. */
    feedback.current_ma = frame.unfiltered_current_peak_ma;
    if (feedback.cell_valid != cell_feedback) {
        report->reason = RUN_REASON_CELL_MASK;
        goto finish;
    }
    /* A commanded source change starts a new VIN reference. The existing
     * drop and rise checks then apply to the selected source. */
    const bool input_ok = use_pd ?
        input_guard_start(&input, frame.input_mv, INPUT_GUARD_MIN_MV,
                         frame.completed_at_ms) :
        input_guard_sample(&input, frame.input_mv, frame.completed_at_ms);
    if (!input_ok) {
        report->reason = (ProgramRunReason)CHARGE_CONTROL_INPUT;
        report->fault_code = error_input_fault(input.fault);
        goto finish;
    }
    if (use_pd) input.minimum_running_mv = INPUT_PD_MIN_INPUT_MV;
    if (storage && !confirm_storage_direction(&frame, target_cell_mv,
            LITHIUM_OUTPUT_CHARGE, &result, report)) goto finish;
    preflight = charge_control_preflight(&feedback, chemistry, storage, target_cell_mv,
                                           target_current_ma, &input);
    if (preflight != CHARGE_CONTROL_NO_FAULT) {
        report->reason = (ProgramRunReason)preflight;
        goto finish;
    }
    report->ir_pack_reference_mv = frame.pack_mv;
    report->input_supply.source = use_pd ? INPUT_SOURCE_USB_PD : INPUT_SOURCE_DC;
    ChargeStageConfig evidence = {
        .pd_contract_verified = use_pd,
        .dc_input_verified = !use_pd,
        .balance_lead_required = balance_lead_required,
        .cell_feedback = cell_feedback,
        .chemistry = chemistry,
        .storage = storage,
        .cells = cells,
        .target_current_ma = target_current_ma,
        .target_cell_mv = target_cell_mv,
        .input = &input
    };
    now = monotonic_ms();
    if (!power_stage_qualify_charge(&stage, &evidence, now)) {
        report->reason = RUN_REASON_STAGE_QUALIFY;
        goto finish;
    }
    if (keys_raw_pressed() != 0u) {
        report->reason = RUN_REASON_KEY;
        goto finish;
    }
    PowerStageFeedback sample = stage_feedback(&frame);
    sample.current_ma = feedback.current_ma;
    if (!power_stage_begin(&stage, POWER_STAGE_CHARGE, recovery_profile,
        DC_PWM_FORWARD, 30u, &sample, monotonic_ms())) {
        report->reason = RUN_REASON_STAGE_BEGIN;
        result = PROGRAM_RUN_FAULT;
        goto finish;
    }

    /* Keep the IR timer profile at zero compare for the recovery dwell
     * before switching to the charge profile and loading the seed. */
    uint32_t dwell_started = monotonic_ms();
    uint32_t last_dwell_sample = dwell_started;
    while ((uint32_t)(monotonic_ms() - dwell_started) <= 400u) {
        now = monotonic_ms();
        if ((keys_raw_pressed() & RAW_KEY_PC15) ||
            usb_program_stop_requested()) {
            result = PROGRAM_RUN_STOPPED;
            goto finish;
        }
        if (use_pd && !source_status_refresh_pd(pd_port, &pd_refresh, &pd_source, now)) {
            report->reason = RUN_REASON_PD_CONTRACT;
            goto finish;
        }
        if ((uint32_t)(now - last_dwell_sample) < 10u) continue;
        if ((uint32_t)(now - last_dwell_sample) > 15u) {
            report->reason = RUN_REASON_TICK_LATE;
            goto finish;
        }
        if (!fan_check_active(thermal, now, frame.input_mv)) {
            report->reason = RUN_REASON_THERMAL;
            goto finish;
        }
        adc_status = control_adc_scan_charge_taps(cells, taps, cell_limit_mv,
            &frame, false, charge_mux_check, 0, &rank_loop);
        record_charge_scan(&frame, adc_status, CHARGE_TRACE_IR_RECOVERY, 0u);
        if (adc_status != CONTROL_ADC_OK) {
            record_adc_fault(report, &frame);
            report->reason = charge_adc_reason(&frame, 50u, adc_status);
            goto finish;
        }
        record_frame(report, &frame);
        if (!input_guard_sample(&input, frame.input_mv, frame.completed_at_ms)) {
            report->reason = (ProgramRunReason)CHARGE_CONTROL_INPUT;
            report->fault_code = error_input_fault(input.fault);
            goto finish;
        }
        feedback = policy_feedback(&frame);
        feedback.current_ma = frame.unfiltered_current_peak_ma;
        if (feedback.cell_valid != cell_feedback) {
            report->reason = RUN_REASON_CELL_MASK;
            goto finish;
        }
        preflight = charge_control_preflight(&feedback, chemistry, storage, target_cell_mv,
                                               target_current_ma, &input);
        if (preflight != CHARGE_CONTROL_NO_FAULT) {
            report->reason = (ProgramRunReason)preflight;
            goto finish;
        }
        now = monotonic_ms();
        sample = stage_feedback(&frame);
        sample.current_ma = feedback.current_ma;
        if (!power_stage_hold_zero(&stage, &sample, now)) {
            report->reason = RUN_REASON_STAGE_UPDATE;
            goto finish;
        }
        fwdgt_feed();
        last_dwell_sample = now;
    }
    /* The active handoff requires a strictly newer feedback frame than the
     * final zero-state check. */
    uint32_t last_zero_frame_ms = frame.completed_at_ms;
    while (monotonic_ms() == last_zero_frame_ms) {
        if ((keys_raw_pressed() & RAW_KEY_PC15) ||
            usb_program_stop_requested()) {
            result = PROGRAM_RUN_STOPPED;
            goto finish;
        }
    }
    adc_status = control_adc_scan_charge_taps(cells, taps, cell_limit_mv,
        &frame, false, charge_mux_check, 0, &rank_loop);
    record_charge_scan(&frame, adc_status, CHARGE_TRACE_ZERO_COMPARE, 0u);
    if (adc_status != CONTROL_ADC_OK) {
        record_adc_fault(report, &frame);
        report->reason = charge_adc_reason(&frame, 50u, adc_status);
        goto finish;
    }
    record_frame(report, &frame);
    if (!input_guard_sample(&input, frame.input_mv, frame.completed_at_ms)) {
        report->reason = (ProgramRunReason)CHARGE_CONTROL_INPUT;
        report->fault_code = error_input_fault(input.fault);
        goto finish;
    }
    feedback = policy_feedback(&frame);
    if (frame.unfiltered_current_peak_ma > feedback.current_ma)
        feedback.current_ma = frame.unfiltered_current_peak_ma;
    if (feedback.cell_valid != cell_feedback) {
        report->reason = RUN_REASON_CELL_MASK;
        goto finish;
    }
    preflight = charge_control_preflight(&feedback, chemistry, storage, target_cell_mv,
                                           target_current_ma, &input);
    if (preflight != CHARGE_CONTROL_NO_FAULT) {
        report->reason = (ProgramRunReason)preflight;
        goto finish;
    }
    now = monotonic_ms();
    sample = stage_feedback(&frame);
    const uint16_t pack_reference_mv = cell_feedback ? feedback.cell_sum_mv :
                                                      frame.pack_mv;
    DcPwmMode pwm_mode = DC_PWM_FORWARD;
    uint16_t seed;
    if (cells == 1u)
        seed = charge_start_control(pack_reference_mv,
                                                  frame.input_mv, low_current);
    else
        pwm_mode = charge_seed_for_voltage(pack_reference_mv,
                                             frame.input_mv, low_current, &seed);
    InputLimits dc_limits;
    uint32_t available_power_mw;
    if (use_pd) {
        /* Use 80% of the negotiated PD power budget. */
        available_power_mw = pd_source.limits.available_power_mw;
    } else {
        if (!input_limits_dc_calculate(max_input_power_w, true,
                                       frame.input_mv, &dc_limits)) {
            report->reason = (ProgramRunReason)CHARGE_CONTROL_INPUT;
            goto finish;
        }
        available_power_mw = dc_limits.available_power_mw;
    }
    ChargeControlPolicy policy;
    charge_control_policy_start(&policy, chemistry, storage, monotonic_ms(),
                                 target_cell_mv, target_current_ma,
                                 available_power_mw, cell_feedback, &input);
    /* Keep the existing controller start within the PD budget. */
    if (use_pd && available_power_mw * 1000u <
                  (uint32_t)frame.pack_mv * policy.requested_ma) {
        report->reason = (ProgramRunReason)CHARGE_CONTROL_INPUT;
        goto finish;
    }
    if (!power_stage_charge_activate_mode(&stage, profile, pwm_mode, seed,
                                         &sample, now)) {
        report->reason = RUN_REASON_STAGE_UPDATE;
        goto finish;
    }
    policy.time_limit_ms = limits.time_ms;
    policy.capacity_limit_mah = limits.capacity_mah;
    policy.holding_enabled = holding_voltage;
    policy.control = seed;
    rank_loop.policy = &policy;
    rank_loop.stage_sample = sample;
    rank_loop.feedback = feedback;
    rank_loop.trace_ranks = true;
    result = PROGRAM_RUN_FAULT;
    report->reason = RUN_REASON_RUNNING;
    report->capacity_valid = true;
    bool first_active_scan = true;
    uint32_t holding_dwell_started = 0u;
    for (;;) {
        const uint8_t keys = keys_raw_pressed();
        if (program_enter_stop_requested(keys) || usb_program_stop_requested()) {
            result = PROGRAM_RUN_STOPPED;
            break;
        }
        now = monotonic_ms();
        if (use_pd) {
            if (!source_status_refresh_pd(pd_port, &pd_refresh, &pd_source, now)) {
                report->reason = RUN_REASON_PD_CONTRACT;
                break;
            }
            charge_control_update_power_budget(&policy, pd_source.limits.available_power_mw,
                                               frame.pack_mv);
        }
        if (policy.holding_phase == CHARGE_HOLDING_OFF)
            report->elapsed_ms = now - policy.started_ms;
        const uint32_t interval_ms = first_active_scan ? 1u : 10u;
        const uint32_t elapsed_ms = now - policy.last_sample_ms;
        if (elapsed_ms < interval_ms) {
            if (program_run_poll_ui(ui, keys, now, interval_ms - elapsed_ms)) continue;
            report->reason = RUN_REASON_DISPLAY;
            break;
        }
        if (elapsed_ms > 15u) {
            report->reason = RUN_REASON_TICK_LATE;
            break;
        }
        if (!fan_check_active(thermal, now, frame.input_mv)) {
            report->reason = RUN_REASON_THERMAL;
            break;
        }
        /* Disable bleed during the ADC sweep so all taps are measured
         * without shunt loading. */
        if (stage.balance_mask && !power_stage_charge_balance(&stage, 0u, now)) {
            report->reason = RUN_REASON_BALANCER;
            break;
        }
        const bool stage_active = stage.mode == POWER_STAGE_CHARGE;
        adc_status = control_adc_scan_charge_taps(cells, taps, cell_limit_mv,
            &frame, first_active_scan, stage_active ? charge_mux_check : 0,
            stage_active && !stage.charge_paused && !stage.awaiting_first_correction ?
                charge_current_step : 0, &rank_loop);
        record_charge_scan(&frame, adc_status, first_active_scan ?
            CHARGE_TRACE_FIRST_ACTIVE : policy.holding_phase != CHARGE_HOLDING_OFF ?
            CHARGE_TRACE_HOLDING : CHARGE_TRACE_RUNNING, stage.control);
        if (first_active_scan) {
            uint8_t scans = 1u;
            while (adc_status == CONTROL_ADC_SUM_RETRY && scans < 3u) {
                if (program_enter_stop_requested(keys_raw_pressed()) ||
                    usb_program_stop_requested()) {
                    result = PROGRAM_RUN_STOPPED;
                    goto finish;
                }
                adc_status = control_adc_scan_charge_taps(cells, taps, cell_limit_mv,
                    &frame, true, charge_mux_check, charge_current_step,
                    &rank_loop);
                record_charge_scan(&frame, adc_status, CHARGE_TRACE_FIRST_ACTIVE,
                                   stage.control);
                ++scans;
            }
            if (adc_status == CONTROL_ADC_SUM_RETRY) {
                /* The converter has remained at the measured mode-0 seed
                 * only for these three invalid scans. Report the diagnostic
                 * current and disarm before any regulation. */
                record_adc_fault(report, &frame);
                report->adc_repeat_count = scans;
                safe_io_disarm();
                report->reason = (ProgramRunReason)
                    (50u + (unsigned)CONTROL_ADC_VALUE_FAULT);
                break;
            }
            first_active_scan = false;
            rank_loop.trace_ranks = false;
        }
        if (adc_status != CONTROL_ADC_OK) {
            record_adc_fault(report, &frame);
            report->reason = rank_loop.fault != RUN_REASON_NONE ?
                rank_loop.fault : charge_adc_reason(&frame, 50u, adc_status);
            break;
        }
        record_frame(report, &frame);
        if (!input_guard_sample(&input, frame.input_mv, frame.completed_at_ms)) {
            report->reason = (ProgramRunReason)CHARGE_CONTROL_INPUT;
            report->fault_code = error_input_fault(input.fault);
            break;
        }
        now = monotonic_ms();
        feedback = policy_feedback(&frame);
        if (!use_pd) {
            /* Recompute the DC power budget from measured input voltage. */
            if (!input_limits_dc_calculate(max_input_power_w, true,
                                           frame.input_mv, &dc_limits)) {
                report->reason = (ProgramRunReason)CHARGE_CONTROL_INPUT;
                break;
            }
            policy.available_power_mw = dc_limits.available_power_mw;
        } else {
            report->input_supply.limit_valid = true;
            report->input_supply.limit_current_ma = pd_source.limits.max_current_ma;
            report->input_supply.limit_power_w = (uint16_t)(policy.available_power_mw / 1000u);
        }
        ChargeControlDecision decision = charge_control_policy_step(
            &policy, &feedback, now);
        const bool holding = policy.holding_phase != CHARGE_HOLDING_OFF;
        report->elapsed_ms = holding ? policy.completion_elapsed_ms :
                                       now - policy.started_ms;
        report->moved_mah = holding ? policy.completion_mah : policy.moved_mah;
        report->charged_mah = policy.moved_mah;
        if (decision != CHARGE_CONTROL_CONTINUE) {
            if (decision == CHARGE_CONTROL_DONE)
                result = PROGRAM_RUN_DONE;
            else report->reason = (ProgramRunReason)policy.fault;
            break;
        }
        if (holding) {
            const bool was_at_zero = stage.awaiting_first_correction;
            rank_loop.feedback = feedback;
            ProgramRunReason reason = update_holding_stage(&rank_loop, &evidence,
                profile, recovery_profile, &frame, &holding_dwell_started, now);
            if (reason != RUN_REASON_NONE) {
                report->reason = reason;
                break;
            }
            if (was_at_zero && stage.mode == POWER_STAGE_CHARGE &&
                !stage.awaiting_first_correction) {
                first_active_scan = true;
                rank_loop.trace_ranks = true;
            }
        } else if (policy.balance_only) {
            sample = stage_feedback(&frame);
            if (!power_stage_charge_pause(&stage, &sample, now)) {
                report->reason = RUN_REASON_STAGE_UPDATE;
                break;
            }
        } else if (stage.charge_paused) {
            uint16_t restart_control;
            DcPwmMode restart_mode = charge_seed_for_voltage(
                feedback.cell_sum_mv, feedback.input_mv,
                policy.target_current_ma == LITHIUM_LOW_CHARGE_MA,
                &restart_control);
            sample = stage_feedback(&frame);
            if (!power_stage_charge_activate_mode(&stage, profile, restart_mode,
                    restart_control, &sample, now)) {
                report->reason = RUN_REASON_STAGE_UPDATE;
                break;
            }
            policy.control = restart_control;
        }
        report->bleed_mask = 0u;
        if (!holding && cell_feedback && cells > 1u) {
            const uint8_t phase = (uint8_t)(((now - policy.started_ms) / 10u) % 100u);
            const ChargeBalanceOutput balance = balancer_lithium_step(chemistry,
                frame.cell_mv, cells, target_cell_mv, storage, policy.last_charge_ma,
                thermal->temperature_decic, phase);
            if (balance.active_mask && !power_stage_charge_balance(&stage, balance.active_mask, now)) {
                report->reason = RUN_REASON_BALANCER;
                break;
            }
            report->bleed_mask = balance.selected_mask;
        }
        rank_loop.stage_sample = stage_feedback(&frame);
        rank_loop.feedback = feedback;
        fwdgt_feed();
        const uint32_t power_ma = charge_control_power_current_ma(&policy,
                                                                   feedback.pack_mv);
        const bool at_power_limit = power_ma < policy.target_current_ma &&
                                     (uint32_t)policy.requested_ma + 10u >= power_ma;
        const bool ramping = policy.requested_ma + 10u < policy.target_current_ma ||
                             policy.requested_ma > policy.target_current_ma + 10u;
        report->run_current = (RunCurrent){
            .target_ma = holding ? policy.requested_ma : policy.target_current_ma,
            .min_ma = holding ? 0u : lithium_min_charge_current_ma(chemistry),
            .max_ma = holding ? 0u : 10000u,
            .limit = holding ? RUN_LIMIT_HOLDING :
                policy.balance_only ? RUN_LIMIT_BALANCING :
                at_power_limit ? (use_pd ? RUN_LIMIT_PD : RUN_LIMIT_DC) :
                policy.cv ? (cell_feedback ? RUN_LIMIT_CELL_VOLTAGE :
                                             RUN_LIMIT_PACK_VOLTAGE) :
                ramping ? RUN_LIMIT_RAMP : RUN_LIMIT_SETPOINT
        };
        uint16_t new_current_ma = 0u;
        if (ui && ui->update &&
            !ui->update(ui->context, &frame, monotonic_ms(), report, &new_current_ma)) {
            report->reason = RUN_REASON_DISPLAY;
            break;
        }
        if (new_current_ma && charge_control_retarget(&policy, new_current_ma))
            report->live_charge_ma = new_current_ma;
        if (!holding && stage.qualified_current_ma != policy.target_current_ma)
            (void)power_stage_track_current(&stage, policy.target_current_ma,
                frame.unfiltered_current_peak_ma > frame.current_ma ?
                    frame.unfiltered_current_peak_ma : frame.current_ma);
    }

finish:
    report->bleed_mask = 0u;
    const bool disarmed = power_stage_stop(&stage) && board_safe_check();
    source_status_cancel_pd(pd_port, &pd_refresh);
    if (!disarmed) {
        report->reason = RUN_REASON_OFF_FAULT;
        report->fault_code = CHARGER_FAULT_POWER_STAGE;
        return PROGRAM_RUN_FAULT;
    }
    if (*watchdog_started) fwdgt_feed();
    if (result == PROGRAM_RUN_DONE || result == PROGRAM_RUN_STOPPED)
        report->reason = RUN_REASON_NONE;
    return result;
}
