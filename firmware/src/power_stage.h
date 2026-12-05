#ifndef POWER_STAGE_H
#define POWER_STAGE_H

#include <stdbool.h>
#include <stdint.h>

#include "dc_regulation_core.h"
#include "dc_power_control.h"
#include "discharge_control.h"

/* Owns TIMER0, its PWM pins, the enable gate and the balance outputs. */
typedef enum {
    POWER_STAGE_HARD_OFF,
    POWER_STAGE_IDLE_ZERO,
    POWER_STAGE_CHARGE,
    POWER_STAGE_DISCHARGE,
    POWER_STAGE_FAULT,
    POWER_STAGE_DC_POWER
} PowerStageMode;

typedef struct {
    PowerStageMode mode;
    DcPwmProfile profile;
    DcPwmMode pwm_mode;
    uint16_t control;
    uint16_t compare_0;
    uint16_t compare_1;
    uint32_t last_command_ms;
    uint32_t last_feedback_ms;
    uint32_t qualification_deadline_ms;
    uint32_t dc_enable_after_ms;
    uint16_t qualified_current_ma;
    uint16_t qualified_output_max_mv;
    uint16_t qualified_output_min_mv;
    uint8_t qualified_cell_count;
    uint8_t balance_mask;
    DischargeChemistry qualified_chemistry;
    const InputVoltageGuard *input_guard;
    bool charge_stage_qualified;
    bool charge_usb_pd;
    bool charge_cell_feedback;
    bool discharge_cell_feedback;
    bool measuring_ir;
    bool qualified;
    bool awaiting_first_correction;
    bool charge_paused;
    bool dc_enabled;
} PowerStage;

typedef struct {
    const InputVoltageGuard *input;
    uint16_t target_current_ma;
    DischargeChemistry chemistry;
    uint8_t cells;
    bool cell_feedback;
    bool measuring_ir;
} DischargeStageConfig;

typedef struct {
    bool pd_contract_verified;
    bool dc_input_verified;
    bool balance_lead_required;
    bool cell_feedback;
    bool storage;
    bool nickel;
    bool lead;
    LithiumChemistry chemistry;
    uint8_t cells;
    uint16_t target_current_ma;
    uint16_t target_cell_mv;
    const InputVoltageGuard *input;
} ChargeStageConfig;

typedef struct {
    bool input_valid;
    bool output_valid;
    bool current_valid;
    bool battery_absent;
    bool reverse_current;
    uint16_t input_mv;
    uint16_t output_mv;
    uint16_t current_ma;
    uint32_t sampled_at_ms;
} PowerStageFeedback;

/* Configure zero-output/timer handoff, then hold the gate low for 500 ms.
 * Each update requires fresh, qualified feedback, including during startup. */
bool power_stage_prepare_dc(PowerStage *stage, DcPowerSettings settings,
    const InputVoltageGuard *input, bool usb_pd, const PowerStageFeedback *feedback,
    uint32_t now_ms);
bool power_stage_update_dc(PowerStage *stage, DcPowerDrive drive,
    const PowerStageFeedback *feedback, uint32_t now_ms);

/* Disarm is unconditional; a failed off-state readback reports FAULT, never
 * HARD_OFF. Gate polarity and loaded behavior still need board validation. */
void power_stage_reset(PowerStage *stage);
void power_stage_hard_off(PowerStage *stage);
/* User STOP is an unconditional gate/timer shutdown. A failed off-state
 * readback latches FAULT instead of reporting a successful stop. */
bool power_stage_stop(PowerStage *stage);
/* Tighten the qualified envelope only while measured current and PWM
 * already fit inside the new one. The caller keeps ramping when deferred. */
bool power_stage_track_current(PowerStage *stage, uint16_t target_ma,
                               uint16_t measured_ma);
PowerStageMode power_stage_mode(const PowerStage *stage);
bool power_stage_enter_idle(PowerStage *stage);
bool power_stage_check(PowerStage *stage, uint32_t now_ms);

/* Qualify the selected program against the current input and board state. */
bool power_stage_qualify_discharge(
    PowerStage *stage, const DischargeStageConfig *config,
    uint32_t now_ms);
bool power_stage_qualify_charge(
    PowerStage *stage, const ChargeStageConfig *config,
    uint32_t now_ms);
bool power_stage_begin(PowerStage *stage, PowerStageMode direction,
                       DcPwmProfile profile, DcPwmMode pwm_mode,
                       uint16_t control,
                       const PowerStageFeedback *feedback,
                       uint32_t now_ms);
bool power_stage_apply(PowerStage *stage, DcPwmMode pwm_mode,
                       uint16_t control,
                       const PowerStageFeedback *feedback,
                       uint32_t now_ms);
/* Refresh readback and feedback while both compares remain zero. */
bool power_stage_hold_zero(PowerStage *stage,
                           const PowerStageFeedback *feedback,
                           uint32_t now_ms);
/* Read back PC2/PC3 together with the live stage before and after an ADC
 * mux conversion. A mismatch hard-disarms the stage. */
bool power_stage_active_mux_check(PowerStage *stage, uint8_t selector,
                                  uint32_t now_ms);
bool power_stage_discharge_balance(PowerStage *stage, uint8_t mask,
                                   uint32_t now_ms);
/* Switch from the zero-compare recovery period to the charge seed using a
 * fresh feedback frame. */
bool power_stage_charge_pause(PowerStage *stage,
                              const PowerStageFeedback *feedback,
                              uint32_t now_ms);
bool power_stage_charge_balance(PowerStage *stage, uint8_t mask,
                                uint32_t now_ms);
bool power_stage_charge_activate_mode(PowerStage *stage, DcPwmProfile profile,
                                 DcPwmMode mode, uint16_t control,
                                 const PowerStageFeedback *feedback,
                                 uint32_t now_ms);
bool power_stage_charge_activate(PowerStage *stage, DcPwmProfile profile,
                                 uint16_t control,
                                 const PowerStageFeedback *feedback,
                                 uint32_t now_ms);

#endif
