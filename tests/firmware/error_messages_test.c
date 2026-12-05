#include "error_messages.h"
#include "charge_control.h"
#include "control_adc.h"

#include <assert.h>
#include <string.h>

int main(void)
{
    assert(strcmp(error_message(0u), "") == 0);
    assert(strcmp(error_message(4u), "Cell Voltage Error") == 0);
    assert(strcmp(error_message(16u), "Check Balance Lead") == 0);
    assert(strcmp(error_message(21u), "No Current Detected") == 0);
    assert(strcmp(error_message(CHARGER_FAULT_UNSUPPORTED_SETTING),
                  "Trickle/Hold Not Supported") == 0);
    assert(strcmp(error_message(9u), "Unknown fault") == 0);
    for (uint8_t code = 1u; code <= 24u; ++code) {
        if (code == 9u) continue;
        assert(strcmp(error_message(code), "Unknown fault") != 0);
    }
    assert(error_program_fault(CHARGE_CONTROL_CONNECTION_BREAK, 0u, false) ==
           CHARGER_FAULT_CONNECTION_BREAK);
    assert(error_program_fault(25u, CONTROL_ADC_VALUE_REVERSED_POLARITY, true) ==
           CHARGER_FAULT_REVERSED_POLARITY);
    assert(error_program_fault(55u, CONTROL_ADC_VALUE_INPUT, false) ==
           CHARGER_FAULT_INPUT_LOW);
    assert(error_program_fault(CHARGE_CONTROL_ALREADY_FULL, 0u, true) == CHARGER_FAULT_FULL);
    assert(error_input_fault(INPUT_GUARD_HIGH) == CHARGER_FAULT_INPUT_HIGH);
    return 0;
}
