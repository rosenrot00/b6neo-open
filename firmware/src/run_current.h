#ifndef RUN_CURRENT_H
#define RUN_CURRENT_H

#include <stdint.h>

typedef enum {
    RUN_LIMIT_NONE, RUN_LIMIT_SETPOINT, RUN_LIMIT_RAMP, RUN_LIMIT_PD,
    RUN_LIMIT_DC, RUN_LIMIT_DISCHARGE_POWER, RUN_LIMIT_CELL_VOLTAGE,
    RUN_LIMIT_PACK_VOLTAGE, RUN_LIMIT_BALANCING, RUN_LIMIT_REST,
    RUN_LIMIT_WARMUP, RUN_LIMIT_PWM, RUN_LIMIT_TRICKLE, RUN_LIMIT_HOLDING
} RunCurrentLimit;

typedef struct {
    uint16_t target_ma;
    uint16_t min_ma;
    uint16_t max_ma;
    RunCurrentLimit limit;
} RunCurrent;

/* Bring the requested discharge current down a little ahead of measured
 * current, within the existing 50 mA overcurrent margin. */
static inline uint16_t run_discharge_current_step(uint16_t present,
    uint16_t target, uint16_t measured)
{
    if (present < target)
        return (uint32_t)present + 100u < target ? present + 100u : target;
    if (present > target) {
        const uint16_t tracking = measured > 25u ? measured - 25u : 0u;
        if (tracking < present) return tracking > target ? tracking : target;
    }
    return present;
}

#endif
