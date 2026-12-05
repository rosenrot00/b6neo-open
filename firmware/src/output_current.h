#ifndef OUTPUT_CURRENT_H
#define OUTPUT_CURRENT_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    OUTPUT_CURRENT_ZERO,
    OUTPUT_CURRENT_CHARGE,
    OUTPUT_CURRENT_DISCHARGE
} OutputCurrentDirection;

typedef struct {
    bool raw_valid;
    bool current_valid;
    uint16_t adc_raw;
    OutputCurrentDirection direction;
    uint16_t current_ma;
} OutputCurrentSample;

/* Reads individual factory shunt calibration values from NVM and configures
 * PA4 as ADC input. Does not initialize or reset ADC0, which is owned by the
 * fan sensor. Invalid calibration causes init to fail closed. */
bool output_current_init(void);

/* Read the shunt without taking ownership of ADC0. Restore the fan channel
 * and sample time on every return. Without a measured pack voltage the raw
 * reading is available but compensated current is invalid. */
bool output_current_read(bool pack_valid, uint16_t pack_mv,
                         OutputCurrentSample *sample);

/* Pure conversion from ADC result and IEEE-754 factory bits. A false return
 * leaves `current_valid` false and never substitutes a nominal coefficient. */
bool output_current_from_adc(uint16_t adc_raw, uint32_t zero_bits,
                             uint32_t gain_bits, bool pack_valid,
                             uint16_t pack_mv, OutputCurrentSample *sample);

#endif
