#include "fwdgt.h"

#include <stdint.h>

/* The free watchdog uses IRC40K and is serviced by the control loop. */
enum {
    RCU_RSTSCK = 0x40021024u,
    FWDGT_CTL  = 0x40003000u,
    FWDGT_PSC  = 0x40003004u,
    FWDGT_RLD  = 0x40003008u,
    FWDGT_STAT = 0x4000300Cu,
    IRC40KEN   = 1u,
    IRC40KSTB  = 2u,
    FWDGT_BUSY = 3u,
    READY_POLLS = 2000000u
};

#ifdef FWDGT_TEST
extern uint32_t fwdgt_test_read32(uint32_t address);
extern void fwdgt_test_write32(uint32_t address, uint32_t value);
static uint32_t read32(uint32_t address)
{ return fwdgt_test_read32(address); }
static void write32(uint32_t address, uint32_t value)
{ fwdgt_test_write32(address, value); }
#else
static uint32_t read32(uint32_t address)
{ return *(volatile const uint32_t *)(uintptr_t)address; }
static void write32(uint32_t address, uint32_t value)
{ *(volatile uint32_t *)(uintptr_t)address = value; }
#endif

static bool wait_set(uint32_t address, uint32_t mask)
{
    for (uint32_t polls = READY_POLLS; polls != 0u; --polls)
        if ((read32(address) & mask) == mask) return true;
    return false;
}

static bool wait_clear(uint32_t address, uint32_t mask)
{
    for (uint32_t polls = READY_POLLS; polls != 0u; --polls)
        if ((read32(address) & mask) == 0u) return true;
    return false;
}

bool fwdgt_start(void)
{
    write32(RCU_RSTSCK, read32(RCU_RSTSCK) | IRC40KEN);
    if (!wait_set(RCU_RSTSCK, IRC40KSTB)) return false;

    write32(FWDGT_CTL, 0xCCCCu); /* Start: independent IRC40K counter. */
    write32(FWDGT_CTL, 0x5555u); /* Unlock prescaler and reload. */
    write32(FWDGT_PSC, 6u);     /* IRC40K / 256. */
    write32(FWDGT_RLD, 512u);
    if (!wait_clear(FWDGT_STAT, FWDGT_BUSY)) return false;
    fwdgt_feed();
    return true;
}

void fwdgt_feed(void)
{
    write32(FWDGT_CTL, 0xAAAAu);
}
