#include "settings_store.h"
#include "settings_flash.h"
#include "settings_journal.h"
#include "lithium_logic.h"
#include "../ui/charger_ui.h"
#include "../ui/naion_profile.h"

#include <stddef.h>
#include <stdint.h>

enum { MIGRATION_PROFILE_BASE = 0x0807F000u,
       MIGRATION_SETTINGS_BASE = 0x0807F200u,
       LEGACY_RESET_KEY = 20u,
       PAGE_GENERATION_KEY = 0xFFFEu,
       PROFILE_KEY_END = SETTINGS_KEY_PROFILE_BASE +
           SETTINGS_STORE_PROFILE_COUNT * SETTINGS_STORE_PROFILE_STRIDE,
       RECORD_COUNT = SETTINGS_FLASH_PAGE_BYTES / SETTINGS_JOURNAL_RECORD_BYTES };

_Static_assert(PROFILE_KEY_END - SETTINGS_KEY_LANGUAGE + 1u < RECORD_COUNT,
               "A settings snapshot must leave room for an append");
_Static_assert(PROFILE_KEY_END < PAGE_GENERATION_KEY,
               "The page generation key is reserved");

#ifdef SETTINGS_STORE_TEST
extern const uint8_t *settings_store_test_page(uint32_t base);
extern uint8_t settings_store_test_migration_byte(uint32_t address);
static const uint8_t *page_bytes(uint32_t base)
{ return settings_store_test_page(base); }
static uint8_t read_migration_byte(uint32_t address)
{ return settings_store_test_migration_byte(address); }
#else
static const uint8_t *page_bytes(uint32_t base)
{ return (const uint8_t *)(uintptr_t)base; }
static uint8_t read_migration_byte(uint32_t address)
{ return *(volatile const uint8_t *)(uintptr_t)address; }
#endif

static uint16_t read_migration_u16(uint32_t address)
{
    return (uint16_t)((uint16_t)read_migration_byte(address) |
                      ((uint16_t)read_migration_byte(address + 1u) << 8));
}

static uint32_t read_migration_u32(uint32_t address)
{
    return (uint32_t)read_migration_u16(address) |
           ((uint32_t)read_migration_u16(address + 2u) << 16);
}

static bool profile_valid(unsigned chem, unsigned field, int32_t value)
{
    static const int16_t ranges[SETTINGS_STORE_PROFILE_COUNT][3][2] = {
        {{4150,4250},{3750,3900},{3000,3400}},
        {{4050,4250},{3700,3850},{2900,3300}},
        {{3580,3700},{3250,3400},{2600,3000}},
        {{4250,4500},{3850,3950},{3100,3500}},
        [LITHIUM_NAION] = {{3200,3950},{3000,3300},
                           {NAION_DISCHARGE_MIN_MV, NAION_DISCHARGE_MAX_MV}}
    };
    if (chem >= SETTINGS_STORE_PROFILE_COUNT || field > 6u) return false;
    if (field == SETTINGS_PROFILE_CELLS)
        return chem == 6u ? (value == 3 || value == 6) :
               (chem < 4u || chem == 7u) ? (value >= 1 && value <= 6) :
                           (value >= 1 && value <= 15);
    if (field == SETTINGS_PROFILE_MODE) {
        if (lithium_voltage_limits((LithiumChemistry)chem))
            return (value >= PROGRAM_MODE_BALANCE && value <= PROGRAM_MODE_DISCHARGE) ||
                   value == PROGRAM_MODE_BALANCE_ONLY;
        if (chem == BATTERY_CHEM_PB)
            return value == PROGRAM_MODE_DISCHARGE ||
                   (value >= PROGRAM_MODE_PB_NORMAL && value <= PROGRAM_MODE_PB_COLD);
        return value == PROGRAM_MODE_CHARGE || value == PROGRAM_MODE_DISCHARGE ||
               (value >= PROGRAM_MODE_REPEAK && value <= PROGRAM_MODE_CYCLE_DC);
    }
    if (field == SETTINGS_PROFILE_CHARGE_CURRENT_MA)
        return value >= lithium_min_charge_current_ma((LithiumChemistry)chem) &&
               value <= 10000 && value % 100 == 0;
    if (field == SETTINGS_PROFILE_DISCHARGE_CURRENT_MA)
        return value >= 100 && value <= 2000 && value % 100 == 0;
    if (chem < 4u || chem == 7u) {
        unsigned index = field == SETTINGS_PROFILE_CHARGE_TARGET_MV ? 0u :
                         field == SETTINGS_PROFILE_STORAGE_TARGET_MV ? 1u : 2u;
        int32_t step = index == 2u ? 100 : 10;
        int32_t min = ranges[chem][index][0];
        return value >= min && value <= ranges[chem][index][1] &&
               (value - min) % step == 0;
    }
    if (field == SETTINGS_PROFILE_STORAGE_TARGET_MV)
        return value == 0;
    if (chem < 6u) {
        if (field == SETTINGS_PROFILE_CHARGE_TARGET_MV)
            return value >= -12 && value <= -3;
        return value >= 600 && value <= 1000 && value % 100 == 0;
    }
    if (field == SETTINGS_PROFILE_CHARGE_TARGET_MV)
        return value >= 2300 && value <= 2750 && value % 10 == 0;
    return value >= 1800 && value <= 2000 && value % 100 == 0;
}

static bool value_valid(unsigned key, int32_t value)
{
    if (key >= SETTINGS_KEY_PROFILE_BASE) {
        unsigned offset = key - SETTINGS_KEY_PROFILE_BASE;
        return profile_valid(offset / SETTINGS_STORE_PROFILE_STRIDE,
                             offset % SETTINGS_STORE_PROFILE_STRIDE, value);
    }
    switch (key) {
    case SETTINGS_KEY_BACKLIGHT: return value >= 0 && value <= 2;
    case SETTINGS_KEY_SOUND:
    case SETTINGS_KEY_MELODY_LEVEL: return value >= 0 && value <= 3;
    case SETTINGS_KEY_LANGUAGE: return value >= 0 && value <= 5;
    case SETTINGS_KEY_SAFETY_TIMER_MIN: return value >= 0 && value <= 720;
    case SETTINGS_KEY_CAPACITY_LIMIT_MAH:
        return value == 0 || (value >= 100 && value <= 50000 &&
                              value % 100 == 0);
    case SETTINGS_KEY_TRICKLE_CHARGE:
    case SETTINGS_KEY_HOLDING_VOLTAGE:
    case SETTINGS_KEY_COMPLETION_SIGNAL:
    case SETTINGS_KEY_WARNING_ENABLED:
        return value == 0 || value == 1;
    case SETTINGS_KEY_MIN_INPUT_MV:
        return value >= 10000 && value <= 24000 && value % 100 == 0;
    case SETTINGS_KEY_MAX_INPUT_POWER_W:
        return value >= 100 && value <= 200 && (value - 100) % 5 == 0;
    case SETTINGS_KEY_INPUT_SOURCE: return value >= 0 && value <= 2;
    case SETTINGS_KEY_TEMP_CUTOFF_C: return value >= 40 && value <= 65;
    case SETTINGS_KEY_CYCLE_COUNT: return value >= 1 && value <= 5;
    case SETTINGS_KEY_CYCLE_REST_MIN: return value >= 10 && value <= 120;
    case SETTINGS_KEY_DC_VOLTAGE_MV:
        return value >= 5000 && value <= 27000 && value % 100 == 0;
    case SETTINGS_KEY_DC_CURRENT_MA:
        return value >= 1000 && value <= 10000 && value % 100 == 0;
    case SETTINGS_KEY_SELECTED_CHEMISTRY:
        return value >= 0 && value < SETTINGS_STORE_PROFILE_COUNT;
    case SETTINGS_KEY_DISPLAY_PAIR:
        return value >= 0 && value <= 0x302 &&
               (value & 0xFF) <= 2 && ((unsigned)value >> 8) <= 3;
    default: return false;
    }
}

static void defaults(SettingsStoreSnapshot *s)
{
    s->display = (DisplaySettings){1u, 2u};
    s->global = (SettingsStoreGlobals){
        .language = 0u, .safety_timer_min = 240u,
        .capacity_limit_mah = 12000u, .trickle_charge = 0u,
        .holding_voltage = 0u, .min_input_mv = 11000u,
        .max_input_power_w = 200u, .input_source = 0u,
        .completion_signal = 0u, .warning_enabled = 1u,
        .melody_level = 2u,
        .temp_cutoff_c = 50u, .cycle_count = 1u,
        .cycle_rest_min = 10u, .dc_voltage_mv = 5000u,
        .dc_current_ma = 1000u
    };
    s->selected_chemistry = 0u;
    static const int16_t targets[SETTINGS_STORE_PROFILE_COUNT][3] = {
        {4200,3850,3300},{4100,3800,3200},{3650,3300,2900},
        {4350,3900,3400},{-6,0,900},{-6,0,900},{2400,0,1900},
        {3450,3200,NAION_DISCHARGE_DEFAULT_MV}
    };
    for (unsigned i = 0u; i < SETTINGS_STORE_PROFILE_COUNT; ++i) {
        s->profile[i].cells = (i < 4u || i == 7u) ? 4u : 6u;
        s->profile[i].mode = (i < 4u || i == 7u) ? 0u : i < 6u ? 1u : 7u;
        s->profile[i].charge_current_ma = i == 7u ? 100u : 3000u;
        s->profile[i].discharge_current_ma = i == 7u ? 100u : 2000u;
        s->profile[i].charge_target_mv = targets[i][0];
        s->profile[i].storage_target_mv = targets[i][1];
        s->profile[i].discharge_target_mv = targets[i][2];
    }
}

static void apply(SettingsStoreSnapshot *s, unsigned key, int32_t value)
{
    if (!value_valid(key, value)) return;
    if (key >= SETTINGS_KEY_PROFILE_BASE) {
        unsigned offset = key - SETTINGS_KEY_PROFILE_BASE;
        SettingsStoreProfile *p = &s->profile[offset /
                                                SETTINGS_STORE_PROFILE_STRIDE];
        switch (offset % SETTINGS_STORE_PROFILE_STRIDE) {
        case SETTINGS_PROFILE_CELLS: p->cells = (uint8_t)value; break;
        case SETTINGS_PROFILE_MODE: p->mode = (uint8_t)value; break;
        case SETTINGS_PROFILE_CHARGE_CURRENT_MA:
            p->charge_current_ma = (uint16_t)value; break;
        case SETTINGS_PROFILE_DISCHARGE_CURRENT_MA:
            p->discharge_current_ma = (uint16_t)value; break;
        case SETTINGS_PROFILE_CHARGE_TARGET_MV:
            p->charge_target_mv = (int16_t)value; break;
        case SETTINGS_PROFILE_STORAGE_TARGET_MV:
            p->storage_target_mv = (int16_t)value; break;
        case SETTINGS_PROFILE_DISCHARGE_TARGET_MV:
            p->discharge_target_mv = (int16_t)value; break;
        default: break;
        }
        return;
    }
    switch (key) {
    case SETTINGS_KEY_BACKLIGHT: s->display.backlight = (uint8_t)value; break;
    case SETTINGS_KEY_SOUND: s->display.key_sound = (uint8_t)value; break;
    case SETTINGS_KEY_MELODY_LEVEL: s->global.melody_level = (uint8_t)value; break;
    case SETTINGS_KEY_LANGUAGE: s->global.language = (uint8_t)value; break;
    case SETTINGS_KEY_SAFETY_TIMER_MIN:
        s->global.safety_timer_min = (uint16_t)value; break;
    case SETTINGS_KEY_CAPACITY_LIMIT_MAH:
        s->global.capacity_limit_mah = (uint16_t)value; break;
    case SETTINGS_KEY_TRICKLE_CHARGE:
        s->global.trickle_charge = (uint8_t)value; break;
    case SETTINGS_KEY_HOLDING_VOLTAGE:
        s->global.holding_voltage = (uint8_t)value; break;
    case SETTINGS_KEY_MIN_INPUT_MV:
        s->global.min_input_mv = (uint16_t)value; break;
    case SETTINGS_KEY_MAX_INPUT_POWER_W:
        s->global.max_input_power_w = (uint16_t)value; break;
    case SETTINGS_KEY_INPUT_SOURCE:
        s->global.input_source = (uint8_t)value; break;
    case SETTINGS_KEY_COMPLETION_SIGNAL:
        s->global.completion_signal = (uint8_t)value; break;
    case SETTINGS_KEY_WARNING_ENABLED:
        s->global.warning_enabled = (uint8_t)value; break;
    case SETTINGS_KEY_TEMP_CUTOFF_C:
        s->global.temp_cutoff_c = (uint8_t)value; break;
    case SETTINGS_KEY_CYCLE_COUNT:
        s->global.cycle_count = (uint8_t)value; break;
    case SETTINGS_KEY_CYCLE_REST_MIN:
        s->global.cycle_rest_min = (uint8_t)value; break;
    case SETTINGS_KEY_DC_VOLTAGE_MV:
        s->global.dc_voltage_mv = (uint16_t)value; break;
    case SETTINGS_KEY_DC_CURRENT_MA:
        s->global.dc_current_ma = (uint16_t)value; break;
    case SETTINGS_KEY_SELECTED_CHEMISTRY:
        s->selected_chemistry = (uint8_t)value; break;
    case SETTINGS_KEY_DISPLAY_PAIR:
        s->display.backlight = (uint8_t)(value & 0xFF);
        s->display.key_sound = (uint8_t)((unsigned)value >> 8);
        break;
    default: break;
    }
}

static int32_t current_value(const SettingsStoreSnapshot *s, unsigned key)
{
    if (key >= SETTINGS_KEY_PROFILE_BASE) {
        unsigned offset = key - SETTINGS_KEY_PROFILE_BASE;
        const SettingsStoreProfile *p = &s->profile[offset /
                                                      SETTINGS_STORE_PROFILE_STRIDE];
        switch (offset % SETTINGS_STORE_PROFILE_STRIDE) {
        case SETTINGS_PROFILE_CELLS: return p->cells;
        case SETTINGS_PROFILE_MODE: return p->mode;
        case SETTINGS_PROFILE_CHARGE_CURRENT_MA: return p->charge_current_ma;
        case SETTINGS_PROFILE_DISCHARGE_CURRENT_MA:
            return p->discharge_current_ma;
        case SETTINGS_PROFILE_CHARGE_TARGET_MV: return p->charge_target_mv;
        case SETTINGS_PROFILE_STORAGE_TARGET_MV: return p->storage_target_mv;
        case SETTINGS_PROFILE_DISCHARGE_TARGET_MV: return p->discharge_target_mv;
        default: return 0;
        }
    }
    switch (key) {
    case SETTINGS_KEY_BACKLIGHT: return s->display.backlight;
    case SETTINGS_KEY_SOUND: return s->display.key_sound;
    case SETTINGS_KEY_MELODY_LEVEL: return s->global.melody_level;
    case SETTINGS_KEY_LANGUAGE: return s->global.language;
    case SETTINGS_KEY_SAFETY_TIMER_MIN: return s->global.safety_timer_min;
    case SETTINGS_KEY_CAPACITY_LIMIT_MAH: return s->global.capacity_limit_mah;
    case SETTINGS_KEY_TRICKLE_CHARGE: return s->global.trickle_charge;
    case SETTINGS_KEY_HOLDING_VOLTAGE: return s->global.holding_voltage;
    case SETTINGS_KEY_MIN_INPUT_MV: return s->global.min_input_mv;
    case SETTINGS_KEY_MAX_INPUT_POWER_W: return s->global.max_input_power_w;
    case SETTINGS_KEY_INPUT_SOURCE: return s->global.input_source;
    case SETTINGS_KEY_COMPLETION_SIGNAL: return s->global.completion_signal;
    case SETTINGS_KEY_WARNING_ENABLED: return s->global.warning_enabled;
    case SETTINGS_KEY_TEMP_CUTOFF_C: return s->global.temp_cutoff_c;
    case SETTINGS_KEY_CYCLE_COUNT: return s->global.cycle_count;
    case SETTINGS_KEY_CYCLE_REST_MIN: return s->global.cycle_rest_min;
    case SETTINGS_KEY_DC_VOLTAGE_MV: return s->global.dc_voltage_mv;
    case SETTINGS_KEY_DC_CURRENT_MA: return s->global.dc_current_ma;
    case SETTINGS_KEY_SELECTED_CHEMISTRY: return s->selected_chemistry;
    case SETTINGS_KEY_DISPLAY_PAIR:
        return (int32_t)(s->display.backlight |
                         ((unsigned)s->display.key_sound << 8));
    default: return 0;
    }
}

static void import_migration_settings(SettingsStoreSnapshot *s)
{
    uint32_t base = MIGRATION_SETTINGS_BASE;
#define IMPORT(key, value) do { \
    int32_t candidate = (int32_t)(value); \
    if (value_valid((key), candidate)) apply(s, (key), candidate); \
} while (0)
    IMPORT(SETTINGS_KEY_LANGUAGE, read_migration_byte(base));
    IMPORT(SETTINGS_KEY_MAX_INPUT_POWER_W, read_migration_u32(base + 4u));
    IMPORT(SETTINGS_KEY_SOUND, read_migration_byte(base + 8u));
    IMPORT(SETTINGS_KEY_TRICKLE_CHARGE,
           read_migration_byte(base + 11u) == 100u ? 1 :
           read_migration_byte(base + 11u) == 0u ? 0 : -1);
    IMPORT(SETTINGS_KEY_HOLDING_VOLTAGE, read_migration_byte(base + 12u));
    if (read_migration_byte(base + 9u) == 0u)
        s->global.capacity_limit_mah = 0u;
    else if (read_migration_byte(base + 9u) == 1u)
        IMPORT(SETTINGS_KEY_CAPACITY_LIMIT_MAH, read_migration_u16(base + 14u));
    if (read_migration_byte(base + 10u) == 0u)
        s->global.safety_timer_min = 0u;
    else if (read_migration_byte(base + 10u) == 1u)
        IMPORT(SETTINGS_KEY_SAFETY_TIMER_MIN, read_migration_u16(base + 16u));
    IMPORT(SETTINGS_KEY_MIN_INPUT_MV, read_migration_u32(base + 20u));
    IMPORT(SETTINGS_KEY_BACKLIGHT, read_migration_byte(base + 24u));
    IMPORT(SETTINGS_KEY_COMPLETION_SIGNAL, read_migration_byte(base + 28u));
    IMPORT(SETTINGS_KEY_WARNING_ENABLED, read_migration_byte(base + 32u));
    IMPORT(SETTINGS_KEY_INPUT_SOURCE, read_migration_byte(base + 33u));

    base = MIGRATION_PROFILE_BASE;
    /* Migration accepts chemistry IDs 0–6. Na-ion is stored in the journal. */
    if (read_migration_byte(base + 2u) < 7u)
        IMPORT(SETTINGS_KEY_SELECTED_CHEMISTRY, read_migration_byte(base + 2u));
    IMPORT(SETTINGS_KEY_TEMP_CUTOFF_C, read_migration_u16(base + 28u));
    IMPORT(SETTINGS_KEY_CYCLE_COUNT, read_migration_byte(base + 20u));
    IMPORT(SETTINGS_KEY_CYCLE_REST_MIN, read_migration_byte(base + 25u));
    IMPORT(SETTINGS_KEY_DC_CURRENT_MA, read_migration_u16(base + 120u));
    IMPORT(SETTINGS_KEY_DC_VOLTAGE_MV, read_migration_u16(base + 122u));
    static const uint8_t modes[7][5] = {
        {0,1,2,3,255},{0,1,2,3,255},{0,1,2,3,255},
        {0,1,2,3,255},{1,4,5,6,3},{1,4,5,6,3},
        {7,8,9,3,255}
    };
    /* The migration table contains seven profiles. Na-ion uses the journal. */
    for (unsigned chem = 0u; chem < 7u; ++chem) {
        unsigned key = settings_store_profile_key(chem, SETTINGS_PROFILE_CELLS);
        IMPORT(key, read_migration_byte(base + 4u + chem));
        unsigned index = read_migration_byte(base + 12u + chem);
        if (index < 5u && modes[chem][index] != 255u) {
            key = settings_store_profile_key(chem, SETTINGS_PROFILE_MODE);
            IMPORT(key, modes[chem][index]);
        }
        key = settings_store_profile_key(chem,
                                         SETTINGS_PROFILE_CHARGE_CURRENT_MA);
        IMPORT(key, read_migration_u16(base + 30u + 2u * chem));
        key = settings_store_profile_key(chem,
                                         SETTINGS_PROFILE_DISCHARGE_CURRENT_MA);
        IMPORT(key, read_migration_u16(base + 44u + 2u * chem));
        uint16_t raw_charge = read_migration_u16(base + 74u + 4u * chem);
        key = settings_store_profile_key(chem,
                                         SETTINGS_PROFILE_CHARGE_TARGET_MV);
        IMPORT(key, chem >= 4u && chem < 6u ? -(int32_t)raw_charge :
                                                (int32_t)raw_charge);
        key = settings_store_profile_key(chem,
                                         SETTINGS_PROFILE_DISCHARGE_TARGET_MV);
        IMPORT(key, read_migration_u16(base + 76u + 4u * chem));
        if (chem < 4u) {
            key = settings_store_profile_key(chem,
                                             SETTINGS_PROFILE_STORAGE_TARGET_MV);
            IMPORT(key, read_migration_u16(base + 126u + 2u * chem));
        }
    }
#undef IMPORT
}

typedef struct {
    uint32_t base, generation;
    bool committed;
} SettingsPage;

static bool read_record(uint32_t base, size_t slot, SettingsJournalRecord *record)
{
    return settings_journal_record_one(page_bytes(base), SETTINGS_FLASH_PAGE_BYTES, slot, record);
}

static SettingsPage read_page(uint32_t base)
{
    SettingsJournalRecord header;
    const bool committed = read_record(base, 0u, &header) &&
        !header.v1_display_pair && header.key == PAGE_GENERATION_KEY;
    return (SettingsPage){base, committed ? (uint32_t)header.value : 0u, committed};
}

static SettingsPage active_page(void)
{
    const SettingsPage primary = read_page(SETTINGS_FLASH_PAGE_BASE);
    const SettingsPage second = read_page(SETTINGS_FLASH_SECOND_PAGE_BASE);
    const uint32_t difference = second.generation - primary.generation;
    return second.committed && (!primary.committed ||
        (difference != 0u && difference < 0x80000000u)) ? second : primary;
}

static void load_snapshot(SettingsStoreSnapshot *s, SettingsPage page)
{
    defaults(s);
    if (!page.committed) import_migration_settings(s);
    for (size_t slot = page.committed ? 1u : 0u; slot < RECORD_COUNT; ++slot) {
        SettingsJournalRecord record;
        if (!read_record(page.base, slot, &record)) continue;
        if (record.v1_display_pair) {
            s->display.backlight = record.backlight;
            s->display.key_sound = record.key_sound;
        } else if (!page.committed && record.key == LEGACY_RESET_KEY && record.value == 1) {
            defaults(s);
        } else apply(s, record.key, record.value);
    }
}

void settings_store_load_all(SettingsStoreSnapshot *s)
{
    if (s) load_snapshot(s, active_page());
}

void settings_store_load(DisplaySettings *display)
{
    if (!display) return;
    SettingsStoreSnapshot settings;
    settings_store_load_all(&settings);
    *display = settings.display;
}

static bool record_committed(uint32_t base, size_t slot, unsigned key, int32_t value)
{
    SettingsJournalRecord record;
    return read_record(base, slot, &record) && !record.v1_display_pair &&
           record.key == key && record.value == value;
}

static bool write_words(uint32_t address, const uint16_t *words, size_t count)
{
    for (size_t i = 0u; i < count; ++i, address += 2u) {
        uint16_t before;
        if (!settings_flash_read_halfword(address, &before) || before != UINT16_MAX)
            return false;
        if (words[i] != UINT16_MAX && !settings_flash_program_halfword(address, words[i]))
            return false;
    }
    return true;
}

static bool commit_record(uint32_t base, size_t slot, unsigned key, int32_t value,
                          const uint16_t words[SETTINGS_JOURNAL_WORDS])
{
    if (slot >= RECORD_COUNT) return false;
    (void)write_words(base + (uint32_t)slot * SETTINGS_JOURNAL_RECORD_BYTES,
                       words, SETTINGS_JOURNAL_WORDS);
    return record_committed(base, slot, key, value);
}

static bool interrupted_initial_snapshot(uint32_t base, const uint16_t *header)
{
    /* Before the first committed generation, accept only an erased page or
     * a prefix of our initial header. Records follow the complete prefix. */
    const uint8_t *bytes = page_bytes(base);
    for (size_t i = 0u; i < SETTINGS_JOURNAL_WORDS - 1u; ++i) {
        const uint16_t word = (uint16_t)(bytes[2u * i] | ((uint16_t)bytes[2u * i + 1u] << 8));
        if (word == header[i]) continue;
        if ((word & header[i]) != header[i]) return false;
        for (size_t tail = 2u * (i + 1u); tail < SETTINGS_FLASH_PAGE_BYTES; ++tail)
            if (bytes[tail] != UINT8_MAX) return false;
        return true;
    }
    return !record_committed(base, 0u, PAGE_GENERATION_KEY, 1);
}

static bool replace_snapshot(SettingsPage active, const SettingsStoreSnapshot *snapshot)
{
    const uint32_t base = active.base == SETTINGS_FLASH_PAGE_BASE ?
        SETTINGS_FLASH_SECOND_PAGE_BASE : SETTINGS_FLASH_PAGE_BASE;
    const uint32_t generation = active.generation + 1u;
    const int32_t stored_generation = generation <= INT32_MAX ?
        (int32_t)generation : -1 - (int32_t)~generation;
    uint16_t header[SETTINGS_JOURNAL_WORDS];
    settings_journal_encode_value(PAGE_GENERATION_KEY, stored_generation, header);

    const bool blank = settings_flash_page_is_blank(base);
    if (!active.committed) {
        SettingsJournalWrite unused;
        if (settings_journal_plan_value_one(page_bytes(active.base), SETTINGS_FLASH_PAGE_BYTES,
                    PAGE_GENERATION_KEY, 1, &unused) == SETTINGS_JOURNAL_INVALID ||
            (!blank && !interrupted_initial_snapshot(base, header))) return false;
    }
    /* A committed generation establishes ownership of the two reserved
     * pages. Erase only the inactive page, including after a torn erase. */
    if (!blank && !settings_flash_erase_page(base)) return false;
    const size_t commit = SETTINGS_JOURNAL_WORDS - 1u;
    if (!write_words(base, header, commit)) return false;

    SettingsStoreSnapshot initial;
    defaults(&initial);
    size_t slot = 1u;
    for (unsigned key = SETTINGS_KEY_LANGUAGE; key < PROFILE_KEY_END; ++key) {
        /* The combined display record covers both display fields. */
        const int32_t value = current_value(snapshot, key);
        if (value == current_value(&initial, key) || !value_valid(key, value)) continue;
        uint16_t words[SETTINGS_JOURNAL_WORDS];
        settings_journal_encode_value((uint16_t)key, value, words);
        if (!commit_record(base, slot++, key, value, words)) return false;
    }
    /* The old generation remains readable until every copied value is
     * verified and this final halfword makes the new generation visible. */
    (void)write_words(base + 2u * commit, &header[commit], 1u);
    return record_committed(base, 0u, PAGE_GENERATION_KEY, stored_generation);
}

bool settings_store_save_value(unsigned key, int32_t value)
{
    if (key > UINT16_MAX || !value_valid(key, value)) return false;
    const SettingsPage page = active_page();
    SettingsStoreSnapshot current;
    load_snapshot(&current, page);
    if (current_value(&current, key) == value) return true;
    if (page.committed) {
        SettingsJournalWrite plan;
        if (settings_journal_plan_value_one(page_bytes(page.base), SETTINGS_FLASH_PAGE_BYTES,
                (uint16_t)key, value, &plan) == SETTINGS_JOURNAL_READY)
            return commit_record(page.base, plan.slot_index, key, value, plan.words);
    }
    apply(&current, key, value);
    return replace_snapshot(page, &current);
}

bool settings_store_reset(void)
{
    SettingsStoreSnapshot initial;
    defaults(&initial);
    return replace_snapshot(active_page(), &initial);
}

bool settings_store_save(const DisplaySettings *display)
{
    if (!display || display->backlight > 2u || display->key_sound > 3u)
        return false;
    return settings_store_save_value(SETTINGS_KEY_DISPLAY_PAIR,
        (int32_t)(display->backlight | ((unsigned)display->key_sound << 8)));
}
