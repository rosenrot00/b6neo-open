#ifndef SETTINGS_JOURNAL_H
#define SETTINGS_JOURNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Records use eight halfwords. The writer programs words 0..6 first and the
 * zero commit word last, verifying each operation. The current firmware uses
 * a single dedicated page and never erases it. Legacy two-page helpers below
 * remain available for host tests and future migration. */
enum { SETTINGS_JOURNAL_WORDS = 8,
       SETTINGS_JOURNAL_RECORD_BYTES = 2 * SETTINGS_JOURNAL_WORDS };

typedef struct {
    uint8_t backlight;  /* 0=Low, 1=Mid, 2=High */
    uint8_t key_sound;  /* 0=Off, 1=Low, 2=Mid, 3=High */
    uint32_t sequence;
    uint8_t page_index;
    size_t slot_index;
} SettingsJournalValue;

typedef struct {
    uint8_t page_index;
    size_t slot_index;
    bool erase_target_page;
    uint16_t words[SETTINGS_JOURNAL_WORDS];
} SettingsJournalWrite;

typedef enum {
    SETTINGS_JOURNAL_INVALID,
    SETTINGS_JOURNAL_UNCHANGED,
    SETTINGS_JOURNAL_READY,
    SETTINGS_JOURNAL_FULL
} SettingsJournalPlanStatus;

typedef struct {
    bool v1_display_pair;
    uint8_t backlight, key_sound;
    uint16_t key;
    int32_t value;
    size_t slot_index;
} SettingsJournalRecord;

/* V2 uses the same 16-byte slots as V1: magic, version, key, 32-bit value,
 * CRC16, inverted CRC, and a zero commit word programmed last. Physical slot
 * order defines update order across V1/V2. Torn records are ignored. */
bool settings_journal_record_one(const uint8_t *page, size_t page_bytes,
                                 size_t slot, SettingsJournalRecord *record);
SettingsJournalPlanStatus settings_journal_plan_value_one(
    const uint8_t *page, size_t page_bytes, uint16_t key, int32_t value,
    SettingsJournalWrite *plan);

/* Use these for one dedicated, initially erased page. The first halfword of
 * its first slot must contain our magic and version before it is accepted as
 * ours. An interruption between those two writes leaves persistence disabled,
 * without risking a write to an unrecognized page. A page
 * with foreign contents fails closed. This format never erases the page; it
 * reports FULL when all 128 slots of a 2-KiB page have been consumed. */
bool settings_journal_scan_one(const uint8_t *page, size_t page_bytes,
                               SettingsJournalValue *latest);

SettingsJournalPlanStatus settings_journal_plan_one(
    const uint8_t *page, size_t page_bytes, unsigned backlight,
    unsigned key_sound, SettingsJournalWrite *plan);

bool settings_journal_scan(const uint8_t *page0, const uint8_t *page1,
                           size_t page_bytes, SettingsJournalValue *latest);

SettingsJournalPlanStatus settings_journal_plan(
    const uint8_t *page0, const uint8_t *page1, size_t page_bytes,
    unsigned backlight, unsigned key_sound, SettingsJournalWrite *plan);

#endif
