#include "settings_binding.h"

_Static_assert((unsigned)SETTINGS_STORE_PROFILE_COUNT ==
               (unsigned)BATTERY_CHEM_COUNT,
               "Persisted and UI chemistry counts differ");

void settings_binding_load(const SettingsStoreSnapshot *saved,
                           GlobalSettings *global,
                           ProgramScreenProfiles *profiles)
{
    if (!saved || !global || !profiles) return;
    global->language = saved->global.language;
    global->safety_timer_min = saved->global.safety_timer_min;
    global->capacity_limit_mah = saved->global.capacity_limit_mah;
    global->trickle_charge = saved->global.trickle_charge != 0u;
    global->holding_voltage = saved->global.holding_voltage != 0u;
    global->min_input_mv = saved->global.min_input_mv;
    global->max_input_power_w = saved->global.max_input_power_w;
    global->input_source = saved->global.input_source;
    global->completion_signal = saved->global.completion_signal;
    global->melody_level = saved->global.melody_level;
    global->warning_enabled = saved->global.warning_enabled != 0u;
    global->temp_cutoff_c = saved->global.temp_cutoff_c;
    profiles->selected_chemistry = saved->selected_chemistry;
    profiles->cycle_count = saved->global.cycle_count;
    profiles->cycle_rest_min = saved->global.cycle_rest_min;
    profiles->dc_voltage_mv = saved->global.dc_voltage_mv;
    profiles->dc_current_ma = saved->global.dc_current_ma;
    for (unsigned i = 0u; i < SETTINGS_STORE_PROFILE_COUNT; ++i) {
        profiles->chemistry[i].cells = saved->profile[i].cells;
        profiles->chemistry[i].mode = saved->profile[i].mode;
        profiles->chemistry[i].charge_current_ma =
            saved->profile[i].charge_current_ma;
        profiles->chemistry[i].discharge_current_ma =
            saved->profile[i].discharge_current_ma;
        profiles->chemistry[i].charge_target_mv =
            saved->profile[i].charge_target_mv;
        profiles->chemistry[i].storage_target_mv =
            saved->profile[i].storage_target_mv;
        profiles->chemistry[i].discharge_target_mv =
            saved->profile[i].discharge_target_mv;
    }
}

bool settings_binding_global_change(const GlobalSettings *global,
                                    GlobalSettingId id,
                                    unsigned *key, int32_t *value)
{
    if (!global || !key || !value) return false;
    switch (id) {
    case GLOBAL_SETTING_LANGUAGE:
        *key = SETTINGS_KEY_LANGUAGE; *value = (int32_t)global->language; break;
    case GLOBAL_SETTING_SAFETY_TIMER:
        *key = SETTINGS_KEY_SAFETY_TIMER_MIN;
        *value = (int32_t)global->safety_timer_min; break;
    case GLOBAL_SETTING_CAPACITY_LIMIT:
        *key = SETTINGS_KEY_CAPACITY_LIMIT_MAH;
        *value = (int32_t)global->capacity_limit_mah; break;
    case GLOBAL_SETTING_TRICKLE_CHARGE:
        *key = SETTINGS_KEY_TRICKLE_CHARGE;
        *value = global->trickle_charge ? 1 : 0; break;
    case GLOBAL_SETTING_HOLDING_VOLTAGE:
        *key = SETTINGS_KEY_HOLDING_VOLTAGE;
        *value = global->holding_voltage ? 1 : 0; break;
    case GLOBAL_SETTING_MIN_INPUT_VOLTAGE:
        *key = SETTINGS_KEY_MIN_INPUT_MV;
        *value = (int32_t)global->min_input_mv; break;
    case GLOBAL_SETTING_MAX_INPUT_POWER:
        *key = SETTINGS_KEY_MAX_INPUT_POWER_W;
        *value = (int32_t)global->max_input_power_w; break;
    case GLOBAL_SETTING_INPUT_SOURCE:
        *key = SETTINGS_KEY_INPUT_SOURCE;
        *value = (int32_t)global->input_source; break;
    case GLOBAL_SETTING_COMPLETION_SIGNAL:
        *key = SETTINGS_KEY_COMPLETION_SIGNAL;
        *value = (int32_t)global->completion_signal; break;
    case GLOBAL_SETTING_MELODY_LEVEL:
        *key = SETTINGS_KEY_MELODY_LEVEL;
        *value = (int32_t)global->melody_level; break;
    case GLOBAL_SETTING_WARNING:
        *key = SETTINGS_KEY_WARNING_ENABLED;
        *value = global->warning_enabled ? 1 : 0; break;
    case GLOBAL_SETTING_SETTING_COUNT:
        return false;
    default:
        return false;
    }
    return true;
}

bool settings_binding_profile_change(const ProfileChange *change,
                                     unsigned *key, int32_t *value)
{
    if (!change || !key || !value) return false;
    unsigned shared_key = 0u;
    switch (change->field) {
    case PROFILE_SELECTED_CHEMISTRY:
        shared_key = SETTINGS_KEY_SELECTED_CHEMISTRY;
        break;
    case PROFILE_CYCLE_COUNT:
        shared_key = SETTINGS_KEY_CYCLE_COUNT;
        break;
    case PROFILE_CYCLE_REST:
        shared_key = SETTINGS_KEY_CYCLE_REST_MIN;
        break;
    case PROFILE_DC_VOLTAGE:
        shared_key = SETTINGS_KEY_DC_VOLTAGE_MV;
        break;
    case PROFILE_DC_CURRENT:
        shared_key = SETTINGS_KEY_DC_CURRENT_MA;
        break;
    default:
        break;
    }
    if (shared_key) {
        *key = shared_key;
        *value = change->value;
        return true;
    }
    if ((unsigned)change->chemistry >= SETTINGS_STORE_PROFILE_COUNT)
        return false;
    SettingsStoreProfileField field;
    switch (change->field) {
    case PROFILE_CELLS: field = SETTINGS_PROFILE_CELLS; break;
    case PROFILE_MODE: field = SETTINGS_PROFILE_MODE; break;
    case PROFILE_CHARGE_CURRENT:
        field = SETTINGS_PROFILE_CHARGE_CURRENT_MA; break;
    case PROFILE_DISCHARGE_CURRENT:
        field = SETTINGS_PROFILE_DISCHARGE_CURRENT_MA; break;
    case PROFILE_CHARGE_TARGET:
        field = SETTINGS_PROFILE_CHARGE_TARGET_MV; break;
    case PROFILE_STORAGE_TARGET:
        field = SETTINGS_PROFILE_STORAGE_TARGET_MV; break;
    case PROFILE_DISCHARGE_TARGET:
        field = SETTINGS_PROFILE_DISCHARGE_TARGET_MV; break;
    default:
        return false;
    }
    *key = settings_store_profile_key((unsigned)change->chemistry, field);
    *value = change->value;
    return true;
}

bool settings_binding_save_profile_change(const ProfileChange *change)
{
    unsigned key;
    int32_t value;
    return settings_binding_profile_change(change, &key, &value) &&
           settings_store_save_value(key, value);
}

bool settings_binding_save_run_currents(ProgramScreen *screen,
                                        uint16_t charge_ma, uint16_t discharge_ma)
{
    const uint16_t currents[] = {charge_ma, discharge_ma};
    const unsigned displayed = screen->mode == PROGRAM_MODE_DISCHARGE ? 1u : 0u;
    bool saved = true;
    for (unsigned i = 0u; i < 2u; ++i) {
        if (!currents[i]) continue;
        const ProfileChange change = {
            .field = i == 0u ? PROFILE_CHARGE_CURRENT : PROFILE_DISCHARGE_CURRENT,
            .chemistry = screen->chemistry,
            .value = currents[i]
        };
        if (!settings_binding_save_profile_change(&change)) {
            saved = false;
            continue;
        }
        screen->currents[screen->chemistry][i] = currents[i];
        if (i == displayed) screen->current_ma = currents[i];
    }
    return saved;
}
