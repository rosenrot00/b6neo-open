#include "nickel_lead_logic.h"

#include <assert.h>
#include <stdint.h>

static NickelLeadConfig nickel_config(NickelLeadMode mode)
{
    NickelLeadConfig c = {0};
    c.chemistry = NICKEL_LEAD_NIMH;
    c.mode = mode;
    c.cells = 4u;
    c.charge_current_ma = 3000u;
    c.discharge_current_ma = 1000u;
    c.discharge_cell_mv = 900u;
    c.delta_v_mv = 5u;
    c.delta_v_unit = NICKEL_LEAD_DELTA_V_PACK_MV;
    c.rest_minutes = 10u;
    c.cycles = 1u;
    c.input_min_mv = 8000u;
    c.input_max_mv = 26000u;
    c.device_temp_cutoff_decic = 600;
    return c;
}

static NickelLeadConfig lead_config(NickelLeadMode mode)
{
    NickelLeadConfig c = nickel_config(mode);
    c.chemistry = NICKEL_LEAD_PB;
    c.cells = 3u;
    c.discharge_cell_mv = 1900u;
    c.lead_target_cell_mv = 2450u;
    c.lead_target_confirmed = true;
    return c;
}

static NickelLeadMeasurement measurement(uint16_t pack_mv)
{
    NickelLeadMeasurement m = {0};
    m.input_valid = true;
    m.pack_valid = true;
    m.current_valid = true;
    m.temperature_valid = true;
    m.available_current_valid = true;
    m.input_mv = 20000u;
    m.pack_mv = pack_mv;
    m.output_current_ma = 300u;
    m.available_charge_ma = 5000u;
    m.device_temp_decic = 250;
    return m;
}

static NickelLeadOutput run(NickelLeadProgram *p, NickelLeadMeasurement *m,
                             uint32_t count)
{
    NickelLeadOutput o = nickel_lead_output(p);
    for (uint32_t i = 0u; i < count; ++i)
        o = nickel_lead_tick_10ms(p, m);
    return o;
}

static void nickel_delta_v(void)
{
    NickelLeadConfig c = nickel_config(NICKEL_LEAD_CHARGE);
    NickelLeadProgram p;
    NickelLeadMeasurement m = measurement(5200u);
    NickelLeadOutput o = nickel_lead_start(&p, &c);
    assert(o.phase == NICKEL_LEAD_CHARGE_STARTUP &&
           o.direction == NICKEL_LEAD_OUTPUT_OFF);
    o = run(&p, &m, 6000u);
    assert(o.phase == NICKEL_LEAD_CHARGE_CC);
    o = run(&p, &m, 2000u);
    assert(o.phase == NICKEL_LEAD_CHARGE_CC);
    m.pack_mv = 5190u;
    o = run(&p, &m, 2000u);
    assert(o.phase == NICKEL_LEAD_DONE &&
           o.direction == NICKEL_LEAD_OUTPUT_OFF);

    c.delta_v_unit = NICKEL_LEAD_DELTA_V_PER_CELL_MV;
    nickel_lead_start(&p, &c);
    m.pack_mv = 5200u;
    run(&p, &m, 8000u);
    m.pack_mv = 5190u;
    o = run(&p, &m, 2000u);
    assert(o.phase == NICKEL_LEAD_CHARGE_CC); /* 10 < 5 mV × 4. */
    m.pack_mv = 5175u;
    o = run(&p, &m, 2000u);
    assert(o.phase == NICKEL_LEAD_DONE);
}

static void nickel_live_delta_v(void)
{
    NickelLeadConfig c = nickel_config(NICKEL_LEAD_CHARGE);
    NickelLeadProgram p;
    NickelLeadMeasurement m = measurement(5200u);
    (void)nickel_lead_start(&p, &c);
    assert(run(&p, &m, 8000u).phase == NICKEL_LEAD_CHARGE_CC);
    assert(p.peak_mean_mv == 5200u);
    uint32_t elapsed = p.elapsed_ticks;
    nickel_lead_retarget_charge(&p, 500u);
    m.pack_mv = 5190u;
    assert(run(&p, &m, 1u).phase == NICKEL_LEAD_CHARGE_CC);
    assert(p.delta_v_rebaseline && p.peak_mean_mv == 0u &&
           p.elapsed_ticks == elapsed + 1u);
    assert(run(&p, &m, 2400u).phase == NICKEL_LEAD_CHARGE_CC);
    assert(!p.delta_v_rebaseline && p.peak_mean_mv == 5190u);
    m.pack_mv = 5180u;
    assert(run(&p, &m, 2200u).phase == NICKEL_LEAD_DONE);
}

static void nickel_repeak_and_cycle(void)
{
    NickelLeadProgram p;
    NickelLeadConfig c = nickel_config(NICKEL_LEAD_REPEAK);
    c.chemistry = NICKEL_LEAD_NICD;
    c.trickle_charge = true;
    NickelLeadMeasurement m = measurement(5200u);
    nickel_lead_start(&p, &c);
    run(&p, &m, 8000u);
    m.pack_mv = 5190u;
    NickelLeadOutput o = run(&p, &m, 2000u);
    assert(o.phase == NICKEL_LEAD_REST);
    assert(p.charge_passes == 1u);
    o = run(&p, &m, 59999u);
    assert(o.phase == NICKEL_LEAD_REST && o.current_setpoint_ma == 0u);
    o = run(&p, &m, 1u);
    assert(o.phase == NICKEL_LEAD_CHARGE_STARTUP);
    m.pack_mv = 5200u;
    run(&p, &m, 8000u);
    m.pack_mv = 5190u;
    o = run(&p, &m, 2000u);
    assert(o.phase == NICKEL_LEAD_TRICKLE && o.current_setpoint_ma == 0u);

    c = nickel_config(NICKEL_LEAD_CYCLE_CHARGE_DISCHARGE);
    c.trickle_charge = true;
    m = measurement(5200u);
    nickel_lead_start(&p, &c);
    run(&p, &m, 8000u);
    m.pack_mv = 5190u;
    o = run(&p, &m, 2000u);
    assert(o.phase == NICKEL_LEAD_REST);
    o = run(&p, &m, 60000u);
    assert(o.phase == NICKEL_LEAD_DISCHARGE_CC);
    m.pack_mv = 3500u;
    o = run(&p, &m, 6u);
    assert(o.phase == NICKEL_LEAD_DISCHARGE_VERIFY &&
           o.direction == NICKEL_LEAD_OUTPUT_OFF);
    m.output_current_ma = 0u;
    o = run(&p, &m, 101u);
    assert(o.phase == NICKEL_LEAD_DONE && o.completed_cycles == 1u);

    c = nickel_config(NICKEL_LEAD_CYCLE_DISCHARGE_CHARGE);
    c.trickle_charge = true;
    m = measurement(3500u);
    nickel_lead_start(&p, &c);
    o = run(&p, &m, 6u);
    assert(o.phase == NICKEL_LEAD_DISCHARGE_VERIFY);
    m.output_current_ma = 0u;
    o = run(&p, &m, 101u);
    assert(o.phase == NICKEL_LEAD_REST);
    o = run(&p, &m, 60000u);
    assert(o.phase == NICKEL_LEAD_CHARGE_STARTUP);
    m.pack_mv = 5200u;
    m.output_current_ma = 300u;
    run(&p, &m, 8000u);
    m.pack_mv = 5190u;
    o = run(&p, &m, 2000u);
    assert(o.phase == NICKEL_LEAD_DONE && o.completed_cycles == 1u);
}

static void nickel_trickle(void)
{
    NickelLeadConfig c = nickel_config(NICKEL_LEAD_CHARGE);
    c.cells = 15u;
    c.trickle_charge = true;
    NickelLeadProgram p;
    NickelLeadMeasurement m = measurement(22000u);
    nickel_lead_start(&p, &c);
    run(&p, &m, 8000u);
    m.pack_mv = 21990u;
    NickelLeadOutput o = run(&p, &m, 2000u);
    assert(o.phase == NICKEL_LEAD_TRICKLE && o.direction == NICKEL_LEAD_OUTPUT_OFF);
    const uint32_t main_mah = o.charged_mah;
    const uint32_t main_s = o.elapsed_s;

    m.available_charge_ma = 150u;
    m.output_current_ma = 0u;
    o = run(&p, &m, 1u);
    assert(o.direction == NICKEL_LEAD_OUTPUT_CHARGE && o.current_setpoint_ma == 150u);
    m.available_charge_ma = 5000u;
    m.output_current_ma = 200u;
    o = run(&p, &m, 1800u);
    assert(o.current_setpoint_ma == 200u);
    assert(p.charged_mah == main_mah + 1u && o.charged_mah == main_mah);
    assert(o.elapsed_s == main_s);

    NickelLeadProgram completed = p;
    m.stop_requested = true;
    o = run(&p, &m, 1u);
    assert(o.phase == NICKEL_LEAD_STOPPED && o.direction == NICKEL_LEAD_OUTPUT_OFF);
    m.stop_requested = false;
    p = completed;
    m.pack_mv = 24001u;
    o = run(&p, &m, 1u);
    assert(o.phase == NICKEL_LEAD_DONE && o.direction == NICKEL_LEAD_OUTPUT_OFF);

    p = completed;
    m.pack_mv = 21990u;
    p.config.time_limit_s = p.elapsed_ticks / 100u;
    o = run(&p, &m, 1u);
    assert(o.fault == NICKEL_LEAD_TIME_LIMIT && o.direction == NICKEL_LEAD_OUTPUT_OFF);
}

static void nickel_discharge_capacity(void)
{
    NickelLeadConfig c = nickel_config(NICKEL_LEAD_DISCHARGE);
    NickelLeadProgram p;
    NickelLeadMeasurement m = measurement(5200u);
    nickel_lead_start(&p, &c);
    NickelLeadOutput o = run(&p, &m, 1200u);
    assert(o.phase == NICKEL_LEAD_DISCHARGE_CC &&
           o.discharged_mah == 1u && o.charged_mah == 0u);
    c.capacity_limit_mah = 1u;
    nickel_lead_start(&p, &c);
    o = run(&p, &m, 1200u);
    assert(o.phase == NICKEL_LEAD_FAULT &&
           o.fault == NICKEL_LEAD_CAPACITY_LIMIT);
}

static void lead_charge_and_discharge(void)
{
    NickelLeadConfig c = lead_config(NICKEL_LEAD_PB_NORMAL);
    c.trickle_charge = true;
    NickelLeadProgram p;
    NickelLeadMeasurement m = measurement(7200u);
    NickelLeadOutput o = nickel_lead_start(&p, &c);
    assert(o.phase == NICKEL_LEAD_CHARGE_CC);
    run(&p, &m, 200u);
    m.pack_mv = 7400u;
    o = run(&p, &m, 6u);
    assert(o.phase == NICKEL_LEAD_CHARGE_CV);
    m.pack_mv = 7355u;
    m.output_current_ma = 100u;
    o = run(&p, &m, 551u);
    assert(o.phase == NICKEL_LEAD_DONE);

    c = lead_config(NICKEL_LEAD_DISCHARGE);
    m = measurement(7000u);
    nickel_lead_start(&p, &c);
    o = run(&p, &m, 1u);
    assert(o.direction == NICKEL_LEAD_OUTPUT_DISCHARGE);
    m.pack_mv = 5700u;
    o = run(&p, &m, 6u);
    assert(o.phase == NICKEL_LEAD_DISCHARGE_VERIFY);
    m.output_current_ma = 0u;
    o = run(&p, &m, 101u);
    assert(o.phase == NICKEL_LEAD_DONE);
}

static void safety_gates(void)
{
    NickelLeadConfig c = nickel_config(NICKEL_LEAD_CHARGE);
    NickelLeadProgram p;
    NickelLeadMeasurement m = measurement(5200u);
    c.delta_v_unit = NICKEL_LEAD_DELTA_V_UNSPECIFIED;
    assert(nickel_lead_start(&p, &c).fault == NICKEL_LEAD_BAD_CONFIG);
    c.delta_v_unit = NICKEL_LEAD_DELTA_V_PACK_MV;
    assert(nickel_lead_start(&p, &c).fault == NICKEL_LEAD_NO_FAULT);
    m.pack_valid = false;
    NickelLeadOutput o = nickel_lead_tick_10ms(&p, &m);
    assert(o.phase == NICKEL_LEAD_FAULT &&
           o.direction == NICKEL_LEAD_OUTPUT_OFF);
    c = lead_config(NICKEL_LEAD_PB_AGM);
    c.lead_target_confirmed = false;
    assert(nickel_lead_start(&p, &c).fault == NICKEL_LEAD_BAD_CONFIG);
    c.lead_target_confirmed = true;
    nickel_lead_start(&p, &c);
    m = measurement(9000u);
    o = nickel_lead_tick_10ms(&p, &m);
    assert(o.phase == NICKEL_LEAD_FAULT &&
           o.scan_fault_code == 5u);
    nickel_lead_start(&p, &c);
    m = measurement(7200u);
    m.stop_requested = true;
    o = nickel_lead_tick_10ms(&p, &m);
    assert(o.phase == NICKEL_LEAD_STOPPED &&
           o.direction == NICKEL_LEAD_OUTPUT_OFF);
    nickel_lead_start(&p, &c);
    m.stop_requested = false;
    m.external_fault_code = 16u;
    o = nickel_lead_tick_10ms(&p, &m);
    assert(o.phase == NICKEL_LEAD_FAULT &&
           o.scan_fault_code == 16u);
    c.time_limit_s = 1u;
    nickel_lead_start(&p, &c);
    m.external_fault_code = 0u;
    o = run(&p, &m, 100u);
    assert(o.phase == NICKEL_LEAD_FAULT &&
           o.scan_fault_code == 7u);
    c.time_limit_s = 0u;
    nickel_lead_start(&p, &c);
    m.output_current_ma = 13001u;
    o = nickel_lead_tick_10ms(&p, &m);
    assert(o.phase == NICKEL_LEAD_FAULT &&
           o.scan_fault_code == 10u);
}

static void relative_overcurrent(void)
{
    NickelLeadProgram p;
    NickelLeadConfig c = nickel_config(NICKEL_LEAD_DISCHARGE);
    NickelLeadMeasurement m = measurement(5000u);
    NickelLeadOutput o = nickel_lead_start(&p, &c);
    assert(o.current_setpoint_ma == 0u);
    o = nickel_lead_tick_10ms(&p, &m);
    assert(o.current_setpoint_ma == 1000u);
    m.output_current_ma = 1600u;
    o = run(&p, &m, 2u);
    assert(o.phase == NICKEL_LEAD_DISCHARGE_CC);
    o = run(&p, &m, 1u);
    assert(o.phase == NICKEL_LEAD_FAULT);
    assert(o.fault == NICKEL_LEAD_OVERCURRENT);
    assert(o.direction == NICKEL_LEAD_OUTPUT_OFF);

    c = nickel_config(NICKEL_LEAD_CHARGE);
    m = measurement(5200u);
    nickel_lead_start(&p, &c);
    o = nickel_lead_tick_10ms(&p, &m);
    assert(o.current_setpoint_ma == 5u);
    m.output_current_ma = 700u;
    o = run(&p, &m, 3u);
    assert(o.phase == NICKEL_LEAD_FAULT);
    assert(o.fault == NICKEL_LEAD_OVERCURRENT);
}

int main(void)
{
    nickel_live_delta_v();
    nickel_delta_v();
    nickel_repeak_and_cycle();
    nickel_trickle();
    nickel_discharge_capacity();
    lead_charge_and_discharge();
    safety_gates();
    relative_overcurrent();
    return 0;
}
