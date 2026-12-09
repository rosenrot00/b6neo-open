#ifndef CHARGE_CONTROL_POLICY_H
#define CHARGE_CONTROL_POLICY_H

#include <stdbool.h>
#include <stdint.h>

#include "input_limits.h"
#include "dc_regulation_core.h"
#include "lithium_logic.h"

enum {
    LOW_CURRENT_CHARGE_FAULT_MA = 250u,
    HOLDING_CHARGE_MAX_MA = 500u,
    HOLDING_CHARGE_OVERCURRENT_MARGIN_MA = 150u
};

/* The charge controller applies each decision to the power stage. */
typedef enum {
    CHARGE_CONTROL_CONTINUE,
    CHARGE_CONTROL_DONE,
    CHARGE_CONTROL_FAULT
} ChargeControlDecision;

typedef enum {
    CHARGE_HOLDING_OFF,
    CHARGE_HOLDING_WAIT,
    CHARGE_HOLDING_TOP_UP
} ChargeHoldingPhase;

typedef enum {
    CHARGE_CONTROL_NO_FAULT = 0,
    CHARGE_CONTROL_BAD_CONFIG = 80,
    CHARGE_CONTROL_INPUT = 81,
    CHARGE_CONTROL_PACK = 82,
    CHARGE_CONTROL_CELL = 83,
    CHARGE_CONTROL_TAP = 84,
    CHARGE_CONTROL_OVERCURRENT = 85,
    CHARGE_CONTROL_WRONG_DIRECTION = 86,
    CHARGE_CONTROL_STALE = 87,
    CHARGE_CONTROL_NO_CURRENT = 88,
    CHARGE_CONTROL_SATURATED = 89,
    CHARGE_CONTROL_OVERVOLTAGE = 90,
    CHARGE_CONTROL_CAPACITY = 91,
    CHARGE_CONTROL_TIME = 92,
    CHARGE_CONTROL_SPREAD = 95,
    CHARGE_CONTROL_ALREADY_FULL = 96,
    CHARGE_CONTROL_CONNECTION_BREAK = 97
} ChargeControlFault;

typedef struct {
    uint16_t input_mv;
    uint16_t pack_mv;
    uint16_t cell_mv;
    uint16_t other_cell_mv;
    uint16_t cell_sum_mv;
    uint8_t cells;
    uint16_t current_ma;
    bool cell_valid;
    bool current_is_charge;
    bool current_is_discharge;
} ChargeControlFeedback;

typedef struct {
    uint32_t started_ms;
    uint32_t last_sample_ms;
    uint32_t moved_mah;
    uint32_t capacity_remainder_ma_ms;
    uint32_t time_limit_ms;
    uint32_t low_current_since_ms;
    uint16_t last_charge_ma;
    uint16_t capacity_limit_mah;
    uint16_t target_cell_mv;
    uint16_t target_current_ma;
    uint16_t storage_finish_ma;
    uint32_t available_power_mw;
    const InputVoltageGuard *input;
    uint16_t control;
    uint16_t cv_confirmations;
    uint16_t requested_ma;
    uint16_t missing_current_ms;
    uint16_t reverse_current_ms;
    LithiumChemistry chemistry;
    bool storage;
    bool current_seen;
    bool connection_drop;
    uint8_t cv_cell_checks, cv_pack_checks, rise_checks, spread_checks;
    bool cell_feedback;
    bool cv;
    bool balance_only;
    uint8_t balance_checks;
    bool low_current_timing;
    ChargeControlFault fault;
    bool holding_enabled;
    ChargeHoldingPhase holding_phase;
    uint8_t holding_checks;
    uint32_t completion_elapsed_ms;
    uint32_t completion_mah;
} ChargeControlPolicy;

bool charge_control_target_valid(LithiumChemistry chemistry, bool storage,
                                  uint16_t target_cell_mv, uint16_t target_current_ma);
uint32_t charge_control_power_current_ma(const ChargeControlPolicy *policy,
                                          uint16_t pack_mv);
void charge_control_update_power_budget(ChargeControlPolicy *policy, uint32_t power_mw,
                                        uint16_t pack_mv);
uint16_t charge_control_holding_limit_ma(const ChargeControlPolicy *policy);
bool charge_control_retarget(ChargeControlPolicy *policy, uint16_t current_ma);
uint16_t charge_control_cell_limit_mv(LithiumChemistry chemistry, uint16_t target_mv);
uint16_t charge_control_pack_floor_mv(LithiumChemistry chemistry, uint8_t cells,
                                       bool cell_feedback);
uint16_t charge_control_pack_limit_for_cells(
    LithiumChemistry chemistry, uint16_t target_cell_mv, bool cell_valid, uint8_t cells);
uint16_t charge_start_control(uint16_t pack_mv, uint16_t input_mv,
                                            bool low_current);
DcPwmMode charge_seed_for_voltage(uint16_t battery_mv,
    uint16_t input_mv, bool low_current, uint16_t *control);
ChargeControlFault charge_control_preflight(
    const ChargeControlFeedback *feedback, LithiumChemistry chemistry, bool storage,
    uint16_t target_cell_mv, uint16_t target_current_ma, const InputVoltageGuard *input);
void charge_control_policy_start(ChargeControlPolicy *policy,
    LithiumChemistry chemistry, bool storage,
    uint32_t now_ms, uint16_t target_cell_mv, uint16_t target_current_ma,
    uint32_t available_power_mw, bool cell_feedback, const InputVoltageGuard *input);
ChargeControlDecision charge_control_policy_step(
    ChargeControlPolicy *policy, const ChargeControlFeedback *feedback,
    uint32_t now_ms);
bool charge_control_policy_adjust(ChargeControlPolicy *policy, uint16_t charge_ma);

#endif
