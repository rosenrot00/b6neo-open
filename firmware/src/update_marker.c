#include "update_marker.h"
#include "safe_io.h"

#include <stdint.h>

/* The bootloader reads the two-byte command and the following 16-byte
 * descriptor from its flash page. Write the requested mode before resetting. */
enum {
    MARKER_ADDRESS = 0x0807E800u,
    MARKER_PAGE_HALFWORDS = 1024u,
    MARKER_WIZARD = 0xAA55u,
    MARKER_APPLICATION = 0x55AAu,
    FMC_KEY0 = 0x40022004u,
    FMC_STAT0 = 0x4002200Cu,
    FMC_CTL0 = 0x40022010u,
    FMC_ADDR0 = 0x40022014u,
    FMC_BUSY = 1u << 0u,
    FMC_PGERR = 1u << 2u,
    FMC_WPERR = 1u << 4u,
    FMC_ENDF = 1u << 5u,
    FMC_PG = 1u << 0u,
    FMC_PER = 1u << 1u,
    FMC_MER = 1u << 2u,
    FMC_OBPG = 1u << 4u,
    FMC_OBER = 1u << 5u,
    FMC_START = 1u << 6u,
    FMC_LK = 1u << 7u,
    FMC_OBWEN = 1u << 9u,
    FMC_ERRIE = 1u << 10u,
    FMC_ENDIE = 1u << 12u,
    FMC_MAX_POLLS = 100000u
};

#define FMC_KEY_FIRST  UINT32_C(0x45670123)
#define FMC_KEY_SECOND UINT32_C(0xCDEF89AB)
#define FMC_STATUS_FLAGS (FMC_PGERR | FMC_WPERR | FMC_ENDF)
#define FMC_UNSAFE (FMC_PG | FMC_PER | FMC_MER | FMC_OBPG | FMC_OBER | \
                    FMC_START | FMC_OBWEN)

static uint16_t saved_page[MARKER_PAGE_HALFWORDS];

#ifdef UPDATE_MARKER_TEST
extern uint32_t update_marker_test_read32(uint32_t address);
extern void update_marker_test_write32(uint32_t address, uint32_t value);
extern uint16_t update_marker_test_read16(uint32_t address);
extern void update_marker_test_write16(uint32_t address, uint16_t value);
static uint32_t read32(uint32_t address)
{ return update_marker_test_read32(address); }
static void write32(uint32_t address, uint32_t value)
{ update_marker_test_write32(address, value); }
static uint16_t read16(uint32_t address)
{ return update_marker_test_read16(address); }
static void write16(uint32_t address, uint16_t value)
{ update_marker_test_write16(address, value); }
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

void update_marker_read_prefix(uint8_t prefix[UPDATE_MARKER_PREFIX_SIZE])
{
    for (unsigned i = 0u; i < UPDATE_MARKER_PREFIX_SIZE; i += 2u) {
        uint16_t word = read16(MARKER_ADDRESS + i);
        prefix[i] = (uint8_t)word;
        prefix[i + 1u] = (uint8_t)(word >> 8u);
    }
}

static bool descriptor_matches(void)
{
    enum { DESCRIPTOR_OFFSET = 2u, VERSION_OFFSET = 11u, VERSION_LENGTH = 2u };
    static const uint8_t descriptor_layout[] = {
        '1', '0', '0', '1', '9', '8', 1u, 0u, 0u, 0u, 0u, 0u, 0u, 1u, 0u, 0u
    };
    uint8_t prefix[UPDATE_MARKER_PREFIX_SIZE];
    update_marker_read_prefix(prefix);
    /* The version belongs to the saved descriptor and varies across units. */
    for (unsigned i = 0u; i < sizeof descriptor_layout; ++i) {
        if (i >= VERSION_OFFSET && i < VERSION_OFFSET + VERSION_LENGTH)
            continue;
        if (prefix[DESCRIPTOR_OFFSET + i] != descriptor_layout[i])
            return false;
    }
    return true;
}

bool update_marker_has_idle_prefix(void)
{
    uint16_t marker = read16(MARKER_ADDRESS);
    return (marker == UINT16_MAX || marker == MARKER_APPLICATION) &&
           descriptor_matches();
}

static bool fmc_ready(void)
{
    for (unsigned i = 0u; i < FMC_MAX_POLLS; ++i)
        if ((read32(FMC_STAT0) & FMC_BUSY) == 0u) return true;
    return false;
}

static bool relock(void)
{
    /* Clear PG and every other command before setting the lock bit. */
    write32(FMC_CTL0, 0u);
    write32(FMC_STAT0, FMC_STATUS_FLAGS);
    write32(FMC_CTL0, FMC_LK);
    uint32_t control = read32(FMC_CTL0);
    return (control & (FMC_LK | FMC_UNSAFE)) == FMC_LK;
}

static bool operation_completed(void)
{
    if (!fmc_ready()) return false;
    uint32_t status = read32(FMC_STAT0);
    return (status & FMC_STATUS_FLAGS) == FMC_ENDF;
}

static bool program_halfword(uint32_t address, uint16_t value)
{
    if (read16(address) != UINT16_MAX) return false;
    write32(FMC_STAT0, FMC_STATUS_FLAGS);
    write32(FMC_CTL0, FMC_PG);
    if (read32(FMC_CTL0) != FMC_PG) return false;
    write16(address, value);
    return operation_completed() && read16(address) == value;
}

static bool restore_marker_page(void)
{
    /* The old marker and the request have opposing bit patterns. Erase only
     * their page and restore every other halfword from RAM before committing. */
    for (unsigned i = 0u; i < MARKER_PAGE_HALFWORDS; ++i)
        saved_page[i] = read16(MARKER_ADDRESS + i * 2u);
    if (saved_page[0] != MARKER_APPLICATION) return false;

    write32(FMC_STAT0, FMC_STATUS_FLAGS);
    write32(FMC_CTL0, FMC_PER);
    if (read32(FMC_CTL0) != FMC_PER) return false;
    write32(FMC_ADDR0, MARKER_ADDRESS);
    write32(FMC_CTL0, FMC_PER | FMC_START);
    if (!operation_completed()) return false;

    for (unsigned i = 1u; i < MARKER_PAGE_HALFWORDS; ++i) {
        const uint32_t address = MARKER_ADDRESS + i * 2u;
        if (saved_page[i] != UINT16_MAX &&
            !program_halfword(address, saved_page[i]))
            return false;
        if (read16(address) != saved_page[i]) return false;
    }
    return true;
}

bool update_marker_prepare(void)
{
    if (!board_safe_check() || !descriptor_matches() || !fmc_ready())
        return false;
    const uint16_t marker = read16(MARKER_ADDRESS);
    if (marker == MARKER_WIZARD) return true;
    if (marker != UINT16_MAX && marker != MARKER_APPLICATION) return false;
    uint32_t control = read32(FMC_CTL0);
    if ((control & FMC_UNSAFE) != 0u ||
        (control & ~(FMC_LK | FMC_ERRIE | FMC_ENDIE)) != 0u)
        return false;
    if ((control & FMC_LK) != 0u) {
        write32(FMC_KEY0, FMC_KEY_FIRST);
        write32(FMC_KEY0, FMC_KEY_SECOND);
        control = read32(FMC_CTL0);
        if ((control & FMC_LK) != 0u) return false;
    }

    const bool ready = board_safe_check() && fmc_ready() &&
                       read16(MARKER_ADDRESS) == marker && descriptor_matches();
    const bool written = ready &&
                         (marker == UINT16_MAX || restore_marker_page()) &&
                         program_halfword(MARKER_ADDRESS, MARKER_WIZARD);
    if (!relock()) return false;
    return written && descriptor_matches() && board_safe_check();
}
