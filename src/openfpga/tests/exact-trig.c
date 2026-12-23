/* Asset-free check of exact_trig.h: its sine, cosine, angle conversions and
 * clampFloat must give the very bits of musl's code and of the double
 * expressions they stand in for.
 *
 *   exact-trig          every 251st float, about a second
 *   exact-trig all      all 4,294,967,296 of them, a minute or two
 *
 * The desktop's sinf is not musl's, so musl's own is below. */
#include <float.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* musl 1.2.5, src/math/__sindf.c, __cosdf.c, __rem_pio2f.c, sinf.c and
 * cosf.c, for |x| below 2^28 * pi/2 (exact_trig.h itself stops at 131072).
 * origin: FreeBSD /usr/src/lib/msun/src/k_sinf.c, k_cosf.c, e_rem_pio2f.c,
 * s_sinf.c, s_cosf.c
 * Conversion to float by Ian Lance Taylor, Cygnus Support, ian@cygnus.com.
 * Debugged and optimized by Bruce D. Evans.
 * ====================================================
 * Copyright (C) 1993 by Sun Microsystems, Inc. All rights reserved.
 *
 * Developed at SunPro, a Sun Microsystems, Inc. business.
 * Permission to use, copy, modify, and distribute this
 * software is freely granted, provided that this notice
 * is preserved.
 * ==================================================== */
#if FLT_EVAL_METHOD != 0
#error "musl's double_t is double on the Pocket: build this where it is too"
#endif
#ifdef __clang__
#pragma clang fp contract(off)
#endif
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("fp-contract=off")
#endif

#define PI_2 1.57079632679489661923

static float muslSineKernel(double x)
{
    static const double S1 = -0x15555554cbac77.0p-55, S2 = 0x111110896efbb2.0p-59,
                        S3 = -0x1a00f9e2cae774.0p-65, S4 = 0x16cd878c3b46a7.0p-71;
    double z = x*x, w = z*z, r = S3 + z*S4, s = z*x;
    return (x + s*(S1 + z*S2)) + s*w*r;
}

static float muslCosineKernel(double x)
{
    static const double C0 = -0x1ffffffd0c5e81.0p-54, C1 = 0x155553e1053a42.0p-57,
                        C2 = -0x16c087e80f1e27.0p-62, C3 = 0x199342e0ee5069.0p-68;
    double z = x*x, w = z*z, r = C2 + z*C3;
    return ((1.0 + z*C0) + w*C1) + (w*z)*r;
}

static int muslReduce(float x, double* y)
{
    static const double toint = 1.5/DBL_EPSILON, pio4 = 0x1.921fb6p-1, invpio2 = 6.36619772367581382433e-01,
                        pio2_1 = 1.57079631090164184570e+00, pio2_1t = 1.58932547735281966916e-08;
    double fn = (double) x*invpio2 + toint - toint;
    int n = (int32_t) fn;
    *y = x - fn*pio2_1 - fn*pio2_1t;
    if (*y < -pio4) {
        n--;
        fn--;
        *y = x - fn*pio2_1 - fn*pio2_1t;
    } else if (*y > pio4) {
        n++;
        fn++;
        *y = x - fn*pio2_1 - fn*pio2_1t;
    }
    return n;
}

static float muslSinf(float x)
{
    double y;
    uint32_t ix;
    memcpy(&ix, &x, 4);
    int sign = ix >> 31;
    ix &= 0x7fffffff;
    if (ix <= 0x3f490fda) return ix < 0x39800000 ? x : muslSineKernel(x);
    if (ix <= 0x407b53d1) {
        if (ix <= 0x4016cbe3) return sign ? -muslCosineKernel(x + 1*PI_2) : muslCosineKernel(x - 1*PI_2);
        return muslSineKernel(sign ? -(x + 2*PI_2) : -(x - 2*PI_2));
    }
    if (ix <= 0x40e231d5) {
        if (ix <= 0x40afeddf) return sign ? muslCosineKernel(x + 3*PI_2) : -muslCosineKernel(x - 3*PI_2);
        return muslSineKernel(sign ? x + 4*PI_2 : x - 4*PI_2);
    }
    if (ix >= 0x7f800000) return x - x;
    switch (muslReduce(x, &y) & 3) {
    case 0: return muslSineKernel(y);
    case 1: return muslCosineKernel(y);
    case 2: return muslSineKernel(-y);
    default: return -muslCosineKernel(y);
    }
}

static float muslCosf(float x)
{
    double y;
    uint32_t ix;
    memcpy(&ix, &x, 4);
    int sign = ix >> 31;
    ix &= 0x7fffffff;
    if (ix <= 0x3f490fda) return ix < 0x39800000 ? 1.0f : muslCosineKernel(x);
    if (ix <= 0x407b53d1) {
        if (ix > 0x4016cbe3) return -muslCosineKernel(sign ? x + 2*PI_2 : x - 2*PI_2);
        return muslSineKernel(sign ? x + 1*PI_2 : 1*PI_2 - x);
    }
    if (ix <= 0x40e231d5) {
        if (ix > 0x40afeddf) return muslCosineKernel(sign ? x + 4*PI_2 : x - 4*PI_2);
        return muslSineKernel(sign ? -x - 3*PI_2 : x - 3*PI_2);
    }
    if (ix >= 0x7f800000) return x - x;
    switch (muslReduce(x, &y) & 3) {
    case 0: return muslCosineKernel(y);
    case 1: return muslSineKernel(-y);
    case 2: return -muslCosineKernel(y);
    default: return muslSineKernel(y);
    }
}

/* exact_trig.h's calls into the library, answered by musl and counted. */
static unsigned long long libraryCalls;
static float countedSinf(float x) { libraryCalls++; return muslSinf(x); }
static float countedCosf(float x) { libraryCalls++; return muslCosf(x); }
#define sinf countedSinf
#define cosf countedCosf
#include "../../exact_trig.h"
#undef sinf
#undef cosf

#define PI 3.14159265358979323846

static unsigned long long failures;

static void same(const char* what, uint32_t x, float value, float reference)
{
    if (exactTrigBits(value) == exactTrigBits(reference) || (value != value && reference != reference)) return;
    if (failures++ < 10) printf("%s of %08x: %08x, not %08x\n", what, x, exactTrigBits(value), exactTrigBits(reference));
}

int main(int argc, char** argv)
{
    uint32_t step = argc > 1 && !strcmp(argv[1], "all") ? 1u : 251u;
    unsigned long long checked = 0, trigCalls = 0, trigLibrary = 0;
    for (uint64_t i = 0; i <= 0xffffffffu; i += step) {
        uint32_t bits = (uint32_t) i, absBits = bits & 0x7fffffffu;
        float x = exactTrigFloat(bits), s, c;
        if (absBits < 0x4dc90fdbu || absBits >= 0x7f800000u) { /* musl's code for larger angles is not here */
            unsigned long long before = libraryCalls;
            float sine = muslSinf(x), cosine = muslCosf(x);
            same("exactSinf", bits, exactSinf(x), sine);
            same("exactCosf", bits, exactCosf(x), cosine);
            if (absBits - EXACT_TRIG_FROM < EXACT_TRIG_TO - EXACT_TRIG_FROM) {
                trigCalls += 2;
                trigLibrary += libraryCalls - before;
            }
            exactSinCosf(x, &s, &c);
            same("exactSinCosf's sine", bits, s, sine);
            same("exactSinCosf's cosine", bits, c, cosine);
        }
        same("exactRadiansf", bits, exactRadiansf(x), (float) (x * (PI / 180.0)));
        same("exactRadiansf, divided", bits, exactRadiansf(x), (float) (x * PI / 180.0));
        same("exactDegreesf", bits, exactDegreesf(x), (float) (x * (180.0 / PI)));
        same("exactDegreesf, divided", bits, exactDegreesf(x), (float) (180.0 * x / PI));
        if (absBits < 0x5f000000u) /* beyond that the cast has no defined result */
            same("exactClampFloat", bits, exactClampFloat(x), (float) ((float) (int64_t) (x * 1000000.0) / 1000000.0));
        checked++;
    }
    /* The point of it all: hardly any call may end up in the library. */
    if (trigLibrary * 100 > trigCalls) {
        printf("%llu of %llu calls in range went to the library\n", trigLibrary, trigCalls);
        failures++;
    }
    printf("exact trig: %llu floats, %llu failures, %.2f%% of calls in range to the library\n",
           checked, failures, 100.0 * (double) trigLibrary / (double) trigCalls);
    return failures ? 1 : 0;
}
