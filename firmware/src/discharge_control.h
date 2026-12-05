#ifndef DISCHARGE_CONTROL_POLICY_H
#define DISCHARGE_CONTROL_POLICY_H

#include <stdbool.h>
#include <stdint.h>

#include "input_limits.h"
#include "lithium_logic.h"

/* Discharge setpoints, voltage bounds and PWM limits. */
enum {
    DISCHARGE_CONTROL_LIION_MIN_MV = 2400u,
    DISCHARGE_CONTROL_LIION_MAX_MV = 4200u,
    DISCHARGE_CONTROL_TAP_MAX_DELTA_MV = 1000u,
    DISCHARGE_CONTROL_TARGET_MA = 100u,
    DISCHARGE_CONTROL_MAX_TARGET_MA = 2000u,
    DISCHARGE_CONTROL_OVERCURRENT_MARGIN_MA = 50u,
    DISCHARGE_CONTROL_SAMPLE_MAX_MS = 35u,
    DISCHARGE_CONTROL_INITIAL_CONTROL = 50u,
    DISCHARGE_CONTROL_MAX_CONTROL = 130u,
    DISCHARGE_CONTROL_MANUAL_MAX_CONTROL = 2030u
};

typedef enum {
    DISCHARGE_CONTROL_LIPO = LITHIUM_LIPO,
    DISCHARGE_CONTROL_LIION = LITHIUM_LIION,
    DISCHARGE_CONTROL_LIFE = LITHIUM_LIFE,
    DISCHARGE_CONTROL_LIHV = LITHIUM_LIHV,
    DISCHARGE_CONTROL_NIMH,
    DISCHARGE_CONTROL_NICD,
    DISCHARGE_CONTROL_PB,
    DISCHARGE_CONTROL_NAION = LITHIUM_NAION,
    DISCHARGE_CONTROL_CHEMISTRY_COUNT
} DischargeChemistry;

static inline bool discharge_uses_lithium_limits(DischargeChemistry chemistry)
{
    return (unsigned)chemistry <= DISCHARGE_CONTROL_LIHV ||
           chemistry == DISCHARGE_CONTROL_NAION;
}

typedef enum {
    DISCHARGE_PREFLIGHT_OK = 0,
    DISCHARGE_PREFLIGHT_INPUT = 9,
    DISCHARGE_PREFLIGHT_PACK = 10,
    DISCHARGE_PREFLIGHT_CELL = 11,
    DISCHARGE_PREFLIGHT_TAP = 12,
    DISCHARGE_PREFLIGHT_ZERO = 13
} DischargePreflightReason;

typedef enum {
    DISCHARGE_CONTROL_FAULT_NO_FAULT = 0,
    DISCHARGE_CONTROL_FAULT_BAD_STATE = 60,
    DISCHARGE_CONTROL_FAULT_STALE_SAMPLE = 61,
    DISCHARGE_CONTROL_FAULT_INPUT = 62,
    DISCHARGE_CONTROL_FAULT_PACK = 63,
    DISCHARGE_CONTROL_FAULT_CELL = 64,
    DISCHARGE_CONTROL_FAULT_TAP = 65,
    DISCHARGE_CONTROL_FAULT_OVERCURRENT = 66,
    DISCHARGE_CONTROL_FAULT_WRONG_DIRECTION = 67,
    DISCHARGE_CONTROL_FAULT_NO_CURRENT = 68,
    DISCHARGE_CONTROL_FAULT_SATURATED = 69,
    DISCHARGE_CONTROL_FAULT_TOO_LITTLE_GOOD_TIME = 70,
    DISCHARGE_CONTROL_FAULT_POWER = 74,
    DISCHARGE_CONTROL_FAULT_CAPACITY = 91,
    DISCHARGE_CONTROL_FAULT_TIME = 92,
    DISCHARGE_CONTROL_FAULT_STORAGE_SPREAD = 93,
    DISCHARGE_CONTROL_FAULT_CONNECTION_BREAK = 99,
    DISCHARGE_CONTROL_FAULT_PACK_HIGH = 100
} DischargeControlFault;

typedef enum {
    DISCHARGE_CONTROL_CONTINUE,
    DISCHARGE_CONTROL_DONE,
    DISCHARGE_CONTROL_FAULT
} DischargeControlDecision;

typedef struct {
    uint16_t input_mv;
    uint16_t pack_mv;
    uint16_t cell_mv;
    uint16_t other_cell_mv;
    uint16_t cell_sum_mv;
    uint8_t cells;
    uint16_t current_ma;
    uint32_t balance_area_ma_ms;
    bool cell_valid;
    bool current_is_discharge;
    bool current_is_charge;
} DischargeControlFeedback;

static inline uint16_t discharge_control_feedback_mv(
    const DischargeControlFeedback *feedback)
{
    return feedback->cell_valid ? feedback->cell_mv : feedback->pack_mv;
}

typedef struct {
    uint32_t started_ms;
    uint32_t last_sample_ms;
    uint32_t good_ms;
    uint32_t wrong_direction_ms;
    uint32_t capacity_remainder_ma_ms;
    uint32_t moved_mah;
    uint32_t time_limit_ms;
    uint16_t capacity_limit_mah;
    uint16_t finish_checks;
    uint16_t control;
    uint16_t target_ma;
    uint16_t live_target_ma;
    uint16_t requested_ma;
    uint16_t last_discharge_ma;
    uint8_t near_target_checks;
    uint16_t target_cell_mv;
    DischargeChemistry chemistry;
    bool cell_feedback;
    bool measuring_ir;
    bool storage;
    bool startup_request_pending;
    bool current_seen;
    bool finishing;
    DischargeControlFault fault;
} DischargeControlPolicy;

bool discharge_control_preflight(const DischargeControlFeedback *feedback);
DischargePreflightReason discharge_control_preflight_reason(
    const DischargeControlFeedback *feedback);
DischargePreflightReason discharge_control_preflight_reason_for(
    const DischargeControlFeedback *feedback,
    DischargeChemistry chemistry);
DischargePreflightReason discharge_control_rest_reason(
    const DischargeControlFeedback *feedback,
    DischargeChemistry chemistry);
DischargePreflightReason discharge_control_rest_reason_for(
    const DischargeControlFeedback *feedback,
    DischargeChemistry chemistry, bool pack_only);
bool discharge_control_target_cell_valid(
    DischargeChemistry chemistry, uint16_t target_cell_mv);
bool discharge_control_program_target_valid(DischargeChemistry chemistry,
    uint16_t target_cell_mv, bool storage);
bool discharge_control_voltage_bounds(
    DischargeChemistry chemistry, uint16_t *floor_mv,
    uint16_t *ceiling_mv);
bool discharge_control_target_valid(uint16_t target_ma);
uint32_t discharge_control_power_current_ma(uint16_t pack_mv);
uint16_t discharge_control_control_limit(uint16_t target_ma);
void discharge_control_policy_start(DischargeControlPolicy *policy,
                                     uint32_t started_ms, uint16_t target_ma,
                                     uint16_t target_cell_mv);
void discharge_control_policy_start_for(DischargeControlPolicy *policy,
    uint32_t started_ms, uint16_t target_ma,
    uint16_t target_cell_mv, DischargeChemistry chemistry,
    bool cell_feedback);
DischargeControlFault discharge_control_voltage_fault(
    const DischargeControlPolicy *policy, const DischargeControlFeedback *feedback);
DischargeControlDecision discharge_control_policy_step(
    DischargeControlPolicy *policy, const DischargeControlFeedback *feedback,
    uint32_t sampled_ms, uint16_t *next_control);

#endif
