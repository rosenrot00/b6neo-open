#ifndef DC_REGULATION_CORE_H
#define DC_REGULATION_CORE_H

#include <stdbool.h>
#include <stdint.h>

/* Numeric DC-supply regulation step. The caller owns sensor acquisition,
 * timer writes and output protection. */
typedef enum {
    DC_INNER_CURRENT = 0,
    DC_INNER_VOLTAGE = 1
} DcInnerLoop;

typedef enum {
    DC_PWM_FORWARD = 0,
    DC_PWM_REVERSE = 1,
    DC_PWM_ZERO_CHANNEL = 2
} DcPwmMode;

typedef struct {
    uint16_t period;
    uint16_t max_control;
} DcPwmProfile;

typedef struct {
    bool valid;
    bool hardware_enable;
    uint16_t compare_0;
    uint16_t compare_1;
} DcPwmPlan;

/* Supported converter PWM periods. */
bool dc_pwm_profile(unsigned index, DcPwmProfile *profile);

/* Select a startup voltage request. PWM mode and compare values are chosen
 * separately. */
bool dc_start_request_mv(bool pd_source_latched,
                         bool output_voltage_valid,
                         uint16_t measured_output_mv,
                         uint16_t target_voltage_mv,
                         uint16_t *request_mv);

/* Compute the TIMER0 channel compare values for a converter mode. */
DcPwmPlan dc_pwm_map(DcPwmProfile profile, DcPwmMode mode,
                     uint16_t control);

typedef struct {
    DcPwmProfile profile;
    DcPwmMode mode;
    DcInnerLoop loop;
    uint16_t control;
    uint8_t high_count;
    uint8_t zero_count;
    uint8_t loop_count;
    int32_t previous_error;
    int32_t older_error;
} DcInnerState;

typedef struct {
    uint16_t target_mv;
    uint16_t target_ma;
    uint16_t measured_mv;
    uint16_t measured_ma;
    uint32_t available_power_mw;
    /* Power reserved by the thermal limiter, in milliwatts. */
    uint32_t reserved_power_mw;
} DcInnerFeedback;

/* Update thermal power reserve from the board temperature in tenths of a
 * degree Celsius. Call once per second. */
typedef struct {
    uint32_t reserved_power_mw;
} DcReserveState;

bool dc_reserve_step(DcReserveState *state, bool temperature_valid,
                     uint16_t temperature_deci_c,
                     uint32_t available_power_mw);

typedef enum {
    DC_INNER_NO_FAULT = 0,
    DC_INNER_BAD_INPUT,
    DC_INNER_SOURCE_LIMIT,
    DC_INNER_BAD_STATE
} DcInnerFault;

typedef struct {
    bool valid;
    bool correction_valid;
    bool hardware_enable;
    DcInnerFault fault;
    DcInnerLoop loop;
    uint16_t control_target;
    uint16_t measured;
    DcPwmPlan pwm;
} DcInnerPlan;

/* Initialize the regulator from the validated converter mode and PWM seed. */
bool dc_inner_seed(DcInnerState *state, DcPwmProfile profile,
                   DcPwmMode mode, DcInnerLoop loop, uint16_t control);

/* Advance DC regulation by one measurement frame. */
DcInnerPlan dc_inner_step(DcInnerState *state,
                          const DcInnerFeedback *feedback);

#endif
