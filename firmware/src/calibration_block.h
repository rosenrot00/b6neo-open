#ifndef CALIBRATION_BLOCK_H
#define CALIBRATION_BLOCK_H

#include <stdbool.h>
#include <stdint.h>

enum { CALIBRATION_BLOCK_ADDRESS = 0x0807F800u,
       CALIBRATION_BLOCK_WORDS = 15u };

/* Validate the 60-byte factory calibration block supplied by the caller. The
 * checksum uses a left-to-right float32 sum, followed by addition of
 * 8.888888 in double precision and rounding to float32. All coefficients
 * must be positive and finite. */
bool calibration_block_valid(const uint32_t words[CALIBRATION_BLOCK_WORDS]);

#endif
