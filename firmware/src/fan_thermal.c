#include "fan_thermal.h"

/* NTC ADC lookup table at integer temperatures. Interpolate between adjacent
 * values. Index zero is a sentinel; the last entry represents 110 °C. */
static const uint16_t ntc_adc_quarters[112] = {
      0,784,775,766,757,747,738,728,717,707,696,685,
    674,662,651,639,627,616,604,593,581,569,558,546,
    535,523,512,501,490,479,469,459,448,438,427,416,
    406,395,385,375,364,354,345,335,326,318,310,302,
    294,286,278,270,263,256,248,241,234,228,221,215,
    209,203,197,191,186,180,175,169,164,159,154,150,
    145,141,137,133,129,126,123,119,116,113,110,107,
    104,101, 99, 96, 93, 90, 88, 85, 83, 81, 79, 77,
     75, 73, 70, 68, 66, 64, 62, 60, 59, 57, 55, 54,
     53, 51, 50, 49
};

bool fan_temperature(uint16_t adc_raw, int16_t *temperature_decic)
{
    if (!temperature_decic || adc_raw < 64u || adc_raw > 3500u)
        return false;
    unsigned i = 0u;
    while (i < 111u && adc_raw <= 4u * ntc_adc_quarters[i + 1u]) ++i;
    if (i < 1u) { *temperature_decic = 0; return true; }
    if (i == 111u) { *temperature_decic = 1100; return true; }
    int32_t lo = 4 * ntc_adc_quarters[i];
    int32_t hi = 4 * ntc_adc_quarters[i + 1u];
    *temperature_decic = (int16_t)(10 * (int32_t)(i - 1u) +
        10 * ((int32_t)adc_raw - lo) / (hi - lo));
    return true;
}

void fan_thermal_init(FanThermal *control, uint32_t now_ms)
{
    if (!control) return;
    control->boot_ms = now_ms;
    control->last_sample_ms = now_ms - 1000u;
    control->last_fan_update_ms = now_ms;
    control->temperature_decic = 0;
    control->sample_valid = false;
    control->fan_on = false;
    control->hot_or_fault = true;
}

bool fan_thermal_tick(FanThermal *control, uint32_t now_ms,
                      uint16_t input_mv, bool program_active)
{
    if (!control) return false;
    control->hot_or_fault = !control->sample_valid ||
        control->temperature_decic >= 900 ||
        (uint32_t)(now_ms - control->last_sample_ms) > 2500u;
    if ((uint32_t)(now_ms - control->last_fan_update_ms) < 1000u)
        return false;
    control->last_fan_update_ms = now_ms;
    /* Leave the fan state unchanged when input voltage is 8 V or lower. */
    if (input_mv <= 8000u) return false;

    const bool was_on = control->fan_on;
    const int16_t on = program_active ? 410 : 560;
    const int16_t off = program_active ? 370 : 520;
    if (control->hot_or_fault ||
        (uint32_t)(now_ms - control->boot_ms) < 3000u ||
        control->temperature_decic > on)
        control->fan_on = true;
    else if (control->temperature_decic < off)
        control->fan_on = false;
    return control->fan_on != was_on;
}

void fan_thermal_sample(FanThermal *control, uint32_t now_ms,
                        bool sample_ok, uint16_t adc_raw)
{
    if (!control) return;
    control->last_sample_ms = now_ms;
    control->sample_valid = sample_ok &&
        fan_temperature(adc_raw, &control->temperature_decic);
    control->hot_or_fault = !control->sample_valid ||
                            control->temperature_decic >= 900;
}

bool fan_thermal_charge_allowed(const FanThermal *control,
                                   uint32_t now_ms)
{
    return control && control->sample_valid && !control->hot_or_fault &&
           (uint32_t)(now_ms - control->last_sample_ms) <= 2500u;
}
