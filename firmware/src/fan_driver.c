#include "fan_driver.h"
#include "fan_sensor.h"

/* PB7 drives the on/off fan output in 2 MHz push-pull mode. */
enum {
    RCU_APB2EN = 0x40021018u,
    GPIOB_CTL0 = 0x40010C00u,
    GPIOB_BOP = 0x40010C10u,
    FAN_PIN = 1u << 7u
};

static uint32_t read32(uint32_t address)
{ return *(volatile const uint32_t *)(uintptr_t)address; }

static void write32(uint32_t address, uint32_t value)
{ *(volatile uint32_t *)(uintptr_t)address = value; }

void fan_init(void)
{
    write32(RCU_APB2EN, read32(RCU_APB2EN) | (1u << 3u));
    (void)read32(RCU_APB2EN);
    write32(GPIOB_BOP, FAN_PIN << 16u);
    write32(GPIOB_CTL0, (read32(GPIOB_CTL0) & ~(15u << 28u)) |
                         (2u << 28u));
}

void fan_stop(void)
{
    write32(GPIOB_BOP, FAN_PIN << 16u);
}

void fan_update(FanThermal *control, uint32_t now_ms,
                uint16_t input_mv, bool program_active)
{
    if (fan_thermal_tick(control, now_ms, input_mv, program_active))
        write32(GPIOB_BOP, control->fan_on ? FAN_PIN : FAN_PIN << 16u);
}

bool fan_check_active(FanThermal *control, uint32_t now_ms, uint16_t input_mv)
{
    if ((uint32_t)(now_ms - control->last_sample_ms) >= 500u) {
        uint16_t raw = 0u;
        const bool valid = fan_sensor_read(&raw);
        fan_thermal_sample(control, now_ms, valid, raw);
    }
    fan_update(control, now_ms, input_mv, true);
    return fan_thermal_charge_allowed(control, now_ms) &&
           control->temperature_decic <= 600;
}
