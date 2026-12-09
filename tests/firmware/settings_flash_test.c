#include "settings_flash.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

enum {
    FMC_KEY0 = 0x40022004u,
    FMC_STAT0 = 0x4002200Cu,
    FMC_CTL0 = 0x40022010u,
    FMC_ADDR0 = 0x40022014u,
    BUSY = 1u,
    PGERR = 1u << 2u,
    WPERR = 1u << 4u,
    ENDF = 1u << 5u,
    PG = 1u,
    PER = 1u << 1u,
    START = 1u << 6u,
    LOCK = 1u << 7u
};

static uint16_t flash[SETTINGS_FLASH_PAGE_BYTES];
static uint16_t *const page = flash + SETTINGS_FLASH_PAGE_BYTES / 2u;
static uint32_t stat, ctl, erase_address;
static unsigned unlock_state, writes16, writes32;
static bool busy_forever, protect, corrupt, unlock_fail;

static void reset(void)
{
    for (unsigned i = 0u; i < SETTINGS_FLASH_PAGE_BYTES; ++i)
        flash[i] = UINT16_MAX;
    stat = 0u;
    ctl = LOCK;
    erase_address = 0u;
    unlock_state = writes16 = writes32 = 0u;
    busy_forever = protect = corrupt = unlock_fail = false;
}

uint32_t settings_flash_test_read32(uint32_t address)
{
    if (address == FMC_STAT0) return stat | (busy_forever ? BUSY : 0u);
    assert(address == FMC_CTL0);
    return ctl;
}

void settings_flash_test_write32(uint32_t address, uint32_t value)
{
    ++writes32;
    if (address == FMC_KEY0) {
        if (value == UINT32_C(0x45670123)) unlock_state = 1u;
        else if (value == UINT32_C(0xCDEF89AB) && unlock_state == 1u) {
            if (!unlock_fail) ctl &= ~LOCK;
            unlock_state = 0u;
        } else assert(false);
        return;
    }
    if (address == FMC_STAT0) {
        stat &= ~value;
        return;
    }
    if (address == FMC_ADDR0) {
        assert(ctl == PER);
        assert(value == SETTINGS_FLASH_PAGE_BASE || value == SETTINGS_FLASH_SECOND_PAGE_BASE);
        erase_address = value;
        return;
    }
    assert(address == FMC_CTL0);
    assert((value & ((1u << 2u) | (1u << 4u) | (1u << 5u))) == 0u);
    if (value & START) {
        assert(value == (PER | START) && erase_address);
        if (protect) stat |= WPERR;
        else {
            uint16_t *target = flash + (erase_address - SETTINGS_FLASH_SECOND_PAGE_BASE) / 2u;
            for (unsigned i = 0u; i < SETTINGS_FLASH_PAGE_BYTES / 2u; ++i)
                target[i] = UINT16_MAX;
            stat |= ENDF;
            if (corrupt) target[0] = 0u;
        }
    }
    ctl = value;
}

uint16_t settings_flash_test_read16(uint32_t address)
{
    assert(address >= SETTINGS_FLASH_SECOND_PAGE_BASE &&
           address < SETTINGS_FLASH_PAGE_END && (address & 1u) == 0u);
    return flash[(address - SETTINGS_FLASH_SECOND_PAGE_BASE) / 2u];
}

void settings_flash_test_write16(uint32_t address, uint16_t value)
{
    ++writes16;
    assert(address >= SETTINGS_FLASH_SECOND_PAGE_BASE &&
           address < SETTINGS_FLASH_PAGE_END && (address & 1u) == 0u);
    assert((ctl & PG) != 0u && (ctl & LOCK) == 0u);
    unsigned index = (address - SETTINGS_FLASH_SECOND_PAGE_BASE) / 2u;
    if (protect) { stat |= WPERR; return; }
    if (flash[index] != UINT16_MAX) { stat |= PGERR; return; }
    flash[index] = corrupt ? (uint16_t)(value ^ 1u) : value;
    stat |= ENDF;
}

int main(void)
{
    reset();
    uint16_t value = 0u;
    assert(settings_flash_page_is_blank(SETTINGS_FLASH_PAGE_BASE));
    assert(settings_flash_page_is_blank(SETTINGS_FLASH_SECOND_PAGE_BASE));
    assert(!settings_flash_read_halfword(SETTINGS_FLASH_SECOND_PAGE_BASE - 2u, &value));
    assert(!settings_flash_read_halfword(SETTINGS_FLASH_PAGE_END, &value));
    assert(!settings_flash_read_halfword(SETTINGS_FLASH_PAGE_BASE + 1u, &value));
    assert(!settings_flash_read_halfword(SETTINGS_FLASH_PAGE_BASE, NULL));
    assert(!settings_flash_program_halfword(SETTINGS_FLASH_SECOND_PAGE_BASE - 2u, 1u));
    assert(!settings_flash_program_halfword(SETTINGS_FLASH_PAGE_END, 1u));
    assert(!settings_flash_program_halfword(SETTINGS_FLASH_PAGE_BASE + 1u, 1u));
    assert(!settings_flash_program_halfword(SETTINGS_FLASH_PAGE_BASE, UINT16_MAX));
    assert(!settings_flash_erase_page(SETTINGS_FLASH_SECOND_PAGE_BASE - SETTINGS_FLASH_PAGE_BYTES));
    assert(!settings_flash_erase_page(SETTINGS_FLASH_PAGE_END));
    assert(!settings_flash_erase_page(SETTINGS_FLASH_PAGE_BASE + 2u));
    assert(writes32 == 0u && writes16 == 0u);

    assert(settings_flash_program_halfword(SETTINGS_FLASH_PAGE_BASE, 0x1234u));
    assert((ctl & LOCK) != 0u && (ctl & PG) == 0u);
    assert(settings_flash_read_halfword(SETTINGS_FLASH_PAGE_BASE, &value));
    assert(value == 0x1234u && !settings_flash_page_is_blank(SETTINGS_FLASH_PAGE_BASE));
    assert(!settings_flash_program_halfword(SETTINGS_FLASH_PAGE_BASE, 0x0000u));
    assert(writes16 == 1u);
    assert(settings_flash_program_halfword(SETTINGS_FLASH_PAGE_END - 2u,
                                           0xABCDu));
    assert(settings_flash_program_halfword(SETTINGS_FLASH_SECOND_PAGE_BASE, 0x5678u));
    assert(settings_flash_erase_page(SETTINGS_FLASH_SECOND_PAGE_BASE));
    assert(settings_flash_page_is_blank(SETTINGS_FLASH_SECOND_PAGE_BASE) && page[0] == 0x1234u);

    reset();
    busy_forever = true;
    assert(!settings_flash_program_halfword(SETTINGS_FLASH_PAGE_BASE, 0x1234u));
    assert(writes32 == 0u && writes16 == 0u);

    reset();
    unlock_fail = true;
    assert(!settings_flash_program_halfword(SETTINGS_FLASH_PAGE_BASE, 0x1234u));
    assert(writes16 == 0u);

    reset();
    ctl |= 1u << 1u; /* An unrelated page erase is pending. */
    assert(!settings_flash_program_halfword(SETTINGS_FLASH_PAGE_BASE, 0x1234u));
    assert(writes32 == 0u && writes16 == 0u);

    reset();
    protect = true;
    assert(!settings_flash_program_halfword(SETTINGS_FLASH_PAGE_BASE, 0x1234u));
    assert((ctl & LOCK) != 0u && page[0] == UINT16_MAX);

    reset();
    corrupt = true;
    assert(!settings_flash_program_halfword(SETTINGS_FLASH_PAGE_BASE, 0x1234u));
    assert((ctl & LOCK) != 0u);

    reset();
    page[0] = 0u;
    assert(settings_flash_erase_page(SETTINGS_FLASH_PAGE_BASE));
    assert(ctl == LOCK && settings_flash_page_is_blank(SETTINGS_FLASH_PAGE_BASE) && writes16 == 0u);
    page[0] = 0u;
    protect = true;
    assert(!settings_flash_erase_page(SETTINGS_FLASH_PAGE_BASE));
    assert(ctl == LOCK && page[0] == 0u);
    protect = false;
    corrupt = true;
    assert(!settings_flash_erase_page(SETTINGS_FLASH_PAGE_BASE));
    assert(ctl == LOCK && !settings_flash_page_is_blank(SETTINGS_FLASH_PAGE_BASE));

    puts("settings_flash_test: ok");
    return 0;
}
