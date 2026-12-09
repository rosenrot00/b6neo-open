#include "settings_journal.h"

enum { RECORD_MAGIC = 0x53D9u, RECORD_VERSION = 1u,
       RECORD_VERSION_FIELDS = 2u,
       VALUE_TAG = 0xA5A0u, COMMIT_WORD = 0u };

static uint16_t word_at(const uint8_t *record, unsigned index)
{
    size_t i = (size_t)index * 2u;
    return (uint16_t)((uint16_t)record[i] |
                      ((uint16_t)record[i + 1u] << 8));
}

static uint16_t crc_byte(uint16_t crc, uint8_t byte)
{
    crc ^= (uint16_t)byte << 8;
    for (unsigned bit = 0u; bit < 8u; ++bit)
        crc = (crc & 0x8000u) ?
              (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
    return crc;
}

static uint16_t record_crc(const uint16_t *words)
{
    uint16_t crc = 0xFFFFu;
    for (unsigned i = 0u; i < 5u; ++i) {
        crc = crc_byte(crc, (uint8_t)words[i]);
        crc = crc_byte(crc, (uint8_t)(words[i] >> 8));
    }
    return crc;
}

static bool valid_pages(const uint8_t *page0, const uint8_t *page1,
                        size_t page_bytes)
{
    return page0 && page1 && page_bytes >= SETTINGS_JOURNAL_RECORD_BYTES &&
           page_bytes % SETTINGS_JOURNAL_RECORD_BYTES == 0u;
}

static bool record_valid(const uint8_t *record,
                         SettingsJournalValue *value)
{
    uint16_t words[SETTINGS_JOURNAL_WORDS];
    for (unsigned i = 0u; i < SETTINGS_JOURNAL_WORDS; ++i)
        words[i] = word_at(record, i);
    if (words[0] != RECORD_MAGIC || words[1] != RECORD_VERSION ||
        words[7] != COMMIT_WORD ||
        (words[4] & 0xFFF0u) != VALUE_TAG ||
        words[5] != record_crc(words) ||
        words[6] != (uint16_t)(words[5] ^ 0xFFFFu)) return false;
    unsigned backlight = words[4] & 3u;
    unsigned sound = (words[4] >> 2) & 3u;
    if (backlight > 2u) return false;
    value->backlight = (uint8_t)backlight;
    value->key_sound = (uint8_t)sound;
    value->sequence = (uint32_t)words[2] | ((uint32_t)words[3] << 16);
    return true;
}

static bool newer(uint32_t a, uint32_t b)
{
    uint32_t difference = a - b;
    return difference != 0u && difference < 0x80000000u;
}

bool settings_journal_scan(const uint8_t *page0, const uint8_t *page1,
                           size_t page_bytes, SettingsJournalValue *latest)
{
    if (!latest || !valid_pages(page0, page1, page_bytes)) return false;
    const uint8_t *pages[2] = {page0, page1};
    bool found = false;
    for (unsigned page = 0u; page < 2u; ++page) {
        for (size_t slot = 0u;
             slot < page_bytes / SETTINGS_JOURNAL_RECORD_BYTES; ++slot) {
            SettingsJournalValue candidate;
            if (!record_valid(pages[page] +
                              slot * SETTINGS_JOURNAL_RECORD_BYTES,
                              &candidate)) continue;
            if (!found || newer(candidate.sequence, latest->sequence)) {
                candidate.page_index = (uint8_t)page;
                candidate.slot_index = slot;
                *latest = candidate;
                found = true;
            }
        }
    }
    return found;
}

static bool empty_slot(const uint8_t *page, size_t slot)
{
    const uint8_t *record = page + slot * SETTINGS_JOURNAL_RECORD_BYTES;
    for (unsigned i = 0u; i < SETTINGS_JOURNAL_RECORD_BYTES; ++i)
        if (record[i] != 0xFFu) return false;
    return true;
}

static bool empty_page(const uint8_t *page, size_t page_bytes)
{
    for (size_t i = 0u; i < page_bytes; ++i)
        if (page[i] != 0xFFu) return false;
    return true;
}

static bool find_empty(const uint8_t *page, size_t first_slot,
                       size_t slot_count, size_t *slot)
{
    for (size_t i = first_slot; i < slot_count; ++i) {
        if (empty_slot(page, i)) {
            *slot = i;
            return true;
        }
    }
    return false;
}

static bool valid_one_page(const uint8_t *page, size_t page_bytes,
                           bool allow_torn_header)
{
    if (!page || page_bytes < SETTINGS_JOURNAL_RECORD_BYTES ||
        page_bytes % SETTINGS_JOURNAL_RECORD_BYTES != 0u) return false;
    if (word_at(page, 0u) != RECORD_MAGIC) return empty_page(page, page_bytes);
    uint16_t version = word_at(page, 1u);
    return version == RECORD_VERSION || version == RECORD_VERSION_FIELDS ||
           (allow_torn_header && empty_page(page + 2u,
                                           SETTINGS_JOURNAL_RECORD_BYTES - 2u));
}

static bool decode_field_record(const uint8_t *record,
                                SettingsJournalRecord *out)
{
    uint16_t words[SETTINGS_JOURNAL_WORDS];
    for (unsigned i = 0u; i < SETTINGS_JOURNAL_WORDS; ++i)
        words[i] = word_at(record, i);
    if (words[0] != RECORD_MAGIC ||
        words[1] != RECORD_VERSION_FIELDS ||
        words[2] == 0u || words[7] != COMMIT_WORD ||
        words[5] != record_crc(words) ||
        words[6] != (uint16_t)(words[5] ^ UINT16_MAX)) return false;
    uint32_t raw = (uint32_t)words[3] | ((uint32_t)words[4] << 16);
    out->v1_display_pair = false;
    out->key = words[2];
    out->value = raw <= INT32_MAX ? (int32_t)raw :
                 -1 - (int32_t)(~raw);
    return true;
}

bool settings_journal_record_one(const uint8_t *page, size_t page_bytes,
                                 size_t slot, SettingsJournalRecord *out)
{
    if (!out || !valid_one_page(page, page_bytes, true) ||
        slot >= page_bytes / SETTINGS_JOURNAL_RECORD_BYTES) return false;
    const uint8_t *record = page + slot * SETTINGS_JOURNAL_RECORD_BYTES;
    SettingsJournalValue old;
    if (record_valid(record, &old)) {
        out->v1_display_pair = true;
        out->backlight = old.backlight;
        out->key_sound = old.key_sound;
    } else if (!decode_field_record(record, out)) return false;
    out->slot_index = slot;
    return true;
}

void settings_journal_encode_value(uint16_t key, int32_t value,
                                   uint16_t words[SETTINGS_JOURNAL_WORDS])
{
    const uint32_t bits = (uint32_t)value;
    words[0] = RECORD_MAGIC;
    words[1] = RECORD_VERSION_FIELDS;
    words[2] = key;
    words[3] = (uint16_t)bits;
    words[4] = (uint16_t)(bits >> 16);
    words[5] = record_crc(words);
    words[6] = (uint16_t)(words[5] ^ UINT16_MAX);
    words[7] = COMMIT_WORD;
}

SettingsJournalPlanStatus settings_journal_plan_value_one(
    const uint8_t *page, size_t page_bytes, uint16_t key, int32_t value,
    SettingsJournalWrite *plan)
{
    if (!plan || !key || !valid_one_page(page, page_bytes, true))
        return SETTINGS_JOURNAL_INVALID;
    size_t slot_count = page_bytes / SETTINGS_JOURNAL_RECORD_BYTES;
    size_t last_used = 0u;
    bool used = false;
    for (size_t i = 0u; i < slot_count; ++i) {
        if (empty_slot(page, i)) continue;
        const uint8_t *record = page + i * SETTINGS_JOURNAL_RECORD_BYTES;
        if (word_at(record, 0u) != RECORD_MAGIC) return SETTINGS_JOURNAL_INVALID;
        uint16_t version = word_at(record, 1u);
        if (version != RECORD_VERSION && version != RECORD_VERSION_FIELDS &&
            !empty_page(record + 2u, SETTINGS_JOURNAL_RECORD_BYTES - 2u))
            return SETTINGS_JOURNAL_INVALID;
        last_used = i;
        used = true;
    }
    size_t next = used ? last_used + 1u : 0u;
    if (next >= slot_count) return SETTINGS_JOURNAL_FULL;
    plan->page_index = 0u;
    plan->slot_index = next;
    plan->erase_target_page = false;
    settings_journal_encode_value(key, value, plan->words);
    return SETTINGS_JOURNAL_READY;
}

bool settings_journal_scan_one(const uint8_t *page, size_t page_bytes,
                               SettingsJournalValue *latest)
{
    if (!latest || !valid_one_page(page, page_bytes, false)) return false;
    bool found = false;
    for (size_t slot = 0u;
         slot < page_bytes / SETTINGS_JOURNAL_RECORD_BYTES; ++slot) {
        SettingsJournalValue candidate;
        if (!record_valid(page + slot * SETTINGS_JOURNAL_RECORD_BYTES,
                          &candidate)) continue;
        if (!found || newer(candidate.sequence, latest->sequence)) {
            candidate.page_index = 0u;
            candidate.slot_index = slot;
            *latest = candidate;
            found = true;
        }
    }
    return found;
}

static void fill_plan(SettingsJournalWrite *plan, unsigned page, size_t slot,
                      bool erase, uint32_t sequence, unsigned backlight,
                      unsigned key_sound)
{
    plan->page_index = (uint8_t)page;
    plan->slot_index = slot;
    plan->erase_target_page = erase;
    plan->words[0] = RECORD_MAGIC;
    plan->words[1] = RECORD_VERSION;
    plan->words[2] = (uint16_t)sequence;
    plan->words[3] = (uint16_t)(sequence >> 16);
    plan->words[4] = (uint16_t)(VALUE_TAG | (key_sound << 2) | backlight);
    plan->words[5] = record_crc(plan->words);
    plan->words[6] = (uint16_t)(plan->words[5] ^ 0xFFFFu);
    plan->words[7] = COMMIT_WORD;
}

SettingsJournalPlanStatus settings_journal_plan_one(
    const uint8_t *page, size_t page_bytes, unsigned backlight,
    unsigned key_sound, SettingsJournalWrite *plan)
{
    if (!plan || !valid_one_page(page, page_bytes, false) ||
        backlight > 2u || key_sound > 3u) return SETTINGS_JOURNAL_INVALID;
    SettingsJournalValue latest;
    bool has_previous = settings_journal_scan_one(page, page_bytes, &latest);
    if (has_previous && latest.backlight == backlight &&
        latest.key_sound == key_sound) return SETTINGS_JOURNAL_UNCHANGED;
    size_t slot;
    size_t first = has_previous ? latest.slot_index + 1u : 0u;
    if (!find_empty(page, first,
                    page_bytes / SETTINGS_JOURNAL_RECORD_BYTES, &slot))
        return SETTINGS_JOURNAL_FULL;
    fill_plan(plan, 0u, slot, false,
              has_previous ? latest.sequence + 1u : 1u,
              backlight, key_sound);
    return SETTINGS_JOURNAL_READY;
}

SettingsJournalPlanStatus settings_journal_plan(
    const uint8_t *page0, const uint8_t *page1, size_t page_bytes,
    unsigned backlight, unsigned key_sound, SettingsJournalWrite *plan)
{
    if (!plan || !valid_pages(page0, page1, page_bytes) ||
        backlight > 2u || key_sound > 3u) return SETTINGS_JOURNAL_INVALID;

    SettingsJournalValue latest;
    bool has_previous = settings_journal_scan(page0, page1,
                                              page_bytes, &latest);
    if (has_previous && latest.backlight == backlight &&
        latest.key_sound == key_sound) return SETTINGS_JOURNAL_UNCHANGED;

    const uint8_t *pages[2] = {page0, page1};
    size_t slot_count = page_bytes / SETTINGS_JOURNAL_RECORD_BYTES;
    unsigned page = has_previous ? latest.page_index : 0u;
    size_t slot = 0u;
    bool erase = false;
    size_t first = has_previous ? latest.slot_index + 1u : 0u;
    if (!find_empty(pages[page], first, slot_count, &slot)) {
        page = 1u - page;
        slot = 0u;
        erase = !empty_page(pages[page], page_bytes);
        /* When no valid record exists, a fully consumed second page can be
         * erased. With a valid record, the opposite page is always stale. */
        if (!has_previous && !erase &&
            !find_empty(pages[page], 0u, slot_count, &slot))
            return SETTINGS_JOURNAL_INVALID;
    }

    uint32_t sequence = has_previous ? latest.sequence + 1u : 1u;
    fill_plan(plan, page, slot, erase, sequence, backlight, key_sound);
    return SETTINGS_JOURNAL_READY;
}
