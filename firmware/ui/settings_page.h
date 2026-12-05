#ifndef SETTINGS_PAGE_H
#define SETTINGS_PAGE_H

#include "renderer.h"

typedef enum {
    SETTINGS_ROW_LANGUAGE,
    SETTINGS_ROW_BACKLIGHT,
    SETTINGS_ROW_KEY_SOUND,
    SETTINGS_ROW_MELODY,
    SETTINGS_ROW_COMPLETION,
    SETTINGS_ROW_WARNING,
    SETTINGS_ROW_SAFETY_TIMER,
    SETTINGS_ROW_CAPACITY,
    SETTINGS_ROW_TRICKLE,
    SETTINGS_ROW_HOLDING,
    SETTINGS_ROW_INPUT_SOURCE,
    SETTINGS_ROW_INPUT_POWER,
    SETTINGS_ROW_INPUT_CUTOFF,
    SETTINGS_ROW_UPGRADE,
    SETTINGS_ROW_FACTORY_RESET,
    SETTINGS_ROW_VERSION,
    SETTINGS_ROW_COUNT
} SettingsRow;

typedef enum {
    SETTINGS_NO_ACTION,
    SETTINGS_EXIT,
    SETTINGS_BACKLIGHT_SELECTED,
    SETTINGS_KEY_SOUND_SELECTED,
    /* level is a GlobalSettingId; committed value is state->global. */
    SETTINGS_GLOBAL_SELECTED,
    SETTINGS_SYSTEM_UPGRADE,
    SETTINGS_FACTORY_RESET
} SettingsActionKind;

typedef enum {
    GLOBAL_SETTING_LANGUAGE,
    GLOBAL_SETTING_SAFETY_TIMER,
    GLOBAL_SETTING_CAPACITY_LIMIT,
    GLOBAL_SETTING_TRICKLE_CHARGE,
    GLOBAL_SETTING_HOLDING_VOLTAGE,
    GLOBAL_SETTING_MIN_INPUT_VOLTAGE,
    GLOBAL_SETTING_MAX_INPUT_POWER,
    GLOBAL_SETTING_INPUT_SOURCE,
    GLOBAL_SETTING_COMPLETION_SIGNAL,
    GLOBAL_SETTING_WARNING,
    GLOBAL_SETTING_MELODY_LEVEL,
    GLOBAL_SETTING_SETTING_COUNT
} GlobalSettingId;

typedef struct {
    unsigned language;             /* 0..5; saved preference, English UI now */
    unsigned safety_timer_min;     /* 0=Off, else 1..720 */
    unsigned capacity_limit_mah;   /* 0=Off, else 100..50000, step 100 */
    bool trickle_charge;
    bool holding_voltage;
    unsigned min_input_mv;         /* 10000..24000, step 100 */
    unsigned max_input_power_w;    /* 100..200, step 5 */
    unsigned input_source;         /* 0=Adapter, 1=Battery, 2=PSA100 */
    unsigned completion_signal;    /* 0=Once, 1=Repeat */
    unsigned melody_level;         /* 0=Off, 1=Low, 2=Mid, 3=High */
    bool warning_enabled;
    unsigned temp_cutoff_c;        /* Internal controller limit from saved settings. */
} GlobalSettings;

typedef struct {
    SettingsActionKind kind;
    unsigned level; /* Level or global setting ID. */
} SettingsAction;

typedef struct {
    unsigned selected;
    unsigned scroll;
    unsigned hold_percent;
    unsigned backlight_level;
    unsigned backlight_draft;
    unsigned key_sound_level;
    unsigned key_sound_draft;
    GlobalSettings global;
    GlobalSettingId editing_global;
    unsigned global_draft;
    bool editing_limit_remainder;
    bool editing_backlight;
    bool editing_key_sound;
    bool confirming_update;
    bool update_error;
    bool update_battery_present;
    bool storage_error;
} SettingsState;

/* Open the list from the bottom. The host handles the emitted actions. */
void settings_open(SettingsState *state, unsigned backlight_level);
/* The host supplies its committed sound setting whenever Settings reopens. */
void settings_open_with_sound(SettingsState *state,
                                 unsigned backlight_level,
                                 unsigned key_sound_level);
/* The host provides the persisted settings. ENTER confirms edits. */
void settings_global_defaults(GlobalSettings *global);
void settings_open_with_global(SettingsState *state,
                                  unsigned backlight_level,
                                  unsigned key_sound_level,
                                  const GlobalSettings *global);
SettingsAction settings_key(SettingsState *state, Key key);
/* Numeric editors use a coarse step for held-key repeats and a fine step for
 * short presses. */
SettingsAction settings_key_with_repeat(SettingsState *state,
                                              Key key, bool repeated);
SettingsAction settings_long_enter(SettingsState *state);
SettingsActionKind settings_hold_action(const SettingsState *state);
void settings_update_failed(SettingsState *state);
void settings_update_battery_present(SettingsState *state);
void settings_update_confirm_unplugged(SettingsState *state);
/* Report a failed persistent save and restore the last committed values. */
void settings_storage_failed(SettingsState *state,
                                unsigned backlight_level,
                                unsigned key_sound_level);
void settings_restore_after_save_failure(SettingsState *state,
                                             unsigned backlight_level,
                                             unsigned key_sound_level,
                                             const GlobalSettings *global);
void settings_render(const SettingsState *state,
                        const UiCanvas *canvas);

#endif
