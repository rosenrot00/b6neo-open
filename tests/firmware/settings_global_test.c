#include "settings_page.h"
#include "menu_style.h"
#include "../../firmware/firmware_version.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static char rendered[2048];
static size_t rendered_len;
static unsigned list_rows, split_boxes;
static uint8_t list_y[6], split_x[6], split_y[6];
static uint16_t list_color[6], split_color[6];
static uint8_t scroll_y, scroll_height;

static void fill_rect(void *context, uint8_t x, uint8_t y,
                      uint8_t width, uint8_t height, uint16_t color)
{
    (void)context;
    assert((unsigned)x + width <= 160u && (unsigned)y + height <= 128u);
    if (x == 0u && width == 160u && height == 17u && list_rows < 6u) {
        list_y[list_rows] = y;
        list_color[list_rows++] = color;
    }
    if (width == 75u && height == 19u) {
        assert(split_boxes < 6u);
        split_x[split_boxes] = x;
        split_y[split_boxes] = y;
        split_color[split_boxes++] = color;
    }
    if (x == 158u && width == 2u && color == MENU_INK) {
        scroll_y = y;
        scroll_height = height;
    }
}

static void glyph(void *context, uint8_t x, uint8_t y, char character,
                  UiFont font, uint16_t color)
{
    (void)context; (void)x; (void)y; (void)font; (void)color;
    assert(rendered_len + 1u < sizeof(rendered));
    rendered[rendered_len++] = character;
    rendered[rendered_len] = '\0';
}

static bool contains_text(const SettingsState *state, const char *needle)
{
    rendered_len = 0u;
    rendered[0] = '\0';
    list_rows = split_boxes = 0u;
    scroll_y = scroll_height = 0u;
    UiCanvas canvas = {0};
    canvas.fill_rect = fill_rect;
    canvas.glyph = glyph;
    settings_render(state, &canvas);
    return strstr(rendered, needle) != NULL;
}

static SettingsAction key(SettingsState *state, Key key_value)
{ return settings_key(state, key_value); }

static void select_above(SettingsState *state, SettingsRow row)
{
    for (unsigned i = 0u; i < SETTINGS_ROW_COUNT && state->selected > row; ++i)
        assert(key(state, KEY_PLUS).kind == SETTINGS_NO_ACTION);
    assert(state->selected == (unsigned)row);
}

static void test_vertical_layout(void)
{
    SettingsState state;
    settings_open(&state, 1u);
    assert(state.selected == SETTINGS_ROW_FACTORY_RESET);
    assert(contains_text(&state, "System upgradeFactory resetFirmware" FIRMWARE_VERSION "Program"));
    assert(settings_hold_action(&state) == SETTINGS_FACTORY_RESET);
    assert(scroll_height > 0u && scroll_y + scroll_height == 109u);
    assert(list_rows == 5u && split_boxes == 0u);
    for (unsigned row = 0u; row < 5u; ++row)
        assert(list_y[row] == 2u + row * 18u);
    assert(list_color[4] == 0xfd95u);
    assert(list_color[3] == MENU_SURFACE);

    (void)key(&state, KEY_PLUS);
    assert(settings_hold_action(&state) == SETTINGS_SYSTEM_UPGRADE);
    assert(!contains_text(&state, "2s"));
    select_above(&state, SETTINGS_ROW_SAFETY_TIMER);
    assert(contains_text(&state, "Safety timer"));
    assert(list_rows == 6u && split_boxes == 0u);
    assert(list_y[0] == 2u && list_y[5] == 92u);
    (void)key(&state, KEY_ENTER);
    assert(contains_text(&state, "Safety timer"));
    assert(split_boxes == 6u && list_rows == 0u);
    for (unsigned row = 0u; row < 3u; ++row) {
        assert(split_x[row] == 4u && split_x[row + 3u] == 81u);
        assert(split_y[row] == 24u + 21u * row &&
               split_y[row + 3u] == split_y[row]);
    }
    assert(split_color[1] == MENU_FOCUS && split_color[4] != MENU_FOCUS);
    assert(key(&state, KEY_ENTER).kind == SETTINGS_NO_ACTION);
    assert(contains_text(&state, "Default4h 00m"));
    assert(split_color[1] != MENU_FOCUS && split_color[4] == MENU_FOCUS);
}

static void test_defaults_and_task(void)
{
    GlobalSettings defaults;
    settings_global_defaults(&defaults);
    assert(defaults.language == 0u && defaults.safety_timer_min == 240u);
    assert(defaults.capacity_limit_mah == 12000u);
    assert(defaults.max_input_power_w == 200u &&
           defaults.min_input_mv == 11000u);
    assert(defaults.warning_enabled && defaults.temp_cutoff_c == 50u);

    SettingsState state;
    settings_open_with_global(&state, 1u, 2u, &defaults);
    select_above(&state, SETTINGS_ROW_SAFETY_TIMER);
    assert(contains_text(&state, "Safety timer4h00m"));
    assert(!contains_text(&state, "TASK DEMO/OUTPUT OFF"));
    assert(key(&state, KEY_ENTER).kind == SETTINGS_NO_ACTION);
    assert(state.editing_global == GLOBAL_SETTING_SAFETY_TIMER);
    (void)key(&state, KEY_PLUS);
    assert(state.global_draft == 300u && state.global.safety_timer_min == 240u);
    assert(key(&state, KEY_ENTER).kind == SETTINGS_NO_ACTION);
    (void)key(&state, KEY_PLUS);
    assert(state.global_draft == 301u && state.global.safety_timer_min == 240u);
    SettingsAction action = key(&state, KEY_ENTER);
    assert(action.kind == SETTINGS_GLOBAL_SELECTED &&
           action.level == GLOBAL_SETTING_SAFETY_TIMER);
    assert(state.global.safety_timer_min == 301u);
    assert(contains_text(&state, "Safety timer5h01m"));

    (void)key(&state, KEY_ENTER);
    for (unsigned i = 0u; i < 5u; ++i)
        (void)key(&state, KEY_MINUS);
    assert(state.global_draft == 1u);
    (void)key(&state, KEY_MINUS);
    assert(contains_text(&state, "Off"));
    assert(state.global_draft == 0u && state.global.safety_timer_min == 301u);
    action = key(&state, KEY_ENTER);
    assert(action.kind == SETTINGS_GLOBAL_SELECTED &&
           action.level == GLOBAL_SETTING_SAFETY_TIMER);
    assert(state.global.safety_timer_min == 0u);
    assert(contains_text(&state, "Safety timerOff"));
    assert(key(&state, KEY_ENTER).kind == SETTINGS_NO_ACTION);
    assert(contains_text(&state, "Off") && split_color[4] != MENU_FOCUS);
    (void)key(&state, KEY_PLUS);
    assert(state.global_draft == 1u);
    assert(key(&state, KEY_ENTER).kind == SETTINGS_NO_ACTION);
    (void)key(&state, KEY_MINUS);
    assert(state.global_draft == 1u);
    assert(key(&state, KEY_ENTER).kind == SETTINGS_GLOBAL_SELECTED &&
           state.global.safety_timer_min == 1u);

    (void)key(&state, KEY_MINUS);
    (void)key(&state, KEY_ENTER);
    assert(state.editing_global == GLOBAL_SETTING_CAPACITY_LIMIT);
    (void)key(&state, KEY_PLUS);
    assert(state.global_draft == 13000u &&
           state.global.capacity_limit_mah == 12000u);
    assert(key(&state, KEY_ENTER).kind == SETTINGS_NO_ACTION);
    (void)key(&state, KEY_PLUS);
    (void)settings_long_enter(&state);
    assert(state.editing_global == GLOBAL_SETTING_SETTING_COUNT &&
           state.global.capacity_limit_mah == 12000u);
    (void)key(&state, KEY_ENTER);
    assert(key(&state, KEY_ENTER).kind == SETTINGS_NO_ACTION);
    (void)key(&state, KEY_PLUS);
    action = key(&state, KEY_ENTER);
    assert(action.kind == SETTINGS_GLOBAL_SELECTED &&
           action.level == GLOBAL_SETTING_CAPACITY_LIMIT);
    assert(state.global.capacity_limit_mah == 12100u);

    (void)key(&state, KEY_ENTER);
    for (unsigned i = 0u; i < 3u; ++i)
        (void)settings_key_with_repeat(&state, KEY_MINUS, true);
    assert(state.global_draft == 100u);
    (void)key(&state, KEY_MINUS);
    action = key(&state, KEY_ENTER);
    assert(action.kind == SETTINGS_GLOBAL_SELECTED &&
           action.level == GLOBAL_SETTING_CAPACITY_LIMIT &&
           state.global.capacity_limit_mah == 0u);
    (void)key(&state, KEY_ENTER);
    (void)key(&state, KEY_PLUS);
    assert(state.global_draft == 100u);
    assert(key(&state, KEY_ENTER).kind == SETTINGS_NO_ACTION);
    (void)key(&state, KEY_MINUS);
    assert(key(&state, KEY_ENTER).kind == SETTINGS_GLOBAL_SELECTED &&
           state.global.capacity_limit_mah == 100u);

    (void)key(&state, KEY_MINUS);
    assert(state.selected == SETTINGS_ROW_TRICKLE);
    (void)key(&state, KEY_MINUS);
    assert(state.selected == SETTINGS_ROW_HOLDING);
    (void)key(&state, KEY_MINUS);
    assert(state.selected == SETTINGS_ROW_INPUT_SOURCE);
    assert(!contains_text(&state, "Cycle"));
}

static void test_limit_column_boundaries(void)
{
    GlobalSettings saved;
    settings_global_defaults(&saved);
    saved.safety_timer_min = 719u;
    saved.capacity_limit_mah = 49900u;
    SettingsState state;
    settings_open_with_global(&state, 1u, 2u, &saved);
    select_above(&state, SETTINGS_ROW_CAPACITY);
    (void)key(&state, KEY_ENTER);
    assert(state.global_draft == 49900u);
    (void)key(&state, KEY_PLUS);
    assert(state.global_draft == 50000u);
    (void)key(&state, KEY_ENTER);
    (void)key(&state, KEY_MINUS);
    (void)key(&state, KEY_PLUS);
    assert(state.global_draft == 50000u);
    assert(key(&state, KEY_ENTER).kind == SETTINGS_GLOBAL_SELECTED);
    select_above(&state, SETTINGS_ROW_SAFETY_TIMER);
    (void)key(&state, KEY_ENTER);
    assert(state.global_draft == 719u);
    (void)key(&state, KEY_PLUS);
    assert(state.global_draft == 720u);
    (void)key(&state, KEY_ENTER);
    (void)key(&state, KEY_MINUS);
    (void)key(&state, KEY_PLUS);
    assert(state.global_draft == 720u);
    assert(key(&state, KEY_ENTER).kind == SETTINGS_GLOBAL_SELECTED);
    assert(contains_text(&state, "Safety timer12h00m"));
}

static void test_input_and_language(void)
{
    GlobalSettings defaults;
    settings_global_defaults(&defaults);
    defaults.language = 3u;
    SettingsState state;
    settings_open_with_global(&state, 1u, 2u, &defaults);
    select_above(&state, SETTINGS_ROW_UPGRADE);
    assert(key(&state, KEY_PLUS).kind == SETTINGS_NO_ACTION);
    assert(state.selected == SETTINGS_ROW_INPUT_SOURCE);
    assert(key(&state, KEY_MINUS).kind == SETTINGS_NO_ACTION);
    assert(state.selected == SETTINGS_ROW_UPGRADE);
    select_above(&state, SETTINGS_ROW_INPUT_SOURCE);
    assert(contains_text(&state, "DC input"));
    assert(!contains_text(&state, "DC out") && !contains_text(&state, "DC demo"));
    assert(!contains_text(&state, "INPUT DEMO/OUTPUT OFF"));
    (void)key(&state, KEY_ENTER);
    assert(state.editing_global == GLOBAL_SETTING_INPUT_SOURCE);
    (void)key(&state, KEY_PLUS);
    (void)key(&state, KEY_PLUS);
    (void)key(&state, KEY_PLUS);
    assert(state.global_draft == 2u);
    (void)key(&state, KEY_MINUS);
    SettingsAction action = key(&state, KEY_ENTER);
    assert(action.kind == SETTINGS_GLOBAL_SELECTED &&
           action.level == GLOBAL_SETTING_INPUT_SOURCE &&
           state.global.input_source == 1u);
    (void)key(&state, KEY_MINUS);
    (void)key(&state, KEY_ENTER);
    (void)key(&state, KEY_PLUS);
    assert(state.global_draft == 200u);
    (void)key(&state, KEY_MINUS);
    action = key(&state, KEY_ENTER);
    assert(action.level == GLOBAL_SETTING_MAX_INPUT_POWER &&
           state.global.max_input_power_w == 195u);
    (void)key(&state, KEY_MINUS);
    (void)key(&state, KEY_ENTER);
    (void)key(&state, KEY_PLUS);
    action = key(&state, KEY_ENTER);
    assert(action.level == GLOBAL_SETTING_MIN_INPUT_VOLTAGE &&
           state.global.min_input_mv == 11100u);

    settings_open_with_global(&state, 1u, 2u, &state.global);
    select_above(&state, SETTINGS_ROW_BACKLIGHT);
    assert(contains_text(&state, "LanguageEnglish"));
    assert(list_color[0] == MENU_DISABLED);
    assert(scroll_height > 0u && scroll_y == MENU_LIST_TOP_INSET);
    assert(key(&state, KEY_PLUS).kind == SETTINGS_NO_ACTION);
    assert(state.selected == SETTINGS_ROW_BACKLIGHT && state.scroll == 0u);
    assert(state.global.language == 3u);
    for (unsigned i = SETTINGS_ROW_BACKLIGHT; i < SETTINGS_ROW_WARNING; ++i)
        assert(key(&state, KEY_MINUS).kind == SETTINGS_NO_ACTION);
    assert(state.selected == SETTINGS_ROW_WARNING);
    (void)key(&state, KEY_ENTER);
    assert(state.editing_global == GLOBAL_SETTING_WARNING);
    (void)key(&state, KEY_MINUS);
    action = key(&state, KEY_ENTER);
    assert(action.level == GLOBAL_SETTING_WARNING &&
           !state.global.warning_enabled);

    GlobalSettings committed = defaults;
    settings_restore_after_save_failure(&state, 1u, 2u, &committed);
    assert(state.storage_error && state.global.language == 3u &&
           state.global.warning_enabled);
    assert(contains_text(&state, "SETTINGS NOT SAVED"));
    (void)key(&state, KEY_ENTER);
    assert(!state.storage_error);
}

static void test_editable_global_rows_are_reachable(void)
{
    static const struct { SettingsRow row; GlobalSettingId setting; } cases[] = {
        {SETTINGS_ROW_INPUT_CUTOFF, GLOBAL_SETTING_MIN_INPUT_VOLTAGE},
        {SETTINGS_ROW_INPUT_POWER, GLOBAL_SETTING_MAX_INPUT_POWER},
        {SETTINGS_ROW_INPUT_SOURCE, GLOBAL_SETTING_INPUT_SOURCE},
        {SETTINGS_ROW_HOLDING, GLOBAL_SETTING_HOLDING_VOLTAGE},
        {SETTINGS_ROW_TRICKLE, GLOBAL_SETTING_TRICKLE_CHARGE},
        {SETTINGS_ROW_CAPACITY, GLOBAL_SETTING_CAPACITY_LIMIT},
        {SETTINGS_ROW_SAFETY_TIMER, GLOBAL_SETTING_SAFETY_TIMER},
        {SETTINGS_ROW_WARNING, GLOBAL_SETTING_WARNING},
        {SETTINGS_ROW_COMPLETION, GLOBAL_SETTING_COMPLETION_SIGNAL},
        {SETTINGS_ROW_MELODY, GLOBAL_SETTING_MELODY_LEVEL},
    };
    SettingsState state;
    GlobalSettings defaults;
    settings_global_defaults(&defaults);
    defaults.input_source = 1u;
    settings_open_with_global(&state, 1u, 2u, &defaults);
    for (unsigned i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        select_above(&state, cases[i].row);
        assert(!contains_text(&state, "Temp cut-off"));
        assert(key(&state, KEY_ENTER).kind == SETTINGS_NO_ACTION);
        assert(state.editing_global == cases[i].setting);
        if (cases[i].setting == GLOBAL_SETTING_SAFETY_TIMER ||
            cases[i].setting == GLOBAL_SETTING_CAPACITY_LIMIT)
            assert(key(&state, KEY_ENTER).kind == SETTINGS_NO_ACTION);
        SettingsAction action = key(&state, KEY_ENTER);
        assert(action.kind == SETTINGS_GLOBAL_SELECTED &&
               action.level == (unsigned)cases[i].setting);
    }
    select_above(&state, SETTINGS_ROW_BACKLIGHT);
    assert(state.scroll == 0u);
}

static void test_held_key_numeric_acceleration(void)
{
    GlobalSettings defaults;
    settings_global_defaults(&defaults);
    SettingsState state;
    settings_open_with_global(&state, 1u, 2u, &defaults);
    select_above(&state, SETTINGS_ROW_SAFETY_TIMER);
    (void)key(&state, KEY_ENTER); /* Safety timer. */
    (void)key(&state, KEY_ENTER); /* Minutes. */
    (void)settings_key_with_repeat(&state, KEY_PLUS, true);
    assert(state.global_draft == 250u);
    (void)key(&state, KEY_PLUS);
    assert(state.global_draft == 251u);
    (void)settings_key_with_repeat(&state, KEY_MINUS, true);
    assert(state.global_draft == 241u);
    (void)key(&state, KEY_MINUS);
    assert(state.global_draft == 240u);
    (void)settings_long_enter(&state);
    (void)key(&state, KEY_MINUS);
    (void)key(&state, KEY_ENTER); /* Capacity. */
    (void)settings_key_with_repeat(&state, KEY_PLUS, true);
    assert(state.global_draft == 17000u);
    (void)key(&state, KEY_PLUS);
    assert(state.global_draft == 18000u);
    (void)settings_key_with_repeat(&state, KEY_MINUS, true);
    assert(state.global_draft == 13000u);

    settings_open_with_global(&state, 1u, 2u, &defaults);
    state.global.input_source = 1u;
    select_above(&state, SETTINGS_ROW_INPUT_CUTOFF);
    (void)key(&state, KEY_ENTER); /* Min input V. */
    (void)settings_key_with_repeat(&state, KEY_PLUS, true);
    assert(state.global_draft == 11500u);
    (void)key(&state, KEY_PLUS);
    assert(state.global_draft == 11600u);
}

int main(void)
{
    test_vertical_layout();
    test_defaults_and_task();
    test_limit_column_boundaries();
    test_input_and_language();
    test_editable_global_rows_are_reachable();
    test_held_key_numeric_acceleration();
    return 0;
}
