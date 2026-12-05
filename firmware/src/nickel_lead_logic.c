#include "nickel_lead_logic.h"
#include "run_current.h"

#include <limits.h>
#include <stddef.h>

enum { TICKS_PER_SECOND = 100u, NICKEL_WARMUP_TICKS = 6000u };

static bool charging_mode(const NickelLeadConfig *c)
{
    return c->mode == NICKEL_LEAD_CHARGE ||
           c->mode == NICKEL_LEAD_REPEAK ||
           c->mode == NICKEL_LEAD_CYCLE_CHARGE_DISCHARGE ||
           c->mode == NICKEL_LEAD_CYCLE_DISCHARGE_CHARGE ||
           c->mode == NICKEL_LEAD_PB_NORMAL ||
           c->mode == NICKEL_LEAD_PB_AGM ||
           c->mode == NICKEL_LEAD_PB_COLD;
}

static bool discharging_mode(const NickelLeadConfig *c)
{
    return c->mode == NICKEL_LEAD_DISCHARGE ||
           c->mode == NICKEL_LEAD_CYCLE_CHARGE_DISCHARGE ||
           c->mode == NICKEL_LEAD_CYCLE_DISCHARGE_CHARGE;
}

static bool cycle_mode(const NickelLeadConfig *c)
{
    return c->mode == NICKEL_LEAD_CYCLE_CHARGE_DISCHARGE ||
           c->mode == NICKEL_LEAD_CYCLE_DISCHARGE_CHARGE;
}

static bool charging_phase(NickelLeadPhase phase)
{
    return phase == NICKEL_LEAD_CHARGE_STARTUP ||
           phase == NICKEL_LEAD_CHARGE_CC ||
           phase == NICKEL_LEAD_CHARGE_CV ||
           phase == NICKEL_LEAD_TRICKLE;
}

bool nickel_lead_config_valid(const NickelLeadConfig *c)
{
    if (!c || c->chemistry > NICKEL_LEAD_PB || c->mode > NICKEL_LEAD_PB_COLD)
        return false;
    if (c->input_min_mv < 5000u || c->input_max_mv > 30000u ||
        c->input_min_mv >= c->input_max_mv ||
        c->device_temp_cutoff_decic < 300 ||
        c->device_temp_cutoff_decic > 900 ||
        c->time_limit_s > 43200u) return false;
    if (charging_mode(c) &&
        (c->charge_current_ma < 200u || c->charge_current_ma > 10000u))
        return false;
    if (discharging_mode(c) &&
        (c->discharge_current_ma < 100u || c->discharge_current_ma > 2000u))
        return false;
    if (c->chemistry == NICKEL_LEAD_PB) {
        if (c->cells != 3u && c->cells != 6u) return false;
        if (c->mode != NICKEL_LEAD_DISCHARGE &&
            c->mode != NICKEL_LEAD_PB_NORMAL &&
            c->mode != NICKEL_LEAD_PB_AGM &&
            c->mode != NICKEL_LEAD_PB_COLD) return false;
        if (c->mode != NICKEL_LEAD_DISCHARGE &&
            (!c->lead_target_confirmed || c->lead_target_cell_mv < 2300u ||
             c->lead_target_cell_mv > 2750u)) return false;
        if (c->mode == NICKEL_LEAD_DISCHARGE &&
            (c->discharge_cell_mv < 1800u || c->discharge_cell_mv > 2000u))
            return false;
    } else {
        if (c->cells == 0u || c->cells > 15u ||
            c->mode > NICKEL_LEAD_DISCHARGE) return false;
        if (charging_mode(c) &&
            (c->delta_v_mv < 3u || c->delta_v_mv > 12u ||
             c->delta_v_unit == NICKEL_LEAD_DELTA_V_UNSPECIFIED ||
             c->delta_v_unit > NICKEL_LEAD_DELTA_V_PER_CELL_MV))
            return false;
        if (discharging_mode(c) &&
            (c->discharge_cell_mv < 600u || c->discharge_cell_mv > 1000u))
            return false;
        if ((c->mode == NICKEL_LEAD_REPEAK || cycle_mode(c)) &&
            (c->rest_minutes < 10u || c->rest_minutes > 120u)) return false;
        if (cycle_mode(c) && (c->cycles == 0u || c->cycles > 5u))
            return false;
    }
    return true;
}

static NickelLeadOutput output(const NickelLeadProgram *p)
{
    NickelLeadOutput o;
    o.direction = NICKEL_LEAD_OUTPUT_OFF;
    if (!p) {
        o.phase = NICKEL_LEAD_FAULT;
        o.fault = NICKEL_LEAD_BAD_CONFIG;
        o.scan_fault_code = 0u;
        o.current_setpoint_ma = 0u;
        o.completed_cycles = 0u;
        o.elapsed_s = 0u;
        o.charged_mah = 0u;
        o.discharged_mah = 0u;
        return o;
    }
    o.phase = p->phase;
    o.fault = p->fault;
    o.scan_fault_code = p->scan_fault_code;
    o.completed_cycles = p->completed_cycles;
    o.elapsed_s = (p->trickle_started_ticks ? p->trickle_started_ticks :
                   p->elapsed_ticks) / TICKS_PER_SECOND;
    o.charged_mah = p->trickle_started_ticks ? p->main_charge_mah : p->charged_mah;
    o.discharged_mah = p->discharged_mah;
    o.current_setpoint_ma = p->current_setpoint_ma;
    if (!o.current_setpoint_ma) return o;
    if (charging_phase(p->phase))
        o.direction = NICKEL_LEAD_OUTPUT_CHARGE;
    else if (p->phase == NICKEL_LEAD_DISCHARGE_CC)
        o.direction = NICKEL_LEAD_OUTPUT_DISCHARGE;
    else o.current_setpoint_ma = 0u;
    return o;
}

NickelLeadOutput nickel_lead_output(const NickelLeadProgram *p)
{ return output(p); }

static NickelLeadOutput fault(NickelLeadProgram *p, NickelLeadFault kind,
                              uint8_t protocol_fault_code)
{
    p->fault = kind;
    p->scan_fault_code = protocol_fault_code;
    p->phase = NICKEL_LEAD_FAULT;
    p->current_setpoint_ma = 0u;
    return output(p);
}

static void reset_delta_v(NickelLeadProgram *p)
{
    p->sample_ticks = 0u;
    p->sample_count = 0u;
    p->voltage_sum_mv = 0u;
    p->peak_mean_mv = 0u;
}

void nickel_lead_retarget_charge(NickelLeadProgram *p, uint16_t current_ma)
{
    p->config.charge_current_ma = current_ma;
    if (p->config.chemistry != NICKEL_LEAD_PB) {
        /* A change in load voltage can look like a charge peak. Start
         * collecting a new baseline after the setpoint finishes ramping. */
        reset_delta_v(p);
        p->delta_v_rebaseline = true;
    } else p->finish_ticks = 0u;
}

static void begin_charge(NickelLeadProgram *p)
{
    p->phase = p->config.chemistry == NICKEL_LEAD_PB ?
               NICKEL_LEAD_CHARGE_CC : NICKEL_LEAD_CHARGE_STARTUP;
    p->current_setpoint_ma = 0u;
    p->phase_ticks = 0u;
    reset_delta_v(p);
    p->delta_v_rebaseline = false;
    p->finish_ticks = 0u;
    p->overcurrent_ticks = 0u;
}

static void begin_discharge(NickelLeadProgram *p)
{
    p->phase = NICKEL_LEAD_DISCHARGE_CC;
    p->current_setpoint_ma = 0u;
    p->phase_ticks = 0u;
    p->finish_ticks = 0u;
    p->overcurrent_ticks = 0u;
}

NickelLeadOutput nickel_lead_start(NickelLeadProgram *p,
                                  const NickelLeadConfig *c)
{
    if (!p) return output(NULL);
    /* Keep the freestanding object independent of libc's memset. */
    volatile uint8_t *bytes = (volatile uint8_t *)p;
    for (size_t i = 0u; i < sizeof(*p); ++i) bytes[i] = 0u;
    if (!nickel_lead_config_valid(c))
        return fault(p, NICKEL_LEAD_BAD_CONFIG, 0u);
    p->config = *c;
    if (c->mode == NICKEL_LEAD_DISCHARGE ||
        c->mode == NICKEL_LEAD_CYCLE_DISCHARGE_CHARGE)
        begin_discharge(p);
    else begin_charge(p);
    return output(p);
}

NickelLeadOutput nickel_lead_stop(NickelLeadProgram *p)
{
    if (!p) return output(NULL);
    p->phase = NICKEL_LEAD_STOPPED;
    p->current_setpoint_ma = 0u;
    return output(p);
}

static void complete_leg(NickelLeadProgram *p)
{
    p->current_setpoint_ma = 0u;
    p->finish_ticks = 0u;
    if (p->config.mode == NICKEL_LEAD_REPEAK && !p->charge_passes) {
        p->charge_passes = 1u;
        p->next_is_charge = true;
    } else if (cycle_mode(&p->config)) {
        if (!p->second_leg) {
            p->second_leg = true;
            p->next_is_charge = p->phase == NICKEL_LEAD_DISCHARGE_VERIFY;
        } else {
            ++p->completed_cycles;
            if (p->completed_cycles >= p->config.cycles) {
                p->phase = NICKEL_LEAD_DONE;
                return;
            }
            p->second_leg = false;
            p->next_is_charge =
                p->config.mode == NICKEL_LEAD_CYCLE_CHARGE_DISCHARGE;
        }
    } else if (p->config.trickle_charge &&
               p->config.chemistry != NICKEL_LEAD_PB &&
               (p->config.mode == NICKEL_LEAD_CHARGE ||
                p->config.mode == NICKEL_LEAD_REPEAK)) {
        p->phase = NICKEL_LEAD_TRICKLE;
        p->trickle_started_ticks = p->elapsed_ticks;
        p->main_charge_mah = p->charged_mah;
        return;
    } else {
        p->phase = NICKEL_LEAD_DONE;
        return;
    }
    p->phase = NICKEL_LEAD_REST;
    p->rest_ticks = 0u;
}

static uint16_t ramp(uint16_t present, uint16_t target)
{
    if (present < target) {
        uint16_t step = (uint16_t)(target - present);
        if (step > 5u) step = 5u;
        return (uint16_t)(present + step);
    }
    if (present > target) {
        uint16_t step = (uint16_t)(present - target);
        if (step > 10u) step = 10u;
        return (uint16_t)(present - step);
    }
    return present;
}

static uint16_t charge_limit(const NickelLeadProgram *p,
                             const NickelLeadMeasurement *m)
{
    return p->config.charge_current_ma < m->available_charge_ma ?
           p->config.charge_current_ma : m->available_charge_ma;
}

static bool cutoff_reached(const NickelLeadProgram *p,
                           const NickelLeadMeasurement *m)
{
    uint32_t pack_cutoff = (uint32_t)p->config.discharge_cell_mv *
                           p->config.cells;
    if ((uint32_t)m->pack_mv <= pack_cutoff) return true;
    if (m->cells_valid && m->measured_cells == p->config.cells &&
        m->measured_cells <= 6u) {
        for (unsigned i = 0u; i < m->measured_cells; ++i)
            if (m->cell_mv[i] <= p->config.discharge_cell_mv) return true;
    }
    return false;
}

NickelLeadOutput nickel_lead_tick_10ms(
    NickelLeadProgram *p, const NickelLeadMeasurement *m)
{
    if (!p) return output(NULL);
    if (p->phase == NICKEL_LEAD_IDLE || p->phase == NICKEL_LEAD_DONE ||
        p->phase == NICKEL_LEAD_STOPPED || p->phase == NICKEL_LEAD_FAULT)
        return output(p);
    if (!m) return fault(p, NICKEL_LEAD_BAD_MEASUREMENT, 0u);
    if (m->stop_requested) return nickel_lead_stop(p);
    if (m->external_fault_code)
        return fault(p, NICKEL_LEAD_EXTERNAL_FAULT,
                     m->external_fault_code);
    if (!m->input_valid || !m->pack_valid || !m->current_valid ||
        !m->temperature_valid ||
        (charging_phase(p->phase) && !m->available_current_valid) ||
        m->pack_mv == 0u || m->input_mv == 0u)
        return fault(p, NICKEL_LEAD_BAD_MEASUREMENT, 0u);
    if (m->cells_valid &&
        (m->measured_cells == 0u || m->measured_cells > 6u ||
         m->measured_cells != p->config.cells))
        return fault(p, NICKEL_LEAD_BAD_MEASUREMENT, 0u);
    if (m->input_mv < p->config.input_min_mv ||
        m->input_mv > p->config.input_max_mv)
        return fault(p, NICKEL_LEAD_INPUT_FAULT, 0u);
    if (m->device_temp_decic >= p->config.device_temp_cutoff_decic)
        return fault(p, NICKEL_LEAD_TEMPERATURE_FAULT, 0u);
    if (m->output_current_ma > 13000u)
        return fault(p, NICKEL_LEAD_OVERCURRENT, 10u);
    /* Require three consecutive 10 ms readings more than 0.5 A above the
     * last setpoint before reporting overcurrent. */
    if (p->current_setpoint_ma != 0u &&
        m->output_current_ma > (uint32_t)p->current_setpoint_ma + 500u) {
        if (++p->overcurrent_ticks >= 3u)
            return fault(p, NICKEL_LEAD_OVERCURRENT, 10u);
    } else p->overcurrent_ticks = 0u;
    if (m->pack_mv > 28500u)
        return fault(p, NICKEL_LEAD_PACK_HIGH, 5u);
    if (p->config.chemistry == NICKEL_LEAD_PB) {
        if (m->pack_mv < 1500u * (uint32_t)p->config.cells)
            return fault(p, NICKEL_LEAD_PACK_LOW, 3u);
        if (charging_phase(p->phase)) {
            if (m->pack_mv > (uint32_t)p->config.lead_target_cell_mv *
                             p->config.cells + 700u)
                return fault(p, NICKEL_LEAD_PACK_HIGH, 5u);
            uint32_t high = (uint32_t)(p->config.lead_target_cell_mv + 300u)
                            * p->config.cells;
            if (m->pack_mv > high) {
                if (p->overvoltage_ticks < UINT16_MAX)
                    ++p->overvoltage_ticks;
                if (p->overvoltage_ticks > 100u)
                    return fault(p, NICKEL_LEAD_PACK_HIGH, 15u);
            } else p->overvoltage_ticks = 0u;
        }
    } else {
        if (m->pack_mv < 300u)
            return fault(p, NICKEL_LEAD_PACK_LOW, 3u);
        if (m->pack_mv > 2000u * (uint32_t)p->config.cells) {
            if (p->overvoltage_ticks < UINT16_MAX)
                ++p->overvoltage_ticks;
            if (p->overvoltage_ticks > 100u)
                return fault(p, NICKEL_LEAD_PACK_HIGH, 5u);
        } else p->overvoltage_ticks = 0u;
    }
    if (p->elapsed_ticks < UINT32_MAX) ++p->elapsed_ticks;
    if (p->config.time_limit_s &&
        (p->elapsed_ticks / TICKS_PER_SECOND) >= p->config.time_limit_s)
        return fault(p, NICKEL_LEAD_TIME_LIMIT, 7u);
    if (charging_phase(p->phase)) {
        p->charge_remainder_ma_ticks += m->output_current_ma;
        if (p->charge_remainder_ma_ticks >= 360000u) {
            p->charge_remainder_ma_ticks -= 360000u;
            if (p->charged_mah < UINT32_MAX) ++p->charged_mah;
        }
        if (p->config.capacity_limit_mah &&
            p->charged_mah >= p->config.capacity_limit_mah)
            return fault(p, NICKEL_LEAD_CAPACITY_LIMIT, 6u);
    } else if (p->phase == NICKEL_LEAD_DISCHARGE_CC) {
        p->discharge_remainder_ma_ticks += m->output_current_ma;
        if (p->discharge_remainder_ma_ticks >= 360000u) {
            p->discharge_remainder_ma_ticks -= 360000u;
            if (p->discharged_mah < UINT32_MAX) ++p->discharged_mah;
        }
        if (p->config.capacity_limit_mah &&
            p->discharged_mah >= p->config.capacity_limit_mah)
            return fault(p, NICKEL_LEAD_CAPACITY_LIMIT, 6u);
    }
    if (p->phase_ticks < UINT32_MAX) ++p->phase_ticks;
    switch (p->phase) {
    case NICKEL_LEAD_CHARGE_STARTUP: {
        uint16_t limit = charge_limit(p, m);
        if (limit > 200u) limit = 200u;
        p->current_setpoint_ma = ramp(p->current_setpoint_ma, limit);
        if (p->phase_ticks >= NICKEL_WARMUP_TICKS) {
            p->phase = NICKEL_LEAD_CHARGE_CC;
            p->phase_ticks = 0u;
        }
        break;
    }
    case NICKEL_LEAD_CHARGE_CC: {
        uint16_t limit = charge_limit(p, m);
        p->current_setpoint_ma = ramp(p->current_setpoint_ma, limit);
        if (p->config.chemistry == NICKEL_LEAD_PB) {
            uint32_t target = (uint32_t)p->config.lead_target_cell_mv *
                              p->config.cells;
            if (m->pack_mv > target + 20u) {
                if (p->finish_ticks < UINT16_MAX) ++p->finish_ticks;
                if (p->finish_ticks > 5u) {
                    p->phase = NICKEL_LEAD_CHARGE_CV;
                    p->phase_ticks = 0u;
                    p->finish_ticks = 0u;
                }
            } else p->finish_ticks = 0u;
        } else if (p->delta_v_rebaseline) {
            p->delta_v_rebaseline = p->current_setpoint_ma != limit;
        } else if (++p->sample_ticks >= TICKS_PER_SECOND) {
            p->sample_ticks = 0u;
            p->voltage_samples[p->sample_count] = m->pack_mv;
            p->voltage_sum_mv += m->pack_mv;
            if (++p->sample_count == 20u) {
                uint32_t mean = p->voltage_sum_mv / 20u;
                uint32_t threshold = p->config.delta_v_mv;
                if (p->config.delta_v_unit ==
                    NICKEL_LEAD_DELTA_V_PER_CELL_MV)
                    threshold *= p->config.cells;
                p->sample_count = 0u;
                p->voltage_sum_mv = 0u;
                if (p->peak_mean_mv && p->peak_mean_mv >= mean + threshold)
                    complete_leg(p);
                else if (mean > p->peak_mean_mv) p->peak_mean_mv = mean;
            }
        }
        break;
    }
    case NICKEL_LEAD_CHARGE_CV: {
        uint16_t limit = charge_limit(p, m);
        uint32_t target = (uint32_t)p->config.lead_target_cell_mv *
                          p->config.cells;
        if (p->current_setpoint_ma > limit)
            p->current_setpoint_ma = ramp(p->current_setpoint_ma, limit);
        else if (m->pack_mv > target + 10u) {
            if (p->current_setpoint_ma > 20u)
                p->current_setpoint_ma -= 20u;
            else p->current_setpoint_ma = 0u;
        } else if (m->pack_mv < target && p->phase_ticks % 21u == 0u &&
                   p->current_setpoint_ma < limit)
            ++p->current_setpoint_ma;
        uint16_t end_ma = (uint16_t)(p->config.charge_current_ma / 10u);
        if (end_ma < 200u) end_ma = 200u;
        if (p->phase_ticks >= 500u && m->output_current_ma < end_ma &&
            m->pack_mv >= target - 10u) {
            if (p->finish_ticks < UINT16_MAX) ++p->finish_ticks;
            if (p->finish_ticks > 50u) complete_leg(p);
        } else p->finish_ticks = 0u;
        break;
    }
    case NICKEL_LEAD_DISCHARGE_CC:
        p->current_setpoint_ma = p->live_discharge ?
            run_discharge_current_step(p->current_setpoint_ma,
                p->config.discharge_current_ma, m->output_current_ma) :
            p->config.discharge_current_ma;
        if (cutoff_reached(p, m)) {
            if (p->finish_ticks < UINT16_MAX) ++p->finish_ticks;
            if (p->finish_ticks > 5u) {
                p->phase = NICKEL_LEAD_DISCHARGE_VERIFY;
                p->current_setpoint_ma = 0u;
                p->finish_ticks = 0u;
            }
        } else p->finish_ticks = 0u;
        break;
    case NICKEL_LEAD_DISCHARGE_VERIFY:
        p->current_setpoint_ma = 0u;
        if (m->output_current_ma < 200u) {
            if (p->finish_ticks < UINT16_MAX) ++p->finish_ticks;
            if (p->finish_ticks > 100u) complete_leg(p);
        } else p->finish_ticks = 0u;
        break;
    case NICKEL_LEAD_REST:
        p->current_setpoint_ma = 0u;
        if (p->rest_ticks < UINT32_MAX) ++p->rest_ticks;
        if (p->rest_ticks >= (uint32_t)p->config.rest_minutes * 60u *
                             TICKS_PER_SECOND) {
            if (p->next_is_charge) begin_charge(p);
            else begin_discharge(p);
        }
        break;
    case NICKEL_LEAD_TRICKLE:
        if (m->pack_mv < 300u * (uint32_t)p->config.cells)
            return fault(p, NICKEL_LEAD_PACK_LOW, 3u);
        if (m->pack_mv > 24000u) {
            p->phase = NICKEL_LEAD_DONE;
            p->current_setpoint_ma = 0u;
        } else {
            p->current_setpoint_ma = m->available_charge_ma < NICKEL_TRICKLE_CURRENT_MA ?
                m->available_charge_ma : NICKEL_TRICKLE_CURRENT_MA;
        }
        break;
    default:
        p->current_setpoint_ma = 0u;
        break;
    }
    return output(p);
}
