/* Accuracy's sin/cos cache (runner.c, real_type.h) must answer exactly as
 * musl's sinf/cosf, bit for bit, for every argument it has seen or not, -0,
 * NaNs, infinities and colliding slots included; Speed's fastSinf/fastCosf
 * must be untouched by it, before and after a switch either way. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "../../real_type.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

static uint32_t bitsOf(float f) { uint32_t b; memcpy(&b, &f, sizeof(b)); return b; }
static float fromBits(uint32_t b) { float f; memcpy(&f, &b, sizeof(f)); return f; }
static unsigned checks;
/* Through pointers, so the compiler cannot fuse a sinf and a cosf of the same x into one sincos (on macOS its
 * __sincosf_stret can differ from sinf in the last bit; musl's sincosf shares sinf's and cosf's kernels). */
static float (*volatile refSin)(float) = sinf;
static float (*volatile refCos)(float) = cosf;
static void check(float x) {
    gmlFastTrig = false;
    for (int pass = 0; pass < 2; ++pass) { /* a miss, then (usually) a hit */
        gmlFastTrig = false;
        if (x == x) { /* a NaN is answered inline, as before the cache */
            assert(bitsOf(GMLReal_sin(x)) == bitsOf(refSin(x)));
            assert(bitsOf(GMLReal_cos(x)) == bitsOf(refCos(x)));
        } else {
            assert(GMLReal_sin(x) != GMLReal_sin(x) && GMLReal_cos(x) != GMLReal_cos(x));
        }
        gmlFastTrig = true;
        assert(bitsOf(GMLReal_sin(x)) == bitsOf(fastSinf(x)));
        assert(bitsOf(GMLReal_cos(x)) == bitsOf(fastCosf(x)));
        checks += 4;
    }
}
int main(void) {
    const uint32_t special[] = {0x00000000u, 0x80000000u, 0x7fc00000u, 0xffc00000u, 0x7fc00001u, 0x7f800001u,
                                0x7f800000u, 0xff800000u, 0x00000001u, 0x80000001u, 0x3f800000u, 0x40490fdbu};
    for (size_t i = 0; i < sizeof(special) / sizeof(special[0]); ++i) check(fromBits(special[i]));
    /* the cold +0 key in both tables first, then everything again after it was overwritten */
    uint32_t seed = 7;
    for (int i = 0; i < 300000; ++i) {
        seed = seed * 1664525u + 1013904223u;
        float x = (i & 1) ? fromBits(seed) : (float)(int32_t)(seed >> 8) / 256.0f;
        check(x);
        if ((i & 1023) == 0) for (size_t k = 0; k < sizeof(special) / sizeof(special[0]); ++k) check(fromBits(special[k]));
    }
    /* a room's repeated arguments, as Waterfall's water asks them */
    for (int frame = 0; frame < 50; ++frame) for (int k = 0; k < 600; ++k) check((float)k / 7.0f + (float)frame);
    printf("PASS: %u trig cache answers match sinf/cosf and fastSinf/fastCosf bit for bit\n", checks);
    return 0;
}
