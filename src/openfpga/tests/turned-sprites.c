/* Turned sprites (swrDrawTurnedSprite) against the general loop, which works out every pixel of the turned rectangle and
 * is what a texture that may change still gets. Made-up shapes, sizes, angles, pivots, tints, opacities and blend modes,
 * partly off the target and over what earlier draws left. Every pixel must agree and every changed one be marked. The
 * whole numbers the texels are followed in are held against the sum they stand in for as well. No game data. */
#include "sw/sw_drawing.c"
#include <math.h>
#include <stdio.h>

enum { MAX_W = 640, MAX_H = 480, PAGE_W = 300, PAGE_H = 200 };

static uint32_t seed = 175;
static int below(int limit)
{
    seed = seed * 1103515245u + 12345u;
    return (int) ((seed >> 16) % (unsigned) limit);
}
static float fraction(void) { return (float) below(4096) / 4096.0f; }

static uintpixel_t pixels[PAGE_W * PAGE_H], drawn[MAX_W * MAX_H], expected[MAX_W * MAX_H], under[MAX_W * MAX_H];

typedef struct { int x, y, w, h; } Rect;

/* One sprite's texels: a shape of one of the kinds the games have, in flat colours or many. What is transparent has no
 * colour in most of them, and some in others. */
static void makeShape(Rect s)
{
    int kind = below(9), hue = below(3);
    bool blank = below(4) != 0;
    uintpixel_t color = (uintpixel_t) (0x8000 | below(32768));
    float mx = (float) s.w / 2.0f, my = (float) s.h / 2.0f;
    for (int y = 0; y < s.h; y++) for (int x = 0; x < s.w; x++) {
        float ax = ((float) x + 0.5f - mx) / mx, ay = ((float) y + 0.5f - my) / my;
        bool in = false;
        switch (kind) {
        case 0: in = true; break;                                                        /* a box */
        case 1: in = ax * ax + ay * ay <= 1.0f; break;                                   /* a ball */
        case 2: in = fabsf(ax) + fabsf(ay) <= 1.0f; break;                               /* a diamond */
        case 3: in = ax * ax + ay * ay <= 1.0f && ax * ax + ay * ay > 0.6f; break;       /* a ring */
        case 4: in = fabsf(ay) < 0.15f || (ax < -0.6f && y % 5 < 2); break;              /* a trident */
        case 5: in = below(4) == 0; break;                                               /* specks */
        case 6: in = below(400) == 0; break;                                             /* a few of them, or none */
        case 7: in = fabsf(ax - ay) < 0.2f; break;                                       /* a line across */
        default: in = ax > -0.5f && ax < 0.3f && ay > 0.1f && ay < 0.6f; break;          /* a box in a corner of it */
        }
        if (hue == 2 || (hue == 1 && below(6) == 0)) color = (uintpixel_t) (0x8000 | below(32768));
        pixels[(s.y + y) * PAGE_W + s.x + x] = in ? color : blank || below(2) ? 0 : (uintpixel_t) below(32768);
    }
}

static float anyAngle(void)
{
    static const float near[] = { 0.0f, 0.001f, -0.001f, 0.01f, 0.25f, -0.25f, 0.5f };
    switch (below(6)) {
    case 0: return (float) (below(720) - 360);
    case 1: return (float) (45 * (below(17) - 8)) + near[below(7)];
    case 2: return (float) (30 * (below(25) - 12)) + near[below(7)];
    case 3: return 0.3f * (float) below(4000);
    default: return (fraction() + (float) below(720)) - 360.0f;
    }
}

static float anyPivot(int size)
{
    switch (below(8)) {
    case 0: return 0.0f;
    case 1: return (float) below(size + 1);
    case 2: case 3: return (float) below(2 * size + 1) * 0.5f;
    case 4: return ((float) below(3) - 1.0f) * 900.0f * fraction();
    default: return fraction() * (float) size;
    }
}

int main(int argc, char** argv)
{
    int draws = argc > 1 ? atoi(argv[1]) : 100000;
    unsigned fast = 0, mirrored = 0, jumping = 0, nowhere = 0, plain = 0, touched = 0;
    float furthest = 0.0f;
    SWRenderer swr = {0};
    SWDirtyBuffer dirty = {0};
    SWTexture still = { .buffer = pixels, .width = PAGE_W, .height = PAGE_H, .immutable = true };
    SWTexture changing = { .buffer = pixels, .width = PAGE_W, .height = PAGE_H };
    Rect sprites[4];
    int width = 320, height = 240;
    size_t bytes = 0;
    for (int n = 0; n < draws; n++) {
        if (n % 200 == 0) {
            /* A new page and a new target. What was kept of the old page must not be used again, even where a sprite's place is the same. */
            swrFreeRotatedRasters(&still);
            for (int i = 0; i < 4; i++) {
                int longest = below(3) == 0 ? 180 : 40;
                if (n == 0 || below(3) != 0) {
                    bool large = below(40) == 0; /* more texels than gaps are worked out for */
                    sprites[i].w = large ? 190 : 1 + below(longest); sprites[i].h = large ? 180 : 1 + below(longest);
                    sprites[i].x = below(PAGE_W + 1 - sprites[i].w); sprites[i].y = below(PAGE_H + 1 - sprites[i].h);
                }
                makeShape(sprites[i]);
            }
            width = below(8) == 0 ? 640 : 160 + below(200); height = width == 640 ? 480 : 120 + below(160);
            swr.fbPitch = (uint16_t) width; swr.width = swr.mainWidth = (uint16_t) width; swr.height = swr.mainHeight = (uint16_t) height;
            bool part = below(3) == 0;
            swr.portX = part ? below(width / 4) : 0; swr.portY = part ? below(height / 4) : 0;
            swr.portW = width - swr.portX - (part ? below(width / 4) : 0); swr.portH = height - swr.portY - (part ? below(height / 4) : 0);
            swr.maxX = swr.portX + swr.portW; swr.maxY = swr.portY + swr.portH;
            bytes = (size_t) width * height * sizeof(uintpixel_t);
            bool flat = below(2);
            uintpixel_t ground = (uintpixel_t) (below(2) ? 0x8000 : 0x8000 | below(32768));
            for (int i = 0; i < width * height; i++) drawn[i] = flat ? ground : (uintpixel_t) (0x8000 | below(32768));
            memcpy(expected, drawn, bytes);
        }
        Rect s = sprites[below(4)];
        if (below(4) == 0) { /* a part of it, cut off on one side or on two */
            int cutX = below(2) ? 0 : below(s.w), cutY = below(2) ? 0 : below(s.h);
            s.w -= cutX; s.h -= cutY;
            if (below(2)) { s.x += cutX; s.y += cutY; }
        }
        float scaleX = below(3) ? 1.0f + (float) below(3) : 0.05f + 4.0f * fraction() * fraction();
        float scaleY = below(3) ? scaleX : 0.05f + 4.0f * fraction();
        int w = swrCeiling((float) s.w * scaleX), h = swrCeiling((float) s.h * scaleY);
        float pivotX = anyPivot(w), pivotY = anyPivot(h), angle = anyAngle();
        /* The middle of it somewhere on the target or not far off, wherever the point it turns about is. */
        float turn = angle * 0.0174532925f, midX = (float) w * 0.5f - pivotX, midY = (float) h * 0.5f - pivotY;
        int x = below(width + 40) - 20 - (int) (cosf(turn) * midX + sinf(turn) * midY + pivotX);
        int y = below(height + 40) - 20 - (int) (cosf(turn) * midY - sinf(turn) * midX + pivotY);
        if (below(4) == 0) w = -w;
        if (below(4) == 0) h = -h;
        uintpixel_t color = (uintpixel_t) (below(2) ? 0xffff : below(3) == 0 ? 0xc210 : 0x8000 | below(32768));
        int alpha = below(2) ? 256 : below(4) == 0 ? below(3) * 125 + 3 + below(2) : below(257);
        swr.blendMode = below(6) ? bm_normal : below(2) ? bm_add : bm_subtract;

        memcpy(under, drawn, bytes);
        memset(&dirty, 0, sizeof(dirty));
        dirty.width = width; dirty.height = height;
        swr.dirtyMark = &dirty;
        swr.fb = swr.mainFb = drawn;
        swrDrawSpriteRotatedInternal(&swr.base, x, y, w, h, &still, s.x, s.y, s.w, s.h, color, alpha, angle, pivotX, pivotY, NULL, false);
        swr.dirtyMark = NULL;
        swr.fb = swr.mainFb = expected;
        swrDrawSpriteRotatedInternal(&swr.base, x, y, w, h, &changing, s.x, s.y, s.w, s.h, color, alpha, angle, pivotX, pivotY, NULL, false);
        if (memcmp(drawn, expected, bytes) != 0) {
            int at = 0;
            while (drawn[at] == expected[at]) at++;
            fprintf(stderr, "FAIL: draw %d, pixel %d,%d is %04x and should be %04x (%dx%d texels at %dx%d, angle %.9g, pivot %.9g,%.9g, at %d,%d, tint %04x, alpha %d, mode %d)\n",
                    n, at % width, at / width, drawn[at], expected[at], s.w, s.h, w, h, (double) angle, (double) pivotX, (double) pivotY, x, y, color, alpha, swr.blendMode);
            return 1;
        }
        bool changed = false;
        for (int row = 0; row < height; row++) {
            if (memcmp(&drawn[row * width], &under[row * width], (size_t) width * sizeof(uintpixel_t)) == 0) continue;
            changed = true;
            for (int col = 0; col < width; col++) {
                if (drawn[row * width + col] == under[row * width + col]) continue;
                if (!(dirty.rows[row >> SWR_DIRTY_TILE_H_SHIFT] & 1u << (col >> SWR_DIRTY_TILE_W_SHIFT))) {
                    fprintf(stderr, "FAIL: draw %d changed pixel %d,%d and did not mark it\n", n, col, row);
                    return 1;
                }
            }
        }
        touched += changed;

        /* How far the whole numbers stray from the sum, as a share of what is allowed for. */
        static SWTurnedDraw t;
        bool flipX = w < 0, flipY = h < 0;
        if (flipX) { w = -w; x -= w; pivotX = (float) w - pivotX; }
        if (flipY) { h = -h; y -= h; pivotY = (float) h - pivotY; }
        SWTurnedUse use = swrPrepareTurned(&swr, &t, x, y, w, h, &still, s.x, s.y, s.w, s.h, flipX, flipY, color, alpha, swrSpriteRotation(&swr, angle), pivotX, pivotY);
        jumping += use == SWR_TURNED_DRAW && still.turnedOutlines->gaps != NULL;
        fast += use == SWR_TURNED_DRAW; nowhere += use == SWR_TURNED_NOTHING; plain += use == SWR_TURNED_UNFIT;
        mirrored += use == SWR_TURNED_DRAW && (flipX || flipY);
        if (use != SWR_TURNED_DRAW || n % 4 != 0) continue;
        float near = (float) (((1u << SWR_TURNED_BITS) - t.lines) / 2);
        for (int i = t.first; i < t.rows; i++)
            for (int col = swrMax(t.row[i].from, swr.portX); col < swrMin(t.row[i].to, swr.portX + swr.portW); col++) {
                float u, v;
                swrTurnedPlace(&t, col, t.top + i, &u, &v);
                uint32_t atU = t.firstU + (uint32_t) (i - t.first) * t.downU + (uint32_t) col * t.acrossU - (uint32_t) near;
                uint32_t atV = t.firstV + (uint32_t) (i - t.first) * t.downV + (uint32_t) col * t.acrossV - (uint32_t) near;
                u *= t.scaleX; v *= t.scaleY;
                double wantU = flipX ? (double) s.w - (double) u : (double) u, wantV = flipY ? (double) s.h - (double) v : (double) v;
                float offU = fabsf((float) ((double) (int32_t) atU - wantU * (1 << SWR_TURNED_BITS))) / near;
                float offV = fabsf((float) ((double) (int32_t) atV - wantV * (1 << SWR_TURNED_BITS))) / near;
                furthest = fmaxf(furthest, fmaxf(offU, offV));
            }
    }
    if (changing.turnedOutlines != NULL) { fprintf(stderr, "FAIL: a texture that may change was drawn the new way\n"); return 1; }
    if (furthest > 0.9f) { fprintf(stderr, "FAIL: the whole numbers stray from the sum by %.3f of what is allowed for\n", (double) furthest); return 1; }
    swrFreeRotatedRasters(&still);
    printf("turned sprites: %d draws agree, %u of them the new way (%u mirrored, %u passing over gaps), %u nowhere on the target, %u the general way, %u changed something, whole numbers off by %.3f of the margin at most\n",
           draws, fast, mirrored, jumping, nowhere, plain, touched, (double) furthest);
    return 0;
}
