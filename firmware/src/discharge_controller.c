#include "discharge_controller.h"

#include "balancer.h"
#include "control_adc.h"
#include "discharge_control.h"
#include "resistance_math.h"
#include "fan_driver.h"
#include "fwdgt.h"
#include "lcd_keys.h"
#include "monotonic.h"
#include "power_stage.h"
#include "safe_io.h"


static DischargeControlFeedback policy_feedback(const ControlAdcFrame *frame)
{
    const ControlAdcCellStats cells = control_adc_cell_stats(frame);
    return (DischargeControlFeedback){
        .input_mv = frame->input_mv,
        .pack_mv = frame->pack_mv,
        .cell_mv = cells.minimum_mv,
        .other_cell_mv = cells.maximum_mv,
        .cell_sum_mv = cells.sum_mv,
        .cells = frame->cells,
        .current_ma = frame->current_ma,
        .cell_valid = (frame->cell_valid_mask & 1u) != 0u,
        .current_is_discharge =
            frame->current_direction == OUTPUT_CURRENT_DISCHARGE,
        .current_is_charge =
            frame->current_direction == OUTPUT_CURRENT_CHARGE
    };
}

static bool discharge_mux_check(void *context, uint8_t selector)
{
    return power_stage_active_mux_check(context, selector, monotonic_ms());
}

static ControlAdcStatus sample_discharge(DischargeChemistry chemistry,
    uint8_t cells, ControlAdcTapMode taps, PowerStage *active_stage,
    ControlAdcFrame *frame)
{
    if (chemistry == DISCHARGE_CONTROL_NIMH ||
        chemistry == DISCHARGE_CONTROL_NICD)
        return control_adc_sample_pack_only(cells, frame);
    if (chemistry == DISCHARGE_CONTROL_NAION)
        return control_adc_scan_balance_taps(cells, CONTROL_ADC_TAPS_NAION_REQUIRED,
            frame, false, active_stage ? discharge_mux_check : 0, 0, active_stage);
    if (cells == 1u && taps == CONTROL_ADC_TAPS_OPTIONAL)
        return control_adc_scan_balance_taps(cells, taps, frame, false, 0, 0, 0);
    if (cells > 1u)
        return control_adc_scan_balance_taps(cells, taps, frame, false,
            active_stage ? discharge_mux_check : 0, 0, active_stage);
    return control_adc_sample_discharge_lithium_1s(frame);
}

void sample_idle_resistance_baseline(ResistanceBaseline *baseline,
    DischargeChemistry chemistry, uint8_t cells, uint8_t cell_mask)
{
    ControlAdcFrame frame = {0};
    const ControlAdcTapMode taps = cell_mask ? CONTROL_ADC_TAPS_REQUIRED :
                                              CONTROL_ADC_TAPS_ABSENT;
    if (!board_safe_check() || !control_adc_init() ||
        sample_discharge(chemistry, cells, taps, 0, &frame) != CONTROL_ADC_OK ||
        frame.cell_valid_mask != cell_mask) {
        *baseline = (ResistanceBaseline){0};
        return;
    }
    DischargeControlFeedback feedback = policy_feedback(&frame);
    if (discharge_control_rest_reason_for(&feedback, chemistry, cell_mask == 0u) !=
            DISCHARGE_PREFLIGHT_OK) {
        *baseline = (ResistanceBaseline){0};
        return;
    }
    (void)resistance_baseline_update(baseline, &frame);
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
    /* `frame` is invalid and has already hard-disarmed the output. Copy
     * only its diagnostic snapshot, never electrical control feedback. */
    report->adc_value_detail = (uint8_t)frame->value_detail;
    report->adc_value_raw = frame->value_raw;
    report->adc_value_pack_mv = frame->value_pack_mv;
    report->adc_value_cell_mv = frame->value_cell_mv;
}

enum {
    DISCHARGE_SAMPLE_INTERVAL_MS = 10u,
    DISCHARGE_SAMPLE_LATE_MS = 15u
};

enum {
    IR_TARGET_MA = 2000u,
    IR_RAMP_TAPER_MA = 1500u,
    IR_BASELINE_MS = 250u,
    IR_CHARGE_BASELINE_MS = 1000u,
    IR_CHARGE_BASELINE_SETTLE_MS = 200u,
    IR_BASELINE_CONFIRM_MS = 100u,
    IR_BASELINE_CONFIRM_SAMPLES = 4u,
    IR_CHARGE_RISE_TIMEOUT_MS = 1500u,
    IR_PULSE_MAX_MS = 1900u,
    IR_OFF_DWELL_MS = 400u,
    IR_COLLECT_INTERVAL_MS = 10u,
    IR_COLLECT_SAMPLES = 25u,
    IR_MIN_VALID_CURRENT_MA = 666u
};

typedef struct {
    PowerStage *stage;
    DischargeControlPolicy *policy;
    DischargeControlFeedback feedback;
    PowerStageFeedback stage_feedback;
    uint16_t peak_ma;
    ProgramRunReason reason;
    bool tapering;
    bool increased_this_frame;
} ResistanceRamp;

static bool resistance_mux_check(void *context, uint8_t selector)
{
    ResistanceRamp *ramp = context;
    return discharge_mux_check(ramp->stage, selector);
}

static bool apply_discharge_control(PowerStage *stage, uint16_t control,
                                    const PowerStageFeedback *feedback, uint32_t now_ms)
{
    return control == 0u ? power_stage_hold_zero(stage, feedback, now_ms) :
        power_stage_apply(stage, DC_PWM_ZERO_CHANNEL, control, feedback, now_ms);
}

static bool resistance_current_step(void *context, const OutputCurrentSample *current,
                                    uint16_t charge_filtered_ma,
                                    uint16_t discharge_filtered_ma, uint32_t now_ms)
{
    (void)charge_filtered_ma;
    ResistanceRamp *ramp = context;
    if (current->current_ma > ramp->peak_ma) ramp->peak_ma = current->current_ma;
    if ((uint32_t)(now_ms - ramp->stage_feedback.sampled_at_ms) >
            DISCHARGE_CONTROL_SAMPLE_MAX_MS) {
        ramp->reason = RUN_REASON_IR_CURRENT;
        return false;
    }
    if (now_ms == ramp->policy->last_sample_ms) return true;

    /* Use the latest accepted voltages with the fresh current measurement. */
    DischargeControlFeedback feedback = ramp->feedback;
    feedback.current_is_discharge = current->direction == OUTPUT_CURRENT_DISCHARGE;
    feedback.current_is_charge = current->direction == OUTPUT_CURRENT_CHARGE;
    feedback.current_ma = feedback.current_is_discharge ? discharge_filtered_ma : current->current_ma;
    if (feedback.current_is_discharge && feedback.current_ma >= IR_RAMP_TAPER_MA)
        ramp->tapering = true;
    uint16_t control = 0u;
    if (discharge_control_policy_step(ramp->policy, &feedback, now_ms, &control) !=
            DISCHARGE_CONTROL_CONTINUE) {
        ramp->reason = RUN_REASON_IR_CURRENT;
        return false;
    }
    if (control > ramp->stage->control) {
        /* Leave a full scan for the current response near the target. */
        if (ramp->tapering && ramp->increased_this_frame) {
            ramp->policy->control = ramp->stage->control;
            return true;
        }
        ramp->increased_this_frame = true;
    }

    PowerStageFeedback sample = ramp->stage_feedback;
    sample.current_ma = feedback.current_ma;
    sample.sampled_at_ms = now_ms;
    if (!apply_discharge_control(ramp->stage, control, &sample, now_ms)) {
        ramp->reason = RUN_REASON_STAGE_UPDATE;
        return false;
    }
    return true;
}

static void record_resistance_peak(const ControlAdcFrame *frame, uint16_t peak_ma,
                                  uint16_t control)
{
    if (!peak_ma) return;
    const uint32_t sampled_ms = frame->completed_at_ms ? frame->completed_at_ms : monotonic_ms();
    /* This diagnostic phase carries the unsigned peak of the three current ranks. */
    const ControlAdcFrame peak = {
        .input_mv = frame->input_mv, .pack_mv = frame->pack_mv, .cell_mv = {frame->cell_mv[0]},
        .current_ma = peak_ma, .started_at_ms = sampled_ms, .completed_at_ms = sampled_ms
    };
    usb_power_trace_record(DISCHARGE_TRACE_IR_PEAK, &peak, control);
}

ProgramRunResult measure_program_resistance(PowerStage *stage, DcPwmProfile profile,
    FanThermal *thermal,
    DischargeChemistry chemistry,
    uint16_t target_cell_mv, bool cell_feedback, ControlAdcFrame *frame,
    InputVoltageGuard *input, ResistancePurpose purpose,
    const ResistanceBaseline *idle_baseline, ProgramRunReport *report)
{
    const bool before_charge = purpose == RESISTANCE_BEFORE_CHARGE;
    uint32_t began = monotonic_ms();
    const uint32_t ir_started = began;
    uint32_t last_sample = began;
    const uint8_t cells = frame->cells;
    const bool fast_manual = purpose == RESISTANCE_MANUAL && cells > 1u;
    const bool pack_only = !cell_feedback &&
        (before_charge || discharge_uses_lithium_limits(chemistry));
    const ControlAdcTapMode taps = pack_only ? CONTROL_ADC_TAPS_ABSENT :
                                               CONTROL_ADC_TAPS_REQUIRED;
    uint32_t baseline_total = 0u;
    uint32_t baseline_cells_mv[6] = {0};
    uint16_t baseline_count = 0u;
    ProgramRunResult result = PROGRAM_RUN_FAULT;
    const bool settle_ir_baseline = before_charge || cells > 1u;
    const uint32_t baseline_ms = settle_ir_baseline ? IR_CHARGE_BASELINE_MS :
                                                   IR_BASELINE_MS;
    ResistanceBaseline confirmation;
    bool quick = purpose != RESISTANCE_MANUAL &&
                 resistance_baseline_ready(idle_baseline, began);
    if (quick) {
        confirmation = *idle_baseline;
        quick = resistance_baseline_update(&confirmation, frame);
    }
    bool confirmed = false;
    while ((uint32_t)(monotonic_ms() - began) < baseline_ms) {
        uint32_t now = monotonic_ms();
        if ((keys_raw_pressed() & RAW_KEY_PC15) ||
            usb_program_stop_requested()) {
            result = PROGRAM_RUN_STOPPED;
            goto ir_stop;
        }
        if ((uint32_t)(now - last_sample) < DISCHARGE_SAMPLE_INTERVAL_MS)
            continue;
        if ((uint32_t)(now - last_sample) > DISCHARGE_SAMPLE_LATE_MS) {
            report->reason = RUN_REASON_TICK_LATE;
            goto ir_stop;
        }
        if (!fan_check_active(thermal, now, frame->input_mv)) {
            report->reason = RUN_REASON_THERMAL;
            goto ir_stop;
        }
        ControlAdcStatus status = sample_discharge(chemistry, cells, taps, 0, frame);
        if (status != CONTROL_ADC_OK) {
            record_adc_fault(report, frame);
            report->ir_detail = (uint8_t)(10u + (unsigned)status);
            report->reason = RUN_REASON_IR_READING;
            goto ir_stop;
        }
        DischargeControlFeedback feedback = policy_feedback(frame);
        if (feedback.cell_valid != cell_feedback) {
            report->reason = RUN_REASON_CELL_MASK;
            goto ir_stop;
        }
        usb_power_trace_record(before_charge ? CHARGE_TRACE_IR_BASELINE :
                             DISCHARGE_TRACE_IR_BASELINE, frame, 0u);
        record_frame(report, frame);
        if (!input_guard_sample(input, frame->input_mv,
                                              frame->completed_at_ms)) {
            report->reason = (ProgramRunReason)DISCHARGE_CONTROL_FAULT_INPUT;
            report->fault_code = error_input_fault(input->fault);
            goto ir_stop;
        }
        DischargePreflightReason preflight =
            discharge_control_rest_reason_for(&feedback, chemistry, pack_only);
        if (preflight != DISCHARGE_PREFLIGHT_OK) {
            report->ir_detail = (uint8_t)(20u + (unsigned)preflight);
            report->reason = RUN_REASON_IR_READING;
            goto ir_stop;
        }
        if (quick && (now - began >= IR_CHARGE_BASELINE_SETTLE_MS ||
                      !resistance_baseline_update(&confirmation, frame))) {
            quick = false;
            if (settle_ir_baseline) {
                baseline_total = 0u;
                for (unsigned i = 0u; i < cells; ++i) baseline_cells_mv[i] = 0u;
                baseline_count = 0u;
            }
        }
        if (quick || !settle_ir_baseline || now - began >= IR_CHARGE_BASELINE_SETTLE_MS) {
            baseline_total += discharge_control_feedback_mv(&feedback);
            for (unsigned i = 0u; i < cells; ++i)
                baseline_cells_mv[i] += frame->cell_mv[i];
            ++baseline_count;
        }
        last_sample = monotonic_ms();
        fwdgt_feed();
        if (quick && baseline_count >= IR_BASELINE_CONFIRM_SAMPLES &&
            last_sample - began >= IR_BASELINE_CONFIRM_MS) {
            confirmed = true;
            break;
        }
    }
    if (!confirmed && baseline_count < 10u) {
        report->ir_detail = 40u;
        report->reason = RUN_REASON_IR_READING;
        goto ir_stop;
    }
    const uint16_t unloaded_pack_mv = frame->pack_mv;

    DischargeStageConfig proof = {
        .input = input,
        .target_current_ma = IR_TARGET_MA,
        .chemistry = chemistry,
        .cells = cells,
        .measuring_ir = true
    };
    uint32_t now = monotonic_ms();
    if (!power_stage_qualify_discharge(stage, &proof, now)) {
        report->reason = RUN_REASON_STAGE_QUALIFY;
        goto ir_stop;
    }
    PowerStageFeedback stage_sample = stage_feedback(frame);
    const uint16_t seed = (before_charge || cells > 1u) &&
        frame->pack_mv < 16000u ? 100u :
                          DISCHARGE_CONTROL_INITIAL_CONTROL;
    if (!power_stage_begin(stage, POWER_STAGE_DISCHARGE, profile,
                           DC_PWM_ZERO_CHANNEL, seed,
                           &stage_sample, now)) {
        report->reason = RUN_REASON_STAGE_BEGIN;
        goto ir_stop;
    }
    DischargeControlPolicy ir_policy;
    uint32_t pulse_started = monotonic_ms();
    discharge_control_policy_start_for(&ir_policy, pulse_started, IR_TARGET_MA,
                                        target_cell_mv, chemistry, cell_feedback);
    ir_policy.control = seed;
    ir_policy.measuring_ir = true;
    ResistanceRamp ramp = {
        .stage = stage, .policy = &ir_policy,
        .feedback = policy_feedback(frame), .stage_feedback = stage_sample
    };
    uint32_t loaded_total = 0u;
    uint32_t loaded_cells_mv[6] = {0};
    uint32_t current_total = 0u;
    uint32_t last_collect = pulse_started;
    uint32_t last_trace = pulse_started - DISCHARGE_SAMPLE_INTERVAL_MS;
    uint8_t collected = 0u;
    uint8_t settled_frames = 0u;
    bool loaded = !before_charge && cells == 1u;
    while ((uint32_t)(monotonic_ms() - pulse_started) < IR_PULSE_MAX_MS &&
           collected < IR_COLLECT_SAMPLES) {
        now = monotonic_ms();
        if ((keys_raw_pressed() & RAW_KEY_PC15) ||
            usb_program_stop_requested()) {
            result = PROGRAM_RUN_STOPPED;
            goto ir_stop;
        }
        if (now == ir_policy.last_sample_ms) continue;
        if (!fan_check_active(thermal, now, frame->input_mv)) {
            report->reason = RUN_REASON_THERMAL;
            goto ir_stop;
        }
        const bool ramp_frame = fast_manual && !loaded;
        ramp.peak_ma = 0u;
        ramp.increased_this_frame = false;
        ControlAdcStatus status = ramp_frame ?
            control_adc_scan_balance_taps(cells, taps, frame, false, resistance_mux_check,
                                          resistance_current_step, &ramp) :
            sample_discharge(chemistry, cells, taps, stage, frame);
        if (status != CONTROL_ADC_OK) {
            if (ramp_frame) record_resistance_peak(frame, ramp.peak_ma, stage->control);
            record_adc_fault(report, frame);
            report->ir_detail = (uint8_t)(50u + (unsigned)status);
            report->reason = ramp.reason ? ramp.reason : RUN_REASON_IR_READING;
            goto ir_stop;
        }
        record_frame(report, frame);
        if ((uint32_t)(frame->completed_at_ms - last_trace) >=
                DISCHARGE_SAMPLE_INTERVAL_MS) {
            usb_power_trace_record(before_charge ? CHARGE_TRACE_IR_PULSE :
                             DISCHARGE_TRACE_IR_PULSE, frame,
                                       stage->control);
            last_trace = frame->completed_at_ms;
        }
        if (fast_manual)
            record_resistance_peak(frame, frame->unfiltered_current_peak_ma, stage->control);
        if (!input_guard_sample(input, frame->input_mv,
                                              frame->completed_at_ms)) {
            report->reason = (ProgramRunReason)DISCHARGE_CONTROL_FAULT_INPUT;
            report->fault_code = error_input_fault(input->fault);
            goto ir_stop;
        }
        now = monotonic_ms();
        DischargeControlFeedback feedback = policy_feedback(frame);
        const uint32_t elapsed = now - pulse_started;
        if (ramp_frame) {
            DischargeControlFault voltage = discharge_control_voltage_fault(&ir_policy, &feedback);
            if (voltage != DISCHARGE_CONTROL_FAULT_NO_FAULT) {
                report->reason = (ProgramRunReason)voltage;
                goto ir_stop;
            }
            ramp.feedback = feedback;
            ramp.stage_feedback = stage_feedback(frame);
            const bool at_target = feedback.current_is_discharge &&
                (uint32_t)feedback.current_ma + 10u >= IR_TARGET_MA &&
                feedback.current_ma <= IR_TARGET_MA + DISCHARGE_CONTROL_OVERCURRENT_MARGIN_MA;
            settled_frames = at_target ? (uint8_t)(settled_frames + 1u) : 0u;
            loaded = settled_frames >= 2u || elapsed >= IR_CHARGE_RISE_TIMEOUT_MS;
        } else {
            if (now == ir_policy.last_sample_ms) continue;
            uint16_t next_control = 0u;
            if (discharge_control_policy_step(&ir_policy, &feedback, now, &next_control) !=
                    DISCHARGE_CONTROL_CONTINUE) {
                report->reason = RUN_REASON_IR_CURRENT;
                goto ir_stop;
            }
            stage_sample = stage_feedback(frame);
            if (!apply_discharge_control(stage, next_control, &stage_sample, now)) {
                report->reason = RUN_REASON_STAGE_UPDATE;
                goto ir_stop;
            }
            if ((before_charge || cells > 1u) &&
                ((feedback.current_is_discharge && feedback.current_ma >= IR_TARGET_MA) ||
                 elapsed >= IR_CHARGE_RISE_TIMEOUT_MS)) loaded = true;
        }
        /* Each resistance sample must use voltages and current taken at a single PWM setting. */
        if (loaded && !ramp_frame && frame->current_direction == OUTPUT_CURRENT_DISCHARGE &&
            frame->current_ma >= IR_MIN_VALID_CURRENT_MA &&
            (uint32_t)(now - last_collect) >= IR_COLLECT_INTERVAL_MS) {
            loaded_total += discharge_control_feedback_mv(&feedback);
            for (unsigned i = 0u; i < cells; ++i)
                loaded_cells_mv[i] += frame->cell_mv[i];
            current_total += frame->current_ma;
            ++collected;
            last_collect = now;
        }
        fwdgt_feed();
    }
    if (!power_stage_stop(stage) || !board_safe_check()) {
        report->reason = RUN_REASON_OFF_FAULT;
        report->fault_code = CHARGER_FAULT_POWER_STAGE;
        return PROGRAM_RUN_FAULT;
    }
    if (collected != IR_COLLECT_SAMPLES ||
        current_total / IR_COLLECT_SAMPLES <= IR_MIN_VALID_CURRENT_MA) {
        report->reason = RUN_REASON_IR_CURRENT;
        return PROGRAM_RUN_FAULT;
    }
    if (cells == 1u || pack_only) {
        if (!calculate_pulse_resistance(baseline_total / baseline_count,
                loaded_total, current_total, IR_COLLECT_SAMPLES, cells,
                &report->ir_cell_mohm)) {
            report->ir_detail = 71u;
            report->reason = RUN_REASON_IR_READING;
            return PROGRAM_RUN_FAULT;
        }
        if (cell_feedback) {
            report->ir_cell_mask = 1u;
            report->ir_cells_mohm[0] = report->ir_cell_mohm;
        }
    } else {
        for (unsigned i = 0u; i < cells; ++i) {
            if (!calculate_pulse_resistance(baseline_cells_mv[i] / baseline_count,
                    loaded_cells_mv[i], current_total, IR_COLLECT_SAMPLES, 1u,
                    &report->ir_cells_mohm[i])) continue;
            report->ir_cell_mask |= (uint8_t)(1u << i);
            report->ir_cell_mohm += report->ir_cells_mohm[i];
        }
    }
    report->ir_valid = pack_only ||
        report->ir_cell_mask == (uint8_t)((1u << cells) - 1u);
    if (purpose == RESISTANCE_MANUAL) {
        /* Track the pack using its unloaded voltage from before the pulse. */
        report->ir_pack_reference_mv = unloaded_pack_mv;
        return PROGRAM_RUN_DONE;
    }
    if (!power_stage_enter_idle(stage)) {
        report->reason = RUN_REASON_IR_DWELL;
        return PROGRAM_RUN_FAULT;
    }
    if (before_charge) return PROGRAM_RUN_DONE;
    began = monotonic_ms();
    last_sample = began;
    while ((uint32_t)(monotonic_ms() - began) < IR_OFF_DWELL_MS) {
        now = monotonic_ms();
        if ((keys_raw_pressed() & RAW_KEY_PC15) ||
            usb_program_stop_requested()) {
            result = PROGRAM_RUN_STOPPED;
            goto ir_stop;
        }
        if ((uint32_t)(now - last_sample) < DISCHARGE_SAMPLE_INTERVAL_MS)
            continue;
        if ((uint32_t)(now - last_sample) > DISCHARGE_SAMPLE_LATE_MS) {
            report->reason = RUN_REASON_IR_DWELL;
            goto ir_stop;
        }
        if (!fan_check_active(thermal, now, frame->input_mv)) {
            report->reason = RUN_REASON_THERMAL;
            goto ir_stop;
        }
        if (sample_discharge(chemistry, cells, taps, 0, frame) != CONTROL_ADC_OK) {
            record_adc_fault(report, frame);
            report->reason = RUN_REASON_IR_DWELL;
            goto ir_stop;
        }
        if ((frame->cell_valid_mask != 0u) != cell_feedback) {
            report->reason = RUN_REASON_CELL_MASK;
            goto ir_stop;
        }
        usb_power_trace_record(DISCHARGE_TRACE_IR_RECOVERY, frame, 0u);
        if (!input_guard_sample(input, frame->input_mv,
                                              frame->completed_at_ms)) {
            record_frame(report, frame);
            report->reason = (ProgramRunReason)DISCHARGE_CONTROL_FAULT_INPUT;
            report->fault_code = error_input_fault(input->fault);
            goto ir_stop;
        }
        last_sample = monotonic_ms();
        fwdgt_feed();
    }
    DischargeControlFeedback final_feedback = policy_feedback(frame);
    if (discharge_control_rest_reason_for(&final_feedback, chemistry, pack_only) !=
        DISCHARGE_PREFLIGHT_OK) {
        report->reason = RUN_REASON_IR_DWELL;
        goto ir_stop;
    }
    report->ir_pack_reference_mv = frame->pack_mv;
    return PROGRAM_RUN_DONE;

ir_stop:
    report->elapsed_ms = monotonic_ms() - ir_started;
    report->ir_valid = false;
    if (!power_stage_stop(stage) || !board_safe_check()) {
        report->reason = RUN_REASON_OFF_FAULT;
        report->fault_code = CHARGER_FAULT_POWER_STAGE;
        return PROGRAM_RUN_FAULT;
    }
    if (result == PROGRAM_RUN_STOPPED)
        report->reason = RUN_REASON_NONE;
    return result;
}

static LithiumFault storage_direction_from_frame(const ControlAdcFrame *frame,
    uint16_t target_mv, LithiumDirection *direction)
{
    const ControlAdcCellStats cells = control_adc_cell_stats(frame);
    const uint16_t minimum_mv = frame->cell_valid_mask ? cells.minimum_mv :
                                                        frame->pack_mv;
    const uint16_t maximum_mv = frame->cell_valid_mask ? cells.maximum_mv :
                                                        frame->pack_mv;
    return lithium_storage_direction(minimum_mv, maximum_mv, target_mv, direction);
}

bool confirm_storage_direction(const ControlAdcFrame *frame,
    uint16_t target_mv, LithiumDirection expected, ProgramRunResult *result,
    ProgramRunReport *report)
{
    LithiumDirection direction;
    if (storage_direction_from_frame(frame, target_mv, &direction) !=
        LITHIUM_NO_FAULT) {
        report->reason = RUN_REASON_STORAGE_SPREAD;
        return false;
    }
    if (direction == expected) return true;
    if (direction == LITHIUM_OUTPUT_OFF) {
        report->capacity_valid = true;
        *result = PROGRAM_RUN_DONE;
    } else report->reason = RUN_REASON_TARGET;
    return false;
}

ProgramRunResult select_storage_direction(bool hardware_time, bool watchdog_started,
    DischargeChemistry chemistry, uint8_t cells, uint16_t target_mv,
    LithiumDirection *direction,
    ProgramRunReport *report)
{
    *direction = LITHIUM_OUTPUT_OFF;
    usb_power_trace_reset(false);
    if (!hardware_time) {
        report->reason = RUN_REASON_CLOCK;
        return PROGRAM_RUN_REJECTED;
    }
    if (!board_safe_check() || !control_adc_init()) {
        report->reason = RUN_REASON_ADC_INIT;
        return PROGRAM_RUN_REJECTED;
    }
    /* Wait for an unloaded reading before choosing the Storage direction. */
    const uint32_t began = monotonic_ms();
    while ((uint32_t)(monotonic_ms() - began) < 250u) {
        if ((keys_raw_pressed() & RAW_KEY_PC15) ||
            usb_program_stop_requested()) return PROGRAM_RUN_STOPPED;
        if (watchdog_started) fwdgt_feed();
    }
    ControlAdcFrame frame = {0};
    ControlAdcStatus status = sample_discharge(chemistry,
        cells, CONTROL_ADC_TAPS_OPTIONAL, 0, &frame);
    if (status != CONTROL_ADC_OK) {
        record_adc_fault(report, &frame);
        report->reason = (ProgramRunReason)(20u + (unsigned)status);
        return PROGRAM_RUN_REJECTED;
    }
    record_frame(report, &frame);
    usb_power_trace_record(DISCHARGE_TRACE_PREFLIGHT, &frame, 0u);
    DischargeControlFeedback feedback = policy_feedback(&frame);
    if (cells > 1u && !feedback.cell_valid) {
        report->reason = RUN_REASON_BALANCE_CONNECTION;
        return PROGRAM_RUN_REJECTED;
    }
    DischargePreflightReason preflight = discharge_control_preflight_reason_for(
        &feedback, chemistry);
    if (preflight != DISCHARGE_PREFLIGHT_OK) {
        report->reason = (ProgramRunReason)preflight;
        return PROGRAM_RUN_REJECTED;
    }
    if (storage_direction_from_frame(&frame, target_mv, direction) !=
        LITHIUM_NO_FAULT) {
        report->reason = RUN_REASON_STORAGE_SPREAD;
        return PROGRAM_RUN_REJECTED;
    }
    report->capacity_valid = true;
    return PROGRAM_RUN_DONE;
}

ProgramRunResult run_discharge_program(bool hardware_time,
    bool *watchdog_started, FanThermal *thermal,
    DischargeChemistry chemistry,
    uint8_t cells, uint16_t target_cell_mv, uint16_t target_current_ma, bool storage,
    bool resistance_only,
    uint8_t input_source, uint16_t min_input_mv, ProgramRunLimits limits,
    const ResistanceBaseline *idle_baseline,
    const ProgramRunUi *ui, ProgramRunReport *report)
{
    PowerStage stage = {0};
    ProgramRunResult result = PROGRAM_RUN_REJECTED;
    uint32_t now = monotonic_ms();
    if (!report) return PROGRAM_RUN_REJECTED;
    *report = (ProgramRunReport){0};
    if (resistance_only && (storage || chemistry == DISCHARGE_CONTROL_NAION ||
                            !discharge_uses_lithium_limits(chemistry))) {
        report->reason = RUN_REASON_MODE;
        return PROGRAM_RUN_REJECTED;
    }
    usb_power_trace_reset(false);
    InputVoltageGuard input = {0};
    DischargeStageConfig evidence = {
        .input = &input,
        .target_current_ma = target_current_ma,
        .chemistry = chemistry,
        .cells = cells
    };
    if (!hardware_time || !watchdog_started) {
        report->reason = RUN_REASON_CLOCK;
        return result;
    }
    if (!thermal || !thermal->sample_valid || thermal->hot_or_fault ||
        thermal->temperature_decic > 600 ||
        (uint32_t)(now - thermal->last_sample_ms) > 1500u) {
        report->reason = RUN_REASON_THERMAL;
        return result;
    }
    if (!cells || (discharge_uses_lithium_limits(chemistry) ?
                   cells > 6u : cells > 15u)) {
        report->reason = RUN_REASON_MODE;
        return result;
    }
    if (!resistance_only &&
        !discharge_control_program_target_valid(chemistry, target_cell_mv, storage)) {
        report->reason = RUN_REASON_TARGET;
        return result;
    }
    if (!discharge_control_target_valid(target_current_ma)) {
        report->reason = RUN_REASON_MODE;
        return result;
    }
    const uint8_t pressed = keys_raw_pressed();
    if (pressed != 0u && !(resistance_only && pressed == RAW_KEY_PC14)) {
        report->reason = RUN_REASON_KEY;
        return result;
    }
    if (!board_safe_check()) {
        report->reason = RUN_REASON_SAFE_STATE;
        return result;
    }

    power_stage_reset(&stage);
    if (power_stage_mode(&stage) != POWER_STAGE_HARD_OFF) {
        report->reason = RUN_REASON_SAFE_STATE;
        goto finish;
    }
    if (!control_adc_init()) {
        report->reason = RUN_REASON_ADC_INIT;
        goto finish;
    }
    ControlAdcFrame frame = {0};
    const bool allow_pack_only = !storage && !resistance_only &&
                                 chemistry != DISCHARGE_CONTROL_NAION;
    ControlAdcStatus adc_status = sample_discharge(chemistry, cells,
        allow_pack_only ? CONTROL_ADC_TAPS_OPTIONAL : CONTROL_ADC_TAPS_REQUIRED,
        0, &frame);
    if (adc_status != CONTROL_ADC_OK) {
        record_adc_fault(report, &frame);
        report->reason = (ProgramRunReason)(20u + (unsigned)adc_status);
        goto finish;
    }
    record_frame(report, &frame);
    usb_power_trace_record(DISCHARGE_TRACE_PREFLIGHT, &frame, 0u);
    DischargeControlFeedback feedback = policy_feedback(&frame);
    const bool cell_feedback = feedback.cell_valid;
    const bool balance_discharge = cell_feedback && cells >= 2u &&
        cells <= BALANCER_MAX_CELLS && (unsigned)chemistry <= DISCHARGE_CONTROL_LIHV;
    evidence.cell_feedback = balance_discharge;
    const ControlAdcTapMode taps = cell_feedback ? CONTROL_ADC_TAPS_REQUIRED :
                                                   CONTROL_ADC_TAPS_ABSENT;
    uint16_t input_floor_mv = input_guard_minimum(input_source, min_input_mv,
                                                 frame.input_mv);
    if (!input_guard_start(&input, frame.input_mv, input_floor_mv,
                                         frame.completed_at_ms)) {
        report->reason = (ProgramRunReason)DISCHARGE_PREFLIGHT_INPUT;
        report->fault_code = input.fault == INPUT_GUARD_HIGH ? CHARGER_FAULT_INPUT_MAXIMUM :
            input_floor_mv > INPUT_GUARD_MIN_MV ? CHARGER_FAULT_INPUT_MINIMUM : CHARGER_FAULT_INPUT_LOW;
        goto finish;
    }
    DischargePreflightReason preflight =
        discharge_control_rest_reason_for(&feedback, chemistry, allow_pack_only);
    if (preflight != DISCHARGE_PREFLIGHT_OK) {
        report->reason = (ProgramRunReason)preflight;
        goto finish;
    }
    if (storage && !confirm_storage_direction(&frame, target_cell_mv,
            LITHIUM_OUTPUT_DISCHARGE, &result, report)) goto finish;
    /* Allow a multi-cell OUT-only run to reach taper even if OUT is already
     * below the target. */
    if (!resistance_only && !storage &&
        discharge_control_feedback_mv(&feedback) <=
            (cell_feedback ? target_cell_mv :
             (uint32_t)target_cell_mv * cells)) {
        report->reason = RUN_REASON_TARGET;
        goto finish;
    }
    if (!power_stage_enter_idle(&stage)) {
        report->reason = RUN_REASON_IDLE;
        goto finish;
    }
    DcPwmProfile profile = {0};
    if (!dc_pwm_profile(1u, &profile)) {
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
    adc_status = sample_discharge(chemistry, cells, taps, 0, &frame);
    if (adc_status != CONTROL_ADC_OK) {
        record_adc_fault(report, &frame);
        report->reason = (ProgramRunReason)(30u + (unsigned)adc_status);
        goto finish;
    }
    record_frame(report, &frame);
    usb_power_trace_record(DISCHARGE_TRACE_PREFLIGHT, &frame, 0u);
    if (!input_guard_sample(&input, frame.input_mv,
                                          frame.completed_at_ms)) {
        report->reason = (ProgramRunReason)DISCHARGE_PREFLIGHT_INPUT;
        report->fault_code = error_input_fault(input.fault);
        goto finish;
    }
    feedback = policy_feedback(&frame);
    if (feedback.cell_valid != cell_feedback) {
        report->reason = RUN_REASON_CELL_MASK;
        goto finish;
    }
    preflight = discharge_control_rest_reason_for(&feedback, chemistry,
                                                    allow_pack_only);
    if (preflight != DISCHARGE_PREFLIGHT_OK) {
        report->reason = (ProgramRunReason)preflight;
        goto finish;
    }
    if (discharge_uses_lithium_limits(chemistry) &&
        chemistry != DISCHARGE_CONTROL_NAION) {
        const ResistancePurpose purpose = resistance_only ? RESISTANCE_MANUAL :
                                                          RESISTANCE_BEFORE_DISCHARGE;
        ProgramRunResult ir_result = measure_program_resistance(&stage, profile, thermal, chemistry,
                                               target_cell_mv, cell_feedback,
                                               &frame, &input, purpose, idle_baseline, report);
        if (resistance_only || ir_result != PROGRAM_RUN_DONE) {
            result = ir_result;
            goto finish;
        }
        record_frame(report, &frame);
    }
    if (storage && !confirm_storage_direction(&frame, target_cell_mv,
            LITHIUM_OUTPUT_DISCHARGE, &result, report)) goto finish;
    now = monotonic_ms();
    if (!power_stage_qualify_discharge(&stage, &evidence, now)) {
        report->reason = RUN_REASON_STAGE_QUALIFY;
        goto finish;
    }
    PowerStageFeedback stage_sample = stage_feedback(&frame);
    now = monotonic_ms();
    if (keys_raw_pressed() != 0u) {
        report->reason = RUN_REASON_KEY;
        goto finish;
    }
    if (!power_stage_begin(&stage, POWER_STAGE_DISCHARGE, profile,
            DC_PWM_ZERO_CHANNEL, DISCHARGE_CONTROL_INITIAL_CONTROL,
            &stage_sample, now)) {
        report->reason = RUN_REASON_STAGE_BEGIN;
        result = PROGRAM_RUN_FAULT;
        goto finish;
    }

    DischargeControlPolicy policy;
    discharge_control_policy_start_for(&policy, monotonic_ms(),
        target_current_ma, target_cell_mv, chemistry, cell_feedback);
    policy.storage = storage;
    policy.time_limit_ms = limits.time_ms;
    policy.capacity_limit_mah = limits.capacity_mah;
    DischargeBalancer balance = {.off_steps = 90u};
    uint16_t balance_estimated_ma = 0u;
    uint32_t balance_started_ms = 0u;
    report->capacity_valid = true;
    result = PROGRAM_RUN_FAULT;
    report->reason = RUN_REASON_RUNNING;
    for (;;) {
        const uint8_t keys = keys_raw_pressed();
        if (program_enter_stop_requested(keys) || usb_program_stop_requested()) {
            result = PROGRAM_RUN_STOPPED;
            report->reason = RUN_REASON_NONE;
            break;
        }
        now = monotonic_ms();
        report->elapsed_ms = now - policy.started_ms;
        const uint32_t elapsed_ms = now - policy.last_sample_ms;
        if (elapsed_ms < DISCHARGE_SAMPLE_INTERVAL_MS) {
            if (program_run_poll_ui(ui, keys, now, DISCHARGE_SAMPLE_INTERVAL_MS - elapsed_ms))
                continue;
            report->reason = RUN_REASON_DISPLAY;
            break;
        }
        if (elapsed_ms > DISCHARGE_SAMPLE_LATE_MS) {
            report->reason = RUN_REASON_TICK_LATE;
            break;
        }
        if (!fan_check_active(thermal, now, frame.input_mv)) {
            report->reason = RUN_REASON_THERMAL;
            break;
        }
        uint32_t balance_area = 0u;
        if (stage.balance_mask) {
            now = monotonic_ms();
            /* Read the tap voltages with the bleed resistors off. */
            if (!power_stage_discharge_balance(&stage, 0u, now)) {
                report->reason = RUN_REASON_BALANCER;
                break;
            }
            balance_area = (uint32_t)balance_estimated_ma *
                           (now - balance_started_ms);
        }
        adc_status = sample_discharge(chemistry, cells, taps, &stage, &frame);
        if (adc_status != CONTROL_ADC_OK) {
            record_adc_fault(report, &frame);
            report->reason = (ProgramRunReason)(50u + (unsigned)adc_status);
            break;
        }
        record_frame(report, &frame);
        usb_power_trace_record(DISCHARGE_TRACE_RUNNING, &frame,
                                   stage.control);
        now = monotonic_ms();
        report->elapsed_ms = now - policy.started_ms;
        if (!input_guard_sample(&input, frame.input_mv,
                                              frame.completed_at_ms)) {
            report->reason = (ProgramRunReason)DISCHARGE_CONTROL_FAULT_INPUT;
            report->fault_code = error_input_fault(input.fault);
            break;
        }
        uint16_t next_control = 0u;
        feedback = policy_feedback(&frame);
        feedback.balance_area_ma_ms = balance_area;
        DischargeControlDecision decision =
            discharge_control_policy_step(&policy, &feedback, now,
                                            &next_control);
        report->moved_mah = policy.moved_mah;
        report->discharged_mah = policy.moved_mah;
        if (decision != DISCHARGE_CONTROL_CONTINUE) {
            if (decision == DISCHARGE_CONTROL_DONE)
                result = PROGRAM_RUN_DONE;
            else report->reason = (ProgramRunReason)policy.fault;
            break;
        }
        stage_sample = stage_feedback(&frame);
        bool stage_updated = next_control == 0u ?
            power_stage_hold_zero(&stage, &stage_sample, now) :
            power_stage_apply(&stage, DC_PWM_ZERO_CHANNEL, next_control,
                              &stage_sample, now);
        if (!stage_updated) {
            report->reason = RUN_REASON_STAGE_UPDATE;
            break;
        }
        fwdgt_feed();
        const uint16_t goal_ma = policy.live_target_ma ?
                                 policy.live_target_ma : policy.target_ma;
        const uint32_t power_ma = discharge_control_power_current_ma(frame.pack_mv);
        if (balance_discharge && next_control != 0u &&
            frame.cell_valid_mask == (1u << cells) - 1u) {
            const DischargeBalanceTarget target = {
                .target_cell_mv = target_cell_mv,
                .requested_ma = goal_ma,
                .main_limit_ma = power_ma < goal_ma ? (uint16_t)power_ma : goal_ma,
                .main_measured_ma = feedback.current_is_discharge ? frame.current_ma : 0u,
                .temperature_decic = thermal->temperature_decic,
                .taper = policy.finishing
            };
            const DischargeBalanceOutput output = balancer_discharge_step(
                &balance, frame.cell_mv, cells, target, now - policy.started_ms);
            if (output.mask) {
                if (!power_stage_discharge_balance(&stage, output.mask, now)) {
                    report->reason = RUN_REASON_BALANCER;
                    break;
                }
                balance_started_ms = monotonic_ms();
                balance_estimated_ma = output.estimated_ma;
            }
        }
        report->run_current = (RunCurrent){
            .target_ma = goal_ma, .min_ma = DISCHARGE_CONTROL_TARGET_MA,
            .max_ma = DISCHARGE_CONTROL_MAX_TARGET_MA,
            .limit = policy.finishing ?
                (cell_feedback ? RUN_LIMIT_CELL_VOLTAGE : RUN_LIMIT_PACK_VOLTAGE) :
                power_ma < goal_ma && policy.requested_ma >= power_ma ?
                    RUN_LIMIT_DISCHARGE_POWER :
                policy.requested_ma != goal_ma ? RUN_LIMIT_RAMP : RUN_LIMIT_SETPOINT
        };
        uint16_t new_current_ma = 0u;
        if (ui && ui->update &&
            !ui->update(ui->context, &frame, monotonic_ms(), report, &new_current_ma)) {
            report->reason = RUN_REASON_DISPLAY;
            break;
        }
        if (discharge_control_target_valid(new_current_ma)) {
            policy.live_target_ma = new_current_ma;
            report->live_discharge_ma = new_current_ma;
        }
        if (policy.live_target_ma && policy.live_target_ma != policy.target_ma &&
            policy.requested_ma <= policy.live_target_ma &&
            power_stage_track_current(&stage, policy.live_target_ma, frame.current_ma))
            policy.target_ma = policy.live_target_ma;
    }

finish:
    if (!power_stage_stop(&stage) || !board_safe_check()) {
        report->reason = RUN_REASON_OFF_FAULT;
        report->fault_code = CHARGER_FAULT_POWER_STAGE;
        return PROGRAM_RUN_FAULT;
    }
    if (*watchdog_started) fwdgt_feed();
    if (result == PROGRAM_RUN_DONE || result == PROGRAM_RUN_STOPPED)
        report->reason = RUN_REASON_NONE;
    return result;
}
