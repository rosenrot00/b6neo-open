#include "calibration_block.h"
#include "calibration_fixture.h"

#include <assert.h>
#include <stdint.h>
#include <string.h>

static uint32_t native_checksum(const uint32_t block[15])
{
    float sum = 0.0f;
    for (unsigned i = 0u; i < 14u; ++i) {
        float factor;
        memcpy(&factor, &block[i], sizeof factor);
        sum += factor; /* Host IEEE float32 reference, left to right. */
    }
    float final = (float)((double)sum + 8.888888);
    uint32_t bits;
    memcpy(&bits, &final, sizeof bits);
    return bits;
}

int main(void)
{
    assert(calibration_block_valid(calibration_test_half_factors));
    assert(native_checksum(calibration_test_half_factors) == 0x47001084u);
    uint32_t block[15];
    uint32_t random = 0x6E656F32u;
    for (unsigned trial = 0u; trial < 5000u; ++trial) {
        for (unsigned i = 0u; i < 14u; ++i) {
            random = random * 1664525u + 1013904223u;
            block[i] = calibration_test_half_factors[i] + 0x1200u + i * 0x131u +
                       ((random >> 16u) & 1023u) - 511u;
        }
        block[14] = native_checksum(block);
        assert(calibration_block_valid(block));
    }
    for (unsigned i = 0u; i < 15u; ++i) block[i] = calibration_test_half_factors[i];
    block[0] = 0x3F800000u;
    assert(!calibration_block_valid(block));
    block[0] = calibration_test_half_factors[0];
    block[14] ^= 1u;
    assert(!calibration_block_valid(block));
    block[14] = calibration_test_half_factors[14];
    block[0] = 0x7F800000u;
    assert(!calibration_block_valid(block));
    block[0] = 0xFFFFFFFFu;
    assert(!calibration_block_valid(block));
    for (unsigned i = 0u; i < 4u; ++i) block[i] = 0x3F7FFFFFu;
    block[14] = native_checksum(block);
    assert(!calibration_block_valid(block)); /* Erased-byte pattern. */
    assert(!calibration_block_valid(0));
    return 0;
}
