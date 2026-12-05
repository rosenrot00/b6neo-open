#include "resistance_math.h"

#include <assert.h>
#include <stdio.h>

int main(void)
{
    uint16_t mohm = 0u;
    assert(calculate_pulse_resistance(4000u, 100000u, 50000u, 25u, 1u, &mohm));
    assert(mohm == 1u); /* Ideal regulated emulator: no voltage sag. */
    assert(calculate_pulse_resistance(4000u, 100100u, 50000u, 25u, 1u, &mohm));
    assert(mohm == 1u); /* Measured loaded voltage slightly higher. */
    assert(calculate_pulse_resistance(4000u, 99500u, 50000u, 25u, 1u, &mohm));
    assert(mohm == 10u); /* 20 mV at 2 A. */
    assert(!calculate_pulse_resistance(4000u, 50000u, 50000u, 25u, 1u, &mohm));
    assert(!calculate_pulse_resistance(4000u, 99500u, 0u, 25u, 1u, &mohm));
    assert(calculate_pulse_resistance(13000u, 320000u, 50000u, 25u, 4u, &mohm));
    assert(mohm == 100u);
    assert(!calculate_pulse_resistance(13000u, 320000u, 50000u, 25u, 1u, &mohm));
    puts("emulator IR math: OK");
    return 0;
}
