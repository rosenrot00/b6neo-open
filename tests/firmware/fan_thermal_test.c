#include "fan_thermal.h"

#include <assert.h>
#include <stdint.h>

static void temperature(uint16_t adc, int16_t expected)
{
    int16_t value = -1;
    assert(fan_temperature(adc, &value));
    assert(value == expected);
}

static void sample(FanThermal *fan, uint32_t now_ms, uint16_t raw,
                   bool program_active)
{
    fan_thermal_sample(fan, now_ms, true, raw);
    (void)fan_thermal_tick(fan, now_ms, 14000u, program_active);
}

int main(void)
{
    temperature(2048u, 250); /* Table: 25 C. */
    temperature(1540u, 370); /* 37 C, strict off threshold. */
    temperature(1380u, 410); /* 41 C, strict on threshold. */
    temperature(1024u, 520);
    temperature(912u, 560);
    temperature(340u, 900);
    int16_t ignored = 0;
    assert(!fan_temperature(0u, &ignored));
    assert(!fan_temperature(4095u, &ignored));

    FanThermal fan;
    fan_thermal_init(&fan, 0u);
    assert(!fan.fan_on && !fan_thermal_charge_allowed(&fan, 0u));
    (void)fan_thermal_tick(&fan, 1000u, 5000u, false);
    assert(!fan.fan_on);
    fan_thermal_sample(&fan, 2000u, true, 2048u);
    assert(!fan_thermal_tick(&fan, 2000u, 8000u, false));
    assert(!fan.fan_on && fan_thermal_charge_allowed(&fan, 2000u));

    fan_thermal_init(&fan, 0u);
    fan_thermal_sample(&fan, 999u, true, 2048u);
    assert(!fan_thermal_tick(&fan, 999u, 14000u, false));
    assert(fan_thermal_tick(&fan, 1000u, 8001u, false) && fan.fan_on);
    assert(!fan_thermal_tick(&fan, 2000u, 14000u, false) && fan.fan_on);
    assert(!fan_thermal_tick(&fan, 2999u, 14000u, false) && fan.fan_on);
    assert(fan_thermal_tick(&fan, 3000u, 14000u, false) && !fan.fan_on);
    sample(&fan, 4000u, 912u, false);
    assert(!fan.fan_on); /* Exactly 56 C retains previous state. */
    sample(&fan, 5000u, 884u, false);
    assert(fan.fan_on); /* Above 56 C. */
    sample(&fan, 6000u, 1024u, false);
    assert(fan.fan_on); /* Exactly 52 C retains previous state. */
    sample(&fan, 7000u, 1052u, false);
    assert(!fan.fan_on); /* Below 52 C. */
    sample(&fan, 8000u, 1380u, true);
    assert(!fan.fan_on); /* Exactly 41 C retains previous state. */
    sample(&fan, 9000u, 1340u, true);
    assert(fan.fan_on); /* Above 41 C while power stage active. */
    sample(&fan, 10000u, 1540u, true);
    assert(fan.fan_on); /* Exactly 37 C retains previous state. */
    fan_thermal_sample(&fan, 11000u, true, 1580u);
    assert(!fan_thermal_tick(&fan, 11000u, 5000u, true) && fan.fan_on);
    sample(&fan, 12000u, 1580u, true);
    assert(!fan.fan_on); /* Below 37 C. */
    sample(&fan, 13000u, 340u, true);
    assert(fan.fan_on && !fan_thermal_charge_allowed(&fan, 13000u));
    fan_thermal_sample(&fan, 14000u, false, 0u);
    (void)fan_thermal_tick(&fan, 14000u, 14000u, false);
    assert(fan.fan_on && !fan_thermal_charge_allowed(&fan, 14000u));
    sample(&fan, 15000u, 2048u, false);
    assert(!fan.fan_on && fan_thermal_charge_allowed(&fan, 15000u));
    assert(fan_thermal_tick(&fan, 17501u, 14000u, false));
    assert(fan.fan_on && !fan_thermal_charge_allowed(&fan, 17501u));
    return 0;
}
