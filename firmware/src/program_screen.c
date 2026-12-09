#include "program_screen.h"
#include "input_limits.h"
#include "lithium_logic.h"
#include "../ui/naion_profile.h"
#include "../ui/text_format.h"
#include "../ui/renderer_bitmap_font.h"
#include "../ui/menu_style.h"
#include "control_adc.h"
#include "error_messages.h"
#include "discharge_controller.h"

#define BG       MENU_BACKGROUND
#define CARD     MENU_SURFACE
#define SELECTED MENU_FOCUS
#define STOP     UI_COLOR_STOP
#define WHITE    MENU_INK
#define MUTED    MENU_MUTED
#define DIM      MENU_DIM_INK
#define LOCKED   MENU_DISABLED
#define DIVIDER  MENU_LINE
#define CHARGE_GREEN     0x2226u
#define DISCHARGE_ORANGE 0x51c4u
#define CHARGE_ACCENT    0x9f15u
#define DISCHARGE_ACCENT 0xfe10u
#define START_GREEN      0x4eafu
#define STOP_RED         0xeb2cu
#define DEFAULT_CARD     0x2a2cu
enum {
    ACTIVITY_SUMMARY_HEIGHT = 15u,
    CELLS_HEADER_INTERVAL_MS = 2000u
};
enum { IR_FOOTER_X = 82u, IR_FOOTER_Y = 109u, IR_FOOTER_WIDTH = 74u, IR_FOOTER_HEIGHT = 17u };

typedef struct { int min, max, step, factory; } Range;
static const Range cycle_count_range = {1, 5, 1, 1};
static const Range cycle_rest_range = {10, 120, 1, 10};
static const Range dc_voltage_range = {DC_POWER_MIN_MV, DC_POWER_MAX_MV, DC_POWER_STEP, DC_POWER_MIN_MV};
static const Range dc_current_range = {DC_POWER_MIN_MA, DC_POWER_MAX_MA, DC_POWER_STEP, DC_POWER_MIN_MA};
static const Range lithium_ranges[BATTERY_CHEM_COUNT][3] = {
    {{4150,4250,10,4200},{3750,3900,10,3850},{3000,3400,100,3300}},
    {{4050,4250,10,4100},{3700,3850,10,3800},{2900,3300,100,3200}},
    {{3580,3700,10,3600},{3250,3400,10,3300},{2600,3000,100,2900}},
    {{4250,4500,10,4350},{3850,3950,10,3900},{3100,3500,100,3400}},
    [BATTERY_CHEM_NAION] = {{3200,3950,10,3450},{3000,3300,10,3200},
                       {NAION_DISCHARGE_MIN_MV, NAION_DISCHARGE_MAX_MV,
                        100, NAION_DISCHARGE_DEFAULT_MV}}
};
static const ProgramMode lithium_modes[] = {
    PROGRAM_MODE_BALANCE, PROGRAM_MODE_CHARGE, PROGRAM_MODE_BALANCE_ONLY,
    PROGRAM_MODE_STORAGE, PROGRAM_MODE_DISCHARGE
};
static const ProgramMode nickel_modes[] = {
    PROGRAM_MODE_CHARGE, PROGRAM_MODE_DISCHARGE, PROGRAM_MODE_REPEAK,
    PROGRAM_MODE_CYCLE_CD, PROGRAM_MODE_CYCLE_DC
};
static const ProgramMode lead_modes[] = {
    PROGRAM_MODE_PB_NORMAL, PROGRAM_MODE_PB_AGM, PROGRAM_MODE_PB_COLD, PROGRAM_MODE_DISCHARGE
};
static const char *const chemistry_names[] = {
    "LiPo", "LiIon", "LiFe", "LiHV", "NiMH", "NiCd", "Pb", "NaIon",
    [BATTERY_CHEM_COUNT] = "DC Power"
};
/* The final selector entry preserves the last battery profile. */
enum { DC_POWER_OPTION = BATTERY_CHEM_COUNT, BATTERY_OPTION_COUNT = DC_POWER_OPTION + 1u };
static const char *const field_menu_names[] = {
    "Battery", "Cells", "Mode", "Target", "Current"
};
static const uint8_t nominal_tenths[] = {37,36,33,38,12,12,20,30};

static bool lithium_chemistry(BatteryChemistry chemistry)
{ return chemistry <= BATTERY_CHEM_LIHV || chemistry == BATTERY_CHEM_NAION; }
static bool lithium(const ProgramScreen *screen)
{ return lithium_chemistry(screen->chemistry); }
static bool nickel(const ProgramScreen *screen)
{ return screen->chemistry == BATTERY_CHEM_NIMH || screen->chemistry == BATTERY_CHEM_NICD; }
static bool discharge(const ProgramScreen *screen) { return screen->mode == PROGRAM_MODE_DISCHARGE; }
static bool storage_currents(const ProgramScreen *screen)
{ return lithium(screen) && screen->mode == PROGRAM_MODE_STORAGE; }

static bool cycle_fields(const ProgramScreen *screen)
{ return nickel(screen) && (screen->mode == PROGRAM_MODE_CYCLE_CD ||
                       screen->mode == PROGRAM_MODE_CYCLE_DC); }

static bool repeak_fields(const ProgramScreen *screen)
{ return nickel(screen) && screen->mode == PROGRAM_MODE_REPEAK; }

uint8_t program_screen_cell_count(const ProgramScreen *screen)
{
    return screen->mode == PROGRAM_MODE_BALANCE_ONLY && !screen->dc_power_selected ?
        battery_cell_count(screen->battery.cell_valid_mask) : screen->cells;
}

static unsigned program_field_count(const ProgramScreen *screen)
{
    if (screen->dc_power_selected) return 3u;
    if (screen->mode == PROGRAM_MODE_BALANCE_ONLY) return 3u;
    if (screen->page == PROGRAM_SCREEN_LIMITS) return 4u;
    if (cycle_fields(screen)) return 7u;
    return storage_currents(screen) || repeak_fields(screen) ? 6u : 5u;
}

static unsigned program_field_at(const ProgramScreen *screen, unsigned row)
{
    static const uint8_t dc_fields[] = {
        PROGRAM_FIELD_CHEMISTRY, PROGRAM_EXTRA_FIELD_DC_VOLTAGE, PROGRAM_EXTRA_FIELD_DC_CURRENT
    };
    static const uint8_t limits[] = {
        PROGRAM_FIELD_CURRENT, PROGRAM_EXTRA_FIELD_DISCHARGE_CURRENT,
        PROGRAM_EXTRA_FIELD_DISCHARGE_TARGET, PROGRAM_EXTRA_FIELD_BACK
    };
    if (screen->dc_power_selected) return dc_fields[row];
    if (screen->page == PROGRAM_SCREEN_LIMITS) return limits[row];
    if (cycle_fields(screen)) {
        if (row == 5u) return PROGRAM_EXTRA_FIELD_CYCLE_COUNT;
        if (row == 6u) return PROGRAM_EXTRA_FIELD_CYCLE_REST;
        if (!screen->running && row == 4u) return PROGRAM_EXTRA_FIELD_LIMITS;
        if (screen->program_status == PROGRAM_STATUS_DISCHARGING)
            return row == 3u ? PROGRAM_EXTRA_FIELD_DISCHARGE_TARGET :
                   row == 4u ? PROGRAM_EXTRA_FIELD_DISCHARGE_CURRENT : row;
    }
    if (row == 5u)
        return repeak_fields(screen) ? PROGRAM_EXTRA_FIELD_CYCLE_REST :
                                      PROGRAM_EXTRA_FIELD_DISCHARGE_CURRENT;
    return row;
}

static unsigned program_field_position(const ProgramScreen *screen, unsigned field)
{
    unsigned count = program_field_count(screen);
    for (unsigned row = 0u; row < count; ++row)
        if (program_field_at(screen, row) == field) return row;
    return count - 1u;
}

static bool current_field(unsigned field)
{ return field == PROGRAM_FIELD_CURRENT || field == PROGRAM_EXTRA_FIELD_DISCHARGE_CURRENT; }

static uint16_t current_field_value(const ProgramScreen *screen, unsigned field)
{
    if (screen->running && screen->run_current.target_ma &&
        ((screen->program_status == PROGRAM_STATUS_CHARGING &&
          field == PROGRAM_FIELD_CURRENT) ||
         (screen->program_status == PROGRAM_STATUS_DISCHARGING &&
          (field == PROGRAM_EXTRA_FIELD_DISCHARGE_CURRENT ||
           (field == PROGRAM_FIELD_CURRENT && discharge(screen))))))
        return screen->run_current.target_ma;
    return field == PROGRAM_EXTRA_FIELD_DISCHARGE_CURRENT ? screen->currents[screen->chemistry][1] :
                                                   screen->current_ma;
}

static const char *field_label(const ProgramScreen *screen, unsigned field)
{
    if (field == PROGRAM_EXTRA_FIELD_DC_VOLTAGE) return "Voltage";
    if (field == PROGRAM_EXTRA_FIELD_DC_CURRENT) return "Current";
    if (field == PROGRAM_EXTRA_FIELD_LIMITS) return "Limits";
    if (field == PROGRAM_EXTRA_FIELD_CYCLE_COUNT) return "Cycle count";
    if (field == PROGRAM_EXTRA_FIELD_CYCLE_REST) return "Cycle rest";
    if (field == PROGRAM_EXTRA_FIELD_BACK) return "Back";
    if (field == PROGRAM_EXTRA_FIELD_DISCHARGE_TARGET) return "Cutoff";
    if (field == PROGRAM_EXTRA_FIELD_DISCHARGE_CURRENT)
        return !screen->running || storage_currents(screen) ? "Discharge" : "Current";
    if (field == PROGRAM_FIELD_CURRENT &&
        (storage_currents(screen) || screen->page == PROGRAM_SCREEN_LIMITS))
        return "Charge";
    if (field == PROGRAM_FIELD_TARGET && discharge(screen)) return "Cutoff";
    if (field == PROGRAM_FIELD_TARGET && nickel(screen))
        return "Delta-V";
    return field < sizeof(field_menu_names) / sizeof(field_menu_names[0]) ?
           field_menu_names[field] : "";
}

static unsigned group(const ProgramScreen *screen)
{ return discharge(screen) ? 2u : screen->mode == PROGRAM_MODE_STORAGE ? 1u : 0u; }

static const ProgramMode *modes(const ProgramScreen *screen, unsigned *count)
{
    if (lithium(screen)) {
        *count = sizeof lithium_modes / sizeof lithium_modes[0];
        return lithium_modes;
    }
    if (nickel(screen)) { *count = 5u; return nickel_modes; }
    *count = 4u;
    return lead_modes;
}

static bool valid_mode(BatteryChemistry chemistry, ProgramMode mode)
{
    ProgramScreen temporary = {.chemistry = chemistry};
    unsigned count;
    const ProgramMode *choices = modes(&temporary, &count);
    for (unsigned i = 0u; i < count; ++i)
        if (choices[i] == mode) return true;
    return false;
}

static bool valid_value(int value, Range range)
{
    return value >= range.min && value <= range.max &&
           (value - range.min) % range.step == 0;
}

static Range charge_current_range(BatteryChemistry chemistry)
{
    return (Range){lithium_min_charge_current_ma((LithiumChemistry)chemistry),
                   10000, 100, 3000};
}

static bool valid_profile(BatteryChemistry chemistry,
                          const ProgramScreenProfile *profile)
{
    if (!profile || chemistry >= BATTERY_CHEM_COUNT ||
        !valid_mode(chemistry, (ProgramMode)profile->mode)) return false;
    unsigned cells = profile->cells;
    if (chemistry == BATTERY_CHEM_PB) {
        if (cells != 3u && cells != 6u) return false;
    } else if (lithium_chemistry(chemistry)) {
        if (cells < 1u || cells > 6u) return false;
    } else if (cells < 1u || cells > 15u) return false;
    if (!valid_value(profile->charge_current_ma, charge_current_range(chemistry)) ||
        !valid_value(profile->discharge_current_ma,
                     (Range){100, 2000, 100, 2000})) return false;
    if (lithium_chemistry(chemistry)) {
        for (unsigned group_index = 0u; group_index < 3u; ++group_index) {
            int target = group_index == 0u ? profile->charge_target_mv :
                         group_index == 1u ? profile->storage_target_mv :
                                             profile->discharge_target_mv;
            if (!valid_value(target,
                             lithium_ranges[chemistry][group_index]))
                return false;
        }
    } else if (chemistry == BATTERY_CHEM_PB) {
        if (!valid_value(profile->charge_target_mv,
                         (Range){2300, 2750, 10, 2400})) return false;
        if (!valid_value(profile->discharge_target_mv,
                         (Range){1800, 2000, 100, 1900})) return false;
    } else if (!valid_value(profile->charge_target_mv,
                            (Range){-12, -3, 1, -6}) ||
               !valid_value(profile->discharge_target_mv,
                            (Range){600, 1000, 100, 900})) return false;
    return true;
}

static const char *mode_name(ProgramMode mode)
{
    switch (mode) {
    case PROGRAM_MODE_BALANCE: return "Balance Charge";
    case PROGRAM_MODE_BALANCE_ONLY: return "Balance Only";
    case PROGRAM_MODE_CHARGE: return "Charge";
    case PROGRAM_MODE_STORAGE: return "Storage";
    case PROGRAM_MODE_DISCHARGE: return "Discharge";
    case PROGRAM_MODE_REPEAK: return "Re-Peak";
    case PROGRAM_MODE_CYCLE_CD: return "Cycle C>D";
    case PROGRAM_MODE_CYCLE_DC: return "Cycle D>C";
    case PROGRAM_MODE_PB_NORMAL: return "Normal";
    case PROGRAM_MODE_PB_AGM: return "AGM";
    case PROGRAM_MODE_PB_COLD: return "Cold";
    }
    return "?";
}

static bool target_range(const ProgramScreen *screen, Range *range)
{
    if (lithium(screen)) {
        *range = lithium_ranges[screen->chemistry][group(screen)];
        return true;
    }
    if (nickel(screen)) {
        *range = discharge(screen) ? (Range){600,1000,100,900}
                              : (Range){-12,-3,1,-6};
        return true;
    }
    if (discharge(screen)) { *range = (Range){1800,2000,100,1900}; return true; }
    *range = (Range){2300,2750,10,2400};
    return true;
}

static Range current_range(const ProgramScreen *screen, unsigned field)
{
    return discharge(screen) || field == PROGRAM_EXTRA_FIELD_DISCHARGE_CURRENT ?
        (Range){100,2000,100,2000} : charge_current_range(screen->chemistry);
}

static Range editor_range(const ProgramScreen *screen)
{
    if (screen->running && current_field(screen->focus) &&
        screen->run_current.min_ma) {
        return (Range){screen->run_current.min_ma, screen->run_current.max_ma,
                       100, 0};
    }
    if (screen->focus == PROGRAM_EXTRA_FIELD_DISCHARGE_TARGET)
        return (Range){600,1000,100,900};
    if (screen->focus == PROGRAM_EXTRA_FIELD_CYCLE_COUNT) return cycle_count_range;
    if (screen->focus == PROGRAM_EXTRA_FIELD_CYCLE_REST) return cycle_rest_range;
    if (screen->focus == PROGRAM_EXTRA_FIELD_DC_VOLTAGE) return dc_voltage_range;
    if (screen->focus == PROGRAM_EXTRA_FIELD_DC_CURRENT) return dc_current_range;
    if (screen->focus == PROGRAM_FIELD_CELLS)
        return screen->chemistry == BATTERY_CHEM_PB ? (Range){3,6,3,3}
             : lithium(screen) ? (Range){1,6,1,4} : (Range){1,15,1,4};
    Range range;
    if (screen->focus == PROGRAM_FIELD_TARGET && target_range(screen, &range)) return range;
    return current_range(screen, screen->focus);
}

static bool digit_editor(const ProgramScreen *screen)
{
    return current_field(screen->focus) ||
           screen->focus == PROGRAM_EXTRA_FIELD_DC_VOLTAGE ||
           screen->focus == PROGRAM_EXTRA_FIELD_DC_CURRENT ||
           (screen->focus == PROGRAM_FIELD_TARGET && lithium(screen));
}

static bool program_busy(const ProgramScreen *screen)
{ return screen->program_status == PROGRAM_STATUS_STARTING ||
         screen->program_status == PROGRAM_STATUS_CHARGING ||
         screen->program_status == PROGRAM_STATUS_DISCHARGING ||
         screen->program_status == PROGRAM_STATUS_BALANCING ||
         screen->program_status == PROGRAM_STATUS_REST ||
         screen->program_status == PROGRAM_STATUS_STOPPING ||
         screen->program_status == PROGRAM_STATUS_DC_ON; }

static bool locked(const ProgramScreen *screen, unsigned field)
{
    if (field == PROGRAM_FIELD_CELLS && screen->mode == PROGRAM_MODE_BALANCE_ONLY)
        return true;
    if (program_busy(screen)) {
        if (!screen->run_current.min_ma || screen->live_current_pending)
            return true;
        if (screen->program_status == PROGRAM_STATUS_CHARGING)
            return field != PROGRAM_FIELD_CURRENT;
        if (screen->program_status == PROGRAM_STATUS_DISCHARGING)
            return field != (storage_currents(screen) || cycle_fields(screen) ?
                             PROGRAM_EXTRA_FIELD_DISCHARGE_CURRENT :
                             PROGRAM_FIELD_CURRENT);
        return true;
    }
    Range range;
    return field == PROGRAM_FIELD_TARGET && !target_range(screen, &range);
}

static void load_profile(ProgramScreen *screen)
{
    screen->target_mv = screen->targets[screen->chemistry][group(screen)];
    screen->current_ma = screen->currents[screen->chemistry][discharge(screen) ? 1u : 0u];
    Range allowed = current_range(screen, PROGRAM_FIELD_CURRENT);
    if (screen->current_ma > (uint16_t)allowed.max)
        screen->current_ma = (uint16_t)allowed.max;
    if ((screen->focus == PROGRAM_EXTRA_FIELD_DISCHARGE_CURRENT &&
         !storage_currents(screen) && !cycle_fields(screen)) ||
        (screen->focus == PROGRAM_EXTRA_FIELD_DISCHARGE_TARGET && !cycle_fields(screen)))
        screen->focus = PROGRAM_FIELD_CURRENT;
    if (screen->page == PROGRAM_SCREEN_SETUP &&
        program_field_at(screen, program_field_position(screen, screen->focus)) != screen->focus)
        screen->focus = screen->dc_power_selected ? PROGRAM_EXTRA_FIELD_DC_CURRENT :
            screen->mode == PROGRAM_MODE_BALANCE_ONLY ? PROGRAM_FIELD_MODE :
            cycle_fields(screen) ? PROGRAM_EXTRA_FIELD_LIMITS : PROGRAM_FIELD_CURRENT;
}

static void profile_changed(ProgramScreen *screen, ProfileField field, int32_t value)
{
    program_screen_clear_ir_result(screen);
    screen->ir_available = false;
    screen->ir_request_pending = false;
    screen->ir_connection_confirmed = false;
    screen->ir_present_streak = 0u;
    screen->profile_change.field = field;
    screen->profile_change.chemistry = screen->chemistry;
    screen->profile_change.value = value;
}

void program_screen_init(ProgramScreen *screen)
{
    zero_memory(screen, sizeof(*screen));
    screen->program_status = PROGRAM_STATUS_IDLE;
    screen->cycle_count = (uint8_t)cycle_count_range.factory;
    screen->cycle_rest_min = (uint8_t)cycle_rest_range.factory;
    screen->dc_voltage_mv = (uint16_t)dc_voltage_range.factory;
    screen->dc_current_ma = (uint16_t)dc_current_range.factory;
    for (unsigned chem = 0u; chem < BATTERY_CHEM_COUNT; ++chem) {
        screen->profile_cells[chem] = chem == BATTERY_CHEM_PB ? 3u : 4u;
        screen->profile_modes[chem] = lithium_chemistry((BatteryChemistry)chem) ? PROGRAM_MODE_BALANCE :
                                  chem == BATTERY_CHEM_PB ? PROGRAM_MODE_PB_NORMAL :
                                                       PROGRAM_MODE_CHARGE;
        screen->currents[chem][0] = chem == BATTERY_CHEM_NAION ? 100u :
                               chem == BATTERY_CHEM_LIPO ? 4600u : 3000u;
        screen->currents[chem][1] = chem == BATTERY_CHEM_NAION ? 100u : 2000u;
        for (unsigned mode = 0u; mode < 3u; ++mode)
            screen->targets[chem][mode] = lithium_chemistry((BatteryChemistry)chem)
                ? (int16_t)lithium_ranges[chem][mode].factory
                : chem == BATTERY_CHEM_PB ? (mode == 2u ? 1900 : 2400)
                : (mode == 2u ? 900 : -6);
    }
    screen->chemistry = BATTERY_CHEM_LIPO;
    screen->mode = (ProgramMode)screen->profile_modes[screen->chemistry];
    screen->cells = screen->profile_cells[screen->chemistry];
    screen->focus = PROGRAM_FIELD_CURRENT;
    load_profile(screen);
}

void program_screen_get_profiles(const ProgramScreen *screen, ProgramScreenProfiles *profiles)
{
    if (!screen || !profiles) return;
    profiles->selected_chemistry = (uint8_t)screen->chemistry;
    profiles->cycle_count = screen->cycle_count;
    profiles->cycle_rest_min = screen->cycle_rest_min;
    profiles->dc_voltage_mv = screen->dc_voltage_mv;
    profiles->dc_current_ma = screen->dc_current_ma;
    for (unsigned i = 0u; i < BATTERY_CHEM_COUNT; ++i) {
        ProgramScreenProfile *profile = &profiles->chemistry[i];
        profile->cells = screen->profile_cells[i];
        profile->mode = screen->profile_modes[i];
        profile->charge_current_ma = screen->currents[i][0];
        profile->discharge_current_ma = screen->currents[i][1];
        profile->charge_target_mv = screen->targets[i][0];
        profile->storage_target_mv = screen->targets[i][1];
        profile->discharge_target_mv = screen->targets[i][2];
    }
}

bool program_screen_apply_profiles(ProgramScreen *screen, const ProgramScreenProfiles *profiles)
{
    if (!screen || !profiles || screen->editing || program_busy(screen) || screen->running ||
        profiles->selected_chemistry >= BATTERY_CHEM_COUNT ||
        !valid_value(profiles->cycle_count, cycle_count_range) ||
        !valid_value(profiles->cycle_rest_min, cycle_rest_range) ||
        !valid_value(profiles->dc_voltage_mv, dc_voltage_range) ||
        !valid_value(profiles->dc_current_ma, dc_current_range)) return false;
    for (unsigned i = 0u; i < BATTERY_CHEM_COUNT; ++i)
        if (!valid_profile((BatteryChemistry)i, &profiles->chemistry[i]))
            return false;
    for (unsigned i = 0u; i < BATTERY_CHEM_COUNT; ++i) {
        const ProgramScreenProfile *profile = &profiles->chemistry[i];
        screen->profile_cells[i] = profile->cells;
        screen->profile_modes[i] = profile->mode;
        screen->currents[i][0] = profile->charge_current_ma;
        screen->currents[i][1] = profile->discharge_current_ma;
        screen->targets[i][0] = profile->charge_target_mv;
        screen->targets[i][1] = profile->storage_target_mv;
        screen->targets[i][2] = profile->discharge_target_mv;
    }
    screen->chemistry = (BatteryChemistry)profiles->selected_chemistry;
    screen->cycle_count = profiles->cycle_count;
    screen->cycle_rest_min = profiles->cycle_rest_min;
    screen->dc_voltage_mv = profiles->dc_voltage_mv;
    screen->dc_current_ma = profiles->dc_current_ma;
    program_screen_clear_ir_result(screen);
    screen->ir_available = false;
    screen->ir_request_pending = false;
    screen->ir_connection_confirmed = false;
    screen->ir_present_streak = 0u;
    screen->cells = screen->profile_cells[screen->chemistry];
    screen->mode = (ProgramMode)screen->profile_modes[screen->chemistry];
    screen->profile_change.field = PROFILE_NONE;
    load_profile(screen);
    return true;
}

bool program_screen_take_profile_change(ProgramScreen *screen, ProfileChange *change)
{
    if (!screen || !change || screen->profile_change.field == PROFILE_NONE)
        return false;
    *change = screen->profile_change;
    screen->profile_change.field = PROFILE_NONE;
    return true;
}

bool program_screen_take_current_request(ProgramScreen *screen, CurrentSetpointRequest *request)
{
    if (!screen || !request || !screen->live_current_pending ||
        !screen->live_current_queued) return false;
    *request = screen->live_current_request;
    screen->live_current_queued = false;
    return true;
}

static void queue_live_current(ProgramScreen *screen, uint16_t current_ma)
{
    ++screen->live_current_request.id;
    if (!screen->live_current_request.id) ++screen->live_current_request.id;
    screen->live_current_request.current_ma = current_ma;
    screen->live_current_pending = screen->live_current_queued = true;
}

bool program_screen_ack_current_request(ProgramScreen *screen, uint32_t id,
                                   bool accepted, uint16_t applied_ma)
{
    if (!screen || !screen->live_current_pending ||
        id != screen->live_current_request.id) return false;
    bool applied = accepted &&
        (screen->program_status == PROGRAM_STATUS_DISCHARGING ||
         screen->program_status == PROGRAM_STATUS_CHARGING) &&
        applied_ma == screen->live_current_request.current_ma;
    if (applied && !screen->run_current.target_ma) screen->current_ma = applied_ma;
    screen->live_current_pending = false;
    screen->live_current_queued = false;
    return applied;
}

void program_screen_set_run_current(ProgramScreen *screen, const RunCurrent *current)
{
    bool became_adjustable = !screen->run_current.min_ma && current->min_ma;
    screen->run_current = *current;
    if (screen->live_current_pending && !screen->live_current_queued)
        (void)program_screen_ack_current_request(screen, screen->live_current_request.id,
                                            true, current->target_ma);
    if (screen->running && screen->page == PROGRAM_SCREEN_SETUP &&
        became_adjustable && locked(screen, screen->focus))
        screen->focus = screen->program_status == PROGRAM_STATUS_DISCHARGING &&
                        (storage_currents(screen) || cycle_fields(screen)) ?
                        PROGRAM_EXTRA_FIELD_DISCHARGE_CURRENT : PROGRAM_FIELD_CURRENT;
}

void program_screen_set_storage_error(ProgramScreen *screen, bool error)
{
    if (screen) screen->storage_error = error;
}

static unsigned mode_index(const ProgramScreen *screen)
{
    unsigned count;
    const ProgramMode *options = modes(screen, &count);
    for (unsigned i = 0u; i < count; ++i)
        if (options[i] == screen->mode) return i;
    return 0u;
}

static void open_editor(ProgramScreen *screen)
{
    if (locked(screen, screen->focus)) return;
    switch (screen->focus) {
    case PROGRAM_FIELD_CHEMISTRY:
        screen->draft = screen->dc_power_selected ? DC_POWER_OPTION : (int32_t)screen->chemistry;
        break;
    case PROGRAM_FIELD_CELLS: screen->draft = screen->cells; break;
    case PROGRAM_FIELD_MODE: screen->draft = (int32_t)mode_index(screen); break;
    case PROGRAM_FIELD_TARGET: screen->draft = screen->target_mv; break;
    case PROGRAM_EXTRA_FIELD_DISCHARGE_TARGET:
        screen->draft = screen->targets[screen->chemistry][2]; break;
    case PROGRAM_EXTRA_FIELD_CYCLE_COUNT: screen->draft = screen->cycle_count; break;
    case PROGRAM_EXTRA_FIELD_CYCLE_REST: screen->draft = screen->cycle_rest_min; break;
    case PROGRAM_EXTRA_FIELD_DC_VOLTAGE: screen->draft = screen->dc_voltage_mv; break;
    case PROGRAM_EXTRA_FIELD_DC_CURRENT: screen->draft = screen->dc_current_ma; break;
    case PROGRAM_FIELD_CURRENT: case PROGRAM_EXTRA_FIELD_DISCHARGE_CURRENT:
        screen->draft = current_field_value(screen, screen->focus);
        break;
    default: return;
    }
    screen->editing = true;
    Range range = editor_range(screen);
    screen->digit_part = digit_editor(screen) && range.min / 1000 != range.max / 1000
                  ? 0u : 1u;
}

static void change_digit(ProgramScreen *screen, int direction)
{
    Range r = editor_range(screen);
    int whole = screen->draft / 1000;
    if (screen->digit_part == 0u) {
        int next = whole + direction;
        if (next < r.min / 1000 || next > r.max / 1000) return;
        int lower = next * 1000;
        screen->draft = lower < r.min ? r.min : lower;
    } else {
        int wanted = screen->draft + direction * r.step;
        if (wanted >= r.min && wanted <= r.max && wanted / 1000 == whole)
            screen->draft = wanted;
    }
}

static void change_draft(ProgramScreen *screen, Key key, bool repeated)
{
    int direction = key == KEY_PLUS ? 1 : -1;
    if (screen->focus == PROGRAM_FIELD_CHEMISTRY || screen->focus == PROGRAM_FIELD_MODE) {
        unsigned count = BATTERY_OPTION_COUNT;
        if (screen->focus == PROGRAM_FIELD_MODE) (void)modes(screen, &count);
        int next = screen->draft - direction;
        if (next >= 0 && next < (int)count) screen->draft = next;
    } else if (digit_editor(screen)) change_digit(screen, direction);
    else {
        Range r = editor_range(screen);
        int step = repeated && screen->focus == PROGRAM_EXTRA_FIELD_CYCLE_REST ? 10 : r.step;
        int next = screen->draft + direction * step;
        screen->draft = next < r.min ? r.min : next > r.max ? r.max : next;
    }
}

static void commit(ProgramScreen *screen)
{
    screen->editing = false;
    if (locked(screen, screen->focus)) return;
    unsigned count;
    const ProgramMode *options;
    switch (screen->focus) {
    case PROGRAM_FIELD_CHEMISTRY:
        if (screen->draft == DC_POWER_OPTION) {
            program_screen_select_dc_power(screen, true, screen->dc_voltage_mv,
                                          screen->dc_current_ma);
            if (screen->dc_power_selected) screen->focus = PROGRAM_EXTRA_FIELD_DC_VOLTAGE;
            break;
        }
        program_screen_select_dc_power(screen, false, screen->dc_voltage_mv,
                                      screen->dc_current_ma);
        if (screen->chemistry != (BatteryChemistry)screen->draft) {
            screen->chemistry = (BatteryChemistry)screen->draft;
            screen->cells = screen->profile_cells[screen->chemistry];
            screen->mode = (ProgramMode)screen->profile_modes[screen->chemistry];
            load_profile(screen);
            profile_changed(screen, PROFILE_SELECTED_CHEMISTRY,
                            (int32_t)screen->chemistry);
        }
        break;
    case PROGRAM_FIELD_CELLS:
        if (screen->cells != (uint8_t)screen->draft) {
            screen->cells = (uint8_t)screen->draft;
            screen->profile_cells[screen->chemistry] = screen->cells;
            load_profile(screen);
            profile_changed(screen, PROFILE_CELLS, screen->cells);
        }
        break;
    case PROGRAM_FIELD_MODE:
        options = modes(screen, &count);
        if ((unsigned)screen->draft < count && screen->mode != options[screen->draft]) {
            screen->mode = options[screen->draft];
            screen->profile_modes[screen->chemistry] = (uint8_t)screen->mode;
            load_profile(screen);
            profile_changed(screen, PROFILE_MODE, (int32_t)screen->mode);
        }
        break;
    case PROGRAM_FIELD_TARGET:
        if (screen->target_mv != (int16_t)screen->draft) {
            screen->target_mv = (int16_t)screen->draft;
            unsigned target_group = group(screen);
            screen->targets[screen->chemistry][target_group] = screen->target_mv;
            profile_changed(screen, target_group == 2u ?
                            PROFILE_DISCHARGE_TARGET :
                            target_group == 1u ?
                            PROFILE_STORAGE_TARGET :
                            PROFILE_CHARGE_TARGET, screen->target_mv);
        }
        break;
    case PROGRAM_EXTRA_FIELD_DISCHARGE_TARGET:
        if (screen->targets[screen->chemistry][2] != (int16_t)screen->draft) {
            screen->targets[screen->chemistry][2] = (int16_t)screen->draft;
            profile_changed(screen, PROFILE_DISCHARGE_TARGET, screen->draft);
        }
        break;
    case PROGRAM_EXTRA_FIELD_CYCLE_COUNT:
        if (screen->cycle_count != (uint8_t)screen->draft) {
            screen->cycle_count = (uint8_t)screen->draft;
            profile_changed(screen, PROFILE_CYCLE_COUNT, screen->cycle_count);
        }
        break;
    case PROGRAM_EXTRA_FIELD_CYCLE_REST:
        if (screen->cycle_rest_min != (uint8_t)screen->draft) {
            screen->cycle_rest_min = (uint8_t)screen->draft;
            profile_changed(screen, PROFILE_CYCLE_REST, screen->cycle_rest_min);
        }
        break;
    case PROGRAM_EXTRA_FIELD_DC_VOLTAGE:
        if (screen->dc_voltage_mv != (uint16_t)screen->draft) {
            screen->dc_voltage_mv = (uint16_t)screen->draft;
            profile_changed(screen, PROFILE_DC_VOLTAGE, screen->dc_voltage_mv);
        }
        break;
    case PROGRAM_EXTRA_FIELD_DC_CURRENT:
        if (screen->dc_current_ma != (uint16_t)screen->draft) {
            screen->dc_current_ma = (uint16_t)screen->draft;
            profile_changed(screen, PROFILE_DC_CURRENT, screen->dc_current_ma);
        }
        break;
    case PROGRAM_FIELD_CURRENT: case PROGRAM_EXTRA_FIELD_DISCHARGE_CURRENT:
        if (current_field_value(screen, screen->focus) != (uint16_t)screen->draft) {
            if (screen->running) {
                queue_live_current(screen, (uint16_t)screen->draft);
            } else {
                const bool discharge_current = discharge(screen) ||
                    screen->focus == PROGRAM_EXTRA_FIELD_DISCHARGE_CURRENT;
                const uint16_t current_ma = (uint16_t)screen->draft;
                if (screen->focus == PROGRAM_FIELD_CURRENT) screen->current_ma = current_ma;
                screen->currents[screen->chemistry][discharge_current ? 1u : 0u] = current_ma;
                profile_changed(screen, discharge_current ?
                                PROFILE_DISCHARGE_CURRENT :
                                PROFILE_CHARGE_CURRENT, current_ma);
            }
        }
        break;
    default: break;
    }
}

static bool ir_connection_sample_valid(const ProgramScreen *screen)
{
    if (!screen || !lithium(screen) || screen->cells < 1u ||
        screen->cells > 6u || !screen->battery.pack_valid) return false;
    uint8_t required = (uint8_t)((1u << screen->cells) - 1u);
    if ((screen->battery.cell_valid_mask & required) != required) return false;
    uint32_t sum_mv = 0u;
    for (unsigned i = 0u; i < screen->cells; ++i) {
        uint16_t cell = screen->battery.cell_mv[i];
        if (cell < 1800u || cell > 5000u) return false;
        sum_mv += cell;
    }
    return sum_mv + 300u >= screen->battery.pack_mv &&
           (uint32_t)screen->battery.pack_mv + 300u >= sum_mv;
}

static bool ir_request_ready(const ProgramScreen *screen)
{
    return screen && screen->ir_available && screen->ir_connection_confirmed &&
           !program_busy(screen) && screen->action_request == PROGRAM_ACTION_NONE &&
           !screen->dc_power_selected && !screen->balance_meter_only &&
           ir_connection_sample_valid(screen);
}

bool program_screen_can_measure_ir(const ProgramScreen *screen)
{
    return screen && !program_busy(screen) &&
           !screen->fault_pending && !screen->balance_meter_only &&
           !screen->dc_power_selected && !screen->ir_measuring &&
           screen->chemistry != BATTERY_CHEM_NAION && screen->input.voltage_valid &&
           screen->input.voltage_mv >= INPUT_GUARD_MIN_MV &&
           screen->ir_connection_confirmed && ir_connection_sample_valid(screen);
}

bool program_screen_ir_ready(const ProgramScreen *screen)
{
    return program_screen_can_measure_ir(screen) && screen->page == PROGRAM_SCREEN_CELLS;
}

static void maybe_request_ir_once(ProgramScreen *screen)
{
    if (!screen || screen->ir_auto_issued || screen->ir_request_pending ||
        !ir_request_ready(screen)) return;
    program_screen_clear_ir_result(screen);
    screen->ir_request_pending = true;
    screen->ir_auto_issued = true;
}

static void queue_action(ProgramScreen *screen)
{
    if (screen->fault_pending || screen->action_request != PROGRAM_ACTION_NONE) return;
    switch (screen->program_status) {
    case PROGRAM_STATUS_CHARGING:
    case PROGRAM_STATUS_DISCHARGING:
    case PROGRAM_STATUS_BALANCING:
    case PROGRAM_STATUS_REST:
    case PROGRAM_STATUS_DC_ON:
    case PROGRAM_STATUS_STARTING:
        screen->action_request = PROGRAM_ACTION_STOP;
        break;
    case PROGRAM_STATUS_IDLE:
    case PROGRAM_STATUS_DONE:
    case PROGRAM_STATUS_STOPPED:
    case PROGRAM_STATUS_REJECTED:
    case PROGRAM_STATUS_FAULT:
        screen->action_request = PROGRAM_ACTION_START;
        break;
    default:
        break;
    }
}

ProgramActionRequest program_screen_take_action_request(ProgramScreen *screen)
{
    if (!screen) return PROGRAM_ACTION_NONE;
    ProgramActionRequest request = screen->action_request;
    screen->action_request = PROGRAM_ACTION_NONE;
    return request;
}

void program_screen_set_program_status(ProgramScreen *screen, ProgramStatus status)
{
    if (!screen || status > PROGRAM_STATUS_BALANCING) return;
    const bool fault = status == PROGRAM_STATUS_REJECTED || status == PROGRAM_STATUS_FAULT;
    if (screen->fault_pending) return;
    const bool was_busy = program_busy(screen);
    ProgramStatus previous = screen->program_status;
    if (status == PROGRAM_STATUS_STARTING &&
        screen->program_status != PROGRAM_STATUS_STARTING) {
        screen->moved_mah_valid = false;
        screen->moved_mah = 0u;
        screen->elapsed_ms = 0u;
    }
    if (status == PROGRAM_STATUS_CHARGING || status == PROGRAM_STATUS_DISCHARGING)
        screen->last_transfer_discharge = status == PROGRAM_STATUS_DISCHARGING;
    if ((status == PROGRAM_STATUS_CHARGING ||
         status == PROGRAM_STATUS_DISCHARGING) && !screen->running) {
        program_screen_clear_ir_result(screen);
        screen->ir_available = false;
        screen->ir_request_pending = false;
    }
    screen->program_status = status;
    screen->fault_code = fault ? CHARGER_FAULT_NOT_READY : CHARGER_FAULT_NONE;
    screen->fault_pending = fault;
    if (fault) {
        screen->editing = false;
        screen->action_request = PROGRAM_ACTION_NONE;
    }
    screen->running = status == PROGRAM_STATUS_CHARGING ||
                 status == PROGRAM_STATUS_DISCHARGING ||
                 status == PROGRAM_STATUS_BALANCING ||
                 status == PROGRAM_STATUS_REST ||
                 status == PROGRAM_STATUS_STOPPING || status == PROGRAM_STATUS_DC_ON;
    if (previous != status) screen->action_request = PROGRAM_ACTION_NONE;
    if (previous != status) {
        screen->bleed_mask = 0u;
        screen->average_bleed_ma = 0u;
        screen->editing = false;
        screen->live_current_pending = false;
        screen->live_current_queued = false;
        screen->run_current = (RunCurrent){0};
    }
    if (status == PROGRAM_STATUS_STARTING ||
        status == PROGRAM_STATUS_REJECTED || status == PROGRAM_STATUS_FAULT ||
        status == PROGRAM_STATUS_DONE || status == PROGRAM_STATUS_STOPPED ||
        (screen->running && (!was_busy || previous == PROGRAM_STATUS_STARTING)))
        screen->page = PROGRAM_SCREEN_ACTIVITY;
}

void program_screen_report_fault(ProgramScreen *screen, ProgramStatus status, uint8_t code)
{
    if (!screen || screen->fault_pending ||
        (status != PROGRAM_STATUS_FAULT && status != PROGRAM_STATUS_REJECTED)) return;
    program_screen_set_program_status(screen, status);
    if (code) screen->fault_code = code;
}

ChargerFault program_screen_check_connection(ProgramScreen *screen, const BatterySample *sample,
                                   bool inspect_taps, bool require_taps)
{
    screen->connection_issue = PROGRAM_CONNECTION_OK;
    screen->connection_out_mv = sample->pack_mv;
    screen->connection_sum_mv = 0u;
    screen->connection_taps = 0u;
    if (sample->reversed_polarity) return CHARGER_FAULT_REVERSED_POLARITY;
    if (!sample->pack_valid) {
        screen->connection_issue = PROGRAM_CONNECTION_OUT_MISSING;
        return CHARGER_FAULT_OUT_LOW;
    }
    if (!inspect_taps) return CHARGER_FAULT_NONE;
    if (!sample->cell_valid_mask) {
        if (!require_taps) return CHARGER_FAULT_NONE;
        screen->connection_issue = PROGRAM_CONNECTION_BALANCER_MISSING;
        return CHARGER_FAULT_BALANCE;
    }
    for (unsigned i = 0u; i < 6u; ++i) {
        if (sample->cell_valid_mask & (1u << i)) {
            ++screen->connection_taps;
            screen->connection_sum_mv += sample->cell_mv[i];
        }
    }
    if (sample->cell_valid_mask != (uint8_t)((1u << screen->cells) - 1u)) {
        screen->connection_issue = PROGRAM_CONNECTION_TAP_COUNT;
        return CHARGER_FAULT_CELL;
    }
    const uint16_t tolerance_mv = DISCHARGE_CONTROL_TAP_MAX_DELTA_MV;
    if ((unsigned)sample->pack_mv + tolerance_mv < screen->connection_sum_mv ||
        (unsigned)screen->connection_sum_mv + tolerance_mv < sample->pack_mv) {
        screen->connection_issue = PROGRAM_CONNECTION_TAP_VOLTAGE;
        return CHARGER_FAULT_CONNECTION_BREAK;
    }
    return CHARGER_FAULT_NONE;
}

void program_screen_set_moved_mah(ProgramScreen *screen, bool valid, uint32_t moved_mah)
{
    if (!screen) return;
    screen->moved_mah_valid = valid;
    screen->moved_mah = valid ? moved_mah : 0u;
}

void program_screen_key(ProgramScreen *screen, Key key)
{
    program_screen_key_with_repeat(screen, key, false);
}

void program_screen_key_with_repeat(ProgramScreen *screen, Key key, bool repeated)
{
    if (!screen || screen->balance_meter_only) return;
    if (screen->fault_pending) {
        if (key == KEY_ENTER) {
            screen->fault_pending = false;
            screen->connection_issue = PROGRAM_CONNECTION_OK;
        }
        return;
    }
    screen->storage_error = false;
    screen->profile_change.field = PROFILE_NONE;
    if (screen->page == PROGRAM_SCREEN_CELLS) {
        if (key == KEY_PLUS) screen->page = PROGRAM_SCREEN_ACTIVITY;
        return;
    }
    if (screen->page == PROGRAM_SCREEN_ACTIVITY) {
        if (key == KEY_PLUS) {
            screen->page = PROGRAM_SCREEN_SETUP;
            for (unsigned row = program_field_count(screen); row > 0u; --row) {
                screen->focus = program_field_at(screen, row - 1u);
                if (!locked(screen, screen->focus)) break;
            }
        } else if (key == KEY_MINUS && !screen->dc_power_selected) {
            screen->page = PROGRAM_SCREEN_CELLS;
        } else if (key == KEY_ENTER) queue_action(screen);
        return;
    }
    if (screen->editing) {
        if (key != KEY_ENTER) { change_draft(screen, key, repeated); return; }
        if (digit_editor(screen) && screen->digit_part == 0u) screen->digit_part = 1u;
        else commit(screen);
        return;
    }
    if (key == KEY_PLUS || key == KEY_MINUS) {
        int count = (int)program_field_count(screen);
        int direction = key == KEY_PLUS ? -1 : 1;
        for (int row = (int)program_field_position(screen, screen->focus) + direction;
             row >= 0 && row < count; row += direction) {
            unsigned field = program_field_at(screen, (unsigned)row);
            if (!locked(screen, field)) {
                screen->focus = field;
                return;
            }
        }
        if (screen->page == PROGRAM_SCREEN_LIMITS) return;
        if (key == KEY_MINUS)
            screen->page = PROGRAM_SCREEN_ACTIVITY;
        else if (!program_busy(screen) && screen->action_request == PROGRAM_ACTION_NONE)
            screen->action_request = PROGRAM_ACTION_SETTINGS;
    } else if (screen->focus == PROGRAM_EXTRA_FIELD_LIMITS && !screen->running) {
        screen->page = PROGRAM_SCREEN_LIMITS;
        screen->focus = PROGRAM_FIELD_CURRENT;
    } else if (screen->focus == PROGRAM_EXTRA_FIELD_BACK) {
        screen->page = PROGRAM_SCREEN_SETUP;
        screen->focus = PROGRAM_EXTRA_FIELD_LIMITS;
    } else open_editor(screen);
}

void program_screen_long_enter(ProgramScreen *screen)
{
    if (!screen || screen->balance_meter_only || screen->fault_pending) return;
    if (screen->editing) screen->editing = false;
    else if (screen->page == PROGRAM_SCREEN_LIMITS) {
        screen->page = PROGRAM_SCREEN_SETUP;
        screen->focus = PROGRAM_EXTRA_FIELD_LIMITS;
    } else if (screen->page == PROGRAM_SCREEN_CELLS) {
        screen->page = PROGRAM_SCREEN_ACTIVITY;
    } else if (screen->page == PROGRAM_SCREEN_ACTIVITY) {
        program_screen_key(screen, KEY_PLUS);
    } else if (program_busy(screen)) {
        screen->page = PROGRAM_SCREEN_ACTIVITY;
    } else screen->action_request = PROGRAM_ACTION_SETTINGS;
}

void program_screen_tick(ProgramScreen *screen)
{ screen->frame = (uint8_t)((screen->frame + 1u) & 15u); }

static unsigned text_length(const char *value)
{
    unsigned count = 0u;
    while (value && value[count]) ++count;
    return count;
}

static void box(const UiCanvas *canvas, unsigned x, unsigned y,
                unsigned width, unsigned height, uint16_t color)
{
    canvas->fill_rect(canvas->ctx, (uint8_t)x, (uint8_t)y,
                 (uint8_t)width, (uint8_t)height, color);
}

static void text(const UiCanvas *canvas, unsigned x, unsigned y, unsigned width,
                 const char *value, UiFont font, uint16_t color,
                 bool align_right)
{
    unsigned pitch = ui_font_width(font);
    unsigned count = text_length(value);
    if (count > width / pitch) count = width / pitch;
    if (align_right) x += width - count * pitch;
    for (unsigned i = 0u; i < count; ++i) {
        unsigned char code = (unsigned char)value[i];
        if (code < 32u || code > UI_GLYPH_SIGMA) code = '?';
        canvas->glyph(canvas->ctx, (uint8_t)(x + pitch * i), (uint8_t)y,
                 (char)code, font, color);
    }
}

static void center(const UiCanvas *canvas, unsigned x, unsigned y,
                   unsigned width, const char *value,
                   UiFont font, uint16_t color)
{
    unsigned pitch = ui_font_width(font);
    unsigned count = text_length(value);
    if (count > width / pitch) count = width / pitch;
    text(canvas, x + (width - count * pitch) / 2u, y, count * pitch,
         value, font, color, false);
}

static void row_text(const UiCanvas *canvas, unsigned x, unsigned y,
                     unsigned width, unsigned height, const char *value,
                     UiFont font, uint16_t ink, bool align_right)
{
    const unsigned capacity = width / ui_font_width(font);
    unsigned count = text_length(value);
    if (count > capacity) count = capacity;
    text(canvas, x, ui_font_center_y(font, y, height, value, count), width,
         value, font, ink, align_right);
}

static void center_in_box(const UiCanvas *canvas, unsigned x, unsigned y,
                          unsigned width, unsigned height, const char *value,
                          UiFont font, uint16_t ink)
{
    const unsigned pitch = ui_font_width(font);
    const unsigned capacity = width / pitch;
    unsigned count = text_length(value);
    if (count > capacity) count = capacity;
    text(canvas, x + (width - count * pitch) / 2u,
         ui_font_center_y(font, y, height, value, count),
         count * pitch, value, font, ink, false);
}

static void format_current(int ma, char *out, unsigned size)
{
    (void)format_text(out, size, "%u.%uA",
                      (unsigned)ma / 1000u, ((unsigned)ma % 1000u) / 100u);
}

static void format_dc_voltage(int mv, char *out, unsigned size)
{
    (void)format_text(out, size, "%u.%uV",
                      (unsigned)mv / 1000u, ((unsigned)mv % 1000u) / 100u);
}

static void format_target(const ProgramScreen *screen, int value,
                          char *out, unsigned size)
{
    if (nickel(screen) && !discharge(screen)) {
        (void)format_text(out, size, "%dmV", value);
        return;
    }
    (void)format_text(out, size, "%u.%02uV",
        (unsigned)value / 1000u, ((unsigned)value % 1000u) / 10u);
}

static void format_cells(const ProgramScreen *screen, unsigned cells, bool nominal,
                         char *out, unsigned size)
{
    if (!nominal) { (void)format_text(out, size, "%uS", cells); return; }
    unsigned tenths = cells * nominal_tenths[screen->chemistry];
    (void)format_text(out, size, "%uS (%u.%uV)", cells,
                      tenths / 10u, tenths % 10u);
}

static void format_field(const ProgramScreen *screen, unsigned field,
                         char *out, unsigned size)
{
    switch (field) {
    case PROGRAM_FIELD_CHEMISTRY:
        (void)format_text(out, size, "%s", chemistry_names[
            screen->dc_power_selected ? DC_POWER_OPTION : (unsigned)screen->chemistry]);
        break;
    case PROGRAM_FIELD_CELLS: {
        const uint8_t cells = program_screen_cell_count(screen);
        if (cells) format_cells(screen, cells, true, out, size);
        else (void)format_text(out, size, "Auto");
        break;
    }
    case PROGRAM_FIELD_MODE:
        (void)format_text(out, size, "%s",
            screen->mode == PROGRAM_MODE_BALANCE ? "Bal. Charge" :
            screen->mode == PROGRAM_MODE_BALANCE_ONLY ? "Bal. Only" : mode_name(screen->mode));
        break;
    case PROGRAM_FIELD_TARGET: {
        Range range;
        if (target_range(screen, &range)) format_target(screen, screen->target_mv, out, size);
        else (void)format_text(out, size, "Auto");
        break;
    }
    case PROGRAM_FIELD_CURRENT:
    case PROGRAM_EXTRA_FIELD_DISCHARGE_CURRENT:
        format_current(current_field_value(screen, field), out, size);
        break;
    case PROGRAM_EXTRA_FIELD_DISCHARGE_TARGET:
        (void)format_text(out, size, "%u.%uV",
            (unsigned)screen->targets[screen->chemistry][2] / 1000u,
            ((unsigned)screen->targets[screen->chemistry][2] % 1000u) / 100u);
        break;
    case PROGRAM_EXTRA_FIELD_CYCLE_COUNT:
        (void)format_text(out, size, "%ux", (unsigned)screen->cycle_count);
        break;
    case PROGRAM_EXTRA_FIELD_CYCLE_REST:
        (void)format_text(out, size, "%umin", (unsigned)screen->cycle_rest_min);
        break;
    case PROGRAM_EXTRA_FIELD_DC_VOLTAGE:
        format_dc_voltage(screen->dc_voltage_mv, out, size);
        break;
    case PROGRAM_EXTRA_FIELD_DC_CURRENT:
        format_current(screen->dc_current_ma, out, size);
        break;
    case PROGRAM_EXTRA_FIELD_LIMITS: {
        unsigned charge = screen->currents[screen->chemistry][0] / 100u;
        unsigned sink = screen->currents[screen->chemistry][1] / 100u;
        (void)format_text(out, size, "%u.%u/%u.%uA", charge / 10u, charge % 10u,
                          sink / 10u, sink % 10u);
        break;
    }
    default: if (size) out[0] = '\0'; break;
    }
}

static void page_link(const UiCanvas *canvas, bool up, const char *label)
{
    menu_vertical_arrow(canvas, up ? 6u : 153u, MENU_FOOTER_ARROW_Y, up, MENU_QUIET);
    text(canvas, up ? 13u : 76u, MENU_FOOTER_TEXT_Y, 70u, label, UI_FONT_LIST, MUTED, !up);
}

static const char *current_limit_label(RunCurrentLimit limit)
{
    switch (limit) {
    case RUN_LIMIT_RAMP: return "Ramping";
    case RUN_LIMIT_PD: return "PD limit";
    case RUN_LIMIT_DC: return "DC limit";
    case RUN_LIMIT_DISCHARGE_POWER: return "10W limit";
    case RUN_LIMIT_CELL_VOLTAGE: return "Cell CV";
    case RUN_LIMIT_PACK_VOLTAGE: return "OUT CV";
    case RUN_LIMIT_BALANCING: return "Balance";
    case RUN_LIMIT_REST: return "Rest";
    case RUN_LIMIT_WARMUP: return "Warm-up";
    case RUN_LIMIT_PWM: return "PWM limit";
    case RUN_LIMIT_TRICKLE: return "Trickle";
    case RUN_LIMIT_HOLDING: return "Holding";
    default: return "";
    }
}

static void labeled_row(const UiCanvas *canvas, unsigned y, unsigned height,
                        const char *label, const char *value,
                        uint16_t fill, uint16_t label_ink, uint16_t value_ink)
{
    const unsigned value_count = text_length(value);
    const unsigned value_width = 8u * value_count;
    box(canvas, 0u, y, UI_SCREEN_WIDTH, height, fill);
    row_text(canvas, 5u, y, 146u - value_width, height, label,
             UI_FONT_LIST, label_ink, false);
    row_text(canvas, 155u - value_width, y, value_width, height, value,
             UI_FONT_LIST_SELECTED, value_ink, true);
}

static void draw_program(const ProgramScreen *screen, const UiCanvas *canvas)
{
    const bool limits = screen->page == PROGRAM_SCREEN_LIMITS;
    if (limits) {
        box(canvas, 0u, 0u, 160u, 20u, MENU_INFO_BAND);
        row_text(canvas, 5u, 0u, 150u, 20u, "Limits", UI_FONT_LIST, WHITE, false);
    }
    const unsigned count = program_field_count(screen);
    const unsigned visible = count > 6u ? 6u : count;
    const unsigned focus_row = program_field_position(screen, screen->focus);
    const unsigned first = focus_row >= visible ? focus_row + 1u - visible : 0u;
    for (unsigned row = 0u; row < visible; ++row) {
        unsigned field = program_field_at(screen, first + row);
        bool disabled = locked(screen, field);
        bool active = !disabled && field == screen->focus;
        uint16_t fill = disabled ? LOCKED : active ? SELECTED : CARD;
        uint16_t ink = disabled ? DIM : active ? MENU_FOCUS_INK : WHITE;
        char value[28];
        format_field(screen, field, value, sizeof(value));
        const unsigned y = limits ? 24u + row * 23u :
            MENU_LIST_TOP_INSET + row * MENU_LIST_ROW_PITCH;
        labeled_row(canvas, y,
                    limits ? 20u : 16u, field_label(screen, field), value,
                    fill, disabled || active ? ink : MUTED, ink);
    }
    if (!limits) {
        menu_scrollbar(canvas, MENU_LIST_TOP_INSET, visible * MENU_LIST_ROW_PITCH - 1u,
                       first, visible, count);
        if (!program_busy(screen)) page_link(canvas, true, "Settings");
        else text(canvas, 5u, MENU_FOOTER_TEXT_Y, 72u, current_limit_label(screen->run_current.limit),
                  UI_FONT_LIST, MUTED, false);
        page_link(canvas, false, "Activity");
    }
}

static void format_option(const ProgramScreen *screen, int option,
                          char *out, unsigned size)
{
    if (screen->focus == PROGRAM_EXTRA_FIELD_DISCHARGE_TARGET)
        (void)format_text(out, size, "%u.%uV",
                          (unsigned)option / 1000u,
                          ((unsigned)option % 1000u) / 100u);
    else if (screen->focus == PROGRAM_FIELD_CHEMISTRY)
        (void)format_text(out, size, "%s", chemistry_names[option]);
    else if (screen->focus == PROGRAM_FIELD_MODE) {
        unsigned count;
        const ProgramMode *choices = modes(screen, &count);
        (void)count;
        (void)format_text(out, size, "%s", mode_name(choices[option]));
    } else if (screen->focus == PROGRAM_FIELD_CELLS)
        format_cells(screen, (unsigned)option, false, out, size);
    else if (screen->focus == PROGRAM_EXTRA_FIELD_CYCLE_COUNT)
        (void)format_text(out, size, "%ux", (unsigned)option);
    else if (screen->focus == PROGRAM_EXTRA_FIELD_CYCLE_REST)
        (void)format_text(out, size, "%umin", (unsigned)option);
    else if (screen->focus == PROGRAM_EXTRA_FIELD_DC_VOLTAGE)
        format_dc_voltage(option, out, size);
    else if (current_field(screen->focus) || screen->focus == PROGRAM_EXTRA_FIELD_DC_CURRENT)
        format_current(option, out, size);
    else format_target(screen, option, out, size);
}

static const char *editor_title(const ProgramScreen *screen)
{
    if (screen->focus == PROGRAM_EXTRA_FIELD_DISCHARGE_TARGET ||
        (screen->focus == PROGRAM_FIELD_TARGET && discharge(screen))) return "Cutoff / cell";
    if (screen->focus == PROGRAM_FIELD_TARGET && !nickel(screen)) return "Target / cell";
    if (storage_currents(screen) && screen->focus == PROGRAM_FIELD_CURRENT)
        return "Charge limit";
    if (screen->focus == PROGRAM_EXTRA_FIELD_DISCHARGE_CURRENT) return "Discharge limit";
    return field_label(screen, screen->focus);
}

static void editor_header(const ProgramScreen *screen, const UiCanvas *canvas,
                          const char *position)
{
    box(canvas, 0u, 0u, 160u, 20u, MENU_INFO_BAND);
    row_text(canvas, 5u, 0u, position ? 99u : 150u, 20u, editor_title(screen),
             UI_FONT_LIST, WHITE, false);
    if (position)
        row_text(canvas, 105u, 0u, 50u, 20u, position, UI_FONT_LIST, WHITE, true);
}

static void editor_range_footer(const UiCanvas *canvas, const char *low,
                                const char *high, const char *factory)
{
    char bound[22];
    (void)format_text(bound, sizeof(bound), "Min %s", low);
    text(canvas, 5u, 91u, 75u, bound, UI_FONT_LIST, MUTED, false);
    (void)format_text(bound, sizeof(bound), "Max %s", high);
    text(canvas, 80u, 91u, 75u, bound, UI_FONT_LIST, MUTED, true);
    if (factory) labeled_row(canvas, 107u, 19u, "Default", factory,
                             MENU_INFO_BAND, MUTED, WHITE);
}

static void draw_options(const ProgramScreen *screen, const UiCanvas *canvas)
{
    Range range = editor_range(screen);
    bool battery = screen->focus == PROGRAM_FIELD_CHEMISTRY;
    bool mode = screen->focus == PROGRAM_FIELD_MODE;
    bool category = battery || mode;
    unsigned total;
    if (battery) total = BATTERY_OPTION_COUNT;
    else if (mode) (void)modes(screen, &total);
    else total = (unsigned)((range.max - range.min) / range.step + 1);
    const unsigned selected = category ? (unsigned)screen->draft :
        (unsigned)((range.max - screen->draft) / range.step);
    const unsigned visible = battery ? 6u : 5u;
    const unsigned middle_row = (visible - 1u) / 2u;
    unsigned first = selected > middle_row ? selected - middle_row : 0u;
    const unsigned last_first = total > visible ? total - visible : 0u;
    if (first > last_first) first = last_first;
    char index[12];
    const bool show_index = total > visible && !battery && screen->focus != PROGRAM_FIELD_CELLS;
    if (show_index)
        (void)format_text(index, sizeof(index), "%u/%u", selected + 1u, total);
    editor_header(screen, canvas, show_index ? index : 0);
    const unsigned height = category ? 16u : 13u;
    const unsigned top = category ? 22u : 20u;
    for (unsigned row = first; row < total && row < first + visible; ++row) {
        unsigned y = top + (row - first) * (height + 1u);
        int option = category ? (int)row : range.max - (int)row * range.step;
        bool active = row == selected;
        char value[24];
        if (screen->focus == PROGRAM_FIELD_CELLS)
            format_cells(screen, (unsigned)option, true, value, sizeof(value));
        else format_option(screen, option, value, sizeof(value));
        bool is_default = !category && screen->focus != PROGRAM_FIELD_CELLS &&
                          option == range.factory;
        box(canvas, 0u, y, 160u, height,
            active ? SELECTED : is_default ? DEFAULT_CARD : CARD);
        row_text(canvas, 5u, y, 150u, height, value, UI_FONT_LIST,
                 active ? MENU_FOCUS_INK : WHITE, false);
    }
    menu_scrollbar(canvas, top, visible * (height + 1u) - 1u, first, visible, total);
    if (!category) {
        char low[16], high[16], factory[16];
        format_option(screen, range.min, low, sizeof(low));
        format_option(screen, range.max, high, sizeof(high));
        bool has_default = screen->focus != PROGRAM_FIELD_CELLS;
        if (has_default) format_option(screen, range.factory, factory, sizeof(factory));
        editor_range_footer(canvas, low, high, has_default ? factory : 0);
    }
}

static void digit_column(const UiCanvas *canvas, unsigned x,
                         int current, int minimum, int maximum,
                         int step, bool active, unsigned decimal_digits, int factory)
{
    for (unsigned row = 0u; row < 3u; ++row) {
        int choice = current + (1 - (int)row) * step;
        bool edge = choice < minimum || choice > maximum;
        bool selected = active && row == 1u;
        unsigned y = 24u + row * 21u;
        box(canvas, x, y, 75u, 19u, edge ? LOCKED : selected ? SELECTED :
            choice == factory ? DEFAULT_CARD : CARD);
        char number[12];
        if (edge) (void)format_text(number, sizeof(number), "-");
        else if (decimal_digits == 2u)
            (void)format_text(number, sizeof(number), ".%02u", (unsigned)choice / 10u);
        else if (decimal_digits == 1u)
            (void)format_text(number, sizeof(number), ".%u", (unsigned)choice / 100u);
        else (void)format_text(number, sizeof(number), "%u", (unsigned)choice);
        row_text(canvas, x + 3u, y, 69u, 19u, number, UI_FONT_LIST_SELECTED,
                 edge ? MENU_QUIET : selected ? MENU_FOCUS_INK : row == 1u ? WHITE : MUTED,
                 decimal_digits == 0u);
    }
}

static void draw_digits(const ProgramScreen *screen, const UiCanvas *canvas)
{
    Range range = editor_range(screen);
    const int whole = screen->draft / 1000;
    const int base = whole * 1000;
    const int remainder_min = range.min > base ? range.min - base : 0;
    const int remainder_max = range.max < base + 1000 ? range.max - base : 1000 - range.step;
    const bool is_current = current_field(screen->focus) ||
                            screen->focus == PROGRAM_EXTRA_FIELD_DC_CURRENT;
    const unsigned decimals = is_current || screen->focus == PROGRAM_EXTRA_FIELD_DC_VOLTAGE
        ? 1u : 2u;
    const int factory = is_current ? -1 : range.factory;
    editor_header(screen, canvas, 0);
    digit_column(canvas, 4u, whole, range.min / 1000, range.max / 1000,
                 1, screen->digit_part == 0u, 0u, factory < 0 ? -1 : factory / 1000);
    digit_column(canvas, 81u, screen->draft % 1000, remainder_min, remainder_max,
                 range.step, screen->digit_part == 1u, decimals,
                 factory >= base && factory < base + 1000 ? factory % 1000 : -1);
    char low[16], high[16], initial[16];
    format_option(screen, range.min, low, sizeof(low));
    format_option(screen, range.max, high, sizeof(high));
    if (!is_current) format_option(screen, factory, initial, sizeof(initial));
    editor_range_footer(canvas, low, high, is_current ? 0 : initial);
}

static void format_output_current(const OutputCurrentSample *sample,
                                  char *value, unsigned size)
{
    if (!sample->current_valid) {
        (void)format_text(value, size, "--.--A");
        return;
    }
    (void)format_text(value, size, "%u.%02uA",
                      sample->current_ma / 1000u,
                      (sample->current_ma % 1000u) / 10u);
}

static void format_output_voltage(unsigned voltage_mv, bool valid,
                                  char *value, unsigned size)
{
    if (valid)
        (void)format_text(value, size, "%u.%03uV",
                          voltage_mv / 1000u, voltage_mv % 1000u);
    else (void)format_text(value, size, "--.---V");
}

static void draw_connection_issue(const ProgramScreen *screen, const UiCanvas *canvas)
{
    char line[24];
    switch (screen->connection_issue) {
    case PROGRAM_CONNECTION_OUT_MISSING:
        center(canvas, 11u, 44u, 138u, "Check main lead", UI_FONT_LIST, WHITE);
        center(canvas, 11u, 65u, 138u, "No OUT reading", UI_FONT_MAIN, MUTED);
        break;
    case PROGRAM_CONNECTION_BALANCER_MISSING:
        center(canvas, 11u, 44u, 138u, "Connect balancer", UI_FONT_LIST, WHITE);
        center(canvas, 11u, 65u, 138u, "No taps detected", UI_FONT_MAIN, MUTED);
        break;
    case PROGRAM_CONNECTION_TAP_COUNT:
        (void)format_text(line, sizeof(line), "%uS selected", (unsigned)screen->cells);
        center(canvas, 11u, 44u, 138u, line, UI_FONT_LIST, WHITE);
        (void)format_text(line, sizeof(line), "%u taps read",
                          (unsigned)screen->connection_taps);
        center(canvas, 11u, 65u, 138u, line, UI_FONT_MAIN, MUTED);
        break;
    case PROGRAM_CONNECTION_TAP_VOLTAGE: {
        char out[12], sum[12];
        center(canvas, 11u, 42u, 138u, "Check OUT and taps", UI_FONT_MAIN, WHITE);
        format_output_voltage(screen->connection_out_mv, true, out, sizeof(out));
        format_output_voltage(screen->connection_sum_mv, true, sum, sizeof(sum));
        (void)format_text(line, sizeof(line), "OUT %s", out);
        center(canvas, 11u, 57u, 138u, line, UI_FONT_MAIN, MUTED);
        (void)format_text(line, sizeof(line), "Taps %s", sum);
        center(canvas, 11u, 71u, 138u, line, UI_FONT_MAIN, MUTED);
        break;
    }
    case PROGRAM_CONNECTION_OK:
        break;
    }
}

static bool activity_voltage(const ProgramScreen *screen, unsigned *display_mv)
{
    unsigned voltage_mv = screen->battery.pack_mv;
    bool valid = screen->battery.pack_valid;
    if (screen->program_status == PROGRAM_STATUS_CHARGING && lithium(screen) &&
        screen->mode != PROGRAM_MODE_STORAGE && screen->target_mv > 0 &&
        screen->cells >= 1u && screen->cells <= 6u) {
        const unsigned target_mv = (unsigned)screen->target_mv;
        const unsigned required = (1u << screen->cells) - 1u;
        if ((screen->battery.cell_valid_mask & required) == required) {
            /* Cap each tap at the display ceiling before summing the pack
             * voltage. */
            voltage_mv = 0u;
            for (unsigned cell = 0u; cell < screen->cells; ++cell) {
                const unsigned cell_mv = screen->battery.cell_mv[cell];
                voltage_mv += cell_mv < target_mv ? cell_mv : target_mv;
            }
            valid = true;
        } else {
            /* Use the pack-only ceiling when balance taps are absent. */
            const unsigned margin_mv = screen->cells == 1u ? 5u : 10u;
            const unsigned pack_target_mv = (target_mv + margin_mv) * screen->cells;
            if (voltage_mv > pack_target_mv) voltage_mv = pack_target_mv;
        }
    }
    *display_mv = voltage_mv;
    return valid;
}

bool program_screen_format_activity_voltage(const ProgramScreen *screen,
                                       char *value, unsigned size)
{
    unsigned mv;
    const bool valid = activity_voltage(screen, &mv);
    format_output_voltage(mv, valid, value, size);
    return valid;
}

static bool battery_percent_estimate(const ProgramScreen *screen, unsigned *percent)
{
    if (!screen || !percent || !screen->battery.pack_valid || !screen->cells) return false;
    unsigned low_mv = 0u, high_mv = 0u;
    switch (screen->chemistry) {
    case BATTERY_CHEM_LIPO: low_mv = 3000u; high_mv = 4200u; break;
    case BATTERY_CHEM_LIION: low_mv = 2900u; high_mv = 4200u; break;
    case BATTERY_CHEM_LIFE: low_mv = 2600u; high_mv = 3600u; break;
    case BATTERY_CHEM_LIHV: low_mv = 3100u; high_mv = 4350u; break;
    case BATTERY_CHEM_NIMH:
    case BATTERY_CHEM_NICD: low_mv = 1000u; high_mv = 1450u; break;
    case BATTERY_CHEM_PB: low_mv = 1800u; high_mv = 2400u; break;
    case BATTERY_CHEM_NAION: return false; /* Cell-specific OCV/SOC curve required. */
    default: return false;
    }
    unsigned per_cell_mv = screen->battery.pack_mv / screen->cells;
    if (screen->cells <= 6u &&
        (screen->battery.cell_valid_mask & ((1u << screen->cells) - 1u)) ==
            ((1u << screen->cells) - 1u)) {
        unsigned sum = 0u;
        for (unsigned i = 0u; i < screen->cells; ++i)
            sum += screen->battery.cell_mv[i];
        per_cell_mv = sum / screen->cells;
    }
    if (per_cell_mv <= low_mv) *percent = 0u;
    else if (per_cell_mv >= high_mv) *percent = 100u;
    else *percent = (per_cell_mv - low_mv) * 100u /
                    (high_mv - low_mv);
    return true;
}

static void draw_status_header(const ProgramScreen *screen, const UiCanvas *canvas,
                               const char *right)
{
    const bool dc_enabled = screen->program_status == PROGRAM_STATUS_DC_ON;
    const bool discharging = screen->program_status == PROGRAM_STATUS_DISCHARGING ||
                             screen->program_status == PROGRAM_STATUS_BALANCING;
    unsigned ink = screen->program_status == PROGRAM_STATUS_CHARGING || dc_enabled ? CHARGE_ACCENT :
                   discharging ? DISCHARGE_ACCENT : WHITE;
    unsigned fill = screen->program_status == PROGRAM_STATUS_CHARGING || dc_enabled ? CHARGE_GREEN :
                    discharging ? DISCHARGE_ORANGE : MENU_INFO_BAND;
    box(canvas, 0u, 0u, 160u, MENU_STATUS_BAR_HEIGHT, fill);
    const RunCurrentLimit limit = screen->run_current.limit;
    const bool trickle = screen->program_status == PROGRAM_STATUS_CHARGING &&
        limit == RUN_LIMIT_TRICKLE;
    const bool holding = screen->program_status == PROGRAM_STATUS_CHARGING &&
        limit == RUN_LIMIT_HOLDING;
    const char *phase = trickle ? "TRICKLE" : holding ? "HOLDING"
        : screen->program_status == PROGRAM_STATUS_CHARGING ? "CHARGING"
        : discharging ? "DISCHARGING"
        : screen->program_status == PROGRAM_STATUS_STARTING ? "STARTING"
        : screen->program_status == PROGRAM_STATUS_REST ? "REST"
        : screen->program_status == PROGRAM_STATUS_STOPPING ? "STOPPING"
        : screen->program_status == PROGRAM_STATUS_DONE ? "COMPLETE"
        : screen->program_status == PROGRAM_STATUS_REJECTED ? "NOT READY"
        : screen->program_status == PROGRAM_STATUS_FAULT ? "FAULT"
        : dc_enabled ? "OUTPUT ON"
        : screen->dc_power_selected ? "OUTPUT OFF"
        : "READY";
    if (screen->program_status == PROGRAM_STATUS_REJECTED ||
        screen->program_status == PROGRAM_STATUS_FAULT) {
        if (screen->last_run_reason == RUN_REASON_STORAGE_SPREAD ||
            screen->last_run_reason == RUN_REASON_CHARGE_SPREAD)
            phase = "CELL VOLT DIFF";
        else if (screen->last_run_reason == RUN_REASON_BALANCE_CONNECTION)
            phase = "BALANCE PLUG";
    }
    if (screen->program_status == PROGRAM_STATUS_FAULT) {
        if (screen->last_run_reason == RUN_REASON_CAPACITY_LIMIT) phase = "CAPACITY LIMIT";
        if (screen->last_run_reason == RUN_REASON_TIME_LIMIT) phase = "TIME LIMIT";
    }
    const unsigned right_width = text_length(right) * ui_font_width(UI_FONT_LIST);
    const unsigned left_width = 146u - right_width;
    const UiFont phase_font = text_length(phase) * ui_font_width(UI_FONT_LIST) > left_width ?
                              UI_FONT_CARD : UI_FONT_LIST;
    row_text(canvas, 5u, 0u, left_width, MENU_STATUS_BAR_HEIGHT,
             phase, phase_font, ink, false);
    if (right_width)
        row_text(canvas, 155u - right_width, 0u, right_width, MENU_STATUS_BAR_HEIGHT,
                 right, UI_FONT_LIST, WHITE, true);
}

static void format_centivolts(unsigned mv, bool valid, char *out, unsigned size)
{
    unsigned cv = (mv + 5u) / 10u;
    if (valid) (void)format_text(out, size, "%u.%02uV", cv / 100u, cv % 100u);
    else (void)format_text(out, size, "--.--V");
}

static void draw_input(const ProgramScreen *screen, const UiCanvas *canvas)
{
    char value[15];
    format_centivolts(screen->input.voltage_mv, screen->input.voltage_valid, value, sizeof(value));
    text(canvas, 4u, 36u, 50u, value, UI_FONT_LIST_SELECTED,
         screen->input.voltage_valid ? WHITE : DIM, false);

    const bool pd_supplies_input = screen->input.source == INPUT_SOURCE_UNKNOWN &&
        screen->pd.state == PD_TELEMETRY_CONTRACT &&
        screen->input.voltage_valid && screen->input.voltage_mv >= INPUT_PD_MIN_INPUT_MV;
    const bool dc_supplies_input = screen->input.voltage_valid &&
        (screen->input.source == INPUT_SOURCE_DC ||
         (screen->input.source == INPUT_SOURCE_UNKNOWN && !pd_supplies_input &&
          screen->input.voltage_mv >= INPUT_GUARD_MIN_MV &&
          screen->input.voltage_mv <= INPUT_GUARD_START_MAX_MV));
    if (dc_supplies_input) {
        if (screen->input_cutoff_mv) {
            text(canvas, 5u, 62u, 49u, "Cutoff", UI_FONT_LIST, MUTED, false);
            format_centivolts(screen->input_cutoff_mv, true, value, sizeof(value));
            text(canvas, 4u, 76u, 50u, value, UI_FONT_LIST_SELECTED, WHITE, false);
        }
        return;
    }
    if (!pd_supplies_input && !screen->input.limit_valid) return;
    unsigned ma = pd_supplies_input ? screen->pd.contract_ma : screen->input.limit_current_ma;
    unsigned watts = pd_supplies_input ? screen->pd.available_power_w : screen->input.limit_power_w;
    unsigned ca = (ma + 5u) / 10u;
    (void)format_text(value, sizeof(value), "%u.%02uA", ca / 100u, ca % 100u);
    text(canvas, 4u, 55u, 50u, value, UI_FONT_LIST_SELECTED, WHITE, false);
    (void)format_text(value, sizeof(value), "%uW", watts);
    text(canvas, 4u, 75u, 50u, value, UI_FONT_LIST_SELECTED, WHITE, false);
}

enum {
    BATTERY_ICON_X = 59u, BATTERY_ICON_Y = 37u,
    BATTERY_ICON_WIDTH = 34u, BATTERY_ICON_HEIGHT = 54u
};

static void draw_battery_frame(const UiCanvas *canvas)
{
    enum { X = BATTERY_ICON_X, Y = BATTERY_ICON_Y,
           WIDTH = BATTERY_ICON_WIDTH, HEIGHT = BATTERY_ICON_HEIGHT };
    box(canvas, X + (WIDTH - 10u) / 2u, Y - 3u, 10u, 3u, DIVIDER);
    box(canvas, X, Y, WIDTH, HEIGHT, DIVIDER);
    box(canvas, X + 1u, Y + 1u, WIDTH - 2u, HEIGHT - 2u, BG);
}

static void draw_battery_level(const ProgramScreen *screen, const UiCanvas *canvas,
                               bool flowing, bool draining)
{
    enum { X = BATTERY_ICON_X, Y = BATTERY_ICON_Y,
           WIDTH = BATTERY_ICON_WIDTH, HEIGHT = BATTERY_ICON_HEIGHT,
           FILL_HEIGHT = HEIGHT - 4u };
    draw_battery_frame(canvas);
    unsigned percent;
    char level[9];
    if (!battery_percent_estimate(screen, &percent)) {
        center_in_box(canvas, X, Y, WIDTH, HEIGHT, "--%", UI_FONT_LIST, DIM);
        return;
    }
    percent = ((percent + 2u) / 5u) * 5u;
    const unsigned fill_height = (FILL_HEIGHT * percent + 50u) / 100u;
    const unsigned bottom = Y + HEIGHT - 2u;
    const unsigned top = bottom - fill_height;
    const uint16_t color = !flowing ? 0x42eeu : draining ? 0x82a6u : 0x3349u;
    if (fill_height)
        box(canvas, X + 2u, top, WIDTH - 4u, fill_height, color);
    if (flowing && fill_height) {
        unsigned line_height = draining ? 1u : 3u;
        if (line_height > fill_height) line_height = fill_height;
        const unsigned travel = screen->frame * (fill_height - line_height) / 15u;
        const unsigned y = draining ? top + travel : bottom - line_height - travel;
        box(canvas, X + 2u, y, WIDTH - 4u, line_height, draining ? 0xb3e9u : 0x554cu);
    }
    (void)format_text(level, sizeof(level), "%u%%", percent);
    center_in_box(canvas, X, Y, WIDTH, HEIGHT, level, UI_FONT_LIST, WHITE);
}

static void draw_balance_cells(const ProgramScreen *screen, const UiCanvas *canvas,
                               unsigned cells)
{
    enum { X = BATTERY_ICON_X, Y = BATTERY_ICON_Y,
           WIDTH = BATTERY_ICON_WIDTH, HEIGHT = BATTERY_ICON_HEIGHT, GAP = 1u };
    const unsigned cols = cells <= 3u ? 1u : 2u;
    const unsigned rows = (cells + cols - 1u) / cols;
    const unsigned tile_width = (WIDTH - 2u - (cols - 1u) * GAP) / cols;
    const unsigned tile_height = (HEIGHT - 2u - (rows - 1u) * GAP) / rows;
    const UiFont label_font = cols == 1u ? UI_FONT_LIST : UI_FONT_CARD;
    draw_battery_frame(canvas);
    for (unsigned cell = 0u; cell < cells; ++cell) {
        const unsigned bit = 1u << cell;
        const bool valid = (screen->battery.cell_valid_mask & bit) != 0u;
        const bool bleeding = valid && screen->running && (screen->bleed_mask & bit) != 0u;
        const unsigned column = cell % cols;
        const bool single_last = cols == 2u && column == 0u && cell + 1u == cells;
        const unsigned x = single_last ? X + (WIDTH - tile_width) / 2u :
            X + 1u + column * (tile_width + GAP);
        const unsigned y = Y + 1u + (cell / cols) * (tile_height + GAP);
        const char label[] = {'C', (char)('1' + cell), '\0'};
        box(canvas, x, y, tile_width, tile_height, bleeding ? DISCHARGE_ORANGE : valid ? CARD : BG);
        center_in_box(canvas, x, y, tile_width, tile_height, label, label_font,
                      bleeding ? DISCHARGE_ACCENT : valid ? WHITE : DIM);
    }
}

static bool cell_voltage_delta(const BatterySample *battery, uint16_t *delta_mv);

static void draw_flow(const UiCanvas *canvas, bool draining, uint16_t ink)
{
    const unsigned x = 95u, y = 59u;
    box(canvas, x, y + 3u, 10u, 2u, ink);
    for (unsigned depth = 1u; depth <= 3u; ++depth)
        box(canvas, draining ? x + 9u - depth : x + depth, y + 3u - depth,
            1u, 2u + 2u * depth, ink);
}

static void draw_dc_output(const ProgramScreen *screen, const UiCanvas *canvas)
{
    char value[18];
    const bool valid = screen->battery.pack_valid;
    format_centivolts(screen->battery.pack_mv, valid, value, sizeof(value));
    text(canvas, 95u, 36u, 62u, value, UI_FONT_LIST_SELECTED, valid ? WHITE : DIM, true);
    format_output_current(&screen->output_current, value, sizeof(value));
    text(canvas, 95u, 55u, 62u, value, UI_FONT_LIST_SELECTED,
         screen->output_current.current_valid ? WHITE : DIM, true);
    (void)format_text(value, sizeof(value), "Set %u.%uV",
        screen->dc_voltage_mv / 1000u, screen->dc_voltage_mv / 100u % 10u);
    row_text(canvas, 59u, 70u, 97u, 12u, value, UI_FONT_LIST, MUTED, false);
    (void)format_text(value, sizeof(value), "Limit %u.%uA",
        screen->dc_current_ma / 1000u, screen->dc_current_ma / 100u % 10u);
    row_text(canvas, 59u, 82u, 97u, 12u, value, UI_FONT_LIST, MUTED, false);
}

static void draw_battery_output(const ProgramScreen *screen, const UiCanvas *canvas)
{
    static const char *const modes_short[] = {
        [PROGRAM_MODE_BALANCE] = "BAC", [PROGRAM_MODE_CHARGE] = "CHG",
        [PROGRAM_MODE_STORAGE] = "STO", [PROGRAM_MODE_DISCHARGE] = "DSG",
        [PROGRAM_MODE_REPEAK] = "RPK", [PROGRAM_MODE_CYCLE_CD] = "C>D",
        [PROGRAM_MODE_CYCLE_DC] = "D>C", [PROGRAM_MODE_PB_NORMAL] = "NOR",
        [PROGRAM_MODE_PB_AGM] = "AGM", [PROGRAM_MODE_PB_COLD] = "CLD",
        [PROGRAM_MODE_BALANCE_ONLY] = "BAO"
    };
    const bool active = program_busy(screen);
    const bool draining = screen->last_transfer_discharge;
    const OutputCurrentDirection direction = draining ? OUTPUT_CURRENT_DISCHARGE :
                                                       OUTPUT_CURRENT_CHARGE;
    const bool balance_only = screen->mode == PROGRAM_MODE_BALANCE_ONLY;
    const unsigned cells = program_screen_cell_count(screen);
    const bool show_cells = cells >= 2u && cells <= 6u &&
        (balance_only || (screen->mode == PROGRAM_MODE_BALANCE && screen->battery.cell_valid_mask));
    const bool flowing = !balance_only &&
                         screen->running && screen->output_current.current_valid &&
                         screen->output_current.current_ma &&
                         screen->output_current.direction == direction;
    const uint16_t flow_ink = draining ? DISCHARGE_ACCENT : CHARGE_ACCENT;
    char value[20];
    if (cells)
        (void)format_text(value, sizeof(value), "%s %uS", chemistry_names[screen->chemistry], cells);
    else
        (void)format_text(value, sizeof(value), "%s", chemistry_names[screen->chemistry]);
    row_text(canvas, 59u, MENU_STATUS_BAR_HEIGHT, 72u, ACTIVITY_SUMMARY_HEIGHT,
             value, UI_FONT_LIST, WHITE, false);
    row_text(canvas, 131u, MENU_STATUS_BAR_HEIGHT, 24u, ACTIVITY_SUMMARY_HEIGHT,
             modes_short[screen->mode], UI_FONT_LIST, MUTED, true);
    if (show_cells) draw_balance_cells(screen, canvas, cells);
    else draw_battery_level(screen, canvas, flowing, draining);

    unsigned mv;
    const bool valid = activity_voltage(screen, &mv);
    format_centivolts(mv, valid, value, sizeof(value));
    const unsigned value_x = BATTERY_ICON_X + BATTERY_ICON_WIDTH;
    const unsigned value_width = 157u - value_x;
    text(canvas, value_x + 2u, 36u, value_width - 2u, value, UI_FONT_LIST_SELECTED,
         valid ? WHITE : DIM, true);
    if (balance_only) {
        const bool balancing = screen->program_status == PROGRAM_STATUS_BALANCING;
        const unsigned ca = (screen->average_bleed_ma + 5u) / 10u;
        if (balancing)
            (void)format_text(value, sizeof(value), "~%u.%02uA", ca / 100u, ca % 100u);
        text(canvas, value_x, 55u, value_width, balancing ? value : "--.--A",
             UI_FONT_LIST_SELECTED, balancing && ca ? DISCHARGE_ACCENT : DIM, true);
        uint16_t delta = 0u;
        const bool have_delta = cell_voltage_delta(&screen->battery, &delta);
        if (have_delta) (void)format_text(value, sizeof(value), "dV %umV", (unsigned)delta);
        row_text(canvas, value_x, 74u, value_width, 14u, have_delta ? value : "dV --mV",
                 delta < 1000u ? UI_FONT_LIST : UI_FONT_CARD, have_delta ? WHITE : DIM, true);
        return;
    }
    if (screen->moved_mah_valid && !active) {
        text(canvas, value_x, 57u, value_width, draining ? "Last out" : "Last in",
             UI_FONT_LIST, MUTED, true);
    } else {
        format_output_current(&screen->output_current, value, sizeof(value));
        text(canvas, 105u, 55u, 52u, value, UI_FONT_LIST_SELECTED,
             flowing ? flow_ink : DIM, true);
    }
    if (screen->moved_mah_valid) {
        const unsigned ah_threshold = show_cells ? 10000u : 100000u;
        const char *unit = screen->moved_mah < ah_threshold ? "mAh" : "Ah";
        if (screen->moved_mah < ah_threshold)
            (void)format_text(value, sizeof(value), "%u%s", (unsigned)screen->moved_mah, unit);
        else (void)format_text(value, sizeof(value), "%u.%u%s",
                    (unsigned)screen->moved_mah / 1000u,
                    (unsigned)screen->moved_mah / 100u % 10u, unit);
    } else (void)format_text(value, sizeof(value), "--mAh");
    text(canvas, value_x, 75u, value_width, value, UI_FONT_LIST_SELECTED,
         screen->moved_mah_valid ? flow_ink : DIM, true);
    if (flowing && !show_cells) draw_flow(canvas, draining, flow_ink);

}

static void draw_activity(const ProgramScreen *screen, const UiCanvas *canvas)
{
    const bool active = program_busy(screen);
    char time[16];
    const char *header_right = screen->dc_power_selected ? "DC POWER" : 0;
    if (!screen->dc_power_selected &&
        (screen->running || screen->program_status == PROGRAM_STATUS_DONE)) {
        unsigned minutes = screen->elapsed_ms / 60000u;
        if (minutes < 60u)
            (void)format_text(time, sizeof(time), "%02u:%02u", minutes,
                              (screen->elapsed_ms / 1000u) % 60u);
        else (void)format_text(time, sizeof(time), "%u:%02uh", minutes / 60u, minutes % 60u);
        header_right = time;
    }
    draw_status_header(screen, canvas, header_right);
    box(canvas, 0u, MENU_STATUS_BAR_HEIGHT, 160u, ACTIVITY_SUMMARY_HEIGHT, CARD);
    box(canvas, 54u, MENU_STATUS_BAR_HEIGHT, 1u, 74u, DIVIDER);
    row_text(canvas, 5u, MENU_STATUS_BAR_HEIGHT, 40u, ACTIVITY_SUMMARY_HEIGHT,
             "IN", UI_FONT_LIST, MUTED, false);
    draw_input(screen, canvas);
    if (screen->dc_power_selected) {
        row_text(canvas, 59u, MENU_STATUS_BAR_HEIGHT, 72u, ACTIVITY_SUMMARY_HEIGHT,
                 "OUT", UI_FONT_LIST, MUTED, false);
        draw_dc_output(screen, canvas);
    } else draw_battery_output(screen, canvas);
    box(canvas, 4u, 94u, 152u, 17u, active ? STOP_RED : START_GREEN);
    center_in_box(canvas, 4u, 94u, 152u, 17u, active ? "STOP" : "START",
                  UI_FONT_LIST, MENU_FOCUS_INK);
    page_link(canvas, true, "Program");
    if (!screen->dc_power_selected) page_link(canvas, false, "Cells");
}

void program_screen_set_input(ProgramScreen *screen, const InputSample *sample)
{
    if (!screen) return;
    screen->input = sample ? *sample : (InputSample){0};
    if (!screen->input.voltage_valid) screen->input.voltage_mv = 0u;
    if (!screen->input.limit_valid) {
        screen->input.limit_current_ma = 0u;
        screen->input.limit_power_w = 0u;
    }
}

void program_screen_set_pd_telemetry(ProgramScreen *screen,
                                const PdTelemetry *telemetry)
{
    if (!screen) return;
    screen->pd = telemetry ? *telemetry : (PdTelemetry){0};
    if (screen->pd.state != PD_TELEMETRY_CONTRACT) {
        screen->pd.contract_mv = 0u;
        screen->pd.contract_ma = 0u;
        screen->pd.available_power_w = 0u;
    }
}

void program_screen_set_battery(ProgramScreen *screen, const BatterySample *sample)
{
    if (!screen) return;
    bool prior_pack_valid = screen->battery.pack_valid;
    uint8_t prior_cell_mask = screen->battery.cell_valid_mask;
    if (sample) screen->battery = *sample;
    else zero_memory(&screen->battery, sizeof(screen->battery));
    if (!screen->battery.pack_valid) screen->battery.pack_mv = 0u;
    for (unsigned i = 0u; i < 6u; ++i)
        if ((screen->battery.cell_valid_mask & (1u << i)) == 0u)
            screen->battery.cell_mv[i] = 0u;
    if (!screen->battery.pack_valid || !prior_pack_valid ||
        prior_cell_mask != screen->battery.cell_valid_mask ||
        (screen->ir_cell_valid_mask & (uint8_t)~screen->battery.cell_valid_mask) != 0u ||
        (screen->ir_pack_reference_mv &&
         ((uint32_t)screen->battery.pack_mv + 300u <
              screen->ir_pack_reference_mv ||
          (uint32_t)screen->ir_pack_reference_mv + 300u <
              screen->battery.pack_mv)))
    {
        program_screen_clear_ir_result(screen);
        screen->ir_available = false;
        screen->ir_request_pending = false;
    }
    if (ir_connection_sample_valid(screen)) {
        screen->ir_absent_streak = 0u;
        if (screen->ir_present_streak < 2u) ++screen->ir_present_streak;
        if (screen->ir_present_streak == 2u)
            screen->ir_connection_confirmed = true;
    } else {
        screen->ir_present_streak = 0u;
        if (!screen->battery.pack_valid &&
            screen->battery.cell_valid_mask == 0u) {
            if (screen->ir_absent_streak < 2u) ++screen->ir_absent_streak;
            if (screen->ir_absent_streak == 2u) {
                screen->ir_connection_confirmed = false;
                screen->ir_auto_issued = false;
                screen->ir_available = false;
                screen->ir_request_pending = false;
                program_screen_clear_ir_result(screen);
            }
        } else screen->ir_absent_streak = 0u;
    }
    maybe_request_ir_once(screen);
}

bool program_screen_update_balance_meter(ProgramScreen *screen, bool external_input_present)
{
    if (!screen) return false;
    /* Keep the meter locked through missing tap samples until IN returns. */
    const bool meter_only = !external_input_present &&
        (screen->balance_meter_only || (screen->battery.cell_valid_mask & 1u) != 0u);
    if (meter_only == screen->balance_meter_only) return false;
    screen->balance_meter_only = meter_only;
    if (meter_only) {
        screen->page = PROGRAM_SCREEN_CELLS;
        screen->editing = false;
        screen->action_request = PROGRAM_ACTION_NONE;
        if (screen->ir_request_pending) {
            screen->ir_request_pending = false;
            screen->ir_auto_issued = false;
        }
    } else {
        maybe_request_ir_once(screen);
    }
    return true;
}

void program_screen_clear_ir_result(ProgramScreen *screen)
{
    if (!screen) return;
    screen->ir_cell_valid_mask = 0u;
    screen->ir_pack_reference_mv = 0u;
    screen->ir_pack_mohm = 0u;
    screen->ir_outcome = RESISTANCE_RESULT_NONE;
    screen->cells_header_alternating = false;
    screen->cells_header_show_ir = false;
    for (unsigned i = 0u; i < 6u; ++i) screen->ir_cell_mohm[i] = 0u;
}

static bool pack_only_view(const ProgramScreen *screen)
{
    return (screen->mode == PROGRAM_MODE_CHARGE ||
            (screen->mode == PROGRAM_MODE_DISCHARGE && lithium(screen))) &&
           screen->battery.pack_valid && !screen->battery.cell_valid_mask;
}

static void set_pack_ir(ProgramScreen *screen, uint16_t pack_mohm, uint16_t reference_mv)
{
    if (!pack_only_view(screen) || pack_mohm < 1u || pack_mohm > 999u)
        return;
    screen->ir_pack_mohm = pack_mohm;
    screen->ir_pack_reference_mv = reference_mv ? reference_mv : screen->battery.pack_mv;
    screen->ir_outcome = RESISTANCE_RESULT_DONE;
}

void program_screen_set_active_ir_pack(ProgramScreen *screen, uint16_t pack_mohm,
                                  uint16_t reference_mv)
{
    if (screen && (screen->program_status == PROGRAM_STATUS_CHARGING ||
              screen->program_status == PROGRAM_STATUS_DISCHARGING))
        set_pack_ir(screen, pack_mohm, reference_mv);
}

void program_screen_set_ir_result(ProgramScreen *screen, const IrOutput *result)
{
    if (!screen) return;
    screen->ir_request_pending = false;
    program_screen_clear_ir_result(screen);
    if (!result) return;
    if (result->phase == IR_FAULT) {
        screen->ir_outcome = result->fault == IR_STOPPED ?
                        RESISTANCE_RESULT_ABORTED : RESISTANCE_RESULT_FAILED;
        return;
    }
    if (result->phase != IR_DONE) return;
    screen->ir_outcome = RESISTANCE_RESULT_FAILED;
    if (!result->result_valid ||
        !screen->battery.pack_valid || program_busy(screen) ||
        screen->cells < 1u || screen->cells > 6u)
        return;
    if (!result->cell_valid_mask) {
        set_pack_ir(screen, result->pack_mohm, result->pack_reference_mv);
        return;
    }
    uint8_t required = (uint8_t)((1u << screen->cells) - 1u);
    if (result->cell_valid_mask != required ||
        (screen->battery.cell_valid_mask & required) != required)
        return;
    for (unsigned i = 0u; i < screen->cells; ++i)
        if (result->cell_mohm[i] < 1u || result->cell_mohm[i] > 999u)
            return;
    screen->ir_pack_reference_mv = result->pack_reference_mv ?
                              result->pack_reference_mv : screen->battery.pack_mv;
    screen->ir_cell_valid_mask = required;
    for (unsigned i = 0u; i < screen->cells; ++i)
        screen->ir_cell_mohm[i] = result->cell_mohm[i];
    screen->ir_outcome = RESISTANCE_RESULT_DONE;
    screen->cells_header_show_ir = screen->ir_measuring;
}

bool program_screen_set_active_ir_cells(ProgramScreen *screen, uint8_t mask,
                                   const uint16_t cells_mohm[6])
{
    if (!screen || !cells_mohm ||
        (screen->program_status != PROGRAM_STATUS_DISCHARGING &&
         screen->program_status != PROGRAM_STATUS_CHARGING) ||
        !screen->battery.pack_valid || screen->cells < 1u || screen->cells > 6u ||
        mask != (uint8_t)((1u << screen->cells) - 1u) ||
        (screen->battery.cell_valid_mask & mask) != mask)
        return false;
    for (unsigned i = 0u; i < screen->cells; ++i)
        if (cells_mohm[i] < 1u || cells_mohm[i] > 999u) return false;
    program_screen_clear_ir_result(screen);
    screen->ir_pack_reference_mv = screen->battery.pack_mv;
    screen->ir_cell_valid_mask = mask;
    for (unsigned i = 0u; i < screen->cells; ++i)
        screen->ir_cell_mohm[i] = cells_mohm[i];
    screen->ir_outcome = RESISTANCE_RESULT_DONE;
    return true;
}

bool program_screen_set_active_ir_result(ProgramScreen *screen, uint16_t cell_mohm)
{
    const uint16_t cells_mohm[6] = {cell_mohm};
    return program_screen_set_active_ir_cells(screen, 1u, cells_mohm);
}

uint32_t program_screen_sum_cell_ir(const ProgramScreen *screen)
{
    uint32_t total = 0u;
    for (unsigned i = 0u; i < 6u; ++i)
        if (screen->ir_cell_valid_mask & (1u << i)) total += screen->ir_cell_mohm[i];
    return total;
}

static bool complete_cell_ir(const ProgramScreen *screen)
{
    return screen->ir_outcome == RESISTANCE_RESULT_DONE &&
           screen->battery.pack_valid && screen->ir_cell_valid_mask != 0u &&
           screen->ir_cell_valid_mask == screen->battery.cell_valid_mask;
}

void program_screen_update_cells_header(ProgramScreen *screen, uint32_t now_ms)
{
    if (!screen) return;
    if (screen->page != PROGRAM_SCREEN_CELLS || screen->ir_measuring ||
        !complete_cell_ir(screen)) {
        screen->cells_header_alternating = false;
        screen->cells_header_show_ir = false;
        return;
    }
    if (!screen->cells_header_alternating) {
        screen->cells_header_started_ms = now_ms;
        if (screen->cells_header_show_ir)
            screen->cells_header_started_ms -= CELLS_HEADER_INTERVAL_MS;
        screen->cells_header_alternating = true;
    }
    uint32_t elapsed_ms = now_ms - screen->cells_header_started_ms;
    screen->cells_header_show_ir = (elapsed_ms / CELLS_HEADER_INTERVAL_MS) % 2u != 0u;
}

void program_screen_set_ir_available(ProgramScreen *screen, bool available)
{
    if (!screen) return;
    screen->ir_available = available;
    if (!available) screen->ir_request_pending = false;
    else maybe_request_ir_once(screen);
}

bool program_screen_take_ir_request(ProgramScreen *screen)
{
    if (!screen || !screen->ir_request_pending) return false;
    screen->ir_request_pending = false;
    return true;
}

void program_screen_set_output_current(ProgramScreen *screen,
                                  const OutputCurrentSample *sample)
{
    if (!screen) return;
    if (sample) screen->output_current = *sample;
    else zero_memory(&screen->output_current, sizeof(screen->output_current));
    if (!screen->output_current.current_valid) {
        screen->output_current.current_ma = 0u;
        screen->output_current.direction = OUTPUT_CURRENT_ZERO;
    }
}

void program_screen_select_dc_power(ProgramScreen *screen, bool on, uint16_t voltage_mv,
                            uint16_t current_ma)
{
    if (!screen) return;
    /* Keep the selected program fixed while a controller owns the output. */
    if (on && (program_busy(screen) ||
               screen->action_request != PROGRAM_ACTION_NONE)) return;
    screen->dc_power_selected = on;
    if (on) {
        program_screen_clear_ir_result(screen);
        screen->ir_available = false;
        screen->ir_request_pending = false;
    }
    screen->dc_voltage_mv = voltage_mv < dc_voltage_range.min ? (uint16_t)dc_voltage_range.min :
        voltage_mv > dc_voltage_range.max ? (uint16_t)dc_voltage_range.max : voltage_mv - voltage_mv % 100u;
    screen->dc_current_ma = current_ma < dc_current_range.min ? (uint16_t)dc_current_range.min :
        current_ma > dc_current_range.max ? (uint16_t)dc_current_range.max : current_ma - current_ma % 100u;
}

void program_screen_set_debug(ProgramScreen *screen, uint8_t raw_keys,
                         uint32_t loop_count)
{
    if (!screen) return;
    screen->debug_enabled = true;
    screen->debug_raw_keys = raw_keys & 127u;
    screen->debug_loop_count = loop_count;
}


static bool cell_voltage_delta(const BatterySample *battery, uint16_t *delta_mv)
{
    uint16_t lowest = UINT16_MAX;
    uint16_t highest = 0u;
    unsigned count = 0u;
    for (unsigned cell = 0u; cell < 6u; ++cell) {
        if (!(battery->cell_valid_mask & (1u << cell))) continue;
        uint16_t mv = battery->cell_mv[cell];
        if (mv < lowest) lowest = mv;
        if (mv > highest) highest = mv;
        ++count;
    }
    if (count < 2u) return false;
    *delta_mv = highest - lowest;
    return true;
}

static void draw_pack_only(const ProgramScreen *screen, const UiCanvas *canvas)
{
    char value[20];
    draw_status_header(screen, canvas, "Pack");
    format_output_voltage(screen->battery.pack_mv, screen->battery.pack_valid,
                          value, sizeof(value));
    center(canvas, 0u, 43u, 160u, value, UI_FONT_LIST_SELECTED,
           screen->battery.pack_valid ? WHITE : DIM);
    if (screen->ir_pack_mohm) {
        (void)format_text(value, sizeof(value), "%u m\x7f",
                          (unsigned)screen->ir_pack_mohm);
        center(canvas, 0u, 65u, 160u, value, UI_FONT_LIST, MUTED);
    } else center(canvas, 0u, 65u, 160u, "No cell taps", UI_FONT_LIST, MUTED);
    page_link(canvas, true, "Activity");
}

static void draw_ir_footer(const ProgramScreen *screen, const UiCanvas *canvas)
{
    const uint16_t ink = screen->ir_measuring || screen->ir_hold_percent ? WHITE :
        program_screen_ir_ready(screen) ? MUTED : DIM;
    if (!screen->ir_measuring && screen->ir_hold_percent) {
        const unsigned filled = IR_FOOTER_WIDTH * screen->ir_hold_percent / 100u;
        box(canvas, IR_FOOTER_X + IR_FOOTER_WIDTH - filled, IR_FOOTER_Y,
            filled, IR_FOOTER_HEIGHT, 0x32ceu);
    }
    row_text(canvas, 90u, IR_FOOTER_Y, 52u, IR_FOOTER_HEIGHT,
             screen->ir_measuring ? "IR..." : "IR", UI_FONT_LIST, ink, true);
    menu_vertical_arrow(canvas, 150u, MENU_FOOTER_ARROW_Y, false, ink);
}

static void draw_cells(const ProgramScreen *screen, const UiCanvas *canvas)
{
    if (!screen->balance_meter_only && !screen->battery.cell_valid_mask &&
        (!lithium(screen) || pack_only_view(screen))) {
        draw_pack_only(screen, canvas);
        return;
    }

    char value[20];
    uint16_t delta_mv;
    if (screen->cells_header_show_ir && complete_cell_ir(screen)) {
        value[0] = (char)UI_GLYPH_SIGMA;
        (void)format_text(value + 1, sizeof(value) - 1u, "%um\x7f",
                          (unsigned)program_screen_sum_cell_ir(screen));
    } else if (cell_voltage_delta(&screen->battery, &delta_mv))
        (void)format_text(value, sizeof(value), "dV %umV", delta_mv);
    else (void)format_text(value, sizeof(value), "dV --");
    draw_status_header(screen, canvas, value);
    for (unsigned cell = 0u; cell < 6u; ++cell) {
        unsigned x = (cell % 2u) * 81u;
        unsigned y = MENU_STATUS_BAR_HEIGHT + 3u + (cell / 2u) * 29u;
        bool valid = (screen->battery.cell_valid_mask & (1u << cell)) != 0u;
        uint16_t details_ink = valid ? MUTED : DIM;
        (void)format_text(value, sizeof(value), "C%u", cell + 1u);
        text(canvas, x + 5u, y + 1u, 17u, value, UI_FONT_LIST, details_ink, false);
        if (valid) format_output_voltage(screen->battery.cell_mv[cell], true, value, sizeof(value));
        else (void)format_text(value, sizeof(value), "--");
        text(canvas, x + 24u, y, 51u, value, UI_FONT_LIST_SELECTED,
             valid ? WHITE : DIM, true);
        bool ir_valid = valid && (screen->ir_cell_valid_mask & (1u << cell)) != 0u;
        if (ir_valid)
            (void)format_text(value, sizeof(value), "%u m\x7f",
                              (unsigned)screen->ir_cell_mohm[cell]);
        else (void)format_text(value, sizeof(value), "--");
        text(canvas, x + 15u, y + 15u, 60u, value, UI_FONT_LIST, ir_valid ? MUTED : DIM, true);
    }
    if (!screen->balance_meter_only) {
        page_link(canvas, true, "Activity");
        draw_ir_footer(screen, canvas);
    }
}

static void format_usb_pins(char out[6], uint8_t sample, bool captured)
{
    out[0] = captured ? (char)('0' + (sample & 1u)) : '-';
    out[1] = captured ? (char)('0' + ((sample >> 1u) & 1u)) : '-';
    out[2] = '/';
    out[3] = captured ? (char)('0' + ((sample >> 2u) & 1u)) : '-';
    out[4] = captured ? (char)('0' + ((sample >> 3u) & 1u)) : '-';
    out[5] = '\0';
}

static void draw_debug(const ProgramScreen *screen, const UiCanvas *canvas)
{
    unsigned resets = (unsigned)((screen->debug_loop_count / 100u) % 100u);
    char label[40];
    (void)format_text(label, sizeof(label), "D%u M%u R%u S%u",
                      (unsigned)(screen->debug_raw_keys & 1u),
                      (unsigned)((screen->debug_raw_keys >> 1) & 1u),
                      resets, (unsigned)(screen->debug_loop_count % 100u));
    uint32_t hardware = screen->debug_loop_count / 10000u;
    char hardware_label[40];
    (void)format_text(hardware_label, sizeof(hardware_label),
                      "C%u A%u P%u%u G%u%u B%u%u",
                      (unsigned)(hardware & 1u),
                      (unsigned)((hardware >> 1u) & 1u),
                      (unsigned)((hardware >> 2u) & 15u),
                      (unsigned)((hardware >> 6u) & 15u),
                      (unsigned)((hardware >> 16u) & 1u),
                      (unsigned)((hardware >> 17u) & 1u),
                      (unsigned)((screen->debug_raw_keys >> 5u) & 1u),
                      (unsigned)((screen->debug_raw_keys >> 6u) & 1u));
    char endpoint_label[40];
    (void)format_text(endpoint_label, sizeof(endpoint_label),
                      "RX%u TX%u P15=%u W%u",
                      (unsigned)((hardware >> 10u) & 3u),
                      (unsigned)((hardware >> 12u) & 3u),
                      (unsigned)((screen->debug_raw_keys >> 3u) & 1u),
                      (unsigned)((screen->debug_raw_keys >> 4u) & 1u));
    box(canvas, 0u, 0u, 160u,
        92u,
        0x001Fu);
    text(canvas, 4u, 1u, 152u, label, UI_FONT_LIST, WHITE, false);
    text(canvas, 4u, 19u, 152u, hardware_label,
         UI_FONT_LIST, WHITE, false);
    text(canvas, 4u, 37u, 152u, endpoint_label,
         UI_FONT_LIST, WHITE, false);
    char released[6], before_enable[6], after_enable[6];
    format_usb_pins(released, screen->debug_usb_trace.after_attach,
                    (screen->debug_raw_keys & 4u) != 0u);
    format_usb_pins(before_enable, screen->debug_usb_trace.before_address_enable,
                    resets != 0u);
    format_usb_pins(after_enable, screen->debug_usb_trace.after_address_enable,
                    resets != 0u);
    char pin_label[32];
    (void)format_text(pin_label, sizeof(pin_label), "J%s K%s", released,
                      before_enable);
    text(canvas, 4u, 55u, 152u, pin_label, UI_FONT_LIST, WHITE, false);
    (void)format_text(pin_label, sizeof(pin_label), "L%s SOF%u/%u", after_enable,
                      (unsigned)((hardware >> 14u) & 1u),
                      (unsigned)((hardware >> 15u) & 1u));
    text(canvas, 4u, 73u, 152u, pin_label, UI_FONT_LIST, WHITE, false);
}

void program_screen_render(const ProgramScreen *screen, const UiCanvas *canvas)
{
    if (!screen || !canvas || !canvas->fill_rect || !canvas->glyph) return;
    box(canvas, 0u, 0u, 160u, 128u, BG);
    if (screen->balance_meter_only) {
        draw_cells(screen, canvas);
        return;
    }
    if (screen->page == PROGRAM_SCREEN_ACTIVITY) draw_activity(screen, canvas);
    else if (screen->page == PROGRAM_SCREEN_CELLS) draw_cells(screen, canvas);
    else if (screen->editing) {
        if (digit_editor(screen)) draw_digits(screen, canvas);
        else draw_options(screen, canvas);
    } else draw_program(screen, canvas);
    if (screen->storage_error && screen->page == PROGRAM_SCREEN_SETUP) {
        box(canvas, 5u, 47u, 150u, 36u, STOP);
        center_in_box(canvas, 8u, 47u, 144u, 36u, "SAVE FAILED", UI_FONT_LIST, WHITE);
    }
    if (screen->fault_pending) {
        const char *message = error_message(screen->fault_code);
        box(canvas, 7u, 19u, 146u, 91u, STOP);
        box(canvas, 8u, 20u, 144u, 89u, CARD);
        center(canvas, 11u, 27u, 138u,
               screen->program_status == PROGRAM_STATUS_REJECTED ? "START BLOCKED" :
               "PROGRAM STOPPED", UI_FONT_MAIN, MUTED);

        if (screen->connection_issue != PROGRAM_CONNECTION_OK)
            draw_connection_issue(screen, canvas);
        else
        {
            enum { FAULT_LINE_LENGTH = 17u };
            char line[FAULT_LINE_LENGTH + 1u];
            unsigned y = 47u;
            while (*message && y < 80u) {
                unsigned length = text_length(message);
                unsigned count = length < FAULT_LINE_LENGTH ? length : FAULT_LINE_LENGTH;
                if (length > count) {
                    unsigned word_end = count;
                    while (word_end && message[word_end] != ' ') --word_end;
                    if (word_end) count = word_end;
                }
                for (unsigned i = 0u; i < count; ++i) line[i] = message[i];
                line[count] = '\0';
                center(canvas, 11u, y, 138u, line, UI_FONT_LIST, WHITE);
                message += count;
                while (*message == ' ') ++message;
                y += 17u;
            }
        }
        center(canvas, 11u, 91u, 138u, "ENTER  OK", UI_FONT_MAIN, WHITE);
    }
    if (screen->debug_enabled && screen->page == PROGRAM_SCREEN_SETUP)
        draw_debug(screen, canvas);
}

static void fill_rect(void *context, uint8_t x, uint8_t y,
                      uint8_t width, uint8_t height, uint16_t color)
{
    UiRgb565Strip *strip = (UiRgb565Strip *)context;
    unsigned left = x, top = y;
    unsigned right = (unsigned)x + width, bottom = (unsigned)y + height;
    unsigned strip_right = (unsigned)strip->origin_x + strip->width;
    unsigned strip_bottom = (unsigned)strip->origin_y + strip->height;
    if (left < strip->origin_x) left = strip->origin_x;
    if (top < strip->origin_y) top = strip->origin_y;
    if (right > strip_right) right = strip_right;
    if (bottom > strip_bottom) bottom = strip_bottom;
    if (left >= right || top >= bottom) return;
    for (unsigned row = top; row < bottom; ++row) {
        unsigned offset = (row - strip->origin_y) * strip->stride;
        for (unsigned col = left; col < right; ++col)
            strip->pixels[offset + col - strip->origin_x] = color;
    }
}

static void glyph(void *context, uint8_t x, uint8_t y,
                  char ascii, UiFont font, uint16_t color)
{ ui_glyph_rgb565((UiRgb565Strip *)context, x, y, ascii, font, color); }

bool program_screen_draw_ir_footer(const ProgramScreen *screen, uint16_t *pixels,
                                   uint32_t capacity, LcdPixelStream stream)
{
    if (!screen || !pixels || !stream || capacity < IR_FOOTER_WIDTH * IR_FOOTER_HEIGHT)
        return false;
    UiRgb565Strip area = {
        .pixels = pixels, .stride = IR_FOOTER_WIDTH,
        .origin_x = IR_FOOTER_X, .origin_y = IR_FOOTER_Y,
        .width = IR_FOOTER_WIDTH, .height = IR_FOOTER_HEIGHT
    };
    const UiCanvas canvas = {.ctx = &area, .fill_rect = fill_rect, .glyph = glyph};
    box(&canvas, IR_FOOTER_X, IR_FOOTER_Y, IR_FOOTER_WIDTH, IR_FOOTER_HEIGHT, BG);
    draw_ir_footer(screen, &canvas);
    return stream(IR_FOOTER_X, IR_FOOTER_Y, IR_FOOTER_X + IR_FOOTER_WIDTH - 1,
                  IR_FOOTER_Y + IR_FOOTER_HEIGHT - 1, pixels) == 0;
}

bool program_screen_draw_strip(const ProgramScreen *screen, uint8_t y,
                          uint16_t *pixels, uint32_t capacity,
                          LcdPixelStream stream)
{
    if (!screen || !pixels || !stream || capacity < LCD_STRIP_PIXELS ||
        y >= UI_SCREEN_HEIGHT || y % LCD_STRIP_HEIGHT != 0u)
        return false;
    UiRgb565Strip strip = {
        .pixels = pixels, .stride = UI_SCREEN_WIDTH,
        .origin_x = 0u, .origin_y = y,
        .width = UI_SCREEN_WIDTH, .height = LCD_STRIP_HEIGHT
    };
    UiCanvas canvas = {
        .ctx = &strip, .fill_rect = fill_rect, .glyph = glyph
    };
    for (unsigned i = 0u; i < LCD_STRIP_PIXELS; ++i)
        pixels[i] = BG;
    program_screen_render(screen, &canvas);
    return stream(0, (int)y, UI_SCREEN_WIDTH - 1,
                  (int)y + LCD_STRIP_HEIGHT - 1, pixels) == 0;
}

bool program_screen_draw(const ProgramScreen *screen, uint16_t *pixels,
                    uint32_t capacity, LcdPixelStream stream)
{
    if (!screen || !pixels || !stream || capacity < LCD_STRIP_PIXELS)
        return false;
    for (unsigned y = 0u; y < UI_SCREEN_HEIGHT;
         y += LCD_STRIP_HEIGHT) {
        if (!program_screen_draw_strip(screen, (uint8_t)y, pixels, capacity, stream))
            return false;
    }
    return true;
}
