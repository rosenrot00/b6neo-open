#ifndef BALANCER_H
#define BALANCER_H

#include <stdbool.h>
#include <stdint.h>
#include "lithium_logic.h"
#include "error_messages.h"

enum { BALANCER_MAX_CELLS = 6u };

/* Total estimated current through the enabled bleed resistors while on. */
uint16_t balancer_bleed_current_ma(const uint16_t cell_mv[BALANCER_MAX_CELLS],
                                   uint8_t mask);

/* Select only higher cells, using voltages measured with the bleeds off. */
ChargerFault balancer_only_mask(LithiumChemistry chemistry,
    const uint16_t cell_mv[BALANCER_MAX_CELLS],
    uint8_t cells, uint8_t valid_mask, uint8_t selected, uint8_t *mask);

typedef struct {
    uint8_t selected_mask, active_mask;
} ChargeBalanceOutput;

/* The selected cells remain visible during the off part of the duty window. */
ChargeBalanceOutput balancer_lithium_step(LithiumChemistry chemistry,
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
