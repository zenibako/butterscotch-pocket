#pragma once

// The answers of musl's sinf and cosf, and of the angle conversions around
// them, bit for bit but without software double maths.
//
// The Pocket's CPU has a single-precision FPU only, and musl reduces the
// angle and evaluates its polynomials in double: about 3,400 instructions a
// call. Here the same polynomials are worked out in 32-bit fixed point, in
// about 100. The result is off by less than a known bound, so unless it lies
// that close to the middle between two floats, it rounds to the same float as
// musl's. Where it does lie that close (0.7% of calls), and outside the ranges
// below, the library is called as before.
//
// openfpga/tests/exact-trig.c compares every float with musl's own code.

#include <math.h>
#include <stdint.h>
#include <string.h>

// Called rather than copied into every place that wants a sine: they are long, and the instruction cache is small.
#ifdef __GNUC__
#define EXACT_TRIG_FUNCTION static __attribute__((noinline, unused))
#else
#define EXACT_TRIG_FUNCTION static inline
#endif

static inline uint32_t exactTrigHigh(uint32_t a, uint32_t b) { return (uint32_t) (((uint64_t) a * b) >> 32); }

static inline uint32_t exactTrigBits(float x)
{
    uint32_t bits;
    memcpy(&bits, &x, sizeof(bits));
    return bits;
}

static inline float exactTrigFloat(uint32_t bits)
{
    float x;
    memcpy(&x, &bits, sizeof(x));
    return x;
}

// Rounds m1:m0 (top bit set) to a float's bits, or gives 0 if it is less than
// `below` under or `above` over the middle between two floats. `exponent` is
// the exponent field, less one: the mantissa's top bit adds that one.
static inline uint32_t exactTrigRound(uint32_t m1, uint32_t m0, uint32_t exponent, uint32_t below, uint32_t above)
{
    uint32_t rest = (m1 << 24) | (m0 >> 8); // what the float has no room for
    if (rest - (0x80000000u - below) < below + above) return 0;
    return (exponent << 23) + (m1 >> 8) + (rest >> 31);
}

// Splits |x| into eighths of a turn: |x| = (j + v) * pi/4, with v1:v0 the
// fraction v, or 1 - v for odd j. For bits from 2^-9 up to 131072.0f.
#define EXACT_TRIG_FROM 0x3b000000u
#define EXACT_TRIG_TO 0x48000000u
static inline uint32_t exactTrigReduce(uint32_t absBits, uint32_t* v1, uint32_t* v0)
{
    uint32_t mantissa = (absBits << 8) | 0x80000000u;
    int32_t shift = (int32_t) (absBits >> 23) - 125;
    if (shift < 1) { // below 0.5: at most eight bits go, all of them zero
        mantissa >>= 1 - shift;
        shift = 1;
    }
    // 2/pi in 64 bits
    uint64_t turns = (uint64_t) mantissa * 0xa2f9836eu + exactTrigHigh(mantissa, 0x4e44152au);
    uint32_t t1 = (uint32_t) (turns >> 32), t0 = (uint32_t) turns;
    uint32_t j = t1 >> (32 - shift);
    uint32_t mirror = 0u - (j & 1u);
    *v1 = ((t1 << shift) | (t0 >> (32 - shift))) ^ mirror;
    *v0 = (t0 << shift) ^ mirror;
    return j;
}

// The bits of sin(v * pi/4), or 0 if too close to call. musl's S1 to S4,
// scaled from the angle to v (0.35 fixed point).
static inline uint32_t exactTrigSine(uint32_t v1, uint32_t v0)
{
    if (v1 < 0x00100000u) return 0; // too few bits left after the reduction
    uint32_t w = exactTrigHigh(v1, v1);
    uint32_t q = 0xa55de72du - exactTrigHigh(w, 0x0519aef1u - exactTrigHigh(w, 0x00132cb2u - exactTrigHigh(w, 0x0000297du)));
    uint32_t z = exactTrigHigh(w, q);
    // sin / v = pi/4 - z, then times v
    uint32_t k0 = 0x2168c235u - (z << 29);
    uint32_t k1 = 0xc90fdaa2u - (z >> 3) - (k0 > 0x2168c235u);
    uint64_t r = (uint64_t) v1 * k1 + exactTrigHigh(v1, k0) + exactTrigHigh(v0, k1);
    uint32_t r1 = (uint32_t) (r >> 32), r0 = (uint32_t) r;
    // Leading zeros from the exponent of r1 as a float (the CPU has no clz),
    // its second bit cleared so that rounding cannot carry into the next one.
    uint32_t zeros = 158u - (exactTrigBits((float) (r1 & ~(r1 >> 1))) >> 23);
    return exactTrigRound((r1 << zeros) | ((r0 >> 1) >> (31u - zeros)), r0 << zeros, 125u - zeros, 0x00360000u, 0x00760000u);
}

// The bits of cos(v * pi/4), or 0 if too close to call. musl's C0 to C3 (0.33 fixed point).
static inline uint32_t exactTrigCosine(uint32_t v1)
{
    uint32_t w = exactTrigHigh(v1, v1);
    uint32_t q = 0x9de9e63fu - exactTrigHigh(w, 0x081e0ef6u - exactTrigHigh(w, 0x002ab8cdu - exactTrigHigh(w, 0x0000767eu)));
    uint32_t z = exactTrigHigh(w, q);
    return exactTrigRound(~(z >> 1), ~(z << 31), 125u, 0x01100000u, 0x01900000u); // 1 - z
}

EXACT_TRIG_FUNCTION float exactSinf(float x)
{
    uint32_t bits = exactTrigBits(x), absBits = bits & 0x7fffffffu, v1, v0;
    if (absBits - EXACT_TRIG_FROM >= EXACT_TRIG_TO - EXACT_TRIG_FROM) return sinf(x);
    uint32_t j = exactTrigReduce(absBits, &v1, &v0);
    uint32_t result = ((j + 1u) & 2u) ? exactTrigCosine(v1) : exactTrigSine(v1, v0);
    if (result == 0) return sinf(x);
    return exactTrigFloat(result | ((bits ^ (j << 29)) & 0x80000000u));
}

EXACT_TRIG_FUNCTION float exactCosf(float x)
{
    uint32_t absBits = exactTrigBits(x) & 0x7fffffffu, v1, v0;
    if (absBits - EXACT_TRIG_FROM >= EXACT_TRIG_TO - EXACT_TRIG_FROM) return cosf(x);
    uint32_t j = exactTrigReduce(absBits, &v1, &v0);
    uint32_t result = ((j + 1u) & 2u) ? exactTrigSine(v1, v0) : exactTrigCosine(v1);
    if (result == 0) return cosf(x);
    return exactTrigFloat(result | (((j + 2u) << 29) & 0x80000000u));
}

// Both at once, for one reduction.
EXACT_TRIG_FUNCTION void exactSinCosf(float x, float* sine, float* cosine)
{
    uint32_t bits = exactTrigBits(x), absBits = bits & 0x7fffffffu, v1, v0;
    if (absBits - EXACT_TRIG_FROM >= EXACT_TRIG_TO - EXACT_TRIG_FROM) {
        *sine = sinf(x);
        *cosine = cosf(x);
        return;
    }
    uint32_t j = exactTrigReduce(absBits, &v1, &v0);
    uint32_t s = exactTrigSine(v1, v0), c = exactTrigCosine(v1);
    if ((j + 1u) & 2u) {
        uint32_t swap = s;
        s = c;
        c = swap;
    }
    *sine = s ? exactTrigFloat(s | ((bits ^ (j << 29)) & 0x80000000u)) : sinf(x);
    *cosine = c ? exactTrigFloat(c | (((j + 2u) << 29) & 0x80000000u)) : cosf(x);
}

// x times c1:c0 * 2^(exponent - 63), as rounding the product in double and
// then to float gives it, or 0 if too close to call or out of range.
static inline uint32_t exactTrigScale(uint32_t bits, uint32_t c1, uint32_t c0, int32_t exponent)
{
    uint32_t absBits = bits & 0x7fffffffu;
    if (absBits - 0x10000000u >= 0x60000000u) return 0; // 2^-95 to 2^97: no underflow or overflow to look after
    uint32_t mantissa = (absBits << 8) | 0x80000000u;
    uint64_t product = (uint64_t) mantissa * c1 + exactTrigHigh(mantissa, c0);
    uint32_t p1 = (uint32_t) (product >> 32), p0 = (uint32_t) product;
    exponent += (int32_t) (absBits >> 23);
    if (!(p1 >> 31)) {
        p1 = (p1 << 1) | (p0 >> 31);
        p0 <<= 1;
        exponent--;
    }
    uint32_t result = exactTrigRound(p1, p0, (uint32_t) exponent, 256u, 256u);
    return result ? result | (bits & 0x80000000u) : 0;
}

// (float) (degrees * (M_PI / 180.0)), and (float) (degrees * M_PI / 180.0): no float tells the two apart.
EXACT_TRIG_FUNCTION float exactRadiansf(float degrees)
{
    uint32_t bits = exactTrigBits(degrees);
    if ((bits << 1) == 0) return degrees;
    uint32_t result = exactTrigScale(bits, 0x8efa3512u, 0x94e9c8aeu, -6);
    return result ? exactTrigFloat(result) : (float) (degrees * (3.14159265358979323846 / 180.0));
}

// (float) (radians * (180.0 / M_PI)), and (float) (180.0 * radians / M_PI), likewise.
EXACT_TRIG_FUNCTION float exactDegreesf(float radians)
{
    uint32_t bits = exactTrigBits(radians);
    if ((bits << 1) == 0) return radians;
    uint32_t result = exactTrigScale(bits, 0xe52ee0d3u, 0x1e0fbdc3u, 5);
    return result ? exactTrigFloat(result) : (float) (radians * (180.0 / 3.14159265358979323846));
}

// clampFloat of utils.h for floats: x cut to six decimals.
static inline float exactClampFloat(float x)
{
    uint32_t bits = exactTrigBits(x), absBits = bits & 0x7fffffffu;
    if (absBits < 0x35800000u) return 0.0f; // below 2^-20, a millionth is more
    if (absBits >= 0x45000000u) return (float) ((int64_t) (x * 1000000.0)) / 1000000.0f; // 2048 and up
    // 1000000 * 2^12, so that the high half is the product less 12 bits
    uint32_t millionths = exactTrigHigh((absBits << 8) | 0x80000000u, 0xf4240000u) >> (138u - (absBits >> 23));
    return (float) ((bits >> 31) ? -(int32_t) millionths : (int32_t) millionths) / 1000000.0f;
}
