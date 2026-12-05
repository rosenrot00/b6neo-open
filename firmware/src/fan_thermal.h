#ifndef APP_FAN_THERMAL_H
#define APP_FAN_THERMAL_H

#include <stdbool.h>
#include <stdint.h>

/* Temperature is in tenths of a degree Celsius. */
typedef struct {
    uint32_t boot_ms;
    uint32_t last_sample_ms;
    uint32_t last_fan_update_ms;
    int16_t temperature_decic;
    bool sample_valid;
    bool fan_on;
    bool hot_or_fault;
} FanThermal;

bool fan_temperature(uint16_t adc_raw, int16_t *temperature_decic);
void fan_thermal_init(FanThermal *control, uint32_t now_ms);
void fan_thermal_sample(FanThermal *control, uint32_t now_ms,
                        bool sample_ok, uint16_t adc_raw);
/* Returns true when the PB7 output needs to change. Zero VIN means unknown. */
bool fan_thermal_tick(FanThermal *control, uint32_t now_ms,
                      uint16_t input_mv, bool program_active);
bool fan_thermal_charge_allowed(const FanThermal *control,
                                   uint32_t now_ms);

#endif
