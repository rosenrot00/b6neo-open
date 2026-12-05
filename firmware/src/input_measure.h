#ifndef INPUT_MEASURE_H
#define INPUT_MEASURE_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    INPUT_SOURCE_UNKNOWN = 0,
    INPUT_SOURCE_DC,
    INPUT_SOURCE_USB_PD
} InputSource;

typedef struct {
    InputSource source;
    bool voltage_valid;
    uint16_t voltage_mv;
    /* These are supply capability values, never instantaneous input draw. */
    bool limit_valid;
    uint16_t limit_current_ma;
    uint16_t limit_power_w;
} InputSample;

/* Initializes PA5 as analog input and reads only the factory calibration
 * coefficient in flash. ADC0 itself remains owned by fan_sensor.c. */
bool input_init(void);

/* A cooperative, bounded ADC0 channel-5 measurement. The fan sensor's ADC0
 * channel-11 sequence and sample time are restored on every exit path. */
bool input_read(InputSample *sample);

/* Convert an input ADC reading with the stored float32 coefficient at
 * 0x0807F818. The conversion accounts for the 16× ADC scale. */
bool input_voltage_from_adc(uint16_t adc_raw, uint32_t factor_bits,
                            uint16_t *millivolts);

#endif
