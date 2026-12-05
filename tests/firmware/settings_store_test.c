#include "settings_store.h"
#include "settings_flash.h"
#include "settings_journal.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

static uint16_t page[SETTINGS_FLASH_PAGE_BYTES / 2u];
static uint8_t migration_profiles[2048], migration_settings[2048];
static unsigned writes, fail_at_write, erases;

const uint8_t *settings_store_test_page(void)
{ return (const uint8_t *)page; }

uint8_t settings_store_test_migration_byte(uint32_t address)
{
    assert(address >= 0x0807F000u && address < 0x0807F800u);
    return address < 0x0807F200u ?
        migration_profiles[address - 0x0807F000u] :
        migration_settings[address - 0x0807F200u];
}

bool settings_flash_read_halfword(uint32_t address, uint16_t *value)
{
    if (!value || address < SETTINGS_FLASH_PAGE_BASE ||
        address >= SETTINGS_FLASH_PAGE_END || (address & 1u)) return false;
    *value = page[(address - SETTINGS_FLASH_PAGE_BASE) / 2u];
    return true;
}

bool settings_flash_program_halfword(uint32_t address, uint16_t value)
{
    uint16_t current;
    if (!settings_flash_read_halfword(address, &current) ||
        current != UINT16_MAX || value == UINT16_MAX) return false;
    ++writes;
    if (writes == fail_at_write) return false;
    page[(address - SETTINGS_FLASH_PAGE_BASE) / 2u] = value;
    return true;
}

bool settings_flash_erase_page(void)
{
    ++erases;
    for (unsigned i = 0u; i < SETTINGS_FLASH_PAGE_BYTES / 2u; ++i)
        page[i] = UINT16_MAX;
    return true;
}

static void reset(void)
{
    for (unsigned i = 0u; i < SETTINGS_FLASH_PAGE_BYTES / 2u; ++i)
        page[i] = UINT16_MAX;
    for (unsigned i = 0u; i < 2048u; ++i) {
        migration_profiles[i] = UINT8_MAX;
        migration_settings[i] = UINT8_MAX;
    }
    migration_settings[8u] = 1u;
    migration_settings[24u] = 2u;
    writes = 0u;
    erases = 0u;
    fail_at_write = 0u;
}

static void seed_migration_u16(uint32_t address, uint16_t value)
{
    uint8_t *base = address < 0x0807F200u ?
        migration_profiles : migration_settings;
    uint32_t origin = address < 0x0807F200u ?
        0x0807F000u : 0x0807F200u;
    base[address - origin] = (uint8_t)value;
    base[address - origin + 1u] = (uint8_t)(value >> 8);
}

static void seed_migration_u32(uint32_t address, uint32_t value)
{
    seed_migration_u16(address, (uint16_t)value);
    seed_migration_u16(address + 2u, (uint16_t)(value >> 16));
}

static void test_settings_migration(void)
{
    reset();
    migration_settings[0u] = 3u; /* German */
    seed_migration_u32(0x0807F204u, 150u);
    migration_settings[9u] = 1u;
    migration_settings[10u] = 1u;
    migration_settings[11u] = 100u;
    migration_settings[12u] = 1u;
    seed_migration_u16(0x0807F20Eu, 12000u);
    seed_migration_u16(0x0807F210u, 240u);
    seed_migration_u32(0x0807F214u, 11000u);
    migration_settings[28u] = 1u;
    migration_settings[32u] = 1u;
    migration_settings[33u] = 1u;
    migration_profiles[2u] = 4u; /* NiMH last selected */
    migration_profiles[4u + 4u] = 6u;
    migration_profiles[12u + 4u] = 0u; /* NiMH Charge */
    seed_migration_u16(0x0807F01Cu, 50u);
    migration_profiles[20u] = 2u;
    migration_profiles[25u] = 25u;
    seed_migration_u16(0x0807F01Eu + 8u, 3200u);
    seed_migration_u16(0x0807F05Au, 7u); /* NiMH -7 mV, not +7 mV */
    seed_migration_u16(0x0807F078u, 4200u);
    seed_migration_u16(0x0807F07Au, 12000u);

    SettingsStoreSnapshot all;
    settings_store_load_all(&all);
    assert(all.display.backlight == 2u && all.display.key_sound == 1u);
    assert(all.global.language == 3u && all.global.max_input_power_w == 150u);
    assert(all.global.capacity_limit_mah == 12000u);
    assert(all.global.safety_timer_min == 240u);
    assert(all.global.trickle_charge && all.global.holding_voltage);
    assert(all.global.min_input_mv == 11000u);
    assert(all.global.completion_signal == 1u && all.global.input_source == 1u);
    assert(all.global.temp_cutoff_c == 50u && all.global.cycle_count == 2u);
    assert(all.global.cycle_rest_min == 25u);
    assert(all.global.dc_current_ma == 4200u &&
           all.global.dc_voltage_mv == 12000u);
    assert(all.selected_chemistry == 4u);
    assert(all.profile[4].cells == 6u && all.profile[4].mode == 1u);
    assert(all.profile[4].charge_current_ma == 3200u);
    assert(all.profile[4].charge_target_mv == -7);
    SettingsJournalWrite v1;
    assert(settings_journal_plan_one((const uint8_t *)page,
                                    SETTINGS_FLASH_PAGE_BYTES, 0u, 3u,
                                    &v1) == SETTINGS_JOURNAL_READY);
    for (unsigned i = 0u; i < SETTINGS_JOURNAL_WORDS; ++i)
        if (v1.words[i] != UINT16_MAX)
            assert(settings_flash_program_halfword(
                SETTINGS_FLASH_PAGE_BASE + 2u*i, v1.words[i]));
    settings_store_load_all(&all);
    assert(all.display.backlight == 0u && all.display.key_sound == 3u);
    assert(settings_store_save_value(SETTINGS_KEY_WARNING_ENABLED, 0));
    assert(settings_store_save_value(
        settings_store_profile_key(4u, SETTINGS_PROFILE_CHARGE_TARGET_MV),
        -8));
    settings_store_load_all(&all);
    assert(all.display.backlight == 0u && all.display.key_sound == 3u);
    assert(all.global.warning_enabled == 0u);
    assert(all.profile[4].charge_target_mv == -8);
    assert(settings_store_save_value(SETTINGS_KEY_BACKLIGHT, 1));
    settings_store_load_all(&all);
    assert(all.display.backlight == 1u && all.display.key_sound == 3u);
    unsigned before = writes;
    assert(settings_store_save_value(SETTINGS_KEY_BACKLIGHT, 1));
    assert(writes == before);
    assert(!settings_store_save_value(SETTINGS_KEY_DC_VOLTAGE_MV, 28000));
    assert(writes == before);
}

static void test_factory_reset(void)
{
    reset();
    migration_settings[0u] = 3u;
    assert(settings_store_save_value(SETTINGS_KEY_LANGUAGE, 4));
    assert(settings_store_save_value(SETTINGS_KEY_HOLDING_VOLTAGE, 1));
    assert(settings_store_save_value(settings_store_profile_key(
        0u, SETTINGS_PROFILE_CELLS), 6));

    fail_at_write = writes + 3u;
    assert(!settings_store_reset());
    SettingsStoreSnapshot s;
    settings_store_load_all(&s);
    assert(s.global.language == 4u && s.profile[0].cells == 6u);
    fail_at_write = 0u;
    assert(settings_store_reset() && erases == 0u);
    settings_store_load_all(&s);
    assert(s.global.language == 0u && s.profile[0].cells == 4u);
    assert(!s.global.holding_voltage && s.display.backlight == 1u);
    assert(migration_settings[0u] == 3u);
    assert(settings_store_save_value(SETTINGS_KEY_LANGUAGE, 1));
    settings_store_load_all(&s);
    assert(s.global.language == 1u && s.profile[0].cells == 4u);

    reset();
    fail_at_write = 2u; /* Reset interrupted after writing the first halfword. */
    assert(!settings_store_reset());
    fail_at_write = 0u;
    assert(settings_store_reset());
    settings_store_load_all(&s);
    assert(s.display.backlight == 1u && s.display.key_sound == 2u);

    reset();
    for (unsigned i = 0u; i < SETTINGS_FLASH_PAGE_BYTES / SETTINGS_JOURNAL_RECORD_BYTES; ++i)
        assert(settings_store_save_value(SETTINGS_KEY_LANGUAGE, (int32_t)(1u + i % 2u)));
    assert(settings_store_reset() && erases == 1u);
    settings_store_load_all(&s);
    assert(s.global.language == 0u);
    assert(settings_store_save_value(SETTINGS_KEY_LANGUAGE, 2));
    settings_store_load_all(&s);
    assert(s.global.language == 2u);

    reset();
    page[0] = 0x1234u;
    assert(!settings_store_reset() && erases == 0u && writes == 0u);
}

int main(void)
{
    test_factory_reset();
    reset();
    DisplaySettings settings;
    settings_store_load(&settings);
    assert(settings.backlight == 2u && settings.key_sound == 1u);

    DisplaySettings changed = {0u, 3u};
    assert(settings_store_save(&changed));
    assert(writes > 0u);
    unsigned writes_after_first = writes;
    assert(settings_store_save(&changed));
    assert(writes == writes_after_first);
    settings_store_load(&settings);
    assert(settings.backlight == 0u && settings.key_sound == 3u);

    DisplaySettings later = {1u, 0u};
    fail_at_write = writes + 3u; /* Torn second record before commit. */
    assert(!settings_store_save(&later));
    settings_store_load(&settings);
    assert(settings.backlight == 0u && settings.key_sound == 3u);
    fail_at_write = 0u;
    assert(settings_store_save(&later));
    settings_store_load(&settings);
    assert(settings.backlight == 1u && settings.key_sound == 0u);

    reset();
    page[0] = 0x1234u; /* Foreign data: no write is allowed. */
    settings_store_load(&settings);
    assert(settings.backlight == 2u && settings.key_sound == 1u);
    assert(!settings_store_save(&changed));
    assert(writes == 0u);

    reset();
    migration_settings[8u] = migration_settings[24u] = UINT8_MAX;
    settings_store_load(&settings);
    assert(settings.backlight == 1u && settings.key_sound == 2u);
    test_settings_migration();
    reset();
    for (unsigned chemistry = 0u; chemistry < 4u; ++chemistry)
        assert(settings_store_save_value(settings_store_profile_key(
            chemistry, SETTINGS_PROFILE_CHARGE_CURRENT_MA), 100));
    SettingsStoreSnapshot saved;
    settings_store_load_all(&saved);
    for (unsigned chemistry = 0u; chemistry < 4u; ++chemistry)
        assert(saved.profile[chemistry].charge_current_ma == 100u);
    assert(!settings_store_save_value(settings_store_profile_key(
        4u, SETTINGS_PROFILE_CHARGE_CURRENT_MA), 100));
    puts("settings_store_test: ok");
    return 0;
}
