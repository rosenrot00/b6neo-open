#include "settings_page.h"

#include <assert.h>

static SettingsAction key(SettingsState *state, Key pressed)
{ return settings_key(state, pressed); }

static void test_exit_keys(void)
{
    SettingsState state;
    settings_open_with_sound(&state, 1u, 2u);
    assert(state.selected == SETTINGS_ROW_FACTORY_RESET);
    assert(settings_key_with_repeat(&state, KEY_MINUS, true).kind == SETTINGS_NO_ACTION);
    assert(key(&state, KEY_MINUS).kind == SETTINGS_EXIT);
    assert(state.selected == SETTINGS_ROW_FACTORY_RESET);
}

static void test_update_confirmation_and_failures(void)
{
    SettingsState state;
    settings_open_with_sound(&state, 1u, 2u);
    assert(settings_hold_action(&state) == SETTINGS_FACTORY_RESET);
    assert(key(&state, KEY_ENTER).kind == SETTINGS_NO_ACTION);
    assert(settings_long_enter(&state).kind == SETTINGS_FACTORY_RESET);
    assert(key(&state, KEY_PLUS).kind == SETTINGS_NO_ACTION);
    assert(state.selected == SETTINGS_ROW_UPGRADE);
    assert(settings_hold_action(&state) == SETTINGS_SYSTEM_UPGRADE);
    assert(key(&state, KEY_ENTER).kind == SETTINGS_NO_ACTION);
    assert(settings_long_enter(&state).kind == SETTINGS_SYSTEM_UPGRADE);
    settings_update_battery_present(&state);
    assert(state.update_error && state.update_battery_present &&
           !state.confirming_update);
    assert(key(&state, KEY_ENTER).kind == SETTINGS_NO_ACTION);
    assert(!state.update_error && !state.update_battery_present);
    settings_update_failed(&state);
    assert(settings_hold_action(&state) == SETTINGS_NO_ACTION);
    assert(state.update_error && !state.update_battery_present);
    assert(settings_long_enter(&state).kind == SETTINGS_NO_ACTION);
    assert(!state.update_error);
    settings_update_confirm_unplugged(&state);
    assert(key(&state, KEY_PLUS).kind == SETTINGS_NO_ACTION);
    assert(state.confirming_update);
    assert(settings_long_enter(&state).kind == SETTINGS_NO_ACTION);
    assert(!state.confirming_update);
    settings_update_confirm_unplugged(&state);
    assert(state.confirming_update);
    assert(key(&state, KEY_MINUS).kind == SETTINGS_NO_ACTION);
    assert(state.confirming_update);
    assert(settings_long_enter(&state).kind == SETTINGS_NO_ACTION);
    assert(!state.confirming_update);
}

int main(void)
{
    test_exit_keys();
    test_update_confirmation_and_failures();
    return 0;
}
