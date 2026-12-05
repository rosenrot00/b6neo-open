#include "resistance_math.h"

#include <stddef.h>

bool calculate_pulse_resistance(uint32_t baseline_mv,
                           uint32_t loaded_total_mv,
                           uint32_t current_total_ma,
                           uint8_t loaded_samples, uint8_t measured_cells,
                           uint16_t *mohm)
{
    if (!mohm || !current_total_ma || !loaded_samples ||
        measured_cells < 1u || measured_cells > 6u ||
        baseline_mv > 5000u * measured_cells ||
        baseline_mv < 1000u * measured_cells ||
        loaded_total_mv > (uint32_t)loaded_samples * 5000u * measured_cells)
        return false;
    uint32_t open_total = baseline_mv * loaded_samples;
    uint32_t drop_total = open_total > loaded_total_mv ?
                          open_total - loaded_total_mv : 0u;
    if (drop_total > UINT32_MAX / 1000u) return false;
    uint32_t value = drop_total * 1000u / current_total_ma;
    if (value == 0u) value = 1u;
    if (value > 999u) return false;
    *mohm = (uint16_t)value;
    return true;
}
