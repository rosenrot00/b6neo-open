#include "balance_only.h"

#include "balancer.h"
#include "fan_driver.h"
#include "fwdgt.h"
#include "lcd_keys.h"
#include "monotonic.h"
#include "safe_io.h"

enum { BLEED_MS = 25u, REST_MS = 5u, DONE_SAMPLES = 5u };

typedef enum {
    BALANCE_WINDOW_ELAPSED,
    BALANCE_WINDOW_STOPPED,
    BALANCE_WINDOW_UI_ERROR
} BalanceWindowResult;

static BalanceWindowResult wait_for_balance_window(uint32_t interval_ms,
                                                  const ProgramRunUi *ui)
{
    const uint32_t started = monotonic_ms();
    for (;;) {
        const uint8_t keys = keys_raw_pressed();
        if (program_enter_stop_requested(keys) || usb_program_stop_requested())
            return BALANCE_WINDOW_STOPPED;
        const uint32_t now = monotonic_ms();
        const uint32_t elapsed_ms = now - started;
        if (elapsed_ms >= interval_ms) return BALANCE_WINDOW_ELAPSED;
        if (!program_run_poll_ui(ui, keys, now, interval_ms - elapsed_ms))
            return BALANCE_WINDOW_UI_ERROR;
    }
}

static ChargerFault sample_balance_cells(uint8_t cells, ControlAdcTapMode taps,
                                         ControlAdcFrame *frame)
{
    if (control_adc_scan_balance_taps(cells, taps,
            frame, false, 0, 0, 0) == CONTROL_ADC_OK)
        return CHARGER_FAULT_NONE;
    if (frame->status == CONTROL_ADC_MUX_UNSAFE)
        return CHARGER_FAULT_POWER_STAGE;
    if (frame->value_detail == CONTROL_ADC_VALUE_TAP_MASK ||
        (frame->value_detail >= CONTROL_ADC_VALUE_CELL1 &&
         frame->value_detail <= CONTROL_ADC_VALUE_CELL6)) return CHARGER_FAULT_BALANCE;
    if (frame->value_detail == CONTROL_ADC_VALUE_INPUT)
        return CHARGER_FAULT_INPUT_LOW;
    return CHARGER_FAULT_MEASUREMENT;
}

ProgramRunResult run_balance_only(bool hardware_time, bool *watchdog_started,
    FanThermal *thermal, LithiumChemistry chemistry,
    InputSample supply, uint8_t input_source,
    uint16_t min_input_mv, uint32_t time_limit_ms,
    const ProgramRunUi *ui, ProgramRunReport *report)
{
    *report = (ProgramRunReport){.input_supply = supply};
    const uint32_t started = monotonic_ms();
    ProgramRunResult result = PROGRAM_RUN_REJECTED;
    uint8_t cells = 0u;
    uint8_t settled = 0u;
    uint32_t last_sample_ms = started;
    uint32_t bleed_ma_ms = 0u;
    uint32_t pulse_ms = 0u;
    InputVoltageGuard input = {0};
    ControlAdcFrame frame = {0};
    const ControlAdcTapMode taps = chemistry == LITHIUM_NAION ?
        CONTROL_ADC_TAPS_BALANCE_ONLY_NAION : CONTROL_ADC_TAPS_BALANCE_ONLY;

    if (!hardware_time || !board_safe_check() || !control_adc_init()) {
        report->fault_code = CHARGER_FAULT_MEASUREMENT;
        goto finish;
    }
    if (!*watchdog_started && !fwdgt_start()) {
        report->fault_code = CHARGER_FAULT_POWER_STAGE;
        goto finish;
    }
    *watchdog_started = true;
    fwdgt_feed();

    for (;;) {
        /* Draw and poll navigation with the bleed switches off. */
        const BalanceWindowResult rest = wait_for_balance_window(REST_MS, ui);
        if (rest == BALANCE_WINDOW_UI_ERROR) {
            report->fault_code = CHARGER_FAULT_MEASUREMENT;
            result = PROGRAM_RUN_FAULT;
            break;
        }
        if (rest == BALANCE_WINDOW_STOPPED) {
            result = PROGRAM_RUN_STOPPED;
            break;
        }
        report->fault_code = sample_balance_cells(cells, taps, &frame);
        if (report->fault_code) break;
        cells = frame.cells;

        const uint32_t now = monotonic_ms();
        report->elapsed_ms = now - started;
        report->input_mv = frame.input_mv;
        report->pack_mv = frame.pack_mv;
        report->cell_mv = frame.cell_mv[0];
        const bool input_ok = input.reference_mv
            ? input_guard_sample(&input, frame.input_mv, now)
            : input_guard_start(&input, frame.input_mv,
                input_guard_minimum(input_source, min_input_mv, frame.input_mv), now);
        if (!input_ok) {
            report->fault_code = error_input_fault(input.fault);
            break;
        }
        if (!fan_check_active(thermal, now, frame.input_mv)) {
            report->fault_code = CHARGER_FAULT_TEMPERATURE;
            break;
        }
        if (time_limit_ms && report->elapsed_ms >= time_limit_ms) {
            report->fault_code = CHARGER_FAULT_TIME;
            break;
        }
        uint8_t mask;
        report->fault_code = balancer_only_mask(chemistry, frame.unfiltered_cell_mv, cells,
            frame.cell_valid_mask, report->bleed_mask, &mask);
        if (report->fault_code) break;

        report->balance_pulse_mask = pulse_ms ? report->bleed_mask : 0u;
        report->bleed_mask = mask;
        /* Average the last pulse over the full cycle, including the off time. */
        const uint32_t cycle_ms = now - last_sample_ms;
        report->balance_pulse_ms = (uint8_t)(pulse_ms > UINT8_MAX ? UINT8_MAX : pulse_ms);
        report->balance_cycle_ms = (uint8_t)(cycle_ms > UINT8_MAX ? UINT8_MAX : cycle_ms);
        report->average_bleed_ma = cycle_ms ?
            (uint16_t)((bleed_ma_ms + cycle_ms / 2u) / cycle_ms) : 0u;
        last_sample_ms = now;
        bleed_ma_ms = 0u;
        pulse_ms = 0u;
        uint16_t ignored_current = 0u;
        if (ui && ui->update &&
            !ui->update(ui->context, &frame, now, report, &ignored_current)) {
            report->fault_code = CHARGER_FAULT_MEASUREMENT;
            break;
        }
        fwdgt_feed();

        if (!mask) {
            if (++settled == DONE_SAMPLES) {
                result = PROGRAM_RUN_DONE;
                break;
            }
            continue;
        }
        if (program_enter_stop_requested(keys_raw_pressed()) ||
            usb_program_stop_requested()) {
            result = PROGRAM_RUN_STOPPED;
            break;
        }
        settled = 0u;
        result = PROGRAM_RUN_FAULT;
        if (!board_balance_only_set(0u, mask)) {
            report->fault_code = CHARGER_FAULT_POWER_STAGE;
            break;
        }
        const uint32_t pulse_started_ms = monotonic_ms();
        const bool stop = wait_for_balance_window(BLEED_MS, 0) == BALANCE_WINDOW_STOPPED;
        if (!board_balance_only_set(mask, 0u)) {
            report->fault_code = CHARGER_FAULT_POWER_STAGE;
            break;
        }
        if (stop) {
            result = PROGRAM_RUN_STOPPED;
            break;
        }
        pulse_ms = monotonic_ms() - pulse_started_ms;
        bleed_ma_ms = pulse_ms * balancer_bleed_current_ma(frame.unfiltered_cell_mv, mask);
    }

finish:
    report->bleed_mask = 0u;
    report->average_bleed_ma = 0u;
    safe_io_disarm();
    report->elapsed_ms = monotonic_ms() - started;
    if (!board_safe_check()) {
        report->fault_code = CHARGER_FAULT_POWER_STAGE;
        return PROGRAM_RUN_FAULT;
    }
    return result;
}
