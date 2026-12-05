#ifndef CALIBRATION_FIXTURE_H
#define CALIBRATION_FIXTURE_H

#include <stdint.h>

/* Synthetic calibration block with a 0.5 mV ADC factor and known checksum. */
static const uint32_t calibration_test_half_factors[15] = {
    0x3F000000u, 0x3F000000u, 0x3F000000u, 0x3F000000u,
    0x3F000000u, 0x3F000000u, 0x3F000000u, 0x3F000000u,
    0x3E000000u, 0x3F000000u, 0x3F800000u, 0x3F800000u,
    0x47000000u, 0x3F800000u, 0x47001084u,
};

#endif
