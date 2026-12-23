#ifndef _BS_REAL_TYPE_H_
#define _BS_REAL_TYPE_H_

#include "common.h"
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

#ifndef INFINITY
#define INFINITY ((float)1e39)
#endif

#ifndef NAN
static inline float fallbackNan(void) {
    volatile float zero = 0.0f;
    return zero / zero;
}
#define NAN (fallbackNan())
#endif

#ifdef NO_ISNAN
#define isnan(x) (x != x)
#endif
#ifdef NO_ISINF
#define isinf(x) ((x) == INFINITY || (x) == -INFINITY)
#endif

#ifdef USE_FLOAT_REALS

typedef float GMLReal;

// With speed favoured (gmlFastTrig, which the platform sets from the player's speed/accuracy choice), GML's sin and
// cos (sin, cos, dsin, dcos, lengthdir_*, an instance's direction into hspeed and vspeed, paths, rotated collision
// boxes) are done in single precision (fast_trig.h, #120): not always musl's last bit, which on the Pocket is
// double maths in software. Accuracy keeps musl's answers, on the Pocket through exact_trig.h: the same bits
// worked out in 32-bit fixed point (tests/exact-trig.c checks every float). The desktop's libm is not musl, so
// there Accuracy calls its own sinf and cosf.
#include <stdbool.h>
#include "fast_trig.h"
extern bool gmlFastTrig;
#ifdef OF_FAST_LOOP
#include "exact_trig.h"
// GML's degree-to-radian conversions as the double expressions gave them, without software doubles.
#define GMLReal_radians(x) exactRadiansf(x)
#define GMLReal_degrees(x) exactDegreesf(x)
#else
#define GMLReal_radians(x) ((x) * (M_PI / 180.0))
#define GMLReal_degrees(x) ((x) * (180.0 / M_PI))
#endif
#if defined(OF_FAST_LOOP) && !defined(OF_PC)
static inline float GMLReal_sinChosen(float x) { return gmlFastTrig ? fastSinf(x) : exactSinf(x); }
static inline float GMLReal_cosChosen(float x) { return gmlFastTrig ? fastCosf(x) : exactCosf(x); }
#else
static inline float GMLReal_sinChosen(float x) { return gmlFastTrig ? fastSinf(x) : sinf(x); }
static inline float GMLReal_cosChosen(float x) { return gmlFastTrig ? fastCosf(x) : cosf(x); }
#endif
#define GMLReal_sin GMLReal_sinChosen
#define GMLReal_cos GMLReal_cosChosen
#define GMLReal_tan tanf
#define GMLReal_acos acosf
#define GMLReal_asin asinf
#define GMLReal_atan atanf
#define GMLReal_atan2 atan2f
#define GMLReal_sqrt sqrtf
#define GMLReal_fabs fabsf
#define GMLReal_fmod fmodf
#define GMLReal_floor floorf
#define GMLReal_ceil ceilf
#define GMLReal_round roundf
#define GMLReal_pow powf
#define GMLReal_log logf
#define GMLReal_log2 log2f
#define GMLReal_log10 log10f
#define GMLReal_fmax fmaxf
#define GMLReal_fmin fminf
#define GMLReal_nextafter nextafterf
#define GMLReal_strtod(str, endptr) strtof(str, endptr)

#else

typedef double GMLReal;

#define GMLReal_sin sin
#define GMLReal_cos cos
#define GMLReal_radians(x) ((x) * (M_PI / 180.0))
#define GMLReal_degrees(x) ((x) * (180.0 / M_PI))
#define GMLReal_tan tan
#define GMLReal_acos acos
#define GMLReal_asin asin
#define GMLReal_atan atan
#define GMLReal_atan2 atan2
#define GMLReal_sqrt sqrt
#define GMLReal_fabs fabs
#define GMLReal_fmod fmod
#define GMLReal_floor floor
#define GMLReal_ceil ceil
#define GMLReal_round round
#define GMLReal_pow pow
#define GMLReal_log log
#define GMLReal_log2 log2
#define GMLReal_log10 log10
#define GMLReal_fmax fmax
#define GMLReal_fmin fmin
#define GMLReal_nextafter nextafter
#define GMLReal_strtod(str, endptr) strtod(str, endptr)

#endif

// Round-half-to-even (banker's rounding).
// While the original runner uses "llrint(double)", we use our own banker's rounding implementation to avoid quirks in specific platforms (like the PlayStation 2) having different llrint rounding implementations.
static inline GMLReal GMLReal_bankersRound(GMLReal v) {
    if (isnan(v) || isinf(v)) return v;
    GMLReal f = GMLReal_floor(v);
    GMLReal frac = v - f;
    if ((GMLReal) 0.5 > frac) return f;
    if (frac > (GMLReal) 0.5) return f + (GMLReal) 1.0;
    // Exactly halfway: round to the even neighbor.
    int64_t fi = (int64_t) f;
    return (fi & 1) == 0 ? f : f + (GMLReal) 1.0;
}

#endif /* _BS_REAL_TYPE_H_ */
