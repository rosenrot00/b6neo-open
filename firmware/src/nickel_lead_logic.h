#ifndef NICKEL_LEAD_LOGIC_H
#define NICKEL_LEAD_LOGIC_H

#include <stdbool.h>
#include <stdint.h>

/* Hardware-independent program model. Call tick_10ms at a fixed 10 ms
 * cadence. Its output is a requested setpoint, never permission to enable
 * GPIO/PWM. An independent power-stage supervisor is still required. */
typedef enum {
    NICKEL_LEAD_NIMH,
    NICKEL_LEAD_NICD,
    NICKEL_LEAD_PB
} NickelLeadChemistry;

typedef enum {
    NICKEL_LEAD_CHARGE,
    NICKEL_LEAD_REPEAK,
    NICKEL_LEAD_CYCLE_CHARGE_DISCHARGE,
    NICKEL_LEAD_CYCLE_DISCHARGE_CHARGE,
    NICKEL_LEAD_DISCHARGE,
    NICKEL_LEAD_PB_NORMAL,
    NICKEL_LEAD_PB_AGM,
    NICKEL_LEAD_PB_COLD
} NickelLeadMode;

/* The device compares absolute pack ΔV against the programmed threshold.
 * Models can also request a per-cell threshold. */
typedef enum {
    NICKEL_LEAD_DELTA_V_UNSPECIFIED,
    NICKEL_LEAD_DELTA_V_PACK_MV,
    NICKEL_LEAD_DELTA_V_PER_CELL_MV
} NickelLeadDeltaVUnit;

typedef enum {
    NICKEL_LEAD_IDLE,
    NICKEL_LEAD_CHARGE_STARTUP,
    NICKEL_LEAD_CHARGE_CC,
    NICKEL_LEAD_CHARGE_CV,
    NICKEL_LEAD_DISCHARGE_CC,
    NICKEL_LEAD_DISCHARGE_VERIFY,
    NICKEL_LEAD_REST,
    NICKEL_LEAD_DONE,
    NICKEL_LEAD_STOPPED,
    NICKEL_LEAD_FAULT,
    NICKEL_LEAD_TRICKLE
} NickelLeadPhase;

typedef enum {
    NICKEL_LEAD_OUTPUT_OFF,
    NICKEL_LEAD_OUTPUT_CHARGE,
    NICKEL_LEAD_OUTPUT_DISCHARGE
} NickelLeadDirection;

typedef enum {
    NICKEL_LEAD_NO_FAULT,
    NICKEL_LEAD_BAD_CONFIG,
    NICKEL_LEAD_BAD_MEASUREMENT,
    NICKEL_LEAD_EXTERNAL_FAULT,
    NICKEL_LEAD_INPUT_FAULT,
    NICKEL_LEAD_PACK_LOW,
    NICKEL_LEAD_PACK_HIGH,
    NICKEL_LEAD_OVERCURRENT,
    NICKEL_LEAD_TEMPERATURE_FAULT,
    NICKEL_LEAD_TIME_LIMIT,
    NICKEL_LEAD_CAPACITY_LIMIT
} NickelLeadFault;

enum {
    NICKEL_TRICKLE_CURRENT_MA = 200u,
    NICKEL_TRICKLE_OVERCURRENT_MA = 500u
};

typedef struct {
    NickelLeadChemistry chemistry;
    NickelLeadMode mode;
    uint8_t cells;                   /* NiXX 1..15; Pb 3 or 6. */
    uint16_t charge_current_ma;      /* 200..10000 mA, if charging. */
    uint16_t discharge_current_ma;   /* 100..2000 mA, if discharging. */
    uint16_t discharge_cell_mv;      /* NiXX 600..1000; Pb 1800..2000. */
    uint8_t delta_v_mv;              /* NiXX menu magnitude 3..12 mV. */
    NickelLeadDeltaVUnit delta_v_unit;
    uint16_t lead_target_cell_mv;    /* Required for Pb charge; 2300..2750. */
    bool lead_target_confirmed;      /* Caller mapped the selected Pb target. */
    uint8_t rest_minutes;            /* NiXX Re-Peak/Cycle: 10..120. */
    uint8_t cycles;                  /* NiXX Cycle: 1..5. */
    uint16_t input_min_mv;
    uint16_t input_max_mv;
    int16_t device_temp_cutoff_decic;
    uint32_t time_limit_s;           /* Zero disables this optional limit. */
    uint32_t capacity_limit_mah;     /* Zero disables this optional limit. */
    bool trickle_charge;
} NickelLeadConfig;

typedef struct {
    bool input_valid;
    bool pack_valid;
    bool current_valid;
    bool temperature_valid;
    bool available_current_valid;
    uint16_t input_mv;
    uint16_t pack_mv;
    uint16_t output_current_ma;      /* Magnitude, in active direction. */
    uint16_t available_charge_ma;    /* Independently verified input limit. */
    int16_t device_temp_decic;
    bool cells_valid;
    uint8_t measured_cells;
    uint16_t cell_mv[6];
    bool stop_requested;
    uint8_t external_fault_code;
} NickelLeadMeasurement;

typedef struct {
    NickelLeadPhase phase;
    NickelLeadDirection direction;
    NickelLeadFault fault;
    uint8_t scan_fault_code;         /* Only when the mapping is verified. */
    uint16_t current_setpoint_ma;
    uint8_t completed_cycles;
    uint32_t elapsed_s;
    uint32_t charged_mah;
    uint32_t discharged_mah;
} NickelLeadOutput;

typedef struct {
    NickelLeadConfig config;
    NickelLeadPhase phase;
    NickelLeadFault fault;
    uint8_t scan_fault_code;
    uint16_t current_setpoint_ma;
    uint16_t voltage_samples[20];
    uint32_t voltage_sum_mv;
    uint32_t peak_mean_mv;
    uint32_t charge_remainder_ma_ticks;
    uint32_t charged_mah;
    uint32_t discharged_mah;
    uint32_t discharge_remainder_ma_ticks;
    uint32_t elapsed_ticks;
    uint32_t trickle_started_ticks;
    uint32_t main_charge_mah;
    uint32_t phase_ticks;
    uint32_t rest_ticks;
    uint16_t sample_ticks;
    uint16_t overvoltage_ticks;
    uint16_t finish_ticks;
    uint8_t overcurrent_ticks;
    uint8_t sample_count;
    uint8_t completed_cycles;
    uint8_t charge_passes;
    bool second_leg;
    bool next_is_charge;
    bool live_discharge;
    bool delta_v_rebaseline;
} NickelLeadProgram;

bool nickel_lead_config_valid(const NickelLeadConfig *config);
NickelLeadOutput nickel_lead_start(NickelLeadProgram *program,
                                  const NickelLeadConfig *config);
NickelLeadOutput nickel_lead_tick_10ms(
    NickelLeadProgram *program, const NickelLeadMeasurement *measurement);
NickelLeadOutput nickel_lead_stop(NickelLeadProgram *program);
NickelLeadOutput nickel_lead_output(const NickelLeadProgram *program);
void nickel_lead_retarget_charge(NickelLeadProgram *program, uint16_t current_ma);

#endif
