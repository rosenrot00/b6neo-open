#include "error_messages.h"
#include "control_adc.h"
#include "charge_control.h"
#include "discharge_controller.h"

/* Fault IDs are part of the USB status format. ID 9 is reserved. */
const char *error_message(uint8_t code)
{
    switch (code) {
    case 0u: return "";
    case 1u: return "Input Voltage Low";
    case 2u: return "Input Voltage High";
    case 3u: return "Battery Disconnected";
    case 4u: return "Cell Voltage Error";
    case 5u: return "Invalid Battery Setup";
    case 6u: return "Capacity Limit Reached";
    case 7u: return "Time Limit Reached";
    case 8u: return "Charger Too Hot";
    case 10u: return "Current or Power Overload";
    case 11u: return "Reversed Polarity";
    case 12u: return "Fully Charged";
    case 13u: return "AC Power Off";
    case 14u: return "Output Voltage Low";
    case 15u: return "Output Voltage High";
    case 16u: return "Check Balance Lead";
    case 17u: return "DC Mode Error";
    case 18u: return "Cell Voltages Uneven";
    case 19u: return "AC-DC Too Low";
    case 20u: return "Invalid Input Power Setting";
    case 21u: return "No Current Detected";
    case 22u: return "Offline";
    case 23u: return "Below Input Cutoff";
    case 24u: return "Above Input Maximum";
    case 30u: return "Supply Voltage Changed";
    case CHARGER_FAULT_MEASUREMENT: return "Measurement Error";
    case CHARGER_FAULT_POWER_STAGE: return "Power Stage Error";
    case CHARGER_FAULT_IR: return "Resistance Test Failed";
    case CHARGER_FAULT_WRONG_CURRENT: return "Reverse Current";
    case CHARGER_FAULT_CONTROLLER_RESET: return "Controller Restarted";
    case CHARGER_FAULT_NOT_READY: return "Program Not Ready";
    case CHARGER_FAULT_UNSUPPORTED_SETTING: return "Trickle/Hold Not Supported";
    case CHARGER_FAULT_OUTPUT_LIVE: return "Disconnect DC Output";
    default: return "Unknown fault";
    }
}

ChargerFault error_input_fault(InputGuardFault fault)
{
    switch (fault) {
    case INPUT_GUARD_LOW: return CHARGER_FAULT_INPUT_LOW;
    case INPUT_GUARD_HIGH: return CHARGER_FAULT_INPUT_HIGH;
    case INPUT_GUARD_CHANGED: return CHARGER_FAULT_SUPPLY_VOLTAGE;
    case INPUT_GUARD_OK: return CHARGER_FAULT_NONE;
    }
    return CHARGER_FAULT_MEASUREMENT;
}

ChargerFault error_program_fault(uint8_t reason, uint8_t adc_detail, bool rejected)
{
    if (adc_detail == CONTROL_ADC_VALUE_INPUT)
        return CHARGER_FAULT_INPUT_LOW;
    if (adc_detail == CONTROL_ADC_VALUE_REVERSED_POLARITY)
        return CHARGER_FAULT_REVERSED_POLARITY;
    switch (reason) {
    case RUN_REASON_THERMAL: return CHARGER_FAULT_TEMPERATURE;
    case RUN_REASON_TARGET: return CHARGER_FAULT_OUT_LOW;
    case RUN_REASON_MODE:
    case CHARGE_CONTROL_BAD_CONFIG: return CHARGER_FAULT_BATTERY_TYPE;
    case RUN_REASON_CELL_MASK:
    case DISCHARGE_PREFLIGHT_CELL:
    case DISCHARGE_CONTROL_FAULT_CELL:
    case CHARGE_CONTROL_CELL: return CHARGER_FAULT_CELL;
    case RUN_REASON_BALANCE_CONNECTION: return CHARGER_FAULT_BALANCE;
    case DISCHARGE_PREFLIGHT_INPUT:
    case DISCHARGE_CONTROL_FAULT_INPUT:
    case CHARGE_CONTROL_INPUT: return CHARGER_FAULT_SUPPLY_VOLTAGE;
    case CHARGE_CONTROL_PACK:
    case DISCHARGE_PREFLIGHT_PACK:
        return rejected ? CHARGER_FAULT_OUT_LOW : CHARGER_FAULT_CONNECTION_BREAK;
    case DISCHARGE_CONTROL_FAULT_PACK: return CHARGER_FAULT_OUT_LOW;
    case DISCHARGE_CONTROL_FAULT_PACK_HIGH: return CHARGER_FAULT_OUT_OVERLOAD;
    case DISCHARGE_PREFLIGHT_TAP:
    case DISCHARGE_CONTROL_FAULT_TAP:
    case CHARGE_CONTROL_TAP: return CHARGER_FAULT_CELL;
    case DISCHARGE_PREFLIGHT_ZERO:
    case CHARGE_CONTROL_OVERCURRENT:
    case DISCHARGE_CONTROL_FAULT_OVERCURRENT:
    case DISCHARGE_CONTROL_FAULT_POWER: return CHARGER_FAULT_OVERLOAD;
    case CHARGE_CONTROL_OVERVOLTAGE: return CHARGER_FAULT_OUT_OVERLOAD;
    case CHARGE_CONTROL_ALREADY_FULL: return CHARGER_FAULT_FULL;
    case CHARGE_CONTROL_CONNECTION_BREAK:
    case DISCHARGE_CONTROL_FAULT_CONNECTION_BREAK: return CHARGER_FAULT_CONNECTION_BREAK;
    case CHARGE_CONTROL_WRONG_DIRECTION:
    case DISCHARGE_CONTROL_FAULT_WRONG_DIRECTION: return CHARGER_FAULT_WRONG_CURRENT;
    case CHARGE_CONTROL_NO_CURRENT:
    case DISCHARGE_CONTROL_FAULT_NO_CURRENT: return CHARGER_FAULT_NO_CURRENT;
    case RUN_REASON_CAPACITY_LIMIT: return CHARGER_FAULT_CAPACITY;
    case RUN_REASON_TIME_LIMIT: return CHARGER_FAULT_TIME;
    case RUN_REASON_STORAGE_SPREAD:
    case RUN_REASON_CHARGE_SPREAD: return CHARGER_FAULT_CELL_SPREAD;
    case RUN_REASON_SET_POWER: return CHARGER_FAULT_SET_POWER;
    case RUN_REASON_PD_CONTRACT: return CHARGER_FAULT_SUPPLY_VOLTAGE;
    case RUN_REASON_IR_CURRENT:
    case RUN_REASON_IR_READING:
    case RUN_REASON_IR_DWELL: return CHARGER_FAULT_IR;
    case RUN_REASON_IDLE:
    case RUN_REASON_SAFE_STATE:
    case RUN_REASON_PWM_PROFILE:
    case RUN_REASON_STAGE_QUALIFY:
    case RUN_REASON_STAGE_BEGIN:
    case RUN_REASON_STAGE_UPDATE:
    case RUN_REASON_OFF_FAULT:
    case RUN_REASON_BALANCER:
    case CHARGE_CONTROL_SATURATED:
    case DISCHARGE_CONTROL_FAULT_SATURATED: return CHARGER_FAULT_POWER_STAGE;
    case RUN_REASON_ADC_INIT:
    case RUN_REASON_TICK_LATE:
    case CHARGE_CONTROL_STALE:
    case DISCHARGE_CONTROL_FAULT_STALE_SAMPLE: return CHARGER_FAULT_MEASUREMENT;
    case RUN_REASON_CLOCK:
    case RUN_REASON_WATCHDOG:
    case RUN_REASON_NONE: return CHARGER_FAULT_NOT_READY;
    default:
        if (adc_detail == CONTROL_ADC_VALUE_SUM) return CHARGER_FAULT_CELL;
        if (adc_detail == CONTROL_ADC_VALUE_PACK)
            return rejected ? CHARGER_FAULT_OUT_LOW : CHARGER_FAULT_CONNECTION_BREAK;
        if (adc_detail == CONTROL_ADC_VALUE_TAP_MASK ||
            (adc_detail >= CONTROL_ADC_VALUE_CELL1 && adc_detail <= CONTROL_ADC_VALUE_CELL6))
            return CHARGER_FAULT_BALANCE;
        return reason >= 20u && reason <= 59u ? CHARGER_FAULT_MEASUREMENT : CHARGER_FAULT_NOT_READY;
    }
}
