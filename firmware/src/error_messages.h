#ifndef ERROR_MESSAGES_H
#define ERROR_MESSAGES_H

#include <stdint.h>
#include <stdbool.h>

#include "input_limits.h"

typedef enum {
    CHARGER_FAULT_NONE = 0,
    CHARGER_FAULT_INPUT_LOW = 1,
    CHARGER_FAULT_INPUT_HIGH = 2,
    CHARGER_FAULT_CONNECTION_BREAK = 3,
    CHARGER_FAULT_CELL = 4,
    CHARGER_FAULT_BATTERY_TYPE = 5,
    CHARGER_FAULT_CAPACITY = 6,
    CHARGER_FAULT_TIME = 7,
    CHARGER_FAULT_TEMPERATURE = 8,
    CHARGER_FAULT_OVERLOAD = 10,
    CHARGER_FAULT_REVERSED_POLARITY = 11,
    CHARGER_FAULT_FULL = 12,
    CHARGER_FAULT_AC_OFF = 13,
    CHARGER_FAULT_OUT_LOW = 14,
    CHARGER_FAULT_OUT_OVERLOAD = 15,
    CHARGER_FAULT_BALANCE = 16,
    CHARGER_FAULT_DC_MODE = 17,
    CHARGER_FAULT_CELL_SPREAD = 18,
    CHARGER_FAULT_AC_LOW = 19,
    CHARGER_FAULT_SET_POWER = 20,
    CHARGER_FAULT_NO_CURRENT = 21,
    CHARGER_FAULT_OFFLINE = 22,
    CHARGER_FAULT_INPUT_MINIMUM = 23,
    CHARGER_FAULT_INPUT_MAXIMUM = 24,
    CHARGER_FAULT_SUPPLY_VOLTAGE = 30,
    CHARGER_FAULT_MEASUREMENT = 31,
    CHARGER_FAULT_POWER_STAGE = 32,
    CHARGER_FAULT_IR = 33,
    CHARGER_FAULT_WRONG_CURRENT = 34,
    CHARGER_FAULT_CONTROLLER_RESET = 35,
    CHARGER_FAULT_NOT_READY = 36,
    CHARGER_FAULT_UNSUPPORTED_SETTING = 37,
    CHARGER_FAULT_OUTPUT_LIVE = 38
} ChargerFault;

/* Return an empty string for fault code zero and a fallback message for an
 * unknown code. */
const char *error_message(uint8_t protocol_fault_code);
ChargerFault error_input_fault(InputGuardFault fault);
ChargerFault error_program_fault(uint8_t reason, uint8_t adc_detail, bool rejected);

#endif
