#ifndef INPUT_LIMITS_H
#define INPUT_LIMITS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    INPUT_PD_I2C_ADDRESS_7BIT = 0x21,
    INPUT_PD_STATUS_REGISTER = 0x00,
    INPUT_PD_STATUS_BYTES = 33,
    INPUT_PD_MIN_INPUT_MV = 7500u,
    INPUT_GUARD_MIN_MV = 10000u,
    INPUT_GUARD_START_MAX_MV = 28000u,
    INPUT_GUARD_RUN_MAX_MV = 30000u
};

typedef enum {
    INPUT_GUARD_OK,
    INPUT_GUARD_LOW,
    INPUT_GUARD_HIGH,
    INPUT_GUARD_CHANGED
} InputGuardFault;

typedef struct {
    uint32_t checked_ms;
    uint16_t reference_mv, previous_mv, minimum_running_mv;
    InputGuardFault fault;
} InputVoltageGuard;

uint16_t input_guard_minimum(uint8_t input_source, uint16_t configured_min_mv,
                            uint16_t input_mv);
bool input_guard_start(InputVoltageGuard *input, uint16_t input_mv,
                      uint16_t minimum_mv, uint32_t now_ms);
bool input_guard_allowed(const InputVoltageGuard *input, uint16_t input_mv);
bool input_guard_sample(InputVoltageGuard *input, uint16_t input_mv, uint32_t now_ms);

typedef enum {
    INPUT_LIMITS_UNKNOWN = 0,
    INPUT_LIMITS_USB_PD,
    INPUT_LIMITS_DC_SETTING
} InputLimitsSource;

typedef struct {
    InputLimitsSource source;
    bool contract_valid;
    uint16_t max_voltage_mv;
    uint16_t max_current_ma;
    uint32_t negotiated_power_mw;
    uint32_t available_power_mw;
    /* DC setting is a configured ceiling; no DC input current sensor is
     * inferred from it. */
    uint16_t configured_max_power_w;
} InputLimits;

/* Pure decoder of an already-read 33-byte register-0 snapshot. No I2C
 * transaction, PD-chip write, GPIO or charger output is performed here. */
bool input_limits_pd_parse(const uint8_t *status, size_t length,
                           InputLimits *limits);

/* Compute the available DC power from an independent input-voltage reading.
 * A missing or zero reading is invalid. */
bool input_limits_dc_calculate(uint16_t configured_max_power_w,
                               bool input_voltage_valid,
                               uint16_t input_voltage_mv,
                               InputLimits *limits);

#endif
