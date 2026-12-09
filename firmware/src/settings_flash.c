#include "settings_flash.h"

#include <stddef.h>

/* GD32F30x User Manual, Rev 3.4, sections 2.3.3, 2.3.6 and 2.4.2-2.4.5.
 * This address is in the first 512 KiB, so it uses FMC bank 0. */
enum {
    FMC_KEY0 = 0x40022004u,
    FMC_STAT0 = 0x4002200Cu,
    FMC_CTL0 = 0x40022010u,
    FMC_ADDR0 = 0x40022014u,
    FMC_STAT_BUSY = 1u << 0u,
    FMC_STAT_PGERR = 1u << 2u,
    FMC_STAT_WPERR = 1u << 4u,
    FMC_STAT_ENDF = 1u << 5u,
    FMC_CTL_PG = 1u << 0u,
    FMC_CTL_PER = 1u << 1u,
    FMC_CTL_MER = 1u << 2u,
    FMC_CTL_OBPG = 1u << 4u,
    FMC_CTL_OBER = 1u << 5u,
    FMC_CTL_START = 1u << 6u,
    FMC_CTL_LK = 1u << 7u,
    FMC_CTL_OBWEN = 1u << 9u,
    FMC_CTL_ERRIE = 1u << 10u,
    FMC_CTL_ENDIE = 1u << 12u,
    FMC_MAX_POLLS = 100000u
};

#define FMC_KEY_FIRST  UINT32_C(0x45670123)
#define FMC_KEY_SECOND UINT32_C(0xCDEF89AB)
#define FMC_STAT_FLAGS (FMC_STAT_PGERR | FMC_STAT_WPERR | FMC_STAT_ENDF)
#define FMC_CTL_UNSAFE (FMC_CTL_PG | FMC_CTL_PER | FMC_CTL_MER | \
                        FMC_CTL_OBPG | FMC_CTL_OBER | FMC_CTL_START | \
                        FMC_CTL_OBWEN)

#ifdef SETTINGS_FLASH_TEST
extern uint32_t settings_flash_test_read32(uint32_t address);
extern void settings_flash_test_write32(uint32_t address, uint32_t value);
extern uint16_t settings_flash_test_read16(uint32_t address);
extern void settings_flash_test_write16(uint32_t address, uint16_t value);
static uint32_t read32(uint32_t address)
{ return settings_flash_test_read32(address); }
static void write32(uint32_t address, uint32_t value)
{ settings_flash_test_write32(address, value); }
static uint16_t read16(uint32_t address)
{ return settings_flash_test_read16(address); }
static void write16(uint32_t address, uint16_t value)
{ settings_flash_test_write16(address, value); }
#else
static uint32_t read32(uint32_t address)
{ return *(volatile const uint32_t *)(uintptr_t)address; }
static void write32(uint32_t address, uint32_t value)
{ *(volatile uint32_t *)(uintptr_t)address = value; }
static uint16_t read16(uint32_t address)
{ return *(volatile const uint16_t *)(uintptr_t)address; }
static void write16(uint32_t address, uint16_t value)
{ *(volatile uint16_t *)(uintptr_t)address = value; }
#endif

_Static_assert(SETTINGS_FLASH_SECOND_PAGE_BASE + SETTINGS_FLASH_PAGE_BYTES ==
               SETTINGS_FLASH_PAGE_BASE, "Settings pages must be contiguous");

static bool in_journal(uint32_t address)
{
    return (address & 1u) == 0u && address >= SETTINGS_FLASH_SECOND_PAGE_BASE &&
           address < SETTINGS_FLASH_PAGE_END;
}

static bool journal_page_base(uint32_t base)
{
    return base == SETTINGS_FLASH_PAGE_BASE || base == SETTINGS_FLASH_SECOND_PAGE_BASE;
}

static bool wait_ready(void)
{
    for (unsigned i = 0u; i < FMC_MAX_POLLS; ++i)
        if ((read32(FMC_STAT0) & FMC_STAT_BUSY) == 0u) return true;
    return false;
}

bool settings_flash_read_halfword(uint32_t address, uint16_t *value)
{
    if (!value || !in_journal(address)) return false;
    *value = read16(address);
    return true;
}

bool settings_flash_page_is_blank(uint32_t base)
{
    if (!journal_page_base(base)) return false;
    for (uint32_t address = base; address < base + SETTINGS_FLASH_PAGE_BYTES; address += 2u)
        if (read16(address) != UINT16_MAX) return false;
    return true;
}

static bool unlock(void)
{
    uint32_t control = read32(FMC_CTL0);
    /* Another flash/option-byte operation is not ours to interrupt. */
    if ((control & ~(FMC_CTL_LK | FMC_CTL_ERRIE | FMC_CTL_ENDIE)) != 0u)
        return false;
    if ((control & FMC_CTL_LK) != 0u) {
        write32(FMC_KEY0, FMC_KEY_FIRST);
        write32(FMC_KEY0, FMC_KEY_SECOND);
        control = read32(FMC_CTL0);
    }
    return (control & FMC_CTL_LK) == 0u;
}

static bool relock(void)
{
    write32(FMC_CTL0, 0u);
    write32(FMC_STAT0, FMC_STAT_FLAGS);
    write32(FMC_CTL0, FMC_CTL_LK);
    return (read32(FMC_CTL0) & (FMC_CTL_UNSAFE | FMC_CTL_LK)) == FMC_CTL_LK;
}

bool settings_flash_erase_page(uint32_t base)
{
    if (!journal_page_base(base) || !wait_ready() || !unlock()) return false;
    write32(FMC_STAT0, FMC_STAT_FLAGS);
    write32(FMC_CTL0, FMC_CTL_PER);
    bool ok = false;
    if (read32(FMC_CTL0) == FMC_CTL_PER) {
        write32(FMC_ADDR0, base);
        write32(FMC_CTL0, FMC_CTL_PER | FMC_CTL_START);
        ok = wait_ready() &&
            (read32(FMC_STAT0) & FMC_STAT_FLAGS) == FMC_STAT_ENDF &&
            settings_flash_page_is_blank(base);
    }
    return relock() && ok;
}

bool settings_flash_program_halfword(uint32_t address, uint16_t value)
{
    if (!in_journal(address) || value == UINT16_MAX || !wait_ready() ||
        read16(address) != UINT16_MAX || !unlock()) return false;

    /* Errors and completion use write-one-to-clear. Never write BUSY. */
    write32(FMC_STAT0, FMC_STAT_FLAGS);
    if ((read32(FMC_STAT0) & (FMC_STAT_BUSY | FMC_STAT_PGERR |
                            FMC_STAT_WPERR)) != 0u) goto fail;
    if (read16(address) != UINT16_MAX) goto fail;

    /* Only the PG bit is set. No page/mass erase or option-byte command. */
    write32(FMC_CTL0, FMC_CTL_PG);
    if ((read32(FMC_CTL0) & FMC_CTL_PG) == 0u) goto fail;
    write16(address, value);
    if (!wait_ready()) goto fail;

    uint32_t status = read32(FMC_STAT0);
    bool ok = (status & (FMC_STAT_PGERR | FMC_STAT_WPERR)) == 0u &&
              (status & FMC_STAT_ENDF) != 0u && read16(address) == value;
    return relock() && ok;

fail:
    /* A timeout is reported as failure. On reset, the FMC lock is restored
     * by hardware even if an in-progress operation deferred this write. */
    (void)relock();
    return false;
}
