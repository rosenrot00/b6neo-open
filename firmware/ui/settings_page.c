#include "settings_page.h"
#include "../firmware_version.h"
#include "menu_style.h"
#include "renderer_bitmap_font.h"

#include <stddef.h>

#define BG       MENU_BACKGROUND
#define CARD     MENU_SURFACE
#define SELECTED MENU_FOCUS
#define WHITE    MENU_INK
#define MUTED    MENU_MUTED
#define DIM      MENU_DIM_INK
#define LOCKED   MENU_DISABLED

enum { VISIBLE_ROWS = 6u };

typedef struct {
    unsigned whole_unit;
    unsigned step;
    unsigned maximum;
    unsigned initial;
    unsigned whole_repeat;
    unsigned remainder_repeat;
} SplitLimit;

static const SplitLimit timer_limit = {
    .whole_unit = 60u, .step = 1u, .maximum = 720u, .initial = 240u,
    .whole_repeat = 1u, .remainder_repeat = 10u
};
static const SplitLimit capacity_limit = {
    .whole_unit = 1000u, .step = 100u, .maximum = 50000u, .initial = 12000u,
    .whole_repeat = 5u, .remainder_repeat = 1u
};

static const SplitLimit *split_limit(GlobalSettingId setting)
{
    if (setting == GLOBAL_SETTING_SAFETY_TIMER) return &timer_limit;
    if (setting == GLOBAL_SETTING_CAPACITY_LIMIT) return &capacity_limit;
    return NULL;
}

typedef struct {
    const char *label;
    GlobalSettingId setting;
} Row;

static const Row rows[SETTINGS_ROW_COUNT] = {
    [SETTINGS_ROW_LANGUAGE] = {"Language", GLOBAL_SETTING_LANGUAGE},
    [SETTINGS_ROW_BACKLIGHT] = {"Backlight", GLOBAL_SETTING_SETTING_COUNT},
    [SETTINGS_ROW_KEY_SOUND] = {"Key sound", GLOBAL_SETTING_SETTING_COUNT},
    [SETTINGS_ROW_MELODY] = {"Melody sound", GLOBAL_SETTING_MELODY_LEVEL},
    [SETTINGS_ROW_COMPLETION] = {"Completion", GLOBAL_SETTING_COMPLETION_SIGNAL},
    [SETTINGS_ROW_WARNING] = {"Warning", GLOBAL_SETTING_WARNING},
    [SETTINGS_ROW_SAFETY_TIMER] = {"Safety timer", GLOBAL_SETTING_SAFETY_TIMER},
    [SETTINGS_ROW_CAPACITY] = {"Capacity", GLOBAL_SETTING_CAPACITY_LIMIT},
    [SETTINGS_ROW_TRICKLE] = {"Trickle charge", GLOBAL_SETTING_TRICKLE_CHARGE},
    [SETTINGS_ROW_HOLDING] = {"Holding V", GLOBAL_SETTING_HOLDING_VOLTAGE},
    [SETTINGS_ROW_INPUT_SOURCE] = {"DC input", GLOBAL_SETTING_INPUT_SOURCE},
    [SETTINGS_ROW_INPUT_POWER] = {"Max power", GLOBAL_SETTING_MAX_INPUT_POWER},
    [SETTINGS_ROW_INPUT_CUTOFF] = {"Min input V", GLOBAL_SETTING_MIN_INPUT_VOLTAGE},
    [SETTINGS_ROW_UPGRADE] = {"System upgrade", GLOBAL_SETTING_SETTING_COUNT},
    [SETTINGS_ROW_FACTORY_RESET] = {"Factory reset", GLOBAL_SETTING_SETTING_COUNT},
    [SETTINGS_ROW_VERSION] = {"Firmware", GLOBAL_SETTING_SETTING_COUNT},
};

static bool row_enabled(const SettingsState *state, unsigned row)
{
    if (row == SETTINGS_ROW_LANGUAGE || row == SETTINGS_ROW_VERSION) return false;
    if (row == SETTINGS_ROW_INPUT_POWER || row == SETTINGS_ROW_INPUT_CUTOFF)
        return state->global.input_source == 1u;
    return true;
}

static void format_tenth(unsigned value, char unit, char *out)
{
    unsigned whole = value / 1000u;
    unsigned tenths = value % 1000u / 100u;
    if (whole >= 10u) {
        out[0] = (char)('0' + whole / 10u);
        out[1] = (char)('0' + whole % 10u);
        out[2] = '.';
        out[3] = (char)('0' + tenths);
        out[4] = unit;
        out[5] = '\0';
    } else {
        out[0] = (char)('0' + whole);
        out[1] = '.';
        out[2] = (char)('0' + tenths);
        out[3] = unit;
        out[4] = '\0';
    }
}

static void format_integer(unsigned value, const char *unit, char *out)
{
    char reverse[10];
    unsigned count = 0u;
    do {
        reverse[count++] = (char)('0' + value % 10u);
        value /= 10u;
    } while (value && count < sizeof(reverse));
    unsigned pos = 0u;
    while (count) out[pos++] = reverse[--count];
    while (*unit) out[pos++] = *unit++;
    out[pos] = '\0';
}

static void format_limit_part(const SplitLimit *limit, unsigned value,
                              bool remainder, char *out)
{
    const bool timer = limit == &timer_limit;
    if (!remainder) {
        format_integer(value / limit->whole_unit, timer ? "h" : "", out);
        return;
    }
    unsigned part = (value % limit->whole_unit) / limit->step;
    if (timer) {
        *out++ = (char)('0' + part / 10u);
        *out++ = (char)('0' + part % 10u);
        *out++ = 'm';
    } else {
        *out++ = '.';
        *out++ = (char)('0' + part);
        *out++ = 'A';
        *out++ = 'h';
    }
    *out = '\0';
}

static void format_limit(const SplitLimit *limit, unsigned value, char separator, char *out)
{
    format_limit_part(limit, value, false, out);
    while (*out) ++out;
    if (separator) *out++ = separator;
    format_limit_part(limit, value, true, out);
}

static const char *const source_labels[] = {
    "Adapter", "Battery", "PSA100"
};

static const char *global_value_string(const GlobalSettings *global,
                                       GlobalSettingId setting, char *out)
{
    switch (setting) {
    case GLOBAL_SETTING_LANGUAGE:
        return "English";
    case GLOBAL_SETTING_SAFETY_TIMER:
        if (!global->safety_timer_min) return "Off";
        format_limit(&timer_limit, global->safety_timer_min, '\0', out);
        return out;
    case GLOBAL_SETTING_CAPACITY_LIMIT:
        if (!global->capacity_limit_mah) return "Off";
        format_limit(&capacity_limit, global->capacity_limit_mah, '\0', out);
        return out;
    case GLOBAL_SETTING_TRICKLE_CHARGE:
        return global->trickle_charge ? "On" : "Off";
    case GLOBAL_SETTING_HOLDING_VOLTAGE:
        return global->holding_voltage ? "On" : "Off";
    case GLOBAL_SETTING_MIN_INPUT_VOLTAGE:
        format_tenth(global->min_input_mv, 'V', out);
        return out;
    case GLOBAL_SETTING_MAX_INPUT_POWER:
        format_integer(global->max_input_power_w, "W", out);
        return out;
    case GLOBAL_SETTING_INPUT_SOURCE:
        return source_labels[global->input_source < 3u ?
                             global->input_source : 0u];
    case GLOBAL_SETTING_COMPLETION_SIGNAL:
        return global->completion_signal ? "Repeat" : "Once";
    case GLOBAL_SETTING_MELODY_LEVEL: {
        static const char *const levels[] = {"Off", "Low", "Mid", "High"};
        return levels[global->melody_level];
    }
    case GLOBAL_SETTING_WARNING:
        return global->warning_enabled ? "On" : "Off";
    case GLOBAL_SETTING_SETTING_COUNT: break;
    }
    return "--";
}

static const char *row_value(const SettingsState *state, unsigned row,
                             char *value)
{
    if (rows[row].setting != GLOBAL_SETTING_SETTING_COUNT)
        return global_value_string(&state->global, rows[row].setting, value);
    switch (row) {
    case SETTINGS_ROW_BACKLIGHT: {
        static const char *const levels[] = {"Low", "Mid", "High"};
        return levels[state->backlight_level];
    }
    case SETTINGS_ROW_KEY_SOUND: {
        static const char *const levels[] = {"Off", "Low", "Mid", "High"};
        return levels[state->key_sound_level];
    }
    case SETTINGS_ROW_VERSION:
        return FIRMWARE_VERSION;
    default: return "";
    }
}

void settings_open(SettingsState *state, unsigned backlight_level)
{
    settings_open_with_sound(state, backlight_level, 2u);
}

void settings_open_with_sound(SettingsState *state,
                                 unsigned backlight_level,
                                 unsigned key_sound_level)
{
    settings_open_with_global(state, backlight_level, key_sound_level, NULL);
}

void settings_global_defaults(GlobalSettings *global)
{
    if (!global) return;
    *global = (GlobalSettings){
        .language = 0u,
        .safety_timer_min = timer_limit.initial,
        .capacity_limit_mah = capacity_limit.initial,
        .trickle_charge = false,
        .holding_voltage = false,
        .min_input_mv = 11000u,
        .max_input_power_w = 200u,
        .input_source = 0u,
        .completion_signal = 0u,
        .melody_level = 2u,
        .warning_enabled = true,
        .temp_cutoff_c = 50u
    };
}

static void normalize_global(GlobalSettings *global)
{
    GlobalSettings defaults;
    settings_global_defaults(&defaults);
    if (global->language > 5u) global->language = defaults.language;
    if (global->safety_timer_min > timer_limit.maximum)
        global->safety_timer_min = defaults.safety_timer_min;
    if (global->capacity_limit_mah > capacity_limit.maximum ||
        (global->capacity_limit_mah % capacity_limit.step) != 0u)
        global->capacity_limit_mah = defaults.capacity_limit_mah;
    if (global->min_input_mv < 10000u || global->min_input_mv > 24000u ||
        (global->min_input_mv % 100u) != 0u)
        global->min_input_mv = defaults.min_input_mv;
    if (global->max_input_power_w < 100u ||
        global->max_input_power_w > 200u ||
        (global->max_input_power_w % 5u) != 0u)
        global->max_input_power_w = defaults.max_input_power_w;
    if (global->input_source > 2u)
        global->input_source = defaults.input_source;
    if (global->completion_signal > 1u)
        global->completion_signal = defaults.completion_signal;
    if (global->melody_level > 3u)
        global->melody_level = defaults.melody_level;
    if (global->temp_cutoff_c < 40u || global->temp_cutoff_c > 65u)
        global->temp_cutoff_c = defaults.temp_cutoff_c;
}

void settings_open_with_global(SettingsState *state,
                                  unsigned backlight_level,
                                  unsigned key_sound_level,
                                  const GlobalSettings *global)
{
    if (!state) return;
    state->selected = SETTINGS_ROW_FACTORY_RESET;
    state->scroll = SETTINGS_ROW_COUNT - VISIBLE_ROWS;
    state->hold_percent = 0u;
    state->backlight_level = backlight_level > 2u ? 2u : backlight_level;
    state->backlight_draft = state->backlight_level;
    state->key_sound_level = key_sound_level > 3u ? 3u : key_sound_level;
    state->key_sound_draft = state->key_sound_level;
    if (global) state->global = *global;
    else settings_global_defaults(&state->global);
    normalize_global(&state->global);
    state->editing_global = GLOBAL_SETTING_SETTING_COUNT;
    state->global_draft = 0u;
    state->editing_limit_remainder = false;
    state->editing_backlight = false;
    state->editing_key_sound = false;
    state->confirming_update = false;
    state->update_error = false;
    state->update_battery_present = false;
    state->storage_error = false;
}

static void keep_visible(SettingsState *state)
{
    if (state->selected < state->scroll) state->scroll = state->selected;
    if (state->selected >= state->scroll + VISIBLE_ROWS)
        state->scroll = state->selected - VISIBLE_ROWS + 1u;
    /* Keep the read-only rows visible at the ends of the list. */
    if (state->selected == SETTINGS_ROW_BACKLIGHT)
        state->scroll = SETTINGS_ROW_LANGUAGE;
    else if (state->selected == SETTINGS_ROW_FACTORY_RESET)
        state->scroll = SETTINGS_ROW_COUNT - VISIBLE_ROWS;
}

static unsigned global_value(const GlobalSettings *global,
                             GlobalSettingId id)
{
    switch (id) {
    case GLOBAL_SETTING_LANGUAGE: return global->language;
    case GLOBAL_SETTING_SAFETY_TIMER: return global->safety_timer_min;
    case GLOBAL_SETTING_CAPACITY_LIMIT: return global->capacity_limit_mah;
    case GLOBAL_SETTING_TRICKLE_CHARGE: return global->trickle_charge ? 1u : 0u;
    case GLOBAL_SETTING_HOLDING_VOLTAGE: return global->holding_voltage ? 1u : 0u;
    case GLOBAL_SETTING_MIN_INPUT_VOLTAGE: return global->min_input_mv;
    case GLOBAL_SETTING_MAX_INPUT_POWER: return global->max_input_power_w;
    case GLOBAL_SETTING_INPUT_SOURCE: return global->input_source;
    case GLOBAL_SETTING_COMPLETION_SIGNAL: return global->completion_signal;
    case GLOBAL_SETTING_MELODY_LEVEL: return global->melody_level;
    case GLOBAL_SETTING_WARNING: return global->warning_enabled ? 1u : 0u;
    case GLOBAL_SETTING_SETTING_COUNT: break;
    }
    return 0u;
}

static void set_global_value(GlobalSettings *global,
                             GlobalSettingId id, unsigned value)
{
    switch (id) {
    case GLOBAL_SETTING_LANGUAGE: global->language = value; break;
    case GLOBAL_SETTING_SAFETY_TIMER: global->safety_timer_min = value; break;
    case GLOBAL_SETTING_CAPACITY_LIMIT: global->capacity_limit_mah = value; break;
    case GLOBAL_SETTING_TRICKLE_CHARGE: global->trickle_charge = value != 0u; break;
    case GLOBAL_SETTING_HOLDING_VOLTAGE: global->holding_voltage = value != 0u; break;
    case GLOBAL_SETTING_MIN_INPUT_VOLTAGE: global->min_input_mv = value; break;
    case GLOBAL_SETTING_MAX_INPUT_POWER: global->max_input_power_w = value; break;
    case GLOBAL_SETTING_INPUT_SOURCE: global->input_source = value; break;
    case GLOBAL_SETTING_COMPLETION_SIGNAL: global->completion_signal = value; break;
    case GLOBAL_SETTING_MELODY_LEVEL: global->melody_level = value; break;
    case GLOBAL_SETTING_WARNING: global->warning_enabled = value != 0u; break;
    case GLOBAL_SETTING_SETTING_COUNT: break;
    }
}

static unsigned adjust_limit(const SplitLimit *limit, unsigned value,
                             bool remainder, bool up, bool repeated)
{
    const unsigned whole = value / limit->whole_unit;
    if (remainder) {
        if (!value) return 0u;
        const unsigned base = whole * limit->whole_unit;
        const unsigned min = whole ? base : limit->step;
        unsigned max = base + limit->whole_unit - limit->step;
        if (max > limit->maximum) max = limit->maximum;
        const unsigned step = limit->step * (repeated ? limit->remainder_repeat : 1u);
        if (up) return step <= max - value ? value + step : max;
        return step <= value - min ? value - step : min;
    }

    /* Off is a separate choice below the smallest enabled whole part. */
    if (!value) return up ? limit->step : 0u;
    if (!up && !whole) return 0u;
    const unsigned step = repeated ? limit->whole_repeat : 1u;
    const unsigned maximum = limit->maximum / limit->whole_unit;
    unsigned next = up ? whole + step : step < whole ? whole - step : 0u;
    if (next > maximum) next = maximum;
    if (next == whole) return value;
    return next ? next * limit->whole_unit : limit->step;
}

static unsigned global_adjust(GlobalSettingId id, unsigned value,
                              bool up, bool repeated)
{
    unsigned min = 0u, max = 1u, step = 1u, repeat_step = 1u;
    switch (id) {
    case GLOBAL_SETTING_LANGUAGE:
    case GLOBAL_SETTING_SAFETY_TIMER:
    case GLOBAL_SETTING_CAPACITY_LIMIT:
        return value;
    case GLOBAL_SETTING_MIN_INPUT_VOLTAGE:
        min = 10000u; max = 24000u; step = 100u;
        repeat_step = 500u; break;
    case GLOBAL_SETTING_MAX_INPUT_POWER:
        min = 100u; max = 200u; step = 5u; repeat_step = 20u; break;
    case GLOBAL_SETTING_INPUT_SOURCE: max = 2u; break;
    case GLOBAL_SETTING_MELODY_LEVEL: max = 3u; break;
    case GLOBAL_SETTING_TRICKLE_CHARGE:
    case GLOBAL_SETTING_HOLDING_VOLTAGE:
    case GLOBAL_SETTING_COMPLETION_SIGNAL:
    case GLOBAL_SETTING_WARNING: break;
    case GLOBAL_SETTING_SETTING_COUNT: return value;
    }
    if (repeated) step = repeat_step;
    if (up) return value <= max - step ? value + step : max;
    return value >= min + step ? value - step : min;
}

SettingsActionKind settings_hold_action(const SettingsState *state)
{
    if (!state || state->confirming_update || state->update_error ||
        state->storage_error ||
        state->editing_global != GLOBAL_SETTING_SETTING_COUNT ||
        state->editing_backlight || state->editing_key_sound)
        return SETTINGS_NO_ACTION;
    if (state->selected == SETTINGS_ROW_FACTORY_RESET) return SETTINGS_FACTORY_RESET;
    if (state->selected == SETTINGS_ROW_UPGRADE) return SETTINGS_SYSTEM_UPGRADE;
    return SETTINGS_NO_ACTION;
}

SettingsAction settings_key_with_repeat(SettingsState *state,
                                              Key key, bool repeated)
{
    SettingsAction none = {SETTINGS_NO_ACTION, 0u};
    if (!state) return none;
    state->hold_percent = 0u;
    if (state->storage_error) {
        if (key == KEY_ENTER) state->storage_error = false;
        return none;
    }
    if (state->update_error) {
        if (key == KEY_ENTER) {
            state->update_error = false;
            state->update_battery_present = false;
        }
        return none;
    }
    if (state->confirming_update) {
        /* The Settings entry shares the physical two-key handoff. A short
         * single-key event must not close this prompt while the user is
         * moving from one key to the exact +/− chord. */
        return none;
    }
    if (state->editing_global != GLOBAL_SETTING_SETTING_COUNT) {
        const GlobalSettingId id = state->editing_global;
        const SplitLimit *limit = split_limit(id);
        if (key == KEY_PLUS || key == KEY_MINUS) {
            const bool up = key == KEY_PLUS;
            state->global_draft = limit ? adjust_limit(limit, state->global_draft,
                state->editing_limit_remainder, up, repeated) :
                global_adjust(id, state->global_draft, up, repeated);
        } else if (key == KEY_ENTER) {
            if (limit && state->global_draft && !state->editing_limit_remainder) {
                state->editing_limit_remainder = true;
                return none;
            }
            set_global_value(&state->global, id, state->global_draft);
            state->editing_global = GLOBAL_SETTING_SETTING_COUNT;
            state->editing_limit_remainder = false;
            SettingsAction chosen = {SETTINGS_GLOBAL_SELECTED,
                                       (unsigned)id};
            return chosen;
        }
        return none;
    }
    if (state->editing_backlight) {
        if (key == KEY_PLUS && state->backlight_draft < 2u)
            ++state->backlight_draft;
        else if (key == KEY_MINUS && state->backlight_draft > 0u)
            --state->backlight_draft;
        else if (key == KEY_ENTER) {
            state->editing_backlight = false;
            state->backlight_level = state->backlight_draft;
            SettingsAction chosen = {SETTINGS_BACKLIGHT_SELECTED,
                                       state->backlight_level};
            return chosen;
        }
        return none;
    }
    if (state->editing_key_sound) {
        if (key == KEY_PLUS && state->key_sound_draft < 3u)
            ++state->key_sound_draft;
        else if (key == KEY_MINUS && state->key_sound_draft > 0u)
            --state->key_sound_draft;
        else if (key == KEY_ENTER) {
            state->editing_key_sound = false;
            state->key_sound_level = state->key_sound_draft;
            SettingsAction chosen = {SETTINGS_KEY_SOUND_SELECTED,
                                       state->key_sound_level};
            return chosen;
        }
        return none;
    }
    if (key == KEY_MINUS) {
        unsigned next = state->selected + 1u;
        while (next < SETTINGS_ROW_VERSION && !row_enabled(state, next)) ++next;
        if (next >= SETTINGS_ROW_VERSION) {
            /* Stay on this page during a key repeat that arrived from above. */
            return repeated ? none : (SettingsAction){SETTINGS_EXIT, 0u};
        }
        state->selected = next;
        keep_visible(state);
        return none;
    }
    if (key == KEY_PLUS) {
        unsigned next = state->selected;
        while (next > 0u) {
            --next;
            if (row_enabled(state, next)) {
                state->selected = next;
                break;
            }
        }
        keep_visible(state);
        return none;
    }
    if (key != KEY_ENTER || !row_enabled(state, state->selected)) return none;
    switch (state->selected) {
    case SETTINGS_ROW_BACKLIGHT:
        state->backlight_draft = state->backlight_level;
        state->editing_backlight = true;
        break;
    case SETTINGS_ROW_KEY_SOUND:
        state->key_sound_draft = state->key_sound_level;
        state->editing_key_sound = true;
        break;
    default: {
        GlobalSettingId id = rows[state->selected].setting;
        if (id != GLOBAL_SETTING_SETTING_COUNT) {
            state->editing_global = id;
            state->global_draft = global_value(&state->global, id);
            state->editing_limit_remainder = false;
        }
        break;
    }
    }
    return none;
}

SettingsAction settings_key(SettingsState *state, Key key)
{
    return settings_key_with_repeat(state, key, false);
}

SettingsAction settings_long_enter(SettingsState *state)
{
    SettingsAction result = {SETTINGS_NO_ACTION, 0u};
    if (!state) return result;
    state->hold_percent = 0u;
    result.kind = settings_hold_action(state);
    if (result.kind != SETTINGS_NO_ACTION) return result;
    if (state->storage_error) {
        state->storage_error = false;
    } else if (state->update_error) {
        state->update_error = false;
        state->update_battery_present = false;
    } else if (state->confirming_update) {
        state->confirming_update = false;
    } else if (state->editing_global != GLOBAL_SETTING_SETTING_COUNT) {
        state->editing_global = GLOBAL_SETTING_SETTING_COUNT;
        state->editing_limit_remainder = false;
    } else if (state->editing_backlight) {
        state->editing_backlight = false; /* Cancel the uncommitted value. */
    } else if (state->editing_key_sound) {
        state->editing_key_sound = false; /* Cancel the uncommitted value. */
    } else {
        result.kind = SETTINGS_EXIT;
    }
    return result;
}

void settings_update_failed(SettingsState *state)
{
    if (!state) return;
    state->confirming_update = false;
    state->update_error = true;
    state->update_battery_present = false;
}

void settings_update_battery_present(SettingsState *state)
{
    if (!state) return;
    state->confirming_update = false;
    state->update_error = true;
    state->update_battery_present = true;
}

void settings_update_confirm_unplugged(SettingsState *state)
{
    if (!state) return;
    state->confirming_update = true;
    state->update_error = false;
    state->update_battery_present = false;
}

void settings_storage_failed(SettingsState *state,
                                unsigned backlight_level,
                                unsigned key_sound_level)
{
    if (!state) return;
    state->backlight_level = backlight_level > 2u ? 2u : backlight_level;
    state->backlight_draft = state->backlight_level;
    state->key_sound_level = key_sound_level > 3u ? 3u : key_sound_level;
    state->key_sound_draft = state->key_sound_level;
    state->editing_backlight = false;
    state->editing_key_sound = false;
    state->editing_global = GLOBAL_SETTING_SETTING_COUNT;
    state->editing_limit_remainder = false;
    state->storage_error = true;
}

void settings_restore_after_save_failure(SettingsState *state,
                                             unsigned backlight_level,
                                             unsigned key_sound_level,
                                             const GlobalSettings *global)
{
    if (!state) return;
    settings_storage_failed(state, backlight_level, key_sound_level);
    if (global) {
        state->global = *global;
        normalize_global(&state->global);
    }
    state->global_draft = 0u;
}

static void fill(const UiCanvas *c, unsigned x, unsigned y,
                 unsigned w, unsigned h, uint16_t color)
{ c->fill_rect(c->ctx, (uint8_t)x, (uint8_t)y,
               (uint8_t)w, (uint8_t)h, color); }

static unsigned chars(const char *s, unsigned limit)
{
    unsigned n = 0u;
    while (s && n < limit && s[n]) ++n;
    return n;
}

static void label(const UiCanvas *c, unsigned x, unsigned y,
                  unsigned w, const char *s, UiFont font, uint16_t color)
{
    unsigned pitch = ui_font_width(font);
    unsigned count = chars(s, w / pitch);
    for (unsigned i = 0u; i < count; ++i)
        c->glyph(c->ctx, (uint8_t)(x + pitch * i), (uint8_t)y,
                 s[i] >= 32 && s[i] <= 126 ? s[i] : '?', font, color);
}

static void row_label(const UiCanvas *c, unsigned x, unsigned y,
                      unsigned w, unsigned height, const char *s,
                      UiFont font, uint16_t color)
{
    unsigned count = chars(s, w / ui_font_width(font));
    label(c, x, ui_font_center_y(font, y, height, s, count), w, s, font, color);
}

static void centered_option(const UiCanvas *c, unsigned y,
                            const char *value, bool selected, bool edge)
{
    unsigned length = chars(value, 18u);
    fill(c, 5u, y, 150u, 29u,
         edge ? LOCKED : selected ? SELECTED : CARD);
    row_label(c, 7u + (146u - length * 8u) / 2u, y, length * 8u, 29u,
              value, UI_FONT_LIST, edge ? DIM : selected ? MENU_FOCUS_INK : MUTED);
}

static void editor_heading(const UiCanvas *c, const char *name)
{
    fill(c, 0u, 0u, 160u, 20u, MENU_INFO_BAND);
    row_label(c, 5u, 0u, 150u, 20u, name, UI_FONT_LIST, WHITE);
}

static void editor_footer(const UiCanvas *c, const char *left,
                          const char *right)
{
    unsigned width = chars(right, 12u) * 6u;
    label(c, 5u, 117u, 75u, left, UI_FONT_MAIN, MUTED);
    label(c, 155u - width, 117u, width, right, UI_FONT_MAIN, MUTED);
}

static void render_editor(const SettingsState *state, const UiCanvas *c)
{
    static const char *backlight_levels[] = {"Low", "Mid", "High"};
    static const char *sound_levels[] = {"Off", "Low", "Mid", "High"};
    bool sound = state->editing_key_sound;
    const char *const *levels = sound ? sound_levels : backlight_levels;
    unsigned draft = sound ? state->key_sound_draft : state->backlight_draft;
    unsigned count = sound ? 4u : 3u;
    editor_heading(c, sound ? "Volume" : "Backlight");
    for (unsigned row = 0u; row < count; ++row) {
        unsigned value = count - 1u - row;
        bool selected = value == draft;
        unsigned y = 22u + row * 17u;
        fill(c, 0u, y, 160u, 16u, selected ? SELECTED : CARD);
        row_label(c, 5u, y, 150u, 16u, levels[value], UI_FONT_LIST,
                  selected ? MENU_FOCUS_INK : WHITE);
    }
}

static const char *global_label(GlobalSettingId id)
{
    static const char *labels[GLOBAL_SETTING_SETTING_COUNT] = {
        "Language", "Safety timer", "Capacity", "Trickle",
        "Holding V", "Min input V", "Max power", "Input source",
        "Completion", "Warning", "Melody sound"
    };
    return id < GLOBAL_SETTING_SETTING_COUNT ? labels[id] : "Setting";
}

static void global_bounds(GlobalSettingId id,
                          unsigned *min, unsigned *max)
{
    *min = 0u;
    *max = 1u;
    switch (id) {
    case GLOBAL_SETTING_LANGUAGE: *max = 0u; break;
    case GLOBAL_SETTING_MIN_INPUT_VOLTAGE:
        *min = 10000u; *max = 24000u; break;
    case GLOBAL_SETTING_MAX_INPUT_POWER:
        *min = 100u; *max = 200u; break;
    case GLOBAL_SETTING_INPUT_SOURCE: *max = 2u; break;
    case GLOBAL_SETTING_MELODY_LEVEL: *max = 3u; break;
    case GLOBAL_SETTING_TRICKLE_CHARGE:
    case GLOBAL_SETTING_SAFETY_TIMER:
    case GLOBAL_SETTING_CAPACITY_LIMIT:
    case GLOBAL_SETTING_HOLDING_VOLTAGE:
    case GLOBAL_SETTING_COMPLETION_SIGNAL:
    case GLOBAL_SETTING_WARNING:
    case GLOBAL_SETTING_SETTING_COUNT: break;
    }
}

static const char *global_footer(GlobalSettingId id)
{
    return id == GLOBAL_SETTING_WARNING ? "Saved warning choice" : "";
}

static const char *global_option(const SettingsState *state,
                                 GlobalSettingId id, unsigned value,
                                 char *out)
{
    GlobalSettings draft = state->global;
    set_global_value(&draft, id, value);
    return global_value_string(&draft, id, out);
}

static void render_limit_column(const UiCanvas *c, const SplitLimit *limit,
                                unsigned value, bool remainder, bool active)
{
    const unsigned x = remainder ? 81u : 4u;
    const unsigned choices[] = {
        adjust_limit(limit, value, remainder, true, false),
        value,
        adjust_limit(limit, value, remainder, false, false),
    };
    for (unsigned row = 0u; row < 3u; ++row) {
        const unsigned y = 24u + row * 21u;
        const bool middle = row == 1u;
        const bool edge = (remainder && !value) || (!middle && choices[row] == value);
        const char *name = edge ? "-" : "Off";
        char buffer[8];
        if (!edge && choices[row]) {
            format_limit_part(limit, choices[row], remainder, buffer);
            name = buffer;
        }
        fill(c, x, y, 75u, 19u, edge ? LOCKED :
             middle && active ? SELECTED : CARD);
        const unsigned width = chars(name, 9u) * 8u;
        row_label(c, remainder ? x + 3u : x + 72u - width, y, width, 19u,
                  name, UI_FONT_LIST_SELECTED, edge ? DIM :
                  middle && active ? MENU_FOCUS_INK : middle ? WHITE : MUTED);
    }
}

static void render_limit_editor(const SettingsState *state, const UiCanvas *c,
                                const SplitLimit *limit)
{
    const unsigned value = state->global_draft;
    const bool remainder = state->editing_limit_remainder;
    editor_heading(c, global_label(state->editing_global));
    render_limit_column(c, limit, value, false, !remainder);
    render_limit_column(c, limit, value, true, remainder);

    char min[20] = "Min ", max[20] = "Max ", initial[20];
    if (limit == &timer_limit) {
        format_integer(limit->step, "m", min + 4);
        format_integer(limit->maximum / 60u, "h", max + 4);
    } else {
        format_limit(limit, limit->step, '\0', min + 4);
        format_integer(limit->maximum / 1000u, "Ah", max + 4);
    }
    format_limit(limit, limit->initial, limit == &timer_limit ? ' ' : '\0', initial);
    const unsigned max_width = chars(max, 9u) * 8u;
    const unsigned initial_count = chars(initial, 10u);
    const unsigned initial_width = initial_count * 8u;
    label(c, 5u, 91u, 75u, min, UI_FONT_LIST, MUTED);
    label(c, 155u - max_width, 91u, max_width, max, UI_FONT_LIST, MUTED);
    fill(c, 0u, 107u, 160u, 19u, MENU_INFO_BAND);
    row_label(c, 5u, 107u, 64u, 19u, "Default", UI_FONT_LIST, MUTED);
    row_label(c, 155u - initial_width, 107u, initial_width, 19u,
              initial, UI_FONT_LIST_SELECTED, WHITE);
}

static void render_global_editor(const SettingsState *state,
                                 const UiCanvas *c)
{
    GlobalSettingId id = state->editing_global;
    const SplitLimit *limit = split_limit(id);
    if (limit) {
        render_limit_editor(state, c, limit);
        return;
    }
    unsigned value = state->global_draft;
    unsigned above = global_adjust(id, value, true, false);
    unsigned below = global_adjust(id, value, false, false);
    bool at_top = above == value;
    bool at_bottom = below == value;
    char above_buffer[24], middle_buffer[24], below_buffer[24];
    const char *upper = at_top ? "-" :
        global_option(state, id, above, above_buffer);
    const char *middle = global_option(state, id, value, middle_buffer);
    const char *lower = at_bottom ? "-" :
        global_option(state, id, below, below_buffer);
    editor_heading(c, global_label(id));
    centered_option(c, 18u, upper, false, at_top);
    centered_option(c, 49u, middle, true, false);
    centered_option(c, 80u, lower, false, at_bottom);
    const char *note = global_footer(id);
    if (*note) {
        label(c, 5u, 117u, 150u, note, UI_FONT_MAIN, MUTED);
    } else {
        unsigned min, max;
        char min_buffer[24], max_buffer[24];
        global_bounds(id, &min, &max);
        const char *left = global_option(state, id, min, min_buffer);
        const char *right = global_option(state, id, max, max_buffer);
        editor_footer(c, left, right);
    }
}

static void render_update_prompt(const SettingsState *state,
                                 const UiCanvas *c)
{
    fill(c, 3u, 23u, 154u, 75u, CARD);
    if (state->update_error) {
        label(c, 8u, 34u, 144u,
              state->update_battery_present ? "DISCONNECT BATTERY" :
              "UPDATE NOT AVAILABLE", UI_FONT_CARD, WHITE);
        label(c, 8u, 55u, 144u,
              state->update_battery_present ? "Unplug main + balance" :
              "Hold +/- at USB power", UI_FONT_MAIN, MUTED);
        label(c, 8u, 76u, 144u, "ENTER: BACK", UI_FONT_CARD, WHITE);
    } else {
        label(c, 8u, 34u, 144u, "NO BATTERY CONNECTED?", UI_FONT_CARD, WHITE);
        label(c, 8u, 55u, 144u, "Release, hold +/- again", UI_FONT_MAIN, WHITE);
        label(c, 8u, 76u, 144u, "LONG ENTER: BACK",
              UI_FONT_MAIN, MUTED);
    }
}

static void render_storage_error(const UiCanvas *c)
{
    fill(c, 3u, 23u, 154u, 75u, CARD);
    label(c, 8u, 34u, 144u, "SETTINGS NOT SAVED",
          UI_FONT_CARD, WHITE);
    label(c, 8u, 55u, 144u, "Saved values reloaded",
          UI_FONT_MAIN, MUTED);
    label(c, 8u, 76u, 144u, "ENTER: BACK",
          UI_FONT_CARD, WHITE);
}

void settings_render(const SettingsState *state,
                        const UiCanvas *canvas)
{
    if (!state || !canvas || !canvas->fill_rect || !canvas->glyph) return;
    fill(canvas, 0u, 0u, 160u, 128u, BG);
    if (state->storage_error) {
        render_storage_error(canvas);
        return;
    }
    if (state->confirming_update || state->update_error) {
        render_update_prompt(state, canvas);
        return;
    }
    if (state->editing_backlight || state->editing_key_sound) {
        render_editor(state, canvas);
        return;
    }
    if (state->editing_global != GLOBAL_SETTING_SETTING_COUNT) {
        render_global_editor(state, canvas);
        return;
    }
    for (unsigned slot = 0u; slot < VISIBLE_ROWS; ++slot) {
        unsigned index = state->scroll + slot;
        unsigned y = MENU_LIST_TOP_INSET + slot * MENU_LIST_ROW_PITCH;
        bool selected = index == state->selected;
        bool enabled = row_enabled(state, index);
        bool action = index == SETTINGS_ROW_UPGRADE || index == SETTINGS_ROW_FACTORY_RESET;
        char value_buffer[24];
        const char *value = row_value(state, index, value_buffer);
        const bool reset = index == SETTINGS_ROW_FACTORY_RESET;
        if (index != SETTINGS_ROW_VERSION) {
            uint16_t color = selected ? (reset ? 0xfd95u : SELECTED)
                           : reset ? 0x4986u : enabled ? CARD : LOCKED;
            fill(canvas, 0u, y, 160u, 17u, color);
        }
        if (action && selected) {
            unsigned progress = 160u * state->hold_percent / 100u;
            if (progress) fill(canvas, 160u - progress, y, progress, 17u,
                               reset ? 0xf490u : 0x65f9u);
        }
        uint16_t ink = selected ? MENU_FOCUS_INK : reset ? 0xfd95u :
                       !enabled && index != SETTINGS_ROW_VERSION ? DIM : MUTED;
        unsigned value_count = chars(value, 9u);
        unsigned value_width = value_count * 8u;
        unsigned value_x = 155u - value_width;
        row_label(canvas, 5u, y, value_x - 9u, 17u, rows[index].label, UI_FONT_LIST, ink);
        row_label(canvas, value_x, y, value_width, 17u, value, UI_FONT_LIST_SELECTED,
                  enabled && !selected ? WHITE : ink);
    }
    menu_scrollbar(canvas, MENU_LIST_TOP_INSET, VISIBLE_ROWS * MENU_LIST_ROW_PITCH - 1u,
                   state->scroll, VISIBLE_ROWS, SETTINGS_ROW_COUNT);
    if (state->scroll) menu_vertical_arrow(canvas, 6u, MENU_FOOTER_ARROW_Y, true, MENU_QUIET);
    menu_vertical_arrow(canvas, 153u, MENU_FOOTER_ARROW_Y, false, MENU_QUIET);
    if (state->scroll + VISIBLE_ROWS == SETTINGS_ROW_COUNT)
        label(canvas, 90u, MENU_FOOTER_TEXT_Y, 56u, "Program", UI_FONT_LIST, MUTED);
}
