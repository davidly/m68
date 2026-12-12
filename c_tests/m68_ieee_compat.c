/* IEEE 754 corrections for the floating-point library of m68k-elf GCC.

   The 68000 has no floating-point hardware, so GCC calls functions in libgcc
   for float and double math. Some of them return wrong results. Each function
   below says which GCC versions need it and what it corrects. 8.2.0 and 16.2.0
   were checked by comparing tens of thousands of results for each operation with
   those of IEEE hardware; other versions are likely to have the same faults. QEMU
   and the m68 emulator run the library code identically, so the faults are in the
   library.

   Conversions between integers and floating point, sqrt(), and comparisons of
   floats are correct, and aren't replaced.

   Link with the options in m68_ieee_compat.flags, which make the linker send
   calls here instead (GNU ld's --wrap). No toolchain files are modified. The
   original functions are still used when they're right, because they are
   hand-written assembly and are faster.

   Everything here must use integers only: floating-point math would call the
   functions being corrected. Rounding is to nearest, ties to even. */
#include <stdint.h>

#define D_SIGN UINT64_C(0x8000000000000000)
#define D_INFINITY UINT64_C(0x7ff0000000000000)
#define D_QUIET UINT64_C(0x0008000000000000)
#define D_FRACTION UINT64_C(0x000fffffffffffff)
#define D_IMPLICIT UINT64_C(0x0010000000000000)
#define F_SIGN UINT32_C(0x80000000)
#define F_INFINITY UINT32_C(0x7f800000)
#define F_QUIET UINT32_C(0x00400000)
#define F_FRACTION UINT32_C(0x007fffff)
#define F_IMPLICIT UINT32_C(0x00800000)

static inline uint64_t double_bits(double d) { uint64_t u; __builtin_memcpy(&u, &d, 8); return u; }
static inline double from_bits(uint64_t u) { double d; __builtin_memcpy(&d, &u, 8); return d; }
static inline uint32_t float_bits(float f) { uint32_t u; __builtin_memcpy(&u, &f, 4); return u; }
static inline float float_from_bits(uint32_t u) { float f; __builtin_memcpy(&f, &u, 4); return f; }

/* Shift right, and set the low bit if any bits that are set were lost. That bit
   is enough to tell whether the exact value is above, at, or below a tie. */
static uint64_t shift_right_sticky64(uint64_t x, int n)
{
    if (n <= 0) return x;
    if (n > 63) return x != 0;
    return (x >> n) | ((x << (64 - n)) != 0);
}

static uint32_t shift_right_sticky32(uint32_t x, int n)
{
    if (n <= 0) return x;
    if (n > 31) return x != 0;
    return (x >> n) | ((x << (32 - n)) != 0);
}

/* Round and assemble a result once. The significand has its leading bit in bit
   62 (double) or 30 (float), and exponent is one less than the biased exponent
   because the implicit bit adds one when it's added to the exponent field. */
static double pack_double(uint64_t sign, int exponent, uint64_t significand)
{
    uint32_t lost;
    if (exponent < 0) { /* the result is denormal */
        significand = shift_right_sticky64(significand, -exponent);
        exponent = 0;
    }
    if (exponent > 0x7fd) return from_bits(sign | D_INFINITY);
    lost = (uint32_t)significand & 0x3ff;
    significand >>= 10;
    if (lost > 0x200 || (lost == 0x200 && ((uint32_t)significand & 1))) ++significand;
    return from_bits(sign | (((uint64_t)((uint32_t)exponent << 20) << 32) + significand));
}

static float pack_float(uint32_t sign, int exponent, uint32_t significand)
{
    uint32_t lost;
    if (exponent < 0) {
        significand = shift_right_sticky32(significand, -exponent);
        exponent = 0;
    }
    if (exponent > 0xfd) return float_from_bits(sign | F_INFINITY);
    lost = significand & 0x7f;
    significand >>= 7;
    if (lost > 0x40 || (lost == 0x40 && (significand & 1))) ++significand;
    return float_from_bits(sign | (((uint32_t)exponent << 23) + significand));
}

/* Split a finite, nonzero value into a significand with the implicit bit set and
   a biased exponent, which can be below 1 for denormals. */
static uint64_t unpack_double(uint64_t magnitude, int *exponent)
{
    int e = (int)((uint32_t)(magnitude >> 32) >> 20);
    uint64_t significand = magnitude & D_FRACTION;
    if (e) significand |= D_IMPLICIT;
    else for (e = 1; !(significand & D_IMPLICIT); --e) significand <<= 1;
    *exponent = e;
    return significand;
}

static uint32_t unpack_float(uint32_t magnitude, int *exponent)
{
    int e = (int)(magnitude >> 23);
    uint32_t significand = magnitude & F_FRACTION;
    if (e) significand |= F_IMPLICIT;
    else for (e = 1; !(significand & F_IMPLICIT); --e) significand <<= 1;
    *exponent = e;
    return significand;
}

/* The 68000 multiplies 16 bits by 16 bits */
static inline void multiply_32x32(uint32_t a, uint32_t b, uint32_t *high, uint32_t *low)
{
    uint16_t ah = (uint16_t)(a >> 16), al = (uint16_t)a, bh = (uint16_t)(b >> 16), bl = (uint16_t)b;
    uint32_t ll = (uint32_t)al * bl, lh = (uint32_t)al * bh, hl = (uint32_t)ah * bl, hh = (uint32_t)ah * bh;
    uint32_t mid = (ll >> 16) + (uint16_t)lh + (uint16_t)hl;
    *high = hh + (lh >> 16) + (hl >> 16) + (mid >> 16);
    *low = (mid << 16) | (uint16_t)ll;
}

/* The low 64 bits of a product */
static inline uint64_t multiply_64x16(uint64_t a, uint16_t b)
{
    uint32_t high = (uint32_t)(a >> 32), low = (uint32_t)a;
    uint32_t middle = (uint32_t)(uint16_t)(low >> 16) * b;
    uint64_t product = (uint32_t)(uint16_t)low * b;
    product += (uint64_t)middle << 16;
    high = (uint32_t)(uint16_t)high * b + (((uint32_t)(uint16_t)(high >> 16) * b) << 16);
    return product + ((uint64_t)high << 32);
}

/* One 68000 instruction. GCC calls __udivsi3 for this, which is slower. If the
   quotient doesn't fit in 16 bits, return the largest value that does. */
static inline uint16_t divide_32x16(uint32_t n, uint16_t d)
{
    if ((uint16_t)(n >> 16) >= d) return 0xffff;
    __asm__("divu.w %1,%0" : "+d" (n) : "d" (d) : "cc");
    return (uint16_t)n;
}

static void multiply_64x64(uint64_t a, uint64_t b, uint64_t *high, uint64_t *low)
{
    uint32_t ah = (uint32_t)(a >> 32), al = (uint32_t)a, bh = (uint32_t)(b >> 32), bl = (uint32_t)b;
    uint32_t h, l, r0, r1, r2, r3;
    multiply_32x32(al, bl, &r1, &r0);
    multiply_32x32(ah, bh, &r3, &r2);
    multiply_32x32(al, bh, &h, &l);
    r1 += l;
    h += r1 < l; /* can't carry: the high half of a product is at most 0xfffffffe */
    r2 += h;
    r3 += r2 < h;
    multiply_32x32(ah, bl, &h, &l);
    r1 += l;
    h += r1 < l;
    r2 += h;
    r3 += r2 < h;
    *high = ((uint64_t)r3 << 32) | r2;
    *low = ((uint64_t)r1 << 32) | r0;
}

#ifdef __cplusplus
extern "C" {
#endif

double __real___adddf3(double, double);
double __real___extendsfdf2(float);
float __real___addsf3(float, float);

/* Double addition and subtraction.
   GCC 8.2.0: adding zero to a negative denormal lost its sign.
   GCC 16.2.0: correct. */
double __wrap___adddf3(double a, double b)
{
    uint64_t x = double_bits(a), y = double_bits(b);
    if (!(y & ~D_SIGN)) {
        if (!(x & ~D_SIGN)) return from_bits(x & y); /* -0 only if both are */
        if ((x & ~D_SIGN) <= D_INFINITY) return a;
    } else if (!(x & ~D_SIGN) && (y & ~D_SIGN) <= D_INFINITY) return b;
    return __real___adddf3(a, b);
}

double __wrap___subdf3(double a, double b)
{
    uint64_t y = double_bits(b);
    if ((y & ~D_SIGN) > D_INFINITY) return __real___adddf3(a, b); /* a NaN keeps its sign */
    return __wrap___adddf3(a, from_bits(y ^ D_SIGN));
}

/* Double multiplication.
   GCC 8.2.0 and 16.2.0: some results were rounded the wrong way, so the last
   bit was wrong, and infinity times a NaN was infinity.
   GCC 8.2.0: negative results that underflow to zero were +0 instead of -0. */
double __wrap___muldf3(double a, double b)
{
    uint64_t x = double_bits(a), y = double_bits(b), sign = (x ^ y) & D_SIGN, high, low;
    uint64_t ax = x & ~D_SIGN, by = y & ~D_SIGN;
    int ex, ey, exponent;
    if (ax > D_INFINITY) return from_bits(x | D_QUIET);
    if (by > D_INFINITY) return from_bits(y | D_QUIET);
    if (ax == D_INFINITY || by == D_INFINITY)
        return from_bits((ax && by) ? (sign | D_INFINITY) : (D_INFINITY | D_QUIET));
    if (!ax || !by) return from_bits(sign);
    ax = unpack_double(ax, &ex);
    by = unpack_double(by, &ey);
    multiply_64x64(ax << 10, by << 11, &high, &low);
    exponent = ex + ey - 0x3ff;
    if (!(high >> 62)) {
        high = (high << 1) | (low >> 63);
        low <<= 1;
        --exponent;
    }
    return pack_double(sign, exponent, high | (low != 0));
}

/* Float multiplication.
   GCC 8.2.0 and 16.2.0: some results were rounded the wrong way.
   GCC 8.2.0: negative results that underflow to zero were +0 instead of -0. */
float __wrap___mulsf3(float a, float b)
{
    uint32_t x = float_bits(a), y = float_bits(b), sign = (x ^ y) & F_SIGN, high, low;
    uint32_t ax = x & ~F_SIGN, by = y & ~F_SIGN;
    int ex, ey, exponent;
    if (ax > F_INFINITY) return float_from_bits(x | F_QUIET);
    if (by > F_INFINITY) return float_from_bits(y | F_QUIET);
    if (ax == F_INFINITY || by == F_INFINITY)
        return float_from_bits((ax && by) ? (sign | F_INFINITY) : (F_INFINITY | F_QUIET));
    if (!ax || !by) return float_from_bits(sign);
    ax = unpack_float(ax, &ex);
    by = unpack_float(by, &ey);
    multiply_32x32(ax << 7, by << 8, &high, &low);
    exponent = ex + ey - 0x7f;
    if (!(high >> 30)) {
        high = (high << 1) | (low >> 31);
        low <<= 1;
        --exponent;
    }
    return pack_float(sign, exponent, high | (low != 0));
}

/* Double division.
   GCC 8.2.0 and 16.2.0: some results were rounded the wrong way.
   GCC 16.2.0: some values divided by zero were a NaN instead of infinity.
   GCC 8.2.0: infinities and zeroes could have the wrong sign. */
double __wrap___divdf3(double a, double b)
{
    uint64_t x = double_bits(a), y = double_bits(b), sign = (x ^ y) & D_SIGN;
    uint64_t ax = x & ~D_SIGN, by = y & ~D_SIGN, quotient;
    uint16_t top, digit;
    int ex, ey, exponent, i;
    if (ax > D_INFINITY) return from_bits(x | D_QUIET);
    if (by > D_INFINITY) return from_bits(y | D_QUIET);
    if ((!ax && !by) || (ax == D_INFINITY && by == D_INFINITY)) return from_bits(D_INFINITY | D_QUIET);
    if (ax == D_INFINITY || !by) return from_bits(sign | D_INFINITY);
    if (!ax || by == D_INFINITY) return from_bits(sign);
    ax = unpack_double(ax, &ex);
    by = unpack_double(by, &ey);
    exponent = ex - ey + 0x3fe;
    if (ax < by) {
        ax <<= 1;
        --exponent;
    }
    /* ax / by is at least 1 and less than 2. Find 64 bits after the binary point,
       16 at a time. Each digit is estimated by dividing the top 32 bits of the
       remainder by the top 16 bits of the divisor. The estimate can be too large,
       by at most 2. The remainder is then negative, and fits in 64 bits. */
    top = (uint16_t)(by >> 37);
    ax -= by;
    for (quotient = 0, i = 4; i; --i) {
        digit = divide_32x16((uint32_t)(ax >> 21), top);
        ax = (ax << 16) - multiply_64x16(by, digit);
        while ((int64_t)ax < 0) {
            --digit;
            ax += by;
        }
        quotient = (quotient << 16) | digit;
    }
    quotient = (UINT64_C(1) << 62) | (quotient >> 2) | (((uint32_t)quotient & 3) != 0);
    return pack_double(sign, exponent, quotient | (ax != 0));
}

/* Float division.
   GCC 8.2.0 and 16.2.0: some results were rounded the wrong way.
   GCC 8.2.0: infinities and zeroes could have the wrong sign. */
float __wrap___divsf3(float a, float b)
{
    uint32_t x = float_bits(a), y = float_bits(b), sign = (x ^ y) & F_SIGN;
    uint32_t ax = x & ~F_SIGN, by = y & ~F_SIGN, quotient = 0;
    int ex, ey, exponent, i;
    if (ax > F_INFINITY) return float_from_bits(x | F_QUIET);
    if (by > F_INFINITY) return float_from_bits(y | F_QUIET);
    if ((!ax && !by) || (ax == F_INFINITY && by == F_INFINITY)) return float_from_bits(F_INFINITY | F_QUIET);
    if (ax == F_INFINITY || !by) return float_from_bits(sign | F_INFINITY);
    if (!ax || by == F_INFINITY) return float_from_bits(sign);
    ax = unpack_float(ax, &ex);
    by = unpack_float(by, &ey);
    exponent = ex - ey + 0x7e;
    if (ax < by) {
        ax <<= 1;
        --exponent;
    }
    for (i = 31; i; --i) {
        quotient <<= 1;
        if (ax >= by) {
            ax -= by;
            quotient |= 1;
        }
        ax <<= 1;
    }
    return pack_float(sign, exponent, quotient | (ax != 0));
}

/* Float addition and subtraction.
   GCC 8.2.0 and 16.2.0: a value plus its negative was -0 if the first value was
   negative. It should be +0.
   GCC 8.2.0: results too large for a float were a NaN instead of infinity, and
   infinities could have the wrong sign. */
float __wrap___addsf3(float a, float b)
{
    uint32_t x = float_bits(a), y = float_bits(b), r;
    uint32_t ax = x & ~F_SIGN, by = y & ~F_SIGN;
    float result;
    if (ax > F_INFINITY) return float_from_bits(x | F_QUIET);
    if (by > F_INFINITY) return float_from_bits(y | F_QUIET);
    if (ax == F_INFINITY) {
        if (by == ax && x != y) return float_from_bits(F_INFINITY | F_QUIET);
        return a;
    }
    if (by == F_INFINITY) return b;
    if ((x ^ y) == F_SIGN) return float_from_bits(0);
    result = __real___addsf3(a, b);
    r = float_bits(result) & ~F_SIGN;
    if (r > F_INFINITY) return float_from_bits((x & F_SIGN) | F_INFINITY); /* both have the same sign */
    return result;
}

float __wrap___subsf3(float a, float b)
{
    return __wrap___addsf3(a, float_from_bits(float_bits(b) ^ F_SIGN));
}

/* Comparisons.
   GCC 8.2.0: < and <= were true for some NaNs.
   GCC 16.2.0: > and >= were true for some NaNs.
   Only != is true if either value is a NaN. Float comparisons are correct in both.

   GCC 15.2 and 16.2.0 also have an optimizer bug this can't correct. It isn't
   specific to the 68000: at -O2, an expression with many comparisons of the same
   two values can be wrong if one is a NaN. -fno-thread-jumps avoids it.

   GCC compares the result of each function with zero using the same operator as
   the source code, so a NaN has to return a value for which that's false. */
static int compare_double(double a, double b, int unordered)
{
    uint64_t x = double_bits(a), y = double_bits(b);
    uint64_t ax = x & ~D_SIGN, by = y & ~D_SIGN;
    if (ax > D_INFINITY || by > D_INFINITY) return unordered;
    if (x == y || !(ax | by)) return 0; /* -0 equals 0 */
    if ((int64_t)(x ^ y) < 0) return ((int64_t)x < 0) ? -1 : 1;
    return ((x < y) != ((int64_t)x < 0)) ? -1 : 1;
}

/* m68k libgcc returns a long, which is the same as an int */
int __wrap___cmpdf2(double a, double b) { return compare_double(a, b, 1); }
int __wrap___eqdf2(double a, double b) { return compare_double(a, b, 1); }
int __wrap___nedf2(double a, double b) { return compare_double(a, b, 1); }
int __wrap___ltdf2(double a, double b) { return compare_double(a, b, 1); }
int __wrap___ledf2(double a, double b) { return compare_double(a, b, 1); }
int __wrap___gtdf2(double a, double b) { return compare_double(a, b, -1); }
int __wrap___gedf2(double a, double b) { return compare_double(a, b, -1); }

/* Float to double.
   GCC 8.2.0: infinities and NaNs became ordinary numbers.
   GCC 16.2.0: correct. */
double __wrap___extendsfdf2(float f)
{
    uint32_t u = float_bits(f);
    uint64_t fraction;
    if ((u & F_INFINITY) != F_INFINITY) return __real___extendsfdf2(f);
    fraction = (uint64_t)(u & F_FRACTION) << 29;
    if (fraction) fraction |= D_QUIET;
    return from_bits(((uint64_t)(u & F_SIGN) << 32) | D_INFINITY | fraction);
}

/* Double to float.
   GCC 8.2.0: values too large for a float became ordinary numbers instead of
   infinity, and so did infinities and NaNs.
   GCC 16.2.0: correct. */
float __wrap___truncdfsf2(double d)
{
    uint64_t u = double_bits(d), magnitude = u & ~D_SIGN;
    uint32_t sign = (uint32_t)(u >> 32) & F_SIGN;
    int exponent;
    if (magnitude > D_INFINITY) {
        uint64_t fraction = magnitude & D_FRACTION;
        return float_from_bits(sign | F_INFINITY | F_QUIET | (uint32_t)(fraction >> 29) |
                               ((fraction & UINT64_C(0x1fffffff)) != 0));
    }
    if (magnitude == D_INFINITY) return float_from_bits(sign | F_INFINITY);
    exponent = (int)((uint32_t)(magnitude >> 32) >> 20);
    if (!exponent) return float_from_bits(sign); /* double denormals are much too small */
    magnitude = (magnitude & D_FRACTION) | D_IMPLICIT;
    return pack_float(sign, exponent - 0x3ff + 0x7f - 1,
                      (uint32_t)(magnitude >> 22) | (((uint32_t)magnitude & UINT32_C(0x3fffff)) != 0));
}

/* fma() and fmaf(): a * b + c, rounded once.
   newlib, as installed with both GCC 8.2.0 and 16.2.0: fma() multiplied, rounded,
   added, and rounded again, so when the product and c nearly cancel there were
   few or no correct bits. fmaf() did its math with doubles and had a similar fault
   in fewer cases.

   The exact product of two doubles fits in 106 bits, so use 128. The result is
   exact apart from a sticky low bit; returns 0 when it's exactly zero. */
static int exact_fma(uint64_t x, uint64_t y, uint64_t z, uint64_t *sign, int *exponent, uint64_t *significand)
{
    uint64_t high, low, zhigh, zlow = 0, psign = (x ^ y) & D_SIGN, zsign = z & D_SIGN;
    int ex, ey, ez, shift;
    x = unpack_double(x & ~D_SIGN, &ex);
    y = unpack_double(y & ~D_SIGN, &ey);
    multiply_64x64(x << 11, y << 11, &high, &low);
    ex += ey - 0x3ff + 1;
    if (!(high >> 63)) {
        high = (high << 1) | (low >> 63);
        low <<= 1;
        --ex;
    }
    if (z & ~D_SIGN) {
        zhigh = unpack_double(z & ~D_SIGN, &ez) << 11;
        shift = ex - ez;
        if (shift < 0 || (!shift && high < zhigh)) { /* make the larger one high:low */
            uint64_t t = high; high = zhigh; zhigh = t;
            zlow = low; low = 0;
            t = psign; psign = zsign; zsign = t;
            ex = ez;
            shift = -shift;
        }
        if (shift >= 64) {
            zlow = shift_right_sticky64(zhigh, shift - 64) | (zlow != 0);
            zhigh = 0;
        } else if (shift) {
            zlow = shift_right_sticky64(zlow, shift) | (zhigh << (64 - shift));
            zhigh >>= shift;
        }
        if (psign == zsign) {
            uint64_t old = high;
            int carry;
            low += zlow;
            carry = low < zlow;
            high += zhigh + carry;
            if (high < old || (carry && high == old)) {
                low = (high << 63) | (low >> 1) | (low & 1);
                high = (high >> 1) | D_SIGN;
                ++ex;
            }
        } else {
            high -= zhigh + (low < zlow);
            low -= zlow;
            if (!(high | low)) return 0;
            while (!(high >> 63)) {
                high = (high << 1) | (low >> 63);
                low <<= 1;
                --ex;
            }
        }
    }
    *sign = psign;
    *exponent = ex - 1;
    *significand = (high >> 1) | (((high & 1) | low) != 0);
    return 1;
}

/* Returns 1 if a, b, and c are finite and neither a nor b is zero. Otherwise, the
   product is exact and adding c to it rounds once. */
static int needs_fma(uint64_t x, uint64_t y, uint64_t z)
{
    x &= ~D_SIGN;
    y &= ~D_SIGN;
    return x && y && x < D_INFINITY && y < D_INFINITY && (z & ~D_SIGN) < D_INFINITY;
}

/* With an infinity or NaN for c, only a NaN or infinite a or b matters, and not
   whether the product overflows. Use 1 for finite values and keep their signs. */
static double special_fma(double a, double b, double c)
{
    uint64_t x = double_bits(a), y = double_bits(b);
    if ((x & ~D_SIGN) && (x & ~D_SIGN) < D_INFINITY) a = from_bits((x & D_SIGN) | UINT64_C(0x3ff0000000000000));
    if ((y & ~D_SIGN) && (y & ~D_SIGN) < D_INFINITY) b = from_bits((y & D_SIGN) | UINT64_C(0x3ff0000000000000));
    return __wrap___adddf3(__wrap___muldf3(a, b), c);
}

double __wrap_fma(double a, double b, double c)
{
    uint64_t x = double_bits(a), y = double_bits(b), z = double_bits(c), sign, significand;
    int exponent;
    if (!needs_fma(x, y, z)) return special_fma(a, b, c);
    if (!exact_fma(x, y, z, &sign, &exponent, &significand)) return from_bits(0);
    return pack_double(sign, exponent, significand);
}

float __wrap_fmaf(float a, float b, float c)
{
    double da = __wrap___extendsfdf2(a), db = __wrap___extendsfdf2(b), dc = __wrap___extendsfdf2(c);
    uint64_t x = double_bits(da), y = double_bits(db), z = double_bits(dc), sign, significand;
    int exponent;
    if (!needs_fma(x, y, z)) return __wrap___truncdfsf2(special_fma(da, db, dc));
    if (!exact_fma(x, y, z, &sign, &exponent, &significand)) return float_from_bits(0);
    return pack_float((uint32_t)(sign >> 32), exponent - 0x3ff + 0x7f,
                      (uint32_t)(significand >> 32) | ((uint32_t)significand != 0));
}
#ifdef __cplusplus
}
#endif
