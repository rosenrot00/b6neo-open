#include "power_stage.h"

#include <stddef.h>

#include "battery_measure.h"
#include "safe_io.h"
#include "discharge_control.h"
#include "charge_control.h"
#include "lithium_logic.h"


enum {
    RCU_APB2EN = 0x40021018u,
    AFIO_PCF0 = 0x40010004u,
    GPIOA_CTL1 = 0x40010804u,
    GPIOB_CTL0 = 0x40010C00u,
    GPIOB_CTL1 = 0x40010C04u,
    GPIOB_OCTL = 0x40010C0Cu,
    GPIOB_BOP = 0x40010C10u,
    GPIOC_OCTL = 0x4001100Cu,
    GPIOC_BOP = 0x40011010u,
    TIMER0_CTL0 = 0x40012C00u,
    TIMER0_CTL1 = 0x40012C04u,
    TIMER0_SMCFG = 0x40012C08u,
    TIMER0_SWEVG = 0x40012C14u,
    TIMER0_CHCTL0 = 0x40012C18u,
    TIMER0_CHCTL2 = 0x40012C20u,
    TIMER0_PSC = 0x40012C28u,
    TIMER0_CAR = 0x40012C2Cu,
    TIMER0_CREP = 0x40012C30u,
    TIMER0_CH0CV = 0x40012C34u,
    TIMER0_CH1CV = 0x40012C38u,
    TIMER0_CCHP = 0x40012C44u,
    PB4 = 1u << 4u,
    PB5 = 1u << 5u,
    BALANCE_B = (1u << 0u) | (1u << 1u) | (1u << 2u) | (1u << 10u),
    BALANCE_C = (1u << 4u) | (1u << 5u),
    START_QUALIFICATION_MS = 2050u,
    ACTIVE_COMMAND_MAX_AGE_MS = 35u,
    FEEDBACK_MAX_AGE_MS = 10u,
    ROLLING_LEASE_MS = 100u,
    DC_GATE_SETTLE_MS = 500u
};

#ifdef POWER_STAGE_TEST
extern uint32_t power_stage_test_read32(uint32_t address);
extern void power_stage_test_write32(uint32_t address, uint32_t value);
static uint32_t read32(uint32_t address)
{ return power_stage_test_read32(address); }
static void write32(uint32_t address, uint32_t value)
{ power_stage_test_write32(address, value); }
#else
static uint32_t read32(uint32_t address)
{ return *(volatile const uint32_t *)(uintptr_t)address; }
static void write32(uint32_t address, uint32_t value)
{ *(volatile uint32_t *)(uintptr_t)address = value; }
#endif

static bool active(PowerStageMode mode)
{ return mode == POWER_STAGE_CHARGE || mode == POWER_STAGE_DISCHARGE ||
         mode == POWER_STAGE_DC_POWER; }

static void clear_state(PowerStage *stage, PowerStageMode mode)
{
    if (!stage) return;
    *stage = (PowerStage){0};
    stage->mode = mode;
}

static bool hard_off_checked(PowerStage *stage)
{
    /* Disarm first, then report HARD_OFF only if the pins and timer read back
     * safe. A stuck output must never be represented as an idle state. */
    safe_io_disarm();
    bool off = board_safe_check();
    clear_state(stage, off ? POWER_STAGE_HARD_OFF : POWER_STAGE_FAULT);
    return off;
}

void power_stage_hard_off(PowerStage *stage)
{ (void)hard_off_checked(stage); }

bool power_stage_stop(PowerStage *stage)
{ return hard_off_checked(stage); }

static bool fault(PowerStage *stage)
{
    power_stage_hard_off(stage);
    if (stage) stage->mode = POWER_STAGE_FAULT;
    return false;
}

void power_stage_reset(PowerStage *stage)
{ power_stage_hard_off(stage); }

PowerStageMode power_stage_mode(const PowerStage *stage)
{ return stage ? stage->mode : POWER_STAGE_FAULT; }

bool power_stage_enter_idle(PowerStage *stage)
{
    if (!stage || stage->mode != POWER_STAGE_HARD_OFF ||
        !board_safe_check() || !board_idle_enter())
        return fault(stage);
    stage->mode = POWER_STAGE_IDLE_ZERO;
    return board_idle_check() || fault(stage);
}

static uint16_t active_current_limit(const PowerStage *stage)
{
    if (stage && stage->charge_stage_qualified)
        return stage->qualified_current_ma == LITHIUM_LOW_CHARGE_MA ?
            LOW_CURRENT_CHARGE_FAULT_MA : 13000u;
    if (!stage ||
        !discharge_control_target_valid(stage->qualified_current_ma))
        return 0u;
    return (uint16_t)(stage->qualified_current_ma +
        DISCHARGE_CONTROL_OVERCURRENT_MARGIN_MA);
}

bool power_stage_track_current(PowerStage *stage, uint16_t target_ma,
                               uint16_t measured_ma)
{
    if (!stage || !stage->qualified ||
        (stage->mode != POWER_STAGE_CHARGE && stage->mode != POWER_STAGE_DISCHARGE))
        return false;
    if (stage->mode == POWER_STAGE_CHARGE) {
        if (target_ma < LITHIUM_LOW_CHARGE_MA || target_ma > 10000u ||
            target_ma % 100u != 0u ||
            (target_ma == LITHIUM_LOW_CHARGE_MA &&
             measured_ma > LOW_CURRENT_CHARGE_FAULT_MA)) return false;
    } else if (!discharge_control_target_valid(target_ma) ||
               measured_ma > target_ma + DISCHARGE_CONTROL_OVERCURRENT_MARGIN_MA ||
               stage->control > discharge_control_control_limit(target_ma))
        return false;
    stage->qualified_current_ma = target_ma;
    return true;
}

static bool stage_feedback_valid(const PowerStage *stage,
                                 const PowerStageFeedback *feedback,
                                 uint32_t now_ms, bool entering,
                                 uint16_t max_current_ma)
{
    if (stage && stage->charge_stage_qualified) {
        if (!feedback || !feedback->input_valid ||
            !feedback->output_valid || !feedback->current_valid ||
            feedback->battery_absent ||
            (uint32_t)(now_ms - feedback->sampled_at_ms) >
                FEEDBACK_MAX_AGE_MS ||
            !input_guard_allowed(stage->input_guard, feedback->input_mv) ||
            feedback->output_mv < stage->qualified_output_min_mv ||
            feedback->output_mv > stage->qualified_output_max_mv ||
            feedback->current_ma > max_current_ma)
            return false;
        return !entering || feedback->current_ma <= 30u;
    }
    uint16_t floor_mv = DISCHARGE_CONTROL_LIION_MIN_MV;
    uint16_t ceiling_mv = DISCHARGE_CONTROL_LIION_MAX_MV;
    if (!stage || !discharge_control_voltage_bounds(
            stage->qualified_chemistry, &floor_mv, &ceiling_mv))
        return false;
    if (!stage || !feedback || !feedback->input_valid || !feedback->output_valid ||
        !feedback->current_valid || feedback->battery_absent ||
        (uint32_t)(now_ms - feedback->sampled_at_ms) > FEEDBACK_MAX_AGE_MS ||
        !input_guard_allowed(stage->input_guard,
                                          feedback->input_mv) ||
        feedback->output_mv < floor_mv * stage->qualified_cell_count ||
        feedback->output_mv > ceiling_mv * stage->qualified_cell_count +
            (stage->qualified_cell_count > 1u ?
                DISCHARGE_CONTROL_TAP_MAX_DELTA_MV : 0u) ||
        feedback->current_ma > max_current_ma) return false;
    return !entering || feedback->current_ma <= 30u;
}

static bool profile_and_mode_ok(PowerStageMode direction,
                                DcPwmProfile profile, DcPwmMode pwm_mode,
                                uint16_t control)
{
    DcPwmProfile expected = {0};
    if (direction == POWER_STAGE_CHARGE || direction == POWER_STAGE_DC_POWER) {
        if (pwm_mode != DC_PWM_FORWARD && pwm_mode != DC_PWM_REVERSE)
            return false;
        const uint16_t minimum = direction == POWER_STAGE_DC_POWER && pwm_mode == DC_PWM_REVERSE ?
            0u : DC_POWER_MIN_CONTROL;
        if (dc_pwm_profile(0u, &expected) &&
            profile.period == expected.period &&
            profile.max_control == expected.max_control &&
            control >= minimum && control <= expected.max_control) return true;
        if (direction == POWER_STAGE_DC_POWER) return false;
        /* The IR timer profile is permitted only while holding zero
         * compares. */
        return dc_pwm_profile(1u, &expected) &&
               profile.period == expected.period &&
               profile.max_control == expected.max_control &&
               control == 30u && pwm_mode == DC_PWM_FORWARD;
    }
    return direction == POWER_STAGE_DISCHARGE &&
           pwm_mode == DC_PWM_ZERO_CHANNEL &&
           dc_pwm_profile(1u, &expected) &&
           profile.period == expected.period &&
           profile.max_control == expected.max_control &&
           control >= 30u &&
           control <= DISCHARGE_CONTROL_MANUAL_MAX_CONTROL;
}

static uint32_t balance_port_b(uint8_t mask)
{
    return ((mask & 0x1Cu) >> 2u) | ((mask & 0x20u) << 5u);
}

static uint32_t balance_port_c(uint8_t mask)
{
    return (mask & 3u) << 4u;
}

static bool active_registers_match(const PowerStage *stage, bool gate_high)
{
    if (!stage || !active(stage->mode)) return false;
    if (stage->mode == POWER_STAGE_DISCHARGE && stage->control >
        discharge_control_control_limit(stage->qualified_current_ma))
        return false;
    if (!profile_and_mode_ok(stage->mode, stage->profile,
                             stage->pwm_mode, stage->control)) return false;
    DcPwmPlan expected = dc_pwm_map(stage->profile, stage->pwm_mode,
                                    stage->control);
    if (!expected.valid) return false;
    if (stage->awaiting_first_correction) {
        bool discharge_seed_ok = stage->control == DISCHARGE_CONTROL_INITIAL_CONTROL;
        /* Use seed 100 for the 2 A IR pulse below 16 V. Hold zero compares
         * until the first valid feedback update. */
        discharge_seed_ok = discharge_seed_ok ||
            (stage->qualified_current_ma == 2000u && stage->control == 100u);
        if ((stage->mode != POWER_STAGE_DISCHARGE &&
             stage->mode != POWER_STAGE_CHARGE) ||
            (stage->mode == POWER_STAGE_DISCHARGE && !discharge_seed_ok) ||
            stage->compare_0 != 0u ||
            stage->compare_1 != 0u) return false;
    } else if (stage->charge_paused) {
        if (stage->mode != POWER_STAGE_CHARGE ||
            stage->compare_0 || stage->compare_1) return false;
    } else
    if (stage->compare_0 != expected.compare_0 ||
        stage->compare_1 != expected.compare_1) return false;
    if (stage->mode == POWER_STAGE_CHARGE &&
        stage->profile.period == 7199u &&
        !stage->awaiting_first_correction) return false;
    return ((read32(GPIOB_OCTL) & PB5) != 0u) == gate_high &&
           ((read32(GPIOB_OCTL) & PB4) != 0u) ==
               (stage->mode != POWER_STAGE_DISCHARGE && stage->charge_usb_pd) &&
           (read32(GPIOB_OCTL) & BALANCE_B) ==
               balance_port_b(stage->balance_mask) &&
           (read32(GPIOC_OCTL) & BALANCE_C) ==
               balance_port_c(stage->balance_mask) &&
           (read32(RCU_APB2EN) & 0x81Du) == 0x81Du &&
           (read32(AFIO_PCF0) & 0xC0u) == 0u &&
           ((read32(GPIOB_CTL0) >> 20u) & 15u) == 1u &&
           (read32(GPIOA_CTL1) & 0xFFu) == 0xBBu &&
           ((read32(GPIOB_CTL1) >> 20u) & 0xFFu) == 0xBBu &&
           read32(TIMER0_CTL0) == 0x81u &&
           read32(TIMER0_CTL1) == 0x500u &&
           read32(TIMER0_SMCFG) == 0u &&
           read32(TIMER0_CHCTL0) == 0x7C7Cu &&
           read32(TIMER0_CHCTL2) == 0x55u &&
           read32(TIMER0_PSC) == 0u &&
           read32(TIMER0_CAR) == stage->profile.period &&
           read32(TIMER0_CREP) == 0u &&
           read32(TIMER0_CH0CV) == stage->compare_0 &&
           read32(TIMER0_CH1CV) == stage->compare_1 &&
           read32(TIMER0_CCHP) == 0xA005u;
}

static bool apply_balance_mask(PowerStage *stage, uint8_t mask)
{
    uint32_t b = balance_port_b(mask);
    uint32_t c = balance_port_c(mask);
    write32(GPIOB_BOP, ((BALANCE_B & ~b) << 16u) | b);
    write32(GPIOC_BOP, ((BALANCE_C & ~c) << 16u) | c);
    stage->balance_mask = mask;
    return active_registers_match(stage, true) || fault(stage);
}

bool power_stage_check(PowerStage *stage, uint32_t now_ms)
{
    if (!stage) return fault(stage);
    if (stage->mode == POWER_STAGE_HARD_OFF)
        return board_safe_check() || fault(stage);
    if (stage->mode == POWER_STAGE_IDLE_ZERO)
        return board_idle_check() || fault(stage);
    if (active(stage->mode) && stage->qualified &&
        (uint32_t)(now_ms - stage->last_command_ms) <=
            (stage->charge_stage_qualified ? 30u :
             ACTIVE_COMMAND_MAX_AGE_MS) &&
        (int32_t)(stage->qualification_deadline_ms - now_ms) > 0 &&
        active_registers_match(stage, stage->mode != POWER_STAGE_DC_POWER ||
                                      stage->dc_enabled)) return true;
    return fault(stage);
}

bool power_stage_active_mux_check(PowerStage *stage, uint8_t selector,
                                  uint32_t now_ms)
{
    if (!stage || selector > 3u ||
        (stage->mode != POWER_STAGE_DISCHARGE &&
         stage->mode != POWER_STAGE_CHARGE) ||
        !power_stage_check(stage, now_ms)) return fault(stage);
    uint32_t expected = ((selector & 1u) ? (1u << 2u) : 0u) |
                        ((selector & 2u) ? (1u << 3u) : 0u);
    if ((read32(GPIOC_OCTL) & ((1u << 2u) | (1u << 3u))) != expected)
        return fault(stage);
    return true;
}

bool power_stage_qualify_discharge(
    PowerStage *stage, const DischargeStageConfig *config,
    uint32_t now_ms)
{
    if (!stage || stage->mode != POWER_STAGE_IDLE_ZERO || !config ||
        config->cells > (discharge_uses_lithium_limits(config->chemistry) ?
                           6u : 15u) ||
        !discharge_control_target_valid(config->target_current_ma) ||
        (unsigned)config->chemistry >=
            DISCHARGE_CONTROL_CHEMISTRY_COUNT ||
        !config->input || config->input->reference_mv == 0u ||
        !power_stage_check(stage, now_ms)) return fault(stage);
    stage->qualification_deadline_ms = now_ms + START_QUALIFICATION_MS;
    stage->qualified = true;
    stage->input_guard = config->input;
    stage->qualified_current_ma = config->target_current_ma;
    stage->qualified_chemistry = config->chemistry;
    stage->qualified_cell_count = config->cells ? config->cells : 1u;
    stage->charge_stage_qualified = false;
    stage->discharge_cell_feedback = config->cell_feedback;
    stage->measuring_ir = config->measuring_ir;
    return true;
}

bool power_stage_qualify_charge(
    PowerStage *stage, const ChargeStageConfig *config,
    uint32_t now_ms)
{
    if (!stage || stage->mode != POWER_STAGE_IDLE_ZERO || !config ||
        config->cells > (config->nickel ? 15u : 6u) ||
        (config->balance_lead_required && !config->cell_feedback) ||
        config->pd_contract_verified == config->dc_input_verified ||
        (config->nickel && config->lead) ||
        !config->input || config->input->reference_mv == 0u ||
        (config->nickel || config->lead ?
            (config->cells == 0u ||
             config->target_current_ma < 200u ||
             config->target_current_ma > 10000u ||
             (config->lead && config->cells != 3u &&
              config->cells != 6u) ||
             (config->lead &&
              (config->target_cell_mv < 2300u ||
               config->target_cell_mv > 2750u ||
               (config->target_cell_mv - 2300u) % 10u != 0u))) :
            !charge_control_target_valid(config->chemistry, config->storage,
                                          config->target_cell_mv,
                                          config->target_current_ma)) ||
        !power_stage_check(stage, now_ms)) return fault(stage);
    stage->qualification_deadline_ms = now_ms + START_QUALIFICATION_MS;
    stage->qualified = true;
    stage->charge_stage_qualified = true;
    stage->charge_usb_pd = config->pd_contract_verified;
    stage->charge_cell_feedback = config->cell_feedback;
    stage->input_guard = config->input;
    stage->qualified_current_ma = config->target_current_ma;
    stage->qualified_cell_count = config->cells ? config->cells : 1u;
    stage->qualified_output_min_mv = config->lead ?
        (uint16_t)(1500u * stage->qualified_cell_count) :
        config->nickel ? (uint16_t)(300u * stage->qualified_cell_count) :
        charge_control_pack_floor_mv(
            config->chemistry, stage->qualified_cell_count, config->cell_feedback);
    stage->qualified_output_max_mv = config->lead ?
        (uint16_t)(3000u * stage->qualified_cell_count) :
        config->nickel ? (uint16_t)(2000u * stage->qualified_cell_count) :
        charge_control_pack_limit_for_cells(
            config->chemistry, config->target_cell_mv, config->cell_feedback,
            stage->qualified_cell_count);
    return true;
}

static bool configure_active_timer(PowerStage *stage, PowerStageMode direction,
    DcPwmProfile profile, DcPwmMode pwm_mode, uint16_t control,
    const PowerStageFeedback *feedback, uint32_t now_ms, bool zero_compares)
{
    DcPwmPlan plan = dc_pwm_map(profile, pwm_mode, control);
    if (!plan.valid || plan.compare_0 > profile.period ||
        plan.compare_1 > profile.period) return fault(stage);
    const bool usb_pd = direction != POWER_STAGE_DISCHARGE && stage->charge_usb_pd;
    if (!board_idle_handoff(usb_pd)) return fault(stage);

    /* Disable both PWM channels and the timer's output enable before
     * changing the timer profile. The gate-enable pin alone is insufficient. */
    write32(GPIOB_BOP, PB5 << 16u);
    write32(TIMER0_CH0CV, 0u);
    write32(TIMER0_CH1CV, 0u);
    write32(TIMER0_CCHP, 0x2005u);
    write32(TIMER0_CHCTL2, 0u);
    write32(TIMER0_CTL0, 0x80u);
    write32(TIMER0_CAR, profile.period);
    write32(TIMER0_SWEVG, 1u);
    /* Enable the timer with zero compares. Applying charge PWM requires
     * recovery time and a fresh feedback frame. */
    write32(TIMER0_CH0CV, 0u);
    write32(TIMER0_CH1CV, 0u);
    write32(TIMER0_CTL0, 0x81u);
    write32(TIMER0_CHCTL2, 0x04u);
    write32(TIMER0_CCHP, 0xA005u);
    write32(TIMER0_CHCTL2, 0x05u);
    write32(TIMER0_CHCTL2, 0x15u);
    write32(TIMER0_CHCTL2, 0x55u);
    stage->mode = direction;
    stage->profile = profile;
    stage->pwm_mode = pwm_mode;
    stage->control = control;
    stage->compare_0 = zero_compares ? 0u : plan.compare_0;
    stage->compare_1 = zero_compares ? 0u : plan.compare_1;
    stage->awaiting_first_correction = zero_compares;
    if (!zero_compares) {
        write32(TIMER0_CH0CV, plan.compare_0);
        write32(TIMER0_CH1CV, plan.compare_1);
    }
    stage->last_command_ms = now_ms;
    stage->last_feedback_ms = feedback->sampled_at_ms;
    /* Do not assert the external gate until the intended mode, period,
     * compares and all four output-pad modes pass readback. */
    return active_registers_match(stage, false) || fault(stage);
}

bool power_stage_begin(PowerStage *stage, PowerStageMode direction,
                       DcPwmProfile profile, DcPwmMode pwm_mode,
                       uint16_t control,
                       const PowerStageFeedback *feedback,
                       uint32_t now_ms)
{
    if (!stage || stage->mode != POWER_STAGE_IDLE_ZERO || !stage->qualified ||
        (direction != POWER_STAGE_CHARGE && direction != POWER_STAGE_DISCHARGE) ||
        stage->charge_stage_qualified != (direction == POWER_STAGE_CHARGE) ||
        (int32_t)(stage->qualification_deadline_ms - now_ms) <= 0 ||
        !board_idle_check() ||
        !profile_and_mode_ok(direction, profile, pwm_mode, control) ||
        !stage_feedback_valid(stage, feedback, now_ms, true,
                              active_current_limit(stage))) return fault(stage);
    if (!configure_active_timer(stage, direction, profile, pwm_mode, control,
                                feedback, now_ms, true)) return false;
    write32(GPIOB_BOP, PB5);
    return active_registers_match(stage, true) || fault(stage);
}

static bool dc_feedback_valid(const PowerStage *stage, const PowerStageFeedback *feedback,
                              uint32_t now_ms, bool enabled)
{
    return feedback && feedback->input_valid && feedback->output_valid &&
        feedback->current_valid && now_ms - feedback->sampled_at_ms <= FEEDBACK_MAX_AGE_MS &&
        input_guard_allowed(stage->input_guard, feedback->input_mv) &&
        (enabled ? feedback->output_mv <= stage->qualified_output_max_mv &&
                   feedback->current_ma <= dc_power_trip_current(stage->qualified_current_ma) &&
                   (!feedback->reverse_current || feedback->current_ma <= DC_POWER_MAX_REVERSE_MA) :
                   feedback->output_mv < BATTERY_UPDATE_IDLE_OUTPUT_MAX_MV &&
                   feedback->current_ma <= 30u);
}

bool power_stage_prepare_dc(PowerStage *stage, DcPowerSettings settings,
    const InputVoltageGuard *input, bool usb_pd, const PowerStageFeedback *feedback,
    uint32_t now_ms)
{
    DcPwmProfile profile;
    if (!stage || stage->mode != POWER_STAGE_IDLE_ZERO || !board_idle_check() ||
        !input || !dc_power_settings_valid(settings) || !dc_pwm_profile(0u, &profile))
        return fault(stage);
    stage->input_guard = input;
    stage->qualified_current_ma = settings.current_ma;
    stage->qualified_output_max_mv = settings.voltage_mv + DC_POWER_OVERVOLTAGE_MARGIN_MV;
    if (!dc_feedback_valid(stage, feedback, now_ms, false)) return fault(stage);
    stage->qualified = true;
    stage->charge_usb_pd = usb_pd;
    stage->qualification_deadline_ms = now_ms + ROLLING_LEASE_MS;
    stage->dc_enable_after_ms = now_ms + DC_GATE_SETTLE_MS;
    /* Begin in buck at minimum drive. The current and voltage loops ramp
     * from there once the physical gate is enabled. */
    return configure_active_timer(stage, POWER_STAGE_DC_POWER, profile, DC_PWM_FORWARD,
                                  DC_POWER_MIN_CONTROL, feedback, now_ms, false);
}

bool power_stage_update_dc(PowerStage *stage, DcPowerDrive drive,
    const PowerStageFeedback *feedback, uint32_t now_ms)
{
    if (!stage || stage->mode != POWER_STAGE_DC_POWER || !power_stage_check(stage, now_ms) ||
        !dc_feedback_valid(stage, feedback, now_ms, stage->dc_enabled) ||
        (int32_t)(feedback->sampled_at_ms - stage->last_feedback_ms) <= 0 ||
        !profile_and_mode_ok(stage->mode, stage->profile, drive.mode, drive.control))
        return fault(stage);

    if (stage->dc_enabled) {
        const uint16_t maximum = stage->profile.max_control;
        if (stage->pwm_mode == drive.mode) {
            int delta = (int)drive.control - stage->control;
            if (delta < -(int)DC_POWER_MAX_CONTROL_STEP || delta > (int)DC_POWER_MAX_CONTROL_STEP)
                return fault(stage);
        } else if (!((stage->control == maximum && drive.control == 0u &&
                      stage->pwm_mode == DC_PWM_FORWARD) ||
                     (stage->control == 0u && drive.control == maximum &&
                      stage->pwm_mode == DC_PWM_REVERSE))) return fault(stage);
        DcPwmPlan plan = dc_pwm_map(stage->profile, drive.mode, drive.control);
        write32(TIMER0_CH0CV, plan.compare_0);
        write32(TIMER0_CH1CV, plan.compare_1);
        stage->pwm_mode = drive.mode;
        stage->control = drive.control;
        stage->compare_0 = plan.compare_0;
        stage->compare_1 = plan.compare_1;
    } else {
        if (drive.mode != stage->pwm_mode || drive.control != stage->control)
            return fault(stage);
        if ((int32_t)(now_ms - stage->dc_enable_after_ms) >= 0) {
            write32(GPIOB_BOP, PB5);
            stage->dc_enabled = true;
        }
    }
    stage->last_command_ms = now_ms;
    stage->last_feedback_ms = feedback->sampled_at_ms;
    stage->qualification_deadline_ms = now_ms + ROLLING_LEASE_MS;
    return active_registers_match(stage, stage->dc_enabled) || fault(stage);
}

bool power_stage_apply(PowerStage *stage, DcPwmMode pwm_mode,
                       uint16_t control,
                       const PowerStageFeedback *feedback,
                       uint32_t now_ms)
{
    const bool mode_handoff = stage && stage->mode == POWER_STAGE_CHARGE &&
        stage->qualified_cell_count > 1u &&
        ((stage->pwm_mode == DC_PWM_FORWARD && pwm_mode == DC_PWM_REVERSE &&
          stage->control == stage->profile.max_control && control == 30u) ||
         (stage->pwm_mode == DC_PWM_REVERSE && pwm_mode == DC_PWM_FORWARD &&
          stage->control == 30u && control == stage->profile.max_control));
    /* Above the IR regulation band, accept fresh feedback only for a PWM reduction. */
    const bool reducing_ir = stage && stage->mode == POWER_STAGE_DISCHARGE &&
        stage->measuring_ir && control < stage->control;
    if (!stage || (stage->mode != POWER_STAGE_CHARGE &&
                   stage->mode != POWER_STAGE_DISCHARGE) || stage->charge_paused ||
        !power_stage_check(stage, now_ms) ||
        !stage_feedback_valid(stage, feedback, now_ms, false,
                           reducing_ir ? UINT16_MAX : active_current_limit(stage)) ||
        (int32_t)(feedback->sampled_at_ms -
                  stage->last_feedback_ms) <= 0 ||
        (stage->mode == POWER_STAGE_CHARGE &&
         stage->profile.period == 7199u) ||
        (pwm_mode != stage->pwm_mode && !mode_handoff) ||
        control == 0u ||
        (stage->charge_stage_qualified ?
            control > stage->profile.max_control :
            control > discharge_control_control_limit(
                stage->qualified_current_ma)) ||
        (!mode_handoff && (control + 1u < stage->control ||
                           control > stage->control + 1u))) return fault(stage);
    DcPwmPlan plan = dc_pwm_map(stage->profile, pwm_mode, control);
    if (!plan.valid || plan.compare_0 > stage->profile.period ||
        plan.compare_1 > stage->profile.period) return fault(stage);
    write32(TIMER0_CH0CV, plan.compare_0);
    write32(TIMER0_CH1CV, plan.compare_1);
    stage->pwm_mode = pwm_mode;
    stage->control = control;
    stage->compare_0 = plan.compare_0;
    stage->compare_1 = plan.compare_1;
    stage->awaiting_first_correction = false;
    stage->last_command_ms = now_ms;
    stage->last_feedback_ms = feedback->sampled_at_ms;
    stage->qualification_deadline_ms = now_ms + ROLLING_LEASE_MS;
    return active_registers_match(stage, true) || fault(stage);
}

bool power_stage_charge_pause(PowerStage *stage,
                              const PowerStageFeedback *feedback,
                              uint32_t now_ms)
{
    if (!stage || stage->mode != POWER_STAGE_CHARGE || !stage->charge_cell_feedback ||
        stage->awaiting_first_correction || stage->qualified_cell_count < 2u ||
        !power_stage_check(stage, now_ms) ||
        !stage_feedback_valid(stage, feedback, now_ms, false,
                           active_current_limit(stage)) ||
        (int32_t)(feedback->sampled_at_ms - stage->last_feedback_ms) < 0)
        return fault(stage);
    write32(TIMER0_CH0CV, 0u);
    write32(TIMER0_CH1CV, 0u);
    write32(TIMER0_SWEVG, 1u);
    stage->compare_0 = 0u;
    stage->compare_1 = 0u;
    stage->charge_paused = true;
    stage->last_feedback_ms = feedback->sampled_at_ms;
    stage->last_command_ms = now_ms;
    stage->qualification_deadline_ms = now_ms + ROLLING_LEASE_MS;
    return active_registers_match(stage, true) || fault(stage);
}

bool power_stage_charge_balance(PowerStage *stage, uint8_t mask,
                                uint32_t now_ms)
{
    if (!stage || stage->mode != POWER_STAGE_CHARGE || !stage->charge_cell_feedback ||
        stage->awaiting_first_correction || stage->qualified_cell_count < 2u ||
        mask >= (1u << stage->qualified_cell_count) ||
        !power_stage_check(stage, now_ms))
        return fault(stage);
    return apply_balance_mask(stage, mask);
}

bool power_stage_charge_activate_mode(PowerStage *stage, DcPwmProfile profile,
                                 DcPwmMode mode, uint16_t control,
                                 const PowerStageFeedback *feedback,
                                 uint32_t now_ms)
{
    DcPwmProfile recovery = {0};
    DcPwmProfile charge = {0};
    if (!stage || stage->mode != POWER_STAGE_CHARGE ||
        !stage->charge_stage_qualified ||
        (!stage->awaiting_first_correction && !stage->charge_paused) ||
        (mode != DC_PWM_FORWARD &&
         (mode != DC_PWM_REVERSE || stage->qualified_cell_count < 2u)) ||
        !dc_pwm_profile(1u, &recovery) ||
        (!stage->charge_paused &&
         (stage->profile.period != recovery.period ||
          stage->profile.max_control != recovery.max_control)) ||
        !dc_pwm_profile(0u, &charge) ||
        profile.period != charge.period ||
        profile.max_control != charge.max_control ||
        control < 30u || control > charge.max_control ||
        !power_stage_check(stage, now_ms) ||
        !stage_feedback_valid(stage, feedback, now_ms, false,
                           active_current_limit(stage)) ||
        (int32_t)(feedback->sampled_at_ms -
                  stage->last_feedback_ms) <= 0)
        return fault(stage);
    DcPwmPlan plan = dc_pwm_map(profile, mode, control);
    if (!plan.valid || plan.compare_0 > profile.period ||
        plan.compare_1 > profile.period) return fault(stage);

    /* Hold both compares at zero during IR recovery. Set the charge timer
     * period before loading the two new compares. */
    write32(TIMER0_CAR, profile.period);
    write32(TIMER0_CH0CV, plan.compare_0);
    write32(TIMER0_CH1CV, plan.compare_1);
    stage->profile = profile;
    stage->pwm_mode = mode;
    stage->control = control;
    stage->compare_0 = plan.compare_0;
    stage->compare_1 = plan.compare_1;
    stage->awaiting_first_correction = false;
    stage->charge_paused = false;
    stage->last_command_ms = now_ms;
    stage->last_feedback_ms = feedback->sampled_at_ms;
    stage->qualification_deadline_ms = now_ms + ROLLING_LEASE_MS;
    return active_registers_match(stage, true) || fault(stage);
}

bool power_stage_charge_activate(PowerStage *stage, DcPwmProfile profile,
                                 uint16_t control,
                                 const PowerStageFeedback *feedback,
                                 uint32_t now_ms)
{
    return power_stage_charge_activate_mode(stage, profile, DC_PWM_FORWARD,
                                            control, feedback, now_ms);
}


bool power_stage_discharge_balance(PowerStage *stage, uint8_t mask,
                                   uint32_t now_ms)
{
    if (!stage || stage->mode != POWER_STAGE_DISCHARGE ||
        !stage->discharge_cell_feedback || stage->awaiting_first_correction ||
        (unsigned)stage->qualified_chemistry > DISCHARGE_CONTROL_LIHV ||
        stage->qualified_cell_count < 2u || stage->qualified_cell_count > 6u ||
        mask >= (1u << stage->qualified_cell_count) ||
        !power_stage_check(stage, now_ms))
        return fault(stage);
    return apply_balance_mask(stage, mask);
}

bool power_stage_hold_zero(PowerStage *stage,
                           const PowerStageFeedback *feedback,
                           uint32_t now_ms)
{
    if (!stage || !stage->awaiting_first_correction ||
        !power_stage_check(stage, now_ms) ||
        !stage_feedback_valid(stage, feedback, now_ms, false,
                           active_current_limit(stage)) ||
        (int32_t)(feedback->sampled_at_ms - stage->last_feedback_ms) <= 0)
        return fault(stage);
    stage->last_command_ms = now_ms;
    stage->last_feedback_ms = feedback->sampled_at_ms;
    stage->qualification_deadline_ms = now_ms + ROLLING_LEASE_MS;
    return active_registers_match(stage, true) || fault(stage);
}
