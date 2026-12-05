#ifndef BATTERY_LOG_H
#define BATTERY_LOG_H

#include "battery_measure.h"

enum { BATTERY_LOG_POINTS = 4, BATTERY_LOG_INTERVAL_MS = 1000 };

typedef enum {
    BATTERY_LOG_EMPTY, BATTERY_LOG_STARTING, BATTERY_LOG_ACTIVE,
    BATTERY_LOG_DONE, BATTERY_LOG_STOPPED, BATTERY_LOG_FAULT, BATTERY_LOG_REJECTED
} BatteryLogState;

enum {
    BATTERY_LOG_PHASE_REST, BATTERY_LOG_PHASE_CHARGE, BATTERY_LOG_PHASE_DISCHARGE
};

typedef struct {
    int16_t target_mv;
    uint16_t discharge_target_mv, charge_ma, discharge_ma;
    uint8_t chemistry, mode, cells;
} BatteryLogConfig;

typedef struct {
    uint32_t elapsed_ms;
    uint16_t input_mv, pack_mv, target_ma;
    int16_t output_ma, device_temp_decic;
    uint16_t cell_mv[6], charged_mah, discharged_mah;
    uint8_t cell_mask, phase, limit;
    bool temp_valid;
} BatteryLogPoint;

typedef struct {
    uint16_t pack_mohm, reference_mv, cell_mohm[6];
    uint8_t cell_mask;
    bool valid;
} BatteryLogIr;

typedef struct {
    BatteryLogPoint points[BATTERY_LOG_POINTS], latest;
    BatterySample before;
    BatteryLogConfig config;
    BatteryLogIr ir;
    uint32_t id, started_ms, elapsed_ms, total_points;
    uint32_t charged_mah, discharged_mah, charged_mwh, discharged_mwh;
    uint32_t charge_mw_ms, discharge_mw_ms;
    uint8_t state, fault, source;
} BatteryLog;

void battery_log_begin(BatteryLog *log, const BatteryLogConfig *config,
                       uint32_t now_ms);
void battery_log_record(BatteryLog *log, const BatteryLogPoint *point,
                        uint32_t sampled_ms, uint8_t source,
                        uint32_t charged_mah, uint32_t discharged_mah);
void battery_log_finish(BatteryLog *log, BatteryLogState state, uint8_t fault,
                        uint32_t now_ms, uint32_t charged_mah,
                        uint32_t discharged_mah);
uint32_t battery_log_first_point(const BatteryLog *log);
const BatteryLogPoint *battery_log_point(const BatteryLog *log, uint32_t index);

#endif
