#include "calibration_block.h"

#include <stdint.h>

/* Positive, finite IEEE-754 binary32. Real factory factors and shunt zero
 * have this form. Reject subnormals, negative values, NaNs and infinities. */
static bool positive_normal(uint32_t bits)
{
    unsigned exponent = (bits >> 23u) & 255u;
    return (bits >> 31u) == 0u && exponent != 0u && exponent != 255u;
}

static uint32_t shift_right_jam(uint32_t value, unsigned shift)
{
    if (shift == 0u) return value;
    if (shift >= 32u) return value != 0u ? 1u : 0u;
    return (value >> shift) | ((value << (32u - shift)) != 0u);
}

/* IEEE round-to-nearest-even addition of two positive normal float32 words.
 * Three guard/round/sticky bits retain the information needed after aligning
 * significands. Zero is the initial accumulator only. */
static uint32_t add_positive_float(uint32_t left, uint32_t right)
{
    if (left == 0u) return right;
    unsigned left_exp = (left >> 23u) & 255u;
    unsigned right_exp = (right >> 23u) & 255u;
    uint32_t left_sig = (0x800000u | (left & 0x7FFFFFu)) << 3u;
    uint32_t right_sig = (0x800000u | (right & 0x7FFFFFu)) << 3u;
    if (left_exp < right_exp) {
        left_sig = shift_right_jam(left_sig, right_exp - left_exp);
        left_exp = right_exp;
    } else {
        right_sig = shift_right_jam(right_sig, left_exp - right_exp);
    }
    uint32_t sum = left_sig + right_sig;
    if ((sum & (1u << 27u)) != 0u) {
        sum = shift_right_jam(sum, 1u);
        ++left_exp;
    }
    uint32_t significant = sum >> 3u;
    unsigned round = sum & 7u;
    if (round > 4u || (round == 4u && (significant & 1u) != 0u))
        ++significant;
    if (significant == 0x1000000u) {
        significant >>= 1u;
        ++left_exp;
    }
    if (left_exp >= 255u) return 0x7F800000u;
    return (left_exp << 23u) | (significant & 0x7FFFFFu);
}

/* The checksum adds 8.888888 in double precision after the float32 sum, then
 * rounds to float32. In the supported calibration range that sum is exact in
 * Q40. The rounded Q40 constant differs by at most 2^-41, below one ulp
 * throughout that range. */
static bool add_checksum_constant(uint32_t sum_bits, uint32_t *result)
{
    unsigned raw_exp = (sum_bits >> 23u) & 255u;
    if (!result || raw_exp < 111u || raw_exp > 145u) return false;
    unsigned shift = raw_exp - 110u; /* exponent -127 +40 -23 */
    uint64_t significant = 0x800000u | (sum_bits & 0x7FFFFFu);
    uint64_t fixed = (significant << shift) + UINT64_C(0x8E38E29F9CF);
    unsigned top = 0u;
    for (uint64_t value = fixed; value >>= 1u; ) ++top;
    if (top < 23u || top > 62u) return false;
    unsigned drop = top - 23u;
    uint64_t mantissa = fixed >> drop;
    uint64_t remainder = fixed & ((UINT64_C(1) << drop) - 1u);
    uint64_t halfway = UINT64_C(1) << (drop - 1u);
    if (remainder > halfway ||
        (remainder == halfway && (mantissa & 1u) != 0u)) ++mantissa;
    if (mantissa == 0x1000000u) {
        mantissa >>= 1u;
        ++top;
    }
    unsigned output_exp = top - 40u + 127u;
    if (output_exp == 0u || output_exp >= 255u) return false;
    *result = (output_exp << 23u) | ((uint32_t)mantissa & 0x7FFFFFu);
    return true;
}

bool calibration_block_valid(const uint32_t words[CALIBRATION_BLOCK_WORDS])
{
    if (!words) return false;
    uint32_t sum = 0u;
    unsigned erased_bytes = 0u;
    for (unsigned i = 0u; i < 14u; ++i) {
        if (!positive_normal(words[i])) return false;
        sum = add_positive_float(sum, words[i]);
        if ((words[i / 4u] >> (8u * (i % 4u)) & 255u) == 255u)
            ++erased_bytes;
    }
    if (erased_bytes >= 7u) return false;
    uint32_t expected = 0u;
    if (!add_checksum_constant(sum, &expected)) return false;
    return words[14] == expected;
}
