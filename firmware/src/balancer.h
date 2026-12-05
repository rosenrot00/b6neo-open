#ifndef BALANCER_H
#define BALANCER_H

#include <stdbool.h>
#include <stdint.h>
#include "lithium_logic.h"

enum { BALANCER_MAX_CELLS = 6u };

/* The lithium charge scheduler uses a 100-step window. The caller controls
 * the timing and applies the output mask. */
uint8_t balancer_lithium_duty_mask(LithiumChemistry chemistry,
    const uint16_t cell_mv[6], uint8_t cells,
    uint16_t target_mv, bool storage, uint16_t charge_ma, int16_t temperature_decic,
    uint8_t phase);

typedef struct {
    uint32_t duty_updated_ms;
    int32_t current_correction_ma;
    int8_t off_step_trim;
    uint8_t off_steps;
    uint8_t selected_mask;
} DischargeBalancer;

typedef struct {
    uint16_t target_cell_mv;
    uint16_t requested_ma;
    uint16_t main_limit_ma;
    uint16_t main_measured_ma;
    int16_t temperature_decic;
    bool taper;
} DischargeBalanceTarget;

typedef struct {
    uint8_t mask;
    uint16_t estimated_ma;
} DischargeBalanceOutput;

DischargeBalanceOutput balancer_discharge_step(DischargeBalancer *state,
    const uint16_t cell_mv[BALANCER_MAX_CELLS], uint8_t cells,
    DischargeBalanceTarget target, uint32_t elapsed_ms);

#endif
