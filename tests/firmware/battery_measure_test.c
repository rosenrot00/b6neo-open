#include "battery_measure.h"
#include "naion_profile.h"
#include "calibration_fixture.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

enum {
    RCU_APB2EN = 0x40021018u, GPIOA_CTL0 = 0x40010800u,
    GPIOC_CTL0 = 0x40011000u,
    GPIOC_BOP = 0x40011010u, GPIOC_BC = 0x40011014u,
    ADC0_STAT = 0x40012400u, ADC0_CTL1 = 0x40012408u,
    ADC0_SAMPT0 = 0x4001240Cu, ADC0_SAMPT1 = 0x40012410u,
    ADC0_RSQ0 = 0x4001242Cu,
    ADC0_RSQ2 = 0x40012434u, ADC0_RDATA = 0x4001244Cu,
    CAL_BASE = 0x0807F800u
};
static uint32_t apb2en, gpioa, gpioc, mux, mux_writes, stat, ctl1, sampt0, sampt1, rsq0, rsq2;
static bool conversion_timeout;
static bool conversion_timeout_on_polarity;
static unsigned polarity_conversions;
static bool board_safe = true;
static bool board_idle;
bool board_idle_check(void)
{ return board_idle && mux == 0u; }
static bool conversion_timeout_on_cell4;
static uint32_t missing_mux, conversion_timeout_on_mux;
static bool pc2_ever_high;
static bool board_fault_after_mux;
static bool board_fault_on_pc2;
static unsigned board_disarms;
static unsigned muxed_conversions[4];
bool board_safe_check(void)
{ return board_safe && mux == 0u; }
bool board_passive_mux_check(uint8_t selector)
{
    uint32_t expected = ((selector & 1u) ? 4u : 0u) |
                        ((selector & 2u) ? 8u : 0u);
    return (board_safe || board_idle) && mux == expected;
}
void safe_io_disarm(void)
{
    ++board_disarms;
    mux = 0u;
    board_idle = false;
}
static uint16_t raw_pack = 2000u;
static uint16_t raw_polarity;
static uint16_t raw_cell[3] = {500u, 510u, 520u};

uint32_t battery_test_read32(uint32_t address)
{
    if (address >= CAL_BASE && address < CAL_BASE + 60u)
        return calibration_test_half_factors[(address - CAL_BASE) / 4u];
    switch (address) {
    case RCU_APB2EN: return apb2en;
    case GPIOA_CTL0: return gpioa;
    case GPIOC_CTL0: return gpioc;
    case ADC0_STAT:
        if (conversion_timeout_on_polarity && (rsq2 & 31u) == 10u) return 0u;
        if (conversion_timeout_on_cell4 && mux == 8u) return 0u;
        if (conversion_timeout_on_mux && conversion_timeout_on_mux == mux)
            return 0u;
        return conversion_timeout ? 0u : stat;
    case ADC0_CTL1: return ctl1;
    case ADC0_SAMPT0: return sampt0;
    case ADC0_SAMPT1: return sampt1;
    case ADC0_RSQ0: return rsq0;
    case ADC0_RSQ2: return rsq2;
    case ADC0_RDATA:
        if ((rsq2 & 31u) == 10u) return raw_polarity;
        if ((rsq2 & 31u) == 7u) return raw_pack;
        if ((rsq2 & 31u) == 3u) return raw_cell[0];
        if ((rsq2 & 31u) == 1u) return raw_cell[1];
        if ((rsq2 & 31u) == 2u)
            return missing_mux && mux == missing_mux ? 0u :
                   (uint16_t)(raw_cell[2] + 10u *
                   (mux == 8u ? 1u : mux == 12u ? 2u :
                    mux == 4u ? 3u : 0u));
        return 0u;
    default: assert(0); return 0u;
    }
}

void battery_test_write32(uint32_t address, uint32_t value)
{
    switch (address) {
    case RCU_APB2EN: apb2en = value; break;
    case GPIOA_CTL0: gpioa = value; break;
    case GPIOC_CTL0: gpioc = value; break;
    case GPIOC_BOP:
        if (value & 4u) pc2_ever_high = true;
        if ((value & 8u) && board_fault_after_mux) board_safe = false;
        if ((value & 4u) && board_fault_on_pc2) board_safe = false;
        mux |= value;
        ++mux_writes;
        break;
    case GPIOC_BC: mux &= ~value; ++mux_writes; break;
    case ADC0_STAT: stat = value; break;
    case ADC0_CTL1:
        ctl1 = value;
        if (value & (1u << 22u)) {
            stat = 2u;
            if ((rsq2 & 31u) == 10u) {
                assert((sampt0 & 7u) == 6u);
                ++polarity_conversions;
            }
            if ((rsq2 & 31u) == 2u) {
                if (mux == 8u) ++muxed_conversions[1];
                else if (mux == 12u) ++muxed_conversions[2];
                else if (mux == 4u) ++muxed_conversions[3];
            }
        }
        break;
    case ADC0_SAMPT0: sampt0 = value; break;
    case ADC0_SAMPT1: sampt1 = value; break;
    case ADC0_RSQ2: rsq2 = value; break;
    default: assert(0);
    }
}

static void test_connection_absence(void)
{
    uint16_t output_mv = 0u;
    /* A connected pack, or only the balance lead, must block update mode. */
    assert(!battery_update_sense_idle(&output_mv));
    raw_pack = 0u;
    assert(!battery_update_sense_idle(&output_mv));
    raw_cell[0] = raw_cell[1] = raw_cell[2] = 0u;
    assert(battery_update_sense_idle(&output_mv) && output_mv == 0u);
    assert(rsq2 == 11u && sampt1 == 0x13579BDFu && mux_writes == 0u);

    /* A small ADC offset is accepted; an actual cell voltage is not. */
    raw_pack = 1u;
    assert(battery_update_sense_idle(&output_mv));
    raw_pack = 288u; /* The unplugged device shows about 2.3 V here. */
    assert(battery_update_sense_idle(&output_mv) && output_mv == 2304u);
    raw_pack = 313u; /* 2.5 V or more is never an idle output. */
    assert(!battery_update_sense_idle(&output_mv) && output_mv == 2504u);
    raw_pack = 0u;
    raw_cell[0] = 40u;
    assert(!battery_update_sense_idle(&output_mv));
    raw_cell[0] = 0u;

    conversion_timeout = true;
    assert(!battery_update_sense_idle(&output_mv));
    conversion_timeout = false;
    ctl1 = 0u;
    assert(!battery_update_sense_idle(&output_mv));
    ctl1 = 1u;
    rsq2 = 7u;
    assert(!battery_update_sense_idle(&output_mv));
    rsq2 = 11u;

    raw_pack = 2000u;
    raw_cell[0] = 500u;
    raw_cell[1] = 510u;
    raw_cell[2] = 520u;
}

static void test_start_polarity(void)
{
    BatterySample sample = {0};
    raw_pack = 0u;
    raw_polarity = 1250u;
    assert(battery_read_start_pack(&sample));
    assert(!sample.pack_valid && !sample.reversed_polarity);
    raw_polarity = 1251u;
    assert(battery_read_start_pack(&sample));
    assert(!sample.pack_valid && sample.reversed_polarity);

    raw_pack = 249u; /* 1.992 V. */
    raw_polarity = 1500u;
    assert(battery_read_start_pack(&sample));
    assert(sample.pack_valid && sample.pack_mv == 1992u && sample.reversed_polarity);
    raw_pack = 250u; /* 2.000 V. */
    const unsigned before = polarity_conversions;
    assert(battery_read_start_pack(&sample));
    assert(sample.pack_valid && sample.pack_mv == 2000u && !sample.reversed_polarity);
    assert(polarity_conversions == before);

    raw_pack = 500u;
    assert(battery_read_pack(&sample));
    raw_pack = 0u;
    raw_polarity = 1251u;
    assert(battery_read_start_pack(&sample) && !sample.reversed_polarity);
    assert(!battery_read_pack(&sample)); /* Clear the idle filter on loss of OUT. */
    conversion_timeout_on_polarity = true;
    assert(!battery_read_start_pack(&sample));
    assert(!sample.reversed_polarity);
    assert(rsq2 == 11u && sampt0 == 0x2468ACE0u && sampt1 == 0x13579BDFu);
    conversion_timeout_on_polarity = false;
    raw_pack = 2000u;
    raw_polarity = 0u;
}

int main(void)
{
    uint16_t output_mv = 0u;
    assert(!battery_update_sense_idle(&output_mv)); /* Not initialized. */
    gpioa = 0xFFFFFFFFu;
    gpioc = 0x44222204u;
    ctl1 = 1u;
    sampt0 = 0x2468ACE0u;
    sampt1 = 0x13579BDFu;
    rsq2 = 11u;
    assert(battery_measure_init());
    assert((apb2en & 0x14u) == 0x14u);
    assert(gpioa == 0x00FF000Fu && gpioc == 0x44222200u);
    test_connection_absence();
    test_start_polarity();

    BatterySample s = {0};
    assert(battery_read_pack(&s));
    assert(s.pack_valid && s.pack_mv == 16000u);
    assert(rsq2 == 11u && sampt1 == 0x13579BDFu);
    raw_pack = 1000u;
    assert(battery_read_pack_now(&s));
    assert(s.pack_valid && s.pack_mv == 8000u);
    assert(battery_read_pack(&s));
    assert(s.pack_mv == 14400u); /* 0.8 old + 0.2 new. */
    assert(battery_read_passive_cells(&s));
    assert(s.cell_valid_mask == 7u && mux_writes == 0u);
    /* The passive scan keeps the third acquisition at mux positions 2, 3 and
     * 1. */
    raw_pack = 3145u; /* Fresh 25.160 V: six fixture cells sum to 25.200 V. */
    raw_cell[0] = 500u;
    raw_cell[1] = 510u;
    raw_cell[2] = 520u;
    for (unsigned i = 0u; i < 4u; ++i) muxed_conversions[i] = 0u;
    assert(battery_read_passive_cells6(&s));
    assert(s.cell_valid_mask == 0x3Fu);
    assert(s.cell_mv[0] == 4000u && s.cell_mv[1] == 4080u &&
           s.cell_mv[2] == 4160u && s.cell_mv[3] == 4240u &&
           s.cell_mv[4] == 4320u && s.cell_mv[5] == 4400u);
    assert(muxed_conversions[1] == 108u &&
           muxed_conversions[2] == 108u &&
           muxed_conversions[3] == 108u);
    assert(mux == 0u && pc2_ever_high &&
           rsq2 == 11u && sampt1 == 0x13579BDFu);
    assert(!battery_passive_mux_faulted());

    /* A low C2 ends cell detection before any access to the higher taps. */
    raw_cell[1] = 250u;
    pc2_ever_high = false;
    uint32_t mux_writes_before = mux_writes;
    assert(!battery_read_passive_cells6(&s));
    assert(s.cell_valid_mask == 0x01u && s.cell_mv[0] == 4000u &&
           s.cell_mv[1] == 0u && s.cell_mv[2] == 0u &&
           s.cell_mv[3] == 0u && s.cell_mv[4] == 0u &&
           s.cell_mv[5] == 0u);
    assert(mux_writes == mux_writes_before && !pc2_ever_high);
    raw_cell[2] = 188u;
    assert(battery_read_passive_cells6_with_floor(&s, NAION_TAP_PRESENT_MV));
    assert(s.cell_valid_mask == 0x3Fu && s.cell_mv[1] == 2000u &&
           s.cell_mv[2] == 1504u && s.cell_mv[5] == 1744u && mux == 0u);
    missing_mux = 12u;
    assert(!battery_read_passive_cells6_with_floor(&s, NAION_TAP_PRESENT_MV));
    assert(s.cell_valid_mask == 0x0Fu && s.cell_mv[4] == 0u && mux == 0u);
    missing_mux = 0u;
    raw_cell[2] = 520u;
    raw_cell[1] = 510u;

    /* The same four physical taps must be visible with OUT open, at
     * its unloaded offset, at a misleading 3S voltage, or at pack voltage. */
    const uint16_t out_cases[] = {0u, 288u, 1530u, 2060u};
    missing_mux = 12u; /* C5 is the first absent tap. */
    for (unsigned i = 0u; i < sizeof(out_cases) / sizeof(out_cases[0]); ++i) {
        raw_pack = out_cases[i];
        for (unsigned j = 0u; j < 4u; ++j) muxed_conversions[j] = 0u;
        assert(!battery_read_passive_cells6(&s));
        assert(s.cell_valid_mask == 0x0Fu && s.cell_mv[3] == 4240u &&
               s.cell_mv[4] == 0u && s.cell_mv[5] == 0u);
        assert(muxed_conversions[1] == 108u &&
               muxed_conversions[2] == 108u &&
               muxed_conversions[3] == 0u && mux == 0u);
        assert(!battery_passive_mux_faulted());
    }

    raw_pack = 0u;
    missing_mux = 0u;
    assert(battery_read_passive_cells6(&s));
    assert(s.cell_valid_mask == 0x3Fu && s.cell_mv[5] == 4400u &&
           mux == 0u);

    missing_mux = 4u; /* C6 is the first absent tap on 5S. */
    for (unsigned i = 0u; i < 4u; ++i) muxed_conversions[i] = 0u;
    assert(!battery_read_passive_cells6(&s));
    assert(s.cell_valid_mask == 0x1Fu && s.cell_mv[5] == 0u);
    assert(muxed_conversions[1] == 108u &&
           muxed_conversions[2] == 108u &&
           muxed_conversions[3] == 108u && mux == 0u);

    raw_pack = 3145u;
    missing_mux = 12u; /* C5 absent despite 6S-sized pack voltage. */
    assert(!battery_read_passive_cells6(&s));
    assert(s.cell_valid_mask == 0x0Fu &&
           s.cell_mv[3] == 4240u && s.cell_mv[4] == 0u &&
           s.cell_mv[5] == 0u && mux == 0u);
    missing_mux = 0u;
    conversion_timeout_on_mux = 4u; /* C6 ADC fails. */
    assert(!battery_read_passive_cells6(&s));
    assert(s.cell_valid_mask == 0x1Fu && s.cell_mv[5] == 0u &&
           mux == 0u && !battery_passive_mux_faulted());
    conversion_timeout_on_mux = 0u;

    board_fault_on_pc2 = true;
    unsigned disarms_before = board_disarms;
    assert(!battery_read_passive_cells6(&s));
    assert(s.cell_valid_mask == 0u && mux == 0u &&
           battery_passive_mux_faulted() &&
           board_disarms == disarms_before + 1u);
    board_fault_on_pc2 = false;
    board_safe = true;
    assert(battery_measure_init());
    assert(!battery_passive_mux_faulted());
    puts("battery measurements OK");
    return 0;
}
