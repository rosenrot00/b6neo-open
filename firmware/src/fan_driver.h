#ifndef APP_FAN_PROBE_H
#define APP_FAN_PROBE_H

#include "fan_thermal.h"

/* The fan is driven by a dedicated push-pull GPIO on PB7. */
void fan_init(void);
void fan_stop(void);
void fan_update(FanThermal *control, uint32_t now_ms,
                uint16_t input_mv, bool program_active);
/* Service the fan and the existing 500-ms temperature check in a program. */
bool fan_check_active(FanThermal *control, uint32_t now_ms, uint16_t input_mv);

#endif
