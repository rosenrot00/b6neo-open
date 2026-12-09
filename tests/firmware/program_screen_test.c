#include "program_screen.h"
#include "error_messages.h"
#include "menu_style.h"
#include <assert.h>
#include <stdint.h>
#include <string.h>

static void check_render(const ProgramScreen *demo);

typedef struct {
    char lines[128][96];
    unsigned length[128];
    uint16_t action_fill;
    uint8_t tile_mask, orange_tile_mask;
    uint8_t scroll_y, scroll_height, battery_width;
} TextCapture;

static void check_box(void *ctx, uint8_t x, uint8_t y,
                      uint8_t width, uint8_t height, uint16_t color)
{
    TextCapture *capture = ctx;
    assert((unsigned)x + width <= 160u);
    assert((unsigned)y + height <= 128u);
    if (x == 4u && y == 94u && width == 152u && height == 17u)
        capture->action_fill = color;
    if (x == 59u && y == 37u && height == 54u) capture->battery_width = width;
    if (x == 158u && width == 2u && color == MENU_INK) {
        capture->scroll_y = y;
        capture->scroll_height = height;
    }
}

static void capture_glyph(void *ctx, uint8_t x, uint8_t y, char ascii,
                          UiFont font, uint16_t color)
{
    (void)font;
    TextCapture *capture = ctx;
    assert(x < 160u && y < 128u);
    if (x >= 59u && x < 93u && y >= 37u && y < 91u && ascii >= '1' && ascii <= '6') {
        capture->tile_mask |= (uint8_t)(1u << (ascii - '1'));
        if (color == 0xfe10u) capture->orange_tile_mask |= (uint8_t)(1u << (ascii - '1'));
    }
    assert(capture->length[y] + 1u < sizeof(capture->lines[y]));
    capture->lines[y][capture->length[y]++] = ascii;
    capture->lines[y][capture->length[y]] = '\0';
}

static void capture_activity(const ProgramScreen *demo, TextCapture *capture)
{
    memset(capture, 0, sizeof(*capture));
    UiCanvas canvas = {capture, check_box, capture_glyph};
    program_screen_render(demo, &canvas);
}

static bool capture_in_area(const TextCapture *capture, const char *needle,
                            unsigned top, unsigned bottom)
{
    for (unsigned y = top; y < bottom; ++y)
        if (strstr(capture->lines[y], needle)) return true;
    return false;
}

static bool capture_has(const TextCapture *capture, const char *needle)
{ return capture_in_area(capture, needle, 0u, UI_SCREEN_HEIGHT); }

static void check_balance_cell_tiles(void)
{
    ProgramScreen screen;
    program_screen_init(&screen);
    screen.mode = PROGRAM_MODE_BALANCE_ONLY;
    screen.cells = 6u;
    screen.battery = (BatterySample){.pack_valid = true, .pack_mv = 14100u,
        .cell_valid_mask = 0x0fu, .cell_mv = {3300u, 3300u, 3700u, 3800u}};
    program_screen_set_program_status(&screen, PROGRAM_STATUS_BALANCING);
    screen.bleed_mask = 0x0cu;
    screen.average_bleed_ma = 490u;
    TextCapture capture;
    capture_activity(&screen, &capture);
    assert(capture.battery_width == 34u);
    assert(capture_has(&capture, "~0.49A"));
    assert(capture.tile_mask == 0x0fu && capture.orange_tile_mask == 0x0cu);
    assert(capture_has(&capture, "dV") && capture_has(&capture, "500mV"));
    assert(!capture_has(&capture, "mAh"));
    assert(capture_in_area(&capture, "DISCHARGING", 0u, MENU_STATUS_BAR_HEIGHT));
    screen.page = PROGRAM_SCREEN_CELLS;
    capture_activity(&screen, &capture);
    assert(capture_in_area(&capture, "DISCHARGING", 0u, MENU_STATUS_BAR_HEIGHT));
    assert(capture_in_area(&capture, "dV 500mV", 0u, MENU_STATUS_BAR_HEIGHT));
    program_screen_set_program_status(&screen, PROGRAM_STATUS_DONE);
    capture_activity(&screen, &capture);
    assert(capture.tile_mask == 0x0fu && capture.orange_tile_mask == 0u);
    assert(!capture_has(&capture, "~0.49A"));

    screen.mode = PROGRAM_MODE_BALANCE;
    screen.cells = 6u;
    screen.battery.cell_valid_mask = 0x3fu;
    screen.battery.cell_mv[4] = 3850u;
    screen.battery.cell_mv[5] = 3820u;
    program_screen_set_program_status(&screen, PROGRAM_STATUS_CHARGING);
    screen.bleed_mask = 0x21u;
    program_screen_set_moved_mah(&screen, true, 9500u);
    capture_activity(&screen, &capture);
    assert(capture.battery_width == 34u);
    assert(capture.tile_mask == 0x3fu && capture.orange_tile_mask == 0x21u);
    assert(capture_has(&capture, "9500mAh"));
    screen.battery.cell_valid_mask &= 0x1fu;
    capture_activity(&screen, &capture);
    assert(capture.tile_mask == 0x3fu && capture.orange_tile_mask == 1u);
}

static void check_activity_telemetry(ProgramScreen *demo)
{
    TextCapture capture;
    demo->page = PROGRAM_SCREEN_ACTIVITY;
    OutputCurrentSample current = {
        .current_valid = true,
        .direction = OUTPUT_CURRENT_CHARGE,
        .current_ma = 1230u
    };
    program_screen_set_output_current(demo, &current);
    capture_activity(demo, &capture);
    assert(strstr(capture.lines[55], "1.23A"));
    assert(!capture_has(&capture, "+1.23A"));
    check_render(demo);

    current.direction = OUTPUT_CURRENT_DISCHARGE;
    current.current_ma = 100u;
    program_screen_set_output_current(demo, &current);
    capture_activity(demo, &capture);
    assert(strstr(capture.lines[55], "0.10A"));
    assert(!capture_has(&capture, "-0.10A"));

    program_screen_set_output_current(demo, 0);
    capture_activity(demo, &capture);
    assert(strstr(capture.lines[55], "--.--A"));

    BatterySample battery = {.pack_valid = true, .pack_mv = 14800u};
    program_screen_set_battery(demo, &battery);
    InputSample input = {.voltage_valid = true, .voltage_mv = 12000u};
    program_screen_set_input(demo, &input);
    PdTelemetry pd = {
        .state = PD_TELEMETRY_CONTRACT, .contract_mv = 12000u,
        .contract_ma = 1650u, .available_power_w = 15u
    };
    program_screen_set_pd_telemetry(demo, &pd);
    capture_activity(demo, &capture);
    assert(strstr(capture.lines[36], "14.80V"));
    assert(strstr(capture.lines[36], "12.00V"));
    assert(strstr(capture.lines[55], "1.65A"));
    assert(strstr(capture.lines[75], "15W"));
    assert(!capture_has(&capture, "MAX"));
    assert(!capture_has(&capture, "USB-C"));
    assert(capture_has(&capture, "%"));
    assert(!capture_has(&capture, "PD12.0V"));

    /* Active PD selection controls the source display even when its measured
     * voltage differs from the advertised voltage before the handoff. */
    input.source = INPUT_SOURCE_USB_PD;
    input.voltage_mv = 14000u;
    input.limit_valid = true;
    input.limit_current_ma = 1500u;
    input.limit_power_w = 24u;
    program_screen_set_input(demo, &input);
    capture_activity(demo, &capture);
    assert(strstr(capture.lines[36], "14.00V"));
    assert(strstr(capture.lines[55], "1.50A"));
    assert(strstr(capture.lines[75], "24W"));
    assert(!capture_has(&capture, "Cutoff"));
    input = (InputSample){.voltage_valid = true};

    /* Check 5 V contract selection when the measured input is above 7.5 V. */
    input.voltage_mv = 15580u;
    program_screen_set_input(demo, &input);
    demo->input_cutoff_mv = 11200u;
    pd.contract_mv = 5000u;
    pd.contract_ma = 3000u;
    pd.available_power_w = 12u;
    program_screen_set_pd_telemetry(demo, &pd);
    capture_activity(demo, &capture);
    assert(strstr(capture.lines[36], "15.58V"));
    assert(strstr(capture.lines[55], "3.00A"));
    assert(strstr(capture.lines[75], "12W"));
    assert(!capture_has(&capture, "Cutoff"));

    pd.state = PD_TELEMETRY_NO_CONTRACT;
    program_screen_set_pd_telemetry(demo, &pd);
    capture_activity(demo, &capture);
    assert(strstr(capture.lines[76], "11.20V"));
    demo->input_cutoff_mv = 12700u;
    capture_activity(demo, &capture);
    assert(strstr(capture.lines[76], "12.70V"));

    pd.state = PD_TELEMETRY_CONTRACT;
    program_screen_set_pd_telemetry(demo, &pd);

    input.voltage_mv = 7500u;
    program_screen_set_input(demo, &input);
    capture_activity(demo, &capture);
    assert(strstr(capture.lines[55], "3.00A"));
    assert(strstr(capture.lines[75], "12W"));
    assert(!capture_has(&capture, "Cutoff"));

    input.voltage_mv = 7499u;
    program_screen_set_input(demo, &input);
    capture_activity(demo, &capture);
    assert(!capture_has(&capture, "3.00A"));
    assert(!capture_has(&capture, "12W"));

    input.voltage_mv = 9000u;
    program_screen_set_input(demo, &input);
    capture_activity(demo, &capture);
    assert(strstr(capture.lines[36], "9.00V"));
    pd.state = PD_TELEMETRY_NO_CONTRACT;
    program_screen_set_pd_telemetry(demo, &pd);
    capture_activity(demo, &capture);
    assert(!capture_has(&capture, "3.00A"));
    assert(!capture_has(&capture, "NO PD"));
    assert(demo->pd.contract_mv == 0u);
    input.voltage_mv = 20000u;
    program_screen_set_input(demo, &input);
    program_screen_select_dc_power(demo, true, 12000u, 5000u);
    capture_activity(demo, &capture);
    assert(capture_in_area(&capture, "DC POWER", 0u, MENU_STATUS_BAR_HEIGHT));
    assert(capture_has(&capture, "Set 12.0V"));
    assert(capture_has(&capture, "Limit 5.0A"));
    assert(capture_has(&capture, "14.80V"));
    assert(capture_has(&capture, "--.--A"));
    assert(capture_in_area(&capture, "OUTPUT OFF", 0u, MENU_STATUS_BAR_HEIGHT));
    assert(!capture_has(&capture, "LiPo") && !capture_has(&capture, "mAh") &&
           !capture_has(&capture, "Cells") && !capture_has(&capture, "%"));
    check_render(demo);
    program_screen_select_dc_power(demo, false, 12000u, 5000u);
}

static void check_six_cell_layout(void)
{
    ProgramScreen demo;
    program_screen_init(&demo);
    demo.cells = 6u;
    demo.page = PROGRAM_SCREEN_CELLS;
    BatterySample sample = {
        .pack_valid = true,
        .pack_mv = 22500u,
        .cell_valid_mask = 0x07u,
        .cell_mv = {3750u, 3750u, 3750u}
    };
    program_screen_set_battery(&demo, &sample);
    TextCapture capture;
    capture_activity(&demo, &capture);
    assert(capture_in_area(&capture, "dV 0mV", 0u, MENU_STATUS_BAR_HEIGHT));
    const char *c1 = strstr(capture.lines[22], "C1");
    const char *c2 = strstr(capture.lines[22], "C2");
    const char *c3 = strstr(capture.lines[51], "C3");
    const char *c4 = strstr(capture.lines[51], "C4");
    const char *c5 = strstr(capture.lines[80], "C5");
    const char *c6 = strstr(capture.lines[80], "C6");
    assert(c1 && c2 && c1 < c2);
    assert(c3 && c4 && c3 < c4);
    assert(c5 && c6 && c5 < c6);
    assert(strstr(capture.lines[21], "3.750V"));
    assert(strstr(capture.lines[50], "--"));
    const char *empty = strstr(capture.lines[79], "--");
    assert(empty && strstr(empty + 2, "--"));
    check_render(&demo);
    program_screen_key(&demo, KEY_MINUS);
    assert(demo.page == PROGRAM_SCREEN_CELLS);
    program_screen_key(&demo, KEY_PLUS);
    assert(demo.page == PROGRAM_SCREEN_ACTIVITY);
}

static void check_activity_charge_voltage(void)
{
    ProgramScreen demo;
    program_screen_init(&demo);
    demo.chemistry = BATTERY_CHEM_LIION;
    demo.mode = PROGRAM_MODE_CHARGE;
    demo.cells = 1u;
    demo.target_mv = 4250;
    program_screen_set_program_status(&demo, PROGRAM_STATUS_CHARGING);
    BatterySample battery = {
        .pack_valid = true, .pack_mv = 4434u,
        .cell_valid_mask = 1u, .cell_mv = {4132u}
    };
    program_screen_set_battery(&demo, &battery);

    TextCapture capture;
    capture_activity(&demo, &capture);
    assert(strstr(capture.lines[36], "4.13V"));
    assert(demo.battery.pack_mv == 4434u);

    char voltage[12];
    battery.cell_mv[0] = 4260u;
    program_screen_set_battery(&demo, &battery);
    assert(program_screen_format_activity_voltage(&demo, voltage, sizeof(voltage)));
    assert(strcmp(voltage, "4.250V") == 0);

    battery.cell_valid_mask = 0u;
    program_screen_set_battery(&demo, &battery);
    capture_activity(&demo, &capture);
    assert(strstr(capture.lines[36], "4.26V"));
    program_screen_set_program_status(&demo, PROGRAM_STATUS_IDLE);
    capture_activity(&demo, &capture);
    assert(strstr(capture.lines[36], "4.43V"));

    demo.cells = 2u;
    program_screen_set_program_status(&demo, PROGRAM_STATUS_CHARGING);
    battery.pack_mv = 8600u;
    battery.cell_valid_mask = 3u;
    battery.cell_mv[1] = 4110u;
    program_screen_set_battery(&demo, &battery);
    capture_activity(&demo, &capture);
    assert(strstr(capture.lines[36], "8.36V"));

    battery.cell_valid_mask = 1u;
    program_screen_set_battery(&demo, &battery);
    capture_activity(&demo, &capture);
    assert(strstr(capture.lines[36], "8.52V"));
}

static void check_discharge_controller_status(void)
{
    ProgramScreen demo;
    program_screen_init(&demo);
    demo.mode = PROGRAM_MODE_DISCHARGE;
    program_screen_set_program_status(&demo, PROGRAM_STATUS_DISCHARGING);
    assert(demo.running && demo.page == PROGRAM_SCREEN_ACTIVITY);
    ProgramScreenProfiles profiles;
    program_screen_get_profiles(&demo, &profiles);
    assert(!program_screen_apply_profiles(&demo, &profiles));
    TextCapture capture;
    capture_activity(&demo, &capture);
    assert(capture_in_area(&capture, "DISCHARGING", 0u, MENU_STATUS_BAR_HEIGHT));
    assert(capture_has(&capture, "STOP"));
    assert(!capture_has(&capture, "DEMO"));
    program_screen_select_dc_power(&demo, true, 12000u, 2000u);
    assert(!demo.dc_power_selected && demo.running);
    program_screen_key(&demo, KEY_MINUS);
    assert(demo.page == PROGRAM_SCREEN_CELLS && demo.running);
    program_screen_key(&demo, KEY_PLUS);
    assert(demo.page == PROGRAM_SCREEN_ACTIVITY && demo.running);
    program_screen_key(&demo, KEY_ENTER);
    assert(program_screen_take_action_request(&demo) == PROGRAM_ACTION_STOP);
    assert(demo.running);
    program_screen_report_fault(&demo, PROGRAM_STATUS_FAULT, CHARGER_FAULT_CONNECTION_BREAK);
    assert(!demo.running);
    capture_activity(&demo, &capture);
    assert(strstr(capture.lines[47], "Battery"));
    assert(strstr(capture.lines[64], "Disconnected"));
    assert(capture_has(&capture, "ENTER  OK"));
    program_screen_key(&demo, KEY_MINUS);
    program_screen_set_program_status(&demo, PROGRAM_STATUS_IDLE);
    program_screen_report_fault(&demo, PROGRAM_STATUS_FAULT, CHARGER_FAULT_OVERLOAD);
    assert(demo.fault_pending && demo.fault_code == CHARGER_FAULT_CONNECTION_BREAK);
    assert(demo.page == PROGRAM_SCREEN_ACTIVITY);
    program_screen_key(&demo, KEY_ENTER);
    assert(!demo.fault_pending);
    assert(program_screen_take_action_request(&demo) == PROGRAM_ACTION_NONE);
    capture_activity(&demo, &capture);
    assert(!capture_has(&capture, "ENTER  OK"));
    program_screen_key(&demo, KEY_ENTER);
    assert(program_screen_take_action_request(&demo) == PROGRAM_ACTION_START);
    demo.page = PROGRAM_SCREEN_SETUP;
    demo.focus = PROGRAM_FIELD_CURRENT;
    capture_activity(&demo, &capture);
    assert(!capture_has(&capture, "START"));
    assert(!capture_has(&capture, "FAULT"));
}


static void check_current_locked_while_running(void)
{
    const ProgramStatus states[] = {
        PROGRAM_STATUS_CHARGING, PROGRAM_STATUS_DISCHARGING
    };
    for (unsigned i = 0u; i < sizeof(states) / sizeof(states[0]); ++i) {
        ProgramScreen demo;
        program_screen_init(&demo);
        program_screen_set_program_status(&demo, states[i]);
        demo.page = PROGRAM_SCREEN_SETUP;
        demo.focus = PROGRAM_FIELD_CURRENT;
        uint16_t current_before = demo.current_ma;
        program_screen_key(&demo, KEY_ENTER);
        assert(!demo.editing && demo.current_ma == current_before);
        ProfileChange change;
        assert(!program_screen_take_profile_change(&demo, &change));
    }
}

static void check_dc_power_fields(void)
{
    ProgramScreen screen;
    program_screen_init(&screen);
    screen.focus = PROGRAM_FIELD_CHEMISTRY;
    program_screen_key(&screen, KEY_ENTER);
    TextCapture capture;
    capture_activity(&screen, &capture);
    assert(!capture_has(&capture, "DC Power"));
    assert(!capture_in_area(&capture, "/", 0u, 20u));
    assert(capture.scroll_y == 22u && capture.scroll_height > 0u);
    for (unsigned i = 0u; i < BATTERY_CHEM_COUNT; ++i)
        program_screen_key(&screen, KEY_MINUS);
    assert(screen.draft == BATTERY_CHEM_COUNT && !screen.dc_power_selected);
    capture_activity(&screen, &capture);
    assert(capture_has(&capture, "DC Power"));
    assert(!capture_in_area(&capture, "/", 0u, 20u));
    assert(capture.scroll_y > 22u && capture.scroll_y + capture.scroll_height == 123u);
    program_screen_key(&screen, KEY_ENTER);
    assert(screen.dc_power_selected && screen.page == PROGRAM_SCREEN_SETUP &&
           screen.chemistry == BATTERY_CHEM_LIPO);
    ProfileChange change;
    assert(!program_screen_take_profile_change(&screen, &change));
    capture_activity(&screen, &capture);
    assert(capture_has(&capture, "DC Power") && capture_has(&capture, "Voltage"));
    assert(capture_has(&capture, "Current") && !capture_has(&capture, "Target"));
    assert(!capture_has(&capture, "Cells") && !capture_has(&capture, "Mode"));
    check_render(&screen);

    assert(screen.focus == PROGRAM_EXTRA_FIELD_DC_VOLTAGE);
    program_screen_key(&screen, KEY_ENTER);
    assert(screen.editing && screen.digit_part == 0u);
    program_screen_key(&screen, KEY_MINUS);
    assert(screen.draft == 5000);
    program_screen_key(&screen, KEY_PLUS);
    program_screen_key(&screen, KEY_ENTER);
    program_screen_key(&screen, KEY_PLUS);
    assert(screen.draft == 6100 && screen.dc_voltage_mv == 5000u);
    program_screen_long_enter(&screen);
    assert(!screen.editing && screen.dc_voltage_mv == 5000u);
    assert(!program_screen_take_profile_change(&screen, &change));

    program_screen_key(&screen, KEY_MINUS);
    assert(screen.focus == PROGRAM_EXTRA_FIELD_DC_CURRENT);
    program_screen_key(&screen, KEY_ENTER);
    assert(screen.editing && screen.draft == 1000);
    program_screen_key(&screen, KEY_ENTER);
    program_screen_key(&screen, KEY_PLUS);
    program_screen_key(&screen, KEY_ENTER);
    assert(!screen.editing && screen.dc_current_ma == 1100u);
    assert(program_screen_take_profile_change(&screen, &change));
    assert(change.field == PROFILE_DC_CURRENT && change.value == 1100);
    program_screen_key(&screen, KEY_MINUS);
    assert(screen.page == PROGRAM_SCREEN_ACTIVITY);
    program_screen_key(&screen, KEY_ENTER);
    assert(program_screen_take_action_request(&screen) == PROGRAM_ACTION_START);
    assert(!screen.running);
    capture_activity(&screen, &capture);
    assert(capture_has(&capture, "OUTPUT OFF") && capture_has(&capture, "START"));
    program_screen_set_program_status(&screen, PROGRAM_STATUS_STARTING);
    program_screen_set_program_status(&screen, PROGRAM_STATUS_DC_ON);
    assert(screen.running);
    capture_activity(&screen, &capture);
    assert(capture_has(&capture, "OUTPUT ON") && capture_has(&capture, "STOP"));
    program_screen_key(&screen, KEY_ENTER);
    assert(program_screen_take_action_request(&screen) == PROGRAM_ACTION_STOP);
    program_screen_set_program_status(&screen, PROGRAM_STATUS_STOPPED);

    program_screen_key(&screen, KEY_PLUS);
    program_screen_key(&screen, KEY_PLUS);
    program_screen_key(&screen, KEY_PLUS);
    assert(screen.focus == PROGRAM_FIELD_CHEMISTRY);
    program_screen_key(&screen, KEY_ENTER);
    for (unsigned i = 0u; i < BATTERY_CHEM_COUNT; ++i)
        program_screen_key(&screen, KEY_PLUS);
    program_screen_key(&screen, KEY_ENTER);
    assert(!screen.dc_power_selected && screen.chemistry == BATTERY_CHEM_LIPO);
    assert(screen.mode == PROGRAM_MODE_BALANCE);
    program_screen_key(&screen, KEY_MINUS);
    assert(screen.focus == PROGRAM_FIELD_CELLS);
    program_screen_key(&screen, KEY_ENTER);
    capture_activity(&screen, &capture);
    assert(capture_in_area(&capture, "Cells", 0u, 20u));
    assert(!capture_in_area(&capture, "/", 0u, 20u));
    assert(capture.scroll_height > 0u && capture.scroll_y == 20u);
}

static void check_nickel_cycle_fields(void)
{
    static const ProgramMode modes[] = {
        PROGRAM_MODE_CYCLE_CD, PROGRAM_MODE_CYCLE_DC, PROGRAM_MODE_REPEAK
    };
    ProgramScreen screen;
    program_screen_init(&screen);
    ProgramScreenProfiles profiles;
    program_screen_get_profiles(&screen, &profiles);
    for (unsigned chemistry = BATTERY_CHEM_NIMH; chemistry <= BATTERY_CHEM_NICD; ++chemistry) {
        profiles.selected_chemistry = (uint8_t)chemistry;
        for (unsigned i = 0u; i < sizeof(modes) / sizeof(*modes); ++i) {
            profiles.chemistry[chemistry].mode = modes[i];
            assert(program_screen_apply_profiles(&screen, &profiles));
            screen.page = PROGRAM_SCREEN_ACTIVITY;
            program_screen_key(&screen, KEY_PLUS);
            assert(screen.focus == PROGRAM_EXTRA_FIELD_CYCLE_REST);

            TextCapture capture;
            capture_activity(&screen, &capture);
            assert(capture_has(&capture, "Cycle rest") && capture_has(&capture, "10min"));
            assert(capture_has(&capture, "Cycle count") == (modes[i] != PROGRAM_MODE_REPEAK));
            if (modes[i] == PROGRAM_MODE_REPEAK) assert(!capture.scroll_height);
            else {
                assert(capture.scroll_height > 0u);
                assert(capture.scroll_y > MENU_LIST_TOP_INSET);
                assert(capture.scroll_y + capture.scroll_height == 109u);
                screen.focus = PROGRAM_FIELD_CHEMISTRY;
                capture_activity(&screen, &capture);
                assert(capture.scroll_height > 0u && capture.scroll_y == MENU_LIST_TOP_INSET);
            }
            check_render(&screen);
        }
        profiles.chemistry[chemistry].mode = PROGRAM_MODE_CHARGE;
        assert(program_screen_apply_profiles(&screen, &profiles));
        assert(screen.focus == PROGRAM_FIELD_CURRENT);
        TextCapture capture;
        capture_activity(&screen, &capture);
        assert(!capture_has(&capture, "Cycle count") && !capture_has(&capture, "Cycle rest"));
    }
}

static void check_lithium_storage_currents(BatteryChemistry chemistry)
{
    ProgramScreen demo;
    program_screen_init(&demo);
    ProgramScreenProfiles profiles;
    program_screen_get_profiles(&demo, &profiles);
    profiles.selected_chemistry = chemistry;
    ProgramScreenProfile *profile = &profiles.chemistry[chemistry];
    profile->mode = PROGRAM_MODE_STORAGE;
    profile->charge_current_ma = 1500u;
    profile->discharge_current_ma = 800u;
    assert(program_screen_apply_profiles(&demo, &profiles));

    demo.focus = PROGRAM_FIELD_TARGET;
    program_screen_key(&demo, KEY_MINUS);
    assert(demo.focus == PROGRAM_FIELD_CURRENT);
    TextCapture capture;
    capture_activity(&demo, &capture);
    assert(capture_in_area(&capture, "Battery", 2u, 18u));
    assert(capture_in_area(&capture, "Charge", 74u, 90u) &&
           capture_in_area(&capture, "1.5A", 74u, 90u));
    assert(capture_in_area(&capture, "Discharge", 92u, 108u) &&
           capture_in_area(&capture, "0.8A", 92u, 108u));
    check_render(&demo);

    program_screen_key(&demo, KEY_ENTER);
    capture_activity(&demo, &capture);
    assert(capture_has(&capture, "0.1A") && capture_has(&capture, "10.0A"));
    program_screen_key(&demo, KEY_ENTER);
    program_screen_key(&demo, KEY_PLUS);
    assert(demo.current_ma == 1500u);
    program_screen_key(&demo, KEY_ENTER);
    ProfileChange change;
    assert(program_screen_take_profile_change(&demo, &change));
    assert(change.field == PROFILE_CHARGE_CURRENT && change.value == 1600);

    program_screen_key(&demo, KEY_MINUS);
    assert(demo.focus == PROGRAM_EXTRA_FIELD_DISCHARGE_CURRENT);
    program_screen_key(&demo, KEY_ENTER);
    capture_activity(&demo, &capture);
    assert(capture_has(&capture, "0.1A") && capture_has(&capture, "2.0A"));
    program_screen_key(&demo, KEY_ENTER);
    program_screen_key(&demo, KEY_MINUS);
    assert(demo.currents[chemistry][1] == 800u);
    program_screen_key(&demo, KEY_ENTER);
    assert(program_screen_take_profile_change(&demo, &change));
    assert(change.field == PROFILE_DISCHARGE_CURRENT && change.value == 700);
    assert(demo.current_ma == 1600u);
    program_screen_get_profiles(&demo, &profiles);
    assert(profile->charge_current_ma == 1600u && profile->discharge_current_ma == 700u);

    program_screen_key(&demo, KEY_MINUS);
    assert(demo.page == PROGRAM_SCREEN_ACTIVITY);
    program_screen_key(&demo, KEY_PLUS);
    assert(demo.focus == PROGRAM_EXTRA_FIELD_DISCHARGE_CURRENT);
    profile->mode = PROGRAM_MODE_DISCHARGE;
    assert(program_screen_apply_profiles(&demo, &profiles));
    assert(demo.focus == PROGRAM_FIELD_CURRENT && demo.current_ma == 700u);
}

static void check_liion_live_discharge_current(void)
{
    ProgramScreen demo;
    program_screen_init(&demo);
    ProgramScreenProfiles profiles;
    program_screen_get_profiles(&demo, &profiles);
    profiles.selected_chemistry = BATTERY_CHEM_LIION;
    profiles.chemistry[BATTERY_CHEM_LIION].cells = 1u;
    profiles.chemistry[BATTERY_CHEM_LIION].mode = PROGRAM_MODE_DISCHARGE;
    profiles.chemistry[BATTERY_CHEM_LIION].discharge_current_ma = 500u;
    assert(program_screen_apply_profiles(&demo, &profiles));
    assert(demo.current_ma == 500u);

    demo.focus = PROGRAM_FIELD_CURRENT;
    program_screen_key(&demo, KEY_ENTER);
    assert(demo.editing && demo.digit_part == 0u);
    TextCapture editor;
    capture_activity(&demo, &editor);
    assert(capture_in_area(&editor, "0", 45u, 64u) &&
           capture_in_area(&editor, ".5", 45u, 64u));
    program_screen_key(&demo, KEY_PLUS);
    assert(demo.draft == 1000);
    program_screen_key(&demo, KEY_PLUS);
    assert(demo.draft == 2000);
    program_screen_key(&demo, KEY_MINUS);
    assert(demo.draft == 1000);
    program_screen_key(&demo, KEY_ENTER);
    assert(demo.editing && demo.digit_part == 1u);
    program_screen_key(&demo, KEY_ENTER);
    assert(!demo.editing && demo.current_ma == 1000u);
    ProfileChange change;
    assert(program_screen_take_profile_change(&demo, &change));
    assert(change.field == PROFILE_DISCHARGE_CURRENT &&
           change.value == 1000);

    program_screen_set_program_status(&demo, PROGRAM_STATUS_DISCHARGING);
    assert(demo.running && demo.page == PROGRAM_SCREEN_ACTIVITY);
    RunCurrent current = {.target_ma = 1000u, .min_ma = 100u, .max_ma = 2000u};
    program_screen_set_run_current(&demo, &current);
    TextCapture activity;
    capture_activity(&demo, &activity);
    assert(capture_in_area(&activity, "DISCHARGING", 0u, MENU_STATUS_BAR_HEIGHT));
    assert(capture_in_area(&activity, "LiIon 1S", 18u, 33u));
    assert(!capture_has(&activity, "Set "));
    program_screen_key(&demo, KEY_PLUS);
    assert(demo.page == PROGRAM_SCREEN_SETUP && demo.focus == PROGRAM_FIELD_CURRENT);
    program_screen_set_program_status(&demo, PROGRAM_STATUS_DISCHARGING);
    program_screen_key(&demo, KEY_ENTER);
    assert(demo.editing);
    program_screen_key(&demo, KEY_MINUS);
    assert(demo.draft == 100);
    program_screen_key(&demo, KEY_ENTER);
    assert(demo.editing && demo.digit_part == 1u);
    for (unsigned step = 0; step < 8u; ++step) program_screen_key(&demo, KEY_PLUS);
    program_screen_key(&demo, KEY_ENTER);
    assert(!demo.editing && demo.current_ma == 1000u);
    assert(!program_screen_take_profile_change(&demo, &change));

    CurrentSetpointRequest request;
    assert(program_screen_take_current_request(&demo, &request));
    assert(request.id != 0u && request.current_ma == 900u);
    assert(!program_screen_take_current_request(&demo, &request));
    assert(!program_screen_ack_current_request(&demo, request.id + 1u, true, 900u));
    assert(demo.live_current_pending);
    current.target_ma = 900u;
    program_screen_set_run_current(&demo, &current);
    assert(demo.current_ma == 1000u && !demo.live_current_pending);
    assert(demo.run_current.target_ma == 900u);
    program_screen_get_profiles(&demo, &profiles);
    assert(profiles.chemistry[BATTERY_CHEM_LIION].discharge_current_ma == 1000u);

    program_screen_key(&demo, KEY_ENTER);
    assert(demo.editing && demo.draft == 900);
    program_screen_key(&demo, KEY_ENTER);
    program_screen_key(&demo, KEY_MINUS);
    program_screen_key(&demo, KEY_ENTER);
    assert(program_screen_take_current_request(&demo, &request));
    assert(request.current_ma == 800u);
    assert(!program_screen_ack_current_request(&demo, request.id, false, 0u));

    program_screen_key(&demo, KEY_MINUS);
    assert(demo.page == PROGRAM_SCREEN_ACTIVITY && demo.running);
    program_screen_key(&demo, KEY_ENTER);
    assert(program_screen_take_action_request(&demo) == PROGRAM_ACTION_STOP);

    program_screen_set_program_status(&demo, PROGRAM_STATUS_IDLE);
    assert(!demo.running);
    program_screen_get_profiles(&demo, &profiles);
    profiles.chemistry[BATTERY_CHEM_LIION].discharge_current_ma = 2000u;
    assert(program_screen_apply_profiles(&demo, &profiles));
    assert(demo.current_ma == 2000u);
}

static void check_active_ir_visible(void)
{
    ProgramScreen demo;
    program_screen_init(&demo);
    ProgramScreenProfiles profiles;
    program_screen_get_profiles(&demo, &profiles);
    profiles.selected_chemistry = BATTERY_CHEM_LIION;
    profiles.chemistry[BATTERY_CHEM_LIION].cells = 1u;
    profiles.chemistry[BATTERY_CHEM_LIION].mode = PROGRAM_MODE_DISCHARGE;
    assert(program_screen_apply_profiles(&demo, &profiles));
    program_screen_set_program_status(&demo, PROGRAM_STATUS_DISCHARGING);
    demo.battery.pack_valid = true;
    demo.battery.pack_mv = 4000u;
    demo.battery.cell_valid_mask = 1u;
    demo.battery.cell_mv[0] = 4000u;
    assert(program_screen_set_active_ir_result(&demo, 37u));
    assert(demo.ir_outcome == RESISTANCE_RESULT_DONE &&
           demo.ir_cell_valid_mask == 1u && demo.ir_cell_mohm[0] == 37u);
    demo.page = PROGRAM_SCREEN_CELLS;
    TextCapture capture;
    capture_activity(&demo, &capture);
    assert(strstr(capture.lines[36], "37 m\x7f"));
    program_screen_set_program_status(&demo, PROGRAM_STATUS_STOPPED);
    assert(demo.ir_cell_mohm[0] == 37u);
    program_screen_clear_ir_result(&demo);
    assert(demo.ir_cell_valid_mask == 0u);

    demo.mode = PROGRAM_MODE_CHARGE;
    demo.cells = 4u;
    const BatterySample pack = {.pack_valid = true, .pack_mv = 16025u};
    program_screen_set_battery(&demo, &pack);
    program_screen_set_program_status(&demo, PROGRAM_STATUS_CHARGING);
    program_screen_set_active_ir_pack(&demo, 93u, pack.pack_mv);
    assert(demo.ir_pack_mohm == 93u && demo.ir_cell_valid_mask == 0u);
    demo.page = PROGRAM_SCREEN_CELLS;
    capture_activity(&demo, &capture);
    assert(capture_has(&capture, "16.025V"));
    assert(capture_has(&capture, "93 m\x7f"));
    assert(!capture_has(&capture, "C1"));
    program_screen_set_program_status(&demo, PROGRAM_STATUS_STOPPED);
    IrOutput measured = {
        .phase = IR_DONE, .result_valid = true, .pack_mohm = 93u,
        .pack_reference_mv = pack.pack_mv
    };
    program_screen_set_ir_result(&demo, &measured);
    assert(demo.ir_pack_mohm == 93u && demo.ir_cell_valid_mask == 0u);
    program_screen_set_battery(&demo, 0);
    assert(demo.ir_pack_mohm == 0u);
}

static void check_cells_header_alternates(void)
{
    ProgramScreen demo;
    program_screen_init(&demo);
    demo.page = PROGRAM_SCREEN_CELLS;
    BatterySample sample = {
        .pack_valid = true, .pack_mv = 16015u, .cell_valid_mask = 0x0fu,
        .cell_mv = {4000u, 3995u, 4015u, 4005u}
    };
    program_screen_set_battery(&demo, &sample);
    const uint32_t started_at = UINT32_MAX - 1400u;
    program_screen_update_cells_header(&demo, started_at - 3000u);
    TextCapture capture;
    capture_activity(&demo, &capture);
    assert(capture_in_area(&capture, "dV 20mV", 0u, MENU_STATUS_BAR_HEIGHT));

    const IrOutput result = {
        .phase = IR_DONE, .result_valid = true, .cell_valid_mask = 0x0fu,
        .cell_mohm = {20u, 33u, 19u, 21u}
    };
    program_screen_set_ir_result(&demo, &result);
    assert(program_screen_sum_cell_ir(&demo) == 93u);
    static const struct { uint32_t elapsed_ms; const char *label; } steps[] = {
        {0u, "dV 20mV"}, {1999u, "dV 20mV"}, {2000u, "\x80" "93m\x7f"},
        {3999u, "\x80" "93m\x7f"}, {4000u, "dV 20mV"}, {6000u, "\x80" "93m\x7f"}
    };
    for (unsigned i = 0u; i < sizeof(steps) / sizeof(*steps); ++i) {
        program_screen_update_cells_header(&demo, started_at + steps[i].elapsed_ms);
        capture_activity(&demo, &capture);
        assert(capture_in_area(&capture, steps[i].label, 0u, MENU_STATUS_BAR_HEIGHT));
        assert(strstr(capture.lines[36], "20 m\x7f"));
    }

    program_screen_key(&demo, KEY_PLUS);
    program_screen_update_cells_header(&demo, started_at + 6100u);
    program_screen_key(&demo, KEY_MINUS);
    program_screen_update_cells_header(&demo, started_at + 6200u);
    capture_activity(&demo, &capture);
    assert(capture_in_area(&capture, "dV 20mV", 0u, MENU_STATUS_BAR_HEIGHT));

    sample.cell_valid_mask = 0x07u;
    program_screen_set_battery(&demo, &sample);
    program_screen_update_cells_header(&demo, started_at + 8300u);
    capture_activity(&demo, &capture);
    assert(capture_in_area(&capture, "dV 20mV", 0u, MENU_STATUS_BAR_HEIGHT));
    assert(program_screen_sum_cell_ir(&demo) == 0u);

    sample.cell_valid_mask = 0x1fu;
    sample.cell_mv[4] = 4000u;
    program_screen_set_battery(&demo, &sample);
    program_screen_set_ir_result(&demo, &result);
    assert(program_screen_sum_cell_ir(&demo) == 93u);
    program_screen_update_cells_header(&demo, started_at + 9000u);
    program_screen_update_cells_header(&demo, started_at + 11000u);
    capture_activity(&demo, &capture);
    assert(capture_in_area(&capture, "dV 20mV", 0u, MENU_STATUS_BAR_HEIGHT));

    sample.cell_valid_mask = 0x0fu;
    program_screen_set_battery(&demo, &sample);
    demo.ir_measuring = true;
    program_screen_set_ir_result(&demo, &result);
    demo.ir_measuring = false;
    const uint32_t measured_at = started_at + 12000u;
    program_screen_update_cells_header(&demo, measured_at);
    capture_activity(&demo, &capture);
    assert(capture_in_area(&capture, "\x80" "93m\x7f", 0u, MENU_STATUS_BAR_HEIGHT));
    assert(strstr(capture.lines[36], "20 m\x7f"));
    program_screen_update_cells_header(&demo, measured_at + 2000u);
    capture_activity(&demo, &capture);
    assert(capture_in_area(&capture, "dV 20mV", 0u, MENU_STATUS_BAR_HEIGHT));
}

static void check_balance_meter_only(void)
{
    ProgramScreen demo;
    ProgramScreenProfiles profiles;
    program_screen_init(&demo);
    program_screen_get_profiles(&demo, &profiles);
    profiles.selected_chemistry = BATTERY_CHEM_NIMH;
    assert(program_screen_apply_profiles(&demo, &profiles));
    program_screen_key(&demo, KEY_ENTER);
    assert(demo.editing);

    BatterySample battery = {
        .cell_valid_mask = 0x0Fu,
        .cell_mv = { 3801u, 3802u, 3803u, 3804u }
    };
    program_screen_set_battery(&demo, &battery);
    assert(!program_screen_update_balance_meter(&demo, true));
    assert(demo.page == PROGRAM_SCREEN_SETUP);
    assert(program_screen_update_balance_meter(&demo, false));
    assert(demo.balance_meter_only && demo.page == PROGRAM_SCREEN_CELLS && !demo.editing);
    assert(demo.chemistry == BATTERY_CHEM_NIMH);

    TextCapture capture;
    capture_activity(&demo, &capture);
    assert(capture_has(&capture, "READY"));
    assert(capture_has(&capture, "dV 3mV"));
    assert(capture_has(&capture, "3.804V"));
    assert(!capture_has(&capture, "mOhm"));
    check_render(&demo);

    battery.cell_valid_mask = 0x3Fu;
    battery.cell_mv[4] = 3805u;
    battery.cell_mv[5] = 3806u;
    program_screen_set_battery(&demo, &battery);
    capture_activity(&demo, &capture);
    assert(capture_has(&capture, "C6"));
    assert(capture_has(&capture, "3.806V"));
    check_render(&demo);

    program_screen_key(&demo, KEY_PLUS);
    program_screen_key(&demo, KEY_MINUS);
    program_screen_key(&demo, KEY_ENTER);
    assert(demo.page == PROGRAM_SCREEN_CELLS);
    assert(program_screen_take_action_request(&demo) == PROGRAM_ACTION_NONE);
    program_screen_set_battery(&demo, 0);
    assert(!program_screen_update_balance_meter(&demo, false));
    assert(demo.balance_meter_only);

    assert(program_screen_update_balance_meter(&demo, true));
    assert(!demo.balance_meter_only && demo.page == PROGRAM_SCREEN_CELLS);
    program_screen_key(&demo, KEY_PLUS);
    assert(demo.page == PROGRAM_SCREEN_ACTIVITY);
}

static unsigned strips;
static int count_stream(int x0, int y0, int x1, int y1,
                        const uint16_t *pixels)
{
    assert(x0 == 0 && x1 == 159 && y0 >= 0 && y1 == y0 + 7 && y1 < 128);
    assert(pixels != 0);
    ++strips;
    return 0;
}

static unsigned action_ink_top, action_ink_bottom;
static int capture_action_ink(int x0, int y0, int x1, int y1,
                              const uint16_t *pixels)
{
    assert(x0 == 0 && x1 == 159);
    for (int y = y0; y <= y1; ++y) {
        if (y < 94 || y >= 111) continue;
        const uint16_t *row = pixels + (y - y0) * (x1 - x0 + 1);
        for (int x = 5; x < 155; ++x) {
            if (row[x - x0] == row[4 - x0]) continue;
            if ((unsigned)y < action_ink_top) action_ink_top = (unsigned)y;
            if ((unsigned)y > action_ink_bottom) action_ink_bottom = (unsigned)y;
            break;
        }
    }
    return 0;
}

static void check_activity_action_centering(void)
{
    ProgramScreen screen;
    uint16_t strip[LCD_STRIP_PIXELS];
    program_screen_init(&screen);
    screen.page = PROGRAM_SCREEN_ACTIVITY;
    const ProgramStatus statuses[] = {PROGRAM_STATUS_IDLE, PROGRAM_STATUS_CHARGING};
    for (unsigned i = 0u; i < sizeof(statuses) / sizeof(statuses[0]); ++i) {
        program_screen_set_program_status(&screen, statuses[i]);
        action_ink_top = UI_SCREEN_HEIGHT;
        action_ink_bottom = 0u;
        assert(program_screen_draw(&screen, strip, LCD_STRIP_PIXELS, capture_action_ink));
        assert(action_ink_top >= 94u && action_ink_top <= action_ink_bottom);
        assert(action_ink_bottom < 111u);
        const int top_margin = (int)action_ink_top - 94;
        const int bottom_margin = 110 - (int)action_ink_bottom;
        assert(top_margin - bottom_margin >= -1 && top_margin - bottom_margin <= 1);
    }
}

static void check_render(const ProgramScreen *demo)
{
    uint16_t guarded[2u + LCD_STRIP_PIXELS];
    guarded[0] = 0x1234u;
    guarded[1u + LCD_STRIP_PIXELS] = 0x5678u;
    strips = 0u;
    assert(program_screen_draw(demo, &guarded[1], LCD_STRIP_PIXELS,
                          count_stream));
    assert(strips == 16u);
    assert(guarded[0] == 0x1234u);
    assert(guarded[1u + LCD_STRIP_PIXELS] == 0x5678u);
    strips = 0u;
    assert(program_screen_draw_strip(demo, 64u, &guarded[1],
                                LCD_STRIP_PIXELS, count_stream));
    assert(strips == 1u);
    assert(!program_screen_draw_strip(demo, 65u, &guarded[1],
                                 LCD_STRIP_PIXELS, count_stream));
    assert(guarded[0] == 0x1234u);
    assert(guarded[1u + LCD_STRIP_PIXELS] == 0x5678u);
}

static void check_activity_current_editor(void)
{
    ProgramScreen demo;
    program_screen_init(&demo);
    uint16_t saved = demo.current_ma;
    program_screen_set_program_status(&demo, PROGRAM_STATUS_CHARGING);
    RunCurrent current = {900u, 100u, 10000u, RUN_LIMIT_PD};
    program_screen_set_run_current(&demo, &current);
    program_screen_key(&demo, KEY_PLUS);
    assert(demo.page == PROGRAM_SCREEN_SETUP);
    TextCapture capture;
    capture_activity(&demo, &capture);
    assert(capture_has(&capture, "PD limit") && capture_has(&capture, "0.9A"));
    assert(!capture_has(&capture, "STOP"));

    program_screen_key(&demo, KEY_ENTER);
    program_screen_key(&demo, KEY_PLUS);
    program_screen_key(&demo, KEY_ENTER);
    program_screen_key(&demo, KEY_ENTER);
    CurrentSetpointRequest request;
    assert(program_screen_take_current_request(&demo, &request));
    assert(request.current_ma == 1000u && demo.run_current.target_ma == 900u);
    current.target_ma = 1000u;
    current.limit = RUN_LIMIT_CELL_VOLTAGE;
    program_screen_set_run_current(&demo, &current);
    capture_activity(&demo, &capture);
    assert(capture_has(&capture, "Cell CV") && capture_has(&capture, "1.0A"));
    assert(demo.current_ma == saved && !demo.live_current_pending);

    program_screen_key(&demo, KEY_MINUS);
    capture_activity(&demo, &capture);
    assert(demo.page == PROGRAM_SCREEN_ACTIVITY && capture_has(&capture, "STOP"));
    program_screen_key(&demo, KEY_MINUS);
    assert(demo.page == PROGRAM_SCREEN_CELLS && demo.running);
    program_screen_key(&demo, KEY_ENTER);
    assert(program_screen_take_action_request(&demo) == PROGRAM_ACTION_NONE);
    program_screen_key(&demo, KEY_PLUS);
    program_screen_key(&demo, KEY_ENTER);
    assert(program_screen_take_action_request(&demo) == PROGRAM_ACTION_STOP);
}

static void check_connection_prompt(void)
{
    ProgramScreen demo;
    program_screen_init(&demo);
    BatterySample sample = {0};
    assert(program_screen_check_connection(&demo, &sample, true, false) == CHARGER_FAULT_OUT_LOW);
    assert(demo.connection_issue == PROGRAM_CONNECTION_OUT_MISSING);
    sample.reversed_polarity = true;
    ChargerFault fault = program_screen_check_connection(&demo, &sample, true, true);
    assert(fault == CHARGER_FAULT_REVERSED_POLARITY &&
           demo.connection_issue == PROGRAM_CONNECTION_OK);
    TextCapture capture;
    program_screen_report_fault(&demo, PROGRAM_STATUS_REJECTED, fault);
    capture_activity(&demo, &capture);
    assert(capture_has(&capture, "Reversed Polarity") && demo.fault_pending);
    program_screen_key(&demo, KEY_ENTER);
    sample.reversed_polarity = false;
    sample.pack_valid = true;
    sample.pack_mv = 15020u;
    assert(program_screen_check_connection(&demo, &sample, true, true) == CHARGER_FAULT_BALANCE);
    assert(demo.connection_issue == PROGRAM_CONNECTION_BALANCER_MISSING);
    assert(program_screen_check_connection(&demo, &sample, true, false) == CHARGER_FAULT_NONE);

    sample.cell_valid_mask = 7u;
    for (unsigned i = 0u; i < 4u; ++i) sample.cell_mv[i] = 3750u;
    fault = program_screen_check_connection(&demo, &sample, true, false);
    assert(fault == CHARGER_FAULT_CELL && demo.connection_taps == 3u);
    program_screen_report_fault(&demo, PROGRAM_STATUS_REJECTED, fault);
    capture_activity(&demo, &capture);
    assert(capture_has(&capture, "4S selected") && capture_has(&capture, "3 taps read"));
    program_screen_key(&demo, KEY_MINUS);
    assert(demo.fault_pending);
    program_screen_key(&demo, KEY_ENTER);
    assert(!demo.fault_pending && demo.connection_issue == PROGRAM_CONNECTION_OK);

    sample.cell_valid_mask = 15u;
    assert(program_screen_check_connection(&demo, &sample, true, true) == CHARGER_FAULT_NONE);
    sample.pack_mv = 2300u;
    fault = program_screen_check_connection(&demo, &sample, true, true);
    assert(fault == CHARGER_FAULT_CONNECTION_BREAK);
    program_screen_report_fault(&demo, PROGRAM_STATUS_REJECTED, fault);
    capture_activity(&demo, &capture);
    assert(capture_has(&capture, "OUT 2.300V") && capture_has(&capture, "Taps 15.000V"));
}

int main(void)
{
    ProgramScreen navigation;
    program_screen_init(&navigation);
    navigation.page = PROGRAM_SCREEN_ACTIVITY;
    program_screen_key(&navigation, KEY_PLUS);
    assert(navigation.page == PROGRAM_SCREEN_SETUP &&
           navigation.focus == PROGRAM_FIELD_CURRENT);
    while (navigation.focus != PROGRAM_FIELD_CHEMISTRY) {
        program_screen_key(&navigation, KEY_PLUS);
        assert(program_screen_take_action_request(&navigation) == PROGRAM_ACTION_NONE);
    }
    program_screen_key(&navigation, KEY_PLUS);
    assert(program_screen_take_action_request(&navigation) == PROGRAM_ACTION_SETTINGS);
    assert(navigation.page == PROGRAM_SCREEN_SETUP &&
           navigation.focus == PROGRAM_FIELD_CHEMISTRY);
    program_screen_key(&navigation, KEY_ENTER);
    program_screen_key(&navigation, KEY_PLUS);
    assert(navigation.editing &&
           program_screen_take_action_request(&navigation) == PROGRAM_ACTION_NONE);

    check_connection_prompt();
    check_activity_current_editor();
    check_six_cell_layout();
    check_discharge_controller_status();
    check_current_locked_while_running();
    check_dc_power_fields();
    check_activity_action_centering();
    check_nickel_cycle_fields();
    for (BatteryChemistry chemistry = BATTERY_CHEM_LIPO; chemistry <= BATTERY_CHEM_LIHV; ++chemistry)
        check_lithium_storage_currents(chemistry);
    check_liion_live_discharge_current();
    check_active_ir_visible();
    check_cells_header_alternates();
    check_balance_meter_only();
    check_balance_cell_tiles();
    ProgramScreen d;
    program_screen_init(&d);
    assert(d.page == PROGRAM_SCREEN_SETUP && d.focus == PROGRAM_FIELD_CURRENT);
    assert(d.chemistry == BATTERY_CHEM_LIPO && d.cells == 4u);
    assert(d.target_mv == 4200 && d.current_ma == 4600u);
    check_render(&d);
    TextCapture debug_capture;
    capture_activity(&d, &debug_capture);
    assert(!strstr(debug_capture.lines[3], "DBG"));
    assert(strstr(debug_capture.lines[4], "LiPo"));
    assert(capture_in_area(&debug_capture, "Bal. Charge", 38u, 54u));
    d.mode = PROGRAM_MODE_CHARGE;
    capture_activity(&d, &debug_capture);
    assert(capture_in_area(&debug_capture, "Charge", 38u, 54u));
    d.mode = PROGRAM_MODE_BALANCE;
    program_screen_set_debug(&d, 5u, 1234u);
    capture_activity(&d, &debug_capture);
    assert(strstr(debug_capture.lines[1], "D1 M0 R12 S34"));
    check_render(&d);

    d.focus = PROGRAM_FIELD_TARGET;
    program_screen_key(&d, KEY_ENTER);
    assert(d.editing && d.digit_part == 1u);
    program_screen_key(&d, KEY_PLUS);
    assert(d.draft == 4210 && d.target_mv == 4200);
    check_render(&d);
    program_screen_key(&d, KEY_ENTER);
    assert(!d.editing && d.target_mv == 4210);

    d.focus = PROGRAM_FIELD_CURRENT;
    program_screen_key(&d, KEY_ENTER);
    assert(d.editing && d.digit_part == 0u);
    program_screen_key(&d, KEY_PLUS);
    assert(d.draft == 5000 && d.current_ma == 4600u);
    program_screen_key(&d, KEY_ENTER);
    assert(d.digit_part == 1u && d.editing);
    program_screen_key(&d, KEY_PLUS);
    assert(d.draft == 5100);
    check_render(&d);
    program_screen_key(&d, KEY_ENTER);
    assert(!d.editing && d.current_ma == 5100u);

    d.focus = PROGRAM_FIELD_CURRENT;
    program_screen_key(&d, KEY_MINUS);
    assert(d.page == PROGRAM_SCREEN_ACTIVITY && !d.running);
    check_render(&d);
    check_activity_telemetry(&d);
    check_activity_charge_voltage();
    TextCapture activity_capture;
    capture_activity(&d, &activity_capture);
    assert(capture_in_area(&activity_capture, "READY", 0u, MENU_STATUS_BAR_HEIGHT));
    assert(capture_in_area(&activity_capture, "IN", 18u, 33u));
    assert(capture_in_area(&activity_capture, "LiPo 4S", 18u, 33u));
    assert(capture_in_area(&activity_capture, "BAC", 18u, 33u));
    assert(strstr(activity_capture.lines[113], "ProgramCells"));
    assert(capture_has(&activity_capture, "START") && activity_capture.action_fill == 0x4eafu);
    assert(!capture_has(&activity_capture, "DEMO"));
    program_screen_key(&d, KEY_ENTER);
    assert(!d.running);
    assert(program_screen_take_action_request(&d) == PROGRAM_ACTION_START);
    assert(program_screen_take_action_request(&d) == PROGRAM_ACTION_NONE);
    program_screen_set_program_status(&d, PROGRAM_STATUS_STARTING);
    assert(!d.running);
    program_screen_set_program_status(&d, PROGRAM_STATUS_CHARGING);
    assert(d.running);
    capture_activity(&d, &activity_capture);
    assert(capture_in_area(&activity_capture, "CHARGING", 0u, MENU_STATUS_BAR_HEIGHT));
    assert(capture_in_area(&activity_capture, "00:00", 0u, MENU_STATUS_BAR_HEIGHT));
    assert(capture_has(&activity_capture, "STOP") && activity_capture.action_fill == 0xeb2cu);
    program_screen_set_program_status(&d, PROGRAM_STATUS_REST);
    assert(d.running);
    capture_activity(&d, &activity_capture);
    assert(capture_in_area(&activity_capture, "REST", 0u, MENU_STATUS_BAR_HEIGHT));
    program_screen_key(&d, KEY_ENTER);
    assert(program_screen_take_action_request(&d) == PROGRAM_ACTION_STOP);
    program_screen_set_program_status(&d, PROGRAM_STATUS_CHARGING);
    program_screen_set_moved_mah(&d, true, 123u);
    capture_activity(&d, &activity_capture);
    assert(strstr(activity_capture.lines[75], "123mAh"));
    program_screen_tick(&d);
    check_render(&d);
    program_screen_key(&d, KEY_ENTER);
    assert(d.running);
    assert(program_screen_take_action_request(&d) == PROGRAM_ACTION_STOP);
    program_screen_set_program_status(&d, PROGRAM_STATUS_STOPPING);
    assert(d.running);
    program_screen_set_program_status(&d, PROGRAM_STATUS_IDLE);
    assert(!d.running);
    program_screen_key(&d, KEY_ENTER);
    assert(program_screen_take_action_request(&d) == PROGRAM_ACTION_START);
    program_screen_set_program_status(&d, PROGRAM_STATUS_REJECTED);
    capture_activity(&d, &activity_capture);
    assert(capture_in_area(&activity_capture, "NOT READY", 0u, MENU_STATUS_BAR_HEIGHT));
    assert(capture_has(&activity_capture, "START BLOCKED"));
    assert(!d.running);
    program_screen_key(&d, KEY_ENTER);
    program_screen_key(&d, KEY_MINUS);
    assert(d.page == PROGRAM_SCREEN_CELLS);
    BatterySample cell_sample = {
        .cell_valid_mask = 0x0Fu,
        .cell_mv = {3307u, 3311u, 3300u, 3304u}
    };
    program_screen_set_battery(&d, &cell_sample);
    TextCapture cell_capture;
    capture_activity(&d, &cell_capture);
    assert(capture_in_area(&cell_capture, "dV 11mV", 0u, MENU_STATUS_BAR_HEIGHT));
    assert(strstr(cell_capture.lines[21], "3.307V"));
    cell_sample.cell_valid_mask = 0x1Fu;
    cell_sample.cell_mv[4] = 4800u;
    program_screen_set_battery(&d, &cell_sample);
    capture_activity(&d, &cell_capture);
    assert(capture_in_area(&cell_capture, "dV 1500mV", 0u, MENU_STATUS_BAR_HEIGHT));
    cell_sample.cell_valid_mask = 7u;
    program_screen_set_battery(&d, &cell_sample);
    capture_activity(&d, &cell_capture);
    assert(capture_in_area(&cell_capture, "dV 11mV", 0u, MENU_STATUS_BAR_HEIGHT));
    assert(strstr(cell_capture.lines[50], "--"));
    check_render(&d);
    program_screen_key(&d, KEY_PLUS);
    assert(d.page == PROGRAM_SCREEN_ACTIVITY);
    program_screen_key(&d, KEY_PLUS);
    assert(d.page == PROGRAM_SCREEN_SETUP && d.focus == PROGRAM_FIELD_CURRENT);

    d.focus = PROGRAM_FIELD_CHEMISTRY;
    program_screen_key(&d, KEY_ENTER);
    for (unsigned i = 0u; i < 4u; ++i)
        program_screen_key(&d, KEY_MINUS);
    assert(d.draft == BATTERY_CHEM_NIMH && d.chemistry == BATTERY_CHEM_LIPO);
    program_screen_key(&d, KEY_ENTER);
    assert(d.chemistry == BATTERY_CHEM_NIMH && d.target_mv == -6);
    d.focus = PROGRAM_FIELD_CELLS;
    program_screen_key(&d, KEY_ENTER);
    for (unsigned i = 0u; i < 11u; ++i)
        program_screen_key(&d, KEY_PLUS);
    assert(d.draft == 15 && d.cells == 4u);
    program_screen_key(&d, KEY_ENTER);
    assert(d.cells == 15u);
    d.page = PROGRAM_SCREEN_CELLS;
    BatterySample nickel_pack = {
        .pack_valid = true, .pack_mv = 18000u
    };
    program_screen_set_battery(&d, &nickel_pack);
    capture_activity(&d, &cell_capture);
    assert(capture_has(&cell_capture, "Pack"));
    assert(capture_has(&cell_capture, "18.000V"));
    assert(capture_has(&cell_capture, "No cell taps"));
    check_render(&d);
    program_screen_key(&d, KEY_MINUS);
    assert(d.page == PROGRAM_SCREEN_CELLS);
    program_screen_key(&d, KEY_PLUS);
    assert(d.page == PROGRAM_SCREEN_ACTIVITY);
    d.page = PROGRAM_SCREEN_SETUP;
    d.mode = PROGRAM_MODE_CYCLE_CD;
    d.focus = PROGRAM_EXTRA_FIELD_LIMITS;
    program_screen_key(&d, KEY_ENTER);
    assert(d.page == PROGRAM_SCREEN_LIMITS && d.focus == PROGRAM_FIELD_CURRENT);
    program_screen_key(&d, KEY_MINUS);
    assert(d.focus == PROGRAM_EXTRA_FIELD_DISCHARGE_CURRENT);
    program_screen_key(&d, KEY_MINUS);
    assert(d.focus == PROGRAM_EXTRA_FIELD_DISCHARGE_TARGET);
    program_screen_key(&d, KEY_ENTER);
    assert(d.editing && d.draft == 900);
    program_screen_key(&d, KEY_MINUS);
    assert(d.draft == 800);
    program_screen_key(&d, KEY_ENTER);
    assert(!d.editing && d.targets[BATTERY_CHEM_NIMH][2] == 800);
    program_screen_key(&d, KEY_MINUS);
    assert(d.focus == PROGRAM_EXTRA_FIELD_BACK);
    program_screen_key(&d, KEY_ENTER);
    assert(d.page == PROGRAM_SCREEN_SETUP && d.focus == PROGRAM_EXTRA_FIELD_LIMITS);
    check_render(&d);
    d.chemistry = BATTERY_CHEM_PB;
    d.mode = PROGRAM_MODE_PB_NORMAL;
    d.cells = 3u;
    d.target_mv = d.targets[BATTERY_CHEM_PB][0];
    d.focus = PROGRAM_FIELD_TARGET;
    assert(d.target_mv == 2400);
    program_screen_key(&d, KEY_ENTER);
    assert(d.editing && d.draft == 2400);
    program_screen_key(&d, KEY_PLUS);
    assert(d.draft == 2410);
    program_screen_key(&d, KEY_ENTER);
    assert(!d.editing && d.target_mv == 2410);
    check_render(&d);
    program_screen_select_dc_power(&d, true, 12000u, 5000u);
    d.page = PROGRAM_SCREEN_SETUP;
    d.focus = PROGRAM_EXTRA_FIELD_DC_CURRENT;
    program_screen_key(&d, KEY_MINUS);
    assert(d.page == PROGRAM_SCREEN_ACTIVITY && !d.running);
    program_screen_key(&d, KEY_ENTER);
    assert(!d.running);
    assert(program_screen_take_action_request(&d) == PROGRAM_ACTION_START);
    check_render(&d);

    program_screen_init(&d);
    d.focus = PROGRAM_FIELD_MODE;
    program_screen_key(&d, KEY_ENTER);
    program_screen_key(&d, KEY_MINUS);
    program_screen_key(&d, KEY_MINUS);
    program_screen_key(&d, KEY_ENTER);
    assert(d.mode == PROGRAM_MODE_BALANCE_ONLY && d.focus == PROGRAM_FIELD_MODE);
    capture_activity(&d, &cell_capture);
    assert(capture_in_area(&cell_capture, "Bal. Only", 38u, 54u));
    assert(capture_has(&cell_capture, "Auto"));
    const BatterySample detected_pack = {.cell_valid_mask = 0x07u,
                                         .cell_mv = {3700u, 3700u, 3700u}};
    program_screen_set_battery(&d, &detected_pack);
    capture_activity(&d, &cell_capture);
    assert(capture_has(&cell_capture, "3S (11.1V)"));
    assert(program_screen_cell_count(&d) == 3u && d.cells == 4u);
    program_screen_key(&d, KEY_PLUS);
    assert(d.focus == PROGRAM_FIELD_CHEMISTRY);
    program_screen_key(&d, KEY_MINUS);
    assert(d.focus == PROGRAM_FIELD_MODE);
    d.focus = PROGRAM_FIELD_CELLS;
    program_screen_key(&d, KEY_ENTER);
    assert(!d.editing && d.cells == 4u);
    d.focus = PROGRAM_FIELD_MODE;
    check_render(&d);
    program_screen_key(&d, KEY_MINUS);
    assert(d.page == PROGRAM_SCREEN_ACTIVITY);
    program_screen_key(&d, KEY_ENTER);
    assert(program_screen_take_action_request(&d) == PROGRAM_ACTION_START);
    program_screen_set_program_status(&d, PROGRAM_STATUS_BALANCING);
    assert(d.running);
    capture_activity(&d, &cell_capture);
    assert(capture_has(&cell_capture, "DISCHARGING"));
    assert(capture_has(&cell_capture, "BAO"));
    assert(!capture_has(&cell_capture, "mAh"));
    program_screen_key(&d, KEY_ENTER);
    assert(program_screen_take_action_request(&d) == PROGRAM_ACTION_STOP);
    check_render(&d);
    return 0;
}
