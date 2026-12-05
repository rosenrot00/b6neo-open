#include "monotonic.h"

#include <stdint.h>

#define DEMCR          UINT32_C(0xE000EDFC)
#define DWT_CTRL       UINT32_C(0xE0001000)
#define DWT_CYCCNT     UINT32_C(0xE0001004)
#define DEMCR_TRCENA   (UINT32_C(1) << 24u)
#define DWT_CYCCNTENA UINT32_C(1)
#define DWT_NOCYCCNT  (UINT32_C(1) << 25u)

#ifdef MONOTONIC_TEST
extern uint32_t monotonic_test_read(uint32_t address);
extern void monotonic_test_write(uint32_t address, uint32_t value);
static uint32_t read32(uint32_t address)
{ return monotonic_test_read(address); }
static void write32(uint32_t address, uint32_t value)
{ monotonic_test_write(address, value); }
#else
static uint32_t read32(uint32_t address)
{ return *(volatile const uint32_t *)(uintptr_t)address; }
static void write32(uint32_t address, uint32_t value)
{ *(volatile uint32_t *)(uintptr_t)address = value; }
#endif

static bool hardware;
static uint32_t ticks_per_ms;
static uint32_t last_cycle;
static uint32_t remainder_cycles;
static uint32_t elapsed_ms;

bool monotonic_init(uint32_t cycles_per_ms)
{
    hardware = false;
    elapsed_ms = 0u;
    remainder_cycles = 0u;
    ticks_per_ms = cycles_per_ms;
    if (cycles_per_ms < 1000u || cycles_per_ms > 1000000u) return false;
    write32(DEMCR, read32(DEMCR) | DEMCR_TRCENA);
    if (read32(DWT_CTRL) & DWT_NOCYCCNT) return false;
    write32(DWT_CTRL, read32(DWT_CTRL) | DWT_CYCCNTENA);
    if ((read32(DWT_CTRL) & DWT_CYCCNTENA) == 0u) return false;
    write32(DWT_CYCCNT, 0u);
    uint32_t before = read32(DWT_CYCCNT);
    for (volatile unsigned i = 0u; i < 64u; ++i) { }
    uint32_t after = read32(DWT_CYCCNT);
    if (after == before) return false;
    last_cycle = after;
    hardware = true;
    return true;
}

uint32_t monotonic_ms(void)
{
    if (!hardware) return elapsed_ms;
    uint32_t current = read32(DWT_CYCCNT);
    uint32_t delta = current - last_cycle; /* unsigned wrap is intentional */
    last_cycle = current;
    elapsed_ms += delta / ticks_per_ms;
    remainder_cycles += delta % ticks_per_ms;
    if (remainder_cycles >= ticks_per_ms) {
        remainder_cycles -= ticks_per_ms;
        ++elapsed_ms;
    }
    return elapsed_ms;
}

void monotonic_advance_ms(uint32_t milliseconds)
{
    if (!hardware) elapsed_ms += milliseconds;
}
