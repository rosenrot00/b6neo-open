#include "power_stage.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

enum {
    RCU_APB2EN = 0x40021018u, AFIO_PCF0 = 0x40010004u,
    GPIOA_CTL1 = 0x40010804u, GPIOB_CTL0 = 0x40010C00u,
    GPIOB_CTL1 = 0x40010C04u,
    GPIOB_OCTL = 0x40010C0Cu, GPIOB_BOP = 0x40010C10u,
    GPIOC_OCTL = 0x4001100Cu, GPIOC_BOP = 0x40011010u,
    TIMER0_CTL0 = 0x40012C00u, TIMER0_CTL1 = 0x40012C04u,
    TIMER0_SMCFG = 0x40012C08u, TIMER0_SWEVG = 0x40012C14u,
    TIMER0_CHCTL0 = 0x40012C18u, TIMER0_CHCTL2 = 0x40012C20u,
    TIMER0_PSC = 0x40012C28u, TIMER0_CAR = 0x40012C2Cu,
    TIMER0_CREP = 0x40012C30u, TIMER0_CH0CV = 0x40012C34u,
    TIMER0_CH1CV = 0x40012C38u, TIMER0_CCHP = 0x40012C44u
};

typedef struct { uint32_t address, value; } Reg;
static Reg regs[] = {
    {RCU_APB2EN, 0}, {AFIO_PCF0, 0},
    {GPIOA_CTL1, 0}, {GPIOB_CTL0, 0}, {GPIOB_CTL1, 0}, {GPIOB_OCTL, 0},
    {GPIOC_OCTL, 0}, {TIMER0_CTL0, 0}, {TIMER0_CTL1, 0},
    {TIMER0_SMCFG, 0}, {TIMER0_SWEVG, 0},
    {TIMER0_CHCTL0, 0}, {TIMER0_CHCTL2, 0},
    {TIMER0_PSC, 0}, {TIMER0_CAR, 0}, {TIMER0_CREP, 0},
    {TIMER0_CH0CV, 0}, {TIMER0_CH1CV, 0}, {TIMER0_CCHP, 0}
};
static bool hard_off;
static bool safe_check_failure;
static uint32_t charge_write_trace[16];
static unsigned charge_write_count;
static bool idle_owner;
static bool inactive_when_compares_first_set;
static bool gate_high_seen;
static bool corrupt_active_channel_enable;
static unsigned handoffs;

static Reg *reg(uint32_t address)
{
    for (unsigned i = 0u; i < sizeof(regs) / sizeof(regs[0]); ++i)
        if (regs[i].address == address) return &regs[i];
    assert(0);
    return 0;
}

uint32_t power_stage_test_read32(uint32_t address)
{ return reg(address)->value; }

void power_stage_test_write32(uint32_t address, uint32_t value)
{
    if (charge_write_count < 16u &&
        (address == TIMER0_CAR || address == TIMER0_CH0CV ||
         address == TIMER0_CH1CV))
        charge_write_trace[charge_write_count++] = address;
    if (address == GPIOB_BOP) {
        if (value & 32u) gate_high_seen = true;
        reg(GPIOB_OCTL)->value |= value & 0xFFFFu;
        reg(GPIOB_OCTL)->value &= ~(value >> 16u);
        return;
    }
    if (address == GPIOC_BOP) {
        reg(GPIOC_OCTL)->value |= value & 0xFFFFu;
        reg(GPIOC_OCTL)->value &= ~(value >> 16u);
        return;
    }
    if (address == TIMER0_CHCTL2 && value == 0x55u &&
        corrupt_active_channel_enable) value = 0x15u;
    if ((address == TIMER0_CH0CV || address == TIMER0_CH1CV) && value)
        inactive_when_compares_first_set =
            (reg(TIMER0_CCHP)->value & 0x8000u) == 0u &&
            reg(TIMER0_CHCTL2)->value == 0u;
    reg(address)->value = value;
}

void safe_io_disarm(void)
{
    hard_off = true;
    idle_owner = false;
    reg(RCU_APB2EN)->value = 0x81Du;
    reg(AFIO_PCF0)->value &= ~0xC0u;
    reg(GPIOA_CTL1)->value = 0x44u;
    reg(GPIOB_CTL0)->value = 0x00110000u;
    reg(GPIOB_CTL1)->value = 0x04400000u;
    reg(GPIOB_OCTL)->value = 0u;
    reg(GPIOC_OCTL)->value = 0u;
    reg(TIMER0_CTL0)->value = 0u;
    reg(TIMER0_CHCTL2)->value = 0u;
    reg(TIMER0_CH0CV)->value = 0u;
    reg(TIMER0_CH1CV)->value = 0u;
    reg(TIMER0_CCHP)->value = 0u;
}

bool board_safe_check(void)
{
    return !safe_check_failure && hard_off &&
           reg(TIMER0_CTL0)->value == 0u &&
           reg(TIMER0_CHCTL2)->value == 0u &&
           reg(TIMER0_CH0CV)->value == 0u &&
           reg(TIMER0_CH1CV)->value == 0u &&
           (reg(GPIOB_OCTL)->value & 32u) == 0u;
}

bool board_idle_enter(void)
{
    if (!board_safe_check()) return false;
    hard_off = false;
    idle_owner = true;
    reg(RCU_APB2EN)->value = 0x81Du;
    reg(AFIO_PCF0)->value &= ~0xC0u;
    reg(GPIOA_CTL1)->value = 0xBBu;
    reg(GPIOB_CTL0)->value = 0x00110000u;
    reg(GPIOB_CTL1)->value = 0x0BB00000u;
    reg(TIMER0_CTL0)->value = 0x81u;
    reg(TIMER0_CTL1)->value = 0x500u;
    reg(TIMER0_SMCFG)->value = 0u;
    reg(TIMER0_CHCTL0)->value = 0x7C7Cu;
    reg(TIMER0_CHCTL2)->value = 0x55u;
    reg(TIMER0_PSC)->value = 0u;
    reg(TIMER0_CAR)->value = 359u;
    reg(TIMER0_CREP)->value = 0u;
    reg(TIMER0_CH0CV)->value = 0u;
    reg(TIMER0_CH1CV)->value = 0u;
    reg(TIMER0_CCHP)->value = 0xA005u;
    return true;
}

bool board_idle_check(void)
{
    return idle_owner && !hard_off &&
           reg(TIMER0_CTL0)->value == 0x81u &&
           reg(TIMER0_CHCTL2)->value == 0x55u &&
           reg(TIMER0_CAR)->value == 359u &&
           reg(TIMER0_CH0CV)->value == 0u &&
           reg(TIMER0_CH1CV)->value == 0u &&
           (reg(GPIOB_OCTL)->value & 32u) == 0u;
}

bool board_idle_handoff(bool usb_pd)
{
    if (!board_idle_check() ||
        (((reg(GPIOB_OCTL)->value & 16u) != 0u) != usb_pd)) {
        safe_io_disarm();
        return false;
    }
    idle_owner = false;
    ++handoffs;
    return true;
}

static PowerStageFeedback discharge_feedback(uint32_t time,
                                                  uint16_t current_ma)
{
    return (PowerStageFeedback){
        .input_valid = true, .output_valid = true, .current_valid = true,
        .battery_absent = false, .input_mv = 20000u, .output_mv = 4000u,
        .current_ma = current_ma, .sampled_at_ms = time
    };
}

static void check_discharge_balance(void)
{
    InputVoltageGuard input;
    assert(input_guard_start(&input, 20000u, 10000u, 0u));
    DischargeStageConfig proof = {
        .input = &input, .target_current_ma = 1000u,
        .chemistry = DISCHARGE_CONTROL_LIION, .cells = 4u
    };
    DcPwmProfile profile;
    assert(dc_pwm_profile(1u, &profile));
    for (unsigned cell_feedback = 0u; cell_feedback < 2u; ++cell_feedback) {
        PowerStage stage;
        power_stage_reset(&stage);
        assert(power_stage_enter_idle(&stage));
        proof.cell_feedback = cell_feedback != 0u;
        assert(power_stage_qualify_discharge(&stage, &proof, 0u));
        PowerStageFeedback sample = discharge_feedback(0u, 0u);
        sample.output_mv = 13000u;
        assert(power_stage_begin(&stage, POWER_STAGE_DISCHARGE, profile,
                                 DC_PWM_ZERO_CHANNEL, 50u, &sample, 0u));
        sample.sampled_at_ms = 10u;
        sample.current_ma = 700u;
        assert(power_stage_apply(&stage, DC_PWM_ZERO_CHANNEL, 51u, &sample, 10u));
        assert(power_stage_discharge_balance(&stage, 0x0Fu, 10u) ==
               proof.cell_feedback);
        if (proof.cell_feedback) {
            assert((reg(GPIOB_OCTL)->value & 0x407u) == 3u);
            assert((reg(GPIOC_OCTL)->value & 0x30u) == 0x30u);
            assert(reg(TIMER0_CH0CV)->value == 51u && reg(TIMER0_CH1CV)->value == 0u);
            assert(power_stage_discharge_balance(&stage, 0u, 11u));
            assert((reg(GPIOB_OCTL)->value & 0x407u) == 0u && reg(GPIOC_OCTL)->value == 0u);
            assert(power_stage_discharge_balance(&stage, 1u, 12u));
            assert(power_stage_stop(&stage));
        }
        assert(board_safe_check());
        assert(reg(GPIOB_OCTL)->value == 0u && reg(GPIOC_OCTL)->value == 0u);
    }
}

static void check_ir_pwm_reduction(void)
{
    InputVoltageGuard input;
    assert(input_guard_start(&input, 20000u, 10000u, 0u));
    const DischargeStageConfig proof = {
        .input = &input, .target_current_ma = 2000u,
        .chemistry = DISCHARGE_CONTROL_LIION, .cells = 4u, .measuring_ir = true
    };
    DcPwmProfile profile;
    assert(dc_pwm_profile(1u, &profile));
    PowerStage stage;
    power_stage_reset(&stage);
    assert(power_stage_enter_idle(&stage));
    assert(power_stage_qualify_discharge(&stage, &proof, 0u));
    PowerStageFeedback sample = discharge_feedback(0u, 0u);
    sample.output_mv = 13000u;
    assert(power_stage_begin(&stage, POWER_STAGE_DISCHARGE, profile,
                             DC_PWM_ZERO_CHANNEL, 100u, &sample, 0u));
    sample.sampled_at_ms = 10u;
    assert(power_stage_apply(&stage, DC_PWM_ZERO_CHANNEL, 101u, &sample, 10u));
    sample.sampled_at_ms = 20u;
    sample.current_ma = 2069u;
    assert(power_stage_apply(&stage, DC_PWM_ZERO_CHANNEL, 100u, &sample, 20u));
    assert(reg(TIMER0_CH0CV)->value == 100u);
    sample.sampled_at_ms = 30u;
    assert(!power_stage_apply(&stage, DC_PWM_ZERO_CHANNEL, 101u, &sample, 30u));
    assert(board_safe_check());
}

int main(void)
{
    check_discharge_balance();
    check_ir_pwm_reduction();
    handoffs = 0u;
    PowerStage stage = {0};
    power_stage_reset(&stage);
    assert(power_stage_mode(&stage) == POWER_STAGE_HARD_OFF);
    assert(board_safe_check());
    assert(power_stage_enter_idle(&stage));
    assert(power_stage_mode(&stage) == POWER_STAGE_IDLE_ZERO);
    assert(power_stage_check(&stage, 0u));
    InputVoltageGuard input_guard;
    assert(input_guard_start(&input_guard, 15624u, 10000u, 0u));
    DischargeStageConfig proof = {
        .target_current_ma = 100u,
        .chemistry = DISCHARGE_CONTROL_LIION,
        .input = &input_guard
    };
    proof.input = NULL;
    assert(!power_stage_qualify_discharge(&stage, &proof, 0u));
    assert(board_safe_check());
    power_stage_reset(&stage);
    assert(power_stage_enter_idle(&stage));
    proof.input = &input_guard;
    assert(power_stage_qualify_discharge(&stage, &proof, 0u));
    DcPwmProfile profile = {0};
    assert(dc_pwm_profile(1u, &profile));
    PowerStageFeedback sample = discharge_feedback(0u, 0u);
    sample.input_mv = 15624u;
    assert(!power_stage_begin(&stage, POWER_STAGE_CHARGE, profile,
                              DC_PWM_FORWARD, 50u, &sample, 0u));
    assert(board_safe_check());
    power_stage_reset(&stage);
    assert(power_stage_enter_idle(&stage));
    assert(power_stage_qualify_discharge(&stage, &proof, 0u));
    assert(power_stage_begin(&stage, POWER_STAGE_DISCHARGE, profile,
                             DC_PWM_ZERO_CHANNEL, 50u, &sample, 0u));
    assert(handoffs == 1u && !idle_owner);
    assert(gate_high_seen);
    assert(reg(TIMER0_CAR)->value == 7199u);
    assert(reg(TIMER0_CH0CV)->value == 0u);
    assert(reg(TIMER0_CH1CV)->value == 0u);
    assert(power_stage_active_mux_check(&stage, 0u, 0u));
    reg(GPIOC_OCTL)->value = 8u;
    assert(power_stage_active_mux_check(&stage, 2u, 0u));
    reg(GPIOC_OCTL)->value = 0u;
    assert(power_stage_active_mux_check(&stage, 0u, 0u));
    sample = discharge_feedback(20u, 60u);
    sample.input_mv = 15624u;
    assert(power_stage_hold_zero(&stage, &sample, 20u));
    assert(reg(TIMER0_CH0CV)->value == 0u &&
           stage.awaiting_first_correction);
    sample = discharge_feedback(40u, 100u);
    sample.input_mv = 15620u;
    assert(power_stage_apply(&stage, DC_PWM_ZERO_CHANNEL, 51u,
                             &sample, 40u));
    assert(reg(TIMER0_CH0CV)->value == 51u);
    assert(!stage.awaiting_first_correction);
    assert(power_stage_track_current(&stage, 500u, 100u));
    assert(stage.qualified_current_ma == 500u);
    assert(!power_stage_track_current(&stage, 100u, 300u));
    assert(stage.qualified_current_ma == 500u);
    assert(power_stage_track_current(&stage, 100u, 100u));
    assert(stage.qualified_current_ma == 100u && stage.control == 51u);
    assert(!power_stage_check(&stage, 76u));
    assert(board_safe_check());
    power_stage_reset(&stage);
    assert(power_stage_enter_idle(&stage));
    assert(power_stage_qualify_discharge(&stage, &proof, 0u));
    sample = discharge_feedback(0u, 0u);
    sample.input_mv = 15624u;
    assert(power_stage_begin(&stage, POWER_STAGE_DISCHARGE, profile,
                             DC_PWM_ZERO_CHANNEL, 50u, &sample, 0u));
    sample = discharge_feedback(10u, 100u);
    sample.input_mv = 11623u;
    assert(!power_stage_hold_zero(&stage, &sample, 10u));
    assert(board_safe_check());
    power_stage_reset(&stage);
    assert(input_guard_start(&input_guard, 20000u, 10000u, 0u));
    assert(power_stage_enter_idle(&stage));
    assert(power_stage_qualify_discharge(&stage, &proof, 0u));
    sample = discharge_feedback(0u, 0u);
    assert(power_stage_begin(&stage, POWER_STAGE_DISCHARGE, profile,
                             DC_PWM_ZERO_CHANNEL, 50u, &sample, 0u));
    for (uint32_t time = 20u; time <= 5000u; time += 20u) {
        sample = discharge_feedback(time, 100u);
        assert(power_stage_apply(&stage, DC_PWM_ZERO_CHANNEL, 50u,
                                 &sample, time));
        assert(stage.qualification_deadline_ms == time + 100u);
    }
    assert(power_stage_check(&stage, 5020u));
    assert(power_stage_stop(&stage));
    assert(board_safe_check());
    power_stage_reset(&stage);
    assert(power_stage_enter_idle(&stage));
    assert(power_stage_qualify_discharge(&stage, &proof, 0u));
    sample = discharge_feedback(0u, 0u);
    assert(power_stage_begin(&stage, POWER_STAGE_DISCHARGE, profile,
                             DC_PWM_ZERO_CHANNEL, 50u, &sample, 0u));
    assert(!power_stage_check(&stage, 2050u));
    assert(board_safe_check());
    power_stage_reset(&stage);
    assert(power_stage_enter_idle(&stage));
    proof.target_current_ma = 2100u;
    assert(!power_stage_qualify_discharge(&stage, &proof, 0u));
    assert(board_safe_check());
    power_stage_reset(&stage);
    assert(power_stage_enter_idle(&stage));
    proof.target_current_ma = 1000u;
    assert(power_stage_qualify_discharge(&stage, &proof, 0u));
    sample = discharge_feedback(0u, 0u);
    assert(power_stage_begin(&stage, POWER_STAGE_DISCHARGE, profile,
                             DC_PWM_ZERO_CHANNEL, 50u, &sample, 0u));
    sample = discharge_feedback(20u, 1000u);
    sample.output_mv = 3700u;
    assert(power_stage_apply(&stage, DC_PWM_ZERO_CHANNEL, 51u,
                             &sample, 20u));
    sample = discharge_feedback(40u, 1051u);
    assert(!power_stage_apply(&stage, DC_PWM_ZERO_CHANNEL, 52u,
                              &sample, 40u));
    assert(board_safe_check());
    power_stage_reset(&stage);
    assert(power_stage_enter_idle(&stage));
    proof.target_current_ma = 2000u;
    assert(power_stage_qualify_discharge(&stage, &proof, 0u));
    sample = discharge_feedback(0u, 0u);
    assert(power_stage_begin(&stage, POWER_STAGE_DISCHARGE, profile,
                             DC_PWM_ZERO_CHANNEL, 100u, &sample, 0u));
    assert(reg(TIMER0_CH0CV)->value == 0u && reg(TIMER0_CH1CV)->value == 0u);
    sample = discharge_feedback(20u, 2000u);
    assert(power_stage_apply(&stage, DC_PWM_ZERO_CHANNEL, 101u,
                             &sample, 20u));
    sample = discharge_feedback(40u, 2051u);
    assert(!power_stage_apply(&stage, DC_PWM_ZERO_CHANNEL, 52u,
                              &sample, 40u));
    assert(board_safe_check());
    power_stage_reset(&stage);
    assert(power_stage_enter_idle(&stage));
    assert(power_stage_qualify_discharge(&stage, &proof, 0u));
    sample = discharge_feedback(0u, 0u);
    assert(power_stage_begin(&stage, POWER_STAGE_DISCHARGE, profile,
                             DC_PWM_ZERO_CHANNEL, 50u, &sample, 0u));
    reg(GPIOC_OCTL)->value = 8u;
    assert(!power_stage_active_mux_check(&stage, 1u, 0u));
    assert(board_safe_check());
    power_stage_reset(&stage);
    assert(power_stage_enter_idle(&stage));
    proof.chemistry = DISCHARGE_CONTROL_CHEMISTRY_COUNT;
    assert(!power_stage_qualify_discharge(&stage, &proof, 0u));
    assert(board_safe_check());
    const struct {
        DischargeChemistry chemistry;
        uint16_t normal_mv, too_high_mv;
    } chemistry_cases[] = {
        {DISCHARGE_CONTROL_LIFE, 3700u, 3701u},
        {DISCHARGE_CONTROL_LIHV, 4500u, 4501u}
    };
    for (unsigned i = 0u;
         i < sizeof(chemistry_cases) / sizeof(chemistry_cases[0]); ++i) {
        power_stage_reset(&stage);
        assert(power_stage_enter_idle(&stage));
        proof.chemistry = chemistry_cases[i].chemistry;
        proof.target_current_ma = 100u;
        assert(power_stage_qualify_discharge(&stage, &proof, 0u));
        sample = discharge_feedback(0u, 0u);
        sample.output_mv = chemistry_cases[i].normal_mv;
        assert(power_stage_begin(&stage, POWER_STAGE_DISCHARGE, profile,
                                 DC_PWM_ZERO_CHANNEL, 50u, &sample, 0u));
        sample = discharge_feedback(20u, 100u);
        sample.output_mv = chemistry_cases[i].normal_mv;
        assert(power_stage_apply(&stage, DC_PWM_ZERO_CHANNEL, 51u,
                                 &sample, 20u));
        sample = discharge_feedback(40u, 100u);
        sample.output_mv = chemistry_cases[i].too_high_mv;
        assert(!power_stage_apply(&stage, DC_PWM_ZERO_CHANNEL, 52u,
                                  &sample, 40u));
        assert(board_safe_check());
    }
    ChargeStageConfig charge_proof = {
        .chemistry = LITHIUM_LIION,
        .pd_contract_verified = true,
        .target_current_ma = 200u,
        .target_cell_mv = 4100u,
        .input = &input_guard
    };
    power_stage_reset(&stage);
    assert(power_stage_enter_idle(&stage));
    charge_proof.input = NULL;
    assert(!power_stage_qualify_charge(
        &stage, &charge_proof, 0u));
    assert(board_safe_check());
    power_stage_reset(&stage);
    assert(power_stage_enter_idle(&stage));
    charge_proof.input = &input_guard;
    charge_proof.pd_contract_verified = false;
    assert(!power_stage_qualify_charge(
        &stage, &charge_proof, 0u));
    assert(board_safe_check());
    power_stage_reset(&stage);
    assert(power_stage_enter_idle(&stage));
    charge_proof.pd_contract_verified = true;
    charge_proof.target_current_ma = 10100u;
    assert(!power_stage_qualify_charge(
        &stage, &charge_proof, 0u));
    assert(board_safe_check());
    power_stage_reset(&stage);
    assert(power_stage_enter_idle(&stage));
    charge_proof.target_current_ma = 10000u;
    charge_proof.target_cell_mv = 4250u;
    charge_proof.cell_feedback = true;
    assert(power_stage_qualify_charge(
        &stage, &charge_proof, 0u));
    assert(dc_pwm_profile(0u, &profile));
    DcPwmProfile recovery_profile = {0};
    assert(dc_pwm_profile(1u, &recovery_profile));
    sample = discharge_feedback(0u, 0u);
    assert(!power_stage_begin(&stage, POWER_STAGE_DISCHARGE, profile,
                              DC_PWM_ZERO_CHANNEL, 50u, &sample, 0u));
    assert(board_safe_check());
    power_stage_reset(&stage);
    assert(power_stage_enter_idle(&stage));
    assert(power_stage_qualify_charge(
        &stage, &charge_proof, 0u));
    sample = discharge_feedback(0u, 0u);
    /* Source was selected and sampled in idle, before enabling the gate. */
    reg(GPIOB_OCTL)->value = 16u;
    assert(power_stage_begin(&stage, POWER_STAGE_CHARGE, recovery_profile,
                             DC_PWM_FORWARD, 30u, &sample, 0u));
    assert((reg(GPIOB_OCTL)->value & 16u) != 0u);
    assert(reg(TIMER0_CAR)->value == 7199u);
    assert(reg(TIMER0_CH0CV)->value == 0u &&
           reg(TIMER0_CH1CV)->value == 0u);
    assert(stage.awaiting_first_correction);
    for (uint32_t time = 10u; time <= 390u; time += 10u) {
        sample = discharge_feedback(time, 0u);
        assert(power_stage_hold_zero(&stage, &sample, time));
        assert(reg(TIMER0_CAR)->value == 7199u);
        assert(reg(TIMER0_CH0CV)->value == 0u &&
               reg(TIMER0_CH1CV)->value == 0u);
    }
    sample = discharge_feedback(400u, 0u);
    charge_write_count = 0u;
    assert(power_stage_charge_activate(&stage, profile, 87u,
                                       &sample, 400u));
    assert(charge_write_count == 3u);
    assert(charge_write_trace[0] == TIMER0_CAR);
    assert(charge_write_trace[1] == TIMER0_CH0CV);
    assert(charge_write_trace[2] == TIMER0_CH1CV);
    assert(reg(TIMER0_CAR)->value == 1439u);
    assert(reg(TIMER0_CH0CV)->value == 1409u &&
           reg(TIMER0_CH1CV)->value == 87u);
    sample = discharge_feedback(410u, 200u);
    assert(power_stage_apply(&stage, DC_PWM_FORWARD, 88u,
                             &sample, 410u));
    assert(power_stage_active_mux_check(&stage, 0u, 411u));
    reg(GPIOC_OCTL)->value = 8u;
    assert(power_stage_active_mux_check(&stage, 2u, 412u));
    reg(GPIOC_OCTL)->value = 12u;
    assert(power_stage_active_mux_check(&stage, 3u, 414u));
    reg(GPIOC_OCTL)->value = 4u;
    assert(power_stage_active_mux_check(&stage, 1u, 416u));
    reg(GPIOC_OCTL)->value = 0u;
    assert(power_stage_active_mux_check(&stage, 0u, 418u));
    sample = discharge_feedback(420u, 1000u);
    assert(power_stage_apply(&stage, DC_PWM_FORWARD, 89u,
                             &sample, 420u));
    sample = discharge_feedback(430u, 13001u);
    assert(!power_stage_apply(&stage, DC_PWM_FORWARD, 90u,
                              &sample, 430u));
    assert((reg(GPIOB_OCTL)->value & 16u) == 0u);
    assert(board_safe_check());
    power_stage_reset(&stage);
    assert(power_stage_enter_idle(&stage));
    assert(power_stage_qualify_charge(
        &stage, &charge_proof, 0u));
    sample = discharge_feedback(0u, 0u);
    reg(GPIOB_OCTL)->value = 16u;
    assert(power_stage_begin(&stage, POWER_STAGE_CHARGE, profile,
                             DC_PWM_FORWARD, 30u, &sample, 0u));
    sample = discharge_feedback(10u, 100u);
    sample.output_mv = 4440u;
    assert(power_stage_apply(&stage, DC_PWM_FORWARD, 31u, &sample, 10u));
    sample = discharge_feedback(20u, 100u);
    sample.output_mv = 4701u;
    assert(!power_stage_apply(&stage, DC_PWM_FORWARD, 32u, &sample, 20u));
    assert(board_safe_check());
    power_stage_reset(&stage);
    assert(power_stage_enter_idle(&stage));
    charge_proof.cell_feedback = false;
    assert(power_stage_qualify_charge(&stage, &charge_proof, 0u));
    sample = discharge_feedback(0u, 0u);
    reg(GPIOB_OCTL)->value = 16u;
    assert(power_stage_begin(&stage, POWER_STAGE_CHARGE, profile,
                             DC_PWM_FORWARD, 30u, &sample, 0u));
    sample = discharge_feedback(10u, 100u);
    sample.output_mv = 4281u;
    assert(!power_stage_apply(&stage, DC_PWM_FORWARD, 31u, &sample, 10u));
    assert(board_safe_check());
    power_stage_reset(&stage);
    assert(power_stage_enter_idle(&stage));
    assert(input_guard_start(&input_guard, 15615u, 10000u, 0u));
    charge_proof.pd_contract_verified = false;
    charge_proof.dc_input_verified = true;
    assert(power_stage_qualify_charge(&stage, &charge_proof, 0u));
    sample = discharge_feedback(0u, 0u);
    sample.input_mv = 15615u;
    assert(power_stage_begin(&stage, POWER_STAGE_CHARGE, recovery_profile,
                             DC_PWM_FORWARD, 30u, &sample, 0u));
    assert((reg(GPIOB_OCTL)->value & 16u) == 0u);
    sample = discharge_feedback(10u, 0u);
    sample.input_mv = 15475u;
    assert(power_stage_hold_zero(&stage, &sample, 10u));
    assert(power_stage_stop(&stage));
    assert(board_safe_check());
    charge_proof.cell_feedback = true;
    charge_proof.cells = 6u;
    assert(power_stage_enter_idle(&stage));
    assert(power_stage_qualify_charge(&stage, &charge_proof, 0u));
    sample = discharge_feedback(0u, 0u);
    sample.input_mv = 15615u;
    sample.output_mv = 24000u;
    assert(power_stage_begin(&stage, POWER_STAGE_CHARGE, recovery_profile,
                             DC_PWM_FORWARD, 30u, &sample, 0u));
    sample.sampled_at_ms = 10u;
    assert(power_stage_charge_activate_mode(&stage, profile, DC_PWM_REVERSE,
                                             500u, &sample, 10u));
    assert(reg(TIMER0_CH0CV)->value == 939u &&
           reg(TIMER0_CH1CV)->value == 1409u);
    assert(power_stage_charge_balance(&stage, 0x3Fu, 10u));
    assert((reg(GPIOB_OCTL)->value & 0x407u) == 0x407u);
    assert((reg(GPIOC_OCTL)->value & 0x30u) == 0x30u);
    assert(power_stage_active_mux_check(&stage, 0u, 10u));
    assert(power_stage_charge_balance(&stage, 0u, 11u));
    sample.sampled_at_ms = 20u;
    assert(power_stage_charge_pause(&stage, &sample, 20u));
    assert(reg(TIMER0_CH0CV)->value == 0u && reg(TIMER0_CH1CV)->value == 0u);
    assert(power_stage_charge_balance(&stage, 0x24u, 20u));
    assert(power_stage_charge_balance(&stage, 0u, 30u));
    sample.sampled_at_ms = 40u;
    assert(power_stage_charge_activate_mode(&stage, profile, DC_PWM_REVERSE,
                                             500u, &sample, 40u));
    assert(power_stage_charge_balance(&stage, 0x29u, 40u));
    assert(power_stage_stop(&stage));
    assert(!reg(GPIOB_OCTL)->value && !reg(GPIOC_OCTL)->value);
    assert(power_stage_enter_idle(&stage));
    charge_proof.cells = 4u;
    charge_proof.cell_feedback = false;
    charge_proof.balance_lead_required = true;
    assert(!power_stage_qualify_charge(&stage, &charge_proof, 0u));
    assert(board_safe_check());
    power_stage_reset(&stage);
    assert(power_stage_enter_idle(&stage));
    charge_proof.balance_lead_required = false;
    assert(power_stage_qualify_charge(&stage, &charge_proof, 0u));
    sample = discharge_feedback(0u, 0u);
    sample.input_mv = 15615u;
    sample.output_mv = 14800u;
    assert(power_stage_begin(&stage, POWER_STAGE_CHARGE, recovery_profile,
                             DC_PWM_FORWARD, 30u, &sample, 0u));
    sample.sampled_at_ms = 10u;
    assert(power_stage_charge_activate(&stage, profile, 87u, &sample, 10u));
    assert(!power_stage_charge_balance(&stage, 1u, 10u));
    assert(board_safe_check());
    power_stage_reset(&stage);
    assert(power_stage_enter_idle(&stage));
    charge_proof.nickel = true;
    charge_proof.cells = 15u;
    charge_proof.target_current_ma = 10000u;
    charge_proof.cell_feedback = false;
    assert(power_stage_qualify_charge(&stage, &charge_proof, 0u));
    assert(stage.qualified_output_min_mv == 4500u &&
           stage.qualified_output_max_mv == 30000u);
    sample = discharge_feedback(0u, 0u);
    sample.input_mv = 15615u;
    sample.output_mv = 18000u;
    reg(GPIOB_OCTL)->value = 0u;
    assert(input_guard_allowed(&input_guard, sample.input_mv));
    assert(power_stage_check(&stage, 0u));
    assert(board_idle_check());
    assert(power_stage_begin(&stage, POWER_STAGE_CHARGE, recovery_profile,
                             DC_PWM_FORWARD, 30u, &sample, 0u));
    assert(power_stage_stop(&stage));
    power_stage_reset(&stage);
    assert(power_stage_enter_idle(&stage));
    charge_proof.nickel = false;
    charge_proof.lead = true;
    charge_proof.cells = 6u;
    charge_proof.target_cell_mv = 2400u;
    assert(power_stage_qualify_charge(&stage, &charge_proof, 0u));
    assert(stage.qualified_output_min_mv == 9000u &&
           stage.qualified_output_max_mv == 18000u);
    sample = discharge_feedback(0u, 0u);
    sample.input_mv = 15615u;
    sample.output_mv = 14400u;
    assert(power_stage_begin(&stage, POWER_STAGE_CHARGE, recovery_profile,
                             DC_PWM_FORWARD, 30u, &sample, 0u));
    assert(power_stage_stop(&stage));

    power_stage_reset(&stage);
    assert(power_stage_enter_idle(&stage));
    const DcPowerSettings dc_settings = {12000u, 1000u};
    assert(input_guard_start(&input_guard, 15615u, 10000u, 0u));
    sample = discharge_feedback(0u, 0u);
    sample.input_mv = 15615u;
    sample.output_mv = 0u;
    gate_high_seen = false;
    assert(power_stage_prepare_dc(&stage, dc_settings, &input_guard, false, &sample, 0u));
    assert(stage.mode == POWER_STAGE_DC_POWER && !stage.dc_enabled && !gate_high_seen);
    const DcPowerDrive initial_drive = {DC_PWM_FORWARD, DC_POWER_MIN_CONTROL};
    for (uint32_t tick = 5u; tick < 500u; tick += 5u) {
        sample.sampled_at_ms = tick;
        assert(power_stage_update_dc(&stage, initial_drive, &sample, tick));
        assert(!stage.dc_enabled && !gate_high_seen);
    }
    sample.sampled_at_ms = 500u;
    assert(power_stage_update_dc(&stage, initial_drive, &sample, 500u));
    assert(stage.dc_enabled && gate_high_seen);
    sample.sampled_at_ms = 505u;
    sample.output_mv = 12000u;
    sample.current_ma = 1100u;
    assert(power_stage_update_dc(&stage, initial_drive, &sample, 505u));
    assert(!power_stage_update_dc(&stage, initial_drive, &sample, 510u));
    assert(board_safe_check());

    power_stage_reset(&stage);
    assert(power_stage_enter_idle(&stage));
    sample.sampled_at_ms = 515u;
    sample.output_mv = 13000u;
    sample.current_ma = 0u;
    gate_high_seen = false;
    assert(!power_stage_prepare_dc(&stage, dc_settings, &input_guard, false, &sample, 515u));
    assert(board_safe_check() && !gate_high_seen);
    puts("power-stage admission, feedback and shutdown passed");
    return 0;
}
