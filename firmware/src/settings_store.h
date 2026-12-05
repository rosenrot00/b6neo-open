#ifndef SETTINGS_STORE_H
#define SETTINGS_STORE_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t backlight; /* 0=Low, 1=Mid, 2=High */
    uint8_t key_sound; /* 0=Off, 1=Low, 2=Mid, 3=High */
} DisplaySettings;

enum { SETTINGS_STORE_PROFILE_COUNT = 8u,
       SETTINGS_STORE_PROFILE_STRIDE = 8u };

typedef struct {
    uint8_t language;
    uint16_t safety_timer_min; /* 0 = Off */
    uint16_t capacity_limit_mah; /* 0 = Off */
    uint8_t trickle_charge;
    uint8_t holding_voltage;
    uint16_t min_input_mv;
    uint16_t max_input_power_w;
    uint8_t input_source; /* Adapter/Battery/PSA100 */
    uint8_t completion_signal; /* Once/Repeat */
    uint8_t melody_level;      /* 0=Off, 1=Low, 2=Mid, 3=High */
    uint8_t warning_enabled;
    uint8_t temp_cutoff_c;
    uint8_t cycle_count;
    uint8_t cycle_rest_min;
    uint16_t dc_voltage_mv;
    uint16_t dc_current_ma;
} SettingsStoreGlobals;

typedef struct {
    uint8_t cells, mode;
    uint16_t charge_current_ma, discharge_current_ma;
    int16_t charge_target_mv, storage_target_mv, discharge_target_mv;
} SettingsStoreProfile;

typedef struct {
    DisplaySettings display;
    SettingsStoreGlobals global;
    uint8_t selected_chemistry;
    SettingsStoreProfile profile[SETTINGS_STORE_PROFILE_COUNT];
} SettingsStoreSnapshot;

typedef enum {
    SETTINGS_KEY_BACKLIGHT = 1u,
    SETTINGS_KEY_SOUND = 2u,
    SETTINGS_KEY_LANGUAGE = 3u,
    SETTINGS_KEY_SAFETY_TIMER_MIN = 4u,
    SETTINGS_KEY_CAPACITY_LIMIT_MAH = 5u,
    SETTINGS_KEY_TRICKLE_CHARGE = 6u,
    SETTINGS_KEY_HOLDING_VOLTAGE = 7u,
    SETTINGS_KEY_MIN_INPUT_MV = 8u,
    SETTINGS_KEY_MAX_INPUT_POWER_W = 9u,
    SETTINGS_KEY_INPUT_SOURCE = 10u,
    SETTINGS_KEY_COMPLETION_SIGNAL = 11u,
    SETTINGS_KEY_WARNING_ENABLED = 12u,
    SETTINGS_KEY_TEMP_CUTOFF_C = 13u,
    SETTINGS_KEY_CYCLE_COUNT = 14u,
    SETTINGS_KEY_CYCLE_REST_MIN = 15u,
    SETTINGS_KEY_DC_VOLTAGE_MV = 16u,
    SETTINGS_KEY_DC_CURRENT_MA = 17u,
    SETTINGS_KEY_SELECTED_CHEMISTRY = 18u,
    SETTINGS_KEY_DISPLAY_PAIR = 19u,
    SETTINGS_KEY_MELODY_LEVEL = 20u,
    SETTINGS_KEY_PROFILE_BASE = 32u
} SettingsStoreKey;

typedef enum {
    SETTINGS_PROFILE_CELLS = 0u,
    SETTINGS_PROFILE_MODE = 1u,
    SETTINGS_PROFILE_CHARGE_CURRENT_MA = 2u,
    SETTINGS_PROFILE_DISCHARGE_CURRENT_MA = 3u,
    SETTINGS_PROFILE_CHARGE_TARGET_MV = 4u,
    SETTINGS_PROFILE_STORAGE_TARGET_MV = 5u,
    SETTINGS_PROFILE_DISCHARGE_TARGET_MV = 6u
} SettingsStoreProfileField;

static inline unsigned settings_store_profile_key(
    unsigned chemistry, SettingsStoreProfileField field)
{
    return (unsigned)SETTINGS_KEY_PROFILE_BASE +
           chemistry * SETTINGS_STORE_PROFILE_STRIDE + (unsigned)field;
}

void settings_store_load_all(SettingsStoreSnapshot *settings);
bool settings_store_save_value(unsigned key, int32_t value);
bool settings_store_reset(void);

/* Load the last committed record, then try the read-only migration layout.
 * Use Medium for both display and sound if neither contains valid settings. */
void settings_store_load(DisplaySettings *settings);

/* Append display settings to the dedicated journal page. On failure, restore
 * the last committed UI values. */
bool settings_store_save(const DisplaySettings *settings);

#endif
