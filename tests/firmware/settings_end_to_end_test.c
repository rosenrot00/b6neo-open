#include "settings_binding.h"
#include "settings_flash.h"
#include "settings_journal.h"
#include "settings_store.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Simulate the previous settings layout and the two journal pages. */
static uint8_t migration_page[2048];
static uint16_t journal[SETTINGS_FLASH_PAGE_BYTES];
static unsigned writes;

const uint8_t *settings_store_test_page(uint32_t base)
{
    assert(base == SETTINGS_FLASH_PAGE_BASE || base == SETTINGS_FLASH_SECOND_PAGE_BASE);
    return (const uint8_t *)(journal + (base - SETTINGS_FLASH_SECOND_PAGE_BASE) / 2u);
}

uint8_t settings_store_test_migration_byte(uint32_t address)
{
    assert(address >= 0x0807F000u && address < 0x0807F800u);
    return migration_page[address - 0x0807F000u];
}

bool settings_flash_read_halfword(uint32_t address, uint16_t *value)
{
    if (!value || address < SETTINGS_FLASH_SECOND_PAGE_BASE ||
        address >= SETTINGS_FLASH_PAGE_END || (address & 1u)) return false;
    *value = journal[(address - SETTINGS_FLASH_SECOND_PAGE_BASE) / 2u];
    return true;
}

bool settings_flash_program_halfword(uint32_t address, uint16_t value)
{
    uint16_t before;
    if (!settings_flash_read_halfword(address, &before) ||
        before != UINT16_MAX || value == UINT16_MAX) return false;
    journal[(address - SETTINGS_FLASH_SECOND_PAGE_BASE) / 2u] = value;
    ++writes;
    return true;
}

bool settings_flash_page_is_blank(uint32_t base)
{
    const uint8_t *page = settings_store_test_page(base);
    for (size_t i = 0; i < SETTINGS_FLASH_PAGE_BYTES; ++i)
        if (page[i] != UINT8_MAX) return false;
    return true;
}

bool settings_flash_erase_page(uint32_t base)
{
    (void)base;
    /* The complete flow fits in one page. */
    assert(false);
    return false;
}

static void seed_migration_u16(uint32_t address, uint16_t value)
{
    assert(address >= 0x0807F000u && address + 1u < 0x0807F800u);
    migration_page[address - 0x0807F000u] = (uint8_t)value;
    migration_page[address + 1u - 0x0807F000u] = (uint8_t)(value >> 8);
}

static void seed_migration_settings(void)
{
    memset(migration_page, 0xFF, sizeof(migration_page));
    memset(journal, 0xFF, sizeof(journal));
    writes = 0u;
    migration_page[0x200u] = 3u;       /* German language ID in the migration record. */
    migration_page[0x208u] = 1u;       /* Key sound set to Low. */
    migration_page[0x218u] = 2u;       /* Backlight set to High. */
    migration_page[0x002u] = 4u;       /* Last chemistry: NiMH. */
    migration_page[0x004u + 4u] = 7u;  /* NiMH cells. */
    migration_page[0x00Cu + 4u] = 0u;  /* NiMH Charge profile. */
    migration_page[0x014u] = 3u;       /* Shared cycle count. */
    migration_page[0x019u] = 42u;      /* Shared cycle rest in minutes. */
    seed_migration_u16(0x0807F01Eu + 8u, 3200u);
    seed_migration_u16(0x0807F05Au, 7u); /* UI value is -7 mV. */
    seed_migration_u16(0x0807F078u, 2800u);
    seed_migration_u16(0x0807F07Au, 12400u);
}

static void seed_v1_display_record(void)
{
    SettingsJournalWrite v1;
    assert(settings_journal_plan_one(settings_store_test_page(SETTINGS_FLASH_PAGE_BASE),
                                     SETTINGS_FLASH_PAGE_BYTES, 0u, 3u,
                                     &v1) == SETTINGS_JOURNAL_READY);
    assert(v1.slot_index == 0u);
    for (unsigned i = 0u; i < SETTINGS_JOURNAL_WORDS; ++i)
        if (v1.words[i] != UINT16_MAX)
            assert(settings_flash_program_halfword(
                SETTINGS_FLASH_PAGE_BASE + 2u * i, v1.words[i]));
}

static void load_ui(GlobalSettings *global, ProgramScreenProfiles *profiles,
                    ProgramScreen *demo)
{
    SettingsStoreSnapshot snapshot;
    settings_store_load_all(&snapshot);
    settings_binding_load(&snapshot, global, profiles);
    program_screen_init(demo);
    assert(program_screen_apply_profiles(demo, profiles));
}

static void save_confirmed_change(ProgramScreen *demo)
{
    ProfileChange change;
    assert(program_screen_take_profile_change(demo, &change));
    assert(settings_binding_save_profile_change(&change));
    assert(!program_screen_take_profile_change(demo, &change));
}

int main(void)
{
    seed_migration_settings();
    seed_v1_display_record();
    GlobalSettings global;
    ProgramScreenProfiles profiles;
    ProgramScreen demo;
    load_ui(&global, &profiles, &demo);
    assert(global.language == 3u);
    assert(profiles.selected_chemistry == BATTERY_CHEM_NIMH);
    assert(profiles.chemistry[BATTERY_CHEM_NIMH].charge_target_mv == -7);
    assert(demo.chemistry == BATTERY_CHEM_NIMH && demo.cells == 7u);
    assert(demo.target_mv == -7 && demo.current_ma == 3200u);
    SettingsStoreSnapshot snapshot;
    settings_store_load_all(&snapshot);
    assert(snapshot.display.backlight == 0u &&
           snapshot.display.key_sound == 3u); /* The journal takes precedence over migration data. */
    assert(global.melody_level == 2u);
    SettingsState melody_menu;
    settings_open_with_global(&melody_menu, snapshot.display.backlight,
                              snapshot.display.key_sound, &global);
    while (melody_menu.selected > SETTINGS_ROW_MELODY)
        (void)settings_key(&melody_menu, KEY_PLUS);
    assert(settings_key(&melody_menu, KEY_ENTER).kind == SETTINGS_NO_ACTION);
    (void)settings_key(&melody_menu, KEY_MINUS);
    (void)settings_key(&melody_menu, KEY_MINUS);
    (void)settings_key(&melody_menu, KEY_MINUS);
    assert(melody_menu.global_draft == 0u && melody_menu.global.melody_level == 2u);
    SettingsAction melody = settings_key(&melody_menu, KEY_ENTER);
    unsigned melody_key;
    int32_t melody_value;
    assert(melody.kind == SETTINGS_GLOBAL_SELECTED &&
           melody.level == GLOBAL_SETTING_MELODY_LEVEL);
    assert(settings_binding_global_change(&melody_menu.global,
        (GlobalSettingId)melody.level, &melody_key, &melody_value));
    assert(settings_store_save_value(melody_key, melody_value));
    settings_store_load_all(&snapshot);
    assert(snapshot.global.melody_level == 0u && snapshot.display.key_sound == 3u);

    /* Draft change must not be stored; ENTER confirms one journal entry. */
    for (unsigned i = 0u; i < 3u; ++i) program_screen_key(&demo, KEY_PLUS);
    assert(demo.focus == PROGRAM_FIELD_CELLS);
    program_screen_key(&demo, KEY_ENTER);
    assert(demo.editing);
    program_screen_key(&demo, KEY_PLUS);
    assert(demo.draft == 8 && demo.cells == 7u);
    ProfileChange change;
    assert(!program_screen_take_profile_change(&demo, &change));
    program_screen_key(&demo, KEY_ENTER);
    assert(!demo.editing && demo.cells == 8u);
    save_confirmed_change(&demo);

    ProgramScreen rebooted;
    load_ui(&global, &profiles, &rebooted);
    assert(rebooted.cells == 8u && rebooted.target_mv == -7);
    assert(profiles.chemistry[BATTERY_CHEM_NIMH].charge_current_ma == 3200u);

    /* A confirmed chemistry switch is persisted as a separate field. */
    for (unsigned i = 0u; i < 4u; ++i) program_screen_key(&rebooted, KEY_PLUS);
    assert(rebooted.focus == PROGRAM_FIELD_CHEMISTRY);
    program_screen_key(&rebooted, KEY_ENTER);
    program_screen_key(&rebooted, KEY_MINUS); /* NiMH -> NiCd. */
    program_screen_key(&rebooted, KEY_ENTER);
    assert(rebooted.chemistry == BATTERY_CHEM_NICD);
    save_confirmed_change(&rebooted);

    ProgramScreen second_reboot;
    load_ui(&global, &profiles, &second_reboot);
    assert(second_reboot.chemistry == BATTERY_CHEM_NICD);
    assert(profiles.chemistry[BATTERY_CHEM_NIMH].cells == 8u);
    assert(profiles.chemistry[BATTERY_CHEM_NIMH].charge_target_mv == -7);
    for (unsigned i = 0u; i < 4u; ++i) program_screen_key(&second_reboot, KEY_PLUS);
    assert(second_reboot.focus == PROGRAM_FIELD_CHEMISTRY);
    program_screen_key(&second_reboot, KEY_ENTER);
    program_screen_key(&second_reboot, KEY_MINUS); /* NiCd -> Pb. */
    program_screen_key(&second_reboot, KEY_ENTER);
    assert(second_reboot.chemistry == BATTERY_CHEM_PB);
    save_confirmed_change(&second_reboot);
    second_reboot.focus = PROGRAM_FIELD_TARGET;
    program_screen_key(&second_reboot, KEY_ENTER);
    assert(second_reboot.draft == 2400);
    program_screen_key(&second_reboot, KEY_PLUS);
    program_screen_key(&second_reboot, KEY_ENTER);
    assert(second_reboot.target_mv == 2410);
    save_confirmed_change(&second_reboot);
    ProgramScreen lead_reboot;
    load_ui(&global, &profiles, &lead_reboot);
    assert(lead_reboot.chemistry == BATTERY_CHEM_PB &&
           lead_reboot.target_mv == 2410);
    /* Na-ion is available in the journal. The migration table contains seven
     * profiles. */
    lead_reboot.focus = PROGRAM_FIELD_CHEMISTRY;
    program_screen_key(&lead_reboot, KEY_ENTER);
    program_screen_key(&lead_reboot, KEY_MINUS); /* Pb -> NaIon. */
    program_screen_key(&lead_reboot, KEY_ENTER);
    assert(lead_reboot.chemistry == BATTERY_CHEM_NAION &&
           lead_reboot.target_mv == 3450);
    save_confirmed_change(&lead_reboot);
    lead_reboot.focus = PROGRAM_FIELD_TARGET;
    program_screen_key(&lead_reboot, KEY_ENTER);
    program_screen_key(&lead_reboot, KEY_PLUS);
    program_screen_key(&lead_reboot, KEY_ENTER);
    assert(lead_reboot.target_mv == 3460);
    save_confirmed_change(&lead_reboot);
    ProgramScreen sodium_reboot;
    load_ui(&global, &profiles, &sodium_reboot);
    assert(sodium_reboot.chemistry == BATTERY_CHEM_NAION &&
           sodium_reboot.target_mv == 3460 &&
           sodium_reboot.cells == 4u);
    sodium_reboot.focus = PROGRAM_FIELD_MODE;
    program_screen_key(&sodium_reboot, KEY_ENTER);
    for (unsigned i = 0u; i < 4u; ++i)
        program_screen_key(&sodium_reboot, KEY_MINUS);
    program_screen_key(&sodium_reboot, KEY_ENTER);
    assert(sodium_reboot.mode == PROGRAM_MODE_DISCHARGE);
    save_confirmed_change(&sodium_reboot);
    sodium_reboot.focus = PROGRAM_FIELD_TARGET;
    program_screen_key(&sodium_reboot, KEY_ENTER);
    program_screen_key(&sodium_reboot, KEY_MINUS); /* Enter the 1 V range at its minimum. */
    assert(sodium_reboot.draft == 1500);
    program_screen_key(&sodium_reboot, KEY_ENTER);
    for (unsigned i = 0u; i < 3u; ++i)
        program_screen_key(&sodium_reboot, KEY_MINUS);
    program_screen_key(&sodium_reboot, KEY_ENTER);
    assert(sodium_reboot.target_mv == 1500);
    save_confirmed_change(&sodium_reboot);
    load_ui(&global, &profiles, &sodium_reboot);
    assert(sodium_reboot.mode == PROGRAM_MODE_DISCHARGE &&
           sodium_reboot.target_mv == 1500);
    sodium_reboot.focus = PROGRAM_FIELD_MODE;
    program_screen_key(&sodium_reboot, KEY_ENTER);
    program_screen_key(&sodium_reboot, KEY_PLUS);
    program_screen_key(&sodium_reboot, KEY_PLUS);
    program_screen_key(&sodium_reboot, KEY_ENTER);
    assert(sodium_reboot.mode == PROGRAM_MODE_BALANCE_ONLY);
    save_confirmed_change(&sodium_reboot);
    load_ui(&global, &profiles, &sodium_reboot);
    assert(sodium_reboot.mode == PROGRAM_MODE_BALANCE_ONLY);

    assert(profiles.cycle_count == 3u && profiles.cycle_rest_min == 42u);
    profiles.selected_chemistry = BATTERY_CHEM_NIMH;
    profiles.chemistry[BATTERY_CHEM_NIMH].mode = PROGRAM_MODE_CYCLE_DC;
    ProgramScreen cycle;
    program_screen_init(&cycle);
    assert(program_screen_apply_profiles(&cycle, &profiles));
    assert(cycle.focus == PROGRAM_EXTRA_FIELD_LIMITS);
    program_screen_key(&cycle, KEY_MINUS);
    assert(cycle.focus == PROGRAM_EXTRA_FIELD_CYCLE_COUNT);
    program_screen_key(&cycle, KEY_ENTER);
    program_screen_key(&cycle, KEY_PLUS);
    program_screen_key(&cycle, KEY_ENTER);
    save_confirmed_change(&cycle);
    program_screen_key(&cycle, KEY_MINUS);
    assert(cycle.focus == PROGRAM_EXTRA_FIELD_CYCLE_REST);
    program_screen_key(&cycle, KEY_ENTER);
    program_screen_key_with_repeat(&cycle, KEY_PLUS, true);
    program_screen_key(&cycle, KEY_ENTER);
    save_confirmed_change(&cycle);
    load_ui(&global, &profiles, &cycle);
    assert(profiles.cycle_count == 4u && profiles.cycle_rest_min == 52u);

    assert(cycle.dc_voltage_mv == 12400u && cycle.dc_current_ma == 2800u);
    cycle.focus = PROGRAM_FIELD_CHEMISTRY;
    assert(cycle.chemistry == BATTERY_CHEM_NAION);
    program_screen_key(&cycle, KEY_ENTER);
    program_screen_key(&cycle, KEY_MINUS); /* NaIon -> DC Power. */
    program_screen_key(&cycle, KEY_ENTER);
    assert(cycle.dc_power_selected);
    assert(cycle.focus == PROGRAM_EXTRA_FIELD_DC_VOLTAGE);
    program_screen_key(&cycle, KEY_ENTER);
    program_screen_key(&cycle, KEY_ENTER);
    program_screen_key(&cycle, KEY_PLUS);
    program_screen_key(&cycle, KEY_ENTER);
    save_confirmed_change(&cycle);
    program_screen_key(&cycle, KEY_MINUS);
    assert(cycle.focus == PROGRAM_EXTRA_FIELD_DC_CURRENT);
    program_screen_key(&cycle, KEY_ENTER);
    program_screen_key(&cycle, KEY_ENTER);
    program_screen_key(&cycle, KEY_MINUS);
    program_screen_key(&cycle, KEY_ENTER);
    save_confirmed_change(&cycle);
    load_ui(&global, &profiles, &cycle);
    assert(cycle.dc_voltage_mv == 12500u && cycle.dc_current_ma == 2700u);
    assert(!cycle.dc_power_selected && cycle.chemistry == BATTERY_CHEM_NAION);

    /* A discharge-only run updates its next starting current. */
    profiles.chemistry[BATTERY_CHEM_NAION].mode = PROGRAM_MODE_DISCHARGE;
    assert(program_screen_apply_profiles(&cycle, &profiles));
    const uint16_t sodium_charge_ma = cycle.currents[BATTERY_CHEM_NAION][0];
    assert(settings_binding_save_run_currents(&cycle, 0u, 900u));
    assert(cycle.current_ma == 900u);
    load_ui(&global, &profiles, &cycle);
    assert(profiles.chemistry[BATTERY_CHEM_NAION].discharge_current_ma == 900u);
    assert(profiles.chemistry[BATTERY_CHEM_NAION].charge_current_ma == sodium_charge_ma);

    /* With two directions in a single run, both settings survive a reboot. */
    profiles.selected_chemistry = BATTERY_CHEM_NIMH;
    profiles.chemistry[BATTERY_CHEM_NIMH].mode = PROGRAM_MODE_CYCLE_CD;
    assert(program_screen_apply_profiles(&cycle, &profiles));
    assert(settings_binding_save_run_currents(&cycle, 1200u, 700u));
    assert(cycle.current_ma == 1200u);
    assert(!settings_binding_save_run_currents(&cycle, 125u, 0u));
    assert(cycle.current_ma == 1200u);
    load_ui(&global, &profiles, &cycle);
    assert(profiles.chemistry[BATTERY_CHEM_NIMH].charge_current_ma == 1200u);
    assert(profiles.chemistry[BATTERY_CHEM_NIMH].discharge_current_ma == 700u);
    assert(profiles.chemistry[BATTERY_CHEM_NAION].discharge_current_ma == 900u);

    settings_store_load_all(&snapshot);
    assert(snapshot.display.backlight == 0u &&
           snapshot.display.key_sound == 3u);
    assert(writes > 0u);
    puts("settings_end_to_end_test: ok");
    return 0;
}
