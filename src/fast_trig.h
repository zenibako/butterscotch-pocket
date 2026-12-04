#pragma once

// Single-precision sine and cosine done in single precision (#120).
//
// The Pocket's CPU has a single-precision FPU only. musl's sinf and cosf
// reduce the angle and evaluate in double precision, which there is all
// software: a few microseconds a call. These reduce by pi/2 in three float
// parts (Cody and Waite) and evaluate the Cephes single-precision
// polynomials on [-pi/4, pi/4]. Results are within a couple of units in the
// last place of the true value for |x| up to 8192 radians, but not always
// the same last bit as musl or the host's libm; beyond 8192, and for NaN and
// infinity, the library functions are called as before.
//
// Every operation is written out and contraction into fused multiply-adds is
// turned off, so the desktop build and the device build give the same bits
// (the desktop's sinf otherwise differs from the device's in the last bit).

#include <math.h>

#if defined(__GNUC__) && !defined(__clang__)
#define FAST_TRIG_NO_CONTRACT __attribute__((optimize("fp-contract=off")))
#else
#define FAST_TRIG_NO_CONTRACT
#endif

#define FAST_TRIG_LIMIT 8192.0f

FAST_TRIG_NO_CONTRACT
static inline void fastSinCosf(float x, float* sine, float* cosine)
{
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    if (!(x >= -FAST_TRIG_LIMIT && x <= FAST_TRIG_LIMIT)) {
        *sine = sinf(x);
        *cosine = cosf(x);
        return;
    }
    // k = x / (pi/2) rounded to the nearest integer.
    float scaled = x * 0.636619772367581343f;
    int k = (int) (scaled + (scaled >= 0.0f ? 0.5f : -0.5f));
    float fk = (float) k;
    // pi/2 as 1.5703125 + 4.837512969970703125e-4 + 7.54978995489188216e-8, each exact times fk.
    float r = x - fk * 1.5703125f;
    r = r - fk * 4.837512969970703125e-4f;
    r = r - fk * 7.54978995489188216e-8f;
    float r2 = r * r;
    float s = ((-1.9515295891e-4f * r2 + 8.3321608736e-3f) * r2 - 1.6666654611e-1f) * r2 * r + r;
    float c = ((2.443315711809948e-5f * r2 - 1.388731625493765e-3f) * r2 + 4.166664568298827e-2f) * r2 * r2 - 0.5f * r2 + 1.0f;
    switch (k & 3) {
        case 0: *sine = s; *cosine = c; break;
        case 1: *sine = c; *cosine = -s; break;
        case 2: *sine = -s; *cosine = -c; break;
        default: *sine = -c; *cosine = s; break;
    }
}

static inline float fastSinf(float x)
{
    float s, c;
    fastSinCosf(x, &s, &c);
    return s;
}

static inline float fastCosf(float x)
{
    float s, c;
    fastSinCosf(x, &s, &c);
    return c;
}