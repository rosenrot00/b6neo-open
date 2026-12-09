#include "control_adc.h"
#include "calibration_fixture.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

enum {
    RCU_APB2EN = 0x40021018u,
    GPIOA_CTL0 = 0x40010800u,
    GPIOC_CTL0 = 0x40011000u,
    GPIOC_BOP = 0x40011010u,
    GPIOC_BC = 0x40011014u,
    ADC0_STAT = 0x40012400u,
    ADC0_CTL0 = 0x40012404u,
    ADC0_CTL1 = 0x40012408u,
    ADC0_SAMPT0 = 0x4001240Cu,
    ADC0_SAMPT1 = 0x40012410u,
    ADC0_RSQ0 = 0x4001242Cu,
    ADC0_RSQ2 = 0x40012434u,
    ADC0_RDATA = 0x4001244Cu,
    CAL_BASE = 0x0807F800u,
    RCU_AHBEN = 0x40021014u, ADC0_RSQ1 = 0x40012430u,
    DMA0_INTF = 0x40020000u, DMA0_INTC = 0x40020004u,
    DMA0_CH0_CTL = 0x40020008u, DMA0_CH0_CNT = 0x4002000Cu,
    DMA0_CH0_PADDR = 0x40020010u
};

#define DWT_CTRL UINT32_C(0xE0001000)
#define DWT_CYCCNT UINT32_C(0xE0001004)

static uint32_t apb2en, gpioa, gpioc, mux, adc_stat, adc_ctl1, sample_time;
static uint32_t sample_time0;
static uint32_t sequence, sequence_length, dwt_ctrl;
static uint64_t elapsed_cycles;
static uint32_t cycles_per_conversion;
static unsigned conversions, mux_high_writes, pc2_high_writes, disarms;
static uint8_t selected_mux[6];
static unsigned selected_count;
static unsigned timeout_channel;
static uint32_t timeout_mux;
static uint16_t pack_raw, polarity_raw;
static uint16_t input_raw, cell1_raw, cell2_raw, current_raw;
static unsigned fault_on_conversion;
static bool calibration_good, safe_board, idle_board, dwt_running;
static bool fault_after_mux;
static bool active_board;
static bool verify_interleaved_scan, verify_balance_only;
static uint8_t active_fail_selector;
static bool current_outlier;
static bool voltage_outlier;
static uint16_t charge_c2_raw;
static uint8_t connected_cell_count;
static volatile uint16_t *dma_buffer;
static uint32_t ahben, adc_ctl0, sequence_middle, dma_flags, dma_control, dma_count;
static unsigned dma_triggers;
static bool dma_error;

void control_adc_test_dma_buffer(volatile uint16_t *buffer)
{ dma_buffer = buffer; }

static void reset(void)
{
    apb2en = 0u;
    gpioa = 0x44444444u;
    gpioc = 0x44222204u;
    mux = 0u;
    adc_stat = 0u;
    adc_ctl1 = 1u | (7u << 17u) | (1u << 20u);
    sample_time = 0x13579BDFu;
    sample_time0 = 0x2468ACE0u;
    sequence = 0xABC0000Bu;
    sequence_length = 0u;
    dwt_ctrl = 1u;
    elapsed_cycles = 0u;
    cycles_per_conversion = 10000u;
    conversions = mux_high_writes = pc2_high_writes = disarms = 0u;
    selected_count = 0u;
    timeout_channel = 99u;
    timeout_mux = 0u;
    pack_raw = 1850u;
    polarity_raw = 1000u;
    input_raw = 1500u;
    cell1_raw = 463u;
    cell2_raw = 462u;
    current_raw = 2100u;
    fault_on_conversion = 0u;
    calibration_good = safe_board = dwt_running = true;
    idle_board = false;
    active_board = false;
    verify_interleaved_scan = verify_balance_only = false;
    active_fail_selector = 0xFFu;
    fault_after_mux = false;
    current_outlier = false;
    voltage_outlier = false;
    charge_c2_raw = 0u;
    connected_cell_count = 0u;
    ahben = 0u;
    adc_ctl0 = dma_control = dma_count = dma_triggers = 0u;
    dma_flags = 1u << 9u; /* Another DMA channel's flags must survive. */
    sequence_middle = 0x05050505u;
    dma_buffer = 0;
    dma_error = false;
}

uint32_t control_adc_test_read32(uint32_t address)
{
    if (address >= CAL_BASE && address < CAL_BASE + 60u)
        return calibration_test_half_factors[(address - CAL_BASE) / 4u];
    switch (address) {
    case RCU_APB2EN: return apb2en;
    case GPIOA_CTL0: return gpioa;
    case GPIOC_CTL0: return gpioc;
    case ADC0_STAT: return adc_stat;
    case RCU_AHBEN: return ahben;
    case ADC0_RSQ1: return sequence_middle;
    case DMA0_INTF: return dma_flags;
    case DMA0_CH0_CTL: return dma_control;
    case DMA0_CH0_CNT: return dma_count;
    case ADC0_CTL0: return adc_ctl0;
    case ADC0_CTL1: return adc_ctl1;
    case ADC0_SAMPT1: return sample_time;
    case ADC0_SAMPT0: return sample_time0;
    case ADC0_RSQ0: return sequence_length;
    case ADC0_RSQ2: return sequence;
    case ADC0_RDATA:
        if (verify_interleaved_scan) {
            static const uint8_t channels[20] = {
                3u, 1u, 2u, 2u, 2u, 2u, 2u, 2u, 2u, 2u,
                2u, 2u, 4u, 5u, 11u, 7u, 4u, 6u, 4u, 10u
            };
            static const uint8_t selectors[20] = {
                0u, 0u, 0u, 2u, 2u, 2u, 3u, 3u, 3u, 1u,
                1u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u
            };
            unsigned rank = (conversions - 1u) / 36u;
            if (verify_balance_only && rank >= 12u) ++rank;
            unsigned channel = sequence & 31u;
            assert(rank < 20u && channel == channels[rank]);
            unsigned shift = 3u * (channel < 10u ? channel : channel - 10u);
            unsigned code = ((channel < 10u ? sample_time : sample_time0)
                             >> shift) & 7u;
            assert(code == (rank < 12u ? 7u : 6u));
            unsigned expected_mux = ((selectors[rank] & 1u) ? 4u : 0u) |
                                    ((selectors[rank] & 2u) ? 8u : 0u);
            assert(mux == expected_mux);
        }
        switch (sequence & 31u) {
        case 5u: return input_raw; /* Input: 12.000 V by default. */
        case 7u:
            if (voltage_outlier && conversions == 7u) return 0u;
            if (voltage_outlier && conversions == 12u) return 4095u;
            return pack_raw;
        case 3u:
            if (voltage_outlier && conversions == 15u) return 0u;
            if (voltage_outlier && conversions == 20u) return 4095u;
            return cell1_raw; /* C1: 3.704 V by default. */
        case 1u:
            if (verify_interleaved_scan) return charge_c2_raw;
            return cell2_raw; /* C2: 3.696 V by default. */
        case 2u:
            if (verify_interleaved_scan) {
                unsigned cell = mux == 8u ? 4u : mux == 12u ? 5u :
                                mux == 4u ? 6u : 3u;
                if (cell > connected_cell_count) return 0u;
            }
            return mux == 8u ? 464u : mux == 12u ? 465u :
                   mux == 4u ? 466u : 461u;
        case 4u:
            if (current_outlier && conversions == 17u) return 4095u;
            if (current_outlier && conversions == 48u) return 1u;
            return current_raw; /* Charge current by default. */
        case 6u: return 1000u;
        case 10u: return polarity_raw;
        case 11u: return 1000u;
        default: assert(0); return 0u;
        }
    case DWT_CTRL: return dwt_ctrl;
    case DWT_CYCCNT: return (uint32_t)elapsed_cycles;
    default: assert(0); return 0u;
    }
}

void control_adc_test_write32(uint32_t address, uint32_t value)
{
    switch (address) {
    case RCU_AHBEN: ahben = value; return;
    case ADC0_CTL0: adc_ctl0 = value; return;
    case ADC0_RSQ0: sequence_length = value; return;
    case ADC0_RSQ1: sequence_middle = value; return;
    case DMA0_INTC: dma_flags &= ~value; return;
    case DMA0_CH0_PADDR: assert(value == ADC0_RDATA); return;
    case DMA0_CH0_CTL: dma_control = value; return;
    case DMA0_CH0_CNT: assert(value == 36u); dma_count = value; return;
    case RCU_APB2EN: apb2en = value; return;
    case GPIOA_CTL0: gpioa = value; return;
    case GPIOC_CTL0: gpioc = value; return;
    case GPIOC_BOP:
        if (value & 4u) ++pc2_high_writes;
        if (value & 8u) {
            ++mux_high_writes;
            if (fault_after_mux) safe_board = false;
        }
        mux |= value;
        if (value & 12u) {
            assert(selected_count < sizeof selected_mux);
            selected_mux[selected_count++] = (uint8_t)mux;
        }
        return;
    case GPIOC_BC: mux &= ~value; return;
    case ADC0_STAT: adc_stat = value; return;
    case ADC0_CTL1:
        adc_ctl1 = value;
        if (value & (1u << 22u)) {
            if (value & (1u << 8u)) {
                assert((adc_ctl0 & (1u << 8u)) && (dma_control & 1u) &&
                       dma_buffer && (sequence_length >> 20u) == 11u);
                assert(sequence_middle == sequence);
                ++dma_triggers;
                if (dma_error) {
                    dma_flags |= 8u;
                    return;
                }
                for (unsigned i = 0u; i < 12u; ++i) {
                    ++conversions;
                    if (fault_on_conversion && conversions >= fault_on_conversion)
                        safe_board = false;
                    if (dwt_running) elapsed_cycles += cycles_per_conversion;
                    if ((sequence & 31u) == timeout_channel ||
                        (timeout_mux && (sequence & 31u) == 2u && mux == timeout_mux))
                        return;
                    dma_buffer[36u - dma_count] =
                        (uint16_t)control_adc_test_read32(ADC0_RDATA);
                    --dma_count;
                }
                if (!dma_count) dma_flags |= 2u;
                adc_stat = 2u;
                return;
            }
            ++conversions;
            if (fault_on_conversion && conversions >= fault_on_conversion)
                safe_board = false;
            if (dwt_running) elapsed_cycles += cycles_per_conversion;
            if ((sequence & 31u) != timeout_channel &&
                !(timeout_mux && (sequence & 31u) == 2u &&
                  mux == timeout_mux))
                adc_stat = 2u;
        }
        return;
    case ADC0_SAMPT1: sample_time = value; return;
    case ADC0_SAMPT0: sample_time0 = value; return;
    case ADC0_RSQ2: sequence = value; return;
    default: assert(0); return;
    }
}

uint32_t control_adc_test_now_ms(void)
{ return 1000u + (uint32_t)(elapsed_cycles / 72000u); }

void control_adc_test_delay_ms(uint32_t milliseconds)
{ elapsed_cycles += (uint64_t)milliseconds * 72000u; }

bool calibration_block_valid(const uint32_t words[15])
{
    return calibration_good &&
           words[0] == calibration_test_half_factors[0] &&
           words[14] == calibration_test_half_factors[14];
}

bool input_voltage_from_adc(uint16_t raw, uint32_t factor_bits,
                            uint16_t *millivolts)
{
    assert(factor_bits == calibration_test_half_factors[6]);
    if (!millivolts || raw > 4095u) return false;
    *millivolts = (uint16_t)(raw * 8u);
    return true;
}

bool output_current_from_adc(uint16_t raw, uint32_t zero_bits,
                             uint32_t gain_bits, bool pack_valid,
                             uint16_t pack_mv, OutputCurrentSample *sample)
{
    assert(zero_bits == calibration_test_half_factors[12]);
    assert(gain_bits == calibration_test_half_factors[9]);
    assert(pack_valid && pack_mv == (pack_raw ? (uint16_t)(pack_raw * 8u) : 1u));
    if (raw == 0u) return false;
    assert(raw == 2100u || raw == 2050u || raw == 1532u ||
           raw == 2047u || raw == 2048u || raw == 1880u);
    *sample = (OutputCurrentSample){
        .raw_valid = true,
        .current_valid = true,
        .direction = raw < 2048u ? OUTPUT_CURRENT_DISCHARGE :
                     raw == 2048u ? OUTPUT_CURRENT_ZERO : OUTPUT_CURRENT_CHARGE,
        .current_ma = raw == 1532u ? 4692u : raw == 1880u ? 1380u :
                      raw == 2047u ? 10u : raw == 2048u ? 0u : raw == 2050u ? 80u : 405u
    };
    return true;
}

bool board_safe_check(void)
{ return safe_board && mux == 0u; }

bool board_idle_check(void)
{ return idle_board && mux == 0u; }

bool board_passive_mux_check(uint8_t selector)
{
    uint32_t expected = ((selector & 1u) ? 4u : 0u) |
                        ((selector & 2u) ? 8u : 0u);
    return (safe_board || idle_board) && mux == expected;
}

static bool active_mux_check(void *context, uint8_t selector)
{
    (void)context;
    uint32_t expected = ((selector & 1u) ? 4u : 0u) |
                        ((selector & 2u) ? 8u : 0u);
    return active_board && selector != active_fail_selector &&
           mux == expected;
}

typedef struct {
    unsigned calls;
    bool accept;
    bool discharge;
} CurrentRankCapture;

static bool capture_current_rank(void *context, const OutputCurrentSample *current,
                                 uint16_t charge_filtered_ma, uint16_t discharge_filtered_ma,
                                 uint32_t sampled_at_ms)
{
    static const unsigned at_conversion[] = {468u, 612u, 684u};
    CurrentRankCapture *capture = context;
    (void)sampled_at_ms;
    assert(capture->calls < 3u && conversions == at_conversion[capture->calls]);
    assert(mux == 0u);
    if (capture->discharge) {
        assert(current->direction == OUTPUT_CURRENT_DISCHARGE && current->current_ma == 1380u);
        assert(charge_filtered_ma == 0u && discharge_filtered_ma == 1380u);
    } else {
        assert(current->direction == OUTPUT_CURRENT_CHARGE && current->current_ma == 80u);
        assert(charge_filtered_ma == 80u && discharge_filtered_ma == 0u);
    }
    ++capture->calls;
    return capture->accept;
}

void safe_io_disarm(void)
{ mux = 0u; safe_board = true; idle_board = false; ++disarms; }

int main(void)
{
    reset();
    assert(control_adc_init());
    pack_raw = 1386u; /* 3S sum = 11.088 V. */
    assert((apb2en & 0x14u) == 0x14u);
    assert(gpioa == 0x00000004u && gpioc == 0x44222200u);
    ControlAdcFrame frame;
    assert(control_adc_sample(3u, &frame) == CONTROL_ADC_OK);
    assert(frame.status == CONTROL_ADC_OK && !frame.control_qualified);
    assert(frame.cells == 3u && frame.cell_valid_mask == 7u);
    assert(frame.input_mv == 12000u && frame.pack_mv == 11088u);
    assert(frame.cell_mv[0] == 3704u && frame.cell_mv[1] == 3696u &&
           frame.cell_mv[2] == 3688u);
    assert(frame.current_direction == OUTPUT_CURRENT_CHARGE &&
           frame.current_ma == 405u);
    assert(frame.first_sample_at_ms[CONTROL_ADC_INPUT] == 1000u);
    assert(frame.first_sample_at_ms[CONTROL_ADC_CELL1] >=
           frame.first_sample_at_ms[CONTROL_ADC_PACK]);
    assert(frame.first_sample_cycle[CONTROL_ADC_PACK] >
           frame.first_sample_cycle[CONTROL_ADC_INPUT]);
    assert(frame.last_sample_cycle[CONTROL_ADC_CURRENT] >
           frame.first_sample_cycle[CONTROL_ADC_CURRENT]);
    assert(conversions == 24u && mux_high_writes == 0u);
    assert(sequence == 0xABC0000Bu && sample_time == 0x13579BDFu);
    reset();
    assert(control_adc_init());
    pack_raw = 2400u;
    cycles_per_conversion = 500u;
    assert(control_adc_sample_pack_only(15u, &frame) == CONTROL_ADC_OK);
    assert(frame.cells == 15u && frame.pack_mv == 19200u);
    assert(frame.cell_valid_mask == 0u && frame.current_ma == 405u);
    assert(mux == 0u && selected_count == 0u);
    assert(control_adc_sample_pack_only(16u, &frame) == CONTROL_ADC_BAD_ARGUMENT);

    reset();
    assert(control_adc_init());
    pack_raw = 0u;
    current_raw = 2048u;
    assert(control_adc_sample_dc_output(&frame) == CONTROL_ADC_OK);
    assert(frame.input_mv == 12000u && frame.pack_mv == 0u && frame.current_ma == 0u);
    assert(frame.cell_valid_mask == 0u && selected_count == 0u);
    assert(control_adc_sample_pack_only(1u, &frame) == CONTROL_ADC_VALUE_FAULT);
    assert(frame.value_detail == CONTROL_ADC_VALUE_PACK);

    reset();
    assert(control_adc_init());
    pack_raw = 463u; /* One cell: pack and C1 both 3.704 V. */
    current_outlier = true;
    assert(control_adc_sample(1u, &frame) == CONTROL_ADC_OK);
    assert(conversions == 48u && frame.current_ma == 405u);
    assert(frame.current_direction == OUTPUT_CURRENT_CHARGE);
    assert(sequence == 0xABC0000Bu && sample_time == 0x13579BDFu);

    reset();
    assert(control_adc_init());
    pack_raw = 463u;
    voltage_outlier = true;
    assert(control_adc_sample_charge(&frame) == CONTROL_ADC_OK);
    assert(conversions == 56u && frame.pack_mv == 3704u &&
           frame.cell_mv[0] == 3704u && disarms == 0u);

    reset();
    assert(control_adc_init());
    safe_board = false;
    assert(control_adc_sample(6u, &frame) == CONTROL_ADC_MUX_UNSAFE);
    assert(conversions == 0u && mux_high_writes == 0u);
    assert(frame.input_mv == 0u && frame.cell_valid_mask == 0u);
    assert(disarms == 1u && safe_board);

    reset();
    assert(control_adc_init());
    safe_board = false;
    active_board = true;
    pack_raw = 2781u; /* C1-C6 sum: 22.248 V. */
    assert(control_adc_sample_with_mux_check(
               6u, active_mux_check, 0, &frame) == CONTROL_ADC_OK);
    assert(frame.cell_valid_mask == 0x3Fu && mux == 0u);
    assert(frame.completed_at_ms - frame.started_at_ms <= 10u);
    assert(selected_count == 3u && selected_mux[0] == 8u &&
           selected_mux[1] == 12u && selected_mux[2] == 4u);

    reset();
    assert(control_adc_init());
    safe_board = false;
    active_board = true;
    active_fail_selector = 2u;
    pack_raw = 2781u;
    assert(control_adc_sample_with_mux_check(
               6u, active_mux_check, 0, &frame) == CONTROL_ADC_MUX_UNSAFE);
    assert(disarms == 1u && mux == 0u && frame.cell_valid_mask == 0u);

    reset();
    assert(control_adc_init());
    assert(control_adc_sample(4u, &frame) == CONTROL_ADC_OK);
    assert(frame.cell_valid_mask == 15u && frame.cell_mv[3] == 3712u);
    assert(conversions == 28u && mux_high_writes == 1u &&
           pc2_high_writes == 0u && mux == 0u);
    assert(sequence == 0xABC0000Bu && sample_time == 0x13579BDFu);
    assert((uint32_t)(frame.completed_at_ms - frame.started_at_ms) <= 10u);

    reset();
    assert(control_adc_init());
    pack_raw = 2315u; /* 5S sum = 18.520 V. */
    assert(control_adc_sample(5u, &frame) == CONTROL_ADC_OK);
    assert(frame.cell_valid_mask == 0x1Fu && frame.cell_mv[4] == 3720u);
    assert(conversions == 32u && selected_count == 2u &&
           selected_mux[0] == 8u && selected_mux[1] == 12u && mux == 0u);

    reset();
    assert(control_adc_init());
    pack_raw = 2781u; /* 6S sum = 22.248 V. */
    assert(control_adc_sample(6u, &frame) == CONTROL_ADC_OK);
    assert(frame.cell_valid_mask == 0x3Fu && frame.cell_mv[5] == 3728u);
    assert(conversions == 36u && selected_count == 3u &&
           selected_mux[0] == 8u && selected_mux[1] == 12u &&
           selected_mux[2] == 4u && mux == 0u && disarms == 0u);
    assert((uint32_t)(frame.completed_at_ms - frame.started_at_ms) <= 10u);
    assert(frame.first_sample_at_ms[CONTROL_ADC_CELL6] >=
           frame.first_sample_at_ms[CONTROL_ADC_CELL5]);

    reset();
    assert(control_adc_init());
    safe_board = false;
    idle_board = true;
    pack_raw = 2781u;
    assert(control_adc_sample(6u, &frame) == CONTROL_ADC_OK);
    assert(frame.cell_valid_mask == 0x3Fu && mux == 0u &&
           idle_board && disarms == 0u);

    reset();
    assert(control_adc_init());
    timeout_mux = 12u;
    pack_raw = 2781u;
    assert(control_adc_sample(6u, &frame) ==
           CONTROL_ADC_CONVERSION_TIMEOUT);
    assert(mux == 0u && sequence == 0xABC0000Bu &&
           sample_time == 0x13579BDFu);
    assert(mux_high_writes == 2u && pc2_high_writes == 1u);
    assert(frame.input_mv == 0u && frame.cell_valid_mask == 0u);
    assert(disarms == 1u);

    reset();
    assert(control_adc_init());
    fault_after_mux = true;
    assert(control_adc_sample(6u, &frame) == CONTROL_ADC_MUX_UNSAFE);
    assert(mux_high_writes == 1u && mux == 0u && safe_board);
    assert(frame.cell_valid_mask == 0u && frame.input_mv == 0u);
    assert(disarms == 1u);

    reset();
    assert(control_adc_init());
    fault_on_conversion = 22u; /* After C4 mux readback, during ADC reads. */
    assert(control_adc_sample(4u, &frame) == CONTROL_ADC_MUX_UNSAFE);
    assert(conversions == 24u && mux == 0u && disarms == 1u &&
           frame.cell_valid_mask == 0u && frame.pack_mv == 0u);

    reset();
    assert(control_adc_init());
    safe_board = false; /* Simulated active 2S output, no mux in this path. */
    timeout_channel = 1u;
    assert(control_adc_sample(2u, &frame) ==
           CONTROL_ADC_CONVERSION_TIMEOUT);
    assert(disarms == 1u && safe_board && mux == 0u &&
           frame.input_mv == 0u && frame.cell_valid_mask == 0u);

    reset();
    assert(control_adc_init());
    safe_board = false;
    assert(control_adc_sample(0u, &frame) == CONTROL_ADC_BAD_ARGUMENT);
    assert(disarms == 1u && safe_board);

    reset();
    assert(control_adc_init());
    safe_board = false;
    assert(control_adc_sample(1u, 0) == CONTROL_ADC_BAD_ARGUMENT);
    assert(disarms == 1u && safe_board);

    reset();
    assert(control_adc_init());
    dwt_running = false;
    assert(control_adc_sample(3u, &frame) ==
           CONTROL_ADC_TIMEBASE_FAULT);

    reset();
    assert(control_adc_init());
    cycles_per_conversion = 50000u;
    assert(control_adc_sample(3u, &frame) ==
           CONTROL_ADC_FRAME_TOO_SLOW);

    reset();
    calibration_good = false;
    assert(!control_adc_init());
    assert(control_adc_sample(3u, &frame) == CONTROL_ADC_NOT_READY);

    reset();
    assert(control_adc_init());
    sequence = 2u;
    assert(control_adc_sample(3u, &frame) == CONTROL_ADC_NOT_READY);
    assert(conversions == 0u);

    reset();
    assert(control_adc_init());
    pack_raw = 1850u; /* A 3S request with a 4S pack fails the sum check. */
    assert(control_adc_sample(3u, &frame) == CONTROL_ADC_VALUE_FAULT);
    assert(frame.cell_valid_mask == 0u && frame.input_mv == 0u);
    assert(frame.value_detail == CONTROL_ADC_VALUE_SUM);
    assert(frame.value_pack_mv == 14800u &&
           frame.value_cell_mv == 3704u && frame.value_raw == 0u);

    reset();
    assert(control_adc_init());
    safe_board = false; /* Active charge-start stage. */
    pack_raw = 1850u;
    current_raw = 2050u;
    assert(control_adc_sample_charge_start(&frame) ==
           CONTROL_ADC_SUM_RETRY);
    assert(disarms == 0u && !safe_board &&
           frame.value_detail == CONTROL_ADC_VALUE_SUM &&
           frame.value_pack_mv == 14800u &&
           frame.value_cell_mv == 3704u &&
           frame.diagnostic_current_valid && frame.current_ma == 80u &&
           frame.current_direction == OUTPUT_CURRENT_CHARGE);
    pack_raw = 463u;
    assert(control_adc_sample_charge_start(&frame) == CONTROL_ADC_OK);
    assert(disarms == 0u && frame.pack_mv == frame.cell_mv[0]);

    reset();
    assert(control_adc_init());
    safe_board = false;
    pack_raw = 1850u;
    assert(control_adc_sample_charge_start(&frame) ==
           CONTROL_ADC_VALUE_FAULT);
    assert(disarms == 1u && frame.value_detail == CONTROL_ADC_VALUE_CURRENT &&
           frame.diagnostic_current_valid && frame.current_ma == 405u);

    reset();
    assert(control_adc_init());
    input_raw = 0u;
    assert(control_adc_sample(1u, &frame) == CONTROL_ADC_VALUE_FAULT);
    assert(frame.value_detail == CONTROL_ADC_VALUE_INPUT &&
           frame.value_raw == 0u && frame.input_mv == 0u);
    assert(disarms == 1u);

    reset();
    assert(control_adc_init());
    pack_raw = 0u;
    assert(control_adc_sample(1u, &frame) == CONTROL_ADC_VALUE_FAULT);
    assert(frame.value_detail == CONTROL_ADC_VALUE_PACK &&
           frame.value_raw == 0u && frame.pack_mv == 0u);
    assert(disarms == 1u);

    reset();
    assert(control_adc_init());
    pack_raw = cell1_raw = cell2_raw = 0u;
    cycles_per_conversion = 500u;
    polarity_raw = 1251u;
    assert(control_adc_scan_balance_taps(1u, CONTROL_ADC_TAPS_OPTIONAL, &frame,
                                       false, NULL, NULL, NULL) == CONTROL_ADC_VALUE_FAULT);
    assert(frame.value_detail == CONTROL_ADC_VALUE_REVERSED_POLARITY);
    selected_count = 0u;
    polarity_raw = 1000u;
    assert(control_adc_scan_balance_taps(1u, CONTROL_ADC_TAPS_OPTIONAL, &frame,
                                       false, NULL, NULL, NULL) == CONTROL_ADC_VALUE_FAULT);
    assert(frame.value_detail == CONTROL_ADC_VALUE_PACK);

    reset();
    assert(control_adc_init());
    pack_raw = 463u;
    cell1_raw = 0u;
    assert(control_adc_sample(1u, &frame) == CONTROL_ADC_VALUE_FAULT);
    assert(frame.value_detail == CONTROL_ADC_VALUE_CELL1 &&
           frame.value_raw == 0u && frame.value_pack_mv == 3704u &&
           frame.cell_mv[0] == 0u);
    assert(disarms == 1u);

    reset();
    assert(control_adc_init());
    pack_raw = 463u;
    cell2_raw = 0u;
    assert(control_adc_sample_discharge_lithium_1s(&frame) == CONTROL_ADC_OK);
    assert(frame.cell_valid_mask == 1u && frame.cell_mv[0] == 3704u);
    cell1_raw = 0u;
    assert(control_adc_sample_discharge_lithium_1s(&frame) == CONTROL_ADC_OK);
    assert(frame.cell_valid_mask == 0u && frame.cell_mv[0] == 0u &&
           frame.pack_mv == 3704u && disarms == 0u);
    cell2_raw = 462u;
    assert(control_adc_sample_discharge_lithium_1s(&frame) == CONTROL_ADC_VALUE_FAULT);
    assert(frame.value_detail == CONTROL_ADC_VALUE_CELL2 && disarms == 1u);

    reset();
    assert(control_adc_init());
    pack_raw = 463u;
    current_raw = 0u;
    assert(control_adc_sample(1u, &frame) == CONTROL_ADC_VALUE_FAULT);
    assert(frame.value_detail == CONTROL_ADC_VALUE_CURRENT &&
           frame.value_raw == 0u && frame.value_pack_mv == 3704u &&
           frame.value_cell_mv == 3704u && frame.current_ma == 0u);
    assert(disarms == 1u);

    reset();
    assert(control_adc_init());
    pack_raw = 2781u;
    cycles_per_conversion = 20000u;
    assert(control_adc_sample(6u, &frame) == CONTROL_ADC_FRAME_TOO_SLOW);
    assert(selected_count == 3u && mux == 0u &&
           frame.cell_valid_mask == 0u &&
           sequence == 0xABC0000Bu && sample_time == 0x13579BDFu);

    reset();
    assert(control_adc_init());
    verify_interleaved_scan = true;
    cycles_per_conversion = 500u;
    cell1_raw = 188u;
    charge_c2_raw = 250u;
    pack_raw = 438u;
    current_raw = 2050u;
    assert(control_adc_scan_balance_taps(2u, CONTROL_ADC_TAPS_NAION_REQUIRED,
        &frame, false, 0, 0, 0) == CONTROL_ADC_OK);
    assert(frame.cell_valid_mask == 3u && frame.cell_mv[0] == 1504u &&
           frame.cell_mv[1] == 2000u && mux == 0u);
    conversions = selected_count = 0u;
    charge_c2_raw = 0u;
    assert(control_adc_scan_balance_taps(2u, CONTROL_ADC_TAPS_NAION_REQUIRED,
        &frame, false, 0, 0, 0) == CONTROL_ADC_VALUE_FAULT);
    assert(frame.value_detail == CONTROL_ADC_VALUE_CELL2 && mux == 0u);

    reset();
    assert(control_adc_init());
    verify_interleaved_scan = true;
    cycles_per_conversion = 500u;
    cell1_raw = 188u;
    pack_raw = 288u; /* Open OUT reads about 2.3 V on the bench unit. */
    current_raw = 2050u;
    assert(control_adc_scan_balance_taps(1u, CONTROL_ADC_TAPS_NAION_REQUIRED,
        &frame, false, 0, 0, 0) == CONTROL_ADC_VALUE_FAULT);
    assert(frame.value_detail == CONTROL_ADC_VALUE_SUM && mux == 0u);

    reset();
    assert(control_adc_init());
    safe_board = false;
    active_board = true;
    pack_raw = 463u;
    current_raw = 2050u;
    cycles_per_conversion = 500u;
    verify_interleaved_scan = true;
    assert(control_adc_scan_charge(&frame, true,
                                          active_mux_check, 0, 0) ==
           CONTROL_ADC_OK);
    assert(conversions == 720u && mux == 0u && disarms == 0u);
    assert(sequence == 0xABC0000Bu && sample_time == 0x13579BDFu &&
           sample_time0 == 0x2468ACE0u);
    assert(frame.input_mv == 12000u && frame.pack_mv == 3704u &&
           frame.cell_valid_mask == 1u && frame.cell_mv[0] == 3704u &&
           frame.current_ma == 80u);

    reset();
    assert(control_adc_init());
    pack_raw = 463u;
    current_raw = 2050u;
    cell1_raw = 0u;
    cycles_per_conversion = 500u;
    verify_interleaved_scan = true;
    assert(control_adc_scan_charge(&frame, false, 0, 0, 0) ==
           CONTROL_ADC_OK);
    assert(frame.pack_mv == 3704u && frame.cell_valid_mask == 0u &&
           frame.cell_mv[0] == 0u && frame.current_ma == 80u && disarms == 0u);

    reset();
    assert(control_adc_init());
    cycles_per_conversion = 500u;
    verify_interleaved_scan = true;
    charge_c2_raw = 462u;
    assert(control_adc_scan_charge(&frame, false, 0, 0, 0) ==
           CONTROL_ADC_VALUE_FAULT);
    assert(frame.value_detail == CONTROL_ADC_VALUE_CELL2 && disarms > 0u);

    reset();
    assert(control_adc_init());
    safe_board = false;
    active_board = true;
    pack_raw = 1850u;
    current_raw = 2050u;
    cycles_per_conversion = 500u;
    verify_interleaved_scan = true;
    assert(control_adc_scan_charge(&frame, true,
                                          active_mux_check, 0, 0) ==
           CONTROL_ADC_SUM_RETRY);
    assert(conversions == 720u && mux == 0u && disarms == 0u &&
           frame.value_detail == CONTROL_ADC_VALUE_SUM);

    reset();
    assert(control_adc_init());
    safe_board = false;
    active_board = true;
    pack_raw = 463u;
    current_raw = 1532u;
    cycles_per_conversion = 500u;
    verify_interleaved_scan = true;
    assert(control_adc_scan_charge(&frame, true,
                                          active_mux_check, 0, 0) ==
           CONTROL_ADC_OK);
    assert(conversions == 720u && mux == 0u && disarms == 0u &&
           frame.current_direction == OUTPUT_CURRENT_DISCHARGE &&
           frame.current_ma == 4692u);
    assert(frame.current_raw_triplet[0] == 1532u &&
           frame.current_raw_triplet[1] == 1532u &&
           frame.current_raw_triplet[2] == 1532u);

    for (unsigned accept = 0u; accept <= 1u; ++accept) {
        reset();
        assert(control_adc_init());
        safe_board = false;
        active_board = true;
        pack_raw = 463u;
        current_raw = 2050u;
        cycles_per_conversion = 500u;
        verify_interleaved_scan = true;
        CurrentRankCapture ranks = {.accept = accept != 0u};
        ControlAdcStatus status = control_adc_scan_charge(
            &frame, false, active_mux_check, capture_current_rank, &ranks);
        if (accept) {
            assert(status == CONTROL_ADC_OK && ranks.calls == 3u);
            assert(conversions == 720u && disarms == 0u);
        } else {
            assert(status == CONTROL_ADC_VALUE_FAULT && ranks.calls == 1u);
            assert(conversions == 468u && disarms > 0u && mux == 0u);
        }
    }
    for (uint8_t cells = 2u; cells <= 6u; ++cells) {
        reset();
        assert(control_adc_init());
        safe_board = false;
        active_board = true;
        current_raw = 2050u;
        cycles_per_conversion = 1200u;
        verify_interleaved_scan = true;
        connected_cell_count = cells;
        charge_c2_raw = 462u;
        pack_raw = (uint16_t)(463u * cells);
        assert(control_adc_scan_single_cell(cells, &frame, false,
                                     active_mux_check, 0, 0) == CONTROL_ADC_OK);
        assert(frame.cell_valid_mask == (uint8_t)((1u << cells) - 1u));
        assert(frame.cells == cells && frame.cell_mv[cells - 1u] >= 3688u);
        assert(conversions == 720u && mux == 0u && disarms == 0u);
        assert(frame.completed_at_ms - frame.started_at_ms <= 12u);
    }

    /* The tap-only sampler never converts the open OUT or current inputs.
     * Test each supported cell count as well as missing and unexpected taps. */
    for (uint8_t cells = 2u; cells <= 6u; ++cells) {
        reset();
        assert(control_adc_init());
        verify_interleaved_scan = verify_balance_only = true;
        cycles_per_conversion = 1200u;
        connected_cell_count = cells;
        charge_c2_raw = 462u;
        pack_raw = 0u;
        assert(control_adc_scan_balance_taps(0u, CONTROL_ADC_TAPS_BALANCE_ONLY,
                   &frame, false, 0, 0, 0) == CONTROL_ADC_OK);
        assert(frame.cells == cells);
        assert(frame.cell_valid_mask == (uint8_t)((1u << cells) - 1u));
        assert(frame.pack_mv == control_adc_cell_stats(&frame).sum_mv);
        assert(frame.input_mv && !frame.diagnostic_current_valid);
        assert(conversions == 468u && mux == 0u && disarms == 0u);
    }
    reset();
    assert(control_adc_init());
    verify_interleaved_scan = verify_balance_only = true;
    cycles_per_conversion = 1200u;
    charge_c2_raw = 125u;
    assert(control_adc_scan_balance_taps(0u, CONTROL_ADC_TAPS_BALANCE_ONLY,
               &frame, false, 0, 0, 0) == CONTROL_ADC_VALUE_FAULT);
    assert(frame.value_detail == CONTROL_ADC_VALUE_CELL2 && disarms > 0u);

    reset();
    assert(control_adc_init());
    verify_interleaved_scan = verify_balance_only = true;
    cycles_per_conversion = 1200u;
    assert(control_adc_scan_balance_taps(0u, CONTROL_ADC_TAPS_BALANCE_ONLY,
               &frame, false, 0, 0, 0) == CONTROL_ADC_VALUE_FAULT);
    assert(frame.value_detail == CONTROL_ADC_VALUE_TAP_MASK && disarms > 0u);

    reset();
    assert(control_adc_init());
    verify_interleaved_scan = verify_balance_only = true;
    cycles_per_conversion = 1200u;
    connected_cell_count = 3u;
    assert(control_adc_scan_balance_taps(0u, CONTROL_ADC_TAPS_BALANCE_ONLY,
               &frame, false, 0, 0, 0) == CONTROL_ADC_VALUE_FAULT);
    assert(frame.value_detail == CONTROL_ADC_VALUE_TAP_MASK && disarms > 0u);

    for (uint8_t detected = 3u; detected <= 5u; detected += 2u) {
        reset();
        assert(control_adc_init());
        verify_interleaved_scan = verify_balance_only = true;
        cycles_per_conversion = 1200u;
        connected_cell_count = detected;
        charge_c2_raw = 462u;
        pack_raw = 0u;
        assert(control_adc_scan_balance_taps(4u, CONTROL_ADC_TAPS_BALANCE_ONLY,
                   &frame, false, 0, 0, 0) == CONTROL_ADC_VALUE_FAULT);
        assert(frame.value_detail == (detected == 3u ? CONTROL_ADC_VALUE_CELL4 :
                                                       CONTROL_ADC_VALUE_CELL5));
        assert(mux == 0u && disarms > 0u);
    }

    reset();
    assert(control_adc_init());
    verify_interleaved_scan = verify_balance_only = true;
    cycles_per_conversion = 1200u;
    connected_cell_count = 2u;
    cell1_raw = 188u;
    charge_c2_raw = 250u;
    pack_raw = 0u;
    assert(control_adc_scan_balance_taps(0u, CONTROL_ADC_TAPS_BALANCE_ONLY_NAION,
               &frame, false, 0, 0, 0) == CONTROL_ADC_OK);
    assert(frame.cells == 2u && frame.cell_valid_mask == 3u && frame.cell_mv[0] == 1504u &&
           frame.cell_mv[1] == 2000u && frame.pack_mv == 3504u);

    for (unsigned test = 0u; test < 5u; ++test) {
        reset();
        assert(control_adc_init());
        active_board = true;
        safe_board = false;
        verify_interleaved_scan = true;
        cell1_raw = test < 3u ? 0u : 463u;
        charge_c2_raw = test == 4u ? 462u : 0u;
        connected_cell_count = test == 4u ? 4u : 0u;
        pack_raw = 1852u;
        current_raw = 2050u;
        cycles_per_conversion = 500u;
        const ControlAdcTapMode taps = test == 0u || test == 3u ?
            CONTROL_ADC_TAPS_OPTIONAL : test == 1u ?
            CONTROL_ADC_TAPS_REQUIRED : CONTROL_ADC_TAPS_ABSENT;
        if (test == 0u || test == 2u) {
            assert(control_adc_scan_balance_taps(4u, taps, &frame, false,
                       active_mux_check, 0, 0) == CONTROL_ADC_OK);
            conversions = selected_count = 0u;
        }
        CurrentRankCapture ranks = {.accept = true};
        const ControlAdcStatus result = control_adc_scan_balance_taps(
            4u, taps, &frame, false, active_mux_check, capture_current_rank, &ranks);
        if (test == 0u || test == 2u) {
            assert(result == CONTROL_ADC_OK && frame.cell_valid_mask == 0u);
            assert(frame.pack_mv == 14816u && ranks.calls == 3u);
        } else {
            assert(result == CONTROL_ADC_VALUE_FAULT && ranks.calls == 0u);
            assert(frame.value_detail == (test == 1u ? CONTROL_ADC_VALUE_CELL1 :
                                          CONTROL_ADC_VALUE_TAP_MASK));
            assert(disarms > 0u && mux == 0u);
        }
    }

    reset();
    assert(control_adc_init());
    cycles_per_conversion = 1200u;
    verify_interleaved_scan = true;
    connected_cell_count = 4u;
    charge_c2_raw = 462u;
    pack_raw = 1852u;
    current_raw = 1880u;
    assert(control_adc_scan_single_cell(4u, &frame, false, 0, 0, 0) ==
           CONTROL_ADC_OK);
    conversions = selected_count = 0u;
    active_board = true;
    CurrentRankCapture ranks = {.accept = true, .discharge = true};
    assert(control_adc_scan_single_cell(4u, &frame, false, active_mux_check,
                                       capture_current_rank, &ranks) ==
           CONTROL_ADC_OK);
    assert(ranks.calls == 3u);
    assert(frame.current_ma == 1380u && frame.unfiltered_current_peak_ma == 1380u);

    conversions = selected_count = 0u;
    current_raw = 2047u;
    assert(control_adc_scan_single_cell(4u, &frame, false, 0, 0, 0) ==
           CONTROL_ADC_OK);
    /* Immediately after IR the old filter still reports ~180 mA while
     * all three fresh current ranks read only 10 mA. */
    assert(frame.current_ma == 181u && frame.unfiltered_current_peak_ma == 10u);
    conversions = selected_count = 0u;
    current_raw = 2050u;
    assert(control_adc_scan_single_cell(4u, &frame, false, 0, 0, 0) ==
           CONTROL_ADC_OK);
    assert(frame.unfiltered_current_peak_ma == 80u);

    /* A high fresh tap aborts before the low-pass filter or any PWM update. */
    conversions = selected_count = 0u;
    charge_c2_raw = 538u;
    ranks = (CurrentRankCapture){.accept = true};
    assert(control_adc_scan_charge_taps(4u, CONTROL_ADC_TAPS_REQUIRED, 4220u, &frame,
                false, active_mux_check, capture_current_rank, &ranks) ==
           CONTROL_ADC_CELL_OVERVOLTAGE);
    assert(frame.value_detail == CONTROL_ADC_VALUE_CELL2 && frame.value_cell_mv == 4304u);
    assert(ranks.calls == 0u && disarms > 0u && mux == 0u);

    reset();
    assert(control_adc_init());
    cycles_per_conversion = 500u;
    verify_interleaved_scan = true;
    connected_cell_count = 5u;
    charge_c2_raw = 462u;
    pack_raw = 2778u;
    assert(control_adc_scan_single_cell(6u, &frame, false, 0, 0, 0) ==
           CONTROL_ADC_VALUE_FAULT);
    assert(frame.value_detail == CONTROL_ADC_VALUE_CELL6 && disarms > 0u);

    reset();
    assert(control_adc_init());
    cycles_per_conversion = 500u;
    verify_interleaved_scan = true;
    connected_cell_count = 6u;
    charge_c2_raw = 462u;
    pack_raw = 2315u;
    assert(control_adc_scan_single_cell(5u, &frame, false, 0, 0, 0) ==
           CONTROL_ADC_VALUE_FAULT);
    assert(frame.value_detail == CONTROL_ADC_VALUE_CELL6 && disarms > 0u);

    reset();
    assert(control_adc_init());
    safe_board = false;
    active_board = true;
    active_fail_selector = 3u;
    cycles_per_conversion = 500u;
    verify_interleaved_scan = true;
    connected_cell_count = 6u;
    charge_c2_raw = 462u;
    pack_raw = 2778u;
    assert(control_adc_scan_single_cell(6u, &frame, false, active_mux_check, 0, 0) ==
           CONTROL_ADC_MUX_UNSAFE);
    assert(disarms > 0u && mux == 0u);
    reset();
    cycles_per_conversion = 500u;
    ControlAdcBenchmark comparison = {.sequence = 1u, .result = ADC_BENCHMARK_UNAVAILABLE};
    control_adc_benchmark(&comparison);
    assert(comparison.result == ADC_BENCHMARK_OK && dma_triggers == 60u &&
           conversions == 1440u && comparison.max_raw_difference == 0u);
    assert(comparison.dma_cycles == 360000u && comparison.polling_cycles == 360000u);
    assert(!dma_control && dma_flags == (1u << 9u) && !adc_ctl0 &&
           !sequence_length && sequence == 0xABC0000Bu &&
           sequence_middle == 0x05050505u && mux == 0u && disarms == 0u);

    reset();
    assert(control_adc_init());
    dma_error = true;
    assert(control_adc_scan_single_cell(1u, &frame, false, 0, 0, 0) ==
           CONTROL_ADC_CONVERSION_TIMEOUT);
    assert(dma_triggers == 1u && disarms == 1u &&
           !dma_control && dma_flags == (1u << 9u) && !adc_ctl0 &&
           !sequence_length && sequence == 0xABC0000Bu);

    puts("fast ADC register, timestamp, mux, timeout and fail-closed checks passed");
    return 0;
}
