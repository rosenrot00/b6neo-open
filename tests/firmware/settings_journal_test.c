#include "settings_journal.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { PAGE_BYTES = 64, SLOTS = PAGE_BYTES / SETTINGS_JOURNAL_RECORD_BYTES };

static void erase(uint8_t pages[2][PAGE_BYTES], unsigned page)
{
    memset(pages[page], 0xFF, PAGE_BYTES);
}

static void program_prefix(uint8_t pages[2][PAGE_BYTES],
                           const SettingsJournalWrite *plan, unsigned count)
{
    assert(count <= SETTINGS_JOURNAL_WORDS);
    size_t offset = plan->slot_index * SETTINGS_JOURNAL_RECORD_BYTES;
    for (unsigned i = 0u; i < count; ++i) {
        uint16_t current = (uint16_t)pages[plan->page_index][offset + 2u*i] |
            (uint16_t)((uint16_t)pages[plan->page_index][offset + 2u*i + 1u] << 8);
        assert((current & plan->words[i]) == plan->words[i]);
        current &= plan->words[i];
        pages[plan->page_index][offset + 2u*i] = (uint8_t)current;
        pages[plan->page_index][offset + 2u*i + 1u] =
            (uint8_t)(current >> 8);
    }
}

static SettingsJournalWrite make_plan(uint8_t pages[2][PAGE_BYTES],
                                      unsigned backlight, unsigned sound)
{
    SettingsJournalWrite plan;
    assert(settings_journal_plan(pages[0], pages[1], PAGE_BYTES,
                                 backlight, sound, &plan) ==
           SETTINGS_JOURNAL_READY);
    return plan;
}

static void save(uint8_t pages[2][PAGE_BYTES],
                 unsigned backlight, unsigned sound)
{
    SettingsJournalWrite plan = make_plan(pages, backlight, sound);
    if (plan.erase_target_page) erase(pages, plan.page_index);
    program_prefix(pages, &plan, SETTINGS_JOURNAL_WORDS);
    SettingsJournalValue value;
    assert(settings_journal_scan(pages[0], pages[1], PAGE_BYTES, &value));
    assert(value.backlight == backlight && value.key_sound == sound);
    assert(value.page_index == plan.page_index &&
           value.slot_index == plan.slot_index);
}

static void expect(uint8_t pages[2][PAGE_BYTES], unsigned backlight,
                   unsigned sound, uint32_t sequence)
{
    SettingsJournalValue value;
    assert(settings_journal_scan(pages[0], pages[1], PAGE_BYTES, &value));
    assert(value.backlight == backlight);
    assert(value.key_sound == sound);
    assert(value.sequence == sequence);
}

static void test_empty_and_validation(void)
{
    uint8_t pages[2][PAGE_BYTES];
    memset(pages, 0xFF, sizeof(pages));
    SettingsJournalValue value;
    SettingsJournalWrite plan;
    assert(!settings_journal_scan(pages[0], pages[1], PAGE_BYTES, &value));
    assert(settings_journal_plan(pages[0], pages[1], PAGE_BYTES, 3u, 0u,
                                 &plan) == SETTINGS_JOURNAL_INVALID);
    assert(settings_journal_plan(pages[0], pages[1], PAGE_BYTES, 0u, 4u,
                                 &plan) == SETTINGS_JOURNAL_INVALID);
    assert(settings_journal_plan(pages[0], pages[1], PAGE_BYTES - 1u,
                                 0u, 0u, &plan) == SETTINGS_JOURNAL_INVALID);
    assert(settings_journal_plan(NULL, pages[1], PAGE_BYTES, 0u, 0u,
                                 &plan) == SETTINGS_JOURNAL_INVALID);
    save(pages, 1u, 2u);
    expect(pages, 1u, 2u, 1u);
    assert(settings_journal_plan(pages[0], pages[1], PAGE_BYTES, 1u, 2u,
                                 &plan) == SETTINGS_JOURNAL_UNCHANGED);
}

static void test_torn_append(void)
{
    uint8_t initial[2][PAGE_BYTES];
    memset(initial, 0xFF, sizeof(initial));
    save(initial, 1u, 2u);
    SettingsJournalWrite plan = make_plan(initial, 2u, 3u);
    assert(plan.page_index == 0u && plan.slot_index == 1u &&
           !plan.erase_target_page);
    for (unsigned count = 0u; count <= SETTINGS_JOURNAL_WORDS; ++count) {
        uint8_t pages[2][PAGE_BYTES];
        memcpy(pages, initial, sizeof(pages));
        program_prefix(pages, &plan, count);
        expect(pages, count == SETTINGS_JOURNAL_WORDS ? 2u : 1u,
               count == SETTINGS_JOURNAL_WORDS ? 3u : 2u,
               count == SETTINGS_JOURNAL_WORDS ? 2u : 1u);
        if (count < SETTINGS_JOURNAL_WORDS) {
            SettingsJournalWrite retry = make_plan(pages, 0u, 0u);
            assert(retry.page_index == 0u &&
                   retry.slot_index == (count == 0u ? 1u : 2u));
            program_prefix(pages, &retry, SETTINGS_JOURNAL_WORDS);
            expect(pages, 0u, 0u, 2u);
        }
    }
}

static void test_rotation_and_brownout(void)
{
    uint8_t initial[2][PAGE_BYTES];
    memset(initial, 0xFF, sizeof(initial));
    for (unsigned i = 0u; i < SLOTS; ++i)
        save(initial, i % 3u, (i + 1u) % 4u);
    expect(initial, 0u, 0u, SLOTS);

    SettingsJournalWrite plan = make_plan(initial, 2u, 3u);
    assert(plan.page_index == 1u && plan.slot_index == 0u &&
           !plan.erase_target_page);
    for (unsigned count = 0u; count <= SETTINGS_JOURNAL_WORDS; ++count) {
        uint8_t pages[2][PAGE_BYTES];
        memcpy(pages, initial, sizeof(pages));
        program_prefix(pages, &plan, count);
        expect(pages, count == SETTINGS_JOURNAL_WORDS ? 2u : 0u,
               count == SETTINGS_JOURNAL_WORDS ? 3u : 0u,
               count == SETTINGS_JOURNAL_WORDS ? SLOTS + 1u : SLOTS);
    }

    program_prefix(initial, &plan, SETTINGS_JOURNAL_WORDS);
    for (unsigned i = 1u; i < SLOTS; ++i)
        save(initial, i % 3u, i % 4u);
    SettingsJournalValue old;
    assert(settings_journal_scan(initial[0], initial[1], PAGE_BYTES, &old));
    assert(old.page_index == 1u);

    plan = make_plan(initial, 2u, 3u);
    assert(plan.page_index == 0u && plan.slot_index == 0u &&
           plan.erase_target_page);
    for (unsigned count = 0u; count <= SETTINGS_JOURNAL_WORDS; ++count) {
        uint8_t pages[2][PAGE_BYTES];
        memcpy(pages, initial, sizeof(pages));
        erase(pages, plan.page_index); /* brownout after erase is safe */
        program_prefix(pages, &plan, count);
        expect(pages,
               count == SETTINGS_JOURNAL_WORDS ? 2u : old.backlight,
               count == SETTINGS_JOURNAL_WORDS ? 3u : old.key_sound,
               count == SETTINGS_JOURNAL_WORDS ? old.sequence + 1u :
                                                  old.sequence);
    }
}

static void test_corruption_fallback(void)
{
    uint8_t pages[2][PAGE_BYTES];
    memset(pages, 0xFF, sizeof(pages));
    save(pages, 1u, 2u);
    save(pages, 2u, 3u);
    pages[0][SETTINGS_JOURNAL_RECORD_BYTES + 8u] &= 0xFBu;
    expect(pages, 1u, 2u, 1u);
}

static void test_one_page_ownership_and_power_loss(void)
{
    uint8_t initial[PAGE_BYTES];
    memset(initial, 0xFF, sizeof(initial));
    SettingsJournalWrite plan;
    SettingsJournalValue value;
    assert(!settings_journal_scan_one(initial, PAGE_BYTES, &value));
    assert(settings_journal_plan_one(initial, PAGE_BYTES, 1u, 2u,
                                     &plan) == SETTINGS_JOURNAL_READY);
    assert(plan.page_index == 0u && plan.slot_index == 0u &&
           !plan.erase_target_page);
    for (unsigned count = 0u; count <= SETTINGS_JOURNAL_WORDS; ++count) {
        uint8_t page[PAGE_BYTES];
        memcpy(page, initial, PAGE_BYTES);
        uint8_t pair[2][PAGE_BYTES];
        memset(pair, 0xFF, sizeof(pair));
        memcpy(pair[0], page, PAGE_BYTES);
        program_prefix(pair, &plan, count);
        memcpy(page, pair[0], PAGE_BYTES);
        assert(settings_journal_scan_one(page, PAGE_BYTES, &value) ==
               (count == SETTINGS_JOURNAL_WORDS));
        if (count == 1u) {
            assert(settings_journal_plan_one(page, PAGE_BYTES, 2u, 3u,
                                             &plan) == SETTINGS_JOURNAL_INVALID);
        } else if (count > 1u && count < SETTINGS_JOURNAL_WORDS) {
            SettingsJournalWrite retry;
            assert(settings_journal_plan_one(page, PAGE_BYTES, 2u, 3u,
                                             &retry) == SETTINGS_JOURNAL_READY);
            assert(retry.slot_index == 1u);
        }
    }

    uint8_t foreign[PAGE_BYTES];
    memcpy(foreign, initial, PAGE_BYTES);
    foreign[3] = 0u;
    assert(!settings_journal_scan_one(foreign, PAGE_BYTES, &value));
    assert(settings_journal_plan_one(foreign, PAGE_BYTES, 1u, 2u,
                                     &plan) == SETTINGS_JOURNAL_INVALID);

    uint8_t pages[2][PAGE_BYTES];
    memset(pages, 0xFF, sizeof(pages));
    for (unsigned i = 0u; i < SLOTS; ++i) {
        unsigned brightness = i % 3u;
        unsigned sound = i % 4u;
        assert(settings_journal_plan_one(pages[0], PAGE_BYTES, brightness,
                                         sound, &plan) == SETTINGS_JOURNAL_READY);
        assert(plan.page_index == 0u && plan.slot_index == i &&
               !plan.erase_target_page);
        program_prefix(pages, &plan, SETTINGS_JOURNAL_WORDS);
    }
    assert(settings_journal_plan_one(pages[0], PAGE_BYTES, 2u, 3u,
                                     &plan) == SETTINGS_JOURNAL_FULL);
}

static void test_v2_migration_and_torn_fields(void)
{
    uint8_t page[PAGE_BYTES];
    memset(page, 0xFF, sizeof(page));
    SettingsJournalWrite plan;
    assert(settings_journal_plan_one(page, PAGE_BYTES, 2u, 3u, &plan) ==
           SETTINGS_JOURNAL_READY);
    uint8_t pages[2][PAGE_BYTES];
    memset(pages, 0xFF, sizeof(pages));
    program_prefix(pages, &plan, SETTINGS_JOURNAL_WORDS);
    memcpy(page, pages[0], PAGE_BYTES);
    SettingsJournalRecord record;
    assert(settings_journal_record_one(page, PAGE_BYTES, 0u, &record));
    assert(record.v1_display_pair && record.backlight == 2u &&
           record.key_sound == 3u);

    assert(settings_journal_plan_value_one(page, PAGE_BYTES, 14u, -12,
                                           &plan) == SETTINGS_JOURNAL_READY);
    assert(plan.slot_index == 1u && !plan.erase_target_page);
    for (unsigned count = 0u; count <= SETTINGS_JOURNAL_WORDS; ++count) {
        memcpy(pages[0], page, PAGE_BYTES);
        program_prefix(pages, &plan, count);
        bool complete = settings_journal_record_one(pages[0], PAGE_BYTES,
                                                     1u, &record);
        assert(complete == (count == SETTINGS_JOURNAL_WORDS));
        if (complete)
            assert(!record.v1_display_pair && record.key == 14u &&
                   record.value == -12);
        if (count > 0u && count < SETTINGS_JOURNAL_WORDS) {
            SettingsJournalWrite retry;
            assert(settings_journal_plan_value_one(pages[0], PAGE_BYTES,
                       15u, 42, &retry) == SETTINGS_JOURNAL_READY);
            assert(retry.slot_index == 2u);
        }
    }

    memset(page, 0xFF, sizeof(page));
    assert(settings_journal_plan_value_one(page, PAGE_BYTES, 1u, 2,
                                           &plan) == SETTINGS_JOURNAL_READY);
    assert(plan.slot_index == 0u);
    memset(pages, 0xFF, sizeof(pages));
    program_prefix(pages, &plan, 1u);
    assert(!settings_journal_record_one(pages[0], PAGE_BYTES, 0u, &record));
    assert(settings_journal_plan_value_one(pages[0], PAGE_BYTES, 2u, 3,
                                           &plan) == SETTINGS_JOURNAL_READY);
    assert(plan.slot_index == 1u);
    pages[0][4] = 0x11u;
    assert(settings_journal_plan_value_one(pages[0], PAGE_BYTES, 2u, 3,
                                           &plan) == SETTINGS_JOURNAL_INVALID);
    page[0] = 0x11u;
    assert(settings_journal_plan_value_one(page, PAGE_BYTES, 2u, 3,
                                           &plan) == SETTINGS_JOURNAL_INVALID);
}

int main(void)
{
    test_empty_and_validation();
    test_torn_append();
    test_rotation_and_brownout();
    test_corruption_fallback();
    test_one_page_ownership_and_power_loss();
    test_v2_migration_and_torn_fields();
    puts("settings journal: validity, commit, torn writes, rotation passed");
    return 0;
}
