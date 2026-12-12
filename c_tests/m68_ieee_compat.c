/* IEEE special-value compatibility for m68k-elf libgcc runtimes.
   Link with --wrap for the six helpers below. Finite arithmetic stays
   in libgcc, except for narrowing a double to a float; no toolchain files are
   replaced. GCC 8.2 narrows values too large for a float to garbage, and
   GCC 16.2 divides some doubles by zero and gets a NaN. */
#include <stdint.h>

static uint64_t double_bits(double d) { uint64_t u; __builtin_memcpy(&u, &d, 8); return u; }
static double from_bits(uint64_t u) { double d; __builtin_memcpy(&d, &u, 8); return d; }

#ifdef __cplusplus
extern "C" {
#endif
double __real___divdf3(double, double);
double __real___extendsfdf2(float);

double __wrap___divdf3(double a, double b)
{
    const uint64_t magnitude = UINT64_C(0x7fffffffffffffff);
    const uint64_t infinity = UINT64_C(0x7ff0000000000000);
    const uint64_t quiet = UINT64_C(0x0008000000000000);
    uint64_t x = double_bits(a), y = double_bits(b);
    uint64_t ax = x & magnitude, by = y & magnitude;
    uint64_t sign = (x ^ y) & ~magnitude;
    if (ax > infinity) return from_bits(x | quiet);
    if (by > infinity) return from_bits(y | quiet);
    if ((ax == 0 && by == 0) || (ax == infinity && by == infinity))
        return from_bits(infinity | quiet);
    if (ax == infinity || by == 0) return from_bits(sign | infinity);
    if (ax == 0 || by == infinity) return from_bits(sign);
    return from_bits((double_bits(__real___divdf3(a, b)) & magnitude) | sign);
}

double __wrap___extendsfdf2(float f)
{
    uint32_t u;
    uint64_t fraction;
    __builtin_memcpy(&u, &f, 4);
    if ((u & UINT32_C(0x7f800000)) != UINT32_C(0x7f800000))
        return __real___extendsfdf2(f);
    fraction = (uint64_t)(u & UINT32_C(0x007fffff)) << 29;
    if (fraction) fraction |= UINT64_C(0x0008000000000000);
    return from_bits(((uint64_t)(u & UINT32_C(0x80000000)) << 32) |
                     UINT64_C(0x7ff0000000000000) | fraction);
}
// The single-precision runtime has the same special-value division defect.
static uint32_t float_bits(float f) { uint32_t u; __builtin_memcpy(&u, &f, 4); return u; }
static float float_from_bits(uint32_t u) { float f; __builtin_memcpy(&f, &u, 4); return f; }
float __real___divsf3(float, float);
float __wrap___divsf3(float a, float b)
{
    const uint32_t magnitude = UINT32_C(0x7fffffff), infinity = UINT32_C(0x7f800000);
    uint32_t x = float_bits(a), y = float_bits(b);
    uint32_t ax = x & magnitude, by = y & magnitude, sign = (x ^ y) & ~magnitude;
    if (ax > infinity) return float_from_bits(x | UINT32_C(0x00400000));
    if (by > infinity) return float_from_bits(y | UINT32_C(0x00400000));
    if ((ax == 0 && by == 0) || (ax == infinity && by == infinity))
        return float_from_bits(UINT32_C(0x7fc00000));
    if (ax == infinity || by == 0) return float_from_bits(sign | infinity);
    if (ax == 0 || by == infinity) return float_from_bits(sign);
    return float_from_bits((float_bits(__real___divsf3(a, b)) & magnitude) | sign);
}
float __real___addsf3(float, float);
float __wrap___addsf3(float a, float b)
{
    uint32_t x = float_bits(a), y = float_bits(b);
    uint32_t ax = x & UINT32_C(0x7fffffff), by = y & UINT32_C(0x7fffffff);
    if (ax > UINT32_C(0x7f800000)) return float_from_bits(x | UINT32_C(0x00400000));
    if (by > UINT32_C(0x7f800000)) return float_from_bits(y | UINT32_C(0x00400000));
    if (ax == UINT32_C(0x7f800000)) {
        if (by == ax && ((x ^ y) & UINT32_C(0x80000000))) return float_from_bits(UINT32_C(0x7fc00000));
        return a;
    }
    if (by == UINT32_C(0x7f800000)) return b;
    return __real___addsf3(a, b);
}
float __wrap___subsf3(float a, float b)
{
    return __wrap___addsf3(a, float_from_bits(float_bits(b) ^ UINT32_C(0x80000000)));
}
float __wrap___truncdfsf2(double d)
{
    uint64_t u = double_bits(d), fraction = u & UINT64_C(0x000fffffffffffff);
    uint32_t sign = (uint32_t)(u >> 32) & UINT32_C(0x80000000);
    int32_t exponent = (int32_t)(u >> 52) & 0x7ff;
    if (exponent != 0x7ff) {
        int drop = 29; // bits a float has no room for
        uint64_t significand = fraction | UINT64_C(0x0010000000000000), lost, half;
        uint32_t result;
        exponent += 127 - 1023;
        if (exponent >= 255) return float_from_bits(sign | UINT32_C(0x7f800000));
        if (exponent < -23) return float_from_bits(sign); // less than half of the smallest denormal
        if (exponent < 1) {
            drop += 1 - exponent;
            exponent = 1;
        }
        result = (uint32_t)(significand >> drop);
        lost = significand & ((UINT64_C(1) << drop) - 1);
        half = UINT64_C(1) << (drop - 1);
        if (lost > half || (lost == half && (result & 1))) ++result;
        // The implicit bit adds one to the exponent, and so does a carry, which can make an infinity.
        return float_from_bits(sign | (((uint32_t)(exponent - 1) << 23) + result));
    }
    uint32_t payload = (uint32_t)(fraction >> 29);
    if (fraction) {
        payload |= UINT32_C(0x00400000);
        if (fraction & UINT64_C(0x1fffffff)) payload |= 1;
    }
    return float_from_bits(sign | UINT32_C(0x7f800000) | payload);
}
#ifdef __cplusplus
}
#endif
