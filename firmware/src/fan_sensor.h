#ifndef APP_FAN_SENSOR_H
#define APP_FAN_SENSOR_H

#include <stdbool.h>
#include <stdint.h>

/* Read the board thermistor at ADC0 channel 11 (PC1). The thermal controller
 * handles sensor failures. */
bool fan_sensor_init(void);
bool fan_sensor_read(uint16_t *adc_raw);

#endif
