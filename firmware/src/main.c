/* The UI requests program changes. The controllers own the power stage. */
#include "lcd_keys.h"
#include "lcd_dma.h"
#include "clock.h"
#include "fwdgt.h"
#include "backlight.h"
#include "buzzer.h"
#include "fan_driver.h"
#include "fan_sensor.h"
#include "fan_thermal.h"
#include "input_measure.h"
#include "source_status.h"
#include "pd_status_port.h"
#include "battery_measure.h"
#include "../ui/naion_profile.h"
#include "output_current.h"
#include "safe_io.h"
#include "settings_draw.h"
#include "settings_binding.h"
#include "settings_store.h"
#include "dirty_refresh.h"
#include "key_events.h"
#include "update_chord.h"
#include "update_marker.h"
#include "monotonic.h"
#include "program_screen.h"
#include "error_messages.h"
#include "usb_hid_hw.h"
#include "discharge_controller.h"
#include "discharge_control.h"
#include "charge_controller.h"
#include "charge_control.h"
#include "balance_only.h"
#include "dc_power_device.h"
#include "nickel_device.h"

#include "../ui/settings_page.h"
#include "../ui/text_format.h"
#include "../ui/renderer_bitmap_font.h"

static Lcd screen;
static ProgramScreen ui;
static SettingsState settings_page;
static ProgramSound pending_program_sound;
static uint16_t strip[LCD_STRIP_PIXELS];
enum { RUN_UI_POLL_MS = 2u, RUN_UI_REFRESH_MS = 100u };
static KeyFilter run_keys;
static ProgramScreen run_draw_state;
static uint8_t run_strip_y;
static uint32_t run_last_poll_ms;
static bool run_refresh_pending;
static uint32_t run_last_refresh_ms;
static bool run_enter_redirected;
static void read_program_taps(BatterySample *battery, BatteryChemistry chemistry)
{
    if (chemistry == BATTERY_CHEM_NAION)
        (void)battery_read_passive_cells6_with_floor(battery,
                                                     NAION_TAP_PRESENT_MV);
    else
        (void)battery_read_passive_cells6(battery);
}
static DischargeChemistry discharge_chemistry(BatteryChemistry chemistry)
{
    switch (chemistry) {
    case BATTERY_CHEM_LIPO: return DISCHARGE_CONTROL_LIPO;
    case BATTERY_CHEM_LIION: return DISCHARGE_CONTROL_LIION;
    case BATTERY_CHEM_LIFE: return DISCHARGE_CONTROL_LIFE;
    case BATTERY_CHEM_LIHV: return DISCHARGE_CONTROL_LIHV;
    case BATTERY_CHEM_NIMH: return DISCHARGE_CONTROL_NIMH;
    case BATTERY_CHEM_NICD: return DISCHARGE_CONTROL_NICD;
    case BATTERY_CHEM_NAION: return DISCHARGE_CONTROL_NAION;
    default: return DISCHARGE_CONTROL_CHEMISTRY_COUNT;
    }
}
static bool settings_active;
static bool clock_fast;
static unsigned backlight_level;
static KeySoundLevel key_sound_level;
static GlobalSettings global_settings;
static FanThermal fan_thermal;
static bool nickel_config_from_screen(NickelLeadConfig *config)
{
    if (!config || (ui.chemistry != BATTERY_CHEM_NIMH &&
                    ui.chemistry != BATTERY_CHEM_NICD &&
                    ui.chemistry != BATTERY_CHEM_PB))
        return false;
    bool lead = ui.chemistry == BATTERY_CHEM_PB;
    NickelLeadMode mode;
    switch (ui.mode) {
    case PROGRAM_MODE_CHARGE: mode = NICKEL_LEAD_CHARGE; break;
    case PROGRAM_MODE_REPEAK: mode = NICKEL_LEAD_REPEAK; break;
    case PROGRAM_MODE_CYCLE_CD:
        mode = NICKEL_LEAD_CYCLE_CHARGE_DISCHARGE; break;
    case PROGRAM_MODE_CYCLE_DC:
        mode = NICKEL_LEAD_CYCLE_DISCHARGE_CHARGE; break;
    case PROGRAM_MODE_DISCHARGE:
        if (!lead) return false;
        mode = NICKEL_LEAD_DISCHARGE; break;
    case PROGRAM_MODE_PB_NORMAL: mode = NICKEL_LEAD_PB_NORMAL; break;
    case PROGRAM_MODE_PB_AGM: mode = NICKEL_LEAD_PB_AGM; break;
    case PROGRAM_MODE_PB_COLD: mode = NICKEL_LEAD_PB_COLD; break;
    default: return false;
    }
    int16_t target = ui.targets[ui.chemistry][0];
    if (lead ? (target < 2300 || target > 2750 ||
                (target - 2300) % 10 != 0) :
               (target > -3 || target < -12)) return false;
    *config = (NickelLeadConfig){
        .chemistry = ui.chemistry == BATTERY_CHEM_NIMH ?
            NICKEL_LEAD_NIMH : lead ? NICKEL_LEAD_PB : NICKEL_LEAD_NICD,
        .mode = mode,
        .cells = ui.cells,
        .charge_current_ma = ui.current_ma,
        .discharge_current_ma = ui.currents[ui.chemistry][1],
        .discharge_cell_mv = (uint16_t)ui.targets[ui.chemistry][2],
        .delta_v_mv = lead ? 0u : (uint8_t)-target,
        .delta_v_unit = lead ? NICKEL_LEAD_DELTA_V_UNSPECIFIED :
                               NICKEL_LEAD_DELTA_V_PACK_MV,
        .lead_target_cell_mv = lead ? (uint16_t)target : 0u,
        .lead_target_confirmed = lead,
        .rest_minutes = ui.cycle_rest_min,
        .cycles = ui.cycle_count,
        .input_min_mv = 5000u,
        .input_max_mv = INPUT_GUARD_RUN_MAX_MV,
        .device_temp_cutoff_decic =
            (int16_t)(global_settings.temp_cutoff_c * 10u),
        .time_limit_s = global_settings.safety_timer_min * 60u,
        .capacity_limit_mah = global_settings.capacity_limit_mah,
        .trickle_charge = global_settings.trickle_charge
    };
    return nickel_lead_config_valid(config);
}
static void display_probe_forever(void);
static const BacklightLevel backlight_levels[] = {
    BACKLIGHT_LOW, BACKLIGHT_MID, BACKLIGHT_HIGH
};

static bool idle_input_voltage_ok(const InputSample *input)
{
    if (!input->voltage_valid) return false;
    /* The shared VIN ADC supports the zero-compare idle state on DC and on 5
     * V USB. A valid idle reading alone does not qualify the source for
     * active output. */
    if (input->voltage_mv >= 10000u && input->voltage_mv <= 28000u)
        return true;
    return input->voltage_mv >= 4500u && input->voltage_mv <= 5500u;
}

static uint32_t usb_program_started_ms;
static uint16_t usb_idle_output_mv;
static union {
    UsbDischargeTraceSample power[USB_DISCHARGE_TRACE_CAPACITY];
    UsbBalanceTraceSample balance[USB_BALANCE_TRACE_CAPACITY];
} usb_trace;
static uint32_t usb_trace_total;
static bool usb_trace_charge, usb_trace_balance;
static BatteryLog battery_log;

static void log_program_begin(uint32_t now_ms)
{
    const bool discharge = ui.mode == PROGRAM_MODE_DISCHARGE;
    const bool cycle = ui.mode == PROGRAM_MODE_CYCLE_CD || ui.mode == PROGRAM_MODE_CYCLE_DC;
    const bool storage = ui.mode == PROGRAM_MODE_STORAGE;
    const bool balance_only = ui.mode == PROGRAM_MODE_BALANCE_ONLY;
    const BatteryLogConfig config = {
        .chemistry = (uint8_t)ui.chemistry, .mode = (uint8_t)ui.mode,
        .cells = program_screen_cell_count(&ui),
        .target_mv = balance_only ? 0 : ui.target_mv,
        .charge_ma = discharge || balance_only ? 0u : ui.current_ma,
        .discharge_ma = discharge ? ui.current_ma :
                        cycle || storage ? ui.currents[ui.chemistry][1] : 0u,
        .discharge_target_mv = discharge || storage ? (uint16_t)ui.target_mv :
                          cycle ? (uint16_t)ui.targets[ui.chemistry][2] : 0u
    };
    battery_log_begin(&battery_log, &config, now_ms);
    if (balance_only) {
        usb_trace_total = 0u;
        usb_trace_balance = true;
    }
}

static void log_program_ir(const ProgramRunReport *report)
{
    if (!report->ir_valid || battery_log.ir.valid) return;
    battery_log.ir.valid = true;
    battery_log.ir.pack_mohm = report->ir_cell_mohm;
    battery_log.ir.reference_mv = report->ir_pack_reference_mv;
    battery_log.ir.cell_mask = report->ir_cell_mask;
    for (unsigned i = 0u; i < 6u; ++i)
        if (report->ir_cell_mask & (1u << i))
            battery_log.ir.cell_mohm[i] = report->ir_cells_mohm[i];
}

static void log_program_frame(const ProgramScreen *state, const ControlAdcFrame *frame,
                              const ProgramRunReport *report, uint32_t now_ms)
{
    BatteryLogPoint point = {
        .input_mv = frame->input_mv, .pack_mv = frame->pack_mv,
        .target_ma = report->run_current.target_ma,
        .output_ma = frame->current_direction == OUTPUT_CURRENT_DISCHARGE ?
                      -(int16_t)frame->current_ma :
                       frame->current_direction == OUTPUT_CURRENT_CHARGE ?
                       (int16_t)frame->current_ma : 0,
        .temp_valid = fan_thermal.sample_valid &&
                      now_ms - fan_thermal.last_sample_ms <= 1500u,
        .device_temp_decic = fan_thermal.temperature_decic,
        .cell_mask = frame->cell_valid_mask,
        .phase = state->program_status == PROGRAM_STATUS_CHARGING ?
                 BATTERY_LOG_PHASE_CHARGE :
                 state->program_status == PROGRAM_STATUS_DISCHARGING ?
                 BATTERY_LOG_PHASE_DISCHARGE : BATTERY_LOG_PHASE_REST,
        .limit = (uint8_t)report->run_current.limit
    };
    if (state->program_status == PROGRAM_STATUS_BALANCING &&
        battery_log.state == BATTERY_LOG_STARTING) {
        battery_log.config.cells = frame->cells;
        battery_log.before.pack_valid = true;
        battery_log.before.pack_mv = frame->pack_mv;
        battery_log.before.cell_valid_mask = frame->cell_valid_mask;
        for (unsigned i = 0u; i < 6u; ++i)
            battery_log.before.cell_mv[i] = frame->cell_mv[i];
    }
    if (state->program_status == PROGRAM_STATUS_BALANCING && usb_trace_balance) {
        UsbBalanceTraceSample *sample =
            &usb_trace.balance[usb_trace_total++ % USB_BALANCE_TRACE_CAPACITY];
        *sample = (UsbBalanceTraceSample){
            .average_ma = report->average_bleed_ma,
            .pulse_mask = report->balance_pulse_mask,
            .selected_mask = report->bleed_mask,
            .pulse_ms = report->balance_pulse_ms,
            .cycle_ms = report->balance_cycle_ms,
            .adc_ms = (uint8_t)(frame->completed_at_ms - frame->started_at_ms)
        };
        for (unsigned cell = 0u; cell < 6u; ++cell)
            sample->cell_mv[cell] = frame->unfiltered_cell_mv[cell];
    }
    for (unsigned i = 0u; i < 6u; ++i)
        if (point.cell_mask & (1u << i)) point.cell_mv[i] = frame->cell_mv[i];
    log_program_ir(report);
    battery_log_record(&battery_log, &point, frame->completed_at_ms,
        (uint8_t)report->input_supply.source, report->charged_mah,
        report->discharged_mah);
}

void usb_power_trace_reset(bool charge)
{
    usb_trace_charge = charge;
    usb_trace_balance = false;
    usb_trace_total = 0u;
}

void usb_power_trace_record(PowerTracePhase phase,
    const ControlAdcFrame *frame, uint16_t control)
{
    const int16_t current_ma = (int16_t)frame->current_ma;
    usb_trace.power[usb_trace_total % USB_DISCHARGE_TRACE_CAPACITY] =
        (UsbDischargeTraceSample){
            .time_ms = frame->completed_at_ms,
            .input_mv = frame->input_mv,
            .output_mv = frame->pack_mv,
            .cell_mv = frame->cell_mv[0],
            .current_ma = frame->current_direction == OUTPUT_CURRENT_DISCHARGE ?
                -current_ma : current_ma,
            .control = control,
            .phase = (uint8_t)phase,
            .adc_ms = (uint8_t)(frame->completed_at_ms - frame->started_at_ms)
        };
    ++usb_trace_total;
}

static uint32_t boot_reset_flags;
extern volatile uint32_t crash_record[5];
static uint32_t boot_fault[4];
static ControlAdcBenchmark adc_benchmark;

static uint16_t manual_ir_sequence;
static ResistanceMeasurementOutcome manual_ir_outcome;

static bool usb_ir_ready(void)
{
    return !settings_active && !ui.editing && ui.action_request == PROGRAM_ACTION_NONE &&
           program_screen_can_measure_ir(&ui);
}

static UsbDiagSnapshot usb_snapshot(uint32_t uptime_ms)
{
    UsbDiagSnapshot result = {0};
    result.uptime_ms = uptime_ms;
    if (fan_thermal.sample_valid &&
        uptime_ms - fan_thermal.last_sample_ms <= 1500u &&
        fan_thermal.temperature_decic >= 0 &&
        fan_thermal.temperature_decic < 1275) {
        result.internal_temp_valid = true;
        result.internal_temp_c = (uint8_t)((fan_thermal.temperature_decic + 5) / 10);
    }
    result.battery_log = &battery_log;
    result.reset_flags = boot_reset_flags;
    result.exception = boot_fault[0];
    result.fault_pc = boot_fault[1];
    result.cfsr = boot_fault[2];
    result.hfsr = boot_fault[3];
    result.state = (uint8_t)ui.program_status;
    result.fault_pending = ui.fault_pending;
    result.work_state = 2u;
    if (ui.running || ui.program_status == PROGRAM_STATUS_STARTING)
        result.work_state = 1u;
    else if (ui.program_status == PROGRAM_STATUS_DONE)
        result.work_state = 3u;
    else if (ui.program_status == PROGRAM_STATUS_FAULT ||
             ui.program_status == PROGRAM_STATUS_REJECTED) {
        result.work_state = 4u;
        result.fault = ui.fault_code;
    }
    uint32_t elapsed_ms = result.work_state == 1u ?
                          uptime_ms - usb_program_started_ms : 0u;
    if (!ui.dc_power_selected && battery_log.id &&
        (result.work_state == 3u || result.work_state == 4u ||
        ui.program_status == PROGRAM_STATUS_STOPPED))
        elapsed_ms = battery_log.elapsed_ms;
    const uint32_t seconds = elapsed_ms / 1000u;
    result.elapsed_s = (uint16_t)(seconds > UINT16_MAX ? UINT16_MAX : seconds);
    if (ui.moved_mah_valid)
        result.moved_mah = (uint16_t)(ui.moved_mah > UINT16_MAX ?
                                      UINT16_MAX : ui.moved_mah);
    uint32_t ir = ui.ir_pack_mohm + program_screen_sum_cell_ir(&ui);
    result.pack_ir_mohm = (uint16_t)(ir > UINT16_MAX ? UINT16_MAX : ir);
    result.resistance_ready = usb_ir_ready();
    result.resistance_measuring = ui.ir_measuring;
    result.resistance_sequence = manual_ir_sequence;
    result.resistance_outcome = (uint8_t)manual_ir_outcome;
    result.cell_ir_valid_mask = ui.ir_cell_valid_mask;
    for (unsigned cell = 0u; cell < 6u; ++cell)
        result.cell_ir_mohm[cell] = ui.ir_cell_mohm[cell];
    result.chemistry = (uint8_t)ui.chemistry;
    result.cells = program_screen_cell_count(&ui);
    result.mode = (uint8_t)ui.mode;
    result.charge_ma = ui.currents[ui.chemistry][0];
    result.discharge_ma = ui.currents[ui.chemistry][1];
    if (ui.run_current.target_ma) {
        if (ui.program_status == PROGRAM_STATUS_CHARGING)
            result.charge_ma = ui.run_current.target_ma;
        else if (ui.program_status == PROGRAM_STATUS_DISCHARGING)
            result.discharge_ma = ui.run_current.target_ma;
    }
    result.safety_timer_min = (uint16_t)global_settings.safety_timer_min;
    result.capacity_limit_mah = (uint16_t)global_settings.capacity_limit_mah;
    result.min_input_mv = (uint16_t)global_settings.min_input_mv;
    result.cycle_count = ui.cycle_count;
    result.cycle_rest_min = ui.cycle_rest_min;
    result.dc_selected = ui.dc_power_selected;
    result.dc_start_ready = !settings_active && !ui.editing && !ui.balance_meter_only &&
                            !ui.running && !ui.fault_pending && !ui.ir_measuring;
    result.dc_voltage_mv = ui.dc_voltage_mv;
    result.dc_current_ma = ui.dc_current_ma;
    result.max_input_power_w_div10 = (uint8_t)(global_settings.max_input_power_w / 10u);
    result.key_sound = key_sound_level != KEY_SOUND_OFF;
    const LcdDmaStats lcd_dma = lcd_dma_stats();
    result.bench.lcd_dma_state = (uint8_t)lcd_dma.state;
    result.bench.lcd_dma_bytes = lcd_dma.bytes;
    result.bench.adc_benchmark = &adc_benchmark;
    result.bench.adc_samples = &adc_benchmark;
    result.bench.pd_state = (uint8_t)ui.pd.state;
    result.bench.pd_mv = ui.pd.contract_mv;
    result.bench.pd_ma = ui.pd.contract_ma;
    result.bench.idle_zero = board_idle_check();
    result.bench.idle_output_mv = usb_idle_output_mv;
    if (ui.target_mv > 0) result.bench.target_mv = (uint16_t)ui.target_mv;
    result.bench.target_ma = ui.run_current.target_ma ? ui.run_current.target_ma :
        ui.mode == PROGRAM_MODE_STORAGE &&
        ui.program_status == PROGRAM_STATUS_DISCHARGING ?
        result.discharge_ma : ui.current_ma;
    if (ui.dc_power_selected) {
        result.bench.target_mv = ui.dc_voltage_mv;
        result.bench.target_ma = ui.dc_current_ma;
    }
    result.bench.charge_available = true;
    if (usb_trace_balance) {
        result.balance_trace = usb_trace.balance;
        result.balance_trace_total = usb_trace_total;
    } else {
        result.discharge_trace = usb_trace.power;
        result.discharge_trace_total = usb_trace_total;
    }
    result.trace_charge = usb_trace_charge;
    result.bench.reason = ui.last_run_reason;
    result.bench.direction = (uint8_t)ui.last_run_direction;
    result.bench.adc_detail = ui.last_run_adc_value_detail;
    result.bench.adc_repeats = ui.last_run_adc_repeat_count;
    result.bench.ir_detail = ui.last_run_ir_detail;
    result.bench.elapsed_ms = ui.last_run_elapsed_ms;
    result.bench.input_mv = ui.last_run_input_mv;
    result.bench.pack_mv = ui.last_run_pack_mv;
    result.bench.cell_mv = ui.last_run_cell_mv;
    result.bench.current_ma = ui.last_run_current_ma;
    result.bench.adc_raw = ui.last_run_adc_value_raw;
    result.bench.adc_pack_mv = ui.last_run_adc_value_pack_mv;
    result.bench.adc_cell_mv = ui.last_run_adc_value_cell_mv;
    for (unsigned i = 0; i < 3; ++i)
        result.bench.adc_current_raw[i] = ui.last_run_adc_current_raw_triplet[i];
    if (ui.input.voltage_valid) result.input_mv = ui.input.voltage_mv;
    if (ui.battery.pack_valid) result.output_mv = ui.battery.pack_mv;
    result.valid_cells = ui.battery.cell_valid_mask;
    for (unsigned i = 0u; i < 6u; ++i)
        if (result.valid_cells & (1u << i))
            result.cells_mv[i] = ui.battery.cell_mv[i];
    if (ui.output_current.current_valid) {
        int16_t milliamps = (int16_t)ui.output_current.current_ma;
        result.output_ma = ui.output_current.direction == OUTPUT_CURRENT_DISCHARGE ?
                           (int16_t)-milliamps : milliamps;
    }
    return result;
}

static bool usb_apply_program(const UsbDiagControl *control)
{
    const bool nickel_charge =
        (control->chemistry == BATTERY_CHEM_NIMH ||
         control->chemistry == BATTERY_CHEM_NICD) &&
        control->mode != PROGRAM_MODE_DISCHARGE;
    const bool lead_charge = control->chemistry == BATTERY_CHEM_PB &&
        control->mode != PROGRAM_MODE_DISCHARGE;
    if (settings_active || (ui.dc_power_selected && !control->switch_from_dc) ||
        (!nickel_charge && control->target_mv > INT16_MAX))
        return false;
    ProgramScreenProfiles profiles;
    program_screen_get_profiles(&ui, &profiles);
    profiles.selected_chemistry = control->chemistry;
    if (control->cycle_count) profiles.cycle_count = control->cycle_count;
    if (control->cycle_rest_min) profiles.cycle_rest_min = control->cycle_rest_min;
    ProgramScreenProfile *profile = &profiles.chemistry[control->chemistry];
    if (control->mode != PROGRAM_MODE_BALANCE_ONLY) profile->cells = control->cells;
    profile->mode = control->mode;
    if (control->mode == PROGRAM_MODE_DISCHARGE) {
        profile->discharge_current_ma = control->current_ma;
        profile->discharge_target_mv = (int16_t)control->target_mv;
    } else if (control->mode != PROGRAM_MODE_BALANCE_ONLY) {
        profile->charge_current_ma = control->current_ma;
        if (control->mode == PROGRAM_MODE_STORAGE) {
            profile->storage_target_mv = (int16_t)control->target_mv;
            if (control->storage_discharge_ma)
                profile->discharge_current_ma = control->storage_discharge_ma;
        } else if (nickel_charge) {
            uint16_t magnitude = control->target_mv;
            if (magnitude >= 65524u && magnitude <= 65533u)
                magnitude = (uint16_t)(65536u - magnitude);
            if (magnitude < 3u || magnitude > 12u)
                return false;
            profile->charge_target_mv = -(int16_t)magnitude;
            if (control->storage_discharge_ma)
                profile->discharge_current_ma = control->storage_discharge_ma;
            if (control->cycle_discharge_target_mv) {
                uint16_t cutoff = control->cycle_discharge_target_mv;
                if (cutoff < 600u || cutoff > 1000u ||
                    (cutoff - 600u) % 100u != 0u)
                    return false;
                profile->discharge_target_mv = (int16_t)cutoff;
            }
        } else if (lead_charge) {
            if (control->target_mv < 2300u || control->target_mv > 2750u ||
                (control->target_mv - 2300u) % 10u != 0u) return false;
            profile->charge_target_mv = (int16_t)control->target_mv;
        } else profile->charge_target_mv = (int16_t)control->target_mv;
    }
    if (!program_screen_apply_profiles(&ui, &profiles)) return false;
    if (ui.dc_power_selected)
        program_screen_select_dc_power(&ui, false, ui.dc_voltage_mv, ui.dc_current_ma);
    return true;
}

static bool usb_save_setting(const UsbDiagControl *control)
{
    if (settings_active || ui.running || ui.dc_power_selected) return false;
    GlobalSettings next = global_settings;
    GlobalSettingId setting;
    switch (control->setting) {
    case 0u:
        if ((ui.editing && ui.focus == PROGRAM_EXTRA_FIELD_CYCLE_REST) ||
            !settings_store_save_value(SETTINGS_KEY_CYCLE_REST_MIN, control->enabled))
            return false;
        ui.cycle_rest_min = control->enabled;
        return true;
    case 1u:
        if (control->enabled > 1u || (control->enabled && !control->setting_value))
            return false;
        setting = GLOBAL_SETTING_SAFETY_TIMER;
        next.safety_timer_min = control->enabled ? control->setting_value : 0u;
        break;
    case 2u:
        if (control->enabled > 1u || (control->enabled && !control->setting_value))
            return false;
        setting = GLOBAL_SETTING_CAPACITY_LIMIT;
        next.capacity_limit_mah = control->enabled ? control->setting_value : 0u;
        break;
    case 4u:
        setting = GLOBAL_SETTING_MIN_INPUT_VOLTAGE;
        next.min_input_mv = ((unsigned)control->enabled << 8) |
                            (control->setting_value >> 8);
        break;
    case 7u:
        setting = GLOBAL_SETTING_MAX_INPUT_POWER;
        next.max_input_power_w = 10u * control->enabled;
        break;
    default:
        return false;
    }
    unsigned key;
    int32_t value;
    if (!settings_binding_global_change(&next, setting, &key, &value) ||
        !settings_store_save_value(key, value)) return false;
    global_settings = next;
    return true;
}

bool usb_program_stop_requested(void)
{
    static uint32_t last_poll_ms;
    uint32_t now = monotonic_ms();
    key_sound_tick(now);
    if ((uint32_t)(now - last_poll_ms) < 5u) return false;
    last_poll_ms = now;
    UsbDiagSnapshot snapshot = usb_snapshot(now);
    UsbDiagControl control = usb_hid_hw_poll(&snapshot);
    if (control.command == USB_DIAG_COMMAND_SETTING) usb_hid_hw_ack_setting(false);
    return control.command == USB_DIAG_COMMAND_STOP;
}

static uint32_t pd_telemetry_now(void *context)
{
    (void)context;
    return monotonic_ms();
}

static bool sound_input_ok(const InputSample *input)
{
    /* Key and event tones share the same input-voltage requirement. */
    return input->voltage_valid && input->voltage_mv >= 7500u;
}

static void play_key_tone(uint32_t now_ms)
{
    if (sound_input_ok(&ui.input))
        key_sound_start(key_sound_level, now_ms);
}

static void play_program_tone(ProgramSound sound, uint32_t now_ms)
{
    if (sound_input_ok(&ui.input))
        program_sound_start(sound, (KeySoundLevel)global_settings.melody_level,
                            global_settings.completion_signal != 0u, now_ms);
}

static void queue_program_result_sound(ProgramStatus status)
{
    switch (status) {
    case PROGRAM_STATUS_DONE: pending_program_sound = PROGRAM_SOUND_COMPLETE; break;
    case PROGRAM_STATUS_REJECTED:
    case PROGRAM_STATUS_FAULT: pending_program_sound = PROGRAM_SOUND_FAULT; break;
    default: break;
    }
}

static int lcd_submit(int x0, int y0, int x1, int y1,
                      const uint16_t *pixels, unsigned stride)
{
    return lcd_submit_rect(&screen, (uint8_t)x0, (uint8_t)y0,
                           (uint8_t)x1, (uint8_t)y1, pixels, stride) ? 0 : -1;
}

static bool service_display(void)
{
    return lcd_service_rect(&screen) &&
           (lcd_rect_pending() || dirty_submit_next(lcd_submit));
}

static bool finish_display_frame(void)
{
    while (lcd_rect_pending() || dirty_pending())
        if (!service_display()) return false;
    return true;
}

#define lcd_stream dirty_enqueue

static bool draw_program_screen(void)
{
    program_screen_update_cells_header(&ui, monotonic_ms());
    ui.input_cutoff_mv = (uint16_t)global_settings.min_input_mv;
    dirty_begin(lcd_stream);
    return dirty_end(program_screen_draw(&ui, strip, LCD_STRIP_PIXELS,
                                        dirty_stream)) && service_display();
}

static bool draw_active(void)
{
    if (!settings_active) return draw_program_screen();
    dirty_begin(lcd_stream);
    return dirty_end(settings_draw(&settings_page, strip, LCD_STRIP_PIXELS,
                                   dirty_stream)) && service_display();
}

static int lcd_update(int x0, int y0, int x1, int y1, const uint16_t *pixels)
{
    return dirty_update(lcd_stream, x0, y0, x1, y1, pixels) == 0 &&
           service_display() ? 0 : -1;
}

bool program_enter_stop_requested(uint8_t pressed)
{
    if (!(pressed & RAW_KEY_PC15)) {
        run_enter_redirected = false;
        return false;
    }
    /* A press that began in an editor or on Cells belongs to that page,
     * even when holding it returns the UI to Activity. */
    if (ui.page != PROGRAM_SCREEN_ACTIVITY) run_enter_redirected = true;
    return !run_enter_redirected;
}

static void begin_run_refresh(ProgramScreen *state, uint32_t now_ms)
{
    program_screen_update_cells_header(state, now_ms);
    run_draw_state = *state;
    run_strip_y = 0u;
    run_last_refresh_ms = now_ms;
}

static bool poll_active_program(void *context, uint8_t raw_keys, uint32_t now_ms)
{
    if (now_ms - run_last_poll_ms < RUN_UI_POLL_MS) return true;
    run_last_poll_ms = now_ms;
    ProgramScreen *state = context;
    bool refresh = run_refresh_pending;
    if (!service_display()) return false;
    const KeyEvent key = key_filter_poll(&run_keys, &key_timing_default, now_ms, raw_keys);
    const ProgramScreenPage previous_page = state->page;
    if (key.kind == KEY_EVENT_SHORT || key.kind == KEY_EVENT_REPEAT) {
        program_screen_key(state, key.key == KEY_RAW_PLUS ? KEY_PLUS :
                                  key.key == KEY_RAW_MINUS ? KEY_MINUS : KEY_ENTER);
        refresh = true;
    } else if (key.kind == KEY_EVENT_LONG) {
        program_screen_long_enter(state);
        refresh = true;
    }
    if (state->page != previous_page && key.kind != KEY_EVENT_REPEAT)
        play_key_tone(now_ms);

    if (refresh || (run_strip_y == UI_SCREEN_HEIGHT &&
            (uint32_t)(now_ms - run_last_refresh_ms) >= RUN_UI_REFRESH_MS)) {
        state->frame = (uint8_t)((state->elapsed_ms % 1700u) * 16u / 1700u);
        run_refresh_pending = false;
        begin_run_refresh(state, now_ms);
    }
    if (run_strip_y < UI_SCREEN_HEIGHT) {
        if (!program_screen_draw_strip(&run_draw_state, run_strip_y, strip,
                                      LCD_STRIP_PIXELS, lcd_update))
            return false;
        run_strip_y += LCD_STRIP_HEIGHT;
    }
    return true;
}

static bool update_active_program(void *context, const ControlAdcFrame *frame,
                                  uint32_t now_ms, const ProgramRunReport *report,
                                  uint16_t *new_current_ma)
{
    ProgramScreen *state = context;
    if (!state || !report || !frame) return false;
    bool refresh = false;
    if (state->dc_power_selected && report->dc_output_enabled &&
        state->program_status == PROGRAM_STATUS_STARTING) {
        program_screen_set_program_status(state, PROGRAM_STATUS_DC_ON);
        refresh = true;
    }
    if (!state->dc_power_selected &&
        (state->chemistry == BATTERY_CHEM_NIMH ||
         state->chemistry == BATTERY_CHEM_NICD) &&
        (report->nickel_rest ||
         report->requested_direction != OUTPUT_CURRENT_ZERO)) {
        ProgramStatus next = report->nickel_rest ? PROGRAM_STATUS_REST :
            report->requested_direction ==
            OUTPUT_CURRENT_CHARGE ? PROGRAM_STATUS_CHARGING :
                                    PROGRAM_STATUS_DISCHARGING;
        if (state->program_status != next) {
            program_screen_set_program_status(state, next);
            refresh = true;
        }
    }
    if (!state->dc_power_selected &&
        (state->program_status != PROGRAM_STATUS_DISCHARGING &&
         state->program_status != PROGRAM_STATUS_CHARGING &&
         state->program_status != PROGRAM_STATUS_BALANCING &&
         state->program_status != PROGRAM_STATUS_REST)) return false;
    if (!state->dc_power_selected) log_program_frame(state, frame, report, now_ms);
    if (frame->scan_raw_valid) {
        const uint8_t mode = ADC_TRACE_ACTIVE_DMA;
        uint16_t *const samples = adc_benchmark.dma_raw;
        for (unsigned rank = 0u; rank < CONTROL_ADC_SCAN_RANKS; ++rank)
            samples[rank] = frame->scan_raw[rank];
        adc_benchmark.result = mode;
        ++adc_benchmark.sequence;
    }
    OutputCurrentSample current = {
        .current_valid = state->program_status != PROGRAM_STATUS_BALANCING,
        .direction = frame->current_direction,
        .current_ma = frame->current_ma
    };
    program_screen_set_output_current(state, &current);
    if (!state->dc_power_selected && state->program_status != PROGRAM_STATUS_BALANCING)
        program_screen_set_moved_mah(state, true, report->moved_mah);
    state->battery.pack_valid = true;
    state->battery.pack_mv = frame->pack_mv;
    state->elapsed_ms = report->elapsed_ms;
    refresh |= state->input.source != report->input_supply.source;
    state->input = report->input_supply;
    state->input.voltage_valid = true;
    state->input.voltage_mv = frame->input_mv;
    const RunCurrentLimit limit = report->run_current.limit;
    const bool charge_completed = state->run_current.limit != limit &&
        (limit == RUN_LIMIT_TRICKLE || limit == RUN_LIMIT_HOLDING);
    refresh |= charge_completed;
    if (sound_input_ok(&state->input)) {
        if (charge_completed) play_program_tone(PROGRAM_SOUND_COMPLETE, now_ms);
    } else key_sound_stop();
    state->bleed_mask = report->bleed_mask;
    state->average_bleed_ma = report->average_bleed_ma;
    refresh |= state->program_status == PROGRAM_STATUS_BALANCING &&
        state->battery.cell_valid_mask != frame->cell_valid_mask;
    state->battery.cell_valid_mask = frame->cell_valid_mask;
    for (unsigned i = 0u; i < 6u; ++i)
        state->battery.cell_mv[i] = frame->cell_mv[i];
    if (report->ir_valid && state->ir_outcome != RESISTANCE_RESULT_DONE) {
        if (report->ir_cell_mask)
            (void)program_screen_set_active_ir_cells(state, report->ir_cell_mask,
                                                report->ir_cells_mohm);
        else program_screen_set_active_ir_pack(state, report->ir_cell_mohm,
                                          report->ir_pack_reference_mv);
    }

    program_screen_set_run_current(state, &report->run_current);
    run_refresh_pending |= refresh;
    CurrentSetpointRequest current_request;
    if (program_screen_take_current_request(state, &current_request))
        *new_current_ma = current_request.current_ma;
    return true;
}

static void navigate(uint8_t pressed, bool repeated)
{
    /* Convert the filtered GPIO key event to its UI action. */
    Key key;
    if (pressed & RAW_KEY_PC14) {
        key = KEY_MINUS;
    } else if (pressed & RAW_KEY_PA10) {
        key = KEY_PLUS;
    } else if (pressed & RAW_KEY_PC15) {
        key = KEY_ENTER;
    } else return;
    if (settings_active) {
        GlobalSettings previous_global = global_settings;
        SettingsAction action = settings_key_with_repeat(
            &settings_page, key, repeated);
        if (action.kind == SETTINGS_EXIT) settings_active = false;
        if (action.kind == SETTINGS_BACKLIGHT_SELECTED) {
            if (action.level < 3u && action.level != backlight_level) {
                if (backlight_on(backlight_levels[action.level]) &&
                    settings_store_save_value(SETTINGS_KEY_BACKLIGHT,
                                              (int32_t)action.level)) {
                    backlight_level = action.level;
                } else {
                    (void)backlight_on(backlight_levels[backlight_level]);
                    settings_restore_after_save_failure(
                        &settings_page, backlight_level,
                        (unsigned)key_sound_level, &previous_global);
                }
            }
        }
        if (action.kind == SETTINGS_KEY_SOUND_SELECTED &&
            action.level <= KEY_SOUND_HIGH &&
            action.level != (unsigned)key_sound_level) {
            if (settings_store_save_value(SETTINGS_KEY_SOUND,
                                          (int32_t)action.level)) {
                key_sound_level = (KeySoundLevel)action.level;
            } else {
                settings_restore_after_save_failure(
                    &settings_page, backlight_level,
                    (unsigned)key_sound_level, &previous_global);
            }
        }
        if (action.kind == SETTINGS_GLOBAL_SELECTED) {
            unsigned setting_key;
            int32_t setting_value;
            if (settings_binding_global_change(
                    &settings_page.global, (GlobalSettingId)action.level,
                    &setting_key, &setting_value) &&
                settings_store_save_value(setting_key, setting_value)) {
                global_settings = settings_page.global;
                if (action.level == GLOBAL_SETTING_MELODY_LEVEL &&
                    previous_global.melody_level != global_settings.melody_level)
                    play_program_tone(PROGRAM_SOUND_STORAGE_START, monotonic_ms());
            } else settings_restore_after_save_failure(
                &settings_page, backlight_level, (unsigned)key_sound_level,
                &previous_global);
        }
    } else {
        ProgramScreenProfiles previous;
        program_screen_get_profiles(&ui, &previous);
        program_screen_key_with_repeat(&ui, key, repeated);
        ProfileChange change;
        if (program_screen_take_profile_change(&ui, &change)) {
            if (!settings_binding_save_profile_change(&change)) {
                (void)program_screen_apply_profiles(&ui, &previous);
                program_screen_set_storage_error(&ui, true);
            } else program_screen_set_storage_error(&ui, false);
        }
    }
}

static void open_settings(void)
{
    settings_open_with_global(&settings_page, backlight_level,
                              (unsigned)key_sound_level, &global_settings);
    settings_active = true;
}

static SettingsActionKind navigate_long_enter(void)
{
    if (ui.fault_pending) return SETTINGS_NO_ACTION;
    if (!settings_active) {
        program_screen_long_enter(&ui);
        return SETTINGS_NO_ACTION;
    }
    SettingsAction action = settings_long_enter(&settings_page);
    if (action.kind == SETTINGS_EXIT) settings_active = false;
    return action.kind;
}

static bool update_settings_hold(const KeyFilter *keys, uint8_t raw_keys,
                                 uint32_t now_ms)
{
    if (!settings_active) return false;
    unsigned progress = 0u;
    if (raw_keys == KEY_RAW_ENTER && keys->stable == KEY_RAW_ENTER &&
        !keys->suppress_until_release && !keys->enter_long_sent &&
        settings_hold_action(&settings_page) != SETTINGS_NO_ACTION) {
        uint32_t elapsed = now_ms - keys->pressed_since_ms;
        const unsigned duration = key_timing_default.enter_long_ms;
        if (elapsed >= duration) elapsed = duration;
        progress = (elapsed / 50u * 50u) * 100u / duration;
    }
    const bool changed = progress != settings_page.hold_percent;
    settings_page.hold_percent = progress;
    return changed;
}

static bool update_manual_ir_hold(const KeyFilter *keys, KeyEvent event,
                                  uint8_t raw_keys, uint32_t now_ms)
{
    enum { HOLD_MS = 2000u };
    static bool holding;
    static bool wait_for_release;
    const uint8_t previous = ui.ir_hold_percent;
    if (wait_for_release && raw_keys == 0u && keys->stable == 0u && keys->candidate == 0u &&
        (uint32_t)(now_ms - keys->candidate_since_ms) >= key_timing_default.debounce_ms)
        wait_for_release = false;
    if (wait_for_release || settings_active || !program_screen_ir_ready(&ui) ||
        keys->stable != KEY_RAW_MINUS || keys->suppress_until_release ||
        (raw_keys && raw_keys != KEY_RAW_MINUS)) {
        holding = false;
    } else if (event.key == KEY_RAW_MINUS && event.kind == KEY_EVENT_SHORT) {
        holding = true;
    }

    if (!holding) {
        ui.ir_hold_percent = 0u;
    } else if (raw_keys == KEY_RAW_MINUS) {
        const uint32_t elapsed = now_ms - keys->pressed_since_ms;
        if (elapsed >= HOLD_MS) {
            ui.ir_hold_percent = 100u;
            holding = false;
            wait_for_release = true;
            if (ui.action_request == PROGRAM_ACTION_NONE)
                ui.action_request = PROGRAM_ACTION_MEASURE_IR;
        } else ui.ir_hold_percent = (uint8_t)(elapsed * 100u / HOLD_MS);
    }
    return previous != ui.ir_hold_percent;
}

static bool publish_ir_result(const ProgramRunReport *report)
{
    IrOutput measured = {
        .phase = IR_DONE, .result_valid = report->ir_valid,
        .pack_mohm = report->ir_cell_mohm,
        .pack_reference_mv = report->ir_pack_reference_mv,
        .cell_valid_mask = report->ir_cell_mask
    };
    for (unsigned i = 0u; i < 6u; ++i)
        measured.cell_mohm[i] = report->ir_cells_mohm[i];
    program_screen_set_ir_result(&ui, &measured);
    return ui.ir_outcome == RESISTANCE_RESULT_DONE;
}

static ResistanceMeasurementOutcome run_manual_resistance(
    bool hardware_time, bool *watchdog_started, FanThermal *thermal)
{
    ProgramRunReport report = {0};
    ProgramRunResult result = run_discharge_program(hardware_time,
        watchdog_started, thermal, discharge_chemistry(ui.chemistry),
        ui.cells, (uint16_t)ui.targets[ui.chemistry][2],
        DISCHARGE_CONTROL_TARGET_MA, false, true, global_settings.input_source,
        (uint16_t)global_settings.min_input_mv, (ProgramRunLimits){0},
        0, 0, &report);
    ui.last_run_reason = (uint8_t)report.reason;
    ui.last_run_ir_detail = report.ir_detail;
    ui.last_run_elapsed_ms = report.elapsed_ms;
    ui.last_run_adc_value_detail = report.adc_value_detail;
    ui.last_run_adc_value_raw = report.adc_value_raw;
    ui.last_run_adc_value_pack_mv = report.adc_value_pack_mv;
    ui.last_run_adc_value_cell_mv = report.adc_value_cell_mv;
    if (result == PROGRAM_RUN_STOPPED) return RESISTANCE_RESULT_ABORTED;
    if (result == PROGRAM_RUN_DONE) {
        if (report.ir_valid && publish_ir_result(&report)) return RESISTANCE_RESULT_DONE;
        ui.last_run_reason = RUN_REASON_IR_READING;
    }
    ChargerFault fault = report.fault_code;
    if (!fault) fault = result == PROGRAM_RUN_DONE ? CHARGER_FAULT_IR :
        error_program_fault((uint8_t)report.reason, report.adc_value_detail,
                            result == PROGRAM_RUN_REJECTED);
    program_screen_report_fault(&ui, PROGRAM_STATUS_FAULT, fault);
    return RESISTANCE_RESULT_FAILED;
}

static void show_update_blocked(bool battery_present)
{
    if (!settings_active) open_settings();
    if (battery_present)
        settings_update_battery_present(&settings_page);
    else settings_update_failed(&settings_page);
    if (!draw_active()) display_probe_forever();
}

static void show_update_confirmation(void)
{
    if (!settings_active) open_settings();
    settings_update_confirm_unplugged(&settings_page);
    if (!draw_active()) display_probe_forever();
}

static void request_system_reset(void)
{
    board_idle_exit();
    lcd_cancel_rect();
    volatile uint32_t *aircr = (volatile uint32_t *)(uintptr_t)0xE000ED0Cu;
    uint32_t priority_group = *aircr & 0x700u;
    __asm__ volatile ("cpsid i" ::: "memory");
    __asm__ volatile ("dsb" ::: "memory");
    *aircr = 0x05FA0004u | priority_group;
    __asm__ volatile ("dsb" ::: "memory");
    for (;;) { }
}

static void request_update_wizard(void)
{
    /* The caller has verified HARD_OFF. A connected emulator can still
     * supply voltage at OUT and the balance taps during the handoff. */
    __asm__ volatile ("cpsid i" ::: "memory");
    if (update_marker_prepare()) {
        usb_hid_hw_stop();
        request_system_reset();
    }
    __asm__ volatile ("cpsie i" ::: "memory");
    show_update_blocked(false);
}

static void display_probe_forever(void)
{
    /* A failed LCD write must never leave the power-stage pins active. */
    board_idle_exit();
    lcd_cancel_rect();
    /* If panel identification fails, cycle the two known initialization
     * profiles and display test colors to verify the write path. */
    for (;;) {
        safe_io_disarm();
        if (!board_safe_check() ||
            !lcd_probe_color(&screen, 0x83u, 0xF800u,
                                board_delay_ms, 0)) break;
        board_delay_ms(0, 1500u);
        safe_io_disarm();
        if (!board_safe_check() ||
            !lcd_probe_color(&screen, 0x98u, 0x07E0u,
                                board_delay_ms, 0)) break;
        board_delay_ms(0, 1500u);
    }
    fan_stop();
    key_sound_stop();
    for (;;) board_safe_boot();
}

static bool load_settings(void)
{
    SettingsStoreSnapshot persisted;
    settings_store_load_all(&persisted);
    backlight_level = persisted.display.backlight;
    key_sound_level = (KeySoundLevel)persisted.display.key_sound;
    if (!backlight_on(backlight_levels[backlight_level])) return false;
    ProgramScreenProfiles profiles;
    settings_binding_load(&persisted, &global_settings, &profiles);
    (void)program_screen_apply_profiles(&ui, &profiles);
    return true;
}

void app_main(void)
{
    if (!board_safe_check()) goto fail_closed;
    clock_fast = board_clock_72m();
    bool hardware_time = monotonic_init(clock_fast ? 72000u : 8000u);
    fan_thermal_init(&fan_thermal, monotonic_ms());
    fan_init();
    bool lcd_ready = lcd_init(&screen, board_delay_ms, 0);
    if (!backlight_on(BACKLIGHT_MID)) goto fail_closed;
    key_sound_init();
    if (!lcd_ready)
        display_probe_forever();
    lcd_dma_init(clock_fast && hardware_time);
    program_screen_init(&ui);
    if (!load_settings()) goto fail_closed;
    settings_active = false;

    PdStatusBus pd_bus;
    bool pd_bus_ready = false;
    volatile uint32_t *const reset_clock = (volatile uint32_t *)0x40021024u;
    const uint32_t reset_clock_status = *reset_clock;
    boot_reset_flags = reset_clock_status & 0xFC000000u;
    *reset_clock = (reset_clock_status & 1u) | (1u << 24);
    if (crash_record[0] == 0x46364236u) {
        for (unsigned i = 0u; i < 4u; ++i)
            boot_fault[i] = crash_record[i + 1u];
    }
    crash_record[0] = 0u;
    if ((boot_reset_flags & ((1u << 29) | (1u << 30))) || boot_fault[0]) {
        program_screen_report_fault(&ui, PROGRAM_STATUS_FAULT, CHARGER_FAULT_CONTROLLER_RESET);
    }
    /* The Wizard starts USBD before any external PD setup. */
    (void)usb_hid_hw_start();
    /* Runtime USB also enables interrupts when its controller is ready. */
    __asm__ volatile ("cpsie i" ::: "memory");
    KeyFilter keys;
    uint32_t now_ms = monotonic_ms();
    /* The zero-compare idle state is entered once after the first passive
     * no-battery scan. Any guard failure latches it off until reboot. */
    bool idle_pending = true;
    bool idle_active = false;
    uint32_t idle_preflight_started_ms = now_ms;
    uint32_t idle_guard_ms = 0u;
    key_filter_init(&keys, now_ms, keys_raw_pressed());
    UpdateChord update_chord;
    update_chord_init(&update_chord, keys_raw_pressed());
    bool update_confirmation_armed = false;
    bool fwdgt_started = false;
    bool fan_adc_ready = fan_sensor_init();
    bool input_ready = fan_adc_ready && input_init();
    bool battery_ready = fan_adc_ready && battery_measure_init();
    bool output_current_ready = fan_adc_ready && output_current_init();
    uint32_t last_pd_poll_ms = now_ms - 300u;
    InputSample fan_input = {0};
    bool external_input_present = false;
    bool first_draw = true;
    uint32_t last_input_sample_ms = now_ms - 500u;
    uint32_t last_battery_sample_ms = now_ms - 1000u;
    uint32_t last_output_current_sample_ms = now_ms - 500u;
    uint32_t last_rest_sample_ms = now_ms - RESISTANCE_BASELINE_INTERVAL_MS;
    ResistanceBaseline idle_baseline = {0};
    uint32_t last_animation_ms = now_ms;
    for (;;) {
        uint32_t before_delay_ms = now_ms;
        unsigned delay_ms = 5u;
        while (delay_ms && (lcd_rect_pending() || dirty_pending())) {
            if (!service_display()) display_probe_forever();
            board_delay_ms(0, 1u);
            --delay_ms;
        }
        board_delay_ms(0, delay_ms);
        if (!hardware_time) monotonic_advance_ms(5u);
        now_ms = monotonic_ms();
        UsbDiagSnapshot snapshot = usb_snapshot(now_ms);
        UsbDiagControl usb_control = usb_hid_hw_poll(&snapshot);
        /* SysTick just completed five 1-ms waits. If DWT time did not
         * advance, timed ADC guards would never run while the watchdog
         * could still be reloaded by this loop. Latch the timer off. */
        if (idle_active && now_ms == before_delay_ms) {
            board_idle_exit();
            idle_active = false;
        }
        if (idle_active &&
            (uint32_t)(now_ms - idle_guard_ms) > 250u) {
            /* A delayed main-loop pass is not a valid 100-ms monitor. */
            board_idle_exit();
            idle_active = false;
        } else if (idle_active &&
            (uint32_t)(now_ms - idle_guard_ms) >= 100u) {
            uint16_t guarded_output_mv = 0u;
            bool guard_ok = battery_update_sense_idle(&guarded_output_mv);
            InputSample guarded_input = {0};
            guard_ok = guard_ok && input_ready &&
                       input_read(&guarded_input) &&
                       idle_input_voltage_ok(&guarded_input);
            if (guard_ok) usb_idle_output_mv = guarded_output_mv;
            if (!guard_ok) {
                board_idle_exit();
                idle_active = false;
            }
            idle_guard_ms = now_ms;
        }
        if (idle_active) {
            if (!board_idle_maintain()) goto fail_closed;
        } else
        {
            safe_io_disarm();
            if (!board_safe_check()) goto fail_closed;
        }
        /* Feed only after the current hardware state has passed readback.
         * A stalled ADC/display/control loop then gets an independent reset. */
        if (fwdgt_started) fwdgt_feed();
        if ((uint32_t)(now_ms - fan_thermal.last_sample_ms) >= 1000u) {
            uint16_t thermistor_raw = 0u;
            if (!fan_adc_ready) fan_adc_ready = fan_sensor_init();
            bool sample_ok = fan_adc_ready &&
                             fan_sensor_read(&thermistor_raw);
            if (!sample_ok) fan_adc_ready = false;
            fan_thermal_sample(&fan_thermal, now_ms, sample_ok, thermistor_raw);
        }
        bool sample_input = (uint32_t)(now_ms - last_input_sample_ms) >= 500u;
        /* STOP and faults can change VIN. Take a fresh reading before a
         * result tone, rather than reusing the last active measurement. */
        sample_input = sample_input || pending_program_sound != PROGRAM_SOUND_NONE;
        if (sample_input) {
            fan_input = (InputSample){0};
            if (fan_adc_ready) {
                if (!input_ready) input_ready = input_init();
                if (input_ready) (void)input_read(&fan_input);
            }
            /* Navigation is available on 5 V USB as well as on DC IN.
             * This is presence detection, independent of regulator limits. */
            const uint16_t min_input_mv = external_input_present ? 4000u : 4500u;
            external_input_present = fan_input.voltage_valid &&
                                     fan_input.voltage_mv >= min_input_mv;
            program_screen_set_input(&ui, &fan_input);
            last_input_sample_ms = now_ms;
        }
        if (sound_input_ok(&fan_input)) {
            if (pending_program_sound != PROGRAM_SOUND_NONE)
                play_program_tone(pending_program_sound, now_ms);
            key_sound_tick(now_ms);
        } else key_sound_stop();
        pending_program_sound = PROGRAM_SOUND_NONE;
        bool battery_sampled = false;
        if ((uint32_t)(now_ms - last_battery_sample_ms) >= 1000u) {
            BatterySample battery;
            zero_memory(&battery, sizeof(battery));
            if (fan_adc_ready) {
                if (!battery_ready) battery_ready = battery_measure_init();
                if (battery_ready) {
                    (void)battery_read_pack(&battery);
                    read_program_taps(&battery, ui.chemistry);
                    if (battery_passive_mux_faulted()) goto fail_closed;
                }
            }
            program_screen_set_battery(&ui, &battery);
            if (idle_pending) {
                uint16_t idle_output_mv = 0u;
                InputSample fresh_input = {0};
                bool skip = !clock_fast || !hardware_time ||
                    battery.cell_valid_mask != 0u ||
                    (uint32_t)(now_ms - idle_preflight_started_ms) >= 5000u;
                if (!skip && input_ready && battery_ready &&
                    input_read(&fresh_input)) {
                    /* An unknown or unsupported source, or ambiguous battery
                     * reading, latches idle off. Only transient ADC setup/read
                     * failures above get another attempt, for at most 5 s. */
                    idle_pending = false;
                    if (idle_input_voltage_ok(&fresh_input) &&
                        battery_update_sense_idle(&idle_output_mv)) {
                        if (!fwdgt_start()) goto fail_closed;
                        fwdgt_started = true;
                        if (!board_idle_enter()) goto fail_closed;
                        idle_active = true;
                        idle_guard_ms = now_ms;
                        usb_idle_output_mv = idle_output_mv;
                    } else skip = true;
                }
                if (skip) {
                    idle_pending = false;
                }
            }
            last_battery_sample_ms = now_ms;
            battery_sampled = true;
        }
        const bool meter_changed =
            program_screen_update_balance_meter(&ui, external_input_present);
        if (meter_changed) {
            const uint8_t pressed = keys_raw_pressed();
            key_filter_init(&keys, now_ms, pressed);
            update_chord_init(&update_chord, pressed);
            update_confirmation_armed = false;
            if (ui.balance_meter_only) {
                settings_active = false;
                idle_pending = false;
                if (idle_active) {
                    board_idle_exit();
                    idle_active = false;
                    if (!board_safe_check()) goto fail_closed;
                }
                key_sound_stop();
                fan_stop();
                fan_thermal.fan_on = false;
            }
        }
        /* Decide the first screen after both VIN and the taps have been read.
         * The meter still runs the passive samplers and guard checks above. */
        if (first_draw || meter_changed ||
            (ui.balance_meter_only && battery_sampled)) {
            if (!draw_active()) display_probe_forever();
            now_ms = monotonic_ms();
            last_animation_ms = now_ms;
            first_draw = false;
        }
        if (ui.balance_meter_only) {
            idle_baseline = (ResistanceBaseline){0};
            if (usb_control.command == USB_DIAG_COMMAND_SETTING)
                usb_hid_hw_ack_setting(false);
            continue;
        }
        /* USB-PD status must remain readable with a cell connected so a
         * future preflight can inspect the source. This is read-only: the
         * safe-output readback above is mandatory, and START stays blocked. */
        if (!ui.running && hardware_time &&
            (uint32_t)(now_ms - last_pd_poll_ms) >= 300u) {
            last_pd_poll_ms = now_ms;
            PdTelemetry telemetry = {.state = PD_TELEMETRY_IO_ERROR};
            if (!pd_bus_ready)
                pd_bus_ready = pd_status_bus_init_device(
                    &pd_bus, clock_fast ? 72u : 8u);
            if (pd_bus_ready) {
                SourceStatusPdPort port = {
                    .context = &pd_bus,
                    .now_ms = pd_telemetry_now,
                    .read_register = pd_status_port_read_register
                };
                SourceStatus status;
                SourceStatusError error = source_status_poll_pd(
                    &port, &status);
                if (error == SOURCE_STATUS_OK &&
                    source_status_is_fresh(&status, monotonic_ms())) {
                    telemetry.state = PD_TELEMETRY_CONTRACT;
                    telemetry.contract_mv =
                        status.limits.max_voltage_mv;
                    telemetry.contract_ma =
                        status.limits.max_current_ma;
                    telemetry.available_power_w = (uint16_t)(
                        status.limits.available_power_mw / 1000u);
                } else if (error == SOURCE_STATUS_NO_CONTRACT)
                    telemetry.state = PD_TELEMETRY_NO_CONTRACT;
                else if (error == SOURCE_STATUS_SLOW_READ)
                    telemetry.state = PD_TELEMETRY_SLOW_READ;
            }
            program_screen_set_pd_telemetry(&ui, &telemetry);
            now_ms = monotonic_ms();
        }
        if ((uint32_t)(now_ms - last_output_current_sample_ms) >= 500u) {
            OutputCurrentSample current;
            zero_memory(&current, sizeof(current));
            if (fan_adc_ready) {
                if (!output_current_ready)
                    output_current_ready = output_current_init();
                if (output_current_ready)
                    (void)output_current_read(ui.battery.pack_valid,
                                              ui.battery.pack_mv, &current);
            }
            /* The stage is OFF in this loop. Hide a small ADC zero-offset
             * in telemetry only; control frames retain unmodified current. */
            if (current.current_valid && current.current_ma < 20u) {
                current.current_ma = 0u;
                current.direction = OUTPUT_CURRENT_ZERO;
            }
            program_screen_set_output_current(&ui, &current);
            last_output_current_sample_ms = now_ms;
        }
        fan_update(&fan_thermal, now_ms,
                   fan_input.voltage_valid ? fan_input.voltage_mv : 0u, false);
        uint8_t raw_keys = keys_raw_pressed();
        if (usb_control.command == USB_DIAG_COMMAND_WIZARD && !ui.fault_pending &&
            !ui.running && !ui.dc_power_selected) {
            safe_io_disarm();
            idle_pending = false;
            idle_active = false;
            if (!board_safe_check() || battery_passive_mux_faulted())
                goto fail_closed;
            request_update_wizard();
            now_ms = monotonic_ms();
        }
        if (usb_control.command == USB_DIAG_COMMAND_SETTING)
            usb_hid_hw_ack_setting(usb_save_setting(&usb_control));
        if (usb_control.command == USB_DIAG_COMMAND_ADC_BENCHMARK) {
            adc_benchmark = (ControlAdcBenchmark){
                .sequence = (uint8_t)(adc_benchmark.sequence + 1u),
                .result = ADC_BENCHMARK_UNAVAILABLE
            };
            if (clock_fast && hardware_time && !settings_active && !ui.running &&
                !ui.fault_pending && !ui.dc_power_selected && board_passive_mux_check(0u)) {
                control_adc_benchmark(&adc_benchmark);
                if (!board_passive_mux_check(0u)) goto fail_closed;
                now_ms = monotonic_ms();
            }
        }
        if (raw_keys != 0u &&
            raw_keys != (KEY_RAW_PLUS | KEY_RAW_MINUS))
            update_confirmation_armed = false;
        if (update_chord_poll(&update_chord, now_ms, raw_keys) && !ui.fault_pending) {
            /* The updater handoff always starts from HARD_OFF. */
            board_idle_exit();
            idle_active = false;
            uint16_t output_mv = 0u;
            bool sense_idle = false;
            if (battery_ready)
                sense_idle = battery_update_sense_idle(&output_mv);
            bool battery_present =
                output_mv >= BATTERY_UPDATE_IDLE_OUTPUT_MAX_MV ||
                ui.battery.cell_valid_mask != 0u;
            safe_io_disarm();
            if (!board_safe_check()) goto fail_closed;
            if (keys_raw_pressed() ==
                (KEY_RAW_PLUS | KEY_RAW_MINUS)) {
                if (!sense_idle || battery_present) {
                    update_confirmation_armed = false;
                    show_update_blocked(battery_present);
                } else if (!update_confirmation_armed) {
                    update_confirmation_armed = true;
                    show_update_confirmation();
                }
                else {
                    key_sound_stop();
                    fan_stop();
                    backlight_off();
                    safe_io_disarm();
                    if (!board_safe_check()) goto fail_closed;
                    request_system_reset();
                }
            }
            now_ms = monotonic_ms();
            last_animation_ms = now_ms;
        }
        KeyEvent key_event = key_filter_poll(
            &keys, &key_timing_default, now_ms, raw_keys);
        const bool hold_changed = update_settings_hold(&keys, raw_keys, now_ms);
        const bool ir_hold_changed = update_manual_ir_hold(&keys, key_event, raw_keys, now_ms);
        if (ir_hold_changed && !settings_active && program_screen_ir_ready(&ui) &&
            !program_screen_draw_ir_footer(&ui, strip, LCD_STRIP_PIXELS, lcd_update))
            display_probe_forever();
        if (key_event.kind == KEY_EVENT_LONG &&
            key_event.key == KEY_RAW_ENTER) {
            if (ui.program_status == PROGRAM_STATUS_STARTING ||
                ui.program_status == PROGRAM_STATUS_DC_ON ||
                ui.program_status == PROGRAM_STATUS_CHARGING ||
                ui.program_status == PROGRAM_STATUS_DISCHARGING ||
                ui.program_status == PROGRAM_STATUS_BALANCING ||
                ui.program_status == PROGRAM_STATUS_REST ||
                ui.program_status == PROGRAM_STATUS_STOPPING) {
                /* A long ENTER is an immediate hard stop during any active
                 * program. Settings writes and LCD navigation must not
                 * delay a future 10-ms regulator or output shutdown. */
                board_idle_exit();
                idle_active = false;
                idle_pending = false;
                safe_io_disarm();
                if (!board_safe_check()) goto fail_closed;
                program_screen_set_program_status(&ui, PROGRAM_STATUS_IDLE);
                play_program_tone(PROGRAM_SOUND_STOPPED, monotonic_ms());
            } else {
                SettingsActionKind settings_action = navigate_long_enter();
                if (settings_action == SETTINGS_SYSTEM_UPGRADE ||
                    settings_action == SETTINGS_FACTORY_RESET) {
                    board_idle_exit();
                    idle_pending = false;
                    idle_active = false;
                    if (!board_safe_check() || battery_passive_mux_faulted())
                        goto fail_closed;
                    key_sound_stop();
                    if (settings_action == SETTINGS_SYSTEM_UPGRADE)
                        request_update_wizard();
                    else {
                        if (settings_store_reset()) request_system_reset();
                        if (!load_settings()) goto fail_closed;
                        settings_restore_after_save_failure(&settings_page,
                            backlight_level, (unsigned)key_sound_level,
                            &global_settings);
                    }
                }
                play_key_tone(now_ms);
            }
            if (!draw_active()) display_probe_forever();
            now_ms = monotonic_ms();
            last_animation_ms = now_ms;
        } else if (hold_changed && key_event.kind == KEY_EVENT_NONE) {
            if (!draw_active()) display_probe_forever();
        }
        const bool ir_key = !settings_active && ui.page == PROGRAM_SCREEN_CELLS &&
                            key_event.key == KEY_RAW_MINUS;
        bool menu_key = !ir_key && (key_event.kind == KEY_EVENT_SHORT ||
                                   key_event.kind == KEY_EVENT_REPEAT);
        if (menu_key)
            navigate(key_event.key,
                     key_event.kind == KEY_EVENT_REPEAT);
        ProgramActionRequest action = program_screen_take_action_request(&ui);
        bool usb_rejected = false;
        if (usb_control.command == USB_DIAG_COMMAND_RESISTANCE &&
            action == PROGRAM_ACTION_NONE && usb_ir_ready()) {
            ui.page = PROGRAM_SCREEN_CELLS;
            action = PROGRAM_ACTION_MEASURE_IR;
        } else if (usb_control.command == USB_DIAG_COMMAND_STOP && !ui.fault_pending) {
            action = PROGRAM_ACTION_STOP;
        } else if (usb_control.command == USB_DIAG_COMMAND_PROGRAM_OPTIONS &&
                   action == PROGRAM_ACTION_NONE && !ui.running && !ui.fault_pending &&
                   !settings_active && !ui.editing && !ui.balance_meter_only) {
            const DcPowerSettings requested = {usb_control.target_mv, usb_control.current_ma};
            if (dc_power_settings_valid(requested)) {
                program_screen_select_dc_power(&ui, true, requested.voltage_mv, requested.current_ma);
                if (ui.dc_power_selected) action = PROGRAM_ACTION_START;
            }
            if (action != PROGRAM_ACTION_START) {
                program_screen_report_fault(&ui, PROGRAM_STATUS_REJECTED, CHARGER_FAULT_DC_MODE);
                usb_rejected = true;
            }
        } else if (usb_control.command == USB_DIAG_COMMAND_START &&
                   action == PROGRAM_ACTION_NONE && !ui.running && !ui.fault_pending) {
            if (usb_apply_program(&usb_control)) action = PROGRAM_ACTION_START;
            else if (ui.dc_power_selected) {
                settings_active = false;
                program_screen_report_fault(&ui, PROGRAM_STATUS_REJECTED, CHARGER_FAULT_DC_MODE);
                usb_rejected = true;
            }
            else if (!settings_active) {
                program_screen_report_fault(&ui, PROGRAM_STATUS_REJECTED, CHARGER_FAULT_BATTERY_TYPE);
                usb_rejected = true;
            }
        }
        if (menu_key || usb_rejected || action != PROGRAM_ACTION_NONE) {
            if (action == PROGRAM_ACTION_SETTINGS) {
                open_settings();
                key_filter_init(&keys, now_ms, raw_keys);
            } else if (action == PROGRAM_ACTION_MEASURE_IR && program_screen_ir_ready(&ui)) {
                idle_baseline = (ResistanceBaseline){0};
                board_idle_exit();
                idle_active = false;
                idle_pending = false;
                key_sound_stop();
                if (ui.program_status == PROGRAM_STATUS_FAULT ||
                    ui.program_status == PROGRAM_STATUS_REJECTED)
                    program_screen_set_program_status(&ui, PROGRAM_STATUS_IDLE);
                ++manual_ir_sequence;
                manual_ir_outcome = RESISTANCE_RESULT_NONE;
                ui.ir_measuring = true;
                ui.ir_hold_percent = 0u;
                if (!draw_active() || !finish_display_frame()) display_probe_forever();
                const uint32_t tone_ms = sound_input_ok(&ui.input) ?
                    key_sound_start(key_sound_level, monotonic_ms()) : 0u;
                if (tone_ms) {
                    board_delay_ms(0, tone_ms);
                    key_sound_stop();
                }
                manual_ir_outcome = run_manual_resistance(hardware_time,
                    &fwdgt_started, &fan_thermal);
                ui.ir_measuring = false;
                if (!board_safe_check()) goto fail_closed;
                key_filter_init(&keys, monotonic_ms(), keys_raw_pressed());
            } else if (action == PROGRAM_ACTION_START) {
                const bool dc_requested = ui.dc_power_selected;
                const ResistanceBaseline startup_baseline = idle_baseline;
                idle_baseline = (ResistanceBaseline){0};
                key_sound_stop();
                usb_program_started_ms = now_ms;
                if (!dc_requested) log_program_begin(now_ms);
                ui.last_run_reason = RUN_REASON_NONE;
                ui.last_run_current_ma = 0u;
                ui.last_run_elapsed_ms = 0u;
                ui.last_run_input_mv = 0u;
                ui.last_run_pack_mv = 0u;
                ui.last_run_cell_mv = 0u;
                ui.last_run_direction = OUTPUT_CURRENT_ZERO;
                ui.last_run_adc_value_detail = 0u;
                ui.last_run_adc_repeat_count = 0u;
                ui.last_run_adc_value_raw = 0u;
                ui.last_run_adc_value_pack_mv = 0u;
                ui.last_run_adc_value_cell_mv = 0u;
                for (unsigned i = 0u; i < 3u; ++i)
                    ui.last_run_adc_current_raw_triplet[i] = 0u;
                ui.last_run_ir_detail = 0u;
                program_screen_clear_ir_result(&ui);
                program_screen_set_output_current(&ui, 0);
                DischargeChemistry chemistry =
                    discharge_chemistry(ui.chemistry);
                bool discharge_cell_count_ok =
                    (chemistry == DISCHARGE_CONTROL_NIMH ||
                     chemistry == DISCHARGE_CONTROL_NICD) &&
                    ui.cells >= 1u && ui.cells <= 15u;
                if (discharge_uses_lithium_limits(chemistry) &&
                    ui.cells >= 1u && ui.cells <= 6u)
                    discharge_cell_count_ok = true;
                bool discharge_requested =
                    !dc_requested && chemistry != DISCHARGE_CONTROL_CHEMISTRY_COUNT &&
                    discharge_cell_count_ok && ui.mode == PROGRAM_MODE_DISCHARGE &&
                    discharge_control_target_cell_valid(
                        chemistry, (uint16_t)ui.target_mv) &&
                    discharge_control_target_valid(ui.current_ma);
                bool charge_requested = false;
                bool storage_requested = false;
                const uint16_t stored_discharge_ma = ui.currents[ui.chemistry][1];
                NickelLeadConfig nickel_config = {0};
                bool nickel_requested = !dc_requested && nickel_config_from_screen(&nickel_config);
                bool nickel_initial_charge = nickel_requested &&
                    nickel_config.mode != NICKEL_LEAD_CYCLE_DISCHARGE_CHARGE &&
                    nickel_config.mode != NICKEL_LEAD_DISCHARGE;
                const LithiumChemistry lithium_chemistry = (LithiumChemistry)chemistry;
                const bool lithium_cells = !dc_requested && discharge_uses_lithium_limits(chemistry) &&
                                           ui.cells >= 1u && ui.cells <= 6u;
                const bool balance_only_requested = lithium_cells &&
                    ui.mode == PROGRAM_MODE_BALANCE_ONLY;
                charge_requested = lithium_cells &&
                    (ui.mode == PROGRAM_MODE_CHARGE || ui.mode == PROGRAM_MODE_BALANCE) &&
                    charge_control_target_valid(lithium_chemistry, false, (uint16_t)ui.target_mv,
                                                 ui.current_ma);
                storage_requested = lithium_cells && ui.mode == PROGRAM_MODE_STORAGE &&
                    charge_control_target_valid(lithium_chemistry, true, (uint16_t)ui.target_mv,
                                                 ui.current_ma) &&
                    discharge_control_target_valid(stored_discharge_ma);
                const bool start_supported = dc_requested || discharge_requested || charge_requested ||
                    storage_requested || balance_only_requested || nickel_requested;
                ChargerFault connection_fault = CHARGER_FAULT_NONE;
                if (start_supported) {
                    play_program_tone(dc_requested || storage_requested || balance_only_requested ?
                        PROGRAM_SOUND_STORAGE_START :
                        charge_requested || nickel_initial_charge ? PROGRAM_SOUND_CHARGE_START :
                        PROGRAM_SOUND_DISCHARGE_START, monotonic_ms());
                    ui.connection_issue = PROGRAM_CONNECTION_OK;
                }
                if (start_supported && !dc_requested && !balance_only_requested) {
                    if (!battery_ready && fan_adc_ready)
                        battery_ready = battery_measure_init();
                    if (battery_ready) {
                        BatterySample fresh = {0};
                        const bool inspect_taps =
                            discharge_uses_lithium_limits(chemistry);
                        const bool require_taps = chemistry == DISCHARGE_CONTROL_NAION ||
                            ui.mode == PROGRAM_MODE_BALANCE ||
                            (storage_requested && ui.cells > 1u);
                        const bool measured = battery_read_start_pack(&fresh);
                        if (measured && !fresh.reversed_polarity && inspect_taps)
                            read_program_taps(&fresh, ui.chemistry);
                        if (battery_passive_mux_faulted()) goto fail_closed;
                        battery_log.before = fresh;
                        connection_fault = measured ? program_screen_check_connection(
                            &ui, &fresh, inspect_taps, require_taps) :
                            CHARGER_FAULT_MEASUREMENT;
                    } else connection_fault = CHARGER_FAULT_MEASUREMENT;
                }
                if (connection_fault != CHARGER_FAULT_NONE) {
                    if (connection_fault == CHARGER_FAULT_REVERSED_POLARITY) {
                        board_idle_exit();
                        idle_active = false;
                        idle_pending = false;
                        if (!board_safe_check()) goto fail_closed;
                    }
                    program_screen_report_fault(&ui, PROGRAM_STATUS_REJECTED,
                                           connection_fault);
                    battery_log_finish(&battery_log, BATTERY_LOG_REJECTED,
                                       connection_fault, monotonic_ms(), 0u, 0u);
                } else if (start_supported) {
                    /* The controller owns TIMER0 and ADC0 until output stops.
                     * Display work runs in the time between ADC frames. */
                    board_idle_exit();
                    idle_active = false;
                    idle_pending = false;
                    program_screen_set_program_status(&ui, PROGRAM_STATUS_STARTING);
                    if (!draw_active()) display_probe_forever();
                    if (!storage_requested && !dc_requested) {
                        bool starting_charge = charge_requested;
                        starting_charge = starting_charge || nickel_initial_charge;
                        program_screen_set_program_status(&ui, balance_only_requested ?
                            PROGRAM_STATUS_BALANCING : starting_charge ?
                            PROGRAM_STATUS_CHARGING : PROGRAM_STATUS_DISCHARGING);
                        if (!draw_active()) display_probe_forever();
                    }
                    /* The preflight does not service queued display bands. */
                    if (!finish_display_frame()) display_probe_forever();
                    key_filter_init(&run_keys, monotonic_ms(),
                                       keys_raw_pressed());
                    run_strip_y = UI_SCREEN_HEIGHT;
                    run_last_refresh_ms = monotonic_ms();
                    run_last_poll_ms = run_last_refresh_ms - RUN_UI_POLL_MS;
                    run_refresh_pending = false;
                    run_enter_redirected = false;
                    const ProgramRunUi run_ui = {
                        .context = &ui,
                        .update = update_active_program,
                        .poll = poll_active_program
                    };
                    ProgramRunReport report = {0};
                    const ProgramRunLimits limits = {
                        .time_ms = global_settings.safety_timer_min * 60000u,
                        .capacity_mah = (uint16_t)global_settings.capacity_limit_mah
                    };
                    ProgramRunResult run_result = PROGRAM_RUN_REJECTED;
                    if (dc_requested) {
                        if (!pd_bus_ready)
                            pd_bus_ready = pd_status_bus_init_device(
                                &pd_bus, clock_fast ? 72u : 8u);
                        const SourceStatusPdPort dc_pd_port = {
                            .context = &pd_bus,
                            .now_ms = pd_telemetry_now,
                            .read_register = pd_status_port_read_register
                        };
                        const DcPowerSettings dc_settings = {ui.dc_voltage_mv, ui.dc_current_ma};
                        run_result = run_dc_power(hardware_time, &fwdgt_started, &fan_thermal,
                            dc_settings, global_settings.input_source,
                            (uint16_t)global_settings.min_input_mv,
                            (uint16_t)global_settings.max_input_power_w,
                            pd_bus_ready ? &dc_pd_port : 0, &run_ui, &report);
                        BatterySample output = {0};
                        (void)battery_read_pack_now(&output);
                        program_screen_set_battery(&ui, &output);
                    } else if (balance_only_requested) {
                        run_result = run_balance_only(hardware_time, &fwdgt_started, &fan_thermal,
                            lithium_chemistry, ui.input, global_settings.input_source,
                            (uint16_t)global_settings.min_input_mv, limits.time_ms,
                            &run_ui, &report);
                    } else if (nickel_requested) {
                        if (!pd_bus_ready)
                            pd_bus_ready = pd_status_bus_init_device(
                                &pd_bus, clock_fast ? 72u : 8u);
                        SourceStatusPdPort nickel_pd_port = {
                            .context = &pd_bus,
                            .now_ms = pd_telemetry_now,
                            .read_register = pd_status_port_read_register,
                            .read_step = pd_status_port_read_step,
                            .cancel_read = pd_status_port_cancel_read
                        };
                        run_result = nickel_run(hardware_time, &fwdgt_started,
                            &fan_thermal, &nickel_config,
                            global_settings.input_source,
                            (uint16_t)global_settings.min_input_mv,
                            (uint16_t)global_settings.max_input_power_w,
                            pd_bus_ready ? &nickel_pd_port : 0,
                            &run_ui, &report);
                    } else
                    if (storage_requested) {
                        LithiumDirection direction;
                        run_result = select_storage_direction(hardware_time, fwdgt_started,
                            chemistry, ui.cells, (uint16_t)ui.target_mv, &direction, &report);
                        if (run_result == PROGRAM_RUN_DONE) {
                            charge_requested = direction == LITHIUM_OUTPUT_CHARGE;
                            discharge_requested = direction == LITHIUM_OUTPUT_DISCHARGE;
                            if (charge_requested || discharge_requested) {
                                program_screen_set_program_status(&ui, charge_requested ?
                                    PROGRAM_STATUS_CHARGING : PROGRAM_STATUS_DISCHARGING);
                                if (!draw_active() || !finish_display_frame())
                                    display_probe_forever();
                            }
                        }
                    }
                    if (charge_requested) {
                        if (!pd_bus_ready)
                            pd_bus_ready = pd_status_bus_init_device(
                                &pd_bus, clock_fast ? 72u : 8u);
                        SourceStatusPdPort charge_pd_port = {
                            .context = &pd_bus,
                            .now_ms = pd_telemetry_now,
                            .read_register = pd_status_port_read_register,
                            .read_step = pd_status_port_read_step,
                            .cancel_read = pd_status_port_cancel_read
                        };
                        run_result = run_charge_program(
                            hardware_time, &fwdgt_started, &fan_thermal,
                            ui.cells, (uint16_t)ui.target_mv, ui.current_ma, lithium_chemistry,
                            storage_requested ? LITHIUM_STORAGE :
                            ui.mode == PROGRAM_MODE_BALANCE ? LITHIUM_BALANCE_CHARGE :
                                                        LITHIUM_CHARGE,
                            global_settings.holding_voltage,
                            global_settings.input_source,
                            (uint16_t)global_settings.min_input_mv,
                            (uint16_t)global_settings.max_input_power_w,
                            limits,
                            pd_bus_ready ? &charge_pd_port : 0,
                            &startup_baseline,
                            &run_ui, &report);
                    } else
                    if (discharge_requested) {
                        const uint16_t discharge_ma = storage_requested ?
                            stored_discharge_ma : ui.current_ma;
                        run_result = run_discharge_program(
                            hardware_time, &fwdgt_started, &fan_thermal,
                            chemistry, ui.cells,
                            (uint16_t)ui.target_mv, discharge_ma, storage_requested, false,
                            global_settings.input_source,
                            (uint16_t)global_settings.min_input_mv,
                            limits, &startup_baseline,
                            &run_ui, &report);
                    }
                    if (run_result == PROGRAM_RUN_STOPPED)
                        play_program_tone(PROGRAM_SOUND_STOPPED, monotonic_ms());
                    if (report.live_charge_ma || report.live_discharge_ma) {
                        const bool saved = board_safe_check() &&
                            settings_binding_save_run_currents(&ui, report.live_charge_ma,
                                                                report.live_discharge_ma);
                        program_screen_set_storage_error(&ui, !saved);
                    }
                    program_screen_set_output_current(&ui, 0);
                    ui.input.source = INPUT_SOURCE_UNKNOWN;
                    ui.input.limit_valid = false;
                    /* The regulator consumes raw ENTER. Ignore its release
                     * so the menu cannot interpret it as another START. */
                    key_filter_init(&keys, monotonic_ms(),
                                       keys_raw_pressed());
                    ui.last_run_reason = (uint8_t)report.reason;
                    ui.last_run_current_ma = report.current_ma;
                    ui.last_run_elapsed_ms = report.elapsed_ms;
                    ui.elapsed_ms = report.elapsed_ms;
                    ui.last_run_input_mv = report.input_mv;
                    program_screen_set_moved_mah(&ui, report.capacity_valid,
                                            report.moved_mah);
                    ui.last_run_pack_mv = report.pack_mv;
                    ui.last_run_cell_mv = report.cell_mv;
                    ui.last_run_direction = report.direction;
                    ui.last_run_adc_value_detail = report.adc_value_detail;
                    ui.last_run_adc_repeat_count = report.adc_repeat_count;
                    ui.last_run_adc_value_raw = report.adc_value_raw;
                    ui.last_run_adc_value_pack_mv =
                        report.adc_value_pack_mv;
                    ui.last_run_adc_value_cell_mv =
                        report.adc_value_cell_mv;
                    for (unsigned i = 0u; i < 3u; ++i)
                        ui.last_run_adc_current_raw_triplet[i] =
                            report.adc_current_raw_triplet[i];
                    ui.last_run_ir_detail = report.ir_detail;
                    if (run_result == PROGRAM_RUN_DONE || run_result == PROGRAM_RUN_STOPPED) {
                        program_screen_set_program_status(&ui, run_result == PROGRAM_RUN_DONE ?
                            PROGRAM_STATUS_DONE : PROGRAM_STATUS_STOPPED);
                    } else {
                        const bool rejected = run_result == PROGRAM_RUN_REJECTED;
                        ChargerFault fault = report.fault_code;
                        if (!fault) fault = error_program_fault((uint8_t)report.reason,
                                                                 report.adc_value_detail,
                                                                 rejected);
                        program_screen_report_fault(&ui, rejected ? PROGRAM_STATUS_REJECTED :
                                                               PROGRAM_STATUS_FAULT, fault);
                    }
                    const BatteryLogState log_state =
                        run_result == PROGRAM_RUN_DONE ? BATTERY_LOG_DONE :
                        run_result == PROGRAM_RUN_STOPPED ? BATTERY_LOG_STOPPED :
                        run_result == PROGRAM_RUN_REJECTED ? BATTERY_LOG_REJECTED :
                                                         BATTERY_LOG_FAULT;
                    if (!dc_requested) {
                        log_program_ir(&report);
                        battery_log_finish(&battery_log, log_state, ui.fault_code,
                                           monotonic_ms(), report.charged_mah,
                                           report.discharged_mah);
                    }
                    if (report.ir_valid &&
                        (run_result == PROGRAM_RUN_DONE ||
                         run_result == PROGRAM_RUN_STOPPED))
                        (void)publish_ir_result(&report);
                } else {
                    ui.last_run_reason = RUN_REASON_MODE;
                    ChargerFault fault = CHARGER_FAULT_BATTERY_TYPE;
                    program_screen_report_fault(&ui, PROGRAM_STATUS_REJECTED, fault);
                    battery_log_finish(&battery_log, BATTERY_LOG_REJECTED,
                                       fault, monotonic_ms(), 0u, 0u);
                }
            } else if (action == PROGRAM_ACTION_STOP) {
                const bool stopped_active = ui.running ||
                                            ui.program_status == PROGRAM_STATUS_STARTING;
                board_idle_exit();
                idle_active = false;
                idle_pending = false;
                safe_io_disarm();
                if (!board_safe_check()) goto fail_closed;
                program_screen_set_program_status(&ui, PROGRAM_STATUS_IDLE);
                if (stopped_active) play_program_tone(PROGRAM_SOUND_STOPPED, monotonic_ms());
                else key_sound_stop();
            }
            if (action == PROGRAM_ACTION_START || usb_rejected)
                queue_program_result_sound(ui.program_status);
            else if (menu_key && (action == PROGRAM_ACTION_SETTINGS ||
                     (action == PROGRAM_ACTION_NONE && key_event.kind == KEY_EVENT_SHORT)))
                play_key_tone(now_ms);
            if (!draw_active()) display_probe_forever();
            now_ms = monotonic_ms();
            last_animation_ms = now_ms;
        }
        if ((uint32_t)(now_ms - last_animation_ms) >= 240u) {
            program_screen_tick(&ui);
            if (!settings_active && !draw_active())
                display_probe_forever();
            last_animation_ms = monotonic_ms();
        }
        const DischargeChemistry chemistry = discharge_chemistry(ui.chemistry);
        if (!hardware_time || !fan_adc_ready || idle_active || !external_input_present ||
            !ui.battery.pack_valid || ui.running || ui.fault_pending || ui.dc_power_selected ||
            !discharge_uses_lithium_limits(chemistry) || chemistry == DISCHARGE_CONTROL_NAION) {
            idle_baseline = (ResistanceBaseline){0};
        } else if (now_ms - last_rest_sample_ms >= RESISTANCE_BASELINE_INTERVAL_MS) {
            const uint8_t mask = ui.battery.cell_valid_mask;
            uint8_t cells = ui.cells;
            if (mask) {
                cells = 1u;
                while (cells < 6u && mask >= (1u << cells)) ++cells;
            }
            if (cells >= 1u && cells <= 6u && (!mask || mask == (1u << cells) - 1u)) {
                sample_idle_resistance_baseline(&idle_baseline, chemistry, cells, mask);
                if (!board_safe_check()) goto fail_closed;
            } else idle_baseline = (ResistanceBaseline){0};
            last_rest_sample_ms = monotonic_ms();
        }
    }

fail_closed:
    lcd_cancel_rect();
    usb_hid_hw_stop();
    board_idle_exit();
    key_sound_stop();
    fan_stop();
    backlight_off();
    for (;;) board_safe_boot();
}
