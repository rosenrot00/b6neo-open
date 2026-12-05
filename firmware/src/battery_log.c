#include "battery_log.h"

enum {
    /* Large gaps are not valid measurement intervals. */
    MAX_FRAME_GAP_MS = 35,
    MW_MS_PER_MWH = 3600000
};

static uint16_t capacity16(uint32_t mah)
{
    return mah <= UINT16_MAX ? (uint16_t)mah : UINT16_MAX;
}

void battery_log_begin(BatteryLog *log, const BatteryLogConfig *config,
                       uint32_t now_ms)
{
    const uint32_t id = log->id + 1u;
    *log = (BatteryLog){
        .id = id ? id : 1u, .started_ms = now_ms,
        .config = *config, .state = BATTERY_LOG_STARTING
    };
}

static void save_point(BatteryLog *log)
{
    log->points[log->total_points % BATTERY_LOG_POINTS] = log->latest;
    ++log->total_points;
}

static uint32_t power_mw(const BatteryLogPoint *point)
{
    const int32_t current = point->output_ma;
    const uint32_t magnitude = (uint32_t)(current < 0 ? -current : current);
    return ((uint32_t)point->pack_mv * magnitude + 500u) / 1000u;
}

static void sum_energy(uint32_t *mwh, uint32_t *remainder, uint32_t mw_ms)
{
    const uint32_t sum = *remainder + mw_ms;
    *mwh += sum / MW_MS_PER_MWH;
    *remainder = sum % MW_MS_PER_MWH;
}

void battery_log_record(BatteryLog *log, const BatteryLogPoint *point,
                        uint32_t sampled_ms, uint8_t source,
                        uint32_t charged_mah, uint32_t discharged_mah)
{
    if (log->state != BATTERY_LOG_STARTING && log->state != BATTERY_LOG_ACTIVE)
        return;
    const uint32_t elapsed = sampled_ms - log->started_ms;
    const uint32_t interval = elapsed - log->latest.elapsed_ms;
    const bool active = log->state == BATTERY_LOG_ACTIVE;
    if (active && interval > 0u && interval <= MAX_FRAME_GAP_MS &&
        log->latest.phase == point->phase) {
        const int16_t previous = log->latest.output_ma;
        const int16_t current = point->output_ma;
        const bool charging = point->phase == BATTERY_LOG_PHASE_CHARGE &&
                              previous >= 0 && current >= 0;
        const bool discharging = point->phase == BATTERY_LOG_PHASE_DISCHARGE &&
                                 previous <= 0 && current <= 0;
        if (charging || discharging) {
            const uint32_t area = (power_mw(&log->latest) + power_mw(point)) *
                                  interval / 2u;
            sum_energy(charging ? &log->charged_mwh : &log->discharged_mwh,
                       charging ? &log->charge_mw_ms : &log->discharge_mw_ms,
                       area);
        }
    }

    log->state = BATTERY_LOG_ACTIVE;
    log->source = source;
    log->elapsed_ms = elapsed;
    log->charged_mah = charged_mah;
    log->discharged_mah = discharged_mah;
    log->latest = *point;
    log->latest.elapsed_ms = elapsed;
    log->latest.charged_mah = capacity16(charged_mah);
    log->latest.discharged_mah = capacity16(discharged_mah);
    if (!log->total_points || elapsed -
        log->points[(log->total_points - 1u) % BATTERY_LOG_POINTS].elapsed_ms >=
        BATTERY_LOG_INTERVAL_MS) save_point(log);
}

void battery_log_finish(BatteryLog *log, BatteryLogState state, uint8_t fault,
                        uint32_t now_ms, uint32_t charged_mah,
                        uint32_t discharged_mah)
{
    if (log->state != BATTERY_LOG_STARTING && log->state != BATTERY_LOG_ACTIVE)
        return;
    if (log->total_points &&
        log->points[(log->total_points - 1u) % BATTERY_LOG_POINTS].elapsed_ms !=
            log->latest.elapsed_ms) save_point(log);
    log->state = (uint8_t)state;
    log->fault = fault;
    log->elapsed_ms = now_ms - log->started_ms;
    log->charged_mah = charged_mah;
    log->discharged_mah = discharged_mah;
}

uint32_t battery_log_first_point(const BatteryLog *log)
{
    return log->total_points > BATTERY_LOG_POINTS ?
           log->total_points - BATTERY_LOG_POINTS : 0u;
}

const BatteryLogPoint *battery_log_point(const BatteryLog *log, uint32_t index)
{
    if (index < battery_log_first_point(log) || index >= log->total_points)
        return 0;
    return &log->points[index % BATTERY_LOG_POINTS];
}
