#ifndef EMULATOR_IR_MATH_H
#define EMULATOR_IR_MATH_H

#include <stdbool.h>
#include <stdint.h>

/* Report a positive resistance of at least 1 mΩ for a valid pulse. */
bool calculate_pulse_resistance(uint32_t baseline_mv,
                           uint32_t loaded_total_mv,
                           uint32_t current_total_ma,
                           uint8_t loaded_samples, uint8_t measured_cells,
                           uint16_t *mohm);

#endif
