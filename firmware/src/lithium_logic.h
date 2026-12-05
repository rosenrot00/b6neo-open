#ifndef LITHIUM_LOGIC_H
#define LITHIUM_LOGIC_H

#include <stdbool.h>
#include <stdint.h>

/* Pure, output-disconnected lithium program model. Every call represents a
 * new measurement at a 10 ms cadence. No function in this module accesses
 * PWM, GPIO, ADC, NVM or the updater. The caller must not treat the returned
 * current as permission to enable the power stage. */
typedef enum {
    LITHIUM_LIPO,
    LITHIUM_LIION,
    LITHIUM_LIFE,
    LITHIUM_LIHV,
    /* Chemistry IDs are shared by saved profiles and USB. Keep their numeric
     * values stable. */
    LITHIUM_NAION = 7
} LithiumChemistry;

enum { LITHIUM_LOW_CHARGE_MA = 100u, STANDARD_MIN_CHARGE_MA = 200u };

static inline uint16_t lithium_min_charge_current_ma(LithiumChemistry chemistry)
{
    return ((unsigned)chemistry <= LITHIUM_LIHV ||
            chemistry == LITHIUM_NAION) ? LITHIUM_LOW_CHARGE_MA :
                                               STANDARD_MIN_CHARGE_MA;
}

typedef enum {
    LITHIUM_BALANCE_CHARGE,
    LITHIUM_CHARGE,
    LITHIUM_STORAGE,
    LITHIUM_DISCHARGE
} LithiumMode;

typedef struct {
    uint16_t charge_min_mv, charge_max_mv;
    uint16_t storage_min_mv, storage_max_mv;
    uint16_t discharge_min_mv, discharge_max_mv;
    uint16_t guard_min_mv, guard_max_mv;
} LithiumVoltageLimits;

typedef enum {
    LITHIUM_IDLE,
    LITHIUM_SETTLE,
    LITHIUM_CHARGE_CC,
    LITHIUM_CHARGE_CV,
    LITHIUM_DISCHARGE_CC,
    LITHIUM_DISCHARGE_VERIFY,
    LITHIUM_DONE,
    LITHIUM_STOPPED,
    LITHIUM_FAULT
} LithiumPhase;

typedef enum {
    LITHIUM_NO_FAULT,
    LITHIUM_BAD_CONFIG,
    LITHIUM_UNSUPPORTED_TARGET,
    LITHIUM_STALE_MEASUREMENT,
    LITHIUM_INPUT_FAULT,
    LITHIUM_PACK_FAULT,
    LITHIUM_CELL_FAULT,
    LITHIUM_CELL_SPREAD_FAULT,
    LITHIUM_OVERVOLTAGE,
    LITHIUM_UNDERVOLTAGE,
    LITHIUM_TEMPERATURE_FAULT,
    LITHIUM_CURRENT_FAULT,
    LITHIUM_VOLTAGE_CONTROL_FAULT,
    LITHIUM_BALANCER_FAULT,
    LITHIUM_TIME_LIMIT,
    LITHIUM_CAPACITY_LIMIT
} LithiumFault;

typedef enum {
    LITHIUM_OUTPUT_OFF,
    LITHIUM_OUTPUT_CHARGE,
    LITHIUM_OUTPUT_DISCHARGE
} LithiumDirection;

typedef struct {
    LithiumChemistry chemistry;
    LithiumMode mode;
    uint8_t cells;                    /* 1..6 */
    uint16_t target_cell_mv;          /* Selected per-cell value for mode. */
    uint16_t charge_current_ma;       /* 100..10000 mA */
    uint16_t discharge_current_ma;    /* 100..2000 mA */
    uint32_t available_power_mw;      /* Independently verified input limit. */
    uint32_t discharge_power_limit_mw;/* Validated thermal/load limit. */
    uint16_t input_min_mv;
    uint16_t input_max_mv;
    int16_t device_temp_cutoff_decic; /* Internal sensor, not cell temp. */
    uint32_t time_limit_ms;
    uint32_t capacity_limit_mah;
} LithiumConfig;

typedef struct {
    bool input_valid;
    bool pack_valid;
    bool current_valid;
    bool temperature_valid;
    bool cells_valid;
    uint16_t input_mv;
    uint16_t pack_mv;
    uint16_t current_ma;             /* Magnitude in active direction. */
    int16_t device_temp_decic;
    uint8_t cell_count;
    uint16_t cell_mv[6];
    /* These must be established from an independent power-stage supervisor,
     * never inferred from this model's requested setpoint or an UI choice. */
    bool charge_voltage_limit_valid;
    uint16_t charge_voltage_limit_mv;
    bool charge_cv_active;
    bool balance_control_valid;
} LithiumMeasurement;

typedef struct {
    LithiumPhase phase;
    LithiumFault fault;
    LithiumDirection direction;
    uint16_t current_setpoint_ma;
    uint16_t voltage_setpoint_mv;   /* Zero whenever direction is OFF. */
    uint32_t capacity_mah;
} LithiumOutput;

typedef struct {
    LithiumConfig config;
    LithiumPhase phase;
    LithiumFault fault;
    LithiumDirection direction;
    uint16_t current_setpoint_ma;
    uint16_t voltage_setpoint_mv;
    uint32_t started_ms;
    uint32_t last_step_ms;
    uint32_t settle_started_ms;
    uint32_t capacity_mah;
    uint32_t capacity_ma_ms_remainder;
    uint16_t transition_count;
    uint16_t ramp_count;
    uint16_t overcurrent_count;
    bool started;
} LithiumProgram;

bool lithium_config_valid(const LithiumConfig *config);
const LithiumVoltageLimits *lithium_voltage_limits(LithiumChemistry chemistry);
bool lithium_target_valid(LithiumChemistry chemistry, LithiumMode mode,
                          uint16_t target_mv);
LithiumFault lithium_storage_direction(uint16_t minimum_mv, uint16_t maximum_mv,
    uint16_t target_mv, LithiumDirection *direction);
LithiumOutput lithium_start(LithiumProgram *program,
                            const LithiumConfig *config, uint32_t now_ms);
LithiumOutput lithium_step(LithiumProgram *program,
                           const LithiumMeasurement *measurement,
                           uint32_t now_ms);
LithiumOutput lithium_stop(LithiumProgram *program);
LithiumOutput lithium_output(const LithiumProgram *program);
/* Return zero if the fault has no equivalent USB status code. */
unsigned lithium_status_code(LithiumFault fault);
const char *lithium_fault_message(LithiumFault fault);

#endif
