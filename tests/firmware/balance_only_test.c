#include "balance_only.h"
#include "balancer.h"
#include "safe_io.h"

#include <assert.h>

enum {
    GPIOB_OUT = 0x40010C0Cu, GPIOB_BOP = 0x40010C10u,
    GPIOC_OUT = 0x4001100Cu, GPIOC_BOP = 0x40011010u,
    TIMER_ENABLE = 0x40012C00u, TIMER_CHANNELS = 0x40012C20u,
    TIMER_COMPARE_0 = 0x40012C34u, TIMER_COMPARE_1 = 0x40012C38u,
    TIMER_OUTPUT = 0x40012C44u
};

static struct { uint32_t address, value; } registers[32];
static unsigned register_count;
static uint32_t ticks;
static unsigned samples, stop_after, lose_tap_after, hot_after;
static unsigned ui_polls, fail_ui_after_sample, reported_bleed_ma;
static uint32_t bleeds_b, bleeds_c;

static uint32_t *reg(uint32_t address)
{
    for (unsigned i = 0u; i < register_count; ++i)
        if (registers[i].address == address) return &registers[i].value;
    assert(register_count < sizeof registers / sizeof registers[0]);
    registers[register_count].address = address;
    return &registers[register_count++].value;
}

uint32_t safe_io_test_read(uint32_t address) { return *reg(address); }

void safe_io_test_write(uint32_t address, uint32_t value)
{
    if (address == GPIOB_BOP || address == GPIOC_BOP) {
        const uint32_t set = value & 0xFFFFu;
        const uint32_t clear = value >> 16u;
        if (address == GPIOB_BOP) {
            assert(!(set & (1u << 5u)));
            bleeds_b |= set & 0x407u;
        } else {
            bleeds_c |= set & 0x30u;
        }
        uint32_t *output = reg(address == GPIOB_BOP ? GPIOB_OUT : GPIOC_OUT);
        *output = (*output & ~clear) | set;
    } else {
        if (address == TIMER_ENABLE) assert(!(value & 1u));
        if (address == TIMER_OUTPUT) assert(!(value & 0xC000u));
        if (address == TIMER_CHANNELS || address == TIMER_COMPARE_0 ||
            address == TIMER_COMPARE_1) assert(value == 0u);
        *reg(address) = value;
    }
}

uint32_t monotonic_ms(void) { return ticks++; }
uint8_t keys_raw_pressed(void) { return 0u; }
bool program_enter_stop_requested(uint8_t pressed) { return pressed != 0u; }
bool usb_program_stop_requested(void) { return stop_after && ticks >= stop_after; }
bool fwdgt_start(void) { return true; }
void fwdgt_feed(void) {}
bool control_adc_init(void) { return board_safe_check(); }
bool fan_check_active(FanThermal *thermal, uint32_t now_ms, uint16_t input_mv)
{
    (void)thermal;
    (void)now_ms;
    assert(input_mv == 15500u);
    return !hot_after || samples < hot_after;
}

ControlAdcStatus control_adc_scan_balance_taps(uint8_t cells, ControlAdcTapMode taps,
    ControlAdcFrame *frame, bool active, ControlAdcMuxCheck check,
    ControlAdcCurrentStep current, void *context)
{
    assert(board_safe_check());
    assert(cells == (samples == 0u ? 0u : 4u));
    assert(taps == CONTROL_ADC_TAPS_BALANCE_ONLY && !active);
    assert(!check && !current && !context);
    ++samples;
    if (lose_tap_after && samples >= lose_tap_after) {
        frame->value_detail = CONTROL_ADC_VALUE_CELL4;
        return CONTROL_ADC_VALUE_FAULT;
    }
    const uint16_t c3 = samples == 1u ? 3700u : 3310u;
    const uint16_t c4 = samples == 1u ? 3800u : 3315u;
    const uint16_t pack_mv = (uint16_t)(6600u + c3 + c4);
    *frame = (ControlAdcFrame){.input_mv = 15500u, .pack_mv = pack_mv,
        .unfiltered_pack_mv = pack_mv, .cells = 4u, .cell_valid_mask = 0xFu,
        .cell_mv = {3300u, 3300u, c3, c4},
        .unfiltered_cell_mv = {3300u, 3300u, c3, c4}};
    return CONTROL_ADC_OK;
}

static bool poll_ui(void *context, uint8_t raw_keys, uint32_t now_ms)
{
    (void)context;
    assert(board_safe_check() && raw_keys == 0u && now_ms < ticks);
    ++ui_polls;
    return !fail_ui_after_sample || samples < fail_ui_after_sample;
}

static bool capture_frame(void *context, const ControlAdcFrame *frame,
    uint32_t now_ms, const ProgramRunReport *report, uint16_t *new_current_ma)
{
    (void)context;
    (void)frame;
    (void)now_ms;
    (void)new_current_ma;
    if (samples == 2u) {
        assert(report->balance_pulse_mask == 0xCu && report->bleed_mask == 0u);
        assert(report->balance_pulse_ms >= 25u && report->balance_cycle_ms >= 30u);
        reported_bleed_ma = report->average_bleed_ma;
    } else assert(report->average_bleed_ma == 0u);
    return true;
}

static ProgramRunResult run(ProgramRunReport *report, uint32_t time_limit_ms)
{
    FanThermal thermal = {0};
    bool watchdog = false;
    samples = ticks = bleeds_b = bleeds_c = ui_polls = reported_bleed_ma = 0u;
    board_safe_boot();
    const ProgramRunUi ui = {.update = capture_frame, .poll = poll_ui};
    const ProgramRunResult result = run_balance_only(true, &watchdog, &thermal,
        LITHIUM_LIPO, (InputSample){0}, 0u, 10000u, time_limit_ms, &ui, report);
    assert(board_safe_check());
    return result;
}

static void verify_cell_selection(void)
{
    const uint16_t cells[] = {3300u, 3300u, 3700u, 3800u, 0u, 0u};
    const uint16_t below[] = {3299u, 3300u, 3700u, 3800u, 0u, 0u};
    const uint16_t wide[] = {3300u, 3300u, 3700u, 3901u, 0u, 0u};
    uint8_t mask = 0u;
    assert(balancer_only_mask(LITHIUM_LIPO, cells, 4u, 15u, 0u, &mask) == CHARGER_FAULT_NONE);
    assert(mask == 0xCu);
    const uint16_t near[] = {3300u, 3320u, 3339u, 3340u};
    assert(balancer_only_mask(LITHIUM_LIPO, near, 4u, 15u, 0u, &mask) == CHARGER_FAULT_NONE);
    assert(mask == 8u);
    assert(balancer_only_mask(LITHIUM_LIPO, near, 4u, 15u, 6u, &mask) == CHARGER_FAULT_NONE);
    assert(mask == 12u);
    assert(balancer_only_mask(LITHIUM_LIPO, cells, 4u, 7u, 0u, &mask) == CHARGER_FAULT_BALANCE && !mask);
    assert(balancer_only_mask(LITHIUM_LIPO, below, 4u, 15u, 0u, &mask) == CHARGER_FAULT_CELL && !mask);
    assert(balancer_only_mask(LITHIUM_LIPO, wide, 4u, 15u, 0u, &mask) == CHARGER_FAULT_CELL_SPREAD && !mask);
    static const struct {
        LithiumChemistry chemistry;
        uint16_t low, high;
    } supported[] = {
        {LITHIUM_LIION, 3200u, 3550u},
        {LITHIUM_LIFE, 2900u, 3200u},
        {LITHIUM_LIHV, 3400u, 3750u},
        {LITHIUM_NAION, 2700u, 3020u}
    };
    for (unsigned i = 0u; i < sizeof supported / sizeof supported[0]; ++i) {
        uint16_t pair[6] = {supported[i].low, supported[i].high};
        assert(balancer_only_mask(supported[i].chemistry, pair, 2u, 3u, 0u, &mask) ==
               CHARGER_FAULT_NONE && mask == 2u);
        --pair[0];
        assert(balancer_only_mask(supported[i].chemistry, pair, 2u, 3u, 0u, &mask) ==
               CHARGER_FAULT_CELL && !mask);
    }
}

int main(void)
{
    verify_cell_selection();
    const ProgramRunUi ui = {.poll = poll_ui};
    board_safe_boot();
    ticks = 1u;
    assert(program_run_poll_ui(&ui, 0u, 0u, 2u) && ui_polls == 0u);
    assert(program_run_poll_ui(&ui, 0u, 0u, 3u) && ui_polls == 1u);

    ProgramRunReport report;
    assert(run(&report, 0u) == PROGRAM_RUN_DONE && samples == 6u);
    assert(bleeds_b == 3u && !bleeds_c && !report.capacity_valid);
    assert(ui_polls > samples);
    assert(reported_bleed_ma >= 760u && reported_bleed_ma <= 850u);
    assert(report.average_bleed_ma == 0u);

    fail_ui_after_sample = 1u;
    assert(run(&report, 0u) == PROGRAM_RUN_FAULT && samples == 1u && bleeds_b == 3u);
    assert(report.fault_code == CHARGER_FAULT_MEASUREMENT);
    fail_ui_after_sample = 0u;

    stop_after = 17u;
    assert(run(&report, 0u) == PROGRAM_RUN_STOPPED && samples == 1u && bleeds_b == 3u);
    stop_after = 0u;

    lose_tap_after = 2u;
    assert(run(&report, 0u) == PROGRAM_RUN_FAULT && report.fault_code == CHARGER_FAULT_BALANCE);
    lose_tap_after = 0u;

    hot_after = 1u;
    assert(run(&report, 0u) == PROGRAM_RUN_REJECTED && !bleeds_b);
    assert(report.fault_code == CHARGER_FAULT_TEMPERATURE);
    hot_after = 0u;

    assert(run(&report, 30u) == PROGRAM_RUN_FAULT && report.fault_code == CHARGER_FAULT_TIME);

    *reg(GPIOB_OUT) |= 1u << 5u;
    assert(!board_balance_only_set(0u, 0xCu) && board_safe_check());
}
