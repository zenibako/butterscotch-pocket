#include <stdlib.h>
#include <limits.h>
#include <float.h>
#ifdef OF_PC
#include <stdio.h>
#endif
#include "sw_renderer_private.h"
#include "sw_call_notes.h"

// ==== Internal functions ====

static void swrDrawTriangleTransformed(Renderer* renderer, float x1, float y1, float x2, float y2, float x3, float y3, uintpixel_t color1, uintpixel_t color2, uintpixel_t color3, int alpha);

FORCE_INLINE void swrPlotPixel_(Renderer* renderer, int x, int y, uintpixel_t color, int blendmode, int alpha)
{
    SWRenderer* swr = (SWRenderer*) renderer;
    
    if (x < swr->portX || y < swr->portY) return;
    if (x >= swr->maxX || y >= swr->maxY) return;
    
    swrDirtyRow(swr, y, x, x + 1);
    alphaBlend(&swr->fb[y * swr->fbPitch + x], color, blendmode, alpha);
}

// See the minification path in swrDrawSpriteInternal. Off by default; the
// platform turns it on when it renders a room below its native resolution.
bool swrSmoothMinify = false;

// Mirrored layers (see swrMirrorFlush).
bool swrMirrorMerge = true;

// See sw_drawing.h.
bool swrSkipFrame = false;

// Trades accuracy for speed where the two can be told apart only by looking
// closely: sprite draws at 8/256 opacity or less (the outer passes of glowing
// text) are left out, and a layered backdrop keeps every other pair of its parts
// (see SWRenderer_drawSpritePart). The platform sets it from the player's speed/accuracy choice.
bool swrFavorSpeed = false;

// What draws make at its first use, by sort (see SwrMade).
uint64_t (*swrMadeClock)(void) = NULL;
SwrMade swrMade;
static uint64_t swrMadeInner; // the time of what was made inside the one being timed

SwrMadeMark swrMadeBegin(void)
{
    SwrMadeMark mark = { 0, swrMadeInner };
    if (swrMadeClock == NULL) return mark;
    swrMadeInner = 0;
    mark.start = swrMadeClock();
    return mark;
}

void swrMadeEnd(SwrMadeMark mark, SwrMadeSort sort)
{
    if (mark.start == 0) return;
    uint64_t span = swrMadeClock() - mark.start;
    swrMade.count[sort]++;
    swrMade.nanos[sort] += span - swrMadeInner;
    swrMadeInner = mark.inner + span;
}

// Half-size copies. Drawing a texture at half size with swrSmoothMinify set
// averages the opaque texels of each 2x2 block and blends the result by how
// many of the four there were, for every pixel of every such draw. A texture
// that is never written to can have that worked out once: its half-size copy
// holds each block's average, and where some blocks are only partly opaque
// (the edge of small text, a thin line) a second array holds their coverage,
// 0..4. A draw from the copy then gives, texel for texel, what the averaging
// draw would have.
//
// The blocks start where the draw's source rectangle starts, which for a
// tileset with a one-texel border around each tile is an odd position. So a
// copy is made for one phase (0 or 1 each way); a draw at the other phase
// keeps the averaging path. A block cut by the texture's edge is whatever
// part of it there is. Full-size texel x belongs to half-size texel
// (x + phase) / 2.
//
// The phase is the texture's own (texture->halfPhaseX/Y, set when it is
// loaded: where a TPAG item's art starts inside its one-texel border), not
// that of the first draw to need a copy. The two paths do not always give
// the same picture (an odd-sized source halves to a size that is not exactly
// 2:1), so a phase taken from the first draw made a sprite's look depend on
// how it was first drawn: the Deltarune TP bar, first drawn clipped while it
// slides in, came out different after a Memory restored it already in place
// (issue #61).
//
// It is made row by row, so that it can be made ahead a few rows at a time (swrMakeHalfTexture).
#if PIXEL_SIZE == 16
static void swrHalfSize(const SWTexture* texture, int* halfW, int* halfH)
{
    *halfW = (texture->width + (texture->halfPhaseX & 1) + 1) / 2;
    *halfH = (texture->height + (texture->halfPhaseY & 1) + 1) / 2;
}

static bool swrHalfStart(const SWTexture* texture, SWHalfWork* work)
{
    int halfW, halfH;
    swrHalfSize(texture, &halfW, &halfH);
    size_t texels = (size_t) halfW * halfH;
    // One allocation: the texels, each row's bounds, then room for the coverage should it be needed.
    uintpixel_t* half = (uintpixel_t*) malloc(texels * sizeof(uintpixel_t) + (size_t) halfH * 4 * sizeof(uint16_t) + texels);
    memset(work, 0, sizeof(*work));
    work->half = half;
    return half != NULL;
}

// The next rows of the copy, up to `rows` of them. True once it has them all: it is then the texture's.
static bool swrHalfRows(SWTexture* texture, SWHalfWork* work, int rows)
{
    int phaseX = texture->halfPhaseX & 1, phaseY = texture->halfPhaseY & 1;
    int halfW, halfH;
    swrHalfSize(texture, &halfW, &halfH);
    uintpixel_t* half = work->half;
    uint16_t* bounds = (uint16_t*) (half + (size_t) halfW * halfH);
    uint16_t* fullBounds = bounds + (size_t) halfH * 2;
    uint8_t* coverage = (uint8_t*) (fullBounds + (size_t) halfH * 2);
    bool partial = work->partial, hole = work->hole;
    int last = rows < halfH - work->row ? work->row + rows : halfH;
    
    for (int hy = work->row; hy < last; hy++)
    {
        int y0 = hy * 2 - phaseY, y1 = y0 + 1;
        const uintpixel_t* row0 = (y0 >= 0) ? &texture->buffer[y0 * texture->width] : NULL;
        const uintpixel_t* row1 = (y1 < texture->height) ? &texture->buffer[y1 * texture->width] : NULL;
        for (int hx = 0; hx < halfW; hx++)
        {
            int x0 = hx * 2 - phaseX, x1 = x0 + 1;
            // Texels outside the texture count as transparent, as they do to the averaging draw at a sprite's edge.
            uintpixel_t texels4[4] = {
                (row0 && x0 >= 0) ? row0[x0] : 0, (row0 && x1 < texture->width) ? row0[x1] : 0,
                (row1 && x0 >= 0) ? row1[x0] : 0, (row1 && x1 < texture->width) ? row1[x1] : 0,
            };
            uint32_t red = 0, green = 0, blue = 0, covered = 0;
            for (int i = 0; i < 4; i++) {
                if (!swrIsOpaque(texels4[i])) continue;
                red += (texels4[i] >> 10) & 0x1F; green += (texels4[i] >> 5) & 0x1F; blue += texels4[i] & 0x1F;
                covered++;
            }
            uintpixel_t out = 0;
            if (covered == 4 && texels4[0] == texels4[1] && texels4[0] == texels4[2] && texels4[0] == texels4[3]) {
                out = texels4[0];
            } else if (covered > 0) {
                // The averaging draw's arithmetic: x * (65536 / n + 1) >> 16 in place of a divide.
                static const uint32_t reciprocal[5] = { 0, 65536, 32768, 21846, 16384 };
                uint32_t scale = reciprocal[covered];
                out = (uintpixel_t) (0x8000 | (((red * scale) >> 16) << 10) | (((green * scale) >> 16) << 5) | ((blue * scale) >> 16));
            }
            half[hy * halfW + hx] = out;
            coverage[hy * halfW + hx] = (uint8_t) covered;
            if (covered != 4) {
                hole = true;
                if (covered != 0) partial = true;
            }
        }
        int first = 0, end = 0;
        for (int hx = 0; hx < halfW; hx++) {
            if (coverage[hy * halfW + hx] == 0) continue;
            if (end == 0) first = hx;
            end = hx + 1;
        }
        bounds[hy * 2] = (uint16_t) first;
        bounds[hy * 2 + 1] = (uint16_t) end;
        // The longest run of whole texels: a draw at full opacity copies it as it is.
        int bestStart = 0, bestEnd = 0, runStart = -1;
        for (int hx = 0; hx <= halfW; hx++) {
            bool whole = hx < halfW && coverage[hy * halfW + hx] == 4;
            if (whole && runStart < 0) runStart = hx;
            if (!whole && runStart >= 0) {
                if (hx - runStart > bestEnd - bestStart) { bestStart = runStart; bestEnd = hx; }
                runStart = -1;
            }
        }
        fullBounds[hy * 2] = (uint16_t) bestStart;
        fullBounds[hy * 2 + 1] = (uint16_t) bestEnd;
    }
    work->row = last;
    work->partial = partial;
    work->hole = hole;
    if (last < halfH) return false;
    texture->halfBuffer = half;
    texture->halfRowBounds = bounds;
    texture->halfFullBounds = fullBounds;
    texture->halfCoverage = partial ? coverage : NULL;
    texture->halfSolid = hole ? 2 : 1;
    texture->halfPhaseX = (uint8_t) phaseX;
    texture->halfPhaseY = (uint8_t) phaseY;
    work->half = NULL;
    return true;
}
#endif

MAYBE_UNUSED static bool swrHalfTexture(SWTexture* texture, int wantX, int wantY)
{
    (void) wantX; (void) wantY;
#if PIXEL_SIZE != 16
    (void) texture;
    return false;
#else
    if (texture->halfBuffer != NULL) return true;
    SWHalfWork work;
    if (!swrHalfStart(texture, &work)) return false; // may fit another time
    SwrMadeMark made = swrMadeBegin();
    swrHalfRows(texture, &work, INT_MAX);
    swrMadeEnd(made, SWR_MADE_HALF);
    return true;
#endif
}

// The row bounds of an immutable texture (see SWTexture), or NULL.
MAYBE_UNUSED static const uint16_t* swrRowBounds(SWTexture* texture)
{
    if (texture->rowBounds != NULL) return texture->rowBounds;
    if (!texture->immutable) return NULL;
    uint16_t* bounds = (uint16_t*) malloc((size_t) texture->height * 2 * sizeof(uint16_t));
    if (bounds == NULL) return NULL;
    SwrMadeMark made = swrMadeBegin();
    for (int y = 0; y < texture->height; y++) {
        const uintpixel_t* row = &texture->buffer[y * texture->width];
        int first = 0, end = 0;
        for (int x = 0; x < texture->width; x++) {
            if (!swrIsOpaque(row[x])) continue;
            if (end == 0) first = x;
            end = x + 1;
        }
        bounds[y * 2] = (uint16_t) first;
        bounds[y * 2 + 1] = (uint16_t) end;
    }
    texture->rowBounds = bounds;
    swrMadeEnd(made, SWR_MADE_ROWS);
    return bounds;
}

#ifdef SW_HAS_PREMUL_BLEND
FORCE_INLINE int swrAverageBox(uintpixel_t t0, uintpixel_t t1, uintpixel_t t2, uintpixel_t t3, uintpixel_t* out)
{
    if (t0 == t1 && t0 == t2 && t0 == t3) {
        *out = t0;
        return swrIsOpaque(t0) ? 4 : 0;
    }
    uint32_t red = 0, green = 0, blue = 0;
    int covered = 0;
    #define SW_ACCUMULATE(texel) \
        if (swrIsOpaque(texel)) { \
            red += ((texel) >> 10) & 31u; green += ((texel) >> 5) & 31u; blue += (texel) & 31u; covered++; \
        }
    SW_ACCUMULATE(t0) SW_ACCUMULATE(t1) SW_ACCUMULATE(t2) SW_ACCUMULATE(t3)
    #undef SW_ACCUMULATE
    static const uint32_t reciprocal[5] = { 0, 65536, 32768, 21846, 16384 };
    uint32_t scale = reciprocal[covered];
    *out = (uintpixel_t) (0x8000 | (((red * scale) >> 16) << 10) |
                         (((green * scale) >> 16) << 5) | ((blue * scale) >> 16));
    return covered;
}

FORCE_INLINE int swrFirstSampleAtColumn(int col, int step, int unit)
{
    return col <= 0 ? 0 : 1 + (col * unit - 1) / step;
}

static void swrPointSampleSpan(const uint16_t* bounds, int sx, int width, int step, int unit,
                               bool flipX, int* from, int* to)
{
    int first = swrMin(width, swrFirstSampleAtColumn((int) bounds[0] - sx, step, unit));
    int end = swrMin(width, swrFirstSampleAtColumn((int) bounds[1] - sx, step, unit));
    // The mirrored sampler visits the same sequence in reverse after clipping.
    *from = flipX ? width - end : first;
    *to = flipX ? width - first : end;
}

// Find the destination interval whose two horizontal taps can reach either
// opaque source row. Convert its edges with the sampler's original step.
static void swrBoxSampleSpan(const uint16_t* bounds, int row0, int row1, int sx, int right,
                             int step, int unit, int* from, int* to)
{
    int first = right + 1, end = sx;
    for (int row = row0; row <= swrMax(row0, row1); ++row) {
        int lo = swrMax(sx, bounds[row * 2]);
        int hi = swrMin(right + 1, bounds[row * 2 + 1]);
        if (lo >= hi) continue;
        first = swrMin(first, lo);
        end = swrMax(end, hi);
    }
    if (first >= end) {
        *to = 0;
        return;
    }
    // A sample starting one column earlier still reads the first opaque texel.
    *from = swrFirstSampleAtColumn(first - sx - 1, step, unit);
    *to = swrMin(*to, swrFirstSampleAtColumn(end - sx, step, unit));
}
#endif

// The runs of a texture's rows that hold opaque texels other than `color`
// (see SWTexture.spans): row y's runs are runs[rows[y]] up to runs[rows[y + 1]],
// each start << 16 | end. One whose texels are mostly such runs is not worth
// keeping (worth false): its draws copy whole rows as before.
#define SWR_RUN_LENGTH 8 // how long the runs of all opaque texels have to be, on average (see swrOpaqueRuns)
typedef struct SWColorSpans {
    uint32_t serial;    // one for each made, never 0 (see SWBaseKey)
    uintpixel_t color;
    bool worth;
    uint32_t* runs;
    uint32_t rows[1]; // height + 1 of them (not a flexible member: old compilers lack those)
} SWColorSpans;

static SWColorSpans* swrMakeSpans(const uintpixel_t* buffer, int width, int height, uintpixel_t color, bool all)
{
    size_t count = 0, covered = 0;
    for (int y = 0; y < height; y++) {
        const uintpixel_t* row = &buffer[(size_t) y * width];
        bool in = false;
        for (int x = 0; x < width; x++) {
            bool keep = row[x] != color && swrIsOpaque(row[x]);
            if (keep && !in) count++;
            covered += keep;
            in = keep;
        }
    }
    size_t header = sizeof(SWColorSpans) + ((size_t) height + 1) * sizeof(uint32_t);
    // Worth it while what is left to copy is at most half the texture; all of its opaque texels, while the runs are long.
    bool worth = all ? covered >= count * SWR_RUN_LENGTH : covered * 2 <= (size_t) width * height;
    SWColorSpans* spans = (SWColorSpans*) malloc(header + (worth ? count : 0) * sizeof(uint32_t));
    if (spans == NULL) return NULL;
    static uint32_t serials;
    spans->serial = ++serials != 0 ? serials : ++serials;
    spans->color = color;
    spans->worth = worth;
    spans->runs = (uint32_t*) ((uint8_t*) spans + header);
    if (!worth) return spans;
    uint32_t n = 0;
    for (int ry = 0; ry < height; ry++) {
        const uintpixel_t* row = &buffer[(size_t) ry * width];
        spans->rows[ry] = n;
        for (int x = 0; x < width; ) {
            if (row[x] == color || !swrIsOpaque(row[x])) { x++; continue; }
            int end = x + 1;
            while (end < width && row[end] != color && swrIsOpaque(row[end])) end++;
            spans->runs[n++] = (uint32_t) x << 16 | (uint32_t) end;
            x = end;
        }
    }
    spans->rows[height] = n;
    return spans;
}

MAYBE_UNUSED static const SWColorSpans* swrColorSpans(SWColorSpans** slot, const uintpixel_t* buffer, int width, int height, uintpixel_t color)
{
    if (*slot == NULL) {
        SwrMadeMark made = swrMadeBegin();
        *slot = swrMakeSpans(buffer, width, height, color, false);
        swrMadeEnd(made, SWR_MADE_SPANS);
    }
    return *slot != NULL && (*slot)->color == color && (*slot)->worth ? *slot : NULL;
}

// All runs of opaque texels of an immutable texture, or NULL. Finding them costs about as much as a draw that looks at
// every texel, so that waits for the second draw that would use them.
MAYBE_UNUSED static const SWColorSpans* swrOpaqueRuns(SWTexture* texture)
{
    if (texture->runs == NULL) {
        if (!texture->immutable) return NULL;
        if (!texture->runsWanted) { texture->runsWanted = true; return NULL; }
        SwrMadeMark made = swrMadeBegin();
        texture->runs = swrMakeSpans(texture->buffer, texture->width, texture->height, 0, true);
        swrMadeEnd(made, SWR_MADE_SPANS);
    }
    return texture->runs != NULL && texture->runs->worth ? texture->runs : NULL;
}

FORCE_INLINE void swrCopyPixels(uintpixel_t* dst, const uintpixel_t* src, int count)
{
    if (count < 8) { for (int i = 0; i < count; i++) dst[i] = src[i]; }
    else memcpy(dst, src, (size_t) count * sizeof(uintpixel_t));
}

// The same with the last of them first.
FORCE_INLINE void swrCopyMirrored(uintpixel_t* dst, const uintpixel_t* src, int count)
{
    const uintpixel_t* last = src + count;
    for (; count >= 4; count -= 4, dst += 4) {
        last -= 4;
        uintpixel_t a = last[3], b = last[2], c = last[1], d = last[0];
        dst[0] = a; dst[1] = b; dst[2] = c; dst[3] = d;
    }
    while (count-- > 0) *dst++ = *--last;
}

// An immutable texture's texels in a tint, for draws by its runs. Only one tint is kept, and no other takes its place in a
// frame that has asked for it: what is returned stays good for that long. NULL for the other tint then, and for one that no
// earlier frame has asked for: going through all texels costs as much as a draw that tints what it needs.
MAYBE_UNUSED static const uintpixel_t* swrTintedTexels(const SWRenderer* swr, SWTexture* texture, uintpixel_t tintColor)
{
    if (!texture->immutable) return NULL;
    bool asked = texture->tintedFrame == swr->frameCounter;
    if (texture->tintedAs != tintColor) {
        if (asked) return NULL;
        free(texture->tinted);
        texture->tinted = NULL;
        texture->tintedAs = tintColor;
    } else if (texture->tinted == NULL && !asked) {
        size_t count = (size_t) texture->width * texture->height;
        uintpixel_t last = 0, color = 0;
        SwrMadeMark made = swrMadeBegin();
        texture->tinted = (uintpixel_t*) malloc(count * sizeof(uintpixel_t));
        for (size_t i = 0; texture->tinted != NULL && i < count; i++) {
            uintpixel_t texel = texture->buffer[i];
            if (texel != last) {
                last = texel;
                color = swrIsOpaque(texel) ? tint(tintColor, texel) : 0;
            }
            texture->tinted[i] = color;
        }
        swrMadeEnd(made, SWR_MADE_TINT);
    }
    texture->tintedFrame = swr->frameCounter;
    return texture->tinted;
}

// A row's runs from `run` to `end`, as far as they are in columns [from, to) of the texture, whose row this is. The
// target starts at column `from`, or mirrored at the last.
FORCE_INLINE void swrCopyRuns(uintpixel_t* dst, const uintpixel_t* row, const uint32_t* run, const uint32_t* end, int from, int to, bool mirrored)
{
    for (; run < end; run++) {
        int a = (int) (*run >> 16), b = (int) (*run & 0xFFFF);
        if (b <= from) continue;
        if (a >= to) break;
        if (a < from) a = from;
        if (b > to) b = to;
        if (mirrored) swrCopyMirrored(&dst[to - b], &row[a], b - a);
        else swrCopyPixels(&dst[a - from], &row[a], b - a);
    }
}

#ifdef SW_HAS_PREMUL_BLEND
enum { SWR_BOX_UNIT = 1 << 14, SWR_BOX_CACHE_BYTES = 256 * 1024 };

typedef struct {
    uint16_t from, to, solidFrom, solidTo;
} SWBoxRow;

typedef struct SWBoxRows {
    int sx, step, width;
    size_t bytes;
    SWBoxRow* rows;
    uintpixel_t* colors;
    uint8_t* coverage;
} SWBoxRows;

static size_t swrBoxCacheBytes;

// Flowey's arm and three backdrop vines change height while keeping the
// same horizontal sampling. Store filtered rows indexed by the upper tap.
static const SWBoxRows* swrBackdropBoxRows(SWTexture* texture, int sw, int sh, int sx, int step)
{
    bool backdrop = (sw == 171 && sh == 275) || (sw == 297 && sh == 150) ||
                    (sw == 298 && (sh == 102 || sh == 131));
    if (!backdrop || !texture->immutable || texture->width > sw + 2 || texture->height > sh + 2)
        return NULL;
    SWBoxRows* cache = texture->boxRows;
    if (cache != NULL) return cache->sx == sx && cache->step == step ? cache : NULL;

    int width = swrFirstSampleAtColumn(texture->width - 1 - sx, step, SWR_BOX_UNIT);
    int height = texture->height - 1;
    if (width <= 0 || height <= 0) return NULL;
    size_t texels = (size_t) width * height;
    size_t header = sizeof(*cache) + (size_t) height * sizeof(SWBoxRow);
    size_t bytes = header + texels * (sizeof(uintpixel_t) + sizeof(uint8_t));
    if (bytes > SWR_BOX_CACHE_BYTES - swrBoxCacheBytes) return NULL;
    cache = malloc(bytes);
    if (cache == NULL) return NULL;
    cache->sx = sx;
    cache->step = step;
    cache->width = width;
    cache->bytes = bytes;
    cache->rows = (SWBoxRow*) (cache + 1);
    cache->colors = (uintpixel_t*) ((uint8_t*) cache + header);
    cache->coverage = (uint8_t*) (cache->colors + texels);

    SwrMadeMark made = swrMadeBegin();
    for (int y = 0; y < height; ++y) {
        const uintpixel_t* upper = texture->buffer + y * texture->width + sx;
        const uintpixel_t* lower = upper + texture->width;
        uintpixel_t* colors = cache->colors + y * width;
        uint8_t* coverage = cache->coverage + y * width;
        int from = 0, to = 0, solidFrom = 0, solidTo = 0, start = 0;
        for (int x = 0, sample = 0; x < width; ++x, sample += step) {
            int col = sample >> 14;
            int covered = swrAverageBox(upper[col], upper[col + 1], lower[col], lower[col + 1], &colors[x]);
            coverage[x] = (uint8_t) covered;
            if (covered != 0) {
                if (to == 0) from = x;
                to = x + 1;
            }
            if (covered != 4) start = x + 1;
            else if (x + 1 - start > solidTo - solidFrom) {
                solidFrom = start;
                solidTo = x + 1;
            }
        }
        cache->rows[y] = (SWBoxRow) { (uint16_t) from, (uint16_t) to, (uint16_t) solidFrom, (uint16_t) solidTo };
    }
    swrMadeEnd(made, SWR_MADE_BOX);
    swrBoxCacheBytes += bytes;
    texture->boxRows = cache;
    return cache;
}

static void swrBlitBoxRow(const SWBoxRows* cache, int row, int limit, uintpixel_t* dst)
{
    const SWBoxRow* bounds = &cache->rows[row];
    const uintpixel_t* colors = cache->colors + row * cache->width;
    const uint8_t* coverage = cache->coverage + row * cache->width;
    int to = swrMin(limit, bounds->to);
    int solidTo = swrMin(to, bounds->solidTo);
    int solidFrom = swrMin(solidTo, bounds->solidFrom);
    swrCopyPixels(dst + solidFrom, colors + solidFrom, solidTo - solidFrom);
    for (int x = bounds->from; x < to; ++x) {
        if (x == solidFrom && solidFrom < solidTo) { x = solidTo - 1; continue; }
        int covered = coverage[x];
        if (covered == 4) dst[x] = colors[x];
        else if (covered != 0) {
            int alpha = covered << 6;
            dst[x] = swrBlendPremultiplied(dst[x], swrSpreadRedBlue(colors[x]) * alpha,
                                           swrGreen(colors[x]) * alpha, 256 - alpha);
        }
    }
}
#endif

void swrFreeBoxRows(SWTexture* texture)
{
#ifdef SW_HAS_PREMUL_BLEND
    if (texture->boxRows == NULL) return;
    swrBoxCacheBytes -= texture->boxRows->bytes;
    free(texture->boxRows);
    texture->boxRows = NULL;
#else
    (void) texture;
#endif
}

// One row of an untinted 1:1 opaque draw into the main buffer, where tiles
// that still hold nothing but the clear colour (see SWDirtyBuffer) get only
// the texel runs of other colours (`run` to `runEnd`, see SWColorSpans; in
// texture columns, the row starting at column sx), so the texels of that colour
// are neither read nor written; only the tiles written to are marked. A
// backdrop that is mostly the clear colour (Undertale's battle grid) then costs
// little more than its lines. `clean` is the tiles of the tile row that were
// unmarked when the draw reached it: the draw writes each pixel once, so
// tiles it marks itself still hold the colour wherever it left out.
// Tiles in `keep` already hold what the draw writes there (see SWBaseKey) and
// are left alone. What is written is marked in `marks` (rows or baseRows).
// `opaque` to `opaqueEnd` are the row's runs of all opaque texels for the tiles in between, or NULL.
MAYBE_UNUSED static void swrCopyOntoClean(uint32_t* marks, uint32_t clean, uint32_t keep, uintpixel_t* dstline, const uintpixel_t* srcline,
                             const uint32_t* run, const uint32_t* runEnd, const uint32_t* opaque, const uint32_t* opaqueEnd,
                             int sx, int dx, int dy, int from, int to, bool solid)
{
    uint32_t wrote = 0;
    for (int x = from; x < to; ) {
        int col = (dx + x) >> SWR_DIRTY_TILE_W_SHIFT;
        int end = ((col + 1) << SWR_DIRTY_TILE_W_SHIFT) - dx;
        if (end > to) end = to;
        uint32_t bit = 1u << col;
        if (keep & bit) {
            // Holds it already.
        } else if (!(clean & bit)) {
            // Something else may be under this stretch, and under the tiles after it that are not clean either: it all goes over.
            while (end < to && !((clean | keep) & bit << 1)) {
                wrote |= bit;
                bit <<= 1;
                end = swrMin(end + (1 << SWR_DIRTY_TILE_W_SHIFT), to);
            }
            if (solid) {
                memcpy(&dstline[x], &srcline[x], (size_t) (end - x) * sizeof(uintpixel_t));
            } else if (opaque != NULL) {
                while (opaque < opaqueEnd && (int) (*opaque & 0xFFFF) - sx <= x) opaque++;
                swrCopyRuns(&dstline[x], srcline - sx, opaque, opaqueEnd, sx + x, sx + end, false);
            } else {
                for (int i = x; i < end; i++) {
                    uintpixel_t pixel = srcline[i];
                    if (swrIsOpaque(pixel)) dstline[i] = pixel;
                }
            }
            wrote |= bit;
        } else {
            while (run < runEnd && (int) (*run & 0xFFFF) - sx <= x) run++;
            for (const uint32_t* r = run; r < runEnd; r++) {
                int a = (int) (*r >> 16) - sx, b = (int) (*r & 0xFFFF) - sx;
                if (a >= end) break;
                if (a < x) a = x;
                if (b > end) b = end;
                swrCopyPixels(&dstline[a], &srcline[a], b - a);
                wrote |= bit;
            }
        }
        x = end;
    }
    marks[dy >> SWR_DIRTY_TILE_H_SHIFT] |= wrote;
}

// The fixed Flowey backdrop is applied over clean or retained tiles. Walk its
// opaque runs directly so the gap between the left and right art costs nothing.
MAYBE_UNUSED static uint32_t swrCopyBackdropRuns(uintpixel_t* dst, const uintpixel_t* src,
                                                const uint32_t* run, const uint32_t* end,
                                                int sx, int dx, int width, uint32_t keep)
{
    uint32_t wrote = 0;
    for (; run < end; ++run) {
        int first = swrMax(0, (int)(*run >> 16) - sx);
        int last = swrMin(width, (int)(*run & 0xffff) - sx);
        if (first >= last) continue;
        uint32_t tiles = swrDirtyMask(dx + first, dx + last);
        uint32_t needed = tiles & ~keep;
        wrote |= needed;
        if (needed == tiles) {
            swrCopyPixels(dst + first, src + first, last - first);
        } else {
            for (; needed != 0; needed &= needed - 1) {
                int tile = swrLowestBit(needed);
                int left = swrMax(first, (tile << SWR_DIRTY_TILE_W_SHIFT) - dx);
                int right = swrMin(last, ((tile + 1) << SWR_DIRTY_TILE_W_SHIFT) - dx);
                swrCopyPixels(dst + left, src + left, right - left);
            }
        }
    }
    return wrote;
}

#ifdef SW_HAS_PREMUL_BLEND
// A long row of one translucent colour: each channel's result depends only on
// that channel of the pixel under it, so tables of the results for blue and
// green together (the low 10 bits) and for red stand in for the three
// multiplies per pixel. They hold exactly swrBlendPremultiplied's values and
// are kept for as long as the colour and alpha stay the same: a fade or a
// darkened screen fills hundreds of rows with them.
// Making them costs as much as blending some 700 pixels directly, so that is
// what happens until a colour and alpha have covered a few times as many: small
// fills that each have an alpha of their own (the 144 shadows over Hotland's
// lava) never make any.
#define SWR_SOLID_TABLE_PIXELS 4096
static uint16_t swrSolidLow[1024], swrSolidHigh[32];
static uint32_t swrSolidKey[3] = { ~0u, ~0u, ~0u };
static size_t swrSolidPixels; // blended with swrSolidKey so far; the tables are its once this reaches SWR_SOLID_TABLE_PIXELS

static void swrBlendSolidRowTable(uintpixel_t* line, size_t count, uint32_t srcRedBlue, uint32_t srcGreen, uint32_t dstalpha)
{
    if (swrSolidKey[0] != srcRedBlue || swrSolidKey[1] != srcGreen || swrSolidKey[2] != dstalpha) {
        swrSolidKey[0] = srcRedBlue; swrSolidKey[1] = srcGreen; swrSolidKey[2] = dstalpha;
        swrSolidPixels = 0;
    }
    if (swrSolidPixels < SWR_SOLID_TABLE_PIXELS) {
        swrSolidPixels += count;
        if (swrSolidPixels < SWR_SOLID_TABLE_PIXELS) {
            swrBlendSolidRow(line, count, srcRedBlue, srcGreen, dstalpha);
            return;
        }
        uint32_t srcRed = srcRedBlue >> 16, srcBlue = srcRedBlue & 0xffffu;
        uint16_t blues[32], greens[32];
        for (uint32_t c = 0; c < 32; c++) {
            blues[c] = (uint16_t) (((c * dstalpha + srcBlue) >> 8) & 0x1f);
            greens[c] = (uint16_t) ((((c * dstalpha + srcGreen) >> 8) & 0x1f) << 5);
            swrSolidHigh[c] = (uint16_t) (0x8000u | ((((c * dstalpha + srcRed) >> 8) & 0x1f) << 10));
        }
        for (uint32_t g = 0; g < 32; g++)
            for (uint32_t b = 0; b < 32; b++)
                swrSolidLow[(g << 5) | b] = (uint16_t) (greens[g] | blues[b]);
    }
    const uint16_t* low = swrSolidLow;
    const uint16_t* high = swrSolidHigh;
    if ((uintptr_t) line & 3) {
        uintpixel_t under = *line;
        uintpixel_t result = (uintpixel_t) (low[under & 0x3ff] | high[(under >> 10) & 0x1f]);
        if (result != under) *line = result;
        line++;
        count--;
    }
    // Word access: the row is aligned from here (see swrBlendSolidRow).
#if defined(__has_builtin)
#if __has_builtin(__builtin_assume_aligned)
    line = (uintpixel_t*) __builtin_assume_aligned(line, 4);
#endif
#elif defined(__GNUC__) && (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 7))
    line = (uintpixel_t*) __builtin_assume_aligned(line, 4);
#endif
    uint32_t lastUnder = 0, lastResult = 0;
    if (count >= 2) {
        memcpy(&lastUnder, line, sizeof(lastUnder));
        lastUnder = ~lastUnder;
    }
    while (count >= 2) {
        uint32_t under;
        memcpy(&under, line, sizeof(under));
        if (under != lastUnder) {
            lastUnder = under;
            lastResult = (uint32_t) (low[under & 0x3ff] | high[(under >> 10) & 0x1f]) |
                         ((uint32_t) (low[(under >> 16) & 0x3ff] | high[(under >> 26) & 0x1f]) << 16);
        }
        if (lastResult != under) memcpy(line, &lastResult, sizeof(lastResult));
        line += 2;
        count -= 2;
    }
    if (count) {
        uintpixel_t under = *line;
        uintpixel_t result = (uintpixel_t) (low[under & 0x3ff] | high[(under >> 10) & 0x1f]);
        if (result != under) *line = result;
    }
}
#endif

static void swrDrawHLineInt(Renderer* renderer, int dx, int dy, int dw, uintpixel_t color, UNUSED uintpixel_t color2, int alpha)
{
    SWRenderer *swr = (SWRenderer*) renderer;
    
    if (dy < swr->portY) return;
    if (dy >= swr->maxY) return;
    if (dx < swr->portX) { dw += dx - swr->portX; dx = swr->portX; }
    if (dx + dw >= swr->maxX) dw = swr->maxX - dx;
    if (dw <= 0) return;
    
    int blendmode = swr->blendMode;
    swrDirtyRow(swr, dy, dx, dx + dw);
    
    if (color == color2)
    {
        uintpixel_t *line = &swr->fb[dy * swr->fbPitch + dx];
#if PIXEL_SIZE == 32 || PIXEL_SIZE == 16
        if (blendmode == bm_normal && alpha > 253) // alphaBlend would store the colour itself at every pixel
        {
            swrFillPixels(line, (size_t) dw, color);
            return;
        }
#endif
#ifdef SW_HAS_PREMUL_BLEND
        if (blendmode == bm_normal && swrIsPartialAlpha(alpha))
        {
            uint32_t srcRedBlue = swrSpreadRedBlue(color) * alpha;
            uint32_t srcGreen = swrGreen(color) * alpha;
            uint32_t dstalpha = 256 - alpha;
            // One colour over the row: the result depends only on the pixel
            // under it, so it is worked out again only when that changes, and
            // written only when it differs. A fade to black over a screen
            // that is mostly black already then mostly just reads.
            // Half black has a cheaper path of its own in swrBlendSolidRow.
            if (dw >= 64 && !(dstalpha == 128 && (srcRedBlue | srcGreen) == 0))
                swrBlendSolidRowTable(line, (size_t) dw, srcRedBlue, srcGreen, dstalpha);
            else
                swrBlendSolidRow(line, (size_t) dw, srcRedBlue, srcGreen, dstalpha);
            return;
        }
#endif
        for (int i = 0; i < dw; i++)
            alphaBlend(&line[i], color, blendmode, alpha);
    }
    else
    {
        uintpixel_t *line = &swr->fb[dy * swr->fbPitch + dx];
        uint32_t inc = (65536U << 14) / dw;
        uint32_t weightfp = 0;
        for (int i = 0; i < dw; i++, weightfp += inc)
        {
            uint32_t weight2 = (weightfp >> 14);
            if (weight2 > 65535) weight2 = 65535;
            uint32_t weight1 = 65535 - weight2;
            uintpixel_t result = swrTwoWayBlend(color, color2, (uint16_t) weight1, (uint16_t) weight2);
            alphaBlend(&line[i], result, blendmode, alpha);
        }
    }
}

static void swrDrawVLineInt(Renderer* renderer, int dx, int dy, int dh, uintpixel_t color, UNUSED uintpixel_t color2, int alpha)
{
    SWRenderer *swr = (SWRenderer*) renderer;
    
    if (dx < swr->portX) return;
    if (dx >= swr->maxX) return;
    if (dy < swr->portY) { dh += dy - swr->portY; dy = swr->portY; }
    if (dy + dh >= swr->maxY) dh = swr->maxY - dy;
    if (dh <= 0) return;
    
    int blendmode = swr->blendMode;
    swrDirtyRect(swr, dx, dy, dx + 1, dy + dh);
    
    if (color == color2)
    {
        for (int i = 0; i < dh; i++)
        {
            uintpixel_t *line = &swr->fb[(dy + i) * swr->fbPitch + dx];
            alphaBlend(&line[0], color, blendmode, alpha);
        }
    }
    else
    {
        uint32_t inc = (65536U << 14) / dh;
        uint32_t weightfp = 0;
        for (int i = 0; i < dh; i++, weightfp += inc)
        {
            uint32_t weight2 = (weightfp >> 14);
            if (weight2 > 65535) weight2 = 65535;
            uint32_t weight1 = 65535 - weight2;
            uintpixel_t result = swrTwoWayBlend(color, color2, (uint16_t) weight1, (uint16_t) weight2);
            uintpixel_t *line = &swr->fb[(dy + i) * swr->fbPitch + dx];
            alphaBlend(&line[0], result, blendmode, alpha);
        }
    }
}

static void swrDrawLineInt(Renderer* renderer, int x1, int y1, int x2, int y2, int width, uintpixel_t color1, uintpixel_t color2, int alpha, int alignment)
{
    if (x1 == x2)
    {
        if (alignment == SWR_LINE_ALIGN_CENTER)
            x1 -= width / 2;
        else if (alignment == SWR_LINE_ALIGN_M1)
            x1 -= width;
        
        // Only the columns inside the port draw anything (swrDrawVLineInt
        // clips each one), so a very wide line costs no more than the port.
        SWRenderer* swr = (SWRenderer*) renderer;
        int64_t lo = (int64_t) swr->portX - x1, hi = (int64_t) swr->maxX - x1;
        int64_t first = lo > 0 ? lo : 0, last = hi < width ? hi : width;
        if (first >= last) return;
        for (int i = (int) first; i < (int) last; i++) {
            swrDrawVLineInt(renderer, x1 + i, swrMin(y1, y2), swrAbs(y1 - y2), color1, color2, alpha);
        }
        return;
    }
    if (y1 == y2)
    {
        if (alignment == SWR_LINE_ALIGN_CENTER)
            y1 -= width / 2;
        else if (alignment == SWR_LINE_ALIGN_M1)
            y1 -= width;
        
        // Only the rows inside the port draw anything (swrDrawHLineInt clips
        // each one), so a very wide line costs no more than the port.
        SWRenderer* swr = (SWRenderer*) renderer;
        int64_t lo = (int64_t) swr->portY - y1, hi = (int64_t) swr->maxY - y1;
        int64_t first = lo > 0 ? lo : 0, last = hi < width ? hi : width;
        if (first >= last) return;
        for (int i = (int) first; i < (int) last; i++) {
            swrDrawHLineInt(renderer, swrMin(x1, x2), y1 + i, swrAbs(x1 - x2), color1, color2, alpha);
        }
        return;
    }
    
    if (UNLIKELY(width > 1))
    {
        // HACK: Just draw two triangles instead.
        int xd = x2 - x1, yd = y2 - y1;
        int line_length_sqr = xd * xd + yd * yd;
        if (line_length_sqr <= 0)
            return;
        
        float line_length = sqrtf(line_length_sqr);
        float xds = (float)-yd * (width * 0.5f) / line_length;
        float yds = (float)+xd * (width * 0.5f) / line_length;
        
        float x1l = x1 - xds, y1l = y1 - yds;
        float x1r = x1 + xds, y1r = y1 + yds;
        float x2l = x2 - xds, y2l = y2 - yds;
        float x2r = x2 + xds, y2r = y2 + yds;
        
        swrDrawTriangleTransformed(renderer, x1l, y1l, x1r, y1r, x2l, y2l, color1, color1, color2, alpha);
        swrDrawTriangleTransformed(renderer, x2r, y2r, x1r, y1r, x2l, y2l, color2, color1, color2, alpha);
        return;
    }
    
    SWRenderer* swr = (SWRenderer*) renderer;
    int dx = x2 - x1, dy = y2 - y1;
    int dx1 = swrAbs(dx), dy1 = swrAbs(dy), xe, ye, x, y;
    int px = 2 * dy1 - dx1, py = 2 * dx1 - dy1;
    int blendmode = swr->blendMode;
    
    uintpixel_t color = color1;
    uint32_t inc = (65536U << 14);
    uint32_t weightfp = 0;
    
    if (dy1 <= dx1)
    {
        if (dx >= 0)
        {
            x = x1, y = y1, xe = x2;
        }
        else
        {
            x = x2, y = y2, xe = x1;
        }
        
        if (dx1 > 0) {
            inc /= dx1;
        } else {
            inc = 0;
        }
        
        swrPlotPixel_(renderer, x, y, color, blendmode, alpha);
        
        while (x < xe)
        {
            x++;
            if (px < 0)
            {
                px += 2 * dy1;
            }
            else
            {
                if ((dx < 0 && dy < 0) || (dx > 0 && dy > 0)) y++; else y--;
                px += 2 * (dy1 - dx1);
            }

            uint32_t weight2 = (weightfp >> 14);
            if (weight2 > 65535) weight2 = 65535;
            uint32_t weight1 = 65535 - weight2;
            weightfp += inc;
            color = swrTwoWayBlend(color1, color2, (uint16_t) weight1, (uint16_t) weight2);

            swrPlotPixel_(renderer, x, y, color, blendmode, alpha);
        }
    }
    else
    {
        if (dy >= 0)
        {
            x = x1, y = y1, ye = y2;
        }
        else
        {
            x = x2, y = y2, ye = y1;
        }
        
        if (dy1 > 0) {
            inc /= dy1;
        } else {
            inc = 0;
        }
        
        swrPlotPixel_(renderer, x, y, color, blendmode, alpha);
        
        while (y < ye)
        {
            y++;
            if (py <= 0)
            {
                py += 2 * dx1;
            }
            else
            {
                if ((dx < 0 && dy < 0) || (dx > 0 && dy > 0)) x++; else x--;
                py += 2 * (dx1 - dy1);
            }

            uint32_t weight2 = (weightfp >> 14);
            if (weight2 > 65535) weight2 = 65535;
            uint32_t weight1 = 65535 - weight2;
            weightfp += inc;
            color = swrTwoWayBlend(color1, color2, (uint16_t) weight1, (uint16_t) weight2);

            swrPlotPixel_(renderer, x, y, color, blendmode, alpha);
        }
    }
}

#ifndef SW_NO_SEMI_TRANSPARENT_TEXTURE_SUPPORT

FORCE_INLINE void swrCalculateAlphaBlending(
    uintpixel_t* px,
    uintpixel_t src,
    uintpixel_t tintColor,
    int alpha,
    int blendmode
)
{
    // perform alpha blending for real now.  a good bit slower
    uint8_t alphau;
    uintpixel_t color;
    int aalpha;
    
    alphau = swrGetAlphaU8(src);
    
    // first pass tint because GM does not do premultiplied alpha
    color = tint(swrAlphaToColor(alphau), src);
    
    // second pass tint for coloring
    color = tint(tintColor, color);
    
    // recalculate alpha
    aalpha = (alpha * alphau) >> 8;
    alphaBlend(px, color, blendmode, aalpha);
}

#endif

#ifdef SW_HAS_PREMUL_BLEND
// A held overlay put down through the main buffer's dirty-tile map, as
// swrFillKnownTiles puts a rectangle down: a one-colour sprite stretched over
// an area is a fill. A tile nothing has marked since the clear holds the
// clear's colour, so the overlay turns all of it into one colour, worked out
// once with the blend the pixels would have had; that is written without
// reading the tile, or not at all when it is the colour already there (a
// black dim over a black screen), and such tiles stay unmarked for the next
// clear. Marked tiles are blended pixel by pixel as before. Returns false,
// having drawn nothing, when the map cannot be relied on or has nothing to give.
static NOINLINE bool swrOverlayKnownTiles(SWRenderer* swr, uintpixel_t fill, uint32_t srcRedBlue, uint32_t srcGreen, uint32_t dstalpha)
{
    SWDirtyBuffer* d = swr->dirty;
    int x0 = swr->overlayX, x1 = x0 + swr->overlayW, y0 = swr->overlayY, y1 = y0 + swr->overlayH;
    if (d == NULL || swr->dirtyMark != d || !d->known || swr->clearHeld || swr->baseMode != 0 ||
        swr->overlayFb != swr->mainFb || d->fb != swr->mainFb || swr->overlayPitch != d->width ||
        d->width != swr->mainWidth || d->height != swr->mainHeight ||
        x0 < 0 || y0 < 0 || x1 > d->width || y1 > d->height || x0 >= x1 || y0 >= y1)
        return false;
    uint32_t span = swrDirtyMask(x0, x1);
    {
        bool anyKnown = false;
        for (int r = y0 >> SWR_DIRTY_TILE_H_SHIFT; r <= (y1 - 1) >> SWR_DIRTY_TILE_H_SHIFT && !anyKnown; r++)
            anyKnown = ((d->rows[r] | d->baseRows[r]) & span) != span;
        if (!anyKnown) return false;
    }
    uintpixel_t known = d->color;
    uintpixel_t onKnown = dstalpha == 0 ? fill : swrBlendPremultiplied(known, srcRedBlue, srcGreen, dstalpha);
    bool changes = onKnown != known;
    static int check = -1;
    if (check < 0) check = getenv("BS_CHECK_CLEAR") != NULL;
    const int tileRowMask = (1 << SWR_DIRTY_TILE_H_SHIFT) - 1;
    uint32_t marked = 0;
    for (int y = y0; y < y1; y++) {
        uintpixel_t* line = &swr->overlayFb[y * swr->overlayPitch];
        // The marks as they stood when the overlay reached this row of tiles: a tile it changes is marked only
        // once all its lines are done (below), so that they all take the one-colour route.
        if (y == y0 || (y & tileRowMask) == 0)
            marked = d->rows[y >> SWR_DIRTY_TILE_H_SHIFT] | d->baseRows[y >> SWR_DIRTY_TILE_H_SHIFT];
        // Runs of whole tiles that are all marked or all known.
        for (int x = x0; x < x1; ) {
            int tile = x >> SWR_DIRTY_TILE_W_SHIFT;
            bool isMarked = (marked >> tile) & 1u;
            int runEnd = (tile + 1) << SWR_DIRTY_TILE_W_SHIFT;
            while (runEnd < x1 && (bool) ((marked >> (runEnd >> SWR_DIRTY_TILE_W_SHIFT)) & 1u) == isMarked)
                runEnd += 1 << SWR_DIRTY_TILE_W_SHIFT;
            if (runEnd > x1) runEnd = x1;
            if (isMarked) {
                // Marked as the overlay has always marked what it covers: a tile kept from the buffer's first
                // draw (baseRows) is not that draw's alone once it has been blended over.
                swrDirtyRowIn(swr, swr->overlayFb, y, x, runEnd);
                if (dstalpha == 0) {
                    swrFillPixels(line + x, (size_t) (runEnd - x), fill);
                } else if (!changes && sizeof(uintpixel_t) == 2) {
                    // The clear's colour stays as it is, and a marked tile is mostly that still:
                    // those pixels are passed over two to a load and never written.
                    uint32_t pair = (uint32_t) known | ((uint32_t) known << 16);
                    uintpixel_t lastDst = known, lastOut = known;
                    for (int i = x; i < runEnd; ) {
                        // (Only from an address a 32-bit load can use: elsewhere the pair would be read a byte at a time.)
                        if (i + 1 < runEnd && ((uintptr_t) (line + i) & 3u) == 0) {
                            // (A plain load: a freestanding build makes memcpy a call.)
                            typedef uint32_t __attribute__((may_alias)) SWPixelPair;
                            if (*(const SWPixelPair*) (line + i) == pair) { i += 2; continue; }
                        }
                        uintpixel_t dst = line[i];
                        if (dst != known) {
                            if (dst != lastDst) {
                                lastDst = dst;
                                lastOut = swrBlendPremultiplied(dst, srcRedBlue, srcGreen, dstalpha);
                            }
                            line[i] = lastOut;
                        }
                        i++;
                    }
                } else {
                    // Flat-coloured art has long runs of one colour: blend each run once.
                    uintpixel_t lastDst = line[x];
                    uintpixel_t lastOut = swrBlendPremultiplied(lastDst, srcRedBlue, srcGreen, dstalpha);
                    for (int i = x; i < runEnd; i++) {
                        uintpixel_t dst = line[i];
                        if (dst != lastDst) {
                            lastDst = dst;
                            lastOut = swrBlendPremultiplied(dst, srcRedBlue, srcGreen, dstalpha);
                        }
                        line[i] = lastOut;
                    }
                }
            } else {
                if (check) {
                    for (int i = x; i < runEnd; i++) {
                        if (line[i] != known) {
                            logError("swr: unmarked write at %d,%d under an overlay: %04x, cleared to %04x\n", i, y,
                                     (unsigned) line[i], (unsigned) known);
                            abort();
                        }
                    }
                }
                if (changes) swrFillPixels(line + x, (size_t) (runEnd - x), onKnown);
            }
            x = runEnd;
        }
        // Tiles that still hold the clear's colour stay unmarked; the others, after their last line here.
        if (changes && (y == y1 - 1 || ((y + 1) & tileRowMask) == 0)) swrDirtyRowIn(swr, swr->overlayFb, y, x0, x1);
    }
    return true;
}
#endif

// Stacked overlays. A game can draw the same solid sprite over the same area
// many times in a row: Undertale adds one full-screen fade object per frame
// for as long as the player stands in a doorway, a dozen or more deep. Each
// is a read-blend-write of every pixel, and N blends with a constant colour
// equal one blend with the combined colour and coverage. So a solid sprite
// draw is held back, and draws of the same area that follow it directly are
// folded into it. A draw nothing follows comes out exactly as it did before;
// a folded stack is rounded once instead of once per layer.
static void swrOverlayFlushHeld(SWRenderer* swr)
{
#ifdef SW_HAS_PREMUL_BLEND
    int count = swr->overlayCount;
    if (count == 0) return;
    swrTileRunsFlush(swr); // tile pictures and a clear still held are older than the stack
    swrClearSettle(swr);
    swr->overlayCount = 0;
    
    uint32_t dstalpha, srcRedBlue, srcGreen;
    uintpixel_t fill = swr->overlayFirstColor;
    if (count == 1) {
        int alpha = swr->overlayFirstAlpha;
        dstalpha = swrIsPartialAlpha(alpha) ? (uint32_t) (256 - alpha) : 0;
        srcRedBlue = swrSpreadRedBlue(fill) * (uint32_t) alpha;
        srcGreen = swrGreen(fill) * (uint32_t) alpha;
    } else {
        uint32_t red = (uint32_t) (swr->overlayRed + 0.5f);
        uint32_t green = (uint32_t) (swr->overlayGreen + 0.5f);
        uint32_t blue = (uint32_t) (swr->overlayBlue + 0.5f);
        dstalpha = (uint32_t) (swr->overlayKeep * 256.0f + 0.5f);
        srcRedBlue = (red << 16) | blue;
        srcGreen = green;
        fill = (uintpixel_t) (0x8000 | ((red >> 8) << 10) | ((green >> 8) << 5) | (blue >> 8));
    }
    
    if (swrOverlayKnownTiles(swr, fill, srcRedBlue, srcGreen, dstalpha)) return;
    swrDirtyRectIn(swr, swr->overlayFb, swr->overlayX, swr->overlayY, swr->overlayX + swr->overlayW, swr->overlayY + swr->overlayH);
    for (int y = 0; y < swr->overlayH; y++)
    {
        uintpixel_t* dstline = &swr->overlayFb[(swr->overlayY + y) * swr->overlayPitch + swr->overlayX];
        if (dstalpha == 0) {
            swrFillPixels(dstline, (size_t) swr->overlayW, fill);
            continue;
        }
        // Flat-coloured art has long runs of one colour: blend each run once.
        uintpixel_t lastDst = dstline[0];
        uintpixel_t lastOut = swrBlendPremultiplied(lastDst, srcRedBlue, srcGreen, dstalpha);
        for (int x = 0; x < swr->overlayW; x++) {
            uintpixel_t dst = dstline[x];
            if (dst != lastDst) {
                lastDst = dst;
                lastOut = swrBlendPremultiplied(dst, srcRedBlue, srcGreen, dstalpha);
            }
            dstline[x] = lastOut;
        }
    }
#else
    (void) swr;
#endif
}

#ifdef SW_HAS_PREMUL_BLEND
#define SW_OVERLAY_MAX_SOURCE_TEXELS 4096

static inline float swrOverlayCover(int alpha)
{
    return alpha > 253 ? 1.0f : (float) alpha / 256.0f;
}

static inline void swrOverlayHoldFirst(SWRenderer* swr, int dx, int dy, int dw, int dh, uintpixel_t color, int alpha)
{
    swr->overlayCount = 1;
    swr->overlayFb = swr->fb;
    swr->overlayPitch = swr->fbPitch;
    swr->overlayX = dx; swr->overlayY = dy; swr->overlayW = dw; swr->overlayH = dh;
    swr->overlayFirstColor = color;
    swr->overlayFirstAlpha = alpha;
}

// Holds the draw back if it is a solid overlay, folding it into the one
// already held where it covers the same pixels. Returns false if the caller
// has to draw it. Takes the clipped rectangles of an unflipped draw; lastCol
// and lastRow are the furthest texels the draw would sample.
static bool swrOverlayHold(SWRenderer* swr, int dx, int dy, int dw, int dh, SWTexture* texture,
                           int sx, int sy, int lastCol, int lastRow, uintpixel_t tintColor, int alpha)
{
    // Full screen (swrFillExtendRows): one colour over the whole 4:3 view, a fade or a flash, covers the whole frame.
    int band = swrFillExtendRows;
    bool extend = band > 0 && swr->fb == swr->mainFb && dx == 0 && dw >= swr->mainWidth && dy <= band &&
                  dy + dh >= swr->mainHeight - band && (dy > 0 || dy + dh < swr->mainHeight);
    if (swrGridHeld()) {
        // Nothing is held over a held grid (see SWRenderer_drawSpriteGrid). A fade that has to reach the bands is
        // held all the same once the grid is let out, which keeps the grid under it.
        if (!extend) return false;
        swrTileRunsFlush(swr); // held tile pictures are older than the grid (see swrOverlayFlush)
        swrGridFlush(swr);
    }
    if (lastCol >= texture->width || lastRow >= texture->height) return false;
    if ((lastCol - sx + 1) * (lastRow - sy + 1) > SW_OVERLAY_MAX_SOURCE_TEXELS) return false;
    
    uintpixel_t texel = texture->buffer[sy * texture->width + sx];
    if (!swrIsOpaque(texel)) return false;
    for (int row = sy; row <= lastRow; row++) {
        const uintpixel_t* srcline = &texture->buffer[row * texture->width];
        for (int col = sx; col <= lastCol; col++)
            if (srcline[col] != texel) return false;
    }
    
    if (extend) {
        dy = 0;
        dh = swr->mainHeight;
    }

    uintpixel_t color = tint(tintColor, texel);
    bool sameArea = swr->overlayCount > 0 && swr->overlayFb == swr->fb && swr->overlayPitch == swr->fbPitch &&
                    swr->overlayX == dx && swr->overlayY == dy && swr->overlayW == dw && swr->overlayH == dh;
    if (sameArea) {
        // Most draws are followed by nothing, so the first one is only worked out here.
        if (swr->overlayCount == 1) {
            uintpixel_t first = swr->overlayFirstColor;
            float firstCover = swrOverlayCover(swr->overlayFirstAlpha);
            swr->overlayKeep = 1.0f - firstCover;
            swr->overlayRed = (float) ((first >> 10) & 0x1F) * 256.0f * firstCover;
            swr->overlayGreen = (float) swrGreen(first) * 256.0f * firstCover;
            swr->overlayBlue = (float) (first & 0x1F) * 256.0f * firstCover;
        }
        float cover = swrOverlayCover(alpha);
        float red = (float) ((color >> 10) & 0x1F) * 256.0f;
        float green = (float) swrGreen(color) * 256.0f;
        float blue = (float) (color & 0x1F) * 256.0f;
        swr->overlayCount++;
        swr->overlayKeep *= 1.0f - cover;
        swr->overlayRed = swr->overlayRed * (1.0f - cover) + red * cover;
        swr->overlayGreen = swr->overlayGreen * (1.0f - cover) + green * cover;
        swr->overlayBlue = swr->overlayBlue * (1.0f - cover) + blue * cover;
        return true;
    }
    
    swrOverlayFlush(swr);
    swrOverlayHoldFirst(swr, dx, dy, dw, dh, color, alpha);
    return true;
}
#endif

static void swrDrawSpriteInternal(
    Renderer* renderer, int dx, int dy, int dw, int dh,
    SWTexture* texture, int sx, int sy, int sw, int sh,
    uintpixel_t tintColor, int alpha, MAYBE_UNUSED bool pointSample, MAYBE_UNUSED int contrast
);

#ifdef SW_HAS_PREMUL_BLEND
#define SW_MIRROR_MIN_PIXELS 4096
#define SWR_MIRROR_MAX_W 320 // columns of a quarter; a multiple of 16

// How a layer is copied by its texture's runs of opaque texels. Between them the stretches have all its columns, and each
// takes the texture's from `column` on.
typedef struct { int16_t from, to, column; } SWPipeStretch;
enum { SWR_PIPE_STRETCHES = 12 };
typedef struct {
    const SWColorSpans* texture;
    int stretches;
    SWPipeStretch stretch[SWR_PIPE_STRETCHES];
} SWPipeRuns;

typedef struct SWPipeLayer {
    const uintpixel_t* pixels;
    const uint16_t* bounds;
    const uint16_t* solidBounds;
    const uint8_t* coverage;
    int pitch, dx, dy, dw, dh, sx, sy, right, bottom, xstep, ystep;
    uintpixel_t tint;
    int alpha;
    bool flipX, box;
    const SWPipeRuns* runs; // NULL unless it is copied by them (swrPipeLayerByRuns); `pixels` then are in its tint already
} SWPipeLayer;

static const uint16_t* swrPipeSolidBounds(SWTexture* texture);

static void swrFlushPipeLayers(SWRenderer* swr)
{
    int count = swr->pipeCount;
    swr->pipeCount = 0;
    for (int i = 0; i < count; ++i) {
        const SWSpriteCall* call = &swr->pipeCalls[i];
        swrDrawSpriteInternal(&swr->base, call->dx, call->dy, call->dw, call->dh, call->texture,
                              call->sx, call->sy, call->sw, call->sh, call->tintColor, call->alpha,
                              false, SWR_CONTRAST_NONE);
    }
}

static void swrMirrorReplay(SWRenderer* swr, const SWSpriteCall* call)
{
    swrDrawSpriteInternal((Renderer*) swr, call->dx, call->dy, call->dw, call->dh, call->texture,
                          call->sx, call->sy, call->sw, call->sh, call->tintColor, call->alpha, false, SWR_CONTRAST_NONE);
}

static void swrMirrorFillRows(SWRenderer* swr, int x, int y, int w, int h, uintpixel_t color, int alpha)
{
    for (int row = 0; row < h; row++)
        swrDrawHLineInt((Renderer*) swr, x, y + row, w, color, color, alpha);
}

// One layer of a mirrored stack while swrMirrorCompose works the stack out.
typedef struct {
    const uintpixel_t* source;  // the first texel the quarter shows, NULL for a solid fill
    int texWidth, ystep;
    uintpixel_t tintColor;
    uint32_t alpha;
    int sourceRow;              // the source row whose texels are in the blocks, counted from `source`; -1 for none
    bool opaque;                // whether all of those are
    const uint16_t* columns;    // how many bytes from the start of the row to the texel that each column shows
} SWMirrorPass;

FORCE_INLINE uintpixel_t swrMirrorTexel(const uintpixel_t* row, uint32_t offset)
{
    return *(const uintpixel_t*) ((const char*) row + offset);
}

// Rows are worked out in blocks of eight columns. For each two of them there are three words, their reds, their greens
// and their blues, one pixel's in each half of a word. A block starts with those twelve words for what is under the
// layers, and goes on with thirteen for each layer: 256 less its opacity, and the twelve times its opacity.
enum { SWR_MIRROR_UNDER = 12, SWR_MIRROR_LAYER = 13 };
#define SWR_MIRROR_LANES 0x001F001Fu

#ifdef IS_BIG_ENDIAN
#define SWR_FIRST_SHIFT 16 // of the first of the two pixels in a word
#else
#define SWR_FIRST_SHIFT 0
#endif
FORCE_INLINE uint32_t swrPixelPair(uintpixel_t first, uintpixel_t second)
{
    return (uint32_t) first << SWR_FIRST_SHIFT | (uint32_t) second << (16 - SWR_FIRST_SHIFT);
}

// The three words for two pixels, times the opacity. With `under` (three such words, times 256 less the opacity) they
// are blended over that.
FORCE_INLINE void swrMirrorSplit(uint32_t* words, uint32_t pair, uint32_t alpha, const uint32_t* under)
{
    uint32_t red = ((pair >> 10) & SWR_MIRROR_LANES) * alpha;
    uint32_t green = ((pair >> 5) & SWR_MIRROR_LANES) * alpha;
    uint32_t blue = (pair & SWR_MIRROR_LANES) * alpha;
    words[0] = under == NULL ? red : ((red + under[0]) >> 8) & SWR_MIRROR_LANES;
    words[1] = under == NULL ? green : ((green + under[1]) >> 8) & SWR_MIRROR_LANES;
    words[2] = under == NULL ? blue : ((blue + under[2]) >> 8) & SWR_MIRROR_LANES;
}

// Splits up the texels of a source row that the columns show, to `words` in the first block and `stride` words on in
// each next. Returns false if any of them is see-through.
FORCE_INLINE bool swrMirrorSample(uint32_t* words, int blocks, int stride, const uintpixel_t* row, const uint16_t* columns,
                                  uint32_t alpha, const uint32_t* under)
{
    uint32_t opaque = 0x80008000u;
    for (; blocks > 0; blocks--, words += stride, columns += 8) {
        uint32_t pair0 = swrPixelPair(swrMirrorTexel(row, columns[0]), swrMirrorTexel(row, columns[1]));
        uint32_t pair1 = swrPixelPair(swrMirrorTexel(row, columns[2]), swrMirrorTexel(row, columns[3]));
        uint32_t pair2 = swrPixelPair(swrMirrorTexel(row, columns[4]), swrMirrorTexel(row, columns[5]));
        uint32_t pair3 = swrPixelPair(swrMirrorTexel(row, columns[6]), swrMirrorTexel(row, columns[7]));
        opaque &= pair0 & pair1 & pair2 & pair3;
        swrMirrorSplit(words, pair0, alpha, under);
        swrMirrorSplit(words + 3, pair1, alpha, under);
        swrMirrorSplit(words + 6, pair2, alpha, under);
        swrMirrorSplit(words + 9, pair3, alpha, under);
    }
    return opaque == 0x80008000u;
}
static NOINLINE bool swrMirrorSampleLayer(uint32_t* words, int blocks, int stride, const uintpixel_t* row, const uint16_t* columns,
                                          uint32_t alpha)
{
    return swrMirrorSample(words, blocks, stride, row, columns, alpha, NULL);
}
static NOINLINE bool swrMirrorSampleOver(uint32_t* words, int blocks, int stride, const uintpixel_t* row, const uint16_t* columns,
                                         uint32_t alpha, const uint32_t* under)
{
    const uint32_t over[3] = { under[0], under[1], under[2] };
    return swrMirrorSample(words, blocks, stride, row, columns, alpha, over);
}

// Stores a pair of pixels `i` pairs from the middle of a row, and its mirror image as far from it on the other side.
FORCE_INLINE void swrMirrorStore(uint32_t* middle, int i, uint32_t pair)
{
    middle[i] = pair;
    middle[-1 - i] = pair << 16 | pair >> 16;
}

// Takes each block through all of its layers, so that nothing in between goes to memory. The arithmetic is
// swrBlendPremultiplied's; a channel times an opacity has 13 bits, so the two pixels in a word stay apart.
static NOINLINE void swrMirrorBlend(uint32_t* middle, const uint32_t* block, int blocks, int layers)
{
    const uint32_t lanes = SWR_MIRROR_LANES;
    for (int i = 0; i < 4 * blocks; i += 4) {
        uint32_t r0 = block[0], g0 = block[1], b0 = block[2], r1 = block[3], g1 = block[4], b1 = block[5];
        uint32_t r2 = block[6], g2 = block[7], b2 = block[8], r3 = block[9], g3 = block[10], b3 = block[11];
        block += SWR_MIRROR_UNDER;
        for (const uint32_t* end = block + layers * SWR_MIRROR_LAYER; block != end; block += SWR_MIRROR_LAYER) {
            uint32_t keep = block[0];
            r0 = ((r0 * keep + block[1]) >> 8) & lanes;
            g0 = ((g0 * keep + block[2]) >> 8) & lanes;
            b0 = ((b0 * keep + block[3]) >> 8) & lanes;
            r1 = ((r1 * keep + block[4]) >> 8) & lanes;
            g1 = ((g1 * keep + block[5]) >> 8) & lanes;
            b1 = ((b1 * keep + block[6]) >> 8) & lanes;
            r2 = ((r2 * keep + block[7]) >> 8) & lanes;
            g2 = ((g2 * keep + block[8]) >> 8) & lanes;
            b2 = ((b2 * keep + block[9]) >> 8) & lanes;
            r3 = ((r3 * keep + block[10]) >> 8) & lanes;
            g3 = ((g3 * keep + block[11]) >> 8) & lanes;
            b3 = ((b3 * keep + block[12]) >> 8) & lanes;
        }
        swrMirrorStore(middle, i, 0x80008000u | r0 << 10 | g0 << 5 | b0);
        swrMirrorStore(middle, i + 1, 0x80008000u | r1 << 10 | g1 << 5 | b1);
        swrMirrorStore(middle, i + 2, 0x80008000u | r2 << 10 | g2 << 5 | b2);
        swrMirrorStore(middle, i + 3, 0x80008000u | r3 << 10 | g3 << 5 | b3);
    }
}

// One pixel through the stack, for a row in which some layer has a see-through texel.
static uintpixel_t swrMirrorBlendPixel(uintpixel_t color, const SWMirrorPass* passes, int layers, int column)
{
    for (const SWMirrorPass* pass = passes; pass != passes + layers; pass++) {
        uintpixel_t pixel = pass->tintColor;
        if (pass->source != NULL) {
            pixel = swrMirrorTexel(pass->source + pass->sourceRow * pass->texWidth, pass->columns[column]);
            if (!swrIsOpaque(pixel)) continue;
            pixel = tint(pass->tintColor, pixel);
        }
        color = swrBlendPremultiplied(color, swrSpreadRedBlue(pixel) * pass->alpha, swrGreen(pixel) * pass->alpha, 256 - pass->alpha);
    }
    return color;
}

// Works a whole stack out for the unflipped quarter, row by row, and copies each row to all four quarters. What lies
// under the stack is either one known colour, so the buffer is not read at all, or (readUnder) the same in all four
// quarters and read from the unflipped one.
static void swrMirrorCompose(SWRenderer* swr, int layers, bool readUnder)
{
    static uint32_t blockWords[SWR_MIRROR_MAX_W / 8 * (SWR_MIRROR_UNDER + SW_MIRROR_MAX_LAYERS * SWR_MIRROR_LAYER)];
    static uint32_t line[SWR_MIRROR_MAX_W];       // a row of both halves together
    static uintpixel_t tinted[SWR_MIRROR_MAX_W];  // a source row
    static uint16_t layerColumns[SW_MIRROR_MAX_LAYERS][SWR_MIRROR_MAX_W], underColumns[SWR_MIRROR_MAX_W];
    const int fp_prec = 14, pixelBytes = (int) sizeof(uintpixel_t);
    int cx = swr->mirrorCx, cy = swr->mirrorCy, w = swr->mirrorW, h = swr->mirrorH;
    int blocks = (w + 7) / 8; // the last block is filled up with the last column
    uint32_t* middle = line + SWR_MIRROR_MAX_W / 2;
    // Over one colour, the lowest layer (always a picture: a fill only joins a stack) is blended when it is sampled, and
    // takes the place of what is under the others.
    int first = readUnder ? 0 : 1, stride = SWR_MIRROR_UNDER + (layers - first) * SWR_MIRROR_LAYER;
    
    SWMirrorPass passes[SW_MIRROR_MAX_LAYERS];
    for (int layer = 0; layer < layers; layer++)
    {
        const SWMirrorLayer* held = &swr->mirrorStack[layer];
        const SWSpriteCall* call = &held->calls[0];
        SWMirrorPass* pass = &passes[layer];
        memset(pass, 0, sizeof(*pass));
        pass->tintColor = call->tintColor;
        pass->alpha = (uint32_t) call->alpha;
        pass->opaque = true;
        pass->sourceRow = -1;
        if (!held->solid) {
            pass->source = &call->texture->buffer[held->sy * call->texture->width + held->sx];
            pass->texWidth = call->texture->width;
            pass->ystep = held->ystep;
            pass->columns = layerColumns[layer];
            for (int i = 0; i < 8 * blocks; i++)
                layerColumns[layer][i] = (uint16_t) (((int32_t) (swrMin(i, w - 1) * held->xstep) >> fp_prec) * pixelBytes);
        }
        if (layer < first) continue;
        uint32_t* words = blockWords + SWR_MIRROR_UNDER + (layer - first) * SWR_MIRROR_LAYER;
        for (int block = 0; block < blocks; block++, words += stride) {
            words[0] = 256 - pass->alpha;
            for (int pair = 0; held->solid && pair < 4; pair++)
                swrMirrorSplit(words + 1 + 3 * pair, swrPixelPair(pass->tintColor, pass->tintColor), pass->alpha, NULL);
        }
    }
    uint32_t under[3];
    swrMirrorSplit(under, swrPixelPair(swr->mirrorUnder, swr->mirrorUnder), 256 - passes[0].alpha, NULL);
    for (int i = 0; i < 8 * blocks; i++) underColumns[i] = (uint16_t) (swrMin(i, w - 1) * pixelBytes);
    swrDirtyRect(swr, cx - w, cy - h, cx + w, cy + h);
    
    for (int y = 0; y < h; y++)
    {
        const uintpixel_t* below = &swr->fb[(cy + y) * swr->fbPitch + cx];
        bool changed = readUnder, opaque = true;
        if (readUnder) swrMirrorSampleLayer(blockWords, blocks, stride, below, underColumns, 1);
        for (int layer = 0; layer < layers; layer++)
        {
            SWMirrorPass* pass = &passes[layer];
            if (pass->source == NULL) continue;
            int sourceRow = (int) (((int32_t) y * pass->ystep) >> fp_prec);
            if (sourceRow != pass->sourceRow)
            {
                const uintpixel_t* texels = pass->source + sourceRow * pass->texWidth;
                if ((pass->tintColor & 0x7FFF) != 0x7FFF) {
                    for (int i = pass->columns[w - 1] / pixelBytes; i >= 0; i--) tinted[i] = tint(pass->tintColor, texels[i]);
                    texels = tinted;
                }
                if (layer < first)
                    pass->opaque = swrMirrorSampleOver(blockWords, blocks, stride, texels, pass->columns, pass->alpha, under);
                else
                    pass->opaque = swrMirrorSampleLayer(blockWords + SWR_MIRROR_UNDER + (layer - first) * SWR_MIRROR_LAYER + 1, blocks, stride,
                                                        texels, pass->columns, pass->alpha);
                pass->sourceRow = sourceRow;
                changed = true;
            }
            opaque = opaque && pass->opaque;
        }
        if (changed) // else it is the row above again
        {
            if (opaque)
                swrMirrorBlend(middle, blockWords, blocks, layers - first);
            else for (int i = 0; i < 4 * blocks; i++) {
                int left = swrMin(2 * i, w - 1), right = swrMin(2 * i + 1, w - 1);
                uintpixel_t leftColor = swrMirrorBlendPixel(readUnder ? below[left] : swr->mirrorUnder, passes, layers, left);
                uintpixel_t rightColor = swrMirrorBlendPixel(readUnder ? below[right] : swr->mirrorUnder, passes, layers, right);
                swrMirrorStore(middle, i, swrPixelPair(leftColor, rightColor));
            }
        }
        memcpy(&swr->fb[(cy + y) * swr->fbPitch + cx - w], (uintpixel_t*) middle - w, (size_t) (2 * w * pixelBytes));
        memcpy(&swr->fb[(cy - 1 - y) * swr->fbPitch + cx - w], (uintpixel_t*) middle - w, (size_t) (2 * w * pixelBytes));
    }
}

// A held stack over one known colour writes every pixel of its area, and quarters half the main buffer's size cover all
// of it: a clear that is still held need not be written first.
static void swrMirrorTakeClear(SWRenderer* swr)
{
    if (swr->mirrorLayers == 0 || !swr->mirrorUnderKnown || !swr->clearHeld ||
        2 * swr->mirrorW != swr->mainWidth || 2 * swr->mirrorH != swr->mainHeight) return;
    swrHeldUnderDiscard(swr);
    swr->clearHeld = false;
    swrTiledOwedDrop(swr);
}

// Mirrored layers. Deltarune's character creation screens draw a small image
// stretched over each quarter of the screen, flipped so that the four meet in
// the middle, at low opacity, six layers deep, and then darken the lot with a
// translucent fill: seven screens of blending per frame. Where the picture
// underneath is itself the same in all four quarters (there, a cleared screen),
// each layer's quarters come out as mirror images of one another, so one
// quarter is worked out and the other three are copies of it. The layers are
// held back until something else is drawn; if the picture underneath turns out
// not to be symmetric they are drawn the ordinary way.
static void swrMirrorFlush(SWRenderer* swr)
{
    int layers = swr->mirrorLayers, stage = swr->mirrorStage;
    if (layers == 0 && stage == 0) return;
    swrMirrorTakeClear(swr);
    swrTileRunsFlush(swr); // tile pictures and a clear still held are older than the layers
    swrClearSettle(swr);
    swr->mirrorLayers = 0;
    swr->mirrorStage = 0;
    swr->mirrorReplaying = true;
    
    // The held draws belong to the target and port they were made for.
    uintpixel_t* fb = swr->fb;
    uint16_t pitch = swr->fbPitch;
    int port[6] = { swr->portX, swr->portY, swr->portW, swr->portH, swr->maxX, swr->maxY };
    int blendMode = swr->blendMode;
    swr->fb = swr->mirrorFb;
    swr->fbPitch = (uint16_t) swr->mirrorPitch;
    swr->portX = swr->mirrorPort[0]; swr->portY = swr->mirrorPort[1];
    swr->portW = swr->mirrorPort[2]; swr->portH = swr->mirrorPort[3];
    swr->maxX = swr->mirrorPort[4]; swr->maxY = swr->mirrorPort[5];
    swr->blendMode = bm_normal;
    
    int cx = swr->mirrorCx, cy = swr->mirrorCy, w = swr->mirrorW, h = swr->mirrorH;
    if (layers > 0 && swr->mirrorUnderKnown)
    {
        swrMirrorCompose(swr, layers, false);
    }
    else if (layers > 0)
    {
        swrOverlayFlushHeld(swr); // anything held before the layers lies under them
        if (swr->fb == swr->mainFb) swrTiledOwedTouched(swr, cy - h, cy + h); // read here before anything marks it
        
        bool symmetric = true;
        for (int y = 0; y < h && symmetric; y++)
        {
            const uintpixel_t* below = &swr->fb[(cy + y) * swr->fbPitch + cx];
            const uintpixel_t* above = &swr->fb[(cy - 1 - y) * swr->fbPitch + cx];
            for (int x = 0; x < w; x++)
            {
                uintpixel_t pixel = below[x];
                if (below[-1 - x] != pixel || above[x] != pixel || above[-1 - x] != pixel) { symmetric = false; break; }
            }
        }
        
        if (symmetric)
            swrMirrorCompose(swr, layers, true);
        else for (int layer = 0; layer < layers; layer++)
        {
            const SWMirrorLayer* held = &swr->mirrorStack[layer];
            if (held->solid) {
                swrMirrorFillRows(swr, cx - w, cy - h, 2 * w, 2 * h, held->calls[0].tintColor, held->calls[0].alpha);
                continue;
            }
            for (int quarter = 0; quarter < 4; quarter++)
                swrMirrorReplay(swr, &held->calls[quarter]);
            swrOverlayFlushHeld(swr);
        }
    }
    
    // Quarters of a layer that was never completed are ordinary draws.
    for (int quarter = 0; quarter < stage; quarter++)
        swrMirrorReplay(swr, &swr->mirrorStack[layers].calls[quarter]);
    // An ordinary draw that came out as a held overlay stays held when it is on the target and port
    // that are about to be restored: the next draw can still fold into it. Undertale's door adds a
    // full-screen fade a frame, each first taken as a possible mirrored quarter (one partial-alpha
    // draw, unflipped), and letting each out here blended the dozen of them one by one again.
    bool sameTarget = layers == 0 && swr->fb == fb && swr->fbPitch == pitch && swr->portX == port[0] &&
                      swr->portY == port[1] && swr->portW == port[2] && swr->portH == port[3] &&
                      swr->maxX == port[4] && swr->maxY == port[5];
    if (!sameTarget) swrOverlayFlushHeld(swr);
    
    swr->fb = fb;
    swr->fbPitch = pitch;
    swr->portX = port[0]; swr->portY = port[1]; swr->portW = port[2]; swr->portH = port[3];
    swr->maxX = port[4]; swr->maxY = port[5];
    swr->blendMode = blendMode;
    swr->mirrorReplaying = false;
    swr->uniformValid = false;
}

// Holds the draw back if it can be a quarter of a mirrored layer. Takes the
// draw as it was asked for (call) and as it came out of clipping. Returns
// false if the caller has to draw it; nothing is held then.
static bool swrMirrorHold(SWRenderer* swr, const SWSpriteCall* call, int dx, int dy, int dw, int dh,
                          bool flipX, bool flipY, int sx, int sy, int xstep, int ystep, int unit)
{
    if (swrGridHeld()) return false; // nothing is held over a held grid (see SWRenderer_drawSpriteGrid)
    bool eligible = swrMirrorMerge && swr->blendMode == bm_normal && swrIsPartialAlpha(call->alpha) &&
                    dw * dh >= SW_MIRROR_MIN_PIXELS && dw <= SWR_MIRROR_MAX_W && xstep <= unit && ystep <= unit;
    if (!eligible) {
        // A draw too faint to change anything (alphaBlend skips it) is no reason to let a stack out.
        bool invisible = swr->blendMode == bm_normal && call->alpha < 4;
        if (invisible && (swr->mirrorLayers > 0 || swr->mirrorStage > 0)) return true;
        swrMirrorFlush(swr);
        return false;
    }
    
    int stage = swr->mirrorStage;
    if (stage > 0)
    {
        // The quarters follow the unflipped one anticlockwise: left, above left, above.
        SWMirrorLayer* held = &swr->mirrorStack[swr->mirrorLayers];
        const SWSpriteCall* first = &held->calls[0];
        int wantX = (stage == 3) ? swr->mirrorCx : swr->mirrorCx - swr->mirrorW;
        int wantY = (stage == 1) ? swr->mirrorCy : swr->mirrorCy - swr->mirrorH;
        bool match = swr->fb == swr->mirrorFb && swr->fbPitch == swr->mirrorPitch &&
                     flipX == (stage != 3) && flipY == (stage != 1) &&
                     dx == wantX && dy == wantY && dw == swr->mirrorW && dh == swr->mirrorH &&
                     call->texture == first->texture && call->alpha == first->alpha &&
                     call->tintColor == first->tintColor &&
                     sx == held->sx && sy == held->sy && xstep == held->xstep && ystep == held->ystep;
        if (match) {
            held->calls[stage] = *call;
            if (stage == 3) {
                swr->mirrorLayers++;
                swr->mirrorStage = 0;
            } else
                swr->mirrorStage = stage + 1;
            return true;
        }
        swrMirrorFlush(swr); // not a mirrored layer after all; this draw may start one
    }
    
    if (flipX || flipY) {
        swrMirrorFlush(swr);
        return false;
    }
    
    bool sameQuad = swr->mirrorLayers > 0 && swr->fb == swr->mirrorFb && swr->fbPitch == swr->mirrorPitch &&
                    dx == swr->mirrorCx && dy == swr->mirrorCy && dw == swr->mirrorW && dh == swr->mirrorH;
    if (!sameQuad || swr->mirrorLayers >= SW_MIRROR_MAX_LAYERS)
        swrMirrorFlush(swr);
    if (swr->mirrorLayers == 0) {
        swr->mirrorFb = swr->fb;
        swr->mirrorPitch = swr->fbPitch;
        swr->mirrorPort[0] = swr->portX; swr->mirrorPort[1] = swr->portY;
        swr->mirrorPort[2] = swr->portW; swr->mirrorPort[3] = swr->portH;
        swr->mirrorPort[4] = swr->maxX; swr->mirrorPort[5] = swr->maxY;
        swr->mirrorCx = dx; swr->mirrorCy = dy; swr->mirrorW = dw; swr->mirrorH = dh;
        // Known only if nothing is waiting to be drawn underneath.
        swr->mirrorUnderKnown = swr->uniformValid && swr->fb == swr->mainFb && swr->overlayCount == 0;
        swr->mirrorUnder = swr->uniformColor;
    }
    SWMirrorLayer* held = &swr->mirrorStack[swr->mirrorLayers];
    held->solid = false;
    held->sx = sx; held->sy = sy;
    held->xstep = xstep; held->ystep = ystep;
    held->calls[0] = *call;
    swr->mirrorStage = 1;
    return true;
}

// A translucent fill of exactly the area a held stack covers joins the stack
// as one more layer. Takes swrFillRectangle's arguments; returns false if the
// fill has to be drawn.
bool swrMirrorHoldFill(Renderer* renderer, float x1, float y1, float x2, float y2, uintpixel_t pxcolor, float alpha)
{
    SWRenderer* swr = (SWRenderer*) renderer;
    if (UNLIKELY(swr->layerBatchPending)) swrLayerBatchSettle(swr); // gathered layers are older than this draw, which may be held
    if (swr->mirrorLayers == 0 || swr->mirrorStage != 0 || swr->mirrorLayers >= SW_MIRROR_MAX_LAYERS) return false;
    if (swr->fb != swr->mirrorFb || swr->fbPitch != swr->mirrorPitch || swr->blendMode != bm_normal) return false;
    int alphaInt = swrIntAlpha(alpha);
    if (!swrIsPartialAlpha(alphaInt)) return false;
    
    // The area swrFillRectangle would cover, clipped as swrDrawHLineInt clips it.
    swrTransformPosIfNeeded(swr, &x1, &y1);
    swrTransformPosIfNeeded(swr, &x2, &y2);
    int x1i = swrFloor(x1), x2i = swrCeiling(x2), y1i = swrFloor(y1), y2i = swrCeiling(y2);
    int xd = x2i - x1i, yd = y2i - y1i;
    if (xd < 0) { x1i = x2i; xd = -xd; }
    if (yd < 0) { y1i = y2i; yd = -yd; }
    if (xd <= 0 || yd <= 0) return false;
    int left = x1i < swr->portX ? swr->portX : x1i;
    int right = x1i + xd >= swr->maxX ? swr->maxX : x1i + xd;
    int top = y1i < swr->portY ? swr->portY : y1i;
    int bottom = y1i + yd + 1 > swr->maxY ? swr->maxY : y1i + yd + 1;
    
    if (left != swr->mirrorCx - swr->mirrorW || right != swr->mirrorCx + swr->mirrorW ||
        top != swr->mirrorCy - swr->mirrorH || bottom != swr->mirrorCy + swr->mirrorH)
        return false;
    
    SWMirrorLayer* held = &swr->mirrorStack[swr->mirrorLayers++];
    held->solid = true;
    held->calls[0].tintColor = pxcolor;
    held->calls[0].alpha = alphaInt;
    return true;
}
#endif

#if defined(SW_HAS_PREMUL_BLEND) && PIXEL_SIZE == 16
// Layer batches. A game can build a backdrop out of many translucent pieces
// of one picture: Undertale's Asriel fights draw parts of spr_asrielbg 78
// times a frame (battlegroup 255: 39 strips enlarged 1 to 39 times, each
// again mirrored) or six times (256), all with the frame's one tint and
// alpha: up to six screens of read-blend-write. Yet the picture that comes
// out is simple: a few tens of thousands of runs of some ninety colours, and
// nine pixels in ten are the colour of the pixel above them, because an
// enlarged layer shows the same texels for several rows and the picture
// itself changes slowly.
//
// What a pixel ends as depends only on the texels that land on it, in order,
// on the tint and alpha, and on the colour underneath. Which texels those are
// is asked of the draw itself: swrDrawSpriteUnpinned, told to plan
// (swr->pipePlan), clips a draw and says where it would put it and how it
// would step through the texture, and its translucent rows then read
// buffer[(sy + (y * ystep >> 14)) * width + sx + (x' * xstep >> 14)] for
// pixel (x, y) of the clipped rectangle, x' counted from the right when
// flipped. So each layer shows, on a row of the screen, a row of blocks: one
// texel each, a few pixels wide.
//
// The part draws of a registered texture item (SWRenderer_setLayerBatchSprites)
// are gathered instead of drawn, until anything else draws. They are then put
// down a row of the screen at a time. The block edges of all the layers cut a
// row into cells, each one colour, with the same block of each layer over it
// on every row. Each layer's blocks are compared with the ones it showed on
// the row above, the cells under the blocks that differ are worked out again,
// the rest of the row is the row above, and the row is written out whole: no
// reads of the frame buffer, one write a pixel, and work only where the
// picture changes going down.
//
// A cell is worked out as its pixels would have been: `under` through the
// chain of blends, one a layer (swrBlendPremultiplied, or swrBlendHalf where
// the rows use it). A picture of a dozen colours leaves few colours on the
// way, so each blend is done once a frame and looked up after that: the
// colours met are states, and a table says which state a tint leads to from
// which. A set of draws that is its own mirror image is worked out for one
// side and written for both, also when a shaken view has moved the axis off
// the middle and clipped the two sides differently.
//
// That needs what is underneath to be one known colour, which the dirty-tile
// map says (see SWDirtyBuffer); pixels in tiles something was already drawn
// in are worked out one by one from what is there. A set of draws seen for
// the first time (its rectangles and steps; where in the texture it reads may
// differ from frame to frame) goes down the ordinary way and is checked,
// pixel for pixel, against what this would have made of it; one that does
// not agree is never put down this way. Anything the plans do not describe is
// drawn as it was asked for.
//
// A shaken view moves the whole set sideways. Where the set made ready has
// passed its check and the new one is it moved, it is not made ready and
// checked again: the rows of the one that is ready are written moved. That is
// proven from the plans first, draw by draw and texel column by texel column:
// within the columns both sets reach, every draw covers exactly its moved
// rectangle, on the same rows, reading for each column the texel its moved
// column reads (with the draw's own sx). The few columns the move brings in
// from beyond the edge are drawn the ordinary way, clipped to them, after
// planning those clipped draws too and finding each column's texel the same.
//
// Nothing is kept from frame to frame but the layers' block rows, the cells
// and the state table (some 75 KB, remade when the draws change, in a pass
// over the layers' widths: there is nothing to build up over frames).
// BS_NO_LAYER_BATCH=1 (desktop) turns the gathering off;
// BS_CHECK_LAYER_BATCH=1 makes every frame both ways and stops on a
// difference; BS_LAYER_BATCH_NO_MIRROR=1 turns the mirror shortcut off, so
// each half is worked out on its own; BS_LAYER_BATCH_NO_SHIFT=1 turns the
// moved sets off, so a shaken view's set is made ready and checked as a new one.
#define SW_LAYER_MAX_CALLS 96
#define SW_LAYER_UNIT (1 << 14)
#define SW_LAYER_CHECKED 64   // sets of draws that have passed their check are remembered, this many
#define SW_LAYER_TINTS 32    // the frame's tints: one per colour of the picture met so far (slot 0 is none)
#define SW_LAYER_TINT_SLOTS 64
#define SW_LAYER_STATES 512  // the colours met on the way through the layers this frame
#define SW_LAYER_STATE_SLOTS 1024
#define SW_LAYER_SPANS 256

typedef struct {
    float dx, dy, dw, dh;
    SWTexture* texture;
    int sx, sy, sw, sh;
    uint32_t tintColor;
    float alpha;
} SWLayerAsk;

// A draw as swrDrawSpriteUnpinned would make it: its clipped rectangle and how it steps through the texture.
typedef struct {
    int dx, dy, dw, dh, sx, sy, xstep, ystep;
    bool flipX;
} SWLayerPlan;

// A layer while its rows are worked out.
typedef struct {
    int blocks;              // texels it shows across
    uint16_t* start;         // start[b]: the first x' of block b; start[blocks] is dw
    uintpixel_t* shown;      // the texels of the row it showed last
    uint8_t* tinted;         // and which of the frame's tints each is (b->tints); 0 for a texel that is not opaque,
                             // and all 0 while the layer has no row
    uint16_t* cellEdge;      // cellEdge[b]: the cell at block b's edge on the side x' counts from; cellEdge[blocks] its far end
    int origin, sign;        // x' is (x - origin) * sign
    int row;                 // which row of the texture that was; -1 before the first
    bool active;             // whether the screen row being worked out is one of its
    bool twin;               // a mirrored set's layer on the side that is not worked out: its twin stands for it
    int partner;             // that twin's index, for a layer of a mirrored set that has rows
    int twinShift;           // how far along its twin reads from where the layer itself reads (its sx less the layer's)
} SWLayerRows;

typedef struct { uintpixel_t pixel, tinted; uint32_t redBlue, green; } SWLayerTint;

typedef struct SWLayerBatch {
    // The draws gathered: as swrDrawSprite was asked for them, and as it would have passed them on.
    int count;
    SWLayerAsk asks[SW_LAYER_MAX_CALLS];
    SWSpriteCall calls[SW_LAYER_MAX_CALLS];
    SWLayerPlan plans[SW_LAYER_MAX_CALLS];
    bool busy; // gathered draws are being made, or planned: nothing is taken
    // What was made for the set of draws seen last (their plans but for sx and sy).
    bool ready;
    int keptCount, width, height;
    SWLayerPlan kept[SW_LAYER_MAX_CALLS];
    struct { int dx, dy, dw, dh; } keptAt[SW_LAYER_MAX_CALLS]; // and the draws as they were passed on, unclipped
    uint32_t keptHash;          // its swrLayerBatchHash
    SWLayerPlan moved[SW_LAYER_MAX_CALLS]; // a moved set (a shaken view): the kept plans with the sx and sy the rows read
    struct { bool twin; int partner, twinShift; } keptTwins[SW_LAYER_MAX_CALLS]; // the kept set's, while a new set's mirror is looked for
    SWLayerRows rows[SW_LAYER_MAX_CALLS];
    void* pool;                 // the layers' start[], shown[] and cellEdge[]
    uint8_t* tintPool;          // and their tinted[]
    size_t tintBytes;
    int liveCount;              // the layers that have rows of their own (not clipped away, not twins)
    uint8_t live[SW_LAYER_MAX_CALLS];
    int zones;                  // stretches of a row covered by one list of layers
    uint16_t* zoneX;            // zones + 1 edges
    uint16_t* zoneFirst;        // zones + 1 offsets into zoneLayers
    uint8_t* zoneLayers;        // the layers of each zone, in drawing order
    uint8_t* zoneAt;            // each column's zone
    uintpixel_t* out;           // the row being worked out
    // A set of draws that is its own mirror image (each unflipped layer has a flipped twin on the other side
    // of one axis, and no layer crosses it) is worked out for one side only: column x and column
    // mirror - 1 - x end the same. The twins then have no rows of their own (rows[].twin). A shaken view moves
    // the axis off the middle of the screen; the side worked out is then the one with more of it left, the
    // unflipped or the flipped (mirrorFlipped), and the other is its image as far as the clip lets it reach.
    bool mirrored, mirrorFlipped;
    int mirror;
    int clipLeft, clipRight;    // the columns the draws were clipped to when the set was made ready
    int clipTop, clipBottom;    // and the rows
    uintpixel_t* outMirror;     // b->out as the other half shows it: outMirror[mirror - 1 - x] is out[x]
    uint32_t* dirty;            // its cells that have to be worked out again, a bit each
    // A row falls into cells: the columns between two neighbouring edges of any layer's blocks. A cell is one
    // colour, and which block of each layer lies over it never changes.
    int cells;
    uint16_t* cellX;            // cells + 1 edges
    uint16_t* cellAt;           // each column's cell (and, for the column past the last, the cell count)
    uint32_t* cellFirst;        // cells + 1 offsets into cellRefs
    uint16_t* cellRefs;         // for each cell, where in tintPool each layer over it keeps its block's tint, in drawing order
    // The colours a pixel passes through from layer to layer are few. Each is a state, and next[] says which state
    // a tint leads to from which (plus one; 0 until it has been worked out), so a layer is a look-up.
    uint16_t* next;             // SW_LAYER_STATES * SW_LAYER_TINTS
    uintpixel_t stateColor[SW_LAYER_STATES];
    uint16_t stateSlots[SW_LAYER_STATE_SLOTS];
    int stateCount;
    // The stretches of a row the layers have, as of the last row a layer began or ended on.
    int spanCount;
    uint16_t spanFrom[SW_LAYER_SPANS], spanTo[SW_LAYER_SPANS];
    uint8_t spanSide[SW_LAYER_SPANS];
    int y0, y1;                 // the screen rows any layer has
    uint32_t tiles[SWR_DIRTY_MAX_ROWS]; // the tiles any layer covers
    uint32_t tileCount;
    size_t bytes;
    // This frame's tint of the texels met so far, and where each texel colour's is.
    SWLayerTint tints[SW_LAYER_TINTS];
    int tintCount;
    bool tintOverflow;          // the picture has more colours than there are tints: the layers' tint numbers are not used
    struct { uintpixel_t pixel; uint8_t index; } tintSlots[SW_LAYER_TINT_SLOTS];
    // Sets of draws that passed their check, and ones that failed it.
    uint32_t checked[SW_LAYER_CHECKED];
    int checkedCount, checkedNext;
    uint32_t refused[4];
    int refusedCount;
    bool given;                 // too many kinds of sets failed: none are tried any more
    uint32_t used, drawn, moves; // frames made from the rows, made the ordinary way, and made from moved rows
    // The last mirrored set made ready that passed its check, to move from when the kept set cannot be moved.
    int homeCount;              // 0: none
    uint32_t homeHash;
    SWLayerPlan homePlans[SW_LAYER_MAX_CALLS];
    SWSpriteCall homeCalls[SW_LAYER_MAX_CALLS];
} SWLayerBatch;

static void swrLayerBatchDrop(SWLayerBatch* b)
{
    free(b->pool); free(b->zoneX); free(b->zoneFirst); free(b->zoneLayers); free(b->zoneAt); free(b->out); free(b->dirty); free(b->outMirror);
    free(b->tintPool); free(b->cellX); free(b->cellAt); free(b->cellFirst); free(b->cellRefs); free(b->next);
    b->tintPool = NULL; b->cellX = NULL; b->cellAt = NULL; b->cellFirst = NULL; b->cellRefs = NULL; b->next = NULL;
    b->pool = NULL; b->zoneX = NULL; b->zoneFirst = NULL; b->zoneLayers = NULL; b->zoneAt = NULL; b->out = NULL; b->dirty = NULL; b->outMirror = NULL;
    b->ready = false;
    b->bytes = 0;
}

void swrLayerBatchFree(SWRenderer* swr)
{
    swr->layerBatchPending = false;
    if (swr->layerBatch == NULL) return;
    swrLayerBatchDrop(swr->layerBatch);
    free(swr->layerBatch);
    swr->layerBatch = NULL;
}

size_t swrLayerBatchBytes(const SWRenderer* swr, uint32_t* used, uint32_t* drawn)
{
    const SWLayerBatch* b = swr->layerBatch;
    if (used != NULL) *used = b != NULL ? b->used : 0;
    if (drawn != NULL) *drawn = b != NULL ? b->drawn : 0;
    return b != NULL ? sizeof(*b) + b->bytes : 0;
}

// The gathered draws, the way they were asked for and in their order.
static void swrLayerBatchReplay(SWRenderer* swr, SWLayerBatch* b, int count)
{
    b->busy = true;
    for (int i = 0; i < count; i++) {
        const SWLayerAsk* a = &b->asks[i];
        swrOverlayFlush(swr); // each draw came in through SWRenderer_drawSpritePart, which settles what is held first
        swrDrawSprite((Renderer*) swr, a->dx, a->dy, a->dw, a->dh, a->texture, a->sx, a->sy, a->sw, a->sh, a->tintColor, a->alpha);
    }
    b->busy = false;
    b->drawn++;
}

// Asks swrDrawSpriteUnpinned how it would make a gathered draw, clipped to the port as it stands (b->busy is
// set). False if it is one whose pixels the translucent rows do not make this way, or that would read outside
// its texture's memory. A draw clipped away is planned all zero.
static bool swrLayerBatchPlanOne(SWRenderer* swr, const SWSpriteCall* c, SWLayerPlan* p)
{
    SWPipeLayer plan;
    memset(&plan, 0, sizeof(plan));
    swr->pipePlan = &plan;
    swrDrawSpriteInternal((Renderer*) swr, c->dx, c->dy, c->dw, c->dh, c->texture, c->sx, c->sy, c->sw, c->sh,
                          c->tintColor, c->alpha, false, SWR_CONTRAST_NONE);
    swr->pipePlan = NULL;
    memset(p, 0, sizeof(*p));
    if (plan.dw <= 0 || plan.dh <= 0) return true; // clipped away: it draws nothing
    // Not flipped upside down (the plan does not say), not shrunk, not from a half-size copy.
    if (c->dh < 0 || plan.coverage != NULL || plan.box || plan.pixels != c->texture->buffer ||
        plan.xstep <= 0 || plan.ystep <= 0 || plan.xstep > SW_LAYER_UNIT || plan.ystep > SW_LAYER_UNIT ||
        plan.dx < 0 || plan.dy < 0 || plan.dx + plan.dw > swr->mainWidth || plan.dy + plan.dh > swr->mainHeight) return false;
    // The rows read buffer[row * width + sx + column], as the draw does. The draw has clipped its source to
    // the texture by now, so every read is inside the row it names; a plan that says otherwise is not taken.
    int lastCol = plan.sx + (int) (((int32_t) (plan.dw - 1) * plan.xstep) >> 14);
    int lastRow = plan.sy + (int) (((int32_t) (plan.dh - 1) * plan.ystep) >> 14);
    if (plan.sx < 0 || plan.sy < 0 || lastCol >= c->texture->width || lastRow >= c->texture->height) return false;
    p->dx = plan.dx; p->dy = plan.dy; p->dw = plan.dw; p->dh = plan.dh;
    p->sx = plan.sx; p->sy = plan.sy; p->xstep = plan.xstep; p->ystep = plan.ystep;
    p->flipX = plan.flipX;
    return true;
}

// Plans each gathered draw (swrLayerBatchPlanOne). False if any is not one the rows make.
static bool swrLayerBatchPlan(SWRenderer* swr, SWLayerBatch* b, int count)
{
    bool ok = true;
    b->busy = true;
    for (int i = 0; i < count && ok; i++) ok = swrLayerBatchPlanOne(swr, &b->calls[i], &b->plans[i]);
    b->busy = false;
    return ok;
}

// The set of draws by its rectangles and steps. Where each reads in the texture is left out: a backdrop slides.
static uint32_t swrLayerBatchHash(const SWRenderer* swr, const SWLayerBatch* b, int count)
{
    uint32_t h = 2166136261u;
#define SW_LAYER_MIX(v) do { h ^= (uint32_t) (v); h *= 16777619u; } while (0)
    for (int i = 0; i < count; i++) {
        const SWLayerPlan* p = &b->plans[i];
        SW_LAYER_MIX(p->dw);
        if (p->dw == 0) continue; // draws nothing
        SW_LAYER_MIX(p->dx); SW_LAYER_MIX(p->dy); SW_LAYER_MIX(p->dh);
        SW_LAYER_MIX(p->xstep); SW_LAYER_MIX(p->ystep); SW_LAYER_MIX(p->flipX);
    }
    SW_LAYER_MIX(count); SW_LAYER_MIX(swr->mainWidth); SW_LAYER_MIX(swr->mainHeight); SW_LAYER_MIX(swrFavorSpeed);
    SW_LAYER_MIX(b->mirrored ? b->mirror : -1);
    SW_LAYER_MIX(b->mirrored && b->mirrorFlipped);
#undef SW_LAYER_MIX
    return h != 0 ? h : 1;
}

// The columns a draw into the main buffer is clipped to (swrDrawSpriteUnpinned's port), within the buffer.
static int swrLayerClipLeft(const SWRenderer* swr) { return swr->portX > 0 ? swr->portX : 0; }
static int swrLayerClipRight(const SWRenderer* swr)
{
    int right = swr->portX + swr->portW;
    return right < swr->mainWidth ? right : swr->mainWidth;
}

static int swrLayerClipTop(const SWRenderer* swr) { return swr->portY > 0 ? swr->portY : 0; }
static int swrLayerClipBottom(const SWRenderer* swr)
{
    int bottom = swr->portY + swr->portH;
    return bottom < swr->mainHeight ? bottom : swr->mainHeight;
}

static bool swrLayerBatchSame(const SWRenderer* swr, const SWLayerBatch* b, int count)
{
    if (!b->ready || count != b->keptCount || b->width != swr->mainWidth || b->height != swr->mainHeight) return false;
    for (int i = 0; i < count; i++) {
        const SWLayerPlan* p = &b->plans[i];
        const SWLayerPlan* k = &b->kept[i];
        if (p->dx != k->dx || p->dy != k->dy || p->dw != k->dw || p->dh != k->dh ||
            p->xstep != k->xstep || p->ystep != k->ystep || p->flipX != k->flipX)
            return false;
        // A mirrored set stays one only while each twin reads the texels its layer reads.
        if (b->mirrored && p->dw != 0 && !b->rows[i].twin) {
            const SWLayerPlan* q = &b->plans[b->rows[i].partner];
            if (b->calls[b->rows[i].partner].texture != b->calls[i].texture) return false;
            if (q->dw != 0 && (q->sx - p->sx != b->rows[i].twinShift || q->sy != p->sy)) return false;
        }
    }
    if (b->mirrored && (b->clipLeft != swrLayerClipLeft(swr) || b->clipRight != swrLayerClipRight(swr))) return false;
    return true;
}

// The texel column a planned draw reads for a column of the screen it covers (as the rows work it out).
static int swrLayerTexelColumn(const SWLayerPlan* p, int x)
{
    int along = p->flipX ? p->dx + p->dw - 1 - x : x - p->dx;
    return p->sx + (int) (((int32_t) along * p->xstep) >> 14);
}

// And the texel row for a row of the screen.
static int swrLayerTexelRow(const SWLayerPlan* p, int y)
{
    return p->sy + (int) (((int32_t) (y - p->dy) * p->ystep) >> 14);
}

// Whether the planned draws are their own mirror image: every unflipped one is followed by its flipped twin
// (the twins in their layers' order), asked for as the same picture the same size the other side of one axis.
// The draws as clipped need not be alike: a shaken view puts the axis off the middle, and one side keeps more
// than the other. So one side is found, the unflipped ones or else the flipped ones, of which each twin is
// exactly the image as far as the clip lets it reach: its rectangle that one's turned over and clipped, its
// rows the same rows, and every column of it the texel the column across the axis reads. That side gets rows;
// nothing may cross between the sides.
static bool swrLayerBatchMirror(const SWRenderer* swr, SWLayerBatch* b, int count, int* axis)
{
    int clipLeft = swrLayerClipLeft(swr), clipRight = swrLayerClipRight(swr);
    for (int i = 0; i < count; i++) b->rows[i].twin = false;
    // The pairs, by what was asked for.
    uint8_t plain[SW_LAYER_MAX_CALLS / 2], flipped[SW_LAYER_MAX_CALLS / 2];
    int pairs = 0, lastTwin = -1, mirror = 0;
    for (int i = 0; i < count; i++) {
        const SWSpriteCall* c = &b->calls[i];
        if (c->dw < 0) continue;
        int twin = -1;
        for (int j = lastTwin + 1; j < count && twin < 0; j++) if (b->calls[j].dw < 0) twin = j;
        if (twin < 0 || pairs == SW_LAYER_MAX_CALLS / 2) return false;
        const SWSpriteCall* t = &b->calls[twin];
        if (t->dw != -c->dw || t->dy != c->dy || t->dh != c->dh || t->texture != c->texture || c->dh < 0) return false;
        int sum = c->dx + t->dx; // an unflipped draw's left edge and its twin's right edge are the axis apart
        if (pairs > 0 && sum != mirror) return false;
        mirror = sum;
        plain[pairs] = (uint8_t) i;
        flipped[pairs++] = (uint8_t) twin;
        lastTwin = twin;
    }
    if (pairs == 0 || pairs * 2 != count) return false;
    for (int side = 0; side < 2; side++) {
        // side 0: the unflipped draws have the rows; side 1: the flipped ones.
        bool fits = true;
        int ownLeft = 1 << 30, ownRight = 0, imageLeft = 1 << 30, imageRight = 0, own = 0;
        for (int n = 0; n < pairs && fits; n++) {
            const SWLayerPlan* r = &b->plans[side ? flipped[n] : plain[n]];
            const SWLayerPlan* s = &b->plans[side ? plain[n] : flipped[n]];
            if (r->dw == 0) { fits = s->dw == 0; continue; }
            own++;
            if (r->dx < ownLeft) ownLeft = r->dx;
            if (r->dx + r->dw > ownRight) ownRight = r->dx + r->dw;
            int left = mirror - (r->dx + r->dw), right = mirror - r->dx;
            if (left < clipLeft) left = clipLeft;
            if (right > clipRight) right = clipRight;
            if (right <= left) { fits = s->dw == 0; continue; }
            fits = s->dw != 0 && s->dx == left && s->dx + s->dw == right && s->dy == r->dy && s->dh == r->dh &&
                   s->sy == r->sy && s->ystep == r->ystep;
            for (int x = left; x < right && fits; x++) fits = swrLayerTexelColumn(s, x) == swrLayerTexelColumn(r, mirror - 1 - x);
            if (left < imageLeft) imageLeft = left;
            if (right > imageRight) imageRight = right;
        }
        if (!fits || own == 0 || !(imageRight == 0 || ownRight <= imageLeft || imageRight <= ownLeft)) continue;
        for (int n = 0; n < pairs; n++) {
            int has = side ? flipped[n] : plain[n], image = side ? plain[n] : flipped[n];
            b->rows[image].twin = true;
            b->rows[has].partner = image;
            b->rows[has].twinShift = b->plans[image].dw != 0 ? b->plans[image].sx - b->plans[has].sx : 0;
        }
        b->mirrorFlipped = side != 0;
        *axis = mirror;
        return true;
    }
    return false;
}

static bool swrLayerBatchNoMirror(void)
{
    static int plain = -1;
    if (plain < 0) plain = getenv("BS_LAYER_BATCH_NO_MIRROR") != NULL;
    return plain != 0;
}

// Whether the planned draws, made ready, would be a set that has passed its check, and whether they would be
// mirrored. The kept set is left as it is.
static bool swrLayerBatchKnown(const SWRenderer* swr, SWLayerBatch* b, int count, bool* mirrored)
{
    for (int i = 0; i < b->keptCount; i++) {
        b->keptTwins[i].twin = b->rows[i].twin;
        b->keptTwins[i].partner = b->rows[i].partner;
        b->keptTwins[i].twinShift = b->rows[i].twinShift;
    }
    bool keptMirrored = b->mirrored, keptFlipped = b->mirrorFlipped;
    int keptMirror = b->mirror;
    b->mirror = 0;
    b->mirrorFlipped = false;
    b->mirrored = !swrLayerBatchNoMirror() && swrLayerBatchMirror(swr, b, count, &b->mirror);
    *mirrored = b->mirrored;
    uint32_t hash = swrLayerBatchHash(swr, b, count);
    b->mirrored = keptMirrored; b->mirrorFlipped = keptFlipped; b->mirror = keptMirror;
    for (int i = 0; i < b->keptCount; i++) {
        b->rows[i].twin = b->keptTwins[i].twin;
        b->rows[i].partner = b->keptTwins[i].partner;
        b->rows[i].twinShift = b->keptTwins[i].twinShift;
    }
    for (int i = 0; i < b->checkedCount; i++) if (b->checked[i] == hash) return true;
    return false;
}

// Makes ready for the planned draws: where each layer's blocks start, and which layers lie over each stretch
// of a row. A pass over the layers' widths, done again whenever the set of draws changes (a shaken view).
static bool swrLayerBatchSetUp(SWRenderer* swr, SWLayerBatch* b, int count)
{
    swrLayerBatchDrop(b);
    int width = swr->mainWidth, height = swr->mainHeight;
    size_t entries = 0, tintBytes = 0;
    int edges = 2, live = 0;
    b->mirror = 0;
    b->mirrorFlipped = false;
    b->clipLeft = swrLayerClipLeft(swr); b->clipRight = swrLayerClipRight(swr);
    b->clipTop = swrLayerClipTop(swr); b->clipBottom = swrLayerClipBottom(swr);
    b->mirrored = !swrLayerBatchNoMirror() && swrLayerBatchMirror(swr, b, count, &b->mirror);
    if (!b->mirrored) for (int i = 0; i < count; i++) b->rows[i].twin = false;
    for (int i = 0; i < count; i++) {
        const SWLayerPlan* p = &b->plans[i];
        b->rows[i].blocks = 0;
        if (p->dw == 0 || b->rows[i].twin) continue;
        int blocks = (int) (((int32_t) (p->dw - 1) * p->xstep) >> 14) + 1;
        b->rows[i].blocks = blocks;
        entries += (size_t) blocks * 3 + 2;
        tintBytes += (size_t) blocks;
        edges += 2;
        live++;
    }
    if (live == 0 || live > 255 || tintBytes > 65535) return false;
    uint16_t* pool = (uint16_t*) malloc(entries * sizeof(uint16_t));
    b->pool = pool;
    uint8_t* tintPool = (uint8_t*) malloc(tintBytes);
    b->tintPool = tintPool;
    b->tintBytes = tintBytes;
    b->cellX = (uint16_t*) malloc((size_t) (width + 1) * sizeof(uint16_t));
    b->cellAt = (uint16_t*) malloc((size_t) (width + 1) * sizeof(uint16_t));
    b->next = (uint16_t*) malloc((size_t) SW_LAYER_STATES * SW_LAYER_TINTS * sizeof(uint16_t));
    b->zoneX = (uint16_t*) malloc((size_t) edges * sizeof(uint16_t));
    b->zoneFirst = (uint16_t*) malloc((size_t) edges * sizeof(uint16_t));
    b->zoneLayers = (uint8_t*) malloc((size_t) edges * (size_t) count);
    b->zoneAt = (uint8_t*) malloc((size_t) width);
    b->out = (uintpixel_t*) malloc((size_t) width * sizeof(uintpixel_t));
    b->dirty = (uint32_t*) malloc((size_t) ((width + 31) / 32) * sizeof(uint32_t));
    b->outMirror = (uintpixel_t*) malloc((size_t) width * sizeof(uintpixel_t));
    if (tintPool == NULL || b->cellX == NULL || b->cellAt == NULL || b->next == NULL || pool == NULL || b->zoneX == NULL || b->zoneFirst == NULL || b->zoneLayers == NULL || b->zoneAt == NULL ||
        b->out == NULL || b->dirty == NULL || b->outMirror == NULL || edges > 256) {
        swrLayerBatchDrop(b);
        return false;
    }
    b->bytes = entries * sizeof(uint16_t) + tintBytes + (size_t) edges * 2 * sizeof(uint16_t) + (size_t) edges * (size_t) count +
               (size_t) width + 2 * (size_t) width * sizeof(uintpixel_t) + (size_t) ((width + 31) / 32) * sizeof(uint32_t) +
               2 * (size_t) (width + 1) * sizeof(uint16_t) + (size_t) SW_LAYER_STATES * SW_LAYER_TINTS * sizeof(uint16_t);
    // (cellAt holds a mark at each column where a cell begins until the cells are numbered below.)
    uint16_t* edgeAt = b->cellAt;
    memset(edgeAt, 0, (size_t) (width + 1) * sizeof(uint16_t));
    // Block starts: block b is the pixels x' with (x' * xstep) >> 14 == b, as the draw's rows step.
    int edgeCount = 0;
    b->zoneX[edgeCount++] = 0;
    b->zoneX[edgeCount++] = (uint16_t) width;
    b->y0 = height; b->y1 = 0;
    memset(b->tiles, 0, sizeof(b->tiles));
    for (int i = 0; i < count; i++) {
        const SWLayerPlan* p = &b->plans[i];
        SWLayerRows* r = &b->rows[i];
        r->row = -1;
        r->active = false;
        if (p->dw != 0) {
            // (A twin's rectangle too: its tiles and rows are the set's.)
            if (p->dy < b->y0) b->y0 = p->dy;
            if (p->dy + p->dh > b->y1) b->y1 = p->dy + p->dh;
            uint32_t mask = swrDirtyMask(p->dx, p->dx + p->dw);
            for (int t = p->dy >> SWR_DIRTY_TILE_H_SHIFT; t <= (p->dy + p->dh - 1) >> SWR_DIRTY_TILE_H_SHIFT; t++) b->tiles[t] |= mask;
        }
        if (p->dw == 0 || r->twin) { r->start = NULL; r->shown = NULL; continue; }
        r->start = pool; pool += r->blocks + 1;
        r->shown = (uintpixel_t*) pool; pool += r->blocks;
        r->cellEdge = pool; pool += r->blocks + 1;
        r->tinted = tintPool; tintPool += r->blocks;
        r->origin = p->flipX ? p->dx + p->dw - 1 : p->dx;
        r->sign = p->flipX ? -1 : 1;
        int last = -1;
        for (int x = 0; x < p->dw; x++) {
            int block = (int) (((int32_t) x * p->xstep) >> 14);
            if (block != last) {
                r->start[block] = (uint16_t) x;
                last = block;
                // A block begins at this x' and so, on the screen, at this column (its left edge either way round).
                int column = p->flipX ? p->dx + p->dw - x : p->dx + x;
                if (column < width) edgeAt[column] = 1;
            }
        }
        r->start[r->blocks] = (uint16_t) p->dw;
        if (p->flipX) edgeAt[p->dx] = 1;
        b->zoneX[edgeCount++] = (uint16_t) p->dx;
        b->zoneX[edgeCount++] = (uint16_t) (p->dx + p->dw);
    }
    b->tileCount = 0;
    for (int t = 0; t < SWR_DIRTY_MAX_ROWS; t++) b->tileCount += (uint32_t) swrBitCount(b->tiles[t]);
    // The edges in order, each once; then the layers over each stretch between two of them.
    for (int i = 1; i < edgeCount; i++) {
        uint16_t edge = b->zoneX[i];
        int j = i;
        while (j > 0 && b->zoneX[j - 1] > edge) { b->zoneX[j] = b->zoneX[j - 1]; j--; }
        b->zoneX[j] = edge;
    }
    int unique = 1;
    for (int i = 1; i < edgeCount; i++) if (b->zoneX[i] != b->zoneX[unique - 1]) b->zoneX[unique++] = b->zoneX[i];
    b->zones = unique - 1;
    int filled = 0;
    for (int z = 0; z < b->zones; z++) {
        b->zoneFirst[z] = (uint16_t) filled;
        int x = b->zoneX[z];
        for (int i = 0; i < count; i++) {
            const SWLayerPlan* p = &b->plans[i];
            if (p->dw != 0 && !b->rows[i].twin && x >= p->dx && x < p->dx + p->dw) b->zoneLayers[filled++] = (uint8_t) i;
        }
        for (int at = x; at < b->zoneX[z + 1]; at++) b->zoneAt[at] = (uint8_t) z;
    }
    b->zoneFirst[b->zones] = (uint16_t) filled;
    b->liveCount = 0;
    for (int i = 0; i < count; i++) if (b->plans[i].dw != 0 && !b->rows[i].twin) b->live[b->liveCount++] = (uint8_t) i;
    // The cells: a new one at every column a block or a zone begins at. Then, for each, the layers over it.
    for (int z = 0; z < b->zones; z++) if (b->zoneX[z] < width) edgeAt[b->zoneX[z]] = 1;
    b->cells = 0;
    size_t refs = 0;
    for (int x = 0; x < width; x++) {
        if (x == 0 || edgeAt[x] != 0) {
            b->cellX[b->cells++] = (uint16_t) x;
            int z = b->zoneAt[x];
            refs += (size_t) (b->zoneFirst[z + 1] - b->zoneFirst[z]);
        }
        b->cellAt[x] = (uint16_t) (b->cells - 1);
    }
    b->cellX[b->cells] = (uint16_t) width;
    b->cellAt[width] = (uint16_t) b->cells;
    b->cellFirst = (uint32_t*) malloc((size_t) (b->cells + 1) * sizeof(uint32_t));
    b->cellRefs = (uint16_t*) malloc((refs + 1) * sizeof(uint16_t));
    if (b->cellFirst == NULL || b->cellRefs == NULL) {
        swrLayerBatchDrop(b);
        return false;
    }
    b->bytes += (size_t) (b->cells + 1) * sizeof(uint32_t) + (refs + 1) * sizeof(uint16_t);
    refs = 0;
    for (int c = 0; c < b->cells; c++) {
        b->cellFirst[c] = (uint32_t) refs;
        int x = b->cellX[c], z = b->zoneAt[x];
        for (int at = b->zoneFirst[z]; at < b->zoneFirst[z + 1]; at++) {
            int k = b->zoneLayers[at];
            const SWLayerRows* r = &b->rows[k];
            int block = (int) (((int32_t) ((x - r->origin) * r->sign) * b->plans[k].xstep) >> 14);
            b->cellRefs[refs++] = (uint16_t) ((r->tinted - b->tintPool) + block);
        }
    }
    b->cellFirst[b->cells] = (uint32_t) refs;
    for (int at = 0; at < b->liveCount; at++) {
        int k = b->live[at];
        const SWLayerPlan* p = &b->plans[k];
        SWLayerRows* r = &b->rows[k];
        for (int block = 0; block <= r->blocks; block++)
            r->cellEdge[block] = b->cellAt[p->flipX ? p->dx + p->dw - r->start[block] : p->dx + r->start[block]];
    }
    b->keptCount = count;
    memcpy(b->kept, b->plans, (size_t) count * sizeof(b->kept[0]));
    for (int i = 0; i < count; i++) {
        b->keptAt[i].dx = b->calls[i].dx; b->keptAt[i].dy = b->calls[i].dy;
        b->keptAt[i].dw = b->calls[i].dw; b->keptAt[i].dh = b->calls[i].dh;
    }
    b->width = width; b->height = height;
    b->ready = true;
    return true;
}

// Which of the frame's tints a texel has: 0 for one that is not opaque. A tint (the texel through the frame's
// tint colour, premultiplied by its alpha) is worked out once for each of the picture's few colours.
static uint8_t swrLayerBatchTint(SWLayerBatch* b, uintpixel_t pixel, uintpixel_t tintColor, uint32_t alpha)
{
    if (!swrIsOpaque(pixel)) return 0;
    unsigned slot = (pixel ^ (pixel >> 5) ^ (pixel >> 10)) & (SW_LAYER_TINT_SLOTS - 1);
    for (int tries = 0; tries < SW_LAYER_TINT_SLOTS; tries++, slot = (slot + 1) & (SW_LAYER_TINT_SLOTS - 1)) {
        if (b->tintSlots[slot].index != 0 && b->tintSlots[slot].pixel == pixel) return b->tintSlots[slot].index;
        if (b->tintSlots[slot].index == 0) break;
    }
    // A colour not met this frame. With the slots or the tints used up, the last tint is worked out afresh each time.
    int index = b->tintCount < SW_LAYER_TINTS - 1 && b->tintSlots[slot].index == 0 ? ++b->tintCount : SW_LAYER_TINTS - 1;
    SWLayerTint* t = &b->tints[index];
    t->pixel = pixel;
    t->tinted = tint(tintColor, pixel);
    t->redBlue = swrSpreadRedBlue(t->tinted) * alpha;
    t->green = swrGreen(t->tinted) * alpha;
    if (index != SW_LAYER_TINTS - 1) {
        b->tintSlots[slot].pixel = pixel;
        b->tintSlots[slot].index = (uint8_t) index;
    } else b->tintOverflow = true;
    return (uint8_t) index;
}

// What the layers over column x make of `under` on the row being worked out.
static uintpixel_t swrLayerBatchPixel(SWLayerBatch* b, int x, uintpixel_t under, uintpixel_t tintColor, int alpha, bool half)
{
    int z = b->zoneAt[x];
    uint32_t dstalpha = (uint32_t) (256 - alpha);
    uintpixel_t color = under;
    for (int at = b->zoneFirst[z]; at < b->zoneFirst[z + 1]; at++) {
        int k = b->zoneLayers[at];
        const SWLayerRows* r = &b->rows[k];
        if (!r->active) continue;
        int block = (int) (((int32_t) ((x - r->origin) * r->sign) * b->kept[k].xstep) >> 14);
        uintpixel_t pixel = r->shown[block];
        if (!swrIsOpaque(pixel)) continue;
        // (Not from r->tinted: the last tint slot is shared when a picture has more colours than there are slots.)
        uintpixel_t tinted = tint(tintColor, pixel);
        color = half ? swrBlendHalf(color, tinted)
                     : swrBlendPremultiplied(color, swrSpreadRedBlue(tinted) * (uint32_t) alpha, swrGreen(tinted) * (uint32_t) alpha, dstalpha);
    }
    return color;
}

static inline void swrLayerBatchMark(SWLayerBatch* b, int x0, int x1)
{
    // Cells [x0, x1) have to be worked out again.
    int w0 = x0 >> 5, w1 = (x1 - 1) >> 5;
    uint32_t first = 0xFFFFFFFFu << (x0 & 31), last = 0xFFFFFFFFu >> (31 - ((x1 - 1) & 31));
    if (w0 == w1) { b->dirty[w0] |= first & last; return; }
    b->dirty[w0] |= first;
    for (int w = w0 + 1; w < w1; w++) b->dirty[w] = 0xFFFFFFFFu;
    b->dirty[w1] |= last;
}

// The state a colour is: the one it has, or a new one. -1 when there is no room for another.
static int swrLayerBatchState(SWLayerBatch* b, uintpixel_t color)
{
    unsigned slot = (color ^ (color >> 4) ^ (color >> 9)) & (SW_LAYER_STATE_SLOTS - 1);
    while (b->stateSlots[slot] != 0) {
        if (b->stateColor[b->stateSlots[slot] - 1] == color) return b->stateSlots[slot] - 1;
        slot = (slot + 1) & (SW_LAYER_STATE_SLOTS - 1);
    }
    if (b->stateCount == SW_LAYER_STATES) return -1;
    b->stateColor[b->stateCount] = color;
    b->stateSlots[slot] = (uint16_t) (b->stateCount + 1);
    return b->stateCount++;
}

// Works out where a tint leads from a state, and keeps it. 0 when the states are used up; else the state plus one.
static NOINLINE unsigned swrLayerBatchStep(SWLayerBatch* b, unsigned state, unsigned index, uint32_t dstalpha, bool half)
{
    uintpixel_t color = b->stateColor[state];
    if (index != 0) {
        const SWLayerTint* t = &b->tints[index];
        color = half ? swrBlendHalf(color, t->tinted) : swrBlendPremultiplied(color, t->redBlue, t->green, dstalpha);
    }
    int next = swrLayerBatchState(b, color);
    if (next < 0) return 0;
    b->next[state * SW_LAYER_TINTS + index] = (uint16_t) (next + 1);
    return (unsigned) next + 1;
}

// Row y of the screen as the layers make it of `under`, into b->out: the row above, with the cells worked out
// again where a layer shows another texel than it did there. True if a layer began or ended on the row.
static bool swrLayerBatchRow(SWLayerBatch* b, int y, uintpixel_t under, uintpixel_t tintColor, int alpha, bool half)
{
    int words = (b->cells + 31) / 32;
    bool turned = false;
    memset(b->dirty, 0, (size_t) words * sizeof(uint32_t));
    for (int at = 0; at < b->liveCount; at++) {
        int k = b->live[at];
        const SWLayerPlan* p = &b->plans[k];
        SWLayerRows* r = &b->rows[k];
        bool active = y >= p->dy && y < p->dy + p->dh;
        if (active != r->active) {
            // The layer begins or ends on this row: everything under it changes.
            r->active = active;
            r->row = -1;
            turned = true;
            if (!active) memset(r->tinted, 0, (size_t) r->blocks);
            swrLayerBatchMark(b, b->cellAt[p->dx], b->cellAt[p->dx + p->dw]);
        }
        if (!active) continue;
        int row = p->sy + (int) (((int32_t) (y - p->dy) * p->ystep) >> 14);
        if (row == r->row) continue;
        const uintpixel_t* texels = b->calls[k].texture->buffer + (size_t) row * b->calls[k].texture->width + p->sx;
        uintpixel_t* shown = r->shown;
        uint8_t* tinted = r->tinted;
        int blocks = r->blocks;
        // (A texel is most often the colour of the one changed before it.)
        uintpixel_t lastPixel = 0;
        uint8_t lastTint = 0;
        if (r->row < 0) {
            for (int block = 0; block < blocks; block++) {
                uintpixel_t pixel = texels[block];
                shown[block] = pixel;
                if (pixel != lastPixel) { lastPixel = pixel; lastTint = swrLayerBatchTint(b, pixel, tintColor, (uint32_t) alpha); }
                tinted[block] = lastTint;
            }
            swrLayerBatchMark(b, b->cellAt[p->dx], b->cellAt[p->dx + p->dw]);
        } else {
            const uint16_t* cellEdge = r->cellEdge;
            bool flipX = p->flipX;
            for (int block = 0; block < blocks; block++) {
                uintpixel_t pixel = texels[block];
                if (pixel == shown[block]) continue;
                shown[block] = pixel;
                if (pixel != lastPixel) { lastPixel = pixel; lastTint = swrLayerBatchTint(b, pixel, tintColor, (uint32_t) alpha); }
                tinted[block] = lastTint;
                if (flipX) swrLayerBatchMark(b, cellEdge[block + 1], cellEdge[block]);
                else swrLayerBatchMark(b, cellEdge[block], cellEdge[block + 1]);
            }
        }
        r->row = row;
    }
    // The marked cells, each from `under` through the layers over it.
    uint32_t dstalpha = (uint32_t) (256 - alpha);
    bool slow = b->tintOverflow; // more colours than tints: the pixel's own way round
    const uint16_t* cellX = b->cellX;
    const uint16_t* cellRefs = b->cellRefs;
    const uint32_t* cellFirst = b->cellFirst;
    const uint8_t* tintPool = b->tintPool;
    const uint16_t* next = b->next;
    uintpixel_t* out = b->out;
    for (int w = 0; w < words; w++) {
        uint32_t bits = b->dirty[w];
        int c = w << 5;
        for (; bits != 0; bits >>= 1, c++) {
            if (!(bits & 1u)) continue;
            const uint16_t* ref = &cellRefs[cellFirst[c]];
            const uint16_t* end = &cellRefs[cellFirst[c + 1]];
            unsigned state = 0;
            if (!slow) {
                for (; ref < end; ref++) {
                    unsigned index = tintPool[*ref];
                    unsigned to = next[state * SW_LAYER_TINTS + index];
                    if (to == 0) {
                        to = swrLayerBatchStep(b, state, index, dstalpha, half);
                        if (to == 0) break; // no room for the colour
                    }
                    state = to - 1;
                }
            }
            int x = cellX[c], until = cellX[c + 1];
            uintpixel_t color = ref < end ? swrLayerBatchPixel(b, x, under, tintColor, alpha, half) : b->stateColor[state];
            if (b->mirrored) {
                // The image of the cell, as far as it is on the screen.
                int from = b->mirror - until, to = b->mirror - x;
                if (from < 0) from = 0;
                if (to > b->width) to = b->width;
                for (int at = from; at < to; at++) b->outMirror[at] = color;
            }
            do { out[x++] = color; } while (x < until);
        }
    }
    return turned;
}

static void swrLayerBatchBegin(SWLayerBatch* b, uintpixel_t under)
{
    memset(b->tintPool, 0, b->tintBytes);
    memset(b->next, 0, (size_t) SW_LAYER_STATES * SW_LAYER_TINTS * sizeof(uint16_t));
    memset(b->stateSlots, 0, sizeof(b->stateSlots));
    b->stateCount = 0;
    swrLayerBatchState(b, under); // state 0
    b->spanCount = 0;
    for (int k = 0; k < b->keptCount; k++) {
        b->rows[k].row = -1;
        b->rows[k].active = false;
    }
    b->tintCount = 0;
    b->tintOverflow = false;
    memset(b->tintSlots, 0, sizeof(b->tintSlots));
}

// Whether a zone has a layer on the row being worked out.
static inline bool swrLayerBatchZoneLive(const SWLayerBatch* b, int z)
{
    for (int at = b->zoneFirst[z]; at < b->zoneFirst[z + 1]; at++)
        if (b->rows[b->zoneLayers[at]].active) return true;
    return false;
}

// The stretches of a row the layers have, going by which of them have the row: [from, to), and of a mirrored set
// its image [mirror - to, mirror - from) too.
static void swrLayerBatchSpans(SWLayerBatch* b)
{
    b->spanCount = 0;
    for (int z = 0; z < b->zones; ) {
        if (!swrLayerBatchZoneLive(b, z)) { z++; continue; }
        int from = b->zoneX[z];
        while (z < b->zones && swrLayerBatchZoneLive(b, z)) z++;
        int to = b->zoneX[z];
        for (int side = 0; side < (b->mirrored ? 2 : 1); side++) {
            int first = side ? b->mirror - to : from, last = side ? b->mirror - from : to;
            if (side) {
                // The image reaches as far as the draws were clipped.
                if (first < b->clipLeft) first = b->clipLeft;
                if (last > b->clipRight) last = b->clipRight;
                if (last <= first) continue;
            }
            b->spanFrom[b->spanCount] = (uint16_t) first;
            b->spanTo[b->spanCount] = (uint16_t) last;
            b->spanSide[b->spanCount++] = (uint8_t) side;
        }
    }
}

// The gathered draws put down row by row over tiles that hold `under`, and, pixel by pixel from what is there,
// over the tiles of `before` (ones something was drawn in). Column x of the rows goes to column x + shift of the
// screen, and only into columns [from, to) of rows [top, bottom).
static void swrLayerBatchDraw(SWRenderer* swr, SWLayerBatch* b, const uint32_t* before, uintpixel_t under, uintpixel_t tintColor, int alpha,
                              int shift, int from, int to, int top, int bottom)
{
    bool half = alpha == 128; // as swrDrawSpriteUnpinned's translucent rows choose
    swrLayerBatchBegin(b, under);
    for (int y = b->y0; y < b->y1; y++) {
        if (swrLayerBatchRow(b, y, under, tintColor, alpha, half)) swrLayerBatchSpans(b);
        if (y < top || y >= bottom) continue;
        uintpixel_t* line = &swr->mainFb[(size_t) y * swr->fbPitch]; // the rows' column x is line[x + shift]
        uint32_t marked = before[y >> SWR_DIRTY_TILE_H_SHIFT];
        for (int span = 0; span < b->spanCount; span++) {
            // Tile by tile where a tile is marked, else in one piece.
            int first = b->spanFrom[span], last = b->spanTo[span], side = b->spanSide[span];
            if (first + shift < from) first = from - shift;
            if (last + shift > to) last = to - shift;
            if (last <= first) continue;
            const uintpixel_t* row = side ? b->outMirror : b->out;
            if (marked == 0) {
                memcpy(line + first + shift, row + first, (size_t) (last - first) * sizeof(uintpixel_t));
                continue;
            }
            for (int x = first; x < last; ) {
                int tile = (x + shift) >> SWR_DIRTY_TILE_W_SHIFT;
                int end = ((tile + 1) << SWR_DIRTY_TILE_W_SHIFT) - shift;
                if ((marked >> tile) & 1u) {
                    if (end > last) end = last;
                    for (int at = x; at < end; at++)
                        line[at + shift] = swrLayerBatchPixel(b, side ? b->mirror - 1 - at : at, line[at + shift], tintColor, alpha, half);
                } else {
                    while (end < last && !((marked >> ((end + shift) >> SWR_DIRTY_TILE_W_SHIFT)) & 1u)) end += 1 << SWR_DIRTY_TILE_W_SHIFT;
                    if (end > last) end = last;
                    memcpy(line + x + shift, row + x, (size_t) (end - x) * sizeof(uintpixel_t));
                }
                x = end;
            }
        }
    }
}

// Whether the buffer holds what the rows above would have made of the draws just made the ordinary way. Tiles
// that held only `under` before them (all but `before`) are held against the rows; the others can only be
// checked against a copy of the buffer from before the draws (`was`, or NULL).
static bool swrLayerBatchAgrees(const SWRenderer* swr, SWLayerBatch* b, const uint32_t* before, const uintpixel_t* was,
                                uintpixel_t under, uintpixel_t tintColor, int alpha, int* atX, int* atY)
{
    bool half = alpha == 128;
    int width = b->width, words = (width + 31) / 32;
    uint32_t covered[(SWR_DIRTY_MAX_W + 31) / 32]; // the columns the layers have on the row, a bit each
    memset(covered, 0, sizeof(covered));
    swrLayerBatchBegin(b, under);
    for (int y = b->y0; y < b->y1; y++) {
        if (swrLayerBatchRow(b, y, under, tintColor, alpha, half)) {
            swrLayerBatchSpans(b);
            memset(covered, 0, sizeof(covered));
            for (int span = 0; span < b->spanCount; span++)
                for (int x = b->spanFrom[span]; x < b->spanTo[span]; x++) covered[x >> 5] |= 1u << (x & 31);
        }
        const uintpixel_t* line = &swr->mainFb[(size_t) y * swr->fbPitch];
        uint32_t marked = before[y >> SWR_DIRTY_TILE_H_SHIFT];
        if (marked == 0) {
            // Nothing was drawn in the row's tiles before: the layers' stretches are the row worked out, a stretch
            // at a time, and every other column is as it was. (A row that fails is gone over again below.)
            bool same = true;
            for (int span = 0; span < b->spanCount && same; span++) {
                int first = b->spanFrom[span], last = b->spanTo[span];
                const uintpixel_t* row = b->spanSide[span] ? b->outMirror : b->out;
                same = memcmp(line + first, row + first, (size_t) (last - first) * sizeof(uintpixel_t)) == 0;
            }
            for (int w = 0; w < words && same; w++) {
                uint32_t bits = ~covered[w];
                if (w == words - 1 && (width & 31) != 0) bits &= (1u << (width & 31)) - 1u;
                for (int x = w << 5; bits != 0 && same; bits >>= 1, x++)
                    if ((bits & 1u) && line[x] != under) same = false;
            }
            if (same) continue;
        }
        // Every column of the row: the layers' own from the row worked out (or, for a mirrored set's other half,
        // from the column it mirrors), the rest as they were.
        for (int x = 0; x < width; x++) {
            int source = x;
            bool live = swrLayerBatchZoneLive(b, b->zoneAt[x]);
            // (The image reaches only as far as the draws were clipped, as swrLayerBatchSpans has it.)
            if (!live && b->mirrored && x >= b->clipLeft && x < b->clipRight && b->mirror - 1 - x >= 0 && b->mirror - 1 - x < width) {
                source = b->mirror - 1 - x;
                live = swrLayerBatchZoneLive(b, b->zoneAt[source]);
            }
            uintpixel_t expected;
            if (!((marked >> (x >> SWR_DIRTY_TILE_W_SHIFT)) & 1u)) expected = live ? b->out[source] : under;
            else if (was != NULL) {
                uintpixel_t old = was[(size_t) y * width + x];
                expected = live ? swrLayerBatchPixel(b, source, old, tintColor, alpha, half) : old;
            } else continue;
            if (line[x] != expected) { *atX = x; *atY = y; return false; }
        }
    }
    return true;
}

// Whether swrOverlayHold could take a planned draw as a solid overlay (unflipped, every texel it reads one opaque
// colour, few enough of them): such a draw does not go down through the translucent rows.
static bool swrLayerPlanSolid(const SWTexture* t, const SWLayerPlan* p)
{
    if (p->dw == 0 || p->flipX) return false;
    int lastCol = p->sx + (int) (((int32_t) (p->dw - 1) * p->xstep) >> 14);
    int lastRow = p->sy + (int) (((int32_t) (p->dh - 1) * p->ystep) >> 14);
    if ((lastCol - p->sx + 1) * (lastRow - p->sy + 1) > SW_OVERLAY_MAX_SOURCE_TEXELS) return false;
    uintpixel_t texel = t->buffer[p->sy * t->width + p->sx];
    if (!swrIsOpaque(texel)) return false;
    for (int row = p->sy; row <= lastRow; row++)
        for (int col = p->sx; col <= lastCol; col++)
            if (t->buffer[row * t->width + col] != texel) return false;
    return true;
}

// The part of [left, right) inside [from, to), as an empty [0, 0) if there is none.
static inline void swrLayerSpanWithin(int left, int right, int from, int to, int* outLeft, int* outRight)
{
    if (left < from) left = from;
    if (right > to) right = to;
    if (right <= left) left = right = 0;
    *outLeft = left; *outRight = right;
}

typedef struct { int left, top, right, bottom; } SWLayerRect;

// The part of a plan's rectangle inside r: false if there is none.
static bool swrLayerPlanWithin(const SWLayerPlan* p, SWLayerRect r, SWLayerRect* out)
{
    if (p->dw == 0) return false;
    swrLayerSpanWithin(p->dx, p->dx + p->dw, r.left, r.right, &out->left, &out->right);
    swrLayerSpanWithin(p->dy, p->dy + p->dh, r.top, r.bottom, &out->top, &out->bottom);
    return out->left < out->right && out->top < out->bottom;
}

// The parts of the clip rectangle `all` outside `in` (which lies within it): above, below, left and right of it.
static void swrLayerEdges(SWLayerRect all, SWLayerRect in, SWLayerRect edges[4])
{
    edges[0] = (SWLayerRect) { all.left, all.top, all.right, in.top };
    edges[1] = (SWLayerRect) { all.left, in.bottom, all.right, all.bottom };
    edges[2] = (SWLayerRect) { all.left, in.top, in.left, in.bottom };
    edges[3] = (SWLayerRect) { in.right, in.top, all.right, in.bottom };
}

// Whether the planned draws are the set made ready moved `shift` columns sideways (a shaken view), and the kept set
// has passed its check. Within the part `in` of the screen that both reach, each draw must cover exactly the kept
// one's rectangle moved, and read for every column and row the texel the kept one's moved column and same row read
// when it reads from some sx and sy of its own (b->moved, which the rows then use; a mirrored set's twin reads as its
// partner does, at the same distance). The rest of the screen, which the move brings in, is made a pixel at a time
// from the plans (swrLayerBatchEdgePixels).
static bool swrLayerBatchShift(SWRenderer* swr, SWLayerBatch* b, int count, int* shiftOut, SWLayerRect* inOut)
{
    static int off = -1;
    if (off < 0) off = getenv("BS_LAYER_BATCH_NO_SHIFT") != NULL;
    if (off || !b->ready || count != b->keptCount || b->width != swr->mainWidth || b->height != swr->mainHeight) return false;
    bool passed = false;
    for (int i = 0; i < b->checkedCount && !passed; i++) passed = b->checked[i] == b->keptHash;
    if (!passed) return false;
    // The move, from the first draw on the screen both times; the plans prove it below.
    int shift = 0, first = -1;
    for (int i = 0; i < count && first < 0; i++) if (b->kept[i].dw != 0 && b->plans[i].dw != 0) first = i;
    if (first < 0) return false;
    // Only sideways: the rows stay where they are. A shaken view moves the draws up or down as well, but a draw
    // clipped at the top starts its texel rows afresh at the clip, so moved rows would not read the moved texels.
    // Such a set, if its draws keep their rows of the screen, is the kept one reading other rows of the texture
    // (another sy), as any set may from frame to frame; that is what is proven of the rows below.
    shift = b->calls[first].dx - b->keptAt[first].dx;
    if (shift == 0 || shift <= -b->width / 4 || shift >= b->width / 4) return false;
    SWLayerRect all = { swrLayerClipLeft(swr), swrLayerClipTop(swr), swrLayerClipRight(swr), swrLayerClipBottom(swr) };
    SWLayerRect in = { b->clipLeft + shift, b->clipTop, b->clipRight + shift, b->clipBottom };
    if (in.left < all.left) in.left = all.left;
    if (in.top < all.top) in.top = all.top;
    if (in.right > all.right) in.right = all.right;
    if (in.bottom > all.bottom) in.bottom = all.bottom;
    if (in.right - in.left < b->width / 2 || in.bottom - in.top < b->height / 2) return false;
    const SWTexture* texture = b->calls[0].texture; // a batch is of one texture
    // The sx and sy each layer with rows of its own reads from: found from its own pixels, or else its twin's.
    for (int i = 0; i < count; i++) {
        const SWLayerPlan* k = &b->kept[i];
        SWLayerPlan* m = &b->moved[i];
        *m = *k;
        if (k->dw == 0 || b->rows[i].twin) continue;
        SWLayerRect part;
        const SWLayerPlan* n = &b->plans[i];
        if (swrLayerPlanWithin(n, in, &part)) {
            m->sx = swrLayerTexelColumn(n, part.left) - (swrLayerTexelColumn(k, part.left - shift) - k->sx);
            m->sy = swrLayerTexelRow(n, part.top) - (swrLayerTexelRow(k, part.top) - k->sy);
        } else if (b->mirrored) {
            int t = b->rows[i].partner;
            const SWLayerPlan* nt = &b->plans[t];
            const SWLayerPlan* kt = &b->kept[t];
            if (kt->dw != 0 && swrLayerPlanWithin(nt, in, &part)) {
                m->sx = swrLayerTexelColumn(nt, part.left) - (swrLayerTexelColumn(kt, part.left - shift) - kt->sx) - b->rows[i].twinShift;
                m->sy = swrLayerTexelRow(nt, part.top) - (swrLayerTexelRow(kt, part.top) - kt->sy);
            }
        }
        // The rows read the whole of the kept rectangle's texels: they have to be in the texture.
        int lastCol = m->sx + b->rows[i].blocks - 1;
        int lastRow = swrLayerTexelRow(m, m->dy + m->dh - 1);
        if (m->sx < 0 || m->sy < 0 || lastCol >= texture->width || lastRow >= texture->height) return false;
    }
    if (b->mirrored)
        for (int i = 0; i < count; i++) {
            if (b->kept[i].dw == 0 || b->rows[i].twin) continue;
            int t = b->rows[i].partner;
            if (b->kept[t].dw == 0) continue;
            b->moved[t].sx = b->moved[i].sx + b->rows[i].twinShift;
            b->moved[t].sy = b->moved[i].sy;
        }
    // Every draw, column by column and row by row.
    for (int i = 0; i < count; i++) {
        const SWLayerPlan* n = &b->plans[i];
        const SWLayerPlan* k = &b->kept[i];
        const SWLayerPlan* m = &b->moved[i];
        SWLayerPlan keptMoved = *k;
        keptMoved.dx += shift;
        SWLayerRect part, keptPart;
        bool has = swrLayerPlanWithin(n, in, &part), keptHas = swrLayerPlanWithin(&keptMoved, in, &keptPart);
        if (has != keptHas) return false;
        if (!has) continue;
        if (part.left != keptPart.left || part.right != keptPart.right || part.top != keptPart.top || part.bottom != keptPart.bottom ||
            n->flipX != k->flipX)
            return false;
        for (int x = part.left; x < part.right; x++)
            if (swrLayerTexelColumn(n, x) != swrLayerTexelColumn(m, x - shift)) return false;
        for (int y = part.top; y < part.bottom; y++)
            if (swrLayerTexelRow(n, y) != swrLayerTexelRow(m, y)) return false;
    }
    // A draw swrOverlayHold could take is not one the rows or swrLayerBatchEdgePixels make.
    for (int i = 0; i < count; i++) if (swrLayerPlanSolid(texture, &b->plans[i])) return false;
    *shiftOut = shift; *inOut = in;
    return true;
}

// The pixels of the rectangle r as the planned draws make them, from what is there: each layer over a pixel, in
// order, blends the texel its plan reads for the pixel into it, as swrDrawSpriteUnpinned's translucent rows do (and
// swrLayerBatchPixel). A row at a time, each pixel read and written once; a layer's tint is worked out again only
// when its texel changes.
static void swrLayerBatchEdgePixels(SWRenderer* swr, SWLayerBatch* b, int count, SWLayerRect r, uintpixel_t tintColor, int alpha)
{
    if (r.right <= r.left || r.bottom <= r.top) return;
    bool half = alpha == 128;
    uint32_t dstalpha = (uint32_t) (256 - alpha);
    uint8_t over[SW_LAYER_MAX_CALLS], on[SW_LAYER_MAX_CALLS];
    int overCount = 0;
    for (int i = 0; i < count; i++) {
        SWLayerRect part;
        if (swrLayerPlanWithin(&b->plans[i], r, &part)) over[overCount++] = (uint8_t) i;
    }
    if (overCount == 0) return;
    const uintpixel_t* texels[SW_LAYER_MAX_CALLS];
    uintpixel_t lastPixel[SW_LAYER_MAX_CALLS], lastTinted[SW_LAYER_MAX_CALLS];
    uint32_t lastRedBlue[SW_LAYER_MAX_CALLS], lastGreen[SW_LAYER_MAX_CALLS];
    memset(lastPixel, 0, sizeof(lastPixel)); // no opaque texel is 0
    for (int y = r.top; y < r.bottom; y++) {
        int active = 0;
        for (int at = 0; at < overCount; at++) {
            const SWLayerPlan* p = &b->plans[over[at]];
            if (y < p->dy || y >= p->dy + p->dh) continue;
            const SWTexture* t = b->calls[over[at]].texture;
            texels[at] = t->buffer + (size_t) swrLayerTexelRow(p, y) * t->width;
            on[active++] = (uint8_t) at;
        }
        uintpixel_t* line = &swr->mainFb[(size_t) y * swr->fbPitch];
        for (int x = r.left; x < r.right; x++) {
            uintpixel_t color = line[x];
            for (int n = 0; n < active; n++) {
                int at = on[n];
                const SWLayerPlan* p = &b->plans[over[at]];
                if (x < p->dx || x >= p->dx + p->dw) continue;
                uintpixel_t pixel = texels[at][swrLayerTexelColumn(p, x)];
                if (!swrIsOpaque(pixel)) continue;
                if (pixel != lastPixel[at]) {
                    lastPixel[at] = pixel;
                    lastTinted[at] = tint(tintColor, pixel);
                    lastRedBlue[at] = swrSpreadRedBlue(lastTinted[at]) * (uint32_t) alpha;
                    lastGreen[at] = swrGreen(lastTinted[at]) * (uint32_t) alpha;
                }
                color = half ? swrBlendHalf(color, lastTinted[at]) : swrBlendPremultiplied(color, lastRedBlue[at], lastGreen[at], dstalpha);
            }
            line[x] = color;
        }
    }
}

// Puts down a moved set (swrLayerBatchShift): the kept set's rows, moved, and what the move brings in the ordinary
// way. Under BS_CHECK_LAYER_BATCH the ordinary draws are made too, and the two must agree everywhere.
static void swrLayerBatchShifted(SWRenderer* swr, SWLayerBatch* b, int count, int shift, SWLayerRect in, bool check)
{
    SWDirtyBuffer* d = swr->dirty;
    uint32_t tiles[SWR_DIRTY_MAX_ROWS], before[SWR_DIRTY_MAX_ROWS];
    uint32_t tileCount = 0, unknown = 0;
    memset(tiles, 0, sizeof(tiles));
    for (int i = 0; i < count; i++) {
        const SWLayerPlan* p = &b->plans[i];
        if (p->dw == 0) continue;
        uint32_t mask = swrDirtyMask(p->dx, p->dx + p->dw);
        for (int t = p->dy >> SWR_DIRTY_TILE_H_SHIFT; t <= (p->dy + p->dh - 1) >> SWR_DIRTY_TILE_H_SHIFT; t++) tiles[t] |= mask;
    }
    for (int r = 0; r < SWR_DIRTY_MAX_ROWS; r++) {
        before[r] = d->rows[r] | d->baseRows[r];
        tileCount += (uint32_t) swrBitCount(tiles[r]);
        unknown += (uint32_t) swrBitCount(before[r] & tiles[r]);
    }
    if (unknown * 4 > tileCount && !check) { // as for an unmoved set: quicker the ordinary way
        swrLayerBatchReplay(swr, b, count);
        return;
    }
    uintpixel_t under = d->color, tintColor = b->calls[0].tintColor;
    int alpha = b->calls[0].alpha;
    size_t bytes = (size_t) b->width * b->height * sizeof(uintpixel_t);
    uintpixel_t* was = NULL;
    uintpixel_t* ordinary = NULL;
    if (check) {
        was = (uintpixel_t*) malloc(bytes);
        ordinary = (uintpixel_t*) malloc(bytes);
        if (was == NULL || ordinary == NULL) {
            logError("swr: BS_CHECK_LAYER_BATCH could not allocate %zu bytes for its copies of the frame\n", 2 * bytes);
            abort();
        }
        memcpy(was, swr->mainFb, bytes);
        swrLayerBatchReplay(swr, b, count);
        swrOverlayFlush(swr);
        memcpy(ordinary, swr->mainFb, bytes);
        memcpy(swr->mainFb, was, bytes);
    }
    // The rows read the kept rectangles from the sx and sy of b->moved.
    for (int i = 0; i < count; i++) { SWLayerPlan p = b->plans[i]; b->plans[i] = b->moved[i]; b->moved[i] = p; }
    swrLayerBatchDraw(swr, b, before, under, tintColor, alpha, shift, in.left, in.right, in.top, in.bottom);
    for (int i = 0; i < count; i++) { SWLayerPlan p = b->plans[i]; b->plans[i] = b->moved[i]; b->moved[i] = p; }
    SWLayerRect all = { swrLayerClipLeft(swr), swrLayerClipTop(swr), swrLayerClipRight(swr), swrLayerClipBottom(swr) };
    SWLayerRect edges[4];
    swrLayerEdges(all, in, edges);
    for (int e = 0; e < 4; e++) swrLayerBatchEdgePixels(swr, b, count, edges[e], tintColor, alpha);
    for (int r = 0; r < SWR_DIRTY_MAX_ROWS; r++) d->rows[r] |= tiles[r];
    swr->uniformValid = false;
    b->used++;
    b->moves++;
    if (check) {
        for (size_t at = 0; at < bytes / sizeof(uintpixel_t); at++)
            if (swr->mainFb[at] != ordinary[at]) {
                logError("swr: moved layer batch (shift %d) differs from its draws at %d,%d\n", shift,
                         (int) (at % (size_t) b->width), (int) (at / (size_t) b->width));
                abort();
            }
        free(was);
        free(ordinary);
    }
}

// Keeps the set made ready, a mirrored one that has passed its check, to move from later.
static void swrLayerBatchSaveHome(SWLayerBatch* b, int count, uint32_t hash)
{
    memcpy(b->homePlans, b->kept, (size_t) count * sizeof(b->homePlans[0]));
    memcpy(b->homeCalls, b->calls, (size_t) count * sizeof(b->homeCalls[0]));
    b->homeCount = count;
    b->homeHash = hash;
}

// Makes that set ready again (the new set's plans and draws are put back after). False if it cannot be.
static bool swrLayerBatchHome(SWRenderer* swr, SWLayerBatch* b, int count)
{
    int n = b->homeCount > count ? b->homeCount : count;
    for (int i = 0; i < n; i++) {
        SWLayerPlan p = b->plans[i]; b->plans[i] = b->homePlans[i]; b->homePlans[i] = p;
        SWSpriteCall c = b->calls[i]; b->calls[i] = b->homeCalls[i]; b->homeCalls[i] = c;
    }
    bool ready = swrLayerBatchSetUp(swr, b, b->homeCount);
    for (int i = 0; i < n; i++) {
        SWLayerPlan p = b->plans[i]; b->plans[i] = b->homePlans[i]; b->homePlans[i] = p;
        SWSpriteCall c = b->calls[i]; b->calls[i] = b->homeCalls[i]; b->homeCalls[i] = c;
    }
    if (ready) b->keptHash = b->homeHash;
    return ready;
}

// Puts the gathered draws down: row by row when their set has passed its check, else as they were asked for.
static NOINLINE void swrLayerBatchFlush(SWRenderer* swr)
{
    SWLayerBatch* b = swr->layerBatch;
    int count = b->count;
    b->count = 0;
    swr->layerBatchPending = false;
    static int check = -1;
    if (check < 0) check = getenv("BS_CHECK_LAYER_BATCH") != NULL;

    SWDirtyBuffer* d = swr->dirty;
    bool mapped = d != NULL && swr->dirtyMark == d && d->known && !swr->clearHeld && swr->baseMode == 0 &&
                  swr->fb == swr->mainFb && d->fb == swr->mainFb && swr->fbPitch == d->width &&
                  d->width == swr->mainWidth && d->height == swr->mainHeight && swr->blendMode == bm_normal;
    if (!mapped || count < 2 || b->given || !swrLayerBatchPlan(swr, b, count)) {
        swrLayerBatchReplay(swr, b, count);
        return;
    }
    if (!swrLayerBatchSame(swr, b, count)) {
        // A set that has passed its check is made ready again. Else, if it is the kept set moved, the kept set's rows
        // are used; or the last mirrored set's that passed (made ready again first), if it is that one moved. (A
        // mirrored set is not moved from an unmirrored one but that one: its own rows are worth making.)
        int shift;
        SWLayerRect in;
        bool mirrored = false;
        if (b->ready && !swrLayerBatchKnown(swr, b, count, &mirrored)) {
            bool moved = (b->mirrored || !mirrored) && swrLayerBatchShift(swr, b, count, &shift, &in);
            if (!moved && b->homeCount != 0 && b->homeHash != b->keptHash && swrLayerBatchHome(swr, b, count))
                moved = swrLayerBatchShift(swr, b, count, &shift, &in);
            if (moved) {
                swrLayerBatchShifted(swr, b, count, shift, in, check);
                return;
            }
        }
        if (!swrLayerBatchSetUp(swr, b, count)) {
            swrLayerBatchReplay(swr, b, count);
            return;
        }
    }
    uint32_t before[SWR_DIRTY_MAX_ROWS];
    uint32_t unknown = 0;
    for (int r = 0; r < SWR_DIRTY_MAX_ROWS; r++) {
        before[r] = d->rows[r] | d->baseRows[r];
        unknown += (uint32_t) swrBitCount(before[r] & b->tiles[r]);
    }
    uintpixel_t under = d->color, tintColor = b->calls[0].tintColor;
    int alpha = b->calls[0].alpha;
    uint32_t hash = swrLayerBatchHash(swr, b, count);
    b->keptHash = hash;
    bool passed = false;
    for (int i = 0; i < b->checkedCount && !passed; i++) passed = b->checked[i] == hash;
    // Tiles something was drawn in already are worked out pixel by pixel; with many of those the draws are quicker.
    bool worth = unknown * 4 <= b->tileCount;

    if (passed && b->mirrored && b->homeHash != hash) swrLayerBatchSaveHome(b, count, hash);
    if (passed && worth && !check) {
        swrLayerBatchDraw(swr, b, before, under, tintColor, alpha, 0, 0, b->width, 0, b->height);
        for (int r = 0; r < SWR_DIRTY_MAX_ROWS; r++) d->rows[r] |= b->tiles[r];
        swr->uniformValid = false;
        b->used++;
        return;
    }
    // The ordinary draws. A set not seen before, or every set under BS_CHECK_LAYER_BATCH, is then held against
    // what the rows would have made of it (there, with a copy of what was in the buffer, for the marked tiles).
    bool refusedBefore = false;
    for (int i = 0; i < b->refusedCount; i++) refusedBefore = refusedBefore || b->refused[i] == hash;
    // (BS_CHECK_LAYER_BATCH compares whatever was planned, also where the rows would not be worth using.)
    bool compare = !refusedBefore && (check || (worth && !passed));
    uintpixel_t* was = NULL;
    if (compare && check) {
        size_t bytes = (size_t) b->width * b->height * sizeof(uintpixel_t);
        was = (uintpixel_t*) malloc(bytes);
        if (was == NULL) {
            // Without the copy the marked tiles would go unchecked: a check that cannot be made is a failed one.
            logError("swr: BS_CHECK_LAYER_BATCH could not allocate %zu bytes for its copy of the frame\n", bytes);
            abort();
        }
        memcpy(was, swr->mainFb, bytes);
    }
    swrLayerBatchReplay(swr, b, count);
    if (!compare) return;
    swrOverlayFlush(swr); // a last draw still held goes down before the frame is looked at
    int x = 0, y = 0;
    bool agrees = swrLayerBatchAgrees(swr, b, before, was, under, tintColor, alpha, &x, &y);
    free(was);
    if (agrees) {
        if (!passed) {
            b->checked[b->checkedNext] = hash;
            b->checkedNext = (b->checkedNext + 1) % SW_LAYER_CHECKED;
            if (b->checkedCount < SW_LAYER_CHECKED) b->checkedCount++;
            if (b->mirrored) swrLayerBatchSaveHome(b, count, hash);
        }
        if (check && worth) b->used++;
        return;
    }
    if (check) {
        logError("swr: layer batch differs from its draws at %d,%d (tint %04x alpha %d)\n", x, y, (unsigned) tintColor, alpha);
        abort();
    }
    logWarn("SWR: a layer batch of %d draws is not reproduced (first difference at %d,%d); drawn the ordinary way\n", count, x, y);
    if (b->refusedCount < (int) (sizeof(b->refused) / sizeof(b->refused[0]))) b->refused[b->refusedCount++] = hash;
    else b->given = true;
}

bool swrLayerBatchAdd(Renderer* renderer, float dx, float dy, float dw, float dh, SWTexture* texture, int sx, int sy, int sw, int sh, uint32_t tintColor, float alpha)
{
    SWRenderer* swr = (SWRenderer*) renderer;
    static int off = -1;
    if (off < 0) off = getenv("BS_NO_LAYER_BATCH") != NULL;
    if (off) return false;
    SWLayerBatch* b = swr->layerBatch;
    if (b == NULL) {
        b = (SWLayerBatch*) calloc(1, sizeof(SWLayerBatch));
        if (b == NULL) return false;
        swr->layerBatch = b;
    }
    if (b->busy) return false;
    int alphaInt = swrIntAlpha(alpha);
    // Only the draws that swrDrawSpriteUnpinned's translucent rows make, into the main buffer.
    if (swr->fb == NULL || swr->fb != swr->mainFb || swr->blendMode != bm_normal || swr->pipeCount != 0 || swr->pipePlan != NULL ||
        !swrIsPartialAlpha(alphaInt) || (swrFavorSpeed && alphaInt <= 8) || (sw == 190 && sh == 181) || texture == NULL)
        return false;
    float fx = dx, fy = dy, fw = dw, fh = dh;
    swrTransformPosIfNeeded(swr, &fx, &fy);
    swrTransformSizeIfNeeded(swr, &fw, &fh);
    const SWSpriteCall call = { swrFloor(fx), swrFloor(fy), swrCeiling(fw), swrCeiling(fh), texture,
                               sx, sy, sw, sh, swrConvertPixel(tintColor), alphaInt };
    if (b->count > 0) {
        const SWSpriteCall* first = &b->calls[0];
        if (first->texture != texture || first->tintColor != call.tintColor || first->alpha != call.alpha || b->count == SW_LAYER_MAX_CALLS)
            swrLayerBatchFlush(swr);
    }
    if (b->count == 0) swrOverlayFlush(swr); // what the draw would have settled before it drew
    b->asks[b->count] = (SWLayerAsk) { dx, dy, dw, dh, texture, sx, sy, sw, sh, tintColor, alpha };
    b->calls[b->count] = call;
    b->count++;
    swr->layerBatchPending = true;
    return true;
}

void swrLayerBatchSettle(SWRenderer* swr)
{
    if (swr->layerBatch != NULL && swr->layerBatch->count != 0) swrLayerBatchFlush(swr);
}
#else
bool swrLayerBatchAdd(Renderer* renderer, float dx, float dy, float dw, float dh, SWTexture* texture, int sx, int sy, int sw, int sh, uint32_t tintColor, float alpha)
{
    (void) renderer; (void) dx; (void) dy; (void) dw; (void) dh; (void) texture; (void) sx; (void) sy; (void) sw; (void) sh; (void) tintColor; (void) alpha;
    return false;
}
void swrLayerBatchFree(SWRenderer* swr) { (void) swr; }
void swrLayerBatchSettle(SWRenderer* swr) { (void) swr; }
size_t swrLayerBatchBytes(const SWRenderer* swr, uint32_t* used, uint32_t* drawn)
{
    (void) swr;
    if (used != NULL) *used = 0;
    if (drawn != NULL) *drawn = 0;
    return 0;
}
#endif

// For a change of state that draws nothing itself (a new view): a clear
// still held, with nothing held over it, can stay that way.
void swrOverlayFlushForState(SWRenderer* swr)
{
#ifdef SW_HAS_PREMUL_BLEND
    swrTileRunsFlush(swr); // takes the clear along if there were pictures
    if (swr->clearHeld && !swrGridHeld() && swr->mirrorLayers == 0 && swr->mirrorStage == 0 && swr->overlayCount == 0 && swr->pipeCount == 0) {
        bool uniform = swr->uniformValid;
        swr->clearHeld = false;
        swrOverlayFlush(swr);
        swr->clearHeld = true;
        swr->uniformValid = uniform; // nothing was drawn
        return;
    }
#endif
    swrOverlayFlush(swr);
}

void swrOverlayFlush(SWRenderer* swr)
{
#if defined(SW_HAS_PREMUL_BLEND) && PIXEL_SIZE == 16
    // Layers gathered for a batch are older than whatever is being drawn now.
    if (swr->layerBatchPending) swrLayerBatchSettle(swr);
#endif
    swrTrailEnd();
#ifdef SW_HAS_PREMUL_BLEND
    // Held tile pictures are older than anything else held, so they go first,
    // and a held clear is older still: the pictures take it with them, and
    // it stays held for a run of tiles coming in to do the same.
    // A held grid lies between the two. With anything else held as well, all of it goes.
    bool othersHeld = swr->mirrorLayers != 0 || swr->mirrorStage != 0 || swr->overlayCount != 0 || swr->pipeCount != 0;
    if (!swr->tileRunEntering || othersHeld) {
        swrMirrorTakeClear(swr);
        swrTileRunsFlush(swr);
        swrGridFlush(swr);
        swrClearSettle(swr);
    }
    if (!swr->mirrorReplaying) swrMirrorFlush(swr);
#else
    swrClearSettle(swr);
#endif
    swrOverlayFlushHeld(swr);
#ifdef SW_HAS_PREMUL_BLEND
    if (swr->pipeCount != 0) swrFlushPipeLayers(swr);
#endif
    swr->uniformValid = false; // every caller is about to draw
}

// Small bubble glyphs need strong edge coverage:
// (n/4)^0.2, in 256ths. Zero and full coverage stay unchanged.
// Apply it per draw, never to cached texels; there is no per-pixel pow/sqrt.
#ifdef SW_HAS_PREMUL_BLEND
static int swrContrastInk(int covered)
{
    static const int strength[5] = { 0, 194, 223, 242, 256 };
    return strength[covered];
}

static int swrContrastCoverage(int covered, int alpha, int contrast)
{
    if (contrast == SWR_CONTRAST_GLYPH) return (alpha * swrContrastInk(covered)) >> 8;
    return covered == 4 ? alpha : (alpha * covered) >> 2;
}
#endif

#if PIXEL_SIZE == 16 && !defined SW_DITHERED_BLENDING
// The clipped width and destination stride are even and the destination is
// word-aligned. A transparent texel leaves both destination rows untouched.
static void swrCopyDoubledSprite(uintpixel_t* dst, int dstPitch, const uintpixel_t* src, int srcPitch,
                                 int width, int height, bool flipX)
{
    int columns = width / 2;
    int start = flipX ? columns - 1 : 0;
    int step = flipX ? -1 : 1;
    for (int y = 0; y < height; y += 2) {
        uintpixel_t* top = dst + y * dstPitch;
        // Reuse the last row for an odd clipped height.
        uintpixel_t* bottom = top + (y + 1 < height ? dstPitch : 0);
#if defined(__has_builtin)
#if __has_builtin(__builtin_assume_aligned)
        top = __builtin_assume_aligned(top, 4);
        bottom = __builtin_assume_aligned(bottom, 4);
#endif
#endif
        const uintpixel_t* row = src + (y / 2) * srcPitch;
        for (int x = 0, col = start; x < width; x += 2, col += step) {
            uintpixel_t texel = row[col];
            if (!swrIsOpaque(texel)) continue;
            uint32_t pair = ((uint32_t) texel << 16) | texel;
            memcpy(top + x, &pair, sizeof(pair));
            memcpy(bottom + x, &pair, sizeof(pair));
        }
    }
}

typedef struct {
    uintpixel_t source, tinted;
} SWTintedDoubledMemo;

// Apply one tint per source texel shared by two columns and two rows.
FORCE_INLINE void swrCopyTintedDoubledPairs(uintpixel_t* top, uintpixel_t* bottom, const uintpixel_t* source,
                                           int columns, int col, int step, uintpixel_t tintColor,
                                           SWTintedDoubledMemo* memo, bool aligned)
{
#if defined(__has_builtin)
#if __has_builtin(__builtin_assume_aligned)
    if (aligned) {
        top = __builtin_assume_aligned(top, 4);
        bottom = __builtin_assume_aligned(bottom, 4);
    }
#endif
#endif
    for (int x = 0; x < columns * 2; x += 2, col += step) {
        uintpixel_t texel = source[col];
        if (!swrIsOpaque(texel)) continue;
        if (texel != memo->source) {
            memo->source = texel;
            memo->tinted = tint(tintColor, texel);
        }
        if (aligned) {
            uint32_t pair = ((uint32_t) memo->tinted << 16) | memo->tinted;
            memcpy(top + x, &pair, sizeof(pair));
            memcpy(bottom + x, &pair, sizeof(pair));
        } else {
            top[x] = top[x + 1] = memo->tinted;
            bottom[x] = bottom[x + 1] = memo->tinted;
        }
    }
}

static NOINLINE void swrCopyTintedDoubledSprite(SWRenderer* swr, const SWTexture* texture, int dx, int dy,
                                               int width, int height, int sx, int sy, bool flipX, uintpixel_t tintColor)
{
    swrDirtyRect(swr, dx, dy, dx + width, dy + height);
    SWTintedDoubledMemo memo = {0, 0};
    int columns = width / 2, start = flipX ? columns - 1 : 0, step = flipX ? -1 : 1;
    for (int y = 0; y < height; y += 2) {
        uintpixel_t* top = swr->fb + (dy + y) * swr->fbPitch + dx;
        uintpixel_t* bottom = top + (y + 1 < height ? swr->fbPitch : 0);
        const uintpixel_t* row = texture->buffer + (sy + y / 2) * texture->width + sx;
        // The scalar flipped sampler starts at (width - 1) / 2, so an odd
        // clipped width leaves one pixel at the leading edge when flipped.
        if (flipX && (width & 1)) {
            if (swrIsOpaque(row[columns])) {
                uintpixel_t tinted = tint(tintColor, row[columns]);
                *top = tinted;
                *bottom = tinted;
            }
            top++;
            bottom++;
        }
        if (((uintptr_t) top | (uintptr_t) bottom) & 3)
            swrCopyTintedDoubledPairs(top, bottom, row, columns, start, step, tintColor, &memo, false);
        else
            swrCopyTintedDoubledPairs(top, bottom, row, columns, start, step, tintColor, &memo, true);
        if (!flipX && (width & 1) && swrIsOpaque(row[columns])) {
            uintpixel_t tinted = tint(tintColor, row[columns]);
            top[width - 1] = tinted;
            bottom[width - 1] = tinted;
        }
    }
}

// Copy a solid run in reverse. Align the destination before writing pairs.
static void swrCopyReversedPixels(uintpixel_t* dst, const uintpixel_t* src, int count)
{
    if (count == 0) return;
    if ((uintptr_t) dst & 3) {
        *dst++ = src[--count];
    }
#if defined(__has_builtin)
#if __has_builtin(__builtin_assume_aligned)
    dst = __builtin_assume_aligned(dst, 4);
#endif
#endif
    while (count >= 2) {
        uint32_t pair;
        count -= 2;
        memcpy(&pair, src + count, sizeof(pair));
        pair = (pair << 16) | (pair >> 16);
        memcpy(dst, &pair, sizeof(pair));
        dst += 2;
    }
    if (count != 0) *dst = src[0];
}

// Point-sampled half-size art treats every covered texel as opaque. Use the
// existing half-size row bounds and copy the longest solid run in bulk.
static void swrBlitHalfPointRows(SWRenderer* swr, const SWTexture* texture,
                                int dx, int dy, int sx, int sy, int w, int h, bool flipX)
{
    swrDirtyRect(swr, dx, dy, dx + w, dy + h);
    for (int y = 0; y < h; ++y) {
        int row = sy + y;
        int from = swrMax(0, texture->halfRowBounds[2 * row] - sx);
        int to = swrMin(w, texture->halfRowBounds[2 * row + 1] - sx);
        if (from >= to) continue;
        int solidFrom = swrMin(to, swrMax(from, texture->halfFullBounds[2 * row] - sx));
        int solidTo = swrMax(solidFrom, swrMin(to, texture->halfFullBounds[2 * row + 1] - sx));
        const uintpixel_t* src = texture->buffer + row * texture->width + sx;
        uintpixel_t* dst = swr->fb + (dy + y) * swr->fbPitch + dx;
        if (flipX) {
            swrCopyReversedPixels(dst + w - solidTo, src + solidFrom, solidTo - solidFrom);
            for (int x = from; x < solidFrom; ++x)
                if (swrIsOpaque(src[x])) dst[w - 1 - x] = src[x];
            for (int x = solidTo; x < to; ++x)
                if (swrIsOpaque(src[x])) dst[w - 1 - x] = src[x];
        } else {
            swrCopyPixels(dst + solidFrom, src + solidFrom, solidTo - solidFrom);
            for (int x = from; x < solidFrom; ++x)
                if (swrIsOpaque(src[x])) dst[x] = src[x];
            for (int x = solidTo; x < to; ++x)
                if (swrIsOpaque(src[x])) dst[x] = src[x];
        }
    }
}
#endif

/**
 * Clip a sprite's source and destination rectangles and draw with the requested sampling and blend.
 * A cached half-size texture can supply the coverage of each sampled pixel.
 */
static void swrDrawSpriteUnpinned(
    Renderer* renderer, int dx, int dy, int dw, int dh,
    SWTexture* texture, int sx, int sy, int sw, int sh,
    uintpixel_t tintColor, int alpha, MAYBE_UNUSED bool pointSample, MAYBE_UNUSED int contrast
);

static void swrDrawSpriteInternal(
    Renderer* renderer, int dx, int dy, int dw, int dh,
    SWTexture* texture, int sx, int sy, int sw, int sh,
    uintpixel_t tintColor, int alpha, MAYBE_UNUSED bool pointSample, MAYBE_UNUSED int contrast
)
{
    SWRenderer* swr = (SWRenderer*) renderer;
    SWTexturePin pin = { texture, swr->texturePins };
    swr->texturePins = &pin;
    swrDrawSpriteUnpinned(renderer, dx, dy, dw, dh, texture, sx, sy, sw, sh, tintColor, alpha, pointSample, contrast);
    swr->texturePins = pin.next;
}

static void swrDrawSpriteUnpinned(
    Renderer* renderer, int dx, int dy, int dw, int dh,
    SWTexture* texture, int sx, int sy, int sw, int sh,
    uintpixel_t tintColor, int alpha, MAYBE_UNUSED bool pointSample, MAYBE_UNUSED int contrast
)
{
    SWRenderer *swr = (SWRenderer*) renderer;
    MAYBE_UNUSED SWTexture* source = texture; // `texture` may become its half-size copy's stand-in
    SWR_PROBE_STOP(3);
    if (UNLIKELY(swr->layerBatchPending)) swrLayerBatchSettle(swr); // gathered layers are older than this draw, which may be held
#ifdef SW_HAS_PREMUL_BLEND
    if (swr->pipeCount != 0) swrOverlayFlush(swr);
    const SWSpriteCall asked = { dx, dy, dw, dh, texture, sx, sy, sw, sh, tintColor, alpha };
#endif
    
    bool flipX = false, flipY = false;
    if (dw < 0) { dx += dw; dw = -dw; flipX = true; }
    if (dh < 0) { dy += dh; dh = -dh; flipY = true; }
    
    //basic out of bound checks
    if (dw == 0 || dh == 0) return;
    if (sw == 0) sw = 1;
    if (sh == 0) sh = 1;
    if (dx + dw <= swr->portX) return;
    if (dy + dh <= swr->portY) return;
    if (dx >= swr->maxX) return;
    if (dy >= swr->maxY) return;
    
    int odw = dw, odh = dh;
    int osw = sw, osh = sh;
    
    int minx = swr->portX, miny = swr->portY, maxx = swr->portX + swr->portW, maxy = swr->portY + swr->portH;
    
    //out of bounds adjustment checks
    int diffxl = 0, diffyl = 0, diffxu = 0, diffyu = 0;
    if (dx < minx) { diffxl = minx - dx; dx = minx; dw -= diffxl; }
    if (dy < miny) { diffyl = miny - dy; dy = miny; dh -= diffyl; }
    if (dx + dw > maxx) { diffxu = dx + dw - maxx; dw -= diffxu; }
    if (dy + dh > maxy) { diffyu = dy + dh - maxy; dh -= diffyu; }
    
    if (diffxl != 0 || diffyl != 0 || diffxu != 0 || diffyu != 0)
    {
        if (pointSample && osw == odw && osh == odh) {
            // A pre-hinted native mask is already 1:1. Preserve its last visible
            // row/column, including a viewport only one pixel wide or high.
            sx += flipX ? diffxu : diffxl;
            sy += flipY ? diffyu : diffyl;
            sw = dw; sh = dh;
        } else if (contrast != SWR_CONTRAST_NONE) {
            // This sampler is exactly 2:1. An odd last block has one source
            // texel, so clipping it must not remove a texel from its neighbour.
            sx += diffxl * 2; sy += diffyl * 2;
            sw -= diffxl * 2; sh -= diffyl * 2;
            if (sw > dw * 2) sw = dw * 2;
            if (sh > dh * 2) sh = dh * 2;
        } else {
            //adjust source coordinates too
            diffxl = (int)((long)diffxl * osw / odw);
            diffyl = (int)((long)diffyl * osh / odh);
            // A flipped draw advances its source start by the clipped amount.
            // Adding the unflipped path's extra texel here starts one too far in,
            // so the last flipped sample can read beyond the texture.
            diffxu = (int)((long)(diffxu + (flipX ? 0 : 1)) * osw / odw);
            diffyu = (int)((long)(diffyu + (flipY ? 0 : 1)) * osh / odh);
            sx += flipX ? diffxu : diffxl;
            sy += flipY ? diffyu : diffyl;
            sw -= diffxl + diffxu;
            sh -= diffyl + diffyu;
        }
        if (sw <= 0 || sh <= 0) return;
    }
    
    //clip the source coords into bounds too
    if (sx < 0) { sw += sx; sx = 0; }
    if (sy < 0) { sh += sy; sy = 0; }
    if (sx + sw >= texture->width)  { sw = texture->width  - sx; }
    if (sy + sh >= texture->height) { sh = texture->height - sy; }
    if (sw <= 0 || sh <= 0) return;
    SWR_PROBE_STOP(4);
    
#ifdef SW_HAS_PREMUL_BLEND
    // Drawn at half size with speed favoured: take the texels from the
    // texture's half-size copy, one for one, instead of averaging four of the
    // full-size ones for every pixel of every such draw. Everything below
    // then sees an unscaled draw of a smaller texture.
    SWTexture halved;
    bool fromHalf = false;
    // The draw has to start on a block of the copy. One that needs coverage
    // is drawn right here, on the averaging draw's terms (normal blending,
    // not flipped, not too faint to show); the rest carry on below as a plain
    // unscaled draw.
    bool halfScale = (osw == 2 * odw || osw == 2 * odw - 1) && (osh == 2 * odh || osh == 2 * odh - 1);
    if (!pointSample && contrast != SWR_CONTRAST_BUTTON &&
        (contrast == SWR_CONTRAST_NONE || ((osw & 1) == 0 && (osh & 1) == 0)) &&
        swrFavorSpeed && texture->immutable && halfScale && swrHalfTexture(texture, sx, sy) &&
        ((sx + texture->halfPhaseX) & 1) == 0 && ((sy + texture->halfPhaseY) & 1) == 0 &&
        (texture->halfCoverage == NULL || (swr->blendMode == bm_normal && !flipX && !flipY && alpha >= 4)))
    {
        int halfW = (texture->width + texture->halfPhaseX + 1) / 2, halfH = (texture->height + texture->halfPhaseY + 1) / 2;
        const uint8_t* coverage = texture->halfCoverage;
        halved = *texture;
        halved.solid = texture->halfSolid;
        halved.buffer = texture->halfBuffer;
        halved.width = (uint16_t) halfW;
        halved.height = (uint16_t) halfH;
        sx = (sx + texture->halfPhaseX) / 2;
        sy = (sy + texture->halfPhaseY) / 2;
        texture = &halved;
        if (sx + dw > halfW) dw = halfW - sx;
        if (sy + dh > halfH) dh = halfH - sy;
        if (dw <= 0 || dh <= 0) return;
        sw = dw; sh = dh;
        osw = odw; osh = odh;
        fromHalf = true;
        
        if (coverage != NULL)
        {
            if (swr->pipePlan != NULL) {
                *swr->pipePlan = (SWPipeLayer) { halved.buffer, halved.halfRowBounds, halved.halfFullBounds, coverage,
                    halfW, dx, dy, dw, dh, sx, sy, sx + dw - 1, sy + dh - 1,
                    1 << 14, 1 << 14, tintColor, alpha, false, false, NULL };
                return;
            }
            SWR_PROBE_STOP(5);
            SWR_PROBE_PATH(1);
            swrOverlayFlush(swr);
            SWR_PROBE_STOP(6);
            bool plainOpaque = alpha > 253 && (tintColor & 0x7FFF) == 0x7FFF;
            const SWColorSpans* spans = NULL;
            // Large backdrops can have thin, partly covered lines with wide
            // transparent gaps. A half copy with coverage always takes this
            // branch, so its spans omit zero (no coverage) instead of the clear colour.
            if (dw >= 128 && plainOpaque && contrast == SWR_CONTRAST_NONE)
                spans = swrColorSpans(&source->halfSpans, halved.buffer, halfW, halfH, 0);
            uint32_t lastColor = 0xFFFFFFFF;
            uintpixel_t lastTinted = 0;
            for (int y = 0; y < dh; y++)
            {
                int row = sy + y;
                uint32_t firstRun = spans != NULL ? spans->rows[row] : 0;
                uint32_t endRun = spans != NULL ? spans->rows[row + 1] : 1;
                if (firstRun == endRun) continue;
                uintpixel_t* dstline = &swr->fb[(dy + y) * swr->fbPitch + dx];
                swrDirtyRow(swr, dy + y, dx, dx + dw);
                const uintpixel_t* srcline = &halved.buffer[row * halfW + sx];
                const uint8_t* covline = &coverage[row * halfW + sx];
                // Only the stretch of the row that has anything in it.
                int from = (int) halved.halfRowBounds[row * 2] - sx, to = (int) halved.halfRowBounds[row * 2 + 1] - sx;
                if (from < 0) from = 0;
                if (to > dw) to = dw;
                if (alpha == 128 && contrast == SWR_CONTRAST_NONE) {
                    for (int x = from; x < to; x++) {
                        uint32_t covered = covline[x];
                        if (covered == 0) continue;
                        uintpixel_t color = srcline[x];
                        if (color != lastColor) {
                            lastTinted = tint(tintColor, color);
                            lastColor = color;
                        }
                        if (covered == 4) {
                            dstline[x] = swrBlendHalf(dstline[x], lastTinted);
                        } else {
                            uint32_t coverageAlpha = covered << 5;
                            dstline[x] = swrBlendPremultiplied(dstline[x], swrSpreadRedBlue(lastTinted) * coverageAlpha,
                                                               swrGreen(lastTinted) * coverageAlpha, 256 - coverageAlpha);
                        }
                    }
                    continue;
                }
                // Untinted at full opacity, a texel standing for all four of its own is stored as it
                // is: the row's longest run of those is copied, and only what is left on either side
                // (a sprite's edge) is gone through a pixel at a time. The loop below does the left
                // side, the copy, then the right side.
                int copyFrom = to, copyTo = to;
                if (plainOpaque) {
                    copyFrom = (int) halved.halfFullBounds[row * 2] - sx;
                    copyTo = (int) halved.halfFullBounds[row * 2 + 1] - sx;
                    if (copyFrom < from) copyFrom = from;
                    if (copyTo > to) copyTo = to;
                    if (copyTo - copyFrom < 4) copyFrom = copyTo = to; // not worth a call
                    else memcpy(&dstline[copyFrom], &srcline[copyFrom], (size_t) (copyTo - copyFrom) * sizeof(uintpixel_t));
                }
                for (uint32_t i = firstRun; i < endRun; i++)
                {
                    int start = from, end = to;
                    if (spans != NULL) {
                        int left = (int) (spans->runs[i] >> 16) - sx;
                        int right = (int) (spans->runs[i] & 0xFFFF) - sx;
                        if (left >= to) break;
                        if (start < left) start = left;
                        if (end > right) end = right;
                    }
                    for (int x = start; x < end; x++)
                    {
                        if (x == copyFrom) { x = copyTo - 1; continue; }
                        uint32_t covered = covline[x];
                        if (covered == 0) continue;
                        uintpixel_t color = srcline[x];
                        if (color != lastColor) {
                            lastTinted = tint(tintColor, color);
                            lastColor = color;
                        }
                        int coverageAlpha = swrContrastCoverage((int) covered, alpha, contrast);
                        if (coverageAlpha > 253)
                            dstline[x] = lastTinted;
                        else if (coverageAlpha >= 4)
                            dstline[x] = swrBlendPremultiplied(dstline[x], swrSpreadRedBlue(lastTinted) * coverageAlpha,
                                                               swrGreen(lastTinted) * coverageAlpha, 256 - coverageAlpha);
                    }
                }
            }
            return;
        }
    }
#endif
    
    //okay, now we can finally get on with rendering
    SWR_PROBE_STOP(5);
    
    int ixs = 0, oxs = 1, iys = 0, oys = 1;
    if (flipX) ixs = dw - 1, oxs = -1;
    if (flipY) iys = dh - 1, oys = -1;
    
    // tweak these if stuff doesn't look right
    typedef int32_t fixedp_t;
    const int fp_prec = 14;

    fixedp_t ystep = (sh == dh) ? (1 << fp_prec) : ((fixedp_t) osh << fp_prec) / odh;
    fixedp_t xstep = (sw == dw) ? (1 << fp_prec) : ((fixedp_t) osw << fp_prec) / odw;
#ifdef SW_HAS_PREMUL_BLEND
    if (contrast != SWR_CONTRAST_NONE && !fromHalf) xstep = ystep = 2 << fp_prec;
#endif
    fixedp_t oxs2 = oxs * xstep;
    fixedp_t oys2 = oys * ystep;
    fixedp_t ixs2 = ixs * xstep;
    fixedp_t iys2 = iys * ystep;
    
    int blendmode = swr->blendMode;
    
#ifdef SW_HAS_PREMUL_BLEND
    if (swr->pipePlan != NULL) {
        bool box = swrSmoothMinify && !flipX && xstep > (3 << (fp_prec - 1)) && ystep > (3 << (fp_prec - 1));
        const uint16_t* bounds = fromHalf ? texture->halfRowBounds : swrRowBounds(texture);
        const uint16_t* solid = fromHalf ? texture->halfFullBounds : swrPipeSolidBounds(texture);
        if (solid != NULL && box) solid += texture->height * 2;
        *swr->pipePlan = (SWPipeLayer) { texture->buffer, bounds, solid, NULL, texture->width,
            dx, dy, dw, dh, sx, sy, sx + sw - 1, sy + sh - 1, (int) xstep,
            dh == sh && !box ? 1 << fp_prec : (int) ystep, tintColor, alpha, flipX, box, NULL };
        return;
    }
    // Nothing comes of a draw this faint: alphaBlend skips it, and a 16-bit texel is opaque or absent.
    // Leaving here keeps what is held, and what is known about the buffer, as it was.
    if (blendmode == bm_normal && alpha < 4) return;
    
    // A quarter of a mirrored layer is held back; anything else lets held layers out first.
    // (A draw from a half-size copy is not offered: a held layer is worked out from the texture it names.)
    if (!pointSample && contrast == SWR_CONTRAST_NONE && !swr->mirrorReplaying && !fromHalf &&
        swrMirrorHold(swr, &asked, dx, dy, dw, dh, flipX, flipY, sx, sy, (int) xstep, (int) ystep, 1 << fp_prec))
        return;
    swr->uniformValid = false;
    {
        // Possibly the buffer's first draw, to be kept (see SWBaseKey): only an
        // untinted 1:1 opaque draw of a texture's runs (the opaque path below).
        SWBaseKey key;
        bool keyed = false;
#if PIXEL_SIZE == 16 && !defined SW_DITHERED_BLENDING
        if (blendmode == bm_normal && alpha > 253 && (tintColor & 0x7FFF) == 0x7FFF && !flipX && xstep == (1 << fp_prec) &&
            texture->immutable && contrast == SWR_CONTRAST_NONE && !pointSample && swr->fb == swr->mainFb && dx >= 0) {
            const SWColorSpans* made = texture != source ? source->halfSpans : texture->spans;
            memset(&key, 0, sizeof(key));
            key.texture = texture != source ? (const void*) source->halfBuffer : (const void*) texture;
            key.serial = made != NULL ? made->serial : 0;
            key.dx = dx; key.dy = dy; key.dw = dw; key.dh = dh;
            key.sx = sx; key.sy = sy; key.sw = sw; key.sh = sh;
            key.ystep = ystep; key.flipY = flipY;
            key.portX = swr->portX; key.portY = swr->portY; key.maxX = swr->maxX; key.maxY = swr->maxY;
            keyed = true;
        }
#endif
        swrClearSettleBase(swr, keyed ? &key : NULL);
    }
    if (swrFavorSpeed && alpha <= 8 && blendmode == bm_normal) return; // too faint to miss; see swrFavorSpeed
#endif
    
#ifdef SW_HAS_PREMUL_BLEND
    // Solid overlays drawn at full size or enlarged may be held back and merged.
    if (swr->overlayMergeAllowed && blendmode == bm_normal && alpha >= 4 && !flipX && !flipY &&
        xstep <= (1 << fp_prec) && ystep <= (1 << fp_prec))
    {
        int lastCol = sx + (int) (((fixedp_t) (dw - 1) * xstep) >> fp_prec);
        int lastRow = sy + ((dh == sh) ? dh - 1 : (int) (((fixedp_t) (dh - 1) * ystep) >> fp_prec));
        if (swrOverlayHold(swr, dx, dy, dw, dh, texture, sx, sy, lastCol, lastRow, tintColor, alpha))
            return;
    }
    swrOverlayFlush(swr);
#endif
    SWR_PROBE_STOP(6);
    
#ifdef SW_HAS_PREMUL_BLEND
    if (contrast == SWR_CONTRAST_BUTTON || contrast == SWR_CONTRAST_UI_GLYPH || contrast == SWR_CONTRAST_BUBBLE_GLYPH) {
        // Only this exact white, full-opacity hybrid case has a derivative.
        // Key the clipped source rectangle: an odd edge or shifted phase changes
        // both the center tap and which box taps count as transparent.
        if (contrast == SWR_CONTRAST_BUTTON && alpha == 256 && (tintColor & 0x7fff) == 0x7fff &&
            sw == 2 * dw - (sw & 1) && sh == 2 * dh - (sh & 1)) {
            const SWButtonCache* cache = swrButtonCache(texture, sx, sy, sw, sh);
            if (cache) {
                for (int y = 0; y < dh; ++y) {
                    uintpixel_t* dst = swr->fb + (dy + y) * swr->fbPitch + dx;
                    swrDirtyRow(swr, dy + y, dx, dx + dw);
                    const SWButtonPixel* row = cache->pixels + y * dw;
                    for (int x = 0; x < dw; ++x) {
                        if (row[x].covered)
                            dst[x] = swrBlendPremultiplied(dst[x], row[x].redBlue, row[x].green, row[x].keep);
                    }
                }
                return;
            }
        }
        // Blend the source center with an ordinary 2x2 average, equally.
        // Full blocks stay solid; edge shades follow the centered shape without
        // the contrast curve's expansion, except for the bubble adjustment below.
        // Missing texels count as transparent;
        // the center of an odd last block clamps to its own source rectangle.
        // Use full texels so the shared half cache remains unchanged.
        int right = sx + sw - 1, bottom = sy + sh - 1;
        if (alpha > 256) alpha = 256;
        uint32_t lastColor = 0xFFFFFFFF;
        uintpixel_t lastTinted = 0;
        for (int y = 0; y < dh; ++y) {
            int row0 = sy + y * 2, row1 = row0 < bottom ? row0 + 1 : bottom;
            if (row0 > bottom) break;
            uintpixel_t* dst = swr->fb + (dy + y) * swr->fbPitch + dx;
            swrDirtyRow(swr, dy + y, dx, dx + dw);
            for (int x = 0; x < dw; ++x) {
                int col0 = sx + x * 2, col1 = col0 < right ? col0 + 1 : right;
                if (col0 > right) break;
                uintpixel_t taps[5] = {
                    texture->buffer[row1 * texture->width + col1],
                    texture->buffer[row0 * texture->width + col0],
                    col0 < right ? texture->buffer[row0 * texture->width + col0 + 1] : 0,
                    row0 < bottom ? texture->buffer[(row0 + 1) * texture->width + col0] : 0,
                    col0 < right && row0 < bottom ? texture->buffer[(row0 + 1) * texture->width + col0 + 1] : 0
                };
                uint32_t redBlue = 0, green = 0, covered = 0;
                for (int tap = 0; tap < 5; ++tap) {
                    uintpixel_t color = taps[tap];
                    if (!swrIsOpaque(color)) continue;
                    unsigned weight = tap == 0 ? 4 : 1;
                    if (color != lastColor) {
                        lastTinted = tint(tintColor, color);
                        lastColor = color;
                    }
                    redBlue += swrSpreadRedBlue(lastTinted) * weight;
                    green += swrGreen(lastTinted) * weight;
                    covered += weight;
                }
                if (covered != 0) {
                    unsigned coverageAlpha = (covered * alpha) >> 3;
                    if (contrast == SWR_CONTRAST_BUBBLE_GLYPH) {
                        // Black bubble ink splits the difference between this hybrid
                        // coverage and the earlier bold curve, restoring faint strokes.
                        unsigned boxCovered = covered - (swrIsOpaque(taps[0]) ? 4 : 0);
                        coverageAlpha = (coverageAlpha + ((alpha * swrContrastInk(boxCovered)) >> 8)) >> 1;
                    }
                    dst[x] = swrBlendPremultiplied(dst[x], (redBlue * alpha) >> 3, (green * alpha) >> 3,
                                                 256 - coverageAlpha);
                }
            }
        }
        return;
    }

    // Shrinking by about half with nearest-neighbour sampling drops every
    // other texel, which makes small text unreadable (a 640x480 screen drawn
    // into 320x240). When enabled, average each 2x2 block of texels instead
    // and use the opaque share of the block as coverage.
    if (!pointSample && swrSmoothMinify && blendmode == bm_normal && !flipX && !flipY &&
        xstep > (3 << (fp_prec - 1)) && ystep > (3 << (fp_prec - 1)) && alpha >= 4)
    {
        int srcRight = sx + sw - 1, srcBottom = sy + sh - 1;
        const SWBoxRows* cached = NULL;
        if (swrFavorSpeed && !fromHalf && swr->fb == swr->mainFb && alpha == 256 &&
            (tintColor & 0x7fff) == 0x7fff && contrast == SWR_CONTRAST_NONE)
            cached = swrBackdropBoxRows(texture, osw, osh, sx, xstep);
        // The clipped right/bottom edge may lack taps present in the cache.
        int interior = cached == NULL ? 0 : swrMin(dw, swrFirstSampleAtColumn(srcRight - sx, xstep, SWR_BOX_UNIT));
        const uint16_t* bounds = NULL;
        if (!fromHalf && dw >= 32 && texture->width <= 512 && texture->height <= 512)
            bounds = swrRowBounds(texture);
        uint32_t lastColor = 0xFFFFFFFF;
        uintpixel_t lastTinted = 0;
        SWR_PROBE_PATH(5);
        
        fixedp_t ys2 = iys2;
        for (int y = 0; y < dh; y++, ys2 += oys2)
        {
            uintpixel_t* dstline = &swr->fb[(dy + y) * swr->fbPitch + dx];
            swrDirtyRow(swr, dy + y, dx, dx + dw);
            int row0 = sy + (int)(ys2 >> fp_prec);
            if (row0 > srcBottom) break;
            int row1 = row0 < srcBottom ? row0 + 1 : -1;
            const uintpixel_t* src0 = &texture->buffer[row0 * texture->width];
            const uintpixel_t* src1 = row1 >= 0 ? &texture->buffer[row1 * texture->width] : NULL;
            
            int from = 0, to = dw;
            if (interior > 0 && row1 >= 0) {
                swrBlitBoxRow(cached, row0, interior, dstline);
                from = interior;
            } else if (bounds != NULL) {
                swrBoxSampleSpan(bounds, row0, row1, sx, srcRight, xstep, 1 << fp_prec, &from, &to);
            }
            fixedp_t xs2 = ixs2 + from * oxs2;
            for (int x = from; x < to; x++, xs2 += oxs2)
            {
                int col0 = sx + (int)(xs2 >> fp_prec);
                if (col0 > srcRight) break;
                int col1 = col0 < srcRight ? col0 + 1 : -1;
                
                // Texels outside the sprite's source rectangle count as transparent.
                uintpixel_t t0 = src0[col0];
                uintpixel_t t1 = col1 >= 0 ? src0[col1] : 0;
                uintpixel_t t2 = src1 ? src1[col0] : 0;
                uintpixel_t t3 = (src1 && col1 >= 0) ? src1[col1] : 0;
                
                uintpixel_t color;
                int covered = swrAverageBox(t0, t1, t2, t3, &color);
                if (covered == 0) continue;
                int coverageAlpha = swrContrastCoverage(covered, alpha, contrast);
                
                if (color != lastColor) {
                    lastTinted = tint(tintColor, color);
                    lastColor = color;
                }
                
                if (coverageAlpha > 253)
                    dstline[x] = lastTinted;
                else if (coverageAlpha >= 4)
                    dstline[x] = swrBlendPremultiplied(dstline[x], swrSpreadRedBlue(lastTinted) * coverageAlpha,
                                                       swrGreen(lastTinted) * coverageAlpha, 256 - coverageAlpha);
            }
        }
        return;
    }
    
    // Translucent sprites (fades, overlays): premultiply the tinted source
    // colour and reuse it while consecutive source pixels are the same.
    if (blendmode == bm_normal && swrIsPartialAlpha(alpha))
    {
        const uint16_t* rowBounds = NULL;
        if (!flipX && xstep == (1 << fp_prec) && dh == sh)
            rowBounds = texture->buffer == texture->halfBuffer ? texture->halfRowBounds : swrRowBounds(texture); // the half-size copy stands in as a texture of its own
        uint32_t dstalpha = 256 - alpha;
        uint32_t lastPixel = 0xFFFFFFFF;
        uint32_t srcRedBlue = 0, srcGreen = 0;
        uintpixel_t lastTinted = 0;
        SWR_PROBE_PATH(4);
        
        fixedp_t ys2 = iys2;
        for (int y = 0, ys = iys; y < dh; y++, ys += oys, ys2 += oys2)
        {
            uintpixel_t* dstline = &swr->fb[(dy + y) * swr->fbPitch + dx];
            swrDirtyRow(swr, dy + y, dx, dx + dw);
            const uintpixel_t* srcline;
            if (dh == sh)
                srcline = &texture->buffer[(sy + ys) * texture->width + sx];
            else
                srcline = &texture->buffer[(sy + (int)(ys2 >> fp_prec)) * texture->width + sx];
            
            fixedp_t xs2 = ixs2;
            int from = 0, to = dw;
            if (rowBounds != NULL) {
                // Unscaled and not mirrored: only the stretch of the row that has anything in it.
                int row = sy + ys;
                from = (int) rowBounds[row * 2] - sx;
                to = (int) rowBounds[row * 2 + 1] - sx;
                if (from < 0) from = 0;
                if (to > dw) to = dw;
                xs2 += (fixedp_t) from * oxs2;
            }
            if (alpha == 128) { // swrBlendHalf: the same pixels as swrBlendPremultiplied at 128, cheaper
                for (int x = from; x < to; x++, xs2 += oxs2) {
                    uintpixel_t pixel = srcline[(int)(xs2 >> fp_prec)];
                    if (!swrIsOpaque(pixel)) continue;
                    if (pixel != lastPixel) {
                        lastTinted = tint(tintColor, pixel);
                        lastPixel = pixel;
                    }
                    dstline[x] = swrBlendHalf(dstline[x], lastTinted);
                }
                continue;
            }
            for (int x = from; x < to; x++, xs2 += oxs2)
            {
                uintpixel_t pixel = srcline[(int)(xs2 >> fp_prec)];
                if (!swrIsOpaque(pixel))
                    continue;
                
                if (pixel != lastPixel) {
                    uintpixel_t tinted = tint(tintColor, pixel);
                    srcRedBlue = swrSpreadRedBlue(tinted) * alpha;
                    srcGreen = swrGreen(tinted) * alpha;
                    lastPixel = pixel;
                }
                dstline[x] = swrBlendPremultiplied(dstline[x], srcRedBlue, srcGreen, dstalpha);
            }
        }
        return;
    }
#endif
    
#if PIXEL_SIZE == 16 && !defined SW_DITHERED_BLENDING
    // Fully opaque draws, the common case: copy opaque texels straight
    // through, tinting once per run of identical source pixels. alphaBlend()
    // reduces to a plain store for bm_normal at this alpha.
    if (blendmode == bm_normal && alpha > 253)
    {
        bool untinted = (tintColor & 0x7FFF) == 0x7FFF;
        if (pointSample && untinted && !flipY && dw == sw && dh == sh &&
            texture->buffer == texture->halfBuffer && texture->halfFullBounds != NULL) {
            SWR_PROBE_PATH(texture->solid == 1 ? 2 : 3);
            swrBlitHalfPointRows(swr, texture, dx, dy, sx, sy, dw, dh, flipX);
            if (swr->baseMode != 0) swrBaseFinish(swr, false);
            return;
        }
        if (untinted && texture->immutable && !flipY && xstep == (1 << (fp_prec - 1)) && ystep == xstep &&
            !((dx | dw | swr->fbPitch) & 1) && !((uintptr_t) swr->fb & 3)) {
            SWR_PROBE_PATH(texture->solid == 1 ? 2 : 3);
            swrDirtyRect(swr, dx, dy, dx + dw, dy + dh);
            swrCopyDoubledSprite(swr->fb + dy * swr->fbPitch + dx, swr->fbPitch,
                                 texture->buffer + sy * texture->width + sx, texture->width, dw, dh, flipX);
            return;
        }
        if (!untinted && texture->immutable && !flipY && !pointSample && contrast == SWR_CONTRAST_NONE &&
            xstep == (1 << (fp_prec - 1)) && ystep == xstep) {
            SWR_PROBE_PATH(SWR_PROBE_PATH_TINTED_DOUBLED);
            swrCopyTintedDoubledSprite(swr, texture, dx, dy, dw, dh, sx, sy, flipX, tintColor);
            return;
        }
        uint32_t lastPixel = 0xFFFFFFFF;
        uintpixel_t lastTinted = 0;
        
        // An immutable texture is looked over once to learn whether it has any transparent texel.
        if (texture->solid == 0 && texture->immutable && untinted && !flipX && xstep == (1 << fp_prec)) {
            size_t count = (size_t) texture->width * texture->height, opaque = 0;
            for (size_t i = 0; i < count; i++) opaque += swrIsOpaque(texture->buffer[i]) ? 1 : 0;
            texture->solid = opaque == count ? 1 : 2;
        }
        bool solid = texture->solid == 1;
        SWR_PROBE_PATH(solid ? 2 : 3);
        const uint16_t* rowBounds = NULL;
        if (!solid && untinted && !flipX && xstep == (1 << fp_prec) && dh == sh)
            rowBounds = texture->buffer == texture->halfBuffer ? texture->halfRowBounds : swrRowBounds(texture); // the half-size copy stands in as a texture of its own
        const SWColorSpans* runs = !solid && untinted && xstep == (1 << fp_prec) && dw >= 16 && texture == source ? swrOpaqueRuns(texture) : NULL;
        const uint16_t* pointBounds = NULL;
        if (!solid && runs == NULL && (flipX || xstep > (1 << fp_prec)) && xstep >= (1 << fp_prec) && dw >= 32 &&
            texture->width <= 512 && texture->height <= 512 && texture->buffer != texture->halfBuffer)
            pointBounds = swrRowBounds(texture);
        
        // Onto tiles still holding only the clear colour, texels of that colour are left out (swrCopyOntoClean).
        static int noCleanSkip = -1;
        if (noCleanSkip < 0) noCleanSkip = getenv("BS_NO_CLEAN_SKIP") != NULL;
        SWDirtyBuffer* clear = swr->dirtyMark;
        const SWColorSpans* spans = NULL;
        if (noCleanSkip || clear == NULL || !clear->known || swr->fb != swr->mainFb || !untinted || flipX || xstep != (1 << fp_prec)
            || dx < 0 || dx + dw > clear->width || !texture->immutable)
            clear = NULL;
        else {
            spans = swrColorSpans(texture != source ? &source->halfSpans : &texture->spans,
                                  texture->buffer, texture->width, texture->height, clear->color);
            if (spans == NULL) clear = NULL;
        }
        int cleanRow = -1;
        uint32_t clean = 0, keep = 0;
        // The buffer's first draw (see SWBaseKey) marks baseRows, and stays kept only if every row went through the runs.
        bool asBase = swr->baseMode != 0 && clear != NULL && clear == swr->dirty;
        bool baseWhole = asBase;
        bool floweyBackdrop = asBase && texture == swr->floweyPipeBackdrop;
        bool cleanBackdropRow = false;
        uint32_t* marks = clear == NULL ? NULL : asBase ? clear->baseRows : clear->rows;
        
        fixedp_t ys2 = iys2;
        for (int y = 0, ys = iys; y < dh; y++, ys += oys, ys2 += oys2)
        {
            uintpixel_t* dstline = &swr->fb[(dy + y) * swr->fbPitch + dx];
            int srcRow = dh == sh ? sy + ys : sy + (int) (ys2 >> fp_prec);
            const uintpixel_t* srcline = &texture->buffer[srcRow * texture->width + sx];
            
            if (clear != NULL && dy + y >= 0 && dy + y < clear->height) {
                int tileRow = (dy + y) >> SWR_DIRTY_TILE_H_SHIFT;
                if (tileRow != cleanRow) {
                    // First row of this draw in the tile row: what is clean before the draw touches it.
                    cleanRow = tileRow;
                    uint32_t mask = swrDirtyMask(dx, dx + dw);
                    clean = ~(clear->rows[tileRow] | clear->baseRows[tileRow]) & mask;
                    keep = swr->baseMode == 2 && asBase ? clear->keep[tileRow] & mask : 0;
                    cleanBackdropRow = floweyBackdrop && (clean | keep) == mask;
                }
                if (cleanBackdropRow) {
                    marks[tileRow] |= swrCopyBackdropRuns(dstline, srcline, &spans->runs[spans->rows[srcRow]],
                                                        &spans->runs[spans->rows[srcRow + 1]], sx, dx, dw, keep);
                    continue;
                }
                if ((clean | keep) != 0) {
                    int from = 0, to = dw;
                    if (rowBounds != NULL) {
                        int row = sy + ys;
                        from = (int) rowBounds[row * 2] - sx;
                        to = (int) rowBounds[row * 2 + 1] - sx;
                        if (from < 0) from = 0;
                        if (to > dw) to = dw;
                    }
                    swrCopyOntoClean(marks, clean, keep, dstline, srcline, &spans->runs[spans->rows[srcRow]], &spans->runs[spans->rows[srcRow + 1]],
                                     runs != NULL ? &runs->runs[runs->rows[srcRow]] : NULL, runs != NULL ? &runs->runs[runs->rows[srcRow + 1]] : NULL,
                                     sx, dx, dy + y, from, to, solid);
                    continue;
                }
            }
            baseWhole = false;
            swrDirtyRow(swr, dy + y, dx, dx + dw);
            
            if (runs != NULL)
            {
                swrCopyRuns(dstline, srcline - sx, &runs->runs[runs->rows[srcRow]], &runs->runs[runs->rows[srcRow + 1]], sx, sx + dw, flipX);
            }
            else if (untinted && !flipX && xstep == (1 << fp_prec) && solid)
            {
                // Nothing transparent anywhere in the texture: the row goes over as it is.
                memcpy(dstline, srcline, (size_t) dw * sizeof(uintpixel_t));
            }
            else if (untinted && !flipX && xstep == (1 << fp_prec))
            {
                // Unscaled: no stepping through the source needed, and only
                // the stretch of the row that has anything in it looked at.
                int from = 0, to = dw;
                if (rowBounds != NULL) {
                    int row = sy + ys;
                    from = (int) rowBounds[row * 2] - sx;
                    to = (int) rowBounds[row * 2 + 1] - sx;
                    if (from < 0) from = 0;
                    if (to > dw) to = dw;
                }
                for (int x = from; x < to; x++)
                {
                    uintpixel_t pixel = srcline[x];
                    if (swrIsOpaque(pixel))
                        dstline[x] = pixel;
                }
            }
            else
            {
                int from = 0, to = dw;
                if (pointBounds != NULL)
                    swrPointSampleSpan(pointBounds + srcRow * 2, sx, dw, xstep, 1 << fp_prec, flipX, &from, &to);
                fixedp_t xs2 = ixs2 + from * oxs2;
                if (untinted) {
                    for (int x = from; x < to; x++, xs2 += oxs2) {
                        uintpixel_t pixel = srcline[(int)(xs2 >> fp_prec)];
                        if (swrIsOpaque(pixel)) dstline[x] = pixel;
                    }
                } else {
                    for (int x = from; x < to; x++, xs2 += oxs2) {
                        uintpixel_t pixel = srcline[(int)(xs2 >> fp_prec)];
                        if (!swrIsOpaque(pixel)) continue;
                        if (pixel != lastPixel) {
                            lastTinted = tint(tintColor, pixel);
                            lastPixel = pixel;
                        }
                        dstline[x] = lastTinted;
                    }
                }
            }
        }
        if (swr->baseMode != 0) {
            if (baseWhole && swr->baseMode == 1) clear->baseKey.serial = spans->serial; // the runs may have been made just now
            swrBaseFinish(swr, baseWhole);
        }
        return;
    }
#endif
    
    if (sw == dw)
    {
        fixedp_t ys2 = (fixedp_t) iys2;
        for (int y = 0, ys = iys; y < dh; y++, ys += oys, ys2 += oys2)
        {
            uintpixel_t* dstline;
            const uintpixel_t* srcline;
            dstline = &swr->fb[(dy + y) * swr->fbPitch + dx];
            swrDirtyRow(swr, dy + y, dx, dx + dw);
            if (dh == sh)
                srcline = &texture->buffer[(sy + ys) * texture->width + sx];
            else
                srcline = &texture->buffer[(sy + (int)(ys2 >> fp_prec)) * texture->width + sx];
            
            for (int x = 0, xs = ixs; x < dw; x++, xs += oxs)
            {
                uintpixel_t pixel = srcline[xs];
                if (swrIsOpaque(pixel))
                    alphaBlend(&dstline[x], tint(tintColor, pixel), blendmode, alpha);
#ifndef SW_NO_SEMI_TRANSPARENT_TEXTURE_SUPPORT
                else if (!swrIsFullyTransparent(pixel))
                    swrCalculateAlphaBlending(&dstline[x], pixel, tintColor, alpha, blendmode);
#endif
            }
        }
    }
    else
    {
        fixedp_t ys2 = iys2;
        for (int y = 0, ys = iys; y < dh; y++, ys += oys, ys2 += oys2)
        {
            uintpixel_t* dstline;
            const uintpixel_t* srcline;
            dstline = &swr->fb[(dy + y) * swr->fbPitch + dx];
            swrDirtyRow(swr, dy + y, dx, dx + dw);
            if (dh == sh)
                srcline = &texture->buffer[(sy + ys) * texture->width + sx];
            else
                srcline = &texture->buffer[(sy + (int)(ys2 >> fp_prec)) * texture->width + sx];
            
            fixedp_t xs2 = ixs2;
            for (int x = 0; x < dw; x++, xs2 += oxs2)
            {
                uintpixel_t pixel = srcline[(int)(xs2 >> fp_prec)];
                if (swrIsOpaque(pixel))
                    alphaBlend(&dstline[x], tint(tintColor, pixel), blendmode, alpha);
#ifndef SW_NO_SEMI_TRANSPARENT_TEXTURE_SUPPORT
                else if (!swrIsFullyTransparent(pixel))
                    swrCalculateAlphaBlending(&dstline[x], pixel, tintColor, alpha, blendmode);
#endif
            }
        }
    }
}

// Sprite chains reuse the same angles. Cache their exact float keys so nearby
// angles keep their own sine and cosine and the sampler retains its rounding.
static SWRotation swrSpriteRotation(SWRenderer* swr, float angleDeg)
{
    uint32_t key;
    memcpy(&key, &angleDeg, sizeof(key));
    uint32_t hash = (key ^ (key >> 16)) * 0x9e3779b9u;
    SWRotation* entry = &swr->rotationCache[hash >> 26];
    if (key != 0 && entry->angleBits == key) return *entry;

    float radians = GMLReal_radians(-angleDeg);
#if defined(OF_FAST_LOOP) && !defined(OF_PC) && defined(USE_FLOAT_REALS)
    float sine, cosine;
    exactSinCosf(radians, &sine, &cosine); /* musl's sinf and cosf, bit for bit */
    SWRotation result = { key, cosine, sine };
#else
    SWRotation result = { key, cosf(radians), sinf(radians) };
#endif
    *entry = result;
    return result;
}

typedef struct {
    uintpixel_t* pixels;
    uint16_t* bounds;
    int x, y, width, height;
} SWRotatedCapture;

#if PIXEL_SIZE == 16 && !defined SW_DITHERED_BLENDING
enum { SWR_VINE_W = 511, SWR_VINE_H = 33,
       SWR_GROWTH_HEIGHT = 17, SWR_GROWTH_MAX_WIDTH = 271,
       SWR_GROWTH_ROW_RADIUS = SWR_GROWTH_MAX_WIDTH + SWR_GROWTH_HEIGHT + 2,
       SWR_GROWTH_CACHE_SLOTS = 16 };
typedef struct {
    uint32_t angleBits;
    float slope, intercept;
    int first, end, span;
    int16_t left[2 * SWR_GROWTH_ROW_RADIUS + 1];
} SWVineGrowthRows;

enum { SWR_VINE_BLOCK_SHIFT = 5, SWR_VINE_BLOCKS = (SWR_VINE_W >> SWR_VINE_BLOCK_SHIFT) + 1 };
typedef struct { uint8_t first, end; } SWVineCoverage;
typedef struct SWVineGrowthCache {
    SWVineGrowthRows entries[SWR_GROWTH_CACHE_SLOTS];
    const uintpixel_t* coverageSource;
    SWVineCoverage coverage[SWR_VINE_BLOCKS][SWR_VINE_BLOCKS];
} SWVineGrowthCache;

static void swrVineCoverage(SWVineGrowthCache* cache, const uintpixel_t* src, int pitch)
{
    if (cache->coverageSource == src) return;
    SWVineCoverage blocks[SWR_VINE_BLOCKS];
    for (int block = 0; block < SWR_VINE_BLOCKS; ++block) {
        SWVineCoverage bounds = { SWR_VINE_H, 0 };
        int first = block << SWR_VINE_BLOCK_SHIFT;
        int end = swrMin(first + (1 << SWR_VINE_BLOCK_SHIFT), SWR_VINE_W);
        for (int y = 0; y < SWR_VINE_H; ++y) {
            for (int x = first; x < end; ++x) {
                if (!swrIsOpaque(src[y * pitch + x])) continue;
                if (bounds.first > y) bounds.first = y;
                bounds.end = y + 1;
                break;
            }
        }
        blocks[block] = bounds;
    }
    for (int first = 0; first < SWR_VINE_BLOCKS; ++first) {
        SWVineCoverage bounds = { SWR_VINE_H, 0 };
        for (int end = first; end < SWR_VINE_BLOCKS; ++end) {
            bounds.first = swrMin(bounds.first, blocks[end].first);
            bounds.end = swrMax(bounds.end, blocks[end].end);
            cache->coverage[first][end] = bounds;
        }
    }
    cache->coverageSource = src;
}

static const SWVineGrowthRows* swrVineGrowthRows(SWTexture* texture, SWRotation rotation, int first, int end)
{
    if (first < -SWR_GROWTH_ROW_RADIUS || end > SWR_GROWTH_ROW_RADIUS + 1 ||
        !(fabsf(rotation.sine) >= 0.7f)) return NULL;
    if (texture->vineGrowthRows == NULL) {
        texture->vineGrowthRows = calloc(1, sizeof(*texture->vineGrowthRows));
        if (texture->vineGrowthRows == NULL) return NULL;
    }
    uint32_t hash = (rotation.angleBits ^ (rotation.angleBits >> 16)) * 0x9e3779b9u;
    SWVineGrowthRows* rows = &texture->vineGrowthRows->entries[hash >> 28];
    if (rows->span == 0 || rows->angleBits != rotation.angleBits) {
        // The two long edges depend on angle, height, and pivot Y only.
        // In screen space the growing vine always has height 17 and pivot Y 5.5.
        float invSine = 1.0f / rotation.sine;
        rows->angleBits = rotation.angleBits;
        rows->slope = rotation.cosine * invSine;
        rows->intercept = (invSine > 0.0f ? 5.5f - SWR_GROWTH_HEIGHT : 5.5f) * invSine - 0.5f;
        rows->span = swrCeiling(SWR_GROWTH_HEIGHT * fabsf(invSine)) + 4;
        rows->first = rows->end = first;
    }
    // Grow the cached interval as the on-screen vine lengthens. The row
    // sample center is row + 0.5, so its distance from the pivot is row - 5.
    while (rows->first > first) {
        int row = --rows->first;
        rows->left[row + SWR_GROWTH_ROW_RADIUS] = (int16_t) swrFloor(rows->slope * (row - 5) + rows->intercept);
    }
    while (rows->end < end) {
        int row = rows->end++;
        rows->left[row + SWR_GROWTH_ROW_RADIUS] = (int16_t) swrFloor(rows->slope * (row - 5) + rows->intercept);
    }
    return rows;
}

static bool swrFloweyVineBlockTarget(const SWRenderer* swr)
{
    return swr->portX == 0 && swr->portY == 0 && swr->portW == 320 && swr->portH == 240 &&
           swr->fb == swr->mainFb && !swr->drawingToSurface &&
           swr->fbPitch == 320 && ((uintptr_t) swr->fb & 3) == 0;
}

// In Speed, sample the original vine once per 2x2 screen block. This
// keeps the textured strike visible while reducing sampling and writes.
static void swrDrawFloweyVineBlocks(SWRenderer* swr, const SWVineGrowthRows* rows, SWRotation rotation,
                                   const uintpixel_t* src, int pitch, int dx, int dy, int dw, float pxa, float pya,
                                   int minX, int minY, int maxX, int maxY, uintpixel_t color)
{
    const float c = rotation.cosine, s = rotation.sine;
    const float scaleX = (float) SWR_VINE_W / dw, scaleY = (float) SWR_VINE_H / SWR_GROWTH_HEIGHT;
    const int x0 = minX & ~1, y0 = minY & ~1;
    const int xEnd = (maxX + 1) & ~1, yEnd = (maxY + 1) & ~1;
    const float ox = (float) x0 + 1.0f - pxa, oy = (float) y0 + 1.0f - pya;
    const int32_t stepU = swrFloor(c * scaleX * 131072.0f + 0.5f);
    const int32_t stepV = swrFloor(-s * scaleY * 131072.0f + 0.5f);
    const int32_t downU = swrFloor(s * scaleX * 131072.0f + 0.5f);
    const int32_t downV = swrFloor(c * scaleY * 131072.0f + 0.5f);
    // The rotated bounds have already been intersected with the viewport.
    int32_t startU = swrFloor(((c * ox + s * oy) + (pxa - dx)) * scaleX * 65536.0f + 0.5f);
    int32_t startV = swrFloor(((-s * ox + c * oy) + 5.5f) * scaleY * 65536.0f + 0.5f);
    const int leftOrigin = swrFloor(pxa) - 1;
    const bool tinted = (color & 0x7fff) != 0x7fff;
    for (int y = y0; y < yEnd; y += 2, startU += downU, startV += downV) {
        int left = leftOrigin + rows->left[y - dy + SWR_GROWTH_ROW_RADIUS];
        int from = swrMax((left - 2) & ~1, x0), to = swrMin((left + rows->span + 3) & ~1, xEnd);
        if (from >= to) continue;
        int32_t u = startU + ((from - x0) >> 1) * stepU;
        int32_t v = startV + ((from - x0) >> 1) * stepV;
        uintpixel_t* top = swr->fb + y * 320;
        uintpixel_t* bottom = top + 320;
#if defined(__has_builtin)
#if __has_builtin(__builtin_assume_aligned)
        top = __builtin_assume_aligned(top, 4);
        bottom = __builtin_assume_aligned(bottom, 4);
#endif
#endif
        swrDirtyRow(swr, y, from, to);
        swrDirtyRow(swr, y + 1, from, to);
        for (int x = from; x < to; x += 2, u += stepU, v += stepV) {
            unsigned tx = (unsigned) (u >> 16), ty = (unsigned) (v >> 16);
            if (tx >= SWR_VINE_W || ty >= SWR_VINE_H) continue;
            uintpixel_t pixel = src[ty * pitch + tx];
            if (!swrIsOpaque(pixel)) continue;
            if (tinted) pixel = tint(color, pixel);
            uint32_t pair = pixel | ((uint32_t) pixel << 16);
            memcpy(top + x, &pair, sizeof(pair));
            memcpy(bottom + x, &pair, sizeof(pair));
        }
    }
}

// A growing strike keeps its angle, so the inverse transform advances by a
// constant per row as well as per column. Re-anchor every 16 rows and use the
// float sampler at texel boundaries to retain its edge and colour rounding.
static void swrDrawGrowingVineRows(SWRenderer* swr, const SWVineGrowthRows* rows, SWRotation rotation,
                                  const uintpixel_t* src, int pitch, SWVineGrowthCache* cache, int dx, int dy, int dw,
                                  float pxa, float pya, int minX, int minY, int maxX, int maxY,
                                  SWRotatedCapture* capture)
{
    const float c = rotation.cosine, s = rotation.sine;
    const float xScale = (float) SWR_VINE_W / dw, yScale = (float) SWR_VINE_H / SWR_GROWTH_HEIGHT;
    const float pivotX = pxa - dx, pivotY = pya - dy;
    const int leftOrigin = swrFloor(pxa) - 1;
    const int32_t acrossU = swrFloor((c * xScale) * 65536.0f + 0.5f);
    const int32_t acrossV = swrFloor((-s * yScale) * 65536.0f + 0.5f);
    const int32_t downU = swrFloor((s * xScale) * 65536.0f + 0.5f);
    const int32_t downV = swrFloor((c * yScale) * 65536.0f + 0.5f);
    const bool descending = acrossV < 0;
    const uint32_t vStep = descending ? -acrossV : acrossV;
    // The sine gate keeps vStep above one texel per pixel. A 29-bit
    // reciprocal with a 4-bit distance shift fits the row bounds in 32 bits.
    const uint32_t inverseStep = (1u << 29) / vStep;
    // At most 16 rows and 29 pixels across a row, with scales below eight.
    // 512 fixed-point units cover the step rounding and the float transform.
    enum { texelBand = 512 };
    swrVineCoverage(cache, src, pitch);
    int previousY = minY - 2, previousX = 0;
    int32_t startU = 0, startV = 0;
    for (int y = minY; y < maxY; ++y) {
        int left = leftOrigin + rows->left[y - dy + SWR_GROWTH_ROW_RADIUS];
        int from = swrMax(left, minX), to = swrMin(left + rows->span, maxX);
        if (from >= to) continue;
        float oy = (float) y + 0.5f - pya;
        if (y != previousY + 1 || (y & 15) == 0) {
            float ox = (float) from + 0.5f - pxa;
            float lx = (c * ox + s * oy) + pivotX;
            float ly = (-s * ox + c * oy) + pivotY;
            startU = swrFloor((lx * xScale) * 65536.0f + 0.5f);
            startV = swrFloor((ly * yScale) * 65536.0f + 0.5f);
        } else {
            int delta = from - previousX;
            startU += delta * acrossU + downU;
            startV += delta * acrossV + downV;
        }
        previousY = y;
        previousX = from;
        // Alpha is binary. For every texture column this screen row could
        // sample, find a conservative span of opaque source rows. Leave the
        // exact sampler in charge near the fixed-point rounding margin.
        int count = to - from;
        int32_t endU = startU + (count - 1) * acrossU;
        int firstTx = (swrMin(startU, endU) - texelBand) >> 16;
        int lastTx = (swrMax(startU, endU) + texelBand) >> 16;
        if (lastTx < 0 || firstTx >= SWR_VINE_W) continue;
        int firstBlock = swrMax(firstTx, 0) >> SWR_VINE_BLOCK_SHIFT;
        int lastBlock = swrMin(lastTx, SWR_VINE_W - 1) >> SWR_VINE_BLOCK_SHIFT;
        SWVineCoverage opaque = cache->coverage[firstBlock][lastBlock];
        if (opaque.first >= opaque.end) continue;
        int32_t low = (opaque.first << 16) - texelBand, high = (opaque.end << 16) + texelBand - 1;
        int32_t rowStart = startV, rowEnd = startV + (count - 1) * acrossV;
        if (descending) {
            int32_t save = low;
            low = -high;
            high = -save;
            rowStart = -rowStart;
            rowEnd = -rowEnd;
        }
        // Round the reciprocal and distance down. Any leftover edge pixels
        // are tested normally; rounding cannot cut an opaque pixel.
        int skipLeft = rowStart < low ? ((uint32_t) ((low - rowStart) >> 4) * inverseStep) >> 25 : 0;
        int skipRight = rowEnd > high ? ((uint32_t) ((rowEnd - high) >> 4) * inverseStep) >> 25 : 0;
        if (skipLeft + skipRight >= count) continue;
        from += skipLeft;
        to -= skipRight;
        int32_t u = startU + skipLeft * acrossU, v = startV + skipLeft * acrossV;
        uintpixel_t* dst;
        if (capture != NULL) {
            int row = y - minY;
            capture->bounds[2 * row] = (uint16_t) (from - minX);
            capture->bounds[2 * row + 1] = (uint16_t) (to - minX);
            dst = capture->pixels + row * capture->width + from - minX;
        } else {
            dst = swr->fb + y * swr->fbPitch + from;
            swrDirtyRow(swr, y, from, to);
        }
        for (int x = from; x < to; ++x, ++dst, u += acrossU, v += acrossV) {
            int tx, ty;
            if ((uint32_t) ((u & 0xffff) - texelBand) < 65536 - 2 * texelBand &&
                (uint32_t) ((v & 0xffff) - texelBand) < 65536 - 2 * texelBand) {
                tx = u >> 16;
                ty = v >> 16;
                if ((unsigned) tx >= SWR_VINE_W || (unsigned) ty >= SWR_VINE_H) continue;
            } else {
                float ox = (float) x + 0.5f - pxa;
                float lx = (c * ox + s * oy) + pivotX;
                float ly = (-s * ox + c * oy) + pivotY;
                if (lx < 0.0f || ly < 0.0f || lx >= (float) dw || ly >= SWR_GROWTH_HEIGHT) continue;
                tx = swrMin((int) (lx * xScale), SWR_VINE_W - 1);
                ty = swrMin((int) (ly * yScale), SWR_VINE_H - 1);
            }
            uintpixel_t pixel = src[ty * pitch + tx];
            if (swrIsOpaque(pixel)) *dst = pixel;
        }
    }
}
#endif

#ifdef SW_HAS_PREMUL_BLEND
// ==== Turned sprites ====
//
// Three things keep a turned sprite cheap. Only pixels inside its outline are looked at, the convex shape round its
// opaque texels, which is worked out once for each sprite and then turned with it. Where a lot in there is transparent
// all the same, each transparent texel says how far it is to the nearest opaque one, and as many pixels are passed over.
// And along a row the texel is followed in whole numbers. The sum in swrTurnedTexel is what decides which texel a pixel
// takes, and the whole numbers are never far from it, so only a pixel close to a line between two texels needs the sum.

// Rows of texels an outline is made from; those of a taller sprite are taken a few at a time.
enum { SWR_OUTLINE_ROWS = 64, SWR_OUTLINES_KEPT = 32 };
// How much wider the outline is than the texels, in texels. Turning it and following its edges down the screen is
// off by far less.
#define SWR_OUTLINE_SPARE 0.0625f

typedef struct { uint16_t x, y; bool left, upper; } SWOutlineCorner; // left, upper: where outwards is
typedef struct SWTurnedOutline {
    struct SWTurnedOutline* next;
    uint16_t sx, sy, sw, sh;
    bool blank, sparse;        // every transparent texel is 0; a quarter of the outline or more is transparent
    int drawn;                 // while it could do with gaps and has none: how many pixels its draws came to
    uintpixel_t* gaps;         // see swrMakeGaps, or NULL
    int count;                 // 0: nothing in it is opaque
    SWOutlineCorner corners[]; // in texels from the sprite's corner: up its left side, then down its right
} SWTurnedOutline;

// What to add to pass over the pixels up to the next that may be opaque.
typedef struct { int32_t bytes; uint32_t u, v; } SWTurnedJump;
enum { SWR_GAP_MOST = 15, SWR_GAP_TEXELS = 32768 }; // the furthest gap told apart, the largest sprite they are worked out for

typedef struct { int x, y; } SWOutlinePoint;

// Adds a point to one side of an outline, dropping those before it that it leaves inside.
static int swrOutlineAdd(SWOutlinePoint* side, int count, int x, int y)
{
    while (count >= 2) {
        SWOutlinePoint a = side[count - 2], b = side[count - 1];
        if ((b.x - a.x) * (y - b.y) - (b.y - a.y) * (x - b.x) > 0) break;
        count--;
    }
    side[count] = (SWOutlinePoint) { x, y };
    return count + 1;
}

static SWTurnedOutline* swrMakeOutline(const SWTexture* texture, int sx, int sy, int sw, int sh)
{
    // How far left and right the opaque texels just above or below each line between rows reach.
    int left[SWR_OUTLINE_ROWS + 1], right[SWR_OUTLINE_ROWS + 1];
    int rowsPer = (sh + SWR_OUTLINE_ROWS - 1) / SWR_OUTLINE_ROWS, lines = (sh + rowsPer - 1) / rowsPer;
    for (int i = 0; i <= lines; i++) { left[i] = sw; right[i] = 0; }
    for (int i = 0; i < lines; i++) {
        int from = sw, to = 0;
        for (int y = i * rowsPer; y < sh && y < (i + 1) * rowsPer; y++) {
            const uintpixel_t* row = &texture->buffer[(sy + y) * texture->width + sx];
            int x = 0;
            while (x < from && !swrIsOpaque(row[x])) x++;
            from = x;
            for (x = sw; x > to && !swrIsOpaque(row[x - 1]);) x--;
            to = x;
        }
        if (from >= to) continue;
        for (int line = i; line <= i + 1; line++) {
            left[line] = swrMin(left[line], from);
            right[line] = swrMax(right[line], to);
        }
    }
    SWOutlinePoint points[2 * (SWR_OUTLINE_ROWS + 1)];
    int lefts = 0, count;
    for (int i = lines; i >= 0; i--)
        if (left[i] < right[i]) lefts = swrOutlineAdd(points, lefts, left[i], swrMin(i * rowsPer, sh));
    count = lefts;
    for (int i = 0; i <= lines; i++)
        if (left[i] < right[i]) count = lefts + swrOutlineAdd(points + lefts, count - lefts, right[i], swrMin(i * rowsPer, sh));

    SWTurnedOutline* outline = (SWTurnedOutline*) malloc(sizeof(*outline) + (size_t) count * sizeof(outline->corners[0]));
    if (outline == NULL) return NULL;
    int opaque = 0, area = 0;
    uint32_t colors = 0; // of the transparent texels
    for (int y = 0; y < sh; y++) {
        const uintpixel_t* row = &texture->buffer[(sy + y) * texture->width + sx];
        for (int x = 0; x < sw; x++) {
            if (swrIsOpaque(row[x])) opaque++;
            else colors |= row[x];
        }
    }
    for (int i = 0, last = count - 1; i < count; last = i++) area += points[last].x * points[i].y - points[i].x * points[last].y; // twice
    *outline = (SWTurnedOutline) { .sx = (uint16_t) sx, .sy = (uint16_t) sy, .sw = (uint16_t) sw, .sh = (uint16_t) sh,
                                   .blank = colors == 0, .sparse = 8 * opaque <= 3 * swrAbs(area), .count = count };
    for (int i = 0; i < count; i++) {
        // Each side has a straight upright piece in the middle, with one corner above it and one below.
        int x = points[i].x, next = points[i + 1 < count ? i + 1 : 0].x;
        bool onLeft = i < lefts;
        outline->corners[i] = (SWOutlineCorner) { (uint16_t) x, (uint16_t) points[i].y, onLeft, onLeft ? next > x : next >= x };
    }
    return outline;
}

FORCE_INLINE int swrGapFrom(uintpixel_t texel) { return swrIsOpaque(texel) ? 0 : texel; }

// A copy of the sprite's texels in which each transparent one is its gap: how many texels, across, down or both, it is
// from the nearest opaque one, up to SWR_GAP_MOST, times the size of an SWTurnedJump. The first column and the first row
// are in it twice, because a mirrored draw shows them so. NULL when there is no memory for it.
static uintpixel_t* swrMakeGaps(const SWTexture* texture, int sx, int sy, int sw, int sh)
{
    int pitch = sw + 1;
    uintpixel_t* gaps = (uintpixel_t*) malloc((size_t) pitch * (sh + 1) * sizeof(uintpixel_t));
    if (gaps == NULL) return NULL;
    // Down from the top left, each from those above and before it; then back up from the bottom right.
    for (int pass = 0; pass < 2; pass++) {
        int step = pass == 0 ? 1 : -1;
        for (int j = 0; j < sh; j++) {
            int y = pass == 0 ? j : sh - 1 - j;
            uintpixel_t* row = &gaps[(y + 1) * pitch + 1];
            const uintpixel_t* beside = row - step * pitch; // the row done before, when there is one
            const uintpixel_t* source = &texture->buffer[(sy + y) * texture->width + sx];
            for (int i = 0; i < sw; i++) {
                int x = pass == 0 ? i : sw - 1 - i;
                if (swrIsOpaque(source[x])) { row[x] = source[x]; continue; }
                int gap = (SWR_GAP_MOST - 1) * (int) sizeof(SWTurnedJump);
                if (i > 0) gap = swrMin(gap, swrGapFrom(row[x - step]));
                if (j > 0) {
                    gap = swrMin(gap, swrGapFrom(beside[x]));
                    if (i > 0) gap = swrMin(gap, swrGapFrom(beside[x - step]));
                    if (i < sw - 1) gap = swrMin(gap, swrGapFrom(beside[x + step]));
                }
                gap += (int) sizeof(SWTurnedJump);
                row[x] = (uintpixel_t) (pass == 0 ? gap : swrMin(gap, row[x]));
            }
        }
    }
    for (int y = 1; y <= sh; y++) gaps[y * pitch] = gaps[y * pitch + 1];
    memcpy(gaps, gaps + pitch, (size_t) pitch * sizeof(uintpixel_t));
    return gaps;
}

// The outline of texels [sx, sx + sw) x [sy, sy + sh), or NULL when there is no memory for it. The last ones used are kept.
static SWTurnedOutline* swrTurnedOutline(SWTexture* texture, int sx, int sy, int sw, int sh)
{
    SWTurnedOutline** link = &texture->turnedOutlines;
    SWTurnedOutline* found = NULL;
    for (int i = 1; *link != NULL; link = &(*link)->next, i++) {
        SWTurnedOutline* have = *link;
        if (have->sx == sx && have->sy == sy && have->sw == sw && have->sh == sh) {
            found = have;
            *link = have->next;
            break;
        }
        if (i == SWR_OUTLINES_KEPT) {
            free(have->gaps);
            free(have);
            *link = NULL;
            break;
        }
    }
    if (found == NULL) found = swrMakeOutline(texture, sx, sy, sw, sh);
    if (found == NULL) return NULL;
    found->next = texture->turnedOutlines;
    texture->turnedOutlines = found;
    return found;
}

static void swrFreeOutlines(SWTexture* texture)
{
    while (texture->turnedOutlines != NULL) {
        SWTurnedOutline* next = texture->turnedOutlines->next;
        free(texture->turnedOutlines->gaps);
        free(texture->turnedOutlines);
        texture->turnedOutlines = next;
    }
}

// A texel's place in whole numbers has 20 bits below the point. It is kept a little too high, by `slack`, so that a
// pixel is within `slack` of a line between texels exactly when the bits of `lines` are all clear.
#define SWR_TURNED_BITS 20
#define SWR_TURNED_PORT 640      // the widest and highest target it is made for
#define SWR_TURNED_REACH 1024.0f // how far from the pivot

typedef struct {
    // A mirrored draw takes the whole part of (size - 1 - place), and 0 when that is below 0: seen from the other end it
    // is a draw like any other, with the first texel there twice. So for one, `texels` and all places start a texel early.
    const uintpixel_t* texels; // the sprite's first; a transparent one is 0 or its gap
    int pitch, sw, sh;
    bool flipX, flipY;
    // For the sum: the rotation, the point it turns about on the screen and in the sprite, the sprite's size on the
    // screen and texels per pixel.
    float cosine, sine, aboutX, aboutY, pivotX, pivotY, width, height, scaleX, scaleY;
    // The texel's place at column 0 of the first row, and what a step across and a row down add to it.
    uint32_t firstU, firstV, acrossU, acrossV, downU, downV, limitU, limitV, lines;
    int top, first, rows; // first: the first row with a pixel to look at, counted from top
    bool whole;           // none of it is off the target
    uintpixel_t tintColor;
    int alpha;
    SWTurnedJump jump[SWR_GAP_MOST + 1]; // for each gap, and for 0 the next pixel
    struct { int16_t from, to; } row[SWR_TURNED_PORT]; // the pixels inside the outline
} SWTurnedDraw;

FORCE_INLINE void swrTurnedPlace(const SWTurnedDraw* t, int x, int y, float* u, float* v)
{
    float ox = (float) x + 0.5f - t->aboutX, oy = (float) y + 0.5f - t->aboutY;
    float lx =  t->cosine * ox + t->sine * oy;
    float ly = -t->sine * ox + t->cosine * oy;
    *u = lx + t->pivotX;
    *v = ly + t->pivotY;
}

// The texel a pixel takes, by the sum. 0 when it is outside the sprite.
static NOINLINE uintpixel_t swrTurnedTexel(const SWTurnedDraw* t, int x, int y)
{
    float u, v;
    swrTurnedPlace(t, x, y, &u, &v);
    if (u < 0 || v < 0 || u >= t->width || v >= t->height) return 0;
    u *= t->scaleX; v *= t->scaleY;
    int tx = t->flipX ? 1 + (int) ((float) (t->sw - 1) - u) : swrMin((int) u, t->sw - 1);
    int ty = t->flipY ? 1 + (int) ((float) (t->sh - 1) - v) : swrMin((int) v, t->sh - 1);
    return t->texels[ty * t->pitch + tx];
}

typedef enum { SWR_TURNED_PLAIN, SWR_TURNED_TINTED, SWR_TURNED_BLENDED, SWR_TURNED_OTHER } SWTurnedKind;

// Where the opaque pixels of a draw went, a run at a time, counted from (x, y).
typedef struct { int16_t x, y; uint16_t count, offset; } SWRasterSpan; // offset: how many pixels the runs before it have
typedef struct {
    SWRasterSpan* spans;
    int limit, count, pixels; // more than `limit` are counted and not kept
    int x, y;
} SWTurnedNote;

FORCE_INLINE void swrNoteRun(SWTurnedNote* note, int x, int y, int count)
{
    if (note->count < note->limit)
        note->spans[note->count] = (SWRasterSpan) { (int16_t) (x - note->x), (int16_t) (y - note->y), (uint16_t) count, (uint16_t) note->pixels };
    note->count++;
    note->pixels += count;
}

FORCE_INLINE void swrDrawTurnedRows(SWRenderer* swr, const SWTurnedDraw* t, SWTurnedKind kind, SWTurnedNote* note)
{
    const uintpixel_t* texels = t->texels;
    uint32_t pitch = (uint32_t) t->pitch, acrossU = t->acrossU, acrossV = t->acrossV, lines = t->lines;
    uint32_t rowU = t->firstU, rowV = t->firstV;
    // What the last texel gave, for a blended draw over the last pixel it went onto: most sprites have few colours, and
    // much of what is under them only one. No opaque texel is 0.
    uint32_t last = 0;
    uintpixel_t color = 0;
    for (int i = t->first; i < t->rows; i++, rowU += t->downU, rowV += t->downV) {
        int from = swrMax(t->row[i].from, swr->portX), to = swrMin(t->row[i].to, swr->portX + swr->portW), y = t->top + i;
        if (from >= to) continue;
        // The outline reaches past the sprite's edges by its spare part.
        uint32_t u = rowU + (uint32_t) from * acrossU, v = rowV + (uint32_t) from * acrossV;
        while (u >= t->limitU || v >= t->limitV) {
            if (++from == to) break;
            u += acrossU; v += acrossV;
        }
        uint32_t endU = rowU + (uint32_t) (to - 1) * acrossU, endV = rowV + (uint32_t) (to - 1) * acrossV;
        while (to > from && (endU >= t->limitU || endV >= t->limitV)) { to--; endU -= acrossU; endV -= acrossV; }
        if (from == to) continue;
        swrDirtyRow(swr, y, from, to);
        uintpixel_t* dst = swr->fb + y * swr->fbPitch + from;
        const uintpixel_t* end = dst + (to - from);
        const uintpixel_t* run = dst; // when noting them down: where the run under way began
        do {
            int32_t texel; // below 0 when it is opaque: the top bit says so
            if (LIKELY((u & lines) != 0) && LIKELY((v & lines) != 0)) texel = (int16_t) texels[(v >> SWR_TURNED_BITS) * pitch + (u >> SWR_TURNED_BITS)];
            else texel = (int16_t) swrTurnedTexel(t, to - (int) (end - dst), y);
            if (LIKELY(texel < 0)) {
                if (kind == SWR_TURNED_PLAIN) {
                    *dst = (uintpixel_t) texel;
                } else if (kind == SWR_TURNED_TINTED) {
                    if (UNLIKELY((uint32_t) texel != last)) {
                        last = (uint32_t) texel;
                        color = tint(t->tintColor, (uintpixel_t) texel);
                    }
                    *dst = color;
                } else if (kind == SWR_TURNED_BLENDED) {
                    uint32_t both = (uint32_t) texel << 16 | *dst;
                    if (UNLIKELY(both != last)) {
                        last = both;
                        uint32_t over = tint(t->tintColor, (uintpixel_t) texel), alpha = (uint32_t) t->alpha;
                        color = swrBlendPremultiplied((uintpixel_t) both, swrSpreadRedBlue(over) * alpha, swrGreen(over) * alpha, 256 - alpha);
                    }
                    *dst = color;
                } else {
                    alphaBlend(dst, tint(t->tintColor, (uintpixel_t) texel), swr->blendMode, t->alpha);
                }
                dst++; u += acrossU; v += acrossV;
            } else {
                const SWTurnedJump* jump = (const SWTurnedJump*) ((const char*) t->jump + texel);
                if (note != NULL && run != dst) swrNoteRun(note, to - (int) (end - run), y, (int) (dst - run));
                run = dst;
                if ((const char*) end - (const char*) dst <= jump->bytes) break;
                dst = (uintpixel_t*) ((char*) dst + jump->bytes); u += jump->u; v += jump->v;
                run = dst;
            }
        } while (dst != end);
        if (note != NULL && run != dst) swrNoteRun(note, to - (int) (end - run), y, (int) (dst - run));
    }
}

static NOINLINE void swrDrawTurnedPlain(SWRenderer* swr, const SWTurnedDraw* t) { swrDrawTurnedRows(swr, t, SWR_TURNED_PLAIN, NULL); }
static NOINLINE void swrDrawTurnedTinted(SWRenderer* swr, const SWTurnedDraw* t) { swrDrawTurnedRows(swr, t, SWR_TURNED_TINTED, NULL); }
static NOINLINE void swrDrawTurnedBlended(SWRenderer* swr, const SWTurnedDraw* t) { swrDrawTurnedRows(swr, t, SWR_TURNED_BLENDED, NULL); }
static NOINLINE void swrDrawTurnedOther(SWRenderer* swr, const SWTurnedDraw* t) { swrDrawTurnedRows(swr, t, SWR_TURNED_OTHER, NULL); }
static NOINLINE void swrDrawTurnedNoting(SWRenderer* swr, const SWTurnedDraw* t, SWTurnedNote* note) { swrDrawTurnedRows(swr, t, SWR_TURNED_TINTED, note); }

// The pixels of each row that are inside the outline, once turned; false when it is nowhere on the target.
static bool swrTurnOutline(const SWRenderer* swr, SWTurnedDraw* t, const SWTurnedOutline* outline)
{
    // From texels to the screen: the sum the other way round. Mirrored one way, going round it turns the other way.
    float perTexelX = 1.0f / t->scaleX, perTexelY = 1.0f / t->scaleY, fromX = -t->pivotX, fromY = -t->pivotY;
    float left = SWR_OUTLINE_SPARE, above = SWR_OUTLINE_SPARE;
    if (t->flipX) { fromX += (float) (t->sw - 1) * perTexelX; perTexelX = -perTexelX; left += 1.0f; }
    if (t->flipY) { fromY += (float) (t->sh - 1) * perTexelY; perTexelY = -perTexelY; above += 1.0f; }
    bool mirrored = t->flipX != t->flipY;
    float xx = t->cosine * perTexelX, xy = -t->sine * perTexelY, yx = t->sine * perTexelX, yy = t->cosine * perTexelY;
    float atX = t->aboutX + (t->cosine * fromX - t->sine * fromY), atY = t->aboutY + (t->sine * fromX + t->cosine * fromY);
    struct { float x, y; } corners[2 * (SWR_OUTLINE_ROWS + 1) + 1];
    int count = outline->count;
    float minX = FLT_MAX, maxX = -FLT_MAX, minY = FLT_MAX, maxY = -FLT_MAX;
    for (int i = 0; i < count; i++) {
        SWOutlineCorner corner = outline->corners[i];
        float u = (float) corner.x + (corner.left ? -left : SWR_OUTLINE_SPARE), v = (float) corner.y + (corner.upper ? -above : SWR_OUTLINE_SPARE);
        float x = xx * u + xy * v + atX, y = yx * u + yy * v + atY;
        corners[i].x = x; corners[i].y = y;
        if (x < minX) minX = x;
        if (x > maxX) maxX = x;
        if (y < minY) minY = y;
        if (y > maxY) maxY = y;
    }
    corners[count] = corners[0];
    int top = swrMax(swrCeiling(minY - 0.5f), swr->portY), bottom = swrMin(swrCeiling(maxY - 0.5f), swr->portY + swr->portH);
    if (top >= bottom || maxX < (float) swr->portX || minX > (float) (swr->portX + swr->portW)) return false;
    t->top = top;
    t->rows = bottom - top;
    t->whole = minX >= (float) swr->portX && maxX <= (float) (swr->portX + swr->portW) && minY >= (float) swr->portY && maxY <= (float) (swr->portY + swr->portH);
    for (int i = 0; i < t->rows; i++) { t->row[i].from = INT16_MAX; t->row[i].to = INT16_MIN; }
    for (int i = 0; i < count; i++) {
        // Going round it, an edge that leads up is on the left and one that leads down on the right.
        bool leadsUp = corners[i + 1].y < corners[i].y, onLeft = leadsUp != mirrored;
        int a = leadsUp ? i + 1 : i, b = leadsUp ? i : i + 1; // its upper end and its lower one
        int from = swrMax(swrCeiling(corners[a].y - 0.5f), top), to = swrMin(swrCeiling(corners[b].y - 0.5f), bottom);
        if (from >= to) continue;
        float slope = (corners[b].x - corners[a].x) / (corners[b].y - corners[a].y), x = corners[a].x + ((float) from + 0.5f - corners[a].y) * slope;
        // The first pixel whose middle is right of a left edge, and the first whose middle is right of a right one.
        int32_t at = (int32_t) (x * 65536.0f) + 32767, step = to - from > 1 ? (int32_t) (slope * 65536.0f) : 0;
        if (onLeft) {
            for (int r = from - top; r < to - top; r++, at += step) if (t->row[r].from > at >> 16) t->row[r].from = (int16_t) (at >> 16);
        } else {
            for (int r = from - top; r < to - top; r++, at += step) if (t->row[r].to < at >> 16) t->row[r].to = (int16_t) (at >> 16);
        }
    }
    return true;
}

typedef enum { SWR_TURNED_UNFIT, SWR_TURNED_NOTHING, SWR_TURNED_DRAW } SWTurnedUse;

// Works out all that a draw needs. UNFIT: it is not one this is made for. NOTHING: it draws nothing.
static SWTurnedUse swrPrepareTurned(SWRenderer* swr, SWTurnedDraw* t, int dx, int dy, int dw, int dh,
                                    SWTexture* texture, int sx, int sy, int sw, int sh, bool flipX, bool flipY,
                                    uintpixel_t tintColor, int alpha, SWRotation rotation, float pivotX, float pivotY)
{
    if (!texture->immutable || swr->portW > SWR_TURNED_PORT || swr->portH > SWR_TURNED_PORT ||
        dw <= 0 || dh <= 0 || dw > 4096 || dh > 4096 || sw <= 0 || sh <= 0 || sw > 1024 || sh > 1024 || sw >= 8 * dw || sh >= 8 * dh ||
        sx < 0 || sy < 0 || sx + sw > texture->width || sy + sh > texture->height) return SWR_TURNED_UNFIT;
    t->cosine = rotation.cosine; t->sine = rotation.sine;
    t->aboutX = pivotX + dx; t->aboutY = pivotY + dy;
    t->pivotX = t->aboutX - dx; t->pivotY = t->aboutY - dy;
    t->width = (float) dw; t->height = (float) dh;
    t->scaleX = (float) sw / dw; t->scaleY = (float) sh / dh;
    t->sw = sw; t->sh = sh;
    t->flipX = flipX; t->flipY = flipY;
    // What the sum adds up has to be small enough for its rounding to stay well inside `slack`.
    float portX = (float) swr->portX - t->aboutX, portY = (float) swr->portY - t->aboutY;
    if (!(fabsf(t->pivotX) <= SWR_TURNED_REACH && fabsf(t->pivotY) <= SWR_TURNED_REACH &&
          portX >= -SWR_TURNED_REACH && portX + (float) swr->portW <= SWR_TURNED_REACH &&
          portY >= -SWR_TURNED_REACH && portY + (float) swr->portH <= SWR_TURNED_REACH &&
          fabsf(t->cosine) <= 1.0f && fabsf(t->sine) <= 1.0f)) return SWR_TURNED_UNFIT;
    if (swr->blendMode == bm_normal && alpha < 4) return SWR_TURNED_NOTHING; // as alphaBlend
    SWTurnedOutline* outline = swrTurnedOutline(texture, sx, sy, sw, sh);
    if (outline == NULL) return SWR_TURNED_UNFIT;
    if (outline->count == 0 || !swrTurnOutline(swr, t, outline)) return SWR_TURNED_NOTHING;
    // The gaps are worked out once the sprite has been drawn at as many pixels as it has texels: then they pay.
    bool mirrored = flipX || flipY;
    if (outline->gaps == NULL && sw * sh <= SWR_GAP_TEXELS) {
        if (mirrored || outline->sparse) outline->drawn = swrMin(outline->drawn + dw * dh, sw * sh);
        if (!outline->blank || outline->drawn == sw * sh) outline->gaps = swrMakeGaps(texture, sx, sy, sw, sh);
    }
    if (outline->gaps == NULL && (mirrored || !outline->blank)) return SWR_TURNED_UNFIT;

    t->pitch = outline->gaps != NULL ? sw + 1 : texture->width;
    t->texels = outline->gaps != NULL ? outline->gaps + (flipY ? 0 : t->pitch) + (flipX ? 0 : 1) : &texture->buffer[sy * texture->width + sx];
    t->tintColor = tintColor;
    t->alpha = alpha;
    // The whole numbers are within `slack` of the sum: half a unit a step at the most, over at most 640 steps each way,
    // and what the sum itself is off by, which grows with the texels to a pixel.
    uint32_t slack = 1u << (sw <= 2 * dw && sh <= 2 * dh ? 11 : 13);
    t->lines = (1u << SWR_TURNED_BITS) - 2 * slack;
    t->limitU = ((uint32_t) sw << SWR_TURNED_BITS) + 2 * slack;
    t->limitV = ((uint32_t) sh << SWR_TURNED_BITS) + 2 * slack;
    float unit = (float) (1 << SWR_TURNED_BITS);
    float scaleU = (flipX ? -t->scaleX : t->scaleX) * unit, scaleV = (flipY ? -t->scaleY : t->scaleY) * unit;
    t->acrossU = (uint32_t) (int32_t) floorf( t->cosine * scaleU + 0.5f);
    t->acrossV = (uint32_t) (int32_t) floorf(-t->sine   * scaleV + 0.5f);
    t->downU   = (uint32_t) (int32_t) floorf( t->sine   * scaleU + 0.5f);
    t->downV   = (uint32_t) (int32_t) floorf( t->cosine * scaleV + 0.5f);
    // A pixel's texel is as far from the last one's as the step says, give or take twice `slack`.
    int reach = swrMax(swrAbs((int32_t) t->acrossU), swrAbs((int32_t) t->acrossV));
    for (int gap = 0; gap <= (outline->gaps != NULL ? SWR_GAP_MOST : 0); gap++) {
        int pixels = gap < 2 ? 1 : 1 + (((gap - 1) << SWR_TURNED_BITS) - (1 << 14)) / reach;
        t->jump[gap] = (SWTurnedJump) { pixels * (int) sizeof(uintpixel_t), (uint32_t) pixels * t->acrossU, (uint32_t) pixels * t->acrossV };
    }
    // Followed from the first pixel there is to look at.
    int x, right = swr->portX + swr->portW;
    for (t->first = 0;; t->first++) {
        if (t->first == t->rows) return SWR_TURNED_NOTHING;
        x = swrMax(t->row[t->first].from, swr->portX);
        if (x < swrMin(t->row[t->first].to, right)) break;
    }
    float u, v;
    swrTurnedPlace(t, x, t->top + t->first, &u, &v);
    u *= t->scaleX; v *= t->scaleY;
    if (flipX) u = (float) sw - u;
    if (flipY) v = (float) sh - v;
    t->firstU = (uint32_t) (int32_t) floorf(u * unit + 0.5f) + slack - (uint32_t) x * t->acrossU;
    t->firstV = (uint32_t) (int32_t) floorf(v * unit + 0.5f) + slack - (uint32_t) x * t->acrossV;
    return SWR_TURNED_DRAW;
}

// Draws a turned sprite; false, with nothing drawn, for one it is not made for.
static bool swrDrawTurnedSprite(SWRenderer* swr, int dx, int dy, int dw, int dh, SWTexture* texture, int sx, int sy, int sw, int sh, bool flipX, bool flipY,
                                uintpixel_t tintColor, int alpha, SWRotation rotation, float pivotX, float pivotY)
{
    SWTurnedDraw t;
    SWTurnedUse use = swrPrepareTurned(swr, &t, dx, dy, dw, dh, texture, sx, sy, sw, sh, flipX, flipY, tintColor, alpha, rotation, pivotX, pivotY);
    if (use != SWR_TURNED_DRAW) return use == SWR_TURNED_NOTHING;
    if (swr->blendMode != bm_normal) swrDrawTurnedOther(swr, &t);
    else if (alpha <= 253) swrDrawTurnedBlended(swr, &t);
    else if ((tintColor & 0x7fff) == 0x7fff) swrDrawTurnedPlain(swr, &t);
    else swrDrawTurnedTinted(swr, &t);
    return true;
}
#endif

static void swrDrawSpriteRotatedInternal(
    Renderer* renderer, int dx, int dy, int dw, int dh,
    SWTexture* texture, int sx, int sy, int sw, int sh,
    uintpixel_t tintColor, int alpha,
    float angleDeg,
    float pivotX,
    float pivotY,
    SWRotatedCapture* capture,
    bool floweyGrowth
)
{
    SWRenderer* swr = (SWRenderer*) renderer;
    
    bool flipX = false, flipY = false;
    if (dw < 0) { dw = -dw; dx -= dw; pivotX = dw - pivotX; flipX = true; }
    if (dh < 0) { dh = -dh; dy -= dh; pivotY = dh - pivotY; flipY = true; }
    
    SWRotation rotation = swrSpriteRotation(swr, angleDeg);
#ifdef SW_HAS_PREMUL_BLEND
    if (capture == NULL && !floweyGrowth &&
        swrDrawTurnedSprite(swr, dx, dy, dw, dh, texture, sx, sy, sw, sh, flipX, flipY, tintColor, alpha, rotation, pivotX, pivotY)) return;
#endif
    float cosA = rotation.cosine, sinA = rotation.sine;
    
    float cnrx[4], cnry[4];
    cnrx[0] = cnrx[3] = dx;
    cnry[0] = cnry[1] = dy;
    cnrx[1] = cnrx[2] = dx + dw;
    cnry[2] = cnry[3] = dy + dh;
    
    float pxa = pivotX + dx;
    float pya = pivotY + dy;
    
    float minXf = FLT_MAX, minYf = FLT_MAX, maxXf = -FLT_MAX, maxYf = -FLT_MAX;
    float quadX[4], quadY[4]; // the turned rectangle's corners, in order round it
    for (int i = 0; i < 4; i++)
    {
        float cxi = cnrx[i] - pxa;
        float cyi = cnry[i] - pya;
        float rx = cosA * cxi - sinA * cyi + pxa;
        float ry = sinA * cxi + cosA * cyi + pya;
        quadX[i] = rx;
        quadY[i] = ry;
        if (minXf > rx) minXf = rx;
        if (maxXf < rx) maxXf = rx;
        if (minYf > ry) minYf = ry;
        if (maxYf < ry) maxYf = ry;
    }

    // minX, minY, maxX, maxY now represent an AABB of pixels we should loop over
    int minX = swrFloor(minXf);
    int minY = swrFloor(minYf);
    int maxX = swrCeiling(maxXf);
    int maxY = swrCeiling(maxYf);
    
    // basic out-of-bound checks
    if (maxX < swr->portX) return;
    if (maxY < swr->portY) return;
    if (minX >= swr->maxX) return;
    if (minY >= swr->maxY) return;
    
    // however, we'll need to clip it against out of bounds first
    int minXc = minX, minYc = minY, maxXc = maxX, maxYc = maxY;
    int minx = swr->portX, miny = swr->portY, maxx = swr->portX + swr->portW, maxy = swr->portY + swr->portH;
    
    if (minXc < minx) minXc = minx;
    if (minYc < miny) minYc = miny;
    if (maxXc >= maxx) maxXc = maxx;
    if (maxYc >= maxy) maxYc = maxy;
    
    // some final clip checks
    if (minXc >= maxXc || minYc >= maxYc) return;

    bool cachedRows = false;
#if PIXEL_SIZE == 16 && !defined SW_DITHERED_BLENDING
    if (floweyGrowth && capture == NULL && !flipX && !flipY && dw >= 64 && dw <= SWR_GROWTH_MAX_WIDTH &&
        dh == SWR_GROWTH_HEIGHT && sw == SWR_VINE_W && sh == SWR_VINE_H &&
        sx >= 0 && sy >= 0 && sx <= texture->width - sw && sy <= texture->height - sh &&
        pivotY == 5.5f && swr->blendMode == bm_normal && alpha > 253 && swrFloweyVineBlockTarget(swr)) {
        const SWVineGrowthRows* rows = swrVineGrowthRows(texture, rotation, (minYc & ~1) - dy, maxYc - dy);
        if (rows != NULL) {
            swrDrawFloweyVineBlocks(swr, rows, rotation, texture->buffer + sy * texture->width + sx,
                                   texture->width, dx, dy, dw, pxa, pya, minXc, minYc, maxXc, maxYc, tintColor);
            return;
        }
    }
    const SWVineGrowthRows* growthRows = floweyGrowth ? swrVineGrowthRows(texture, rotation, minYc - dy, maxYc - dy) : NULL;
    cachedRows = growthRows != NULL;
    int growthLeft = cachedRows ? swrFloor(pxa) - 1 : 0;
#else
    (void) floweyGrowth;
#endif

    if (capture != NULL) {
        int width = maxXc - minXc, height = maxYc - minYc;
        size_t count = (size_t) width * height;
        if (count > 160 * 1024 || width > 65535) return;
        uintpixel_t* pixels = (uintpixel_t*) calloc(count + 2 * height, sizeof(*pixels));
        if (pixels == NULL) return;
        capture->pixels = pixels;
        capture->bounds = (uint16_t*) (pixels + count);
        capture->x = minXc;
        capture->y = minYc;
        capture->width = width;
        capture->height = height;
    }
    
#if PIXEL_SIZE == 16 && !defined SW_DITHERED_BLENDING
    if (cachedRows && dw >= 64 && dw <= SWR_GROWTH_MAX_WIDTH && dh == SWR_GROWTH_HEIGHT &&
        sw == SWR_VINE_W && sh == SWR_VINE_H && sx >= 0 && sy >= 0 && sx <= texture->width - sw && sy <= texture->height - sh &&
        !flipX && !flipY && swr->blendMode == bm_normal && (tintColor & 0x7fff) == 0x7fff && alpha > 253) {
        swrDrawGrowingVineRows(swr, growthRows, rotation, texture->buffer + sy * texture->width + sx,
                              texture->width, texture->vineGrowthRows, dx, dy, dw, pxa, pya, minXc, minYc, maxXc, maxYc, capture);
        return;
    }
#endif

    int sox = flipX ? sw - 1 : 0;
    int soy = flipY ? sh - 1 : 0;
    int six = flipX ? -1 : 1;
    int siy = flipY ? -1 : 1;
    
    float sw_dw = (float) sw / dw;
    float sh_dh = (float) sh / dh;
    const uintpixel_t* srcPixels = texture->buffer;
    int srcPitch = texture->width;
    ptrdiff_t srcOffset = (ptrdiff_t) sy * srcPitch + sx;
    
    int blendmode = swr->blendMode;
#if PIXEL_SIZE == 16 && !defined SW_DITHERED_BLENDING && !defined SW_INACCURATE_TINTING
    bool copyHalfTint = blendmode == bm_normal && alpha > 253 && (tintColor & 0x7fff) == 0x4210;
#endif
#if PIXEL_SIZE == 16 && !defined SW_DITHERED_BLENDING
    // An opaque normal draw writes the texel's tinted colour as it is
    // (alphaBlend's copy), worked out again only when the texel changes.
    bool plainCopy = blendmode == bm_normal && alpha > 253;
    uintpixel_t lastTexel = 0, lastTinted = 0; // no opaque texel is 0
#endif

    // Half of the box round a turned sprite is outside the sprite, and the
    // test below costs a pixel there most of what one inside costs. So each
    // row is narrowed first to where the rectangle's edges cross it, with
    // pixels to spare on either side: the test still decides every pixel
    // that is looked at, and the ones left out were certain to fail it.
    // Each edge's x for a row is its x at its first corner plus the row's
    // distance from that corner times its slope; a level edge crosses no row.
    #define SWR_TURNED_SPARE 2.0f
    float edgeSlope[4], edgeLow[4], edgeHigh[4], edgeReach[4];
    bool edgeLevel[4];
    for (int e = 0; !cachedRows && e < 4; e++) // not i: a compiler without C99 for-scoping still has the corners' i
    {
        int next = (e + 1) & 3;
        float y0 = quadY[e], y1 = quadY[next];
        float ex = quadX[next] - quadX[e], ey = y1 - y0;
        edgeLevel[e] = ey > -0.001f && ey < 0.001f;
        float slope = edgeLevel[e] ? 0.0f : ex / ey;
        edgeSlope[e] = slope;
        edgeReach[e] = slope < 0.0f ? -slope : slope;
        edgeLow[e] = (y0 < y1 ? y0 : y1) - 1.0f;
        edgeHigh[e] = (y0 < y1 ? y1 : y0) + 1.0f;
    }
    
    // The numbers the loop needs as floats are worked out once: a conversion
    // from an integer for every pixel holds the processor up on the Pocket.
    // These are the same values the conversions gave.
    float soxf = (float) sox, soyf = (float) soy, sixf = (float) six, siyf = (float) siy;
    float dwf = (float) dw, dhf = (float) dh;
    float localPivotX = pxa - dx, localPivotY = pya - dy;
    
    // A pixel's distance across from the pivot depends on its column alone,
    // so it is worked out once for each column the draw can reach, by the
    // sum the loop would otherwise do for every pixel of every row.
    #define SWR_TURNED_COLUMNS 640
    // For following the texel in whole numbers along a row (see the loop):
    // how near a line between texels a pixel is left to the float sum, in
    // 65536ths of a texel; the longest row and the furthest texel coordinate
    // it is trusted over, which keep the drift well inside that and the
    // numbers inside 32 bits.
    #define SWR_TURNED_NEAR 2048
    #define SWR_TURNED_STEP_SPAN 2048
    #define SWR_TURNED_STEP_REACH 16000.0f
    // The small pipe sprites take at most 96 steps at a scale ratio under 6.
    // Step rounding contributes under 52 fixed units here. Keep a wider
    // 256-unit margin for the float coordinate math and the texel boundaries.
    int recheckBand = SWR_TURNED_NEAR;
    if (sw == SWR_PIPE_RASTER_W && sh == SWR_PIPE_RASTER_H &&
        maxXc - minXc <= 96 && dw >= 8 && dw <= 64 && dh >= 8 && dh <= 64 &&
        pivotX >= 0.0f && pivotX <= dw && pivotY >= 0.0f && pivotY <= dh &&
        dx >= -4096 && dx <= 4096 && dy >= -4096 && dy <= 4096)
        recheckBand = 256;
    // The growing vine's cached rows are at most 29 pixels wide. With
    // source-to-screen ratios below eight and screen offsets below 512,
    // float roundoff and 16.16 step rounding stay well inside 512 units.
    // Recompute exact coordinates near texture edges and texel boundaries.
    if (cachedRows && dw >= 64 && sw <= 511 && sh <= 33)
        recheckBand = 512;
    uint32_t steppedSpan = (uint32_t) (0x10000 - 2 * recheckBand);
    // A step across the screen moves the texel by this much each way.
    float texStepXf = cosA * sw_dw * 65536.0f, texStepYf = -sinA * sh_dh * 65536.0f;
    bool steppable = sw < 8192 && sh < 8192 &&
                     texStepXf > -1.0e9f && texStepXf < 1.0e9f && texStepYf > -1.0e9f && texStepYf < 1.0e9f;
    int32_t texStepX = steppable ? (int32_t) swrFloor(texStepXf + 0.5f) : 0;
    int32_t texStepY = steppable ? (int32_t) swrFloor(texStepYf + 0.5f) : 0;
    float acrossKept[SWR_TURNED_COLUMNS];
    bool acrossHeld = maxXc - minXc <= SWR_TURNED_COLUMNS; // the table starts at column minXc
    if (acrossHeld) {
        float colf = (float) minXc; // whole numbers this small are exact in a float, and stay so a step at a time
        for (int col = minXc; col < maxXc; col++, colf += 1.0f) acrossKept[col - minXc] = colf + 0.5f - pxa;
    }

    for (int cy = minYc; cy < maxYc; cy++)
    {
        float cyf = (float) cy;
        
        float rowY = cyf + 0.5f;
        int rowFrom = minXc, rowTo = maxXc;
#if PIXEL_SIZE == 16 && !defined SW_DITHERED_BLENDING
        if (cachedRows) {
            // Pad for the pivot's fractional column. The original inverse
            // sampler below still checks the exact texture edges and tip.
            int left = growthLeft + growthRows->left[cy - dy + SWR_GROWTH_ROW_RADIUS];
            rowFrom = swrMax(minXc, left);
            rowTo = swrMin(maxXc, left + growthRows->span);
        } else
#endif
        {
            // Where the rectangle can be on this row.
            float rowLeft = FLT_MAX, rowRight = -FLT_MAX;
            for (int i = 0; i < 4; i++)
            {
                if (rowY < edgeLow[i] || rowY > edgeHigh[i]) continue;
                if (edgeLevel[i]) {
                    float x0 = quadX[i], x1 = quadX[(i + 1) & 3];
                    if (rowLeft > x0) rowLeft = x0;
                    if (rowLeft > x1) rowLeft = x1;
                    if (rowRight < x0) rowRight = x0;
                    if (rowRight < x1) rowRight = x1;
                    continue;
                }
                // The crossing, and where it would be a row up and a row down:
                // near a corner the edge may end short of this row's middle.
                float at = quadX[i] + (rowY - quadY[i]) * edgeSlope[i];
                float reach = edgeReach[i];
                if (rowLeft > at - reach) rowLeft = at - reach;
                if (rowRight < at + reach) rowRight = at + reach;
            }
            if (rowLeft > rowRight) continue;
            if (rowLeft - SWR_TURNED_SPARE > (float) minXc) rowFrom = swrFloor(rowLeft - SWR_TURNED_SPARE);
            if (rowRight + SWR_TURNED_SPARE < (float) maxXc) rowTo = swrCeiling(rowRight + SWR_TURNED_SPARE) + 1;
            if (rowTo > maxXc) rowTo = maxXc;
        }
        if (rowFrom >= rowTo) continue;
        uintpixel_t* dst;
        if (capture != NULL) {
            int row = cy - minYc;
            capture->bounds[2 * row] = (uint16_t) (rowFrom - minXc);
            capture->bounds[2 * row + 1] = (uint16_t) (rowTo - minXc);
            dst = capture->pixels + row * capture->width + rowFrom - minXc;
        } else {
            dst = swr->fb + cy * swr->fbPitch + rowFrom;
            swrDirtyRow(swr, cy, rowFrom, rowTo);
        }
        float oy = rowY - pya;
        
        // Along a row the texel a pixel takes moves by the same amount at
        // every step, so it is followed in whole numbers (sixteen bits below
        // the point) from where the sum below puts the row's first pixel.
        // That drifts from the sum by a few thousandths of a texel over a
        // row, which only matters to a pixel that lands that close to the
        // line between two texels or to the sprite's edge. Any pixel within
        // the recheck band is worked out by the sum as before; for the
        // rest the two agree on the texel, so the picture is the same.
        bool stepped = steppable && rowTo - rowFrom <= SWR_TURNED_STEP_SPAN;
        int32_t texX = 0, texY = 0; // the unmirrored texel coordinate, 16.16
        if (stepped) {
            float ox = acrossHeld ? acrossKept[rowFrom - minXc] : (float) rowFrom + 0.5f - pxa;
            float lx =  cosA * ox + sinA * oy;
            float ly = -sinA * ox + cosA * oy;
            lx += localPivotX;
            ly += localPivotY;
            lx = lx * sw_dw;
            ly = ly * sh_dh;
            if (lx > -SWR_TURNED_STEP_REACH && lx < SWR_TURNED_STEP_REACH && ly > -SWR_TURNED_STEP_REACH && ly < SWR_TURNED_STEP_REACH) {
                texX = (int32_t) swrFloor(lx * 65536.0f + 0.5f);
                texY = (int32_t) swrFloor(ly * 65536.0f + 0.5f);
            } else {
                stepped = false;
            }
        }
        
        for (int cx = rowFrom; cx < rowTo; cx++, dst++, texX += texStepX, texY += texStepY)
        {
            int tx, ty;
            // Far enough from every line between texels (the sprite's edges are two of them)?
            if (stepped && (uint32_t) ((texX & 0xFFFF) - recheckBand) < steppedSpan &&
                           (uint32_t) ((texY & 0xFFFF) - recheckBand) < steppedSpan)
            {
                int wholeX = texX >> 16, wholeY = texY >> 16;
                if ((uint32_t) wholeX >= (uint32_t) sw || (uint32_t) wholeY >= (uint32_t) sh) continue;
                // Mirrored, the sum below takes the whole part of (size - 1 - coordinate):
                // the texel before the mirror image, and never less than the first.
                tx = wholeX;
                ty = wholeY;
                if (flipX) { tx = sw - 2 - wholeX; if (tx < 0) tx = 0; }
                if (flipY) { ty = sh - 2 - wholeY; if (ty < 0) ty = 0; }
            }
            else
            {
                // we need to determine the texture-space coordinate of cx/cy
                float ox = acrossHeld ? acrossKept[cx - minXc] : (float) cx + 0.5f - pxa;
                
                // "undo" the rotation
                float lx =  cosA * ox + sinA * oy;
                float ly = -sinA * ox + cosA * oy;
                
                // turn it into a texture-local coordinate
                lx += localPivotX;
                ly += localPivotY;
                
                if (lx < 0 || ly < 0 || lx >= dwf || ly >= dhf) continue;
                
                lx = lx * sw_dw;
                ly = ly * sh_dh;
                
                // Not mirrored, that is zero plus the coordinate times one: the coordinate itself.
                tx = flipX ? (int)(soxf + lx * sixf) : (int) lx;
                ty = flipY ? (int)(soyf + ly * siyf) : (int) ly;
                
                if (tx < 0) tx = 0;
                if (ty < 0) ty = 0;
                if (tx >= sw) tx = sw - 1;
                if (ty >= sh) ty = sh - 1;
            }
            
            uintpixel_t src = srcPixels[srcOffset + (ptrdiff_t) ty * srcPitch + tx];
#ifdef SW_NO_SEMI_TRANSPARENT_TEXTURE_SUPPORT
            // Transparent: on to the next pixel straight away. Most pixels
            // here are, and this keeps the jump back as short as it can be.
            if (!swrIsOpaque(src)) continue;
#endif

            if (swrIsOpaque(src)) {
#if PIXEL_SIZE == 16 && !defined SW_DITHERED_BLENDING && !defined SW_INACCURATE_TINTING
                if (copyHalfTint) {
                    *dst = swrTintHalf(src);
                    continue;
                }
#endif
#if PIXEL_SIZE == 16 && !defined SW_DITHERED_BLENDING
                if (plainCopy) {
                    if (src != lastTexel) {
                        lastTexel = src;
                        lastTinted = tint(tintColor, src);
                    }
                    *dst = lastTinted;
                    continue;
                }
#endif
                alphaBlend(dst, tint(tintColor, src), blendmode, alpha);
            }
#ifndef SW_NO_SEMI_TRANSPARENT_TEXTURE_SUPPORT
            else if (!swrIsFullyTransparent(src))
                swrCalculateAlphaBlending(dst, src, tintColor, alpha, blendmode);
#endif
        }
    }
    #undef SWR_TURNED_SPARE
    #undef SWR_TURNED_COLUMNS
    #undef SWR_TURNED_NEAR
    #undef SWR_TURNED_STEP_SPAN
    #undef SWR_TURNED_STEP_REACH
}

static void swrDrawTriangleInternal(SWRenderer* swr, int xup, int yup, int xleft, int yleft, int xright, int yright, uintpixel_t color1, uintpixel_t color2, uintpixel_t color3, int alpha)
{
    int blendmode = swr->blendMode;
    
    // Figure out the maximum Y extent of the triangle.
    // (Note that we know yup is the minimum.)
    int xmid, ymid, xmid2 = xup, xmax, ymax;
    if (yleft < yright) {
        xmax = xright, ymax = yright;
        xmid = xleft, ymid = yleft;
        if (yright != yup)
            xmid2 = xup + (xright - xup) * (ymid - yup) / (yright - yup);
    } else {
        xmax = xleft, ymax = yleft;
        xmid = xright, ymid = yright;
        if (yleft != yup)
            xmid2 = xup + (xleft - xup) * (ymid - yup) / (yleft - yup);
    }
    
    if (color1 == color2 && color2 == color3)
    {
        // fast path: the triangle is all the same color
        for (int y = yup; y < ymax; y++)
        {
            if (y >= swr->height) break;
            
            int x1 = xup, x2 = xup;
            if (y <= ymid)
            {
                // Lines: between up and mid, and between up and max
                if (ymid != yup)
                    x1 = xup + (xmid - xup) * (y - yup) / (ymid - yup);
                
                if (ymid != yup)
                    x2 = xup + (xmid2 - xup) * (y - yup) / (ymid - yup);
            }
            else
            {
                // Lines: between mid and max, and between up and max
                if (ymax != yup)
                    x1 = xup + (xmax - xup) * (y - yup) / (ymax - yup);
                
                if (ymax != ymid)
                    x2 = xmid + (xmax - xmid) * (y - ymid) / (ymax - ymid);
            }
            
            if (x1 >= x2) {
                int tmp = x1;
                x1 = x2;
                x2 = tmp;
            }
            
            if (x1 < swr->portX) x1 = swr->portX;
            if (x1 >= swr->maxX) continue;
            if (x2 < swr->portX) continue;
            if (x2 >= swr->maxX) x2 = swr->maxX - 1;
            if (x1 > x2) continue;
            
            if (y >= 0) {
                uintpixel_t* line = &swr->fb[y * swr->width];
                swrDirtyRow(swr, y, x1, x2 + 1);
                for (int x = x1; x < x2; x++) {
                    alphaBlend(&line[x], color1, blendmode, alpha);
                }
            }
        }
        
        return;
    }
    
    // slow path: the triangle is all three different colors
    
    int area = (xleft - xup) * (yright - yup) - (yleft - yup) * (xright - xup);
    if (area == 0) {
        //logDebug("SWR: Area is 0, returning early. Coords: (%d,%d) (%d,%d) (%d,%d)\n", xup, yup, xleft, yleft, xright, yright);
        return;
    }
    
    // tried making this 32-bit and it didn't work.  maybe another day.
    int64_t areaReciprocal = ((int64_t) 65535 << 16) / area;
    for (int y = yup; y < ymax; y++)
    {
        if (y >= swr->height) break;
        
        int x1 = xup, x2 = xup;
        if (y <= ymid)
        {
            // Lines: between up and mid, and between up and max
            if (ymid != yup)
                x1 = xup + (xmid - xup) * (y - yup) / (ymid - yup);
            
            if (ymid != yup)
                x2 = xup + (xmid2 - xup) * (y - yup) / (ymid - yup);
        }
        else
        {
            // Lines: between mid and max, and between up and max
            if (ymax != yup)
                x1 = xup + (xmax - xup) * (y - yup) / (ymax - yup);
            
            if (ymax != ymid)
                x2 = xmid + (xmax - xmid) * (y - ymid) / (ymax - ymid);
        }
        
        if (x1 >= x2) {
            int tmp = x1;
            x1 = x2;
            x2 = tmp;
        }
        
        if (x1 < swr->portX) x1 = swr->portX;
        if (x1 >= swr->maxX) continue;
        if (x2 < swr->portX) continue;
        if (x2 >= swr->maxX) x2 = swr->maxX - 1;
        if (x1 > x2) continue;
        
        if (y < 0) continue;
        
        uintpixel_t* line = &swr->fb[y * swr->width];
        swrDirtyRow(swr, y, x1, x2 + 1);
        
        int e_up   = (xleft - x1) * (yright - y) - (yleft - y) * (xright - x1);
        int e_left = (xright - x1) * (yup - y) - (yright - y) * (xup - x1);
        int d_up   = (yleft - yright);
        int d_left = (yright - yup);
        
        for (int x = x1; x < x2; x++)
        {
            int w1 = (int)((e_up * areaReciprocal) >> 16);
            int w2 = (int)((e_left * areaReciprocal) >> 16);
            
            if (w1 < 0) w1 = 0;
            if (w1 > 65535) w1 = 65535;
            if (w2 < 0) w2 = 0;
            if (w2 > 65535 - w1) w2 = 65535 - w1;
            
            uintpixel_t blended = swrThreeWayBlend(color1, color2, color3, w1, w2, 65535 - w1 - w2);
            alphaBlend(&line[x], blended, blendmode, alpha);
            
            e_up += d_up;
            e_left += d_left;
        }
    }
}

static void swrDrawTriangleTransformed(Renderer* renderer, float x1, float y1, float x2, float y2, float x3, float y3, uintpixel_t color1, uintpixel_t color2, uintpixel_t color3, int alpha)
{
    float xup, yup, xleft, yleft, xright, yright;
    uint32_t colorup, colorleft, colorright;
    
    SWRenderer* swr = (SWRenderer*) renderer;
    
    //which vertex is higher?
    xup = x1, yup = y1; colorup = color1;
    xleft = x2, yleft = y2; colorleft = color2;
    xright = x3, yright = y3; colorright = color3;
    if (yup > y2) {
        xup = x2, yup = y2, colorup = color2;
        xleft = x1, yleft = y1, colorleft = color1;
        //xright = x3, yright = y3;
    }
    if (yup > y3) {
        xup = x3, yup = y3, colorup = color3;
        xleft = x1, yleft = y1, colorleft = color1;
        xright = x2, yright = y2, colorright = color2;
    }
    
    if (xleft > xright) {
        float tmp = xleft;
        xleft = xright;
        xright = tmp;
        tmp = yleft;
        yleft = yright;
        yright = tmp;
        uint32_t tmp2 = colorleft;
        colorleft = colorright;
        colorright = tmp2;
    }
    
    swrDrawTriangleInternal(
        swr,
        swrFloor(xup), swrFloor(yup),
        swrFloor(xleft), swrCeiling(yleft),
        swrFloor(xright), swrCeiling(yright),
        colorup,
        colorleft,
        colorright,
        alpha
    );
}

// ==== Exposed interface ====

bool swrSwitchToSurface(Renderer* renderer, int32_t targetSurfaceId, bool restoreOldView)
{
    SWRenderer* swr = (SWRenderer*) renderer;
    
    if (swr->drawingToSurface) {
        swrCommitShadowWritesToSurfaceIfNeeded(swr, swr->surfaces[swr->currentSurfaceIndex]);
    }
    
    if (targetSurfaceId == RENDER_TARGET_HOST_FRAMEBUFFER)
    {
        if (!swr->drawingToSurface)
            return true;
        
        // restore the original framebuffer
        //logDebug("swr: back to original framebuffer (%d)\n", targetSurfaceId);
        swr->drawingToSurface = false;
        swr->fb = swr->mainFb;
        swr->width = swr->mainWidth;
        swr->height = swr->mainHeight;
        swr->fbPitch = swr->mainPitch;
        swr->currentSurfaceIndex = -1;
        swr->writeMask = WRITE_MASK_ALL;
        
        if (restoreOldView) {
            // restore the old transform, if needed
            swr->viewX = swr->lastViewX;
            swr->viewY = swr->lastViewY;
            swr->viewW = swr->lastViewW;
            swr->viewH = swr->lastViewH;
            swr->portX = swr->lastPortX;
            swr->portY = swr->lastPortY;
            swr->portW = swr->lastPortW;
            swr->portH = swr->lastPortH;
            swr->gameW = swr->lastGameW;
            swr->gameH = swr->lastGameH;
            swr->maxX = swr->lastMaxX;
            swr->maxY = swr->lastMaxY;
            swr->scaleX = swr->lastScaleX;
            swr->scaleY = swr->lastScaleY;
        }
        return true;
    }
    
    if (targetSurfaceId < 0 || (size_t) targetSurfaceId >= swr->surfaceCount || swr->surfaces[targetSurfaceId] == NULL) {
        logError("swr: Invalid surface id %d\n", targetSurfaceId);
        return false;
    }
    
    swrTiledOwedSettle(swr);
    if (!swr->drawingToSurface)
    {
        // back up the original framebuffer
        swr->drawingToSurface = true;
        swr->mainFb = swr->fb;
        swr->mainWidth = swr->width;
        swr->mainHeight = swr->height;
        swr->mainPitch = swr->fbPitch;
        
        // and the old transform
        swr->lastViewX = swr->viewX;
        swr->lastViewY = swr->viewY;
        swr->lastViewW = swr->viewW;
        swr->lastViewH = swr->viewH;
        swr->lastPortX = swr->portX;
        swr->lastPortY = swr->portY;
        swr->lastPortW = swr->portW;
        swr->lastPortH = swr->portH;
        swr->lastGameW = swr->gameW;
        swr->lastGameH = swr->gameH;
        swr->lastMaxX = swr->maxX;
        swr->lastMaxY = swr->maxY;
        swr->lastScaleX = swr->scaleX;
        swr->lastScaleY = swr->scaleY;
    }
    
    SWTexture* surface = swr->surfaces[targetSurfaceId]->texture;
    swr->fb = surface->buffer;
    swr->width = surface->width;
    swr->height = surface->height;
    swr->fbPitch = surface->width;
    swr->drawingToSurface = true;
    swr->currentSurfaceIndex = targetSurfaceId;
    swr->writeMask = WRITE_MASK_ALL;
    
    swr->viewX = swr->portX = 0;
    swr->viewY = swr->portY = 0;
    swr->maxX = swr->viewW = swr->portW = surface->width;
    swr->maxY = swr->viewH = swr->portH = surface->height;
    swr->scaleX = swr->scaleY = 1.0f;
    
    logDebug("swr: switching to surface %d -> %p, fb %p, %dx%d\n", targetSurfaceId, surface, swr->fb, swr->width, swr->height);
    
    return true;
}

void swrPlotPixel(Renderer* renderer, float x, float y, uintpixel_t color, float alpha)
{
    SWRenderer *swr = (SWRenderer*) renderer;
    int blendmode = swr->blendMode;
    swrPlotPixel_(renderer, (float) x, (float) y, color, blendmode, alpha);
}

void swrDrawLine(Renderer* renderer, float x1, float y1, float x2, float y2, float width, uintpixel_t color, uintpixel_t color2, float alpha, int alignment)
{
    SWRenderer* swr = (SWRenderer*) renderer;
    swrTransformPosIfNeeded(swr, &x1, &y1);
    swrTransformPosIfNeeded(swr, &x2, &y2);
    swrTransformSizeIfNeeded(swr, &width, NULL);
    int iwidth = swrRound(width);
    swrDrawLineInt(renderer, swrFloor(x1), swrFloor(y1), swrFloor(x2), swrFloor(y2), iwidth, color, color2, swrIntAlpha(alpha), alignment);
}

void swrDrawRectangle(Renderer* renderer, float x1, float y1, float x2, float y2, uintpixel_t color, float alpha)
{
    int x1i = swrRound(x1), x2i = swrRound(x2), y1i = swrRound(y1), y2i = swrRound(y2);
    swrDrawLine(renderer, x1i, y1i, x2i, y1i, 1.0f, color, color, alpha, SWR_LINE_ALIGN_P1);
    swrDrawLine(renderer, x1i, y2i, x2i, y2i, 1.0f, color, color, alpha, SWR_LINE_ALIGN_M1);
    swrDrawLine(renderer, x1i, y1i, x1i, y2i, 1.0f, color, color, alpha, SWR_LINE_ALIGN_P1);
    swrDrawLine(renderer, x2i, y1i, x2i, y2i, 1.0f, color, color, alpha, SWR_LINE_ALIGN_M1);
}

void swrDrawRectangleColor(Renderer* renderer, float x1, float y1, float x2, float y2, uintpixel_t color1, uintpixel_t color2, uintpixel_t color3, uintpixel_t color4, float alpha)
{
    int x1i = swrRound(x1), x2i = swrRound(x2), y1i = swrRound(y1), y2i = swrRound(y2);
    swrDrawLine(renderer, x1i, y1i, x2i, y1i, 1.0f, color1, color2, alpha, SWR_LINE_ALIGN_P1);
    swrDrawLine(renderer, x1i, y2i, x2i, y2i, 1.0f, color3, color4, alpha, SWR_LINE_ALIGN_M1);
    swrDrawLine(renderer, x1i, y1i, x1i, y2i, 1.0f, color1, color3, alpha, SWR_LINE_ALIGN_P1);
    swrDrawLine(renderer, x2i, y1i, x2i, y2i, 1.0f, color2, color4, alpha, SWR_LINE_ALIGN_M1);
}

// Whether swrFillRectangle with these arguments would paint every pixel of
// the main buffer opaquely: nothing drawn there before it can then show.
bool swrFillCoversMain(SWRenderer* swr, float x1, float y1, float x2, float y2, float alpha)
{
    if (swr->blendMode != bm_normal || swrIntAlpha(alpha) <= 253) return false;
    return swrFillCoversWhole(swr, x1, y1, x2, y2);
}

// Whether swrFillRectangle with these corners would reach every pixel of the main buffer.
bool swrFillCoversWhole(SWRenderer* swr, float x1, float y1, float x2, float y2)
{
    if (swr->fb != swr->mainFb) return false;
    if (swr->portX != 0 || swr->portY != 0 || swr->maxX < swr->mainWidth || swr->maxY < swr->mainHeight) return false;
    swrTransformPosIfNeeded(swr, &x1, &y1);
    swrTransformPosIfNeeded(swr, &x2, &y2);
    int x1i = swrFloor(x1), x2i = swrCeiling(x2), y1i = swrFloor(y1), y2i = swrCeiling(y2);
    int xd = x2i - x1i;
    int yd = y2i - y1i;
    if (xd < 0) { x1i = x2i; xd = -xd; }
    if (yd < 0) { y1i = y2i; yd = -yd; }
    if (xd <= 0 || yd <= 0) return false;
    return x1i <= 0 && y1i <= 0 && x1i + xd >= swr->mainWidth && y1i + yd + 1 >= swr->mainHeight;
}

#ifdef SW_HAS_PREMUL_BLEND
// A one-colour fill of the main buffer, read through its dirty-tile map (see
// SWDirtyBuffer): a tile nothing has marked since the buffer was last cleared
// still holds the clear's colour, so the fill turns every pixel of it into one
// colour, worked out once (the fill's own when opaque). That colour is written
// without reading the tile, and nothing is done there at all when it is the
// colour already there: a fade to black over a mostly black battle screen, or
// the battle box, an opaque black rectangle over the black clear. Such tiles
// stay unmarked, so the next clear leaves them alone too. Only the marked
// tiles go through swrDrawHLineInt, as every row did; both give each pixel the
// same value. The rows are clipped as swrDrawHLineInt clips them.
// Returns false, having drawn nothing, when the map cannot be relied on.
static bool swrFillKnownTiles(SWRenderer* swr, int x1i, int y1i, int xd, int yd, uintpixel_t color, int alpha)
{
    SWDirtyBuffer* d = swr->dirty;
    if (d == NULL || swr->dirtyMark != d || !d->known || swr->clearHeld || swr->baseMode != 0 ||
        swr->fb != swr->mainFb || d->fb != swr->mainFb || swr->fbPitch != d->width ||
        d->width != swr->mainWidth || d->height != swr->mainHeight ||
        swr->maxX > d->width || swr->maxY > d->height || swr->portX < 0 || swr->portY < 0 ||
        swr->blendMode != bm_normal || alpha < 4) // fainter than that, alphaBlend leaves the pixel be
        return false;
    // Nothing to gain when every tile the fill reaches is marked: the plain rows then.
    {
        int top = swrMax(y1i, swr->portY), bottom = swrMin(y1i + yd, swr->maxY - 1);
        int left = swrMax(x1i, swr->portX), right = swrMin(x1i + xd, swr->maxX);
        if (top > bottom || left >= right) return false;
        uint32_t span = swrDirtyMask(left, right);
        bool anyKnown = false;
        for (int r = top >> SWR_DIRTY_TILE_H_SHIFT; r <= bottom >> SWR_DIRTY_TILE_H_SHIFT && !anyKnown; r++)
            anyKnown = ((d->rows[r] | d->baseRows[r]) & span) != span;
        if (!anyKnown) return false;
    }
    // Which tiles are known is decided from the map as the fill finds it. The fill's own first row in a tile
    // marks the tile, but the rows below it there still hold the clear's colour, since the fill writes each
    // pixel once. (Read row by row, every row but a tile's first went the read-blend-write way: Asgore's purple
    // bands, ten translucent full-width fills over the clear, about 75 ms a frame simulated at 640x480.)
    uint32_t before[SWR_DIRTY_MAX_ROWS];
    for (int r = 0; r < SWR_DIRTY_MAX_ROWS; r++) before[r] = d->rows[r] | d->baseRows[r];
    uint32_t srcRedBlue = swrSpreadRedBlue(color) * (uint32_t) alpha;
    uint32_t srcGreen = swrGreen(color) * (uint32_t) alpha;
    uint32_t dstalpha = (uint32_t) (256 - alpha);
    uintpixel_t known = d->color;
    // Opaque, alphaBlend stores the colour itself.
    uintpixel_t onKnown = alpha > 253 ? color : swrBlendPremultiplied(known, srcRedBlue, srcGreen, dstalpha);
    bool changes = onKnown != known;
    static int check = -1;
    if (check < 0) check = getenv("BS_CHECK_CLEAR") != NULL;
    for (int y = y1i; y <= y1i + yd; y++) {
        if (y < swr->portY || y >= swr->maxY) continue;
        int dx = x1i, dw = xd;
        if (dx < swr->portX) { dw += dx - swr->portX; dx = swr->portX; }
        if (dx + dw >= swr->maxX) dw = swr->maxX - dx;
        if (dw <= 0) continue;
        int end = dx + dw;
        uintpixel_t* line = &swr->fb[y * swr->fbPitch];
        uint32_t marked = before[y >> SWR_DIRTY_TILE_H_SHIFT];
        uint32_t span = swrDirtyMask(dx, end);
        if ((marked & span) == 0 && !changes && !check) continue;
        if ((marked & span) == span) {
            swrDrawHLineInt((Renderer*) swr, dx, y, dw, color, color, alpha);
            continue;
        }
        // Runs of whole tiles that are all marked or all known.
        for (int x = dx; x < end; ) {
            int tile = x >> SWR_DIRTY_TILE_W_SHIFT;
            bool isMarked = (marked >> tile) & 1u;
            int runEnd = (tile + 1) << SWR_DIRTY_TILE_W_SHIFT;
            while (runEnd < end && (bool) ((marked >> (runEnd >> SWR_DIRTY_TILE_W_SHIFT)) & 1u) == isMarked)
                runEnd += 1 << SWR_DIRTY_TILE_W_SHIFT;
            if (runEnd > end) runEnd = end;
            if (isMarked) {
                // The row's own blend, as before (its clip and marks change nothing here).
                swrDrawHLineInt((Renderer*) swr, x, y, runEnd - x, color, color, alpha);
            } else {
                if (check) {
                    for (int i = x; i < runEnd; i++) {
                        if (line[i] != known) {
                            logError("swr: unmarked write at %d,%d under a fill: %04x, cleared to %04x\n", i, y,
                                     (unsigned) line[i], (unsigned) known);
                            abort();
                        }
                    }
                }
                if (changes) swrFillPixels(line + x, (size_t) (runEnd - x), onKnown);
            }
            x = runEnd;
        }
        // Tiles that still hold the clear's colour stay unmarked.
        if (changes) swrDirtyRow(swr, y, dx, end);
    }
    return true;
}
#endif

static bool swrTiledOwedFill(SWRenderer* swr, int x0, int y0, int x1, int y1);

#ifdef SW_HAS_PREMUL_BLEND
// Forgets what the main buffer's marks are about, if every tile has one, and has them be about `color` from here on
// (see SWDirtyBuffer): a tile that is filled with it can then do without.
static void swrDirtyAbout(SWRenderer* swr, uintpixel_t color)
{
    SWDirtyBuffer* d = swr->dirty;
    if (d == NULL || d->fb != swr->mainFb || d->width != swr->mainWidth || d->height != swr->mainHeight ||
        (swr->dirtyMark != NULL && swr->dirtyMark != d) || swr->baseMode != 0) return;
    if (!d->known || d->color != color) {
        uint32_t all = swrDirtyMask(0, d->width);
        for (int r = (d->height - 1) >> SWR_DIRTY_TILE_H_SHIFT; r >= 0; r--)
            if (((d->rows[r] | d->baseRows[r]) & all) != all) return;
        for (int r = 0; r < SWR_DIRTY_MAX_ROWS; r++) { d->rows[r] |= d->baseRows[r]; d->baseRows[r] = 0; }
        d->baseValid = false;
        d->tilePicture.count = 0;
        d->known = true;
        d->color = color;
    }
    swr->dirtyMark = d;
}

// An opaque fill of columns x0 to x1 and rows y0 to y1 was made: where its colour is the one the main buffer's marks are
// about, the tiles it covered hold only that again.
static void swrDirtyFilled(SWRenderer* swr, int x0, int y0, int x1, int y1, uintpixel_t color)
{
    SWDirtyBuffer* d = swr->dirty;
    if (d == NULL || swr->dirtyMark != d || !d->known || d->color != color || swr->baseMode != 0 ||
        swr->fb != swr->mainFb || d->fb != swr->mainFb || swr->fbPitch != d->width || d->width != swr->mainWidth) return;
    x0 = swrMax(swrMax(x0, swr->portX), 0); x1 = swrMin(swrMin(x1, swr->maxX), d->width);
    y0 = swrMax(swrMax(y0, swr->portY), 0); y1 = swrMin(swrMin(y1, swr->maxY), d->height);
    // The last tiles across and down end where the buffer does.
    const int w = 1 << SWR_DIRTY_TILE_W_SHIFT, h = 1 << SWR_DIRTY_TILE_H_SHIFT;
    if (x1 == d->width) x1 += w - 1;
    if (y1 == d->height) y1 += h - 1;
    x0 = (x0 + w - 1) & -w; x1 &= -w;
    y0 = (y0 + h - 1) & -h; y1 &= -h;
    if (x0 >= x1) return;
    uint32_t covered = swrDirtyMask(x0, x1);
    for (int r = y0 >> SWR_DIRTY_TILE_H_SHIFT; r < y1 >> SWR_DIRTY_TILE_H_SHIFT; r++) {
        d->rows[r] &= ~covered;
        d->baseRows[r] &= ~covered;
    }
}
#endif

void swrFillRectangle(Renderer* renderer, float x1, float y1, float x2, float y2, uintpixel_t pxcolor, float alpha)
{
    SWRenderer* swr = (SWRenderer*) renderer;
    if (UNLIKELY(swr->layerBatchPending)) swrLayerBatchSettle(swr); // gathered layers are older than this draw, which may be held
    swrTransformPosIfNeeded(swr, &x1, &y1);
    swrTransformPosIfNeeded(swr, &x2, &y2);

    int alphaInt = swrIntAlpha(alpha);
    int x1i = swrFloor(x1), x2i = swrCeiling(x2), y1i = swrFloor(y1), y2i = swrCeiling(y2);
    int xd = x2i - x1i;
    int yd = y2i - y1i;
    if (xd < 0) { x1i = x2i; xd = -xd; }
    if (yd < 0) { y1i = y2i; yd = -yd; }
    bool clearTaken = swr->clearHeldForFill;
    swr->clearHeldForFill = false;
    if (xd <= 0 || yd <= 0) {
        swr->clearHeld = clearTaken; // nothing drawn: held as before
        return;
    }
    
    // A fill of the whole main buffer. While the buffer is known to hold one
    // colour, the fill turns it into one other colour that can be worked out
    // without touching it: the fill's own if opaque, the blend of the two if
    // translucent. Nothing is written when that is the colour already there
    // (a game darkening a black screen, or clearing one twice), and one plain
    // fill replaces a read-blend-write of every pixel otherwise.
    bool wholeBuffer = swr->fb == swr->mainFb && swr->blendMode == bm_normal && alphaInt >= 4 &&
                       swr->portX == 0 && swr->portY == 0 && swr->maxX >= swr->mainWidth && swr->maxY >= swr->mainHeight &&
                       x1i <= 0 && y1i <= 0 && x1i + xd >= swr->mainWidth && y1i + yd + 1 >= swr->mainHeight;
    bool opaque = alphaInt > 253;
    // The result is itself held back as a clear (swrClearSettle) when the
    // buffer is exactly what a clear covers: a room's tiles tend to follow.
    bool holdable = swr->fbPitch == swr->mainWidth;
    if (clearTaken && !holdable) {
        swr->clearHeld = true;
        swrClearSettle(swr);
        clearTaken = false;
    }
#ifdef SW_HAS_PREMUL_BLEND
    if (wholeBuffer && swr->uniformKept) {
        uintpixel_t result = opaque ? pxcolor
            : swrBlendPremultiplied(swr->uniformColor, swrSpreadRedBlue(pxcolor) * (uint32_t) alphaInt,
                                    swrGreen(pxcolor) * (uint32_t) alphaInt, (uint32_t) (256 - alphaInt));
        if (holdable && (clearTaken || result != swr->uniformColor)) {
            swr->clearHeld = true;
            swr->clearHeldColor = result;
        } else if (result != swr->uniformColor) {
            swrDirtyAll(swr);
            for (int y = 0; y < swr->mainHeight; y++)
                swrFillPixels(&swr->fb[y * swr->fbPitch], (size_t) swr->mainWidth, result);
        }
        swr->uniformColor = result;
        swr->uniformValid = true;
        return;
    }
#endif
    if (clearTaken) {
        swr->clearHeld = true;
        swrClearSettle(swr);
    }
    bool overOwed = opaque && swrTiledOwedFill(swr, x1i, y1i, x1i + xd, y1i + yd + 1);
    if (wholeBuffer && opaque && holdable) {
        swr->clearHeld = true;
        swr->clearHeldColor = pxcolor;
        swr->uniformValid = true;
        swr->uniformColor = pxcolor;
        return;
    }
    
    bool drawn = false;
#ifdef SW_HAS_PREMUL_BLEND
    // A panel over a background that is written every frame, its rows left out: the next time this buffer comes, what
    // nothing was drawn on since is still the panel.
    if (overOwed) swrDirtyAbout(swr, pxcolor);
    // (An opaque fill of the whole buffer goes the usual way below, which keeps it as the buffer's one colour.)
    drawn = (!opaque || !wholeBuffer) && swrFillKnownTiles(swr, x1i, y1i, xd, yd, pxcolor, alphaInt);
#else
    (void) overOwed;
#endif
    for (int y = 0; y <= yd && !drawn; y++) {
        swrDrawHLineInt(renderer, x1i, y1i + y, xd, pxcolor, pxcolor, alphaInt);
    }
#ifdef SW_HAS_PREMUL_BLEND
    if (opaque && swr->blendMode == bm_normal) swrDirtyFilled(swr, x1i, y1i, x1i + xd, y1i + yd + 1, pxcolor);
#endif
    if (wholeBuffer && opaque) {
        swr->uniformValid = true;
        swr->uniformColor = pxcolor;
    }
}

#if PIXEL_SIZE == 16 && defined SW_HAS_PREMUL_BLEND && !defined SW_DITHERED_BLENDING
#define SWR_WAVED_MAX_BANDS 32
#define SWR_WAVED_MAX_PIXELS 4096

bool swrDrawWavedPicture(SWRenderer* swr, const SWTexture* texture, int sx, int sy, int width, const SWWavedPicture* picture,
                         float fillY1, float fillY2)
{
    static uintpixel_t pixels[SWR_WAVED_MAX_PIXELS]; // the picture as it shows through the fill
    static uint32_t lineWords[SWR_DIRTY_MAX_W / 2];  // one of its rows, copied across
    uintpixel_t* line = (uintpixel_t*) (void*) lineWords;
    int bands = picture->bands, bandRows = picture->bandRows, height = bands * bandRows;
    int left = swr->portX, top = swr->portY, right = swr->maxX, bottom = swr->maxY;
    int alpha = swrIntAlpha(picture->fillAlpha);
    // Unscaled opaque copies on the main buffer only, in a view no smaller than one of them.
    if (swr->fb != swr->mainFb || swr->blendMode != bm_normal || swr->scaleX != 1.0f || swr->scaleY != 1.0f ||
        swrIntAlpha(picture->alpha) <= 253 || !swrIsPartialAlpha(alpha) ||
        bands < 1 || bands > SWR_WAVED_MAX_BANDS || bandRows < 2 || width < 2 || width * height > SWR_WAVED_MAX_PIXELS ||
        picture->across < 1 || picture->down < 1 ||
        left < 0 || top < 0 || right > swr->mainWidth || bottom > swr->mainHeight || right > SWR_DIRTY_MAX_W ||
        right - left < width || bottom - top < height ||
        sx < 0 || sy < 0 || sx + width > texture->width || sy + height > texture->height)
        return false;

    // The fill has to reach every pixel of the view (its rows and columns as in swrFillRectangle).
    float fillX1 = picture->fillX1, fillX2 = picture->fillX2;
    swrTransformPosIfNeeded(swr, &fillX1, &fillY1);
    swrTransformPosIfNeeded(swr, &fillX2, &fillY2);
    if (swrFloor(fillX1) > left || swrCeiling(fillX2) < right || swrFloor(fillY1) > top || swrCeiling(fillY2) < bottom - 1) return false;

    // Where the copies land. The positions are added up as the game does it, so that they round alike, and the copies
    // must meet: then each band covers one stretch of the columns, and all of them one stretch of the rows.
    // A copy cut by the edge of the view down to a single column or row is not drawn (the clip in swrDrawSpriteUnpinned
    // takes one texel more than it cuts off).
    int first[SWR_WAVED_MAX_BANDS], from[SWR_WAVED_MAX_BANDS], to[SWR_WAVED_MAX_BANDS], firstRow = 0;
    bool whole = left == 0 && top == 0 && right == swr->mainWidth && bottom == swr->mainHeight && swr->fbPitch == swr->mainWidth;
    for (int band = 0; band < bands; band++) {
        float x = picture->x[band], y = picture->y + (float) (band * bandRows);
        from[band] = to[band] = left;
        for (int copy = 0; copy < picture->across; copy++, x += (float) width) {
            float at = x;
            swrTransformPosIfNeeded(swr, &at, NULL);
            if (!(at > -10000.0f && at < 10000.0f)) return false;
            int dx = swrFloor(at);
            if (copy == 0) first[band] = dx;
            if (dx != first[band] + copy * width) return false;
            int start = swrMax(dx, left), end = swrMin(dx + width, right);
            if (end - start < 2) continue;
            if (from[band] == to[band]) from[band] = start;
            to[band] = end;
        }
        for (int copy = 0; copy < picture->down; copy++, y += (float) height) {
            float at = y;
            swrTransformPosIfNeeded(swr, NULL, &at);
            if (!(at > -10000.0f && at < 10000.0f)) return false;
            int dy = swrFloor(at);
            if (band == 0 && copy == 0) firstRow = dy;
            if (dy != firstRow + band * bandRows + copy * height) return false;
        }
        whole = whole && from[band] == left && to[band] == right;
    }
    int start = firstRow, end = firstRow + picture->down * height;
    if (start < top) {
        int shown = bandRows - (top - start) % bandRows;
        start = shown < 2 ? top + shown : top;
    }
    if (end > bottom) {
        int shown = (bottom - firstRow) % bandRows;
        end = shown == 1 ? bottom - 1 : bottom;
    }
    if (start >= end) return false;
    whole = whole && start == top && end == bottom;

    uintpixel_t color = swrConvertPixel(picture->fillColor);
    uint32_t srcRedBlue = swrSpreadRedBlue(color) * (uint32_t) alpha, srcGreen = swrGreen(color) * (uint32_t) alpha;
    bool opaque = true;
    for (int row = 0; row < height; row++) {
        const uintpixel_t* source = &texture->buffer[(sy + row) * texture->width + sx];
        uintpixel_t* shaded = &pixels[row * width];
        for (int x = 0; x < width; x++) {
            opaque = opaque && swrIsOpaque(source[x]);
            shaded[x] = source[x];
        }
        swrBlendSolidRow(shaded, (size_t) width, srcRedBlue, srcGreen, (uint32_t) (256 - alpha));
    }
    if (!opaque) return false;

    if (whole) {
        // Nothing drawn or held so far would show.
        if (swr->layerBatchPending) swrLayerBatchSettle(swr);
        swrHeldUnderDiscard(swr);
        swr->clearHeld = false;
        swrTiledOwedDrop(swr);
    }
    swrOverlayFlush(swr);
    if (whole) swrDirtyAll(swr);
    Renderer* renderer = &swr->base;
    for (int y = top; y < start; y++) swrDrawHLineInt(renderer, left, y, right - left, color, color, alpha);
    for (int row = 0; row < height; row++) {
        int band = row / bandRows, x0 = from[band], x1 = to[band];
        const uintpixel_t* shaded = &pixels[row * width];
        for (int x = x0, column = (x0 - first[band]) % width; x < x1; column = 0) {
            int count = swrMin(width - column, x1 - x);
            memcpy(&line[x], &shaded[column], (size_t) count * sizeof(*line));
            x += count;
        }
        int y = firstRow + row;
        if (y < start) y += (start - y + height - 1) / height * height;
        for (; y < end; y += height) {
            if (left < x0) swrDrawHLineInt(renderer, left, y, x0 - left, color, color, alpha);
            swrDirtyRow(swr, y, x0, x1);
            memcpy(&swr->fb[y * swr->fbPitch + x0], &line[x0], (size_t) (x1 - x0) * sizeof(*line));
            if (x1 < right) swrDrawHLineInt(renderer, x1, y, right - x1, color, color, alpha);
        }
    }
    for (int y = end; y < bottom; y++) swrDrawHLineInt(renderer, left, y, right - left, color, color, alpha);
    return true;
}
#else
bool swrDrawWavedPicture(SWRenderer* swr, const SWTexture* texture, int sx, int sy, int width, const SWWavedPicture* picture,
                         float fillY1, float fillY2)
{
    (void) swr; (void) texture; (void) sx; (void) sy; (void) width; (void) picture; (void) fillY1; (void) fillY2;
    return false;
}
#endif

void swrFillRectangleColor(Renderer* renderer, float x1, float y1, float x2, float y2, uintpixel_t pxcolor1, uintpixel_t pxcolor2, uintpixel_t pxcolor3, uintpixel_t pxcolor4, float alpha)
{
    if (pxcolor1 == pxcolor2 && pxcolor2 == pxcolor3 && pxcolor3 == pxcolor4) {
        swrFillRectangle(renderer, x1, y1, x2, y2, pxcolor1, alpha);
        return;
    }
    
    SWRenderer* swr = (SWRenderer*) renderer;
    swrTransformPosIfNeeded(swr, &x1, &y1);
    swrTransformPosIfNeeded(swr, &x2, &y2);

    int alphaInt = swrIntAlpha(alpha);
    int x1i = swrFloor(x1), x2i = swrCeiling(x2), y1i = swrFloor(y1), y2i = swrCeiling(y2);
    int xd = x2i - x1i;
    int yd = y2i - y1i;
    if (xd < 0) { x1i = x2i; xd = -xd; }
    if (yd < 0) { y1i = y2i; yd = -yd; }
    if (xd <= 0 || yd <= 0) return;
    
#ifndef SW_DITHERED_BLENDING
    uint32_t inc = (65536U << 14) / yd;
    uint32_t weightfp = 0;
    for (int y = 0; y <= yd; y++, weightfp += inc)
    {
        uint32_t weight2 = (uint32_t)(weightfp >> 14);
        if (weight2 > 65535) weight2 = 65535;
        uint32_t weight1 = 65535 - weight2;
        
        uintpixel_t intcolor1, intcolor2;
        intcolor1 = swrTwoWayBlend(pxcolor1, pxcolor4, (uint16_t) weight1, (uint16_t) weight2);
        intcolor2 = swrTwoWayBlend(pxcolor2, pxcolor3, (uint16_t) weight1, (uint16_t) weight2);
        
        swrDrawHLineInt(renderer, x1i, y1i + y, xd, intcolor1, intcolor2, alphaInt);
    }
#else
    // Dithered blending CANNOT use the above code because of its inherent randomness.
    // It chooses either one color or the other based on the alpha / probability.
    // As such, we need a slightly more complex four-way operation.
    int blendmode = swr->blendMode;
    
    uint32_t incx = (65536U << 14) / xd;
    uint32_t incy = (65536U << 14) / yd;
    uint32_t weightfpy = 0;
    for (int y = 0, ay = y1i; y <= yd; y++, ay++, weightfpy += incy)
    {
        uint32_t weightD = (uint32_t)(weightfpy >> 14);
        if (weightD > 65535) weightD = 65535;
        uint32_t weightU = 65535 - weightD;
        
        uintpixel_t *line = &swr->fb[ay * swr->fbPitch + x1i];
        swrDirtyRow(swr, ay, x1i, x1i + xd + 1);
        uint32_t weightfpx = 0;
        for (int x = 0; x <= xd; x++, weightfpx += incx)
        {
            if (UNLIKELY(srcalpha < 250)) {
                if ((swrFastRng() & 0xFF) >= srcalpha)
                    continue;
            }
            
            uint32_t weightR = (uint32_t)(weightfpx >> 14);
            if (weightR > 65535) weightR = 65535;
            uint32_t weightL = 65535 - weightR;
            
            uint16_t weight1 = (uint16_t)((weightL * weightU) >> 16);
            uint16_t weight2 = (uint16_t)((weightR * weightU) >> 16);
            uint16_t weight3 = (uint16_t)((weightR * weightD) >> 16);
            uint16_t weight4 = (uint16_t)((weightL * weightD) >> 16);
            
            uintpixel_t result = swrFourWayBlend(pxcolor1, pxcolor2, pxcolor3, pxcolor4, weight1, weight2, weight3, weight4);
            alphaBlend(&line[x], result, blendmode, 256, 0);
        }
    }
#endif
}

// A trail: one translucent sprite stamped again and again a pixel or two
// along, each stamp a little more opaque (Deltarune's attack burst draws
// about 80 in a row, so every pixel under it is blended some 24 times).
// With speed favoured, every second stamp is left out and the one after it
// is drawn with both stamps' opacity, 1 - (1 - a)(1 - b): half the blending
// for a picture that differs by a step of a pixel or two along the trail.
// Only plain sprite draws (SWRenderer_drawSprite, which allows overlay
// merging) take part, and anything else drawn in between ends the trail
// (swrOverlayFlush). A stamp left out is drawn after all when the next
// sprite is not the trail's; one followed by something else is lost.
#ifdef SW_HAS_PREMUL_BLEND
#define SWR_TRAIL_STEP 3      // the furthest a stamp may be from the last one, in pixels each way
#define SWR_TRAIL_MIN_SIDE 16 // smaller sprites (text, sparks) are left alone
typedef struct {
    bool known;
    const uintpixel_t* fb;
    SWTexture* texture;
    int dx, dy, dw, dh, sx, sy, sw, sh, alpha;
    uintpixel_t tint;
} SWTrailStamp;
static SWTrailStamp swrTrailLast;   // the stamp drawn last, while the trail goes on
static SWTrailStamp swrTrailMissed; // a stamp left out, its opacity to go with the next
static bool swrTrailDrawing = false;

static bool swrTrailFollows(const SWTrailStamp* before, const SWTrailStamp* stamp)
{
    if (!before->known || before->fb != stamp->fb || before->texture != stamp->texture) return false;
    if (before->sx != stamp->sx || before->sy != stamp->sy || before->sw != stamp->sw || before->sh != stamp->sh) return false;
    if (before->dw != stamp->dw || before->dh != stamp->dh || before->tint != stamp->tint) return false;
    int ax = stamp->dx - before->dx, ay = stamp->dy - before->dy;
    return ax >= -SWR_TRAIL_STEP && ax <= SWR_TRAIL_STEP && ay >= -SWR_TRAIL_STEP && ay <= SWR_TRAIL_STEP;
}
#endif

// Something other than a trail's next stamp is being drawn.
void swrTrailEnd(void)
{
#ifdef SW_HAS_PREMUL_BLEND
    if (swrTrailDrawing) return;
    swrTrailLast.known = false;
    swrTrailMissed.known = false;
#endif
}

#ifdef SW_HAS_PREMUL_BLEND
typedef struct { int from, to; } SWPipeSpan;

typedef struct {
    const SWPipeLayer* layer;
    const uintpixel_t* upper;
    const uintpixel_t* lower;
    const uint8_t* coverage;
    const uint32_t* run; // up to runEnd, when the layer is copied by runs
    const uint32_t* runEnd;
    SWPipeSpan visible, solid;
} SWPipeRow;

// Cache one guaranteed opaque interval per row for each sampler. A shorter
// interval misses some opportunities to skip work, but cannot hide a hole.
static const uint16_t* swrPipeSolidBounds(SWTexture* texture)
{
    if (texture->pipeSolidBounds != NULL) return texture->pipeSolidBounds;
    int width = texture->width, height = texture->height;
    uint16_t* bounds = malloc((size_t) height * 4 * sizeof(*bounds));
    if (bounds == NULL) return NULL;
    SwrMadeMark made = swrMadeBegin();
    for (int mode = 0; mode < 2; ++mode) {
        for (int y = 0; y < height; ++y) {
            const uintpixel_t* row = texture->buffer + y * width;
            const uintpixel_t* next = mode && y + 1 < height ? row + width : NULL;
            int start = 0, bestStart = 0, bestEnd = 0;
            for (int x = 0; x < width; ++x) {
                if (!swrIsOpaque(row[x]) || (mode && (next == NULL || !swrIsOpaque(next[x])))) {
                    start = x + 1;
                } else if (x + 1 - start > bestEnd - bestStart) {
                    bestStart = start;
                    bestEnd = x + 1;
                }
            }
            if (mode && bestEnd > bestStart) --bestEnd; // the right-hand tap must also be opaque
            bounds[(mode * height + y) * 2] = (uint16_t) bestStart;
            bounds[(mode * height + y) * 2 + 1] = (uint16_t) bestEnd;
        }
    }
    texture->pipeSolidBounds = bounds;
    swrMadeEnd(made, SWR_MADE_ROWS);
    return bounds;
}

static SWPipeRow swrPipeRow(const SWPipeLayer* layer, int y)
{
    enum { UNIT = 1 << 14 };
    SWPipeRow row = { .layer = layer };
    if (y < layer->dy || y >= layer->dy + layer->dh) return row;
    int sy = layer->sy + ((y - layer->dy) * layer->ystep) / UNIT;
    if (layer->box && sy > layer->bottom) return row;
    int sy2 = layer->box && sy < layer->bottom ? sy + 1 : -1;
    row.upper = layer->pixels + sy * layer->pitch;
    if (sy2 >= 0) row.lower = layer->pixels + sy2 * layer->pitch;
    if (layer->coverage != NULL) row.coverage = layer->coverage + sy * layer->pitch;
    if (layer->runs != NULL) {
        const SWColorSpans* runs = layer->runs->texture;
        row.run = &runs->runs[runs->rows[sy]];
        row.runEnd = &runs->runs[runs->rows[sy + 1]];
    }

    int from = 0, to = layer->dw;
    if (layer->box) {
        to = swrMin(to, swrFirstSampleAtColumn(layer->right - layer->sx + 1, layer->xstep, UNIT));
        if (layer->bounds != NULL)
            swrBoxSampleSpan(layer->bounds, sy, sy2, layer->sx, layer->right, layer->xstep, UNIT, &from, &to);
    } else if (layer->bounds != NULL) {
        swrPointSampleSpan(layer->bounds + sy * 2, layer->sx, layer->dw, layer->xstep, UNIT,
                           layer->flipX, &from, &to);
    }
    row.visible = (SWPipeSpan) { layer->dx + from, layer->dx + to };
    if (layer->solidBounds != NULL && (!layer->box || row.lower != NULL)) {
        const uint16_t* solid = layer->solidBounds + sy * 2;
        uint16_t limits[] = { solid[0], solid[1] };
        if (layer->box && limits[1] > layer->right) limits[1] = (uint16_t) layer->right;
        if (limits[0] < limits[1]) {
            swrPointSampleSpan(limits, layer->sx, layer->dw, layer->xstep, UNIT, layer->flipX, &from, &to);
            row.solid = (SWPipeSpan) { layer->dx + from, layer->dx + to };
        }
    }
    return row;
}

static void swrDrawPipeSpan(const SWPipeRow* row, uintpixel_t* dst, int from, int to)
{
    if (from >= to) return;
    const SWPipeLayer* layer = row->layer;
    if (layer->runs != NULL) {
        // Which of the layer's own columns these are, counted as its texture's go.
        int first = layer->flipX ? layer->dx + layer->dw - to : from - layer->dx, end = first + (to - from);
        for (int i = 0; i < layer->runs->stretches; ++i) {
            SWPipeStretch s = layer->runs->stretch[i];
            int a = swrMax(first, s.from), b = swrMin(end, s.to);
            if (a >= b) continue;
            uintpixel_t* target = dst + layer->dx + (layer->flipX ? layer->dw - b : a);
            swrCopyRuns(target, row->upper, row->run, row->runEnd, s.column + a - s.from, s.column + b - s.from, layer->flipX);
        }
        return;
    }
    int col = from - layer->dx;
    int step = layer->xstep;
    if (layer->flipX) { col = layer->dw - 1 - col; step = -step; }
    int xs = col * layer->xstep;
    const uintpixel_t* upper = row->upper + layer->sx;
    uint32_t lastColor = UINT32_MAX;
    uintpixel_t lastTinted = 0;

    if (row->coverage == NULL && !layer->box) {
        bool untinted = (layer->tint & 0x7fff) == 0x7fff;
        for (int x = from; x < to; ++x, xs += step) {
            uintpixel_t color = upper[xs >> 14];
            if (!swrIsOpaque(color)) continue;
            if (color != lastColor) {
                lastTinted = untinted ? color : tint(layer->tint, color);
                lastColor = color;
            }
            dst[x] = lastTinted;
        }
        return;
    }

    for (int x = from; x < to; ++x, xs += step) {
        int sourceX = layer->sx + (xs >> 14);
        uintpixel_t color = row->upper[sourceX];
        int covered;
        if (row->coverage != NULL) {
            covered = row->coverage[sourceX];
        } else {
            bool next = sourceX < layer->right;
            uintpixel_t right = next ? row->upper[sourceX + 1] : 0;
            uintpixel_t lower = row->lower != NULL ? row->lower[sourceX] : 0;
            uintpixel_t lowerRight = row->lower != NULL && next ? row->lower[sourceX + 1] : 0;
            covered = swrAverageBox(color, right, lower, lowerRight, &color);
        }
        if (covered == 0) continue;
        if (color != lastColor) {
            lastTinted = tint(layer->tint, color);
            lastColor = color;
        }
        int alpha = (layer->alpha * covered) >> 2;
        if (alpha > 253) dst[x] = lastTinted;
        else dst[x] = swrBlendPremultiplied(dst[x], swrSpreadRedBlue(lastTinted) * alpha,
                                           swrGreen(lastTinted) * alpha, 256 - alpha);
    }
}

// Cut out the later opaque spans, then draw the remaining pieces in the
// original order so the partial-coverage edges blend against the same pixels.
static void swrDrawPipeRow(const SWPipeRow* row, uintpixel_t* dst, SWPipeSpan first, SWPipeSpan second)
{
    if (first.from > second.from) {
        SWPipeSpan swap = first;
        first = second;
        second = swap;
    }
    int from = row->visible.from, to = row->visible.to;
    SWPipeSpan covers[] = { first, second };
    for (int i = 0; i < 2; ++i) {
        if (covers[i].from >= covers[i].to || covers[i].to <= from || covers[i].from >= to) continue;
        swrDrawPipeSpan(row, dst, from, covers[i].from);
        from = covers[i].to;
    }
    swrDrawPipeSpan(row, dst, from, to);
}

// Has a layer copied by its texture's runs, if it is not averaged from several texels, hardly stretched across, and its
// tint stays the same from frame to frame. `runs` is for the layer to keep.
static void swrPipeLayerByRuns(SWRenderer* swr, SWPipeLayer* layer, SWTexture* texture, SWPipeRuns* runs)
{
    if (layer->dh == 0 || layer->box || layer->pixels != texture->buffer) return;
    int count = 0;
    for (int col = 0; col < layer->dw; ++col) {
        int column = layer->sx + ((col * layer->xstep) >> 14);
        SWPipeStretch* last = count > 0 ? &runs->stretch[count - 1] : NULL;
        if (last == NULL || last->column + (col - last->from) != column) {
            if (count == SWR_PIPE_STRETCHES) return;
            last = &runs->stretch[count++];
            *last = (SWPipeStretch) { (int16_t) col, 0, (int16_t) column };
        }
        last->to = (int16_t) (col + 1);
    }
    runs->stretches = count;
    runs->texture = swrOpaqueRuns(texture);
    const uintpixel_t* texels = (layer->tint & 0x7fff) == 0x7fff ? texture->buffer : swrTintedTexels(swr, texture, layer->tint);
    if (runs->texture == NULL || texels == NULL) return;
    layer->pixels = texels;
    layer->runs = runs;
}

static void swrComposePipeLayers(SWRenderer* swr)
{
    SWPipeLayer layers[3] = {0};
    SWPipeRuns runs[3];
    int top = swr->maxY, bottom = swr->portY;
    swr->pipeCount = 0;
    // Prepare back to front so the first half-size draw still picks the phase.
    for (int i = 0; i < 3; ++i) {
        const SWSpriteCall* call = &swr->pipeCalls[i];
        swr->pipePlan = &layers[i];
        swrDrawSpriteInternal(&swr->base, call->dx, call->dy, call->dw, call->dh, call->texture,
                              call->sx, call->sy, call->sw, call->sh, call->tintColor, call->alpha,
                              false, SWR_CONTRAST_NONE);
        if (layers[i].dh == 0) continue;
        swrPipeLayerByRuns(swr, &layers[i], call->texture, &runs[i]);
        top = swrMin(top, layers[i].dy);
        bottom = swrMax(bottom, layers[i].dy + layers[i].dh);
    }
    swr->pipePlan = NULL;
    for (int y = top; y < bottom; ++y) {
        SWPipeRow back = swrPipeRow(&layers[0], y), middle = swrPipeRow(&layers[1], y), front = swrPipeRow(&layers[2], y);
        int from = swr->maxX, to = swr->portX;
        SWPipeSpan spans[] = { back.visible, middle.visible, front.visible };
        for (int i = 0; i < 3; ++i) {
            if (spans[i].from >= spans[i].to) continue;
            from = swrMin(from, spans[i].from);
            to = swrMax(to, spans[i].to);
        }
        if (from >= to) continue;
        swrDirtyRow(swr, y, from, to);
        uintpixel_t* dst = swr->fb + y * swr->fbPitch;
        swrDrawPipeRow(&back, dst, middle.solid, front.solid);
        swrDrawPipeRow(&middle, dst, front.solid, (SWPipeSpan) {0, 0});
        swrDrawPipeSpan(&front, dst, front.visible.from, front.visible.to);
    }
}

static bool swrHoldPipeLayer(SWRenderer* swr, const SWSpriteCall* call)
{
    // This footprint is the three normal, opaque Flowey background-pipe draws.
    bool eligible = swr->overlayMergeAllowed && swr->fb == swr->mainFb && swr->blendMode == bm_normal &&
        !swrTrailMissed.known && call->texture->width <= 512 && call->texture->height <= 512 && call->sw == 190 && call->sh == 181 && call->alpha > 253 && call->texture->immutable &&
        call->dw >= -384 && call->dw <= 384 && call->dw != 0 && call->dh > 0 && call->dh <= 384;
#ifdef SW_DRAW_PROFILE
    eligible = eligible && swrProbeStop == 0;
#endif
    if (swr->pipeCount != 0) {
        const SWSpriteCall* first = &swr->pipeCalls[0];
        if (!eligible || first->texture != call->texture || first->sx != call->sx || first->sy != call->sy ||
            (first->dw < 0) != (call->dw < 0)) swrOverlayFlush(swr);
    }
    if (!eligible) return false;
    if (swr->pipeCount == 0) swrOverlayFlush(swr);
    swr->pipeCalls[swr->pipeCount++] = *call;
    if (swr->pipeCount == 3) swrComposePipeLayers(swr);
    return true;
}
#endif

// Specks. The dust an enemy turns into is over a thousand sprites of 2x2 opaque
// texels of one colour, each an instance of its own. To swrDrawSprite one is a
// solid overlay: it is held back, and let out again by the next. That is done
// here with nothing else in between, for a small opaque sprite of one colour that
// is wholly in view, is not shrunk, and comes with nothing held but another one
// (or any other overlay, which goes the usual way). What is held and what the
// buffer ends up with are the same as there; two at the same place, folded into
// one there, are written one after the other, which being opaque is the same. Returns false, with nothing done, if the draw
// has to take the usual way.
#if PIXEL_SIZE == 16 && defined SW_HAS_PREMUL_BLEND && !defined SW_DITHERED_BLENDING
static bool swrSpecksCanBeDrawn(const SWRenderer* swr)
{
    return !(swr->fb != swr->mainFb || swr->drawingToSurface || swr->blendMode != bm_normal || swr->scaleX != 1.0f || swr->scaleY != 1.0f ||
             swr->clearHeld || swr->mirrorLayers != 0 || swr->mirrorStage != 0 || swr->pipeCount != 0 || swr->pipePlan != NULL ||
             swr->layerBatchPending || swr->baseMode != 0 || swrTrailMissed.known || swrTilePicturesHeld() || swrGridHeld());
}

// Where a speck goes. Returns false if it isn't wholly in view.
static inline bool swrPlaceSpeck(SWRenderer* swr, float x, float y, int dw, int dh, int* left, int* top)
{
    swrTransformPosIfNeeded(swr, &x, &y);
    if (!(x > -10000.0f && x < 10000.0f && y > -10000.0f && y < 10000.0f)) return false;
    int dx = swrFloor(x), dy = swrFloor(y);
    *left = dx; *top = dy;
    return !(dx < swr->portX || dy < swr->portY || dx + dw > swr->portX + swr->portW || dy + dh > swr->portY + swr->portH ||
             dx + dw > swr->maxX || dy + dh > swr->maxY);
}

static inline void swrWriteSpeck(SWRenderer* swr, uintpixel_t* fb, int pitch, int x, int y, int w, int h, uintpixel_t color)
{
    swrDirtyRectIn(swr, fb, x, y, x + w, y + h);
    uintpixel_t* line = &fb[y * pitch + x];
    for (int row = 0; row < h; row++, line += pitch)
        for (int col = 0; col < w; col++) line[col] = color;
}

// Lets go of the overlay that is held, if any
static inline void swrLetGoBeforeSpeck(SWRenderer* swr)
{
    if (swr->overlayCount == 0) return;
    // (One in the colour the buffer was cleared to can leave its tiles unmarked: see swrOverlayKnownTiles.)
    if (swr->overlayCount == 1 && swr->overlayFirstAlpha > 253 && swr->overlayFb == swr->mainFb && swr->overlayPitch == swr->fbPitch &&
        swr->overlayW <= SWR_SPECK_MAX_SIDE && swr->overlayH <= SWR_SPECK_MAX_SIDE &&
        (swr->dirtyMark == NULL || swr->dirtyMark->color != swr->overlayFirstColor))
        swrWriteSpeck(swr, swr->overlayFb, swr->overlayPitch, swr->overlayX, swr->overlayY, swr->overlayW, swr->overlayH, swr->overlayFirstColor);
    else
        swrOverlayFlush(swr);
}
#endif

// As that many calls of swrDrawSpeck: each lets out the one before, and the last one is held.
int32_t swrDrawSpecks(SWRenderer* swr, const SWSpeck* specks, int32_t count)
{
#if PIXEL_SIZE == 16 && defined SW_HAS_PREMUL_BLEND && !defined SW_DITHERED_BLENDING
    int x, y, nextX, nextY;
    if (count <= 0 || !swrSpecksCanBeDrawn(swr) || !swrPlaceSpeck(swr, specks[0].x, specks[0].y, specks[0].w, specks[0].h, &x, &y)) return 0;
    swrLetGoBeforeSpeck(swr);
    int32_t n = 0;
    for (; n + 1 < count; n++, x = nextX, y = nextY) {
        const SWSpeck* speck = &specks[n];
        if ((swr->dirtyMark != NULL && swr->dirtyMark->color == speck->color) ||
            !swrPlaceSpeck(swr, speck[1].x, speck[1].y, speck[1].w, speck[1].h, &nextX, &nextY)) break;
        swrWriteSpeck(swr, swr->fb, swr->fbPitch, x, y, speck->w, speck->h, speck->color);
    }
    swrTrailLast.known = false;
    swr->uniformValid = false;
    swrOverlayHoldFirst(swr, x, y, specks[n].w, specks[n].h, specks[n].color, 256);
    return n + 1;
#else
    (void) swr; (void) specks; (void) count;
    return 0;
#endif
}

bool swrDrawSpeck(SWRenderer* swr, const SWTexture* texture, float x, float y, int dw, int dh,
                  int sx, int sy, int sw, int sh, uint32_t tintColor)
{
#if PIXEL_SIZE == 16 && defined SW_HAS_PREMUL_BLEND && !defined SW_DITHERED_BLENDING
    if (!swrSpecksCanBeDrawn(swr)) return false;
    // (A single texel is a case of its own to the half-size copies.)
    if (sw < 2 || sh < 2 || dw < sw || dh < sh || dw > SWR_SPECK_MAX_SIDE || dh > SWR_SPECK_MAX_SIDE ||
        sx < 0 || sy < 0 || sx + sw > texture->width || sy + sh > texture->height) return false;

    int dx, dy;
    if (!swrPlaceSpeck(swr, x, y, dw, dh, &dx, &dy)) return false;

    const uintpixel_t* source = &texture->buffer[sy * texture->width + sx];
    uintpixel_t texel = source[0];
    if (!swrIsOpaque(texel)) return false;
    for (int row = 0; row < sh; row++, source += texture->width)
        for (int col = 0; col < sw; col++)
            if (source[col] != texel) return false;

    swrLetGoBeforeSpeck(swr);
    swrTrailLast.known = false;
    swr->uniformValid = false;
    swrOverlayHoldFirst(swr, dx, dy, dw, dh, tint(swrConvertPixel(tintColor), texel), 256);
    return true;
#else
    (void) swr; (void) texture; (void) x; (void) y; (void) dw; (void) dh; (void) sx; (void) sy; (void) sw; (void) sh; (void) tintColor;
    return false;
#endif
}

void swrDrawSprite(
    Renderer* renderer, float dx, float dy, float dw, float dh,
    SWTexture* texture, int sx, int sy, int sw, int sh,
    uint32_t tintColor, float alpha
)
{
    SWRenderer *swr = (SWRenderer*) renderer;
    if (UNLIKELY(swr->layerBatchPending)) swrLayerBatchSettle(swr); // gathered layers are older than this draw, which may be held
    
    swrTransformPosIfNeeded(swr, &dx, &dy);
    swrTransformSizeIfNeeded(swr, &dw, &dh);
    
#ifdef SW_HAS_PREMUL_BLEND
    if (swr->pipeCount != 0 || (sw == 190 && sh == 181)) {
        const SWSpriteCall call = { swrFloor(dx), swrFloor(dy), swrCeiling(dw), swrCeiling(dh), texture,
                                   sx, sy, sw, sh, swrConvertPixel(tintColor), swrIntAlpha(alpha) };
        if (swrHoldPipeLayer(swr, &call)) return;
    }
    if (swrFavorSpeed && swr->overlayMergeAllowed) {
        SWTrailStamp stamp = { true, swr->fb, texture, swrFloor(dx), swrFloor(dy), swrCeiling(dw), swrCeiling(dh),
                               sx, sy, sw, sh, swrIntAlpha(alpha), swrConvertPixel(tintColor) };
        int sideW = stamp.dw < 0 ? -stamp.dw : stamp.dw, sideH = stamp.dh < 0 ? -stamp.dh : stamp.dh;
        bool translucent = swr->blendMode == bm_normal && stamp.alpha >= 4 && stamp.alpha <= 253 &&
                           sideW >= SWR_TRAIL_MIN_SIDE && sideH >= SWR_TRAIL_MIN_SIDE;
        if (translucent && swrTrailFollows(&swrTrailMissed, &stamp)) {
            int missed = swrTrailMissed.alpha;
            stamp.alpha = missed + stamp.alpha - (missed * stamp.alpha + 128) / 256;
            swrTrailMissed.known = false;
        } else if (translucent && !swrTrailMissed.known && swrTrailFollows(&swrTrailLast, &stamp)) {
            swrTrailMissed = stamp;
            return;
        }
        swrTrailDrawing = true;
        if (swrTrailMissed.known) // the trail ends with a stamp left out: it goes down after all, before this
            swrDrawSpriteInternal(renderer, swrTrailMissed.dx, swrTrailMissed.dy, swrTrailMissed.dw, swrTrailMissed.dh, swrTrailMissed.texture,
                                  swrTrailMissed.sx, swrTrailMissed.sy, swrTrailMissed.sw, swrTrailMissed.sh, swrTrailMissed.tint, swrTrailMissed.alpha, false, SWR_CONTRAST_NONE);
        swrDrawSpriteInternal(renderer, stamp.dx, stamp.dy, stamp.dw, stamp.dh, texture, sx, sy, sw, sh, stamp.tint, stamp.alpha, false, SWR_CONTRAST_NONE);
        swrTrailDrawing = false;
        swrTrailMissed.known = false;
        swrTrailLast = stamp;
        swrTrailLast.known = translucent;
        return;
    }
#endif
    
    swrDrawSpriteInternal(
        renderer,
        swrFloor(dx),
        swrFloor(dy),
        swrCeiling(dw),
        swrCeiling(dh),
        texture,
        sx, sy,
        sw, sh,
        swrConvertPixel(tintColor),
        swrIntAlpha(alpha), false, SWR_CONTRAST_NONE
    );
}

void swrDrawDoubledGlyph(Renderer* renderer, float dx, float dy, float dw, float dh,
                         SWTexture* texture, int sx, int sy, int sw, int sh, uint32_t tintColor, float alpha)
{
    SWRenderer* swr = (SWRenderer*) renderer;
    float screenW = dw, screenH = dh;
    swrTransformSizeIfNeeded(swr, &screenW, &screenH);
    if (swrCeiling(screenW) * 2 != sw || swrCeiling(screenH) * 2 != sh) {
        swrDrawSprite(renderer, dx, dy, dw, dh, texture, sx, sy, sw, sh, tintColor, alpha);
        return;
    }
    swrTransformPosIfNeeded(swr, &dx, &dy);
    // Pinned across the flush too: a replayed grid cell may load a texture (#103).
    SWTexturePin pin = { texture, swr->texturePins };
    swr->texturePins = &pin;
    swrOverlayFlush(swr);
    swrDrawSpriteInternal(renderer, swrFloor(dx), swrFloor(dy), sw / 2, sh / 2,
                          texture, sx, sy, sw, sh, swrConvertPixel(tintColor), swrIntAlpha(alpha), true, SWR_CONTRAST_NONE);
    swr->texturePins = pin.next;
}

// Build a tiny derivative once per immutable source lifetime. Source identity
// includes every texel, so localized/replaced lettering never receives a patch.
// Neither the original texture nor its shared half-size cache is modified.
bool swrDrawHintedGlyph(Renderer* renderer, float dx, float dy, float dw, float dh,
                        SWTexture* texture, int sx, int sy, int sw, int sh,
                        uint32_t tintColor, float alpha, const SWHintedGlyphAsset* asset)
{
#ifdef SW_HAS_PREMUL_BLEND
    SWRenderer* swr = (SWRenderer*) renderer;
    float screenW = dw, screenH = dh;
    swrTransformSizeIfNeeded(swr, &screenW, &screenH);
    if (!swr->contrastEnabled || !swrFavorSpeed || !swrSmoothMinify || swr->drawingToSurface ||
        swr->scaleX != 0.5f || swr->scaleY != 0.5f || !texture->immutable || swr->blendMode != bm_normal ||
        screenW <= 0 || screenH <= 0 || screenW * 2 != sw || screenH * 2 != sh ||
        sw != asset->width || sh != asset->height || sw > 64 || sh > 16 ||
        sx < 0 || sy < 0 || sx > texture->width - sw || sy > texture->height - sh ||
        asset->patchWidth > 8 || asset->patchX + asset->patchWidth > (sw + 1) / 2) return false;
    SWGlyphHintCache* cache;
    unsigned count = 0;
    for (cache = texture->glyphHints; cache; cache = cache->next) {
        ++count;
        if (cache->sx == sx && cache->sy == sy && cache->asset.width == sw && cache->asset.height == sh &&
            cache->asset.sourceHash == asset->sourceHash && cache->asset.patchX == asset->patchX &&
            cache->asset.patchWidth == asset->patchWidth &&
            memcmp(cache->asset.patchRows, asset->patchRows, sizeof(asset->patchRows)) == 0) break;
    }
    if (!cache) {
        if (count >= 16) return false;
        cache = (SWGlyphHintCache*) calloc(1, sizeof(*cache));
        if (!cache) return false;
        cache->asset = *asset; cache->sx = sx; cache->sy = sy;
        cache->next = texture->glyphHints; texture->glyphHints = cache;
        uint32_t hash = 2166136261u;
        bool white = true;
        for (int y = 0; y < sh; ++y) {
            for (int x = 0; x < sw; ++x) {
                uintpixel_t pixel = texture->buffer[(sy + y) * texture->width + sx + x];
                white &= pixel == 0 || pixel == 0xffff;
                hash = (hash ^ (pixel & 255)) * 16777619u;
                hash = (hash ^ (pixel >> 8)) * 16777619u;
                if ((x & 1) == 0 && (y & 1) == 0) cache->pixels[(y / 2) * ((sw + 1) / 2) + x / 2] = pixel;
            }
        }
        cache->valid = white && hash == asset->sourceHash;
        if (cache->valid) {
            for (int y = 0; y < (sh + 1) / 2; ++y)
                for (int x = 0; x < asset->patchWidth; ++x)
                    cache->pixels[y * ((sw + 1) / 2) + asset->patchX + x] =
                        asset->patchRows[y] & (1u << (asset->patchWidth - 1 - x)) ? 0xffff : 0;
        }
    }
    if (!cache->valid) return false;
    SWTexture hinted = {0};
    hinted.buffer = cache->pixels;
    hinted.width = (uint16_t) ((sw + 1) / 2); hinted.height = (uint16_t) ((sh + 1) / 2);
    swrTransformPosIfNeeded(swr, &dx, &dy);
    swrOverlayFlush(swr);
    // The wrapper is local: never let deferred overlay merging retain its address.
    bool mergeAllowed = swr->overlayMergeAllowed;
    swr->overlayMergeAllowed = false;
    swrDrawSpriteInternal(renderer, swrFloor(dx), swrFloor(dy), hinted.width, hinted.height,
                          &hinted, 0, 0, hinted.width, hinted.height, swrConvertPixel(tintColor),
                          swrIntAlpha(alpha), true, SWR_CONTRAST_NONE);
    swr->overlayMergeAllowed = mergeAllowed;
    return true;
#else
    (void) renderer; (void) dx; (void) dy; (void) dw; (void) dh; (void) texture;
    (void) sx; (void) sy; (void) sw; (void) sh; (void) tintColor; (void) alpha; (void) asset;
    return false;
#endif
}

// The platform selects only battle UI assets. Surfaces, rotated/flipped/scaled
// alternatives and non-normal blending retain their ordinary rendering. Hybrid
// buttons and HUD ink mix center and box sampling; black bubble ink also
// increases partial coverage. These paths leave shared texture caches unchanged.
void swrDrawContrastSprite(Renderer* renderer, float dx, float dy, float dw, float dh,
                           SWTexture* texture, int sx, int sy, int sw, int sh,
                           uint32_t tintColor, float alpha, int contrast)
{
    SWRenderer* swr = (SWRenderer*) renderer;
    float screenW = dw, screenH = dh;
    swrTransformSizeIfNeeded(swr, &screenW, &screenH);
    bool eligible = swr->contrastEnabled && swrFavorSpeed && swrSmoothMinify && !swr->drawingToSurface &&
                    swr->scaleX == 0.5f && swr->scaleY == 0.5f &&
                    texture->immutable && swr->blendMode == bm_normal &&
                    screenW > 0 && screenH > 0 && screenW * 2 == sw && screenH * 2 == sh &&
                    (contrast != SWR_CONTRAST_BUBBLE_GLYPH || (tintColor & 0xFFFFFF) == 0);
    if (!eligible) {
        swrDrawSprite(renderer, dx, dy, dw, dh, texture, sx, sy, sw, sh, tintColor, alpha);
        return;
    }
    swrTransformPosIfNeeded(swr, &dx, &dy);
    // Pinned across the flush too: a replayed grid cell may load a texture (#103).
    SWTexturePin pin = { texture, swr->texturePins };
    swr->texturePins = &pin;
    swrOverlayFlush(swr);
    bool fullTexels = contrast == SWR_CONTRAST_BUTTON || contrast == SWR_CONTRAST_UI_GLYPH || contrast == SWR_CONTRAST_BUBBLE_GLYPH;
    swrDrawSpriteInternal(renderer, swrFloor(dx), swrFloor(dy), swrCeiling(screenW), swrCeiling(screenH),
                          texture, sx, sy, sw, sh, swrConvertPixel(tintColor), swrIntAlpha(alpha), fullTexels, contrast);
    swr->texturePins = pin.next;
}

// ===[ Tiled sprites ]===
// A sprite tiled over the room, unscaled, is drawn in passes over the
// screen's rows, not as a sprite draw for every copy in view (hundreds for a
// small tile, most of what each costs being getting started). Every screen
// row takes its stretch of the tile's row (see SWTexture.rowBounds) once per
// copy. The pixels come out as those draws leave them: the same texels, from
// the half-size copy when the room is drawn at half size with speed favoured,
// put down with the same arithmetic.
//
// Measured on the Pocket, a pass of a tile of thin lines cost 6 ms for about
// 6,000 pixels whatever was done about reading the buffer or about the
// blend's arithmetic: each pixel is on a cache line of its own, and a store
// to a line that is not in the cache costs about a microsecond. So a pass
// drawn straight after a clear of the whole buffer is held with the clear
// (swrTiledHold), and the two are written together, a row at a time: the
// row is filled, and the pass's pixels go onto lines that the fill has just
// brought in.
#if PIXEL_SIZE == 16 && defined SW_HAS_PREMUL_BLEND && !defined SW_DITHERED_BLENDING
#define SWR_TILED_OWN_SIDE 64   // the largest tile a held pass keeps a copy of
#define SWR_TILED_HELD_MAX 2

typedef struct {
    const uintpixel_t* texels;  // rows of `pitch`, the copy's top left at [0]
    const uint8_t* coverage;    // the same for a half-size copy's coverage, or NULL
    const uint16_t* bounds;     // each row's first opaque column and the one after the last, counted from `boundsBase`
    int pitch, boundsBase;
    int width, height, stepX, stepY, originX, originY, countX, countY, alpha;
    int minX, minY, maxX, maxY;
    bool solid;                 // every texel of the copy opaque (full-size copies only)
    // A held pass outlives the draw call, and the texture might not: it keeps its own copy of the tile,
    // or, for a tile too big to copy, the texture it reads from (`ref`), and the texture's eviction
    // writes the held clear out first (swrTiledHeldUses).
    const SWTexture* ref;
    uintpixel_t ownTexels[SWR_TILED_OWN_SIDE * SWR_TILED_OWN_SIDE];
    uint8_t ownCoverage[SWR_TILED_OWN_SIDE * SWR_TILED_OWN_SIDE];
    uint16_t ownBounds[SWR_TILED_OWN_SIDE * 2];
} SWTiledPass;

static SWTiledPass swrTiledHeld[SWR_TILED_HELD_MAX];

// Fills held over those passes (swrFillHold), as swrBlendPremultiplied takes them.
#define SWR_FILL_HELD_MAX 2
#define SWR_HELD_ROW_MAX 1024
static struct { uint32_t redBlue, green, inverse; } swrFillHeld[SWR_FILL_HELD_MAX];
static int swrFillHeldCount = 0;
static SWTiledPass swrTiledNow; // the pass being drawn or offered for holding

// What one pixel of a copy leaves where `under` was: the tile's texel (with
// its coverage, for a half-size copy) put down at `alpha`, as the sprite
// draws do it. Returns `under` where the tile has nothing.
FORCE_INLINE uintpixel_t swrTiledPixel(uintpixel_t under, uintpixel_t pixel, const uint8_t* covered, int alpha)
{
    if (covered != NULL) {
        uint32_t count = *covered;
        if (count == 0) return under;
        int coverageAlpha = count == 4 ? alpha : (alpha * (int) count) >> 2;
        if (coverageAlpha > 253) return pixel;
        if (coverageAlpha < 4) return under;
        return swrBlendPremultiplied(under, swrSpreadRedBlue(pixel) * coverageAlpha, swrGreen(pixel) * coverageAlpha, 256 - coverageAlpha);
    }
    if (!swrIsOpaque(pixel)) return under;
    if (alpha > 253) return pixel;
    return swrBlendPremultiplied(under, swrSpreadRedBlue(pixel) * (uint32_t) alpha, swrGreen(pixel) * (uint32_t) alpha, (uint32_t) (256 - alpha));
}

// swrTiledPixel with the last answer kept: a tile of lines is one colour at
// one or two coverages over one colour.
typedef struct {
    bool filled;
    uintpixel_t under, pixel, result;
    uint8_t covered;
} SWTiledMemo;

FORCE_INLINE uintpixel_t swrTiledPixelMemo(SWTiledMemo* memo, uintpixel_t under, uintpixel_t pixel, const uint8_t* covered, int alpha)
{
    uint8_t count = covered != NULL ? *covered : 0;
    if (memo->filled && memo->under == under && memo->pixel == pixel && memo->covered == count) return memo->result;
    memo->filled = true;
    memo->under = under; memo->pixel = pixel; memo->covered = count;
    memo->result = swrTiledPixel(under, pixel, covered, alpha);
    return memo->result;
}

// Works out the pass for these arguments (see swrDrawSpriteTiledRows).
// Returns false when the draws would not be that simple.
static bool swrTiledPassSetUp(SWRenderer* swr, SWTexture* texture, int sx, int sy, int sw, int sh,
                              int firstX, int firstY, int tileW, int tileH, int countX, int countY,
                              uint32_t color, float alphaf, SWTiledPass* pass)
{
    int alpha = swrIntAlpha(alphaf);
    if (swr->blendMode != bm_normal || alpha <= 8 || !texture->immutable) return false;
    if ((swrConvertPixel(color) & 0x7FFF) != 0x7FFF) return false; // tinted
    if (sw <= 0 || sh <= 0 || tileW <= 0 || tileH <= 0 || countX <= 0 || countY <= 0) return false;
    if (sx < 0 || sy < 0 || sx + sw > texture->width || sy + sh > texture->height) return false;
    
    // What a copy is drawn from, and how far apart the copies land on the screen.
    const uintpixel_t* buffer;
    const uint16_t* bounds;
    const uint8_t* coverage = NULL;
    int pitch, srcX, srcY, width, height, stepX, stepY;
    if (swr->scaleX == 1.0f && swr->scaleY == 1.0f) {
        bounds = swrRowBounds(texture);
        buffer = texture->buffer;
        pitch = texture->width;
        srcX = sx; srcY = sy; width = sw; height = sh;
        stepX = tileW; stepY = tileH;
    } else if (swr->scaleX == 0.5f && swr->scaleY == 0.5f && swrFavorSpeed) {
        // Even sizes only: each copy then starts on a whole pixel, the same part of one as the last.
        if (((sw | sh | tileW | tileH) & 1) != 0) return false;
        if (!swrHalfTexture(texture, sx, sy)) return false;
        if (((sx + texture->halfPhaseX) & 1) != 0 || ((sy + texture->halfPhaseY) & 1) != 0) return false;
        int halfW = (texture->width + texture->halfPhaseX + 1) / 2, halfH = (texture->height + texture->halfPhaseY + 1) / 2;
        bounds = texture->halfRowBounds;
        buffer = texture->halfBuffer;
        coverage = texture->halfCoverage;
        pitch = halfW;
        srcX = (sx + texture->halfPhaseX) / 2; srcY = (sy + texture->halfPhaseY) / 2;
        width = sw / 2; height = sh / 2;
        if (srcX + width > halfW) width = halfW - srcX;
        if (srcY + height > halfH) height = halfH - srcY;
        stepX = tileW / 2; stepY = tileH / 2;
    } else {
        return false;
    }
    if (bounds == NULL || width <= 0 || height <= 0 || width > stepX || height > stepY) return false;
    
    // Where the first copy lands, as swrDrawSprite places it.
    float fx = (float) firstX, fy = (float) firstY;
    swrTransformPosIfNeeded(swr, &fx, &fy);
    pass->originX = swrFloor(fx); pass->originY = swrFloor(fy);
    pass->minX = swr->portX; pass->minY = swr->portY;
    pass->maxX = swr->portX + swr->portW; pass->maxY = swr->portY + swr->portH;
    if (pass->maxX > swr->maxX) pass->maxX = swr->maxX;
    if (pass->maxY > swr->maxY) pass->maxY = swr->maxY;
    
    pass->texels = &buffer[srcY * pitch + srcX];
    pass->coverage = coverage != NULL ? &coverage[srcY * pitch + srcX] : NULL;
    pass->bounds = &bounds[srcY * 2];
    pass->pitch = pitch;
    pass->boundsBase = srcX;
    pass->width = width; pass->height = height;
    pass->stepX = stepX; pass->stepY = stepY;
    pass->countX = countX; pass->countY = countY;
    pass->alpha = alpha;
    // A backdrop is usually opaque throughout: its copies are then copied without looking at them,
    // and cover what is under them wholly (swrTiledHeldSpan). Looked over once, as swrDrawSprite does.
    pass->solid = false;
    if (coverage == NULL) {
        if (texture->solid == 0 && (size_t) texture->width * texture->height <= 512 * 512) {
            size_t count = (size_t) texture->width * texture->height, opaque = 0;
            for (size_t i = 0; i < count; i++) opaque += swrIsOpaque(texture->buffer[i]) ? 1 : 0;
            texture->solid = opaque == count ? 1 : 2;
        }
        pass->solid = texture->solid == 1;
    }
    return true;
}

// What the fills being held make of a colour, the last answer kept: a clear
// and a pass or two leave few colours to ask about.
typedef struct { uintpixel_t from, to; bool known; } SWFilledMemo;

FORCE_INLINE uintpixel_t swrFilled(SWFilledMemo* memo, int fills, uintpixel_t under)
{
    if (memo->known && memo->from == under) return memo->to;
    uintpixel_t result = under;
    for (int f = 0; f < fills; f++)
        result = swrBlendPremultiplied(result, swrFillHeld[f].redBlue, swrFillHeld[f].green, swrFillHeld[f].inverse);
    memo->from = under;
    memo->to = result;
    memo->known = true;
    return result;
}

// Draws what the pass puts on row y of the buffer, whose pixels are at dstline.
// With `filled`, dstline is a copy of the row as it is without the fills held
// over the passes, and each pixel written there also goes to `filled` as the
// fills leave it.
// Only columns clipX0 to clipX1 of the row are written (swrTiledHeldSpan), as if the port ended there.
FORCE_INLINE void swrTiledPassRowClip(const SWTiledPass* pass, int y, uintpixel_t* dstline, SWTiledMemo* memo,
                                      uintpixel_t* filled, int fills, SWFilledMemo* filledMemo, int clipX0, int clipX1)
{
    int fromOrigin = y - pass->originY;
    if (y < pass->minY || y >= pass->maxY || fromOrigin < 0) return;
    int minX = pass->minX > clipX0 ? pass->minX : clipX0, maxX = pass->maxX < clipX1 ? pass->maxX : clipX1;
    if (minX >= maxX) return;
    int copyY = fromOrigin / pass->stepY, row = fromOrigin - copyY * pass->stepY;
    if (copyY >= pass->countY || row >= pass->height) return;
    
    // The stretch of this row of the tile that has anything in it, in columns of the copy.
    int from = (int) pass->bounds[row * 2] - pass->boundsBase, to = (int) pass->bounds[row * 2 + 1] - pass->boundsBase;
    if (from < 0) from = 0;
    if (to > pass->width) to = pass->width;
    if (from >= to) return;
    
    const uintpixel_t* srcline = &pass->texels[row * pass->pitch];
    const uint8_t* covline = pass->coverage != NULL ? &pass->coverage[row * pass->pitch] : NULL;
    // Start at the first copy whose stretch reaches the port: in a wide room most lie to its left.
    int copyX = 0, left = pass->originX;
    if (left + to <= minX) {
        copyX = (minX - to - left) / pass->stepX + 1;
        left += copyX * pass->stepX;
    }
    for (; copyX < pass->countX && left + from < maxX; copyX++, left += pass->stepX)
    {
        int x0 = left + from, x1 = left + to;
        if (x1 <= minX) continue;
        if (x0 < minX) x0 = minX;
        if (x1 > maxX) x1 = maxX;
        if (covline == NULL && pass->alpha > 253) {
            // At full alpha an opaque texel is what swrTiledPixel leaves, whatever was under it, and a
            // transparent one leaves the pixel alone: runs of opaque texels are copied, without reading
            // the row they go over. (Snowdin Town's backdrop, a whole screen of them a frame, cost 21 ms
            // simulated pixel by pixel through the memo.)
            if (pass->solid) {
                memcpy(&dstline[x0], &srcline[x0 - left], (size_t) (x1 - x0) * sizeof(uintpixel_t));
                if (filled != NULL)
                    for (int f = x0; f < x1; f++) filled[f] = swrFilled(filledMemo, fills, dstline[f]);
                continue;
            }
            const uintpixel_t* src = &srcline[x0 - left];
            int x = x0;
            while (x < x1) {
                while (x < x1 && !swrIsOpaque(*src)) { x++; src++; }
                int run = x;
                while (x < x1 && swrIsOpaque(*src)) { x++; src++; }
                if (x == run) continue;
                memcpy(&dstline[run], &srcline[run - left], (size_t) (x - run) * sizeof(uintpixel_t));
                if (filled != NULL)
                    for (int f = run; f < x; f++) filled[f] = swrFilled(filledMemo, fills, dstline[f]);
            }
            continue;
        }
        for (int x = x0; x < x1; x++) {
            const uint8_t* covered = covline != NULL ? &covline[x - left] : NULL;
            if (covered != NULL ? *covered != 0 : swrIsOpaque(srcline[x - left])) {
                uintpixel_t result = swrTiledPixelMemo(memo, dstline[x], srcline[x - left], covered, pass->alpha);
                dstline[x] = result;
                if (filled != NULL) filled[x] = swrFilled(filledMemo, fills, result);
            }
        }
    }
}

FORCE_INLINE void swrTiledPassRow(const SWTiledPass* pass, int y, uintpixel_t* dstline, SWTiledMemo* memo,
                                  uintpixel_t* filled, int fills, SWFilledMemo* filledMemo)
{
    swrTiledPassRowClip(pass, y, dstline, memo, filled, fills, filledMemo, pass->minX, pass->maxX);
}
#endif

// Draws the texture's part (sx, sy, sw, sh) at (firstX, firstY) in the room
// and again every tileW and tileH, countX by countY times. Returns false,
// having drawn nothing, when the draws would not be that simple.
bool swrDrawSpriteTiledRows(SWRenderer* swr, SWTexture* texture, int sx, int sy, int sw, int sh,
                            int firstX, int firstY, int tileW, int tileH, int countX, int countY,
                            uint32_t color, float alphaf)
{
#if PIXEL_SIZE != 16 || !defined SW_HAS_PREMUL_BLEND || defined SW_DITHERED_BLENDING
    (void) swr; (void) texture; (void) sx; (void) sy; (void) sw; (void) sh; (void) firstX; (void) firstY;
    (void) tileW; (void) tileH; (void) countX; (void) countY; (void) color; (void) alphaf;
    return false;
#else
    if (!swrTiledPassSetUp(swr, texture, sx, sy, sw, sh, firstX, firstY, tileW, tileH, countX, countY, color, alphaf, &swrTiledNow)) return false;
    SWTiledMemo memo = { 0 };
    swrDirtyRect(swr, 0, swrTiledNow.minY, swr->width, swrTiledNow.maxY);
    for (int y = swrTiledNow.minY; y < swrTiledNow.maxY; y++)
        swrTiledPassRow(&swrTiledNow, y, &swr->fb[y * swr->fbPitch], &memo, NULL, 0, NULL);
    return true;
#endif
}

// The same draw held back, to be written together with the clear of the
// whole main buffer that is being held (the caller has checked that one is,
// with nothing over it but earlier passes). Returns false, holding nothing,
// when the pass cannot be held: the caller then draws it.
bool swrTiledHold(SWRenderer* swr, SWTexture* texture, int sx, int sy, int sw, int sh,
                  int firstX, int firstY, int tileW, int tileH, int countX, int countY,
                  uint32_t color, float alphaf)
{
    if (UNLIKELY(swr->layerBatchPending)) swrLayerBatchSettle(swr); // gathered layers are older than this draw, which may be held
#if PIXEL_SIZE != 16 || !defined SW_HAS_PREMUL_BLEND || defined SW_DITHERED_BLENDING
    (void) swr; (void) texture; (void) sx; (void) sy; (void) sw; (void) sh; (void) firstX; (void) firstY;
    (void) tileW; (void) tileH; (void) countX; (void) countY; (void) color; (void) alphaf;
    return false;
#else
    if (swr->tiledHeldCount >= SWR_TILED_HELD_MAX || swr->fb != swr->mainFb || swr->fbPitch != swr->mainWidth) return false;
    if (swrFillHeldCount > 0) return false; // it would go under the fills held over the earlier passes
    swrTiledOwedSettle(swr); // owed rows are worked out from the passes about to be replaced
    SWTiledPass* pass = &swrTiledHeld[swr->tiledHeldCount];
    if (!swrTiledPassSetUp(swr, texture, sx, sy, sw, sh, firstX, firstY, tileW, tileH, countX, countY, color, alphaf, pass)) return false;
    pass->ref = NULL;
    if (pass->width > SWR_TILED_OWN_SIDE || pass->height > SWR_TILED_OWN_SIDE) {
        // Too big to copy (a room's backdrop): held as it is in the texture.
        pass->ref = texture;
        swr->tiledHeldCount++;
        return true;
    }
    
    // Its own copy of the tile, rows of `width`, with bounds counted from column 0.
    for (int row = 0; row < pass->height; row++) {
        memcpy(&pass->ownTexels[row * pass->width], &pass->texels[row * pass->pitch], (size_t) pass->width * sizeof(uintpixel_t));
        if (pass->coverage != NULL) memcpy(&pass->ownCoverage[row * pass->width], &pass->coverage[row * pass->pitch], (size_t) pass->width);
        int from = (int) pass->bounds[row * 2] - pass->boundsBase, to = (int) pass->bounds[row * 2 + 1] - pass->boundsBase;
        if (from < 0) from = 0;
        if (to > pass->width) to = pass->width;
        if (to < from) to = from;
        pass->ownBounds[row * 2] = (uint16_t) from;
        pass->ownBounds[row * 2 + 1] = (uint16_t) to;
    }
    pass->texels = pass->ownTexels;
    if (pass->coverage != NULL) pass->coverage = pass->ownCoverage;
    pass->bounds = pass->ownBounds;
    pass->pitch = pass->width;
    pass->boundsBase = 0;
    swr->tiledHeldCount++;
    return true;
#endif
}

// A translucent fill of the whole main buffer that comes straight after the
// held clear and its tiled passes (a battle darkening its background) is held
// with them: read, blend and write of every pixel of the buffer, which on the
// Pocket is memory outside the cache and costs a quarter of a microsecond a
// pixel to read (28 ms for the screen), becomes a blend of each colour the
// rows are being put together from. Returns false, holding nothing, when it
// cannot join; the caller then draws it.
bool swrFillHold(SWRenderer* swr, uintpixel_t pxcolor, int alphaInt)
{
#if PIXEL_SIZE != 16 || !defined SW_HAS_PREMUL_BLEND || defined SW_DITHERED_BLENDING
    (void) swr; (void) pxcolor; (void) alphaInt;
    return false;
#else
    if (swr->tiledHeldCount <= 0 || swrFillHeldCount >= SWR_FILL_HELD_MAX || swr->mainWidth > SWR_HELD_ROW_MAX) return false;
    swrFillHeld[swrFillHeldCount].redBlue = swrSpreadRedBlue(pxcolor) * (uint32_t) alphaInt;
    swrFillHeld[swrFillHeldCount].green = swrGreen(pxcolor) * (uint32_t) alphaInt;
    swrFillHeld[swrFillHeldCount].inverse = (uint32_t) (256 - alphaInt);
    swrFillHeldCount++;
    return true;
#endif
}

void swrFillHeldDrop(void)
{
#if PIXEL_SIZE == 16 && defined SW_HAS_PREMUL_BLEND && !defined SW_DITHERED_BLENDING
    swrFillHeldCount = 0;
#endif
}

bool swrTiledHeldUses(const SWRenderer* swr, const SWTexture* texture)
{
#if PIXEL_SIZE == 16 && defined SW_HAS_PREMUL_BLEND && !defined SW_DITHERED_BLENDING
    for (int p = 0; p < swr->tiledHeldCount; p++)
        if (swrTiledHeld[p].ref == texture) return true;
#else
    (void) swr; (void) texture;
#endif
    return false;
}

// The held clear and its passes worked out a stretch of a row at a time, where
// the caller needs them (swrRunsDrawOverHeld: only where no tile picture is
// solid). Begin, any number of spans, End; End lets the clear and passes go.
#if PIXEL_SIZE == 16 && defined SW_HAS_PREMUL_BLEND && !defined SW_DITHERED_BLENDING
static SWTiledMemo swrSpanMemos[SWR_TILED_HELD_MAX];
#endif

bool swrTiledHeldSpanBegin(SWRenderer* swr)
{
#if PIXEL_SIZE == 16 && defined SW_HAS_PREMUL_BLEND && !defined SW_DITHERED_BLENDING
    if (!swr->clearHeld || swr->tiledHeldCount <= 0 || swrFillHeldCount > 0) return false;
    memset(swrSpanMemos, 0, sizeof(swrSpanMemos));
    return true;
#else
    (void) swr;
    return false;
#endif
}

#if PIXEL_SIZE == 16 && defined SW_HAS_PREMUL_BLEND && !defined SW_DITHERED_BLENDING
// Whether the pass puts an opaque texel on every pixel of columns x0 to x1 of row y,
// so that nothing under it there shows: an opaque copy at full alpha, its copies side by side.
static bool swrTiledPassCovers(const SWTiledPass* pass, int y, int x0, int x1)
{
    if (!pass->solid || pass->alpha <= 253 || pass->coverage != NULL || pass->stepX != pass->width) return false;
    if (y < pass->minY || y >= pass->maxY || x0 < pass->minX || x1 > pass->maxX) return false;
    int fromOrigin = y - pass->originY;
    if (fromOrigin < 0 || fromOrigin / pass->stepY >= pass->countY || fromOrigin % pass->stepY >= pass->height) return false;
    int from = (int) pass->bounds[(fromOrigin % pass->stepY) * 2] - pass->boundsBase;
    int to = (int) pass->bounds[(fromOrigin % pass->stepY) * 2 + 1] - pass->boundsBase;
    if (from > 0 || to < pass->width) return false;
    return x0 >= pass->originX && x1 <= pass->originX + pass->countX * pass->stepX;
}
#endif

void swrTiledHeldSpan(SWRenderer* swr, int y, int x0, int x1)
{
#if PIXEL_SIZE == 16 && defined SW_HAS_PREMUL_BLEND && !defined SW_DITHERED_BLENDING
    uintpixel_t* dstline = &swr->mainFb[y * swr->mainWidth];
    // The clear and the passes under the topmost one that covers the stretch would only be written over.
    int first = swr->tiledHeldCount - 1;
    while (first >= 0 && !swrTiledPassCovers(&swrTiledHeld[first], y, x0, x1)) first--;
    if (first < 0) swrFillPixels(&dstline[x0], (size_t) (x1 - x0), swr->clearHeldColor);
    for (int p = first < 0 ? 0 : first; p < swr->tiledHeldCount; p++)
        swrTiledPassRowClip(&swrTiledHeld[p], y, dstline, &swrSpanMemos[p], NULL, 0, NULL, x0, x1);
#else
    (void) swr; (void) y; (void) x0; (void) x1;
#endif
}

void swrTiledHeldSpanEnd(SWRenderer* swr)
{
    swrDirtyAll(swr);
    swr->tiledHeldCount = 0;
    swr->clearHeld = false;
}

#if PIXEL_SIZE == 16 && defined SW_HAS_PREMUL_BLEND && !defined SW_DITHERED_BLENDING
// Whether every held pass repeats across the whole of each row it touches
// with the same step: copies from the row's left end to its right, none
// clipped by a port narrower than the buffer. A battle's scrolling grid is
// that. Each row is then one stretch of `step` pixels over and over.
#define SWR_TILED_PERIOD_MAX 256
static bool swrTiledHeldRepeats(const SWRenderer* swr, int count, int* step)
{
    int period = swrTiledHeld[0].stepX;
    if (period <= 0 || period > SWR_TILED_PERIOD_MAX || swr->mainWidth > SWR_HELD_ROW_MAX) return false;
    for (int p = 0; p < count; p++) {
        const SWTiledPass* pass = &swrTiledHeld[p];
        if (pass->stepX != period || pass->minX > 0 || pass->maxX < swr->mainWidth) return false;
        if (pass->originX > 0 || pass->originX + pass->countX * period < swr->mainWidth) return false;
    }
    *step = period;
    return true;
}

// Which of the pass's texel rows lands on row y of the buffer, or -1 for none:
// the only thing about y that swrTiledPassPattern's result depends on.
// swrTiledRowIds then names texel rows that put down the same pixels alike.
FORCE_INLINE int swrTiledPassSourceRow(const SWTiledPass* pass, int y)
{
    int fromOrigin = y - pass->originY;
    if (y < pass->minY || y >= pass->maxY || fromOrigin < 0) return -1;
    int copyY = fromOrigin / pass->stepY, row = fromOrigin - copyY * pass->stepY;
    if (copyY >= pass->countY || row >= pass->height) return -1;
    return row;
}

// For each texel row of the pass, the first row that puts down exactly the
// same pixels: the same opaque bounds, texels and coverage between them.
// A grid's tile is mostly the same row of a vertical line over and over.
static void swrTiledRowIds(const SWTiledPass* pass, uint8_t* ids)
{
    uint32_t hashes[SWR_TILED_OWN_SIDE];
    for (int r = 0; r < pass->height; r++) {
        int from = (int) pass->bounds[r * 2], to = (int) pass->bounds[r * 2 + 1];
        uint32_t h = (uint32_t) from * 0x9e3779b9u ^ (uint32_t) to;
        int lo = from - pass->boundsBase < 0 ? 0 : from - pass->boundsBase;
        int hi = to - pass->boundsBase > pass->width ? pass->width : to - pass->boundsBase;
        for (int c = lo; c < hi; c++) {
            h = (h ^ pass->texels[r * pass->pitch + c]) * 16777619u;
            if (pass->coverage != NULL) h = (h ^ pass->coverage[r * pass->pitch + c]) * 16777619u;
        }
        hashes[r] = h;
        ids[r] = (uint8_t) r;
        for (int e = 0; e < r; e++) {
            if (ids[e] != e || hashes[e] != h || pass->bounds[e * 2] != pass->bounds[r * 2] ||
                pass->bounds[e * 2 + 1] != pass->bounds[r * 2 + 1]) continue;
            bool same = hi <= lo || memcmp(&pass->texels[e * pass->pitch + lo], &pass->texels[r * pass->pitch + lo],
                                            (size_t) (hi - lo) * sizeof(uintpixel_t)) == 0;
            if (same && pass->coverage != NULL && hi > lo)
                same = memcmp(&pass->coverage[e * pass->pitch + lo], &pass->coverage[r * pass->pitch + lo], (size_t) (hi - lo)) == 0;
            if (same) { ids[r] = (uint8_t) e; break; }
        }
    }
}

// What the pass puts on row y, into one stretch of the row: `pattern[i]`
// stands for every pixel x of the row with x % period == i. The same pixels
// as swrTiledPassRow, from one copy instead of every copy across the row.
FORCE_INLINE void swrTiledPassPattern(const SWTiledPass* pass, int y, uintpixel_t* pattern, int period, SWTiledMemo* memo)
{
    int fromOrigin = y - pass->originY;
    if (y < pass->minY || y >= pass->maxY || fromOrigin < 0) return;
    int copyY = fromOrigin / pass->stepY, row = fromOrigin - copyY * pass->stepY;
    if (copyY >= pass->countY || row >= pass->height) return;
    int from = (int) pass->bounds[row * 2] - pass->boundsBase, to = (int) pass->bounds[row * 2 + 1] - pass->boundsBase;
    if (from < 0) from = 0;
    if (to > pass->width) to = pass->width;
    
    const uintpixel_t* srcline = &pass->texels[row * pass->pitch];
    const uint8_t* covline = pass->coverage != NULL ? &pass->coverage[row * pass->pitch] : NULL;
    // A copy's column `col` lands on x = originX + copy * period + col.
    int at = (pass->originX + from) % period;
    if (at < 0) at += period;
    for (int col = from; col < to; col++, at = at + 1 == period ? 0 : at + 1) {
        const uint8_t* covered = covline != NULL ? &covline[col] : NULL;
        if (covered != NULL ? *covered != 0 : swrIsOpaque(srcline[col]))
            pattern[at] = swrTiledPixelMemo(memo, pattern[at], srcline[col], covered, pass->alpha);
    }
}
#endif

// Writes rows y0 to y1 of the main buffer: the held clear's colour, the first
// `count` tiled passes held over it and the first `fills` fills held over
// those, a row at a time. With fills, the buffer's row is filled with what they make of the
// clear's colour, and the passes work on a copy of the row without the fills
// (a pass over another reads what is under it), putting each pixel they
// write into the buffer as the fills leave it: per pixel only where a pass
// draws, which for a grid of lines is little of the screen.
//
// When the passes repeat across every row (swrTiledHeldRepeats), as a
// battle's grid does, that per-copy work is most of the cost: on a 320 px
// row a 25 px grid is 13 copies a pass, each a pixel or two, every row. So
// the row is instead worked out for one stretch of `step` pixels, with the
// fills, and the stretch is laid along a row in ordinary memory and copied
// out. Every pixel comes out as the copies would have left it.
#if PIXEL_SIZE == 16 && defined SW_HAS_PREMUL_BLEND && !defined SW_DITHERED_BLENDING
static void swrTiledRowsWrite(SWRenderer* swr, uintpixel_t color, int count, int fills, int y0, int y1)
{
    if (y0 >= y1) return;
    SWTiledMemo memos[SWR_TILED_HELD_MAX] = { 0 };
    int period;
    if (count > 0 && swrTiledHeldRepeats(swr, count, &period)) {
        uintpixel_t pattern[SWR_TILED_PERIOD_MAX], row[SWR_HELD_ROW_MAX];
        SWFilledMemo filledMemo = { 0 };
        int width = swr->mainWidth, first = period < width ? period : width;
        bool laid = false; // row[] holds a row laid out from the stretch now in row[0..first)
        // A row's stretch depends only on which texel row each pass puts on
        // it (the colour and fills are the same for every row): when those are
        // the previous row's, so is the stretch, and row[] is already laid.
        static int noMemo = -1;
        if (noMemo < 0) noMemo = getenv("BS_NO_BG_REUSE") != NULL;
        int lastSource[SWR_TILED_HELD_MAX];
        uint8_t rowIds[SWR_TILED_HELD_MAX][SWR_TILED_OWN_SIDE];
        bool idsKnown = !noMemo;
        for (int p = 0; p < count && idsKnown; p++) {
            if (swrTiledHeld[p].height > SWR_TILED_OWN_SIDE) idsKnown = false;
            else swrTiledRowIds(&swrTiledHeld[p], rowIds[p]);
        }
        for (int y = y0; y < y1; y++) {
            bool same = laid && idsKnown;
            for (int p = 0; p < count; p++) {
                int source = swrTiledPassSourceRow(&swrTiledHeld[p], y);
                if (source >= 0 && idsKnown) source = rowIds[p][source];
                if (!laid || source != lastSource[p]) same = false;
                lastSource[p] = source;
            }
            if (same) {
                memcpy(&swr->mainFb[y * width], row, (size_t) width * sizeof(uintpixel_t));
                continue;
            }
            swrFillPixels(pattern, (size_t) period, color);
            for (int p = 0; p < count; p++) swrTiledPassPattern(&swrTiledHeld[p], y, pattern, period, &memos[p]);
            if (fills > 0)
                for (int i = 0; i < period; i++) pattern[i] = swrFilled(&filledMemo, fills, pattern[i]);
            // Most rows of a grid are the row before again.
            if (!laid || memcmp(row, pattern, (size_t) first * sizeof(uintpixel_t)) != 0) {
                int done = first;
                memcpy(row, pattern, (size_t) done * sizeof(uintpixel_t));
                while (done < width) {
                    int more = done < width - done ? done : width - done;
                    memcpy(&row[done], row, (size_t) more * sizeof(uintpixel_t));
                    done += more;
                }
                laid = true;
            }
            memcpy(&swr->mainFb[y * width], row, (size_t) width * sizeof(uintpixel_t));
        }
        return;
    }
    if (fills == 0) {
        for (int y = y0; y < y1; y++) {
            uintpixel_t* dstline = &swr->mainFb[y * swr->mainWidth];
            swrFillPixels(dstline, (size_t) swr->mainWidth, color);
            for (int p = 0; p < count; p++) swrTiledPassRow(&swrTiledHeld[p], y, dstline, &memos[p], NULL, 0, NULL);
        }
        return;
    }
    uintpixel_t row[SWR_HELD_ROW_MAX]; // swrFillHold has checked that a row fits
    SWFilledMemo filledMemo = { 0 };
    uintpixel_t filledColor = swrFilled(&filledMemo, fills, color);
    for (int y = y0; y < y1; y++) {
        uintpixel_t* dstline = &swr->mainFb[y * swr->mainWidth];
        swrFillPixels(dstline, (size_t) swr->mainWidth, filledColor);
        swrFillPixels(row, (size_t) swr->mainWidth, color);
        for (int p = 0; p < count; p++) swrTiledPassRow(&swrTiledHeld[p], y, row, &memos[p], dstline, fills, &filledMemo);
    }
}

// Rows of the last held background still owed to the main buffer. A battle
// writes its grid over the whole screen and then an opaque panel over the
// bottom third of it. Memory takes every write at the same slow rate, so when
// the last background was covered like that, the rows that were covered are
// left out of this one until something needs them:
//  - an opaque fill across the buffer drops the rows it covers;
//  - a draw that marks any of them (swrDirtyRow, swrDirtyRect), as every draw
//    does before it touches the buffer, has them written first;
//  - so does whatever reads the buffer, the end of the frame included.
// The passes and fills they are worked out from stay in swrTiledHeld and
// swrFillHeld until then. A wrong guess costs nothing but the bookkeeping.
// Until they are written, the tiles in them still hold what was drawn there
// the last time the buffer was used, and keep the marks they have from then.
#define SWR_TILED_OWED_MIN 16 // fewer covered rows are not worth it
static struct {
    int y0, y1;         // the rows owed; y0 == y1: none
    int count, fills;
    uintpixel_t color;
    // The rows the first tall opaque fill after the last background covered, in a buffer of this size.
    int coverY0, coverY1, coverWidth, coverHeight;
    bool watching;      // that fill has not come yet
} swrTiledOwed;
static SWDirtyBuffer swrTiledOwedMark; // stands in for dirtyMark while rows are owed; its height stays 0

static void swrTiledOwedClear(SWRenderer* swr)
{
    swrTiledOwed.y0 = swrTiledOwed.y1 = 0;
    if (swr->dirtyMark == &swrTiledOwedMark) swr->dirtyMark = swr->dirty;
}

// Marks everything but the tiles wholly in rows y0 to y1, about to be owed, which stay as they are.
static void swrTiledOwedMarks(SWRenderer* swr, int y0, int y1)
{
    SWDirtyBuffer* d = swr->dirty;
    if (d == NULL) return;
    bool known = d->known && d->fb == swr->mainFb && d->width == swr->mainWidth && d->height == swr->mainHeight;
    int first = (y0 + (1 << SWR_DIRTY_TILE_H_SHIFT) - 1) >> SWR_DIRTY_TILE_H_SHIFT;
    int end = y1 >= d->height ? SWR_DIRTY_MAX_ROWS : y1 >> SWR_DIRTY_TILE_H_SHIFT;
    for (int r = 0; r < SWR_DIRTY_MAX_ROWS; r++) {
        d->rows[r] = known && r >= first && r < end ? d->rows[r] | d->baseRows[r] : ~0u;
        d->baseRows[r] = 0;
    }
    d->baseValid = false;
    d->tilePicture.count = 0;
}

static void swrTiledOwedWrite(SWRenderer* swr, int y0, int y1)
{
    swrTiledRowsWrite(swr, swrTiledOwed.color, swrTiledOwed.count, swrTiledOwed.fills, y0, y1);
}

void swrTiledOwedSettle(SWRenderer* swr)
{
    if (swrTiledOwed.y0 == swrTiledOwed.y1) return;
    int y0 = swrTiledOwed.y0, y1 = swrTiledOwed.y1;
    swrTiledOwedClear(swr);
    swrDirtyAll(swr);
    swrTiledOwedWrite(swr, y0, y1);
}

void swrTiledOwedDrop(SWRenderer* swr)
{
    if (swrTiledOwed.y0 != swrTiledOwed.y1) swrTiledOwedClear(swr);
}

NOINLINE void swrTiledOwedTouched(SWRenderer* swr, int y0, int y1)
{
    if (y0 < swrTiledOwed.y1 && y1 > swrTiledOwed.y0) swrTiledOwedSettle(swr);
}

// An opaque fill of columns x0 to x1 and rows y0 to y1 is about to be made. Returns whether it covers rows that were owed.
static bool swrTiledOwedFill(SWRenderer* swr, int x0, int y0, int x1, int y1)
{
    bool owed = swrTiledOwed.y0 != swrTiledOwed.y1;
    if (!owed && !swrTiledOwed.watching) return false;
    if (swr->fb != swr->mainFb || swr->fbPitch != swr->mainWidth || swr->blendMode != bm_normal) return false;
    if (x0 > 0 || x1 < swr->mainWidth || swr->portX > 0 || swr->maxX < swr->mainWidth) return false;
    if (y0 < swr->portY) y0 = swr->portY;
    if (y1 > swr->maxY) y1 = swr->maxY;
    if (y0 < 0) y0 = 0;
    if (y1 > swr->mainHeight) y1 = swr->mainHeight;
    if (swrTiledOwed.watching && y1 - y0 >= SWR_TILED_OWED_MIN) {
        swrTiledOwed.watching = false;
        swrTiledOwed.coverY0 = y0;
        swrTiledOwed.coverY1 = y1;
        swrTiledOwed.coverWidth = swr->mainWidth;
        swrTiledOwed.coverHeight = swr->mainHeight;
    }
    int from = swrTiledOwed.y0, to = swrTiledOwed.y1;
    if (!owed || y0 >= to || y1 <= from) return false;
    swrTiledOwedClear(swr);
    swrDirtyRect(swr, 0, from, swr->mainWidth, y0);
    swrTiledOwedWrite(swr, from, y0);
    swrDirtyRect(swr, 0, y1, swr->mainWidth, to);
    swrTiledOwedWrite(swr, y1, to);
    return true;
}
#else
void swrTiledOwedSettle(SWRenderer* swr) { (void) swr; }
void swrTiledOwedDrop(SWRenderer* swr) { (void) swr; }
void swrTiledOwedTouched(SWRenderer* swr, int y0, int y1) { (void) swr; (void) y0; (void) y1; }
static bool swrTiledOwedFill(SWRenderer* swr, int x0, int y0, int x1, int y1)
{
    (void) swr; (void) x0; (void) y0; (void) x1; (void) y1;
    return false;
}
#endif

// Writes the held clear, tiled passes and fills to the main buffer and leaves
// none held, except for rows expected to be covered (see swrTiledOwed).
void swrTiledHeldWrite(SWRenderer* swr, uintpixel_t color)
{
    swrTiledOwedDrop(swr); // everything is written again
#if PIXEL_SIZE != 16 || !defined SW_HAS_PREMUL_BLEND || defined SW_DITHERED_BLENDING
    swrDirtyAll(swr);
    swrFillPixels(swr->mainFb, (size_t) swr->mainWidth * swr->mainHeight, color);
#else
    static int off = -1, check;
    if (off < 0) {
        off = getenv("BS_NO_COVERED_SKIP") != NULL;
        check = getenv("BS_CHECK_COVERED") != NULL;
    }
    int count = swr->tiledHeldCount, fills = swrFillHeldCount, height = swr->mainHeight;
    swr->tiledHeldCount = 0;
    swrFillHeldCount = 0;
    int y0 = 0, y1 = 0;
    if (!off && swrTiledOwed.coverWidth == swr->mainWidth && swrTiledOwed.coverHeight == height) {
        y0 = swrTiledOwed.coverY0;
        y1 = swrTiledOwed.coverY1;
    }
    // A pass that reads its texture (`ref`) cannot wait: the texture may be let go.
    for (int p = 0; p < count; p++)
        if (swrTiledHeld[p].ref != NULL) y0 = y1 = 0;
    swrTiledOwed.coverY0 = swrTiledOwed.coverY1 = 0;
    swrTiledOwed.watching = !off;
    if (y0 == y1) {
        swrDirtyAll(swr);
        swrTiledRowsWrite(swr, color, count, fills, 0, height);
        return;
    }
    if (check) swrDirtyAll(swr);
    else swrTiledOwedMarks(swr, y0, y1);
    swrTiledRowsWrite(swr, color, count, fills, 0, y0);
    swrTiledRowsWrite(swr, color, count, fills, y1, height);
    // BS_CHECK_COVERED=1 (a desktop check): a draw that uses an owed row without saying so shows up as this colour.
    if (check) swrFillPixels(&swr->mainFb[y0 * swr->mainWidth], (size_t) (y1 - y0) * swr->mainWidth, 0xFC1F);
    swrTiledOwed.y0 = y0;
    swrTiledOwed.y1 = y1;
    swrTiledOwed.count = count;
    swrTiledOwed.fills = fills;
    swrTiledOwed.color = color;
    swr->dirtyMark = &swrTiledOwedMark;
#endif
}

#if PIXEL_SIZE == 16 && !defined SW_DITHERED_BLENDING
// BS_NO_VINE_REUSE=1 (desktop) keeps a raster of a long vine only for its
// untinted draws, and makes at most one of them a frame.
static bool swrVineReuseOn(void)
{
    static int off = -1;
    if (off < 0) off = getenv("BS_NO_VINE_REUSE") != NULL;
    return !off;
}

// Keep translated pipe and eye poses separate from stationary vine poses.
enum { SWR_RASTER_SLOTS = 64, SWR_TURNED_SLOTS = 128, SWR_RASTER_CAPACITY = 128,
       SWR_RASTER_BYTES = 192 * 1024, SWR_RASTER_BUILDS = 8,
       SWR_VINE_SLOTS = 12, SWR_VINE_BYTES = 256 * 1024, SWR_VINE_REUSE_SLOTS = 24, SWR_VINE_BUILDS = 16,
       SWR_VINE_MOVE = 8, // the furthest a kept vine is moved, in pixels each way
       SWR_SPEED_VINE_SLOTS = 16, SWR_SPEED_VINE_BUILDS = 2,
       SWR_EYE_SIZE = 40, SWR_EYE_BYTES = 128 * 1024, SWR_EYE_BUILDS = 2,
       SWR_TOTAL_RASTER_BYTES = SWR_RASTER_BYTES + SWR_VINE_BYTES + SWR_EYE_BYTES };
typedef struct {
    int sx, sy, sw, sh, dw, dh;
    float angle, px, py;
    uint32_t tint;
    int screenX, screenY, portX, portY, portW, portH;
} SWRasterKey;
typedef struct {
    SWRasterKey key;
    size_t bytes;
    int count;
    SWRasterSpan spans[];
} SWRotatedRaster;
typedef struct SWRotatedRasterCache {
    SWRotatedRaster* entries[SWR_RASTER_CAPACITY];
    size_t bytes;
    uint32_t frame;
    int first, count, builds;
} SWRotatedRasterCache;

static size_t swrRotatedRasterBytes;

static bool swrFloweyVineAnchor(const SWRenderer* swr, SWRasterKey* key, int x, int y)
{
    enum { margin = 4 };
    if (key->dw != (SWR_VINE_W + 1) / 2 || key->dh != SWR_GROWTH_HEIGHT || key->px != 6.5f || key->py != 5.5f ||
        swr->scaleX != 0.5f || swr->scaleY != 0.5f || swr->portX != 0 || swr->portY != 0 ||
        swr->portW != 320 || swr->portH != 240 || swr->viewX < -2 * margin || swr->viewX > 2 * margin ||
        swr->viewY < -2 * margin || swr->viewY > 2 * margin) return false;
    // Half-grid pivots preserve the sampler's offsets under integer shifts.
    // Cover the pixels a shake can expose, then clip at the actual viewport on replay.
    key->screenX = x + swrFloor(swr->viewX * 0.5f);
    key->screenY = y + swrFloor(swr->viewY * 0.5f);
    key->portX = key->portY = -margin;
    key->portW = 320 + 2 * margin;
    key->portH = 240 + 2 * margin;
    return true;
}

static void swrDropRotatedRaster(SWRotatedRasterCache* cache)
{
    SWRotatedRaster* entry = cache->entries[cache->first];
    cache->bytes -= entry->bytes;
    swrRotatedRasterBytes -= entry->bytes;
    free(entry);
    cache->first = (cache->first + 1) % SWR_RASTER_CAPACITY;
    cache->count--;
}

// A new raster in the cache, to be filled in with its runs and then their pixels. NULL when there is no room for it.
static SWRotatedRaster* swrAddRotatedRaster(SWRotatedRasterCache* cache, const SWRasterKey* key, int spans, int pixels, int slots, size_t limit)
{
    size_t bytes = sizeof(SWRotatedRaster) + spans * sizeof(SWRasterSpan) + pixels * sizeof(uintpixel_t);
    if (pixels > UINT16_MAX || bytes > limit - sizeof(*cache)) return NULL;
    while (cache->count > 0 && (cache->count >= slots || bytes > limit - cache->bytes ||
                                bytes > SWR_TOTAL_RASTER_BYTES - swrRotatedRasterBytes))
        swrDropRotatedRaster(cache);
    SWRotatedRaster* entry = bytes <= SWR_TOTAL_RASTER_BYTES - swrRotatedRasterBytes ? malloc(bytes) : NULL;
    if (entry == NULL) return NULL;
    entry->key = *key;
    entry->bytes = bytes;
    entry->count = spans;
    cache->entries[(cache->first + cache->count++) % SWR_RASTER_CAPACITY] = entry;
    cache->bytes += bytes;
    swrRotatedRasterBytes += bytes;
    return entry;
}

// Draws a sprite in a pose there is no raster for. Where its pixels went is noted down on the way, for one to be made
// from them, unless some of it is off the target and the raster is not for this place alone. OTHER: it drew nothing.
// A raster is kept of the draw's texels in key->tint. A draw in another tint
// (replayTint, a vine's: see swrDrawSpriteRotated) is drawn in key->tint and
// noted, then tinted where it went: the texels are opaque, so this is the
// same as drawing it in that tint.
static SWRasterPath swrDrawNewRaster(SWRenderer* swr, SWRotatedRasterCache* cache, SWTexture* texture, int x, int y,
                                     const SWRasterKey* key, bool stationary, int slots, size_t limit, uintpixel_t replayTint)
{
    enum { MOST_RUNS = 2048 };
    bool flipX = key->dw < 0, flipY = key->dh < 0;
    int w = swrAbs(key->dw), h = swrAbs(key->dh);
    SWTurnedDraw t;
    SWTurnedUse use = swrPrepareTurned(swr, &t, flipX ? x - w : x, flipY ? y - h : y, w, h, texture, key->sx, key->sy, key->sw, key->sh,
                                       flipX, flipY, (uintpixel_t) key->tint, 256, swrSpriteRotation(swr, key->angle),
                                       flipX ? w - key->px : key->px, flipY ? h - key->py : key->py);
    if (use != SWR_TURNED_DRAW) return use == SWR_TURNED_NOTHING ? SWR_RASTER_BUILT : SWR_RASTER_OTHER;
    SWTurnedNote note = { .limit = MOST_RUNS, .x = x, .y = y };
    if (stationary || t.whole) note.spans = (SWRasterSpan*) malloc(MOST_RUNS * sizeof(SWRasterSpan));
    bool retint = (replayTint & 0x7fff) != 0x7fff && replayTint != (uintpixel_t) key->tint;
    if (note.spans == NULL) {
        if (retint) t.tintColor = replayTint;
        if ((t.tintColor & 0x7fff) == 0x7fff) swrDrawTurnedPlain(swr, &t);
        else swrDrawTurnedTinted(swr, &t);
        return SWR_RASTER_BUILT;
    }
    swrDrawTurnedNoting(swr, &t, &note);
    SWRotatedRaster* entry = note.count <= note.limit ? swrAddRotatedRaster(cache, key, note.count, note.pixels, slots, limit) : NULL;
    if (entry != NULL) {
        uintpixel_t* colors = (uintpixel_t*) (entry->spans + entry->count);
        memcpy(entry->spans, note.spans, (size_t) entry->count * sizeof(SWRasterSpan));
        for (int i = 0; i < entry->count; ++i) {
            SWRasterSpan span = entry->spans[i];
            uintpixel_t* dst = swr->fb + (y + span.y) * swr->fbPitch + x + span.x;
            swrCopyPixels(colors + span.offset, dst, span.count);
            if (retint)
                for (int j = 0; j < span.count; ++j) dst[j] = tint(replayTint, dst[j]);
        }
    } else if (retint) {
        // Not kept: the same pixels again, in the tint asked for.
        t.tintColor = replayTint;
        swrDrawTurnedTinted(swr, &t);
    }
    free(note.spans);
    return SWR_RASTER_BUILT;
}

// The raster of Speed's fully grown vine.
static SWRotatedRaster* swrBuildVineRaster(SWRenderer* swr, SWRotatedRasterCache* cache, SWTexture* texture, const SWRasterKey* key)
{
    SWRotatedCapture raster = {0};
    int x = key->screenX, y = key->screenY;
    if (key->portX >= 0) {
        // Keep the real viewport and coordinates for the long vine's sampler.
        swrDrawSpriteRotatedInternal(&swr->base, x, y, key->dw, key->dh, texture,
                                     key->sx, key->sy, key->sw, key->sh,
                                     (uintpixel_t) key->tint, 256, key->angle, key->px, key->py, &raster,
                                     key->dw == (SWR_VINE_W + 1) / 2 && key->dh == SWR_GROWTH_HEIGHT && key->py == 5.5f);
    } else {
        // The negative clip starts mark a vine captured with a shake margin.
        SWRenderer scratch = {0};
        scratch.blendMode = bm_normal;
        scratch.portX = key->portX;
        scratch.portY = key->portY;
        scratch.portW = key->portW;
        scratch.portH = key->portH;
        scratch.maxX = scratch.portX + scratch.portW;
        scratch.maxY = scratch.portY + scratch.portH;
        swrDrawSpriteRotatedInternal(&scratch.base, x, y, key->dw, key->dh, texture,
                                     key->sx, key->sy, key->sw, key->sh,
                                     (uintpixel_t) key->tint, 256, key->angle, key->px, key->py, &raster, true);
    }
    if (raster.pixels == NULL) return NULL;
    raster.x -= x;
    raster.y -= y;

    int spans = 0, opaque = 0;
    for (int row = 0; row < raster.height; ++row) {
        bool inside = false;
        int from = raster.bounds[2 * row], to = raster.bounds[2 * row + 1];
        for (int col = from; col < to; ++col) {
            bool covered = swrIsOpaque(raster.pixels[row * raster.width + col]);
            spans += covered && !inside;
            opaque += covered;
            inside = covered;
        }
    }
    SWRotatedRaster* entry = swrAddRotatedRaster(cache, key, spans, opaque, SWR_SPEED_VINE_SLOTS, SWR_VINE_BYTES);
    if (entry != NULL) {
        uintpixel_t* colors = (uintpixel_t*) (entry->spans + spans);
        int index = 0, offset = 0;
        for (int row = 0; row < raster.height; ++row) {
            const uintpixel_t* line = raster.pixels + row * raster.width;
            int from = raster.bounds[2 * row], to = raster.bounds[2 * row + 1];
            for (int col = from; col < to; ) {
                if (!swrIsOpaque(line[col])) { ++col; continue; }
                int first = col++;
                while (col < to && swrIsOpaque(line[col])) ++col;
                int length = col - first;
                entry->spans[index++] = (SWRasterSpan) { first + raster.x, row + raster.y, length, offset };
                memcpy(colors + offset, line + first, (size_t) length * sizeof(*colors));
                offset += length;
            }
        }
    }
    free(raster.pixels);
    return entry;
}

// A raster kept of a long vine holds only what was in the viewport when it was made. Moved a few pixels (Flowey's
// room shakes as his vines stop), it lacks what comes in at the edges: those rows and columns are drawn here.
static void swrDrawMovedVineEdges(SWRenderer* swr, SWTexture* texture, int x, int y, const SWRasterKey* key,
                                  int movedX, int movedY, uintpixel_t color, int opacity)
{
    int portX = swr->portX, portY = swr->portY, portW = swr->portW, portH = swr->portH, maxX = swr->maxX, maxY = swr->maxY;
    int rows = swrMin(swrAbs(movedY), portH), cols = swrMin(swrAbs(movedX), portW);
    for (int side = 0; side < 2; ++side) {
        if ((side == 0 ? rows : cols) == 0 || (side == 1 && rows == portH)) continue;
        if (side == 0) {
            swr->portX = portX; swr->portW = portW;
            swr->portY = movedY > 0 ? portY : portY + portH - rows; swr->portH = rows;
        } else {
            swr->portX = movedX > 0 ? portX : portX + portW - cols; swr->portW = cols;
            swr->portY = movedY > 0 ? portY + rows : portY; swr->portH = portH - rows;
        }
        swr->maxX = swr->portX + swr->portW;
        swr->maxY = swr->portY + swr->portH;
        swrDrawSpriteRotatedInternal(&swr->base, x, y, key->dw, key->dh, texture, key->sx, key->sy, key->sw, key->sh,
                                     color, opacity, key->angle, key->px, key->py, NULL, false);
    }
    swr->portX = portX; swr->portY = portY; swr->portW = portW; swr->portH = portH;
    swr->maxX = maxX; swr->maxY = maxY;
}

// `count` opaque pixels, tinted and blended, as swrDrawTurnedRows does it for SWR_TURNED_BLENDED.
static void swrBlendRasterSpan(uintpixel_t* dst, const uintpixel_t* src, int count, uintpixel_t tintColor, uint32_t alpha)
{
    uint32_t last = 0; // the texel and the pixel under it that gave `color`; no opaque texel is 0
    uintpixel_t color = 0;
    for (const uintpixel_t* end = src + count; src != end; src++, dst++) {
        uint32_t both = (uint32_t) *src << 16 | *dst;
        if (UNLIKELY(both != last)) {
            uint32_t over = tint(tintColor, *src);
            last = both;
            color = swrBlendPremultiplied((uintpixel_t) both, swrSpreadRedBlue(over) * alpha, swrGreen(over) * alpha, 256 - alpha);
        }
        *dst = color;
    }
}

// Below an `opacity` of 254 it only draws from a raster there is already: nothing is made for a sprite that fades.
static SWRasterPath swrDrawRotatedRaster(SWRenderer* swr, SWTexture* texture, int x, int y,
                                         const SWRasterKey* key, bool stationary, bool speedVine, bool turned,
                                         uintpixel_t replayTint, int opacity)
{
    if (x < -4096 || x > 4096 || y < -4096 || y > 4096 || !isfinite(key->angle)) return SWR_RASTER_OTHER;
    // With a half-grid pivot and bounded integer positions, translating the
    // draw preserves the inverse sampler's pixel-center offsets exactly.
    if (!stationary && (key->dw == 0 || key->dw < -64 || key->dw > 64 ||
                        key->dh == 0 || key->dh < -64 || key->dh > 64)) return SWR_RASTER_OTHER;
    int w = swrAbs(key->dw), h = swrAbs(key->dh);
    if (!(key->px >= 0.0f && key->px <= w && key->py >= 0.0f && key->py <= h) ||
        (!stationary && (key->px * 2 != (int) (key->px * 2) || key->py * 2 != (int) (key->py * 2)))) return SWR_RASTER_PIVOT;
    bool eye = key->sw == SWR_EYE_SIZE;
    SWRotatedRasterCache** slot = stationary ? &texture->stationaryRasters :
                                eye ? &texture->eyeRasters : &texture->rotatedRasters;
    SWRotatedRasterCache* cache = *slot;
    if (cache == NULL) {
        if (opacity <= 253) return SWR_RASTER_OTHER;
        if (sizeof(*cache) > SWR_TOTAL_RASTER_BYTES - swrRotatedRasterBytes) return SWR_RASTER_OTHER;
        cache = calloc(1, sizeof(*cache));
        if (cache == NULL) return SWR_RASTER_OTHER;
        *slot = cache;
        cache->bytes = sizeof(*cache);
        swrRotatedRasterBytes += sizeof(*cache);
    }
    const SWRotatedRaster* entry = NULL;
    // Whole pixels from a half-grid pivot, as above: a stopped vine's raster serves it a few pixels away too.
    bool movable = stationary && !speedVine && swrVineReuseOn() &&
                   key->px * 2 == (int) (key->px * 2) && key->py * 2 == (int) (key->py * 2);
    int movedX = 0, movedY = 0;
    for (int i = 0; i < cache->count; ++i) {
        const SWRotatedRaster* have = cache->entries[(cache->first + i) % SWR_RASTER_CAPACITY];
        if (memcmp(&have->key.angle, &key->angle, sizeof(key->angle)) != 0) continue;
        if (memcmp(&have->key, key, sizeof(*key)) == 0) {
            entry = have;
            movedX = movedY = 0;
            break;
        }
        if (!movable || entry != NULL) continue;
        SWRasterKey placed = *key;
        placed.screenX = have->key.screenX;
        placed.screenY = have->key.screenY;
        if (memcmp(&have->key, &placed, sizeof(placed)) != 0) continue;
        int awayX = x - placed.screenX, awayY = y - placed.screenY;
        if (swrAbs(awayX) > SWR_VINE_MOVE || swrAbs(awayY) > SWR_VINE_MOVE) continue;
        entry = have; // unless there is one of this very place
        movedX = awayX;
        movedY = awayY;
    }
    SWRasterPath path = SWR_RASTER_WARM;
    if (entry == NULL) {
        if (opacity <= 253) return SWR_RASTER_OTHER;
        if (cache->frame != swr->frameCounter) {
            cache->frame = swr->frameCounter;
            cache->builds = 0;
        }
        // Making a vine's raster costs little more than drawing it: Flowey's
        // vines stop up to fifteen at a time, and each is then drawn for many frames.
        int buildLimit = speedVine ? SWR_SPEED_VINE_BUILDS : stationary ? (swrVineReuseOn() ? SWR_VINE_BUILDS : 1) :
                         eye ? SWR_EYE_BUILDS : SWR_RASTER_BUILDS;
        if (cache->builds >= buildLimit) return SWR_RASTER_OTHER;
        cache->builds++;
        SwrMadeMark made = swrMadeBegin();
        if (!speedVine) {
            path = swrDrawNewRaster(swr, cache, texture, x, y, key, stationary,
                                    stationary ? (swrVineReuseOn() ? SWR_VINE_REUSE_SLOTS : SWR_VINE_SLOTS) :
                                    turned ? SWR_TURNED_SLOTS : SWR_RASTER_SLOTS,
                                    stationary ? SWR_VINE_BYTES : eye ? SWR_EYE_BYTES : SWR_RASTER_BYTES, replayTint);
            swrMadeEnd(made, SWR_MADE_RASTER);
            return path;
        }
        entry = swrBuildVineRaster(swr, cache, texture, key);
        swrMadeEnd(made, SWR_MADE_RASTER);
        if (entry == NULL) return SWR_RASTER_OTHER;
        path = SWR_RASTER_BUILT;
    }
    int right = swr->portX + swr->portW, bottom = swr->portY + swr->portH;
    const uintpixel_t* colors = (const uintpixel_t*) (entry->spans + entry->count);
    bool tinted = (replayTint & 0x7fff) != 0x7fff;
    for (int i = 0; i < entry->count; ++i) {
        SWRasterSpan span = entry->spans[i];
        int row = y + span.y;
        if (row < swr->portY || row >= bottom) continue;
        int col = x + span.x;
        int first = swrMax(col, swr->portX), last = swrMin(col + span.count, right);
        if (first >= last) continue;
        swrDirtyRow(swr, row, first, last);
        uintpixel_t* dst = swr->fb + row * swr->fbPitch + first;
        const uintpixel_t* src = colors + span.offset + first - col;
        int count = last - first;
        if (opacity <= 253) {
            swrBlendRasterSpan(dst, src, count, replayTint, (uint32_t) opacity);
        } else if (tinted) {
            for (int i = 0; i < count; ++i) dst[i] = tint(replayTint, src[i]);
        } else {
            swrCopyPixels(dst, src, count);
        }
    }
    if (movedX != 0 || movedY != 0) swrDrawMovedVineEdges(swr, texture, x, y, key, movedX, movedY, replayTint, opacity);
    return path;
}

static void swrFreeRasterCache(SWRotatedRasterCache** slot)
{
    SWRotatedRasterCache* cache = *slot;
    if (cache == NULL) return;
    while (cache->count > 0) swrDropRotatedRaster(cache);
    swrRotatedRasterBytes -= sizeof(*cache);
    free(cache);
    *slot = NULL;
}
#endif

void swrFreeRotatedRasters(SWTexture* texture)
{
#if PIXEL_SIZE == 16 && !defined SW_DITHERED_BLENDING
    swrFreeRasterCache(&texture->rotatedRasters);
    swrFreeRasterCache(&texture->stationaryRasters);
    swrFreeRasterCache(&texture->eyeRasters);
    free(texture->vineGrowthRows);
    texture->vineGrowthRows = NULL;
    swrFreeOutlines(texture);
#else
    (void) texture;
#endif
}

#ifdef SW_HAS_PREMUL_BLEND
typedef struct SWFloweyArtRows {
    int sx, sy, sw, sh, width, height, kind;
    SWBoxRow rows[];
} SWFloweyArtRows;

static uintpixel_t swrFloweyArtBlock(const SWTexture* texture, int sx, int sy, int w, int h)
{
    const uintpixel_t* row = texture->buffer + sy * texture->width + sx;
    const uintpixel_t* next = row + (h > 1 ? texture->width : 0);
    uintpixel_t color = 0;
    return swrAverageBox(row[0], w > 1 ? row[1] : 0,
                         h > 1 ? next[0] : 0, w > 1 && h > 1 ? next[1] : 0, &color) ? color : 0;
}

static bool swrFloweyArtStart(int sx, int sy, int sw, int sh, int kind, SWFloweyArtWork* work)
{
    bool screen = kind == SWR_FLOWEY_ART_SCREEN;
    int width = screen ? 65 : (sw + 1) / 2;
    int height = screen ? sh : (sh + 1) / 2;
    size_t pixels = (size_t) width * height;
    SWFloweyArtRows* art = malloc(sizeof(*art) + height * sizeof(SWBoxRow) +
                                  pixels * sizeof(uintpixel_t) * (kind == SWR_FLOWEY_ART_ARM ? 2 : 1));
    memset(work, 0, sizeof(*work));
    work->art = art;
    if (art == NULL) return false;
    *art = (SWFloweyArtRows) { sx, sy, sw, sh, width, height, kind };
    return true;
}

// The next rows of the art, up to `rows` of them (an even number). True once it has them all: it is then the texture's.
static bool swrFloweyArtMore(SWTexture* texture, SWFloweyArtWork* work, int rows)
{
    SWFloweyArtRows* art = work->art;
    int sx = art->sx, sy = art->sy, sw = art->sw, sh = art->sh, width = art->width, height = art->height;
    size_t pixels = (size_t) width * height;
    uintpixel_t* colors = (uintpixel_t*) (art->rows + height);
    int from = work->row, to = rows < height - from ? from + rows : height;
    if (art->kind == SWR_FLOWEY_ART_SCREEN) {
        // The old TV animation retains its current frame and palette. Only
        // the little horizontal stretch is fixed so each row can be copied.
        int xstep = (sw << 14) / width;
        for (int y = from; y < to; ++y) {
            const uintpixel_t* source = texture->buffer + (sy + y) * texture->width + sx;
            for (int x = 0; x < width; ++x)
                colors[y * width + x] = source[(x * xstep) >> 14];
        }
    } else {
        // Share one color over each 2x2 block on screen, with a separate
        // coverage test for each pixel to retain the claws and TV aperture.
        for (int y = from; y < to; y += 2) {
            for (int x = 0; x < width; x += 2) {
                int cols = swrMin(2, width - x), lines = swrMin(2, height - y);
                uintpixel_t blocks[4] = {0}, shade = 0;
                for (int j = 0; j < lines; ++j)
                    for (int i = 0; i < cols; ++i) {
                        int u = 2 * (x + i), v = 2 * (y + j);
                        blocks[2 * j + i] = swrFloweyArtBlock(texture, sx + u, sy + v, sw - u, sh - v);
                    }
                swrAverageBox(blocks[0], blocks[1], blocks[2], blocks[3], &shade);
                for (int j = 0; j < lines; ++j)
                    for (int i = 0; i < cols; ++i)
                        colors[(y + j) * width + x + i] = blocks[2 * j + i] ? shade : 0;
            }
        }
    }
    for (int y = from; y < to; ++y) {
        const uintpixel_t* row = colors + y * width;
        int first = width, end = 0, start = 0, solidFrom = 0, solidTo = 0;
        for (int x = 0; x < width; ++x) {
            if (!swrIsOpaque(row[x])) {
                start = x + 1;
                continue;
            }
            if (first == width) first = x;
            end = x + 1;
            if (end - start > solidTo - solidFrom) {
                solidFrom = start;
                solidTo = end;
            }
        }
        art->rows[y] = (SWBoxRow) { first, end, solidFrom, solidTo };
        if (art->kind == SWR_FLOWEY_ART_ARM)
            for (int x = 0; x < width; ++x)
                colors[pixels + y * width + x] = row[width - x - 1];
    }
    work->row = to;
    if (to < height) return false;
    texture->floweyArtRows = art;
    work->art = NULL;
    return true;
}

static const SWFloweyArtRows* swrFloweyArtRows(SWTexture* texture, int sx, int sy, int sw, int sh, int kind)
{
    const SWFloweyArtRows* art = texture->floweyArtRows;
    if (art != NULL)
        return art->sx == sx && art->sy == sy && art->sw == sw && art->sh == sh && art->kind == kind ? art : NULL;
    SWFloweyArtWork work;
    if (!swrFloweyArtStart(sx, sy, sw, sh, kind, &work)) return NULL;
    SwrMadeMark made = swrMadeBegin();
    swrFloweyArtMore(texture, &work, INT_MAX);
    swrMadeEnd(made, SWR_MADE_ART);
    return texture->floweyArtRows;
}
#endif

// Ahead of a draw (SWRenderer_floweyAheadRun): what swrDrawFloweyArt would make of the texture at its first draw, and
// only where that draw would make it, up to `rows` rows a call (an even number). `work` is all zero before the first.
SwrAheadResult swrMakeFloweyArtRows(SWTexture* texture, int sx, int sy, int sw, int sh, int kind, SWFloweyArtWork* work, int rows)
{
#ifdef SW_HAS_PREMUL_BLEND
    if (!texture->immutable || sx < 0 || sx > 1 || sy < 0 || sy > 1 ||
        sw <= 0 || sw > 171 || sh <= 0 || sh > 275 ||
        texture->width < sx + sw || texture->width > sx + sw + 1 ||
        texture->height < sy + sh || texture->height > sy + sh + 1) return SWR_AHEAD_CANNOT;
    if (work->art == NULL && !swrFloweyArtStart(sx, sy, sw, sh, kind, work)) return SWR_AHEAD_CANNOT;
    return swrFloweyArtMore(texture, work, rows) ? SWR_AHEAD_MADE : SWR_AHEAD_MORE;
#else
    (void) texture; (void) sx; (void) sy; (void) sw; (void) sh; (void) kind; (void) work; (void) rows;
    return SWR_AHEAD_CANNOT;
#endif
}

// What swrMakeFloweyArtRows made, while nothing has drawn by it. True if it was freed.
bool swrForgetFloweyArtRows(SWTexture* texture)
{
    if (texture->floweyArtRows == NULL) return false;
    free(texture->floweyArtRows);
    texture->floweyArtRows = NULL;
    return true;
}

// The half-size copy a Speed draw would make of an immutable texture (see swrHalfTexture), made ahead of the draw, up to
// `rows` rows a call. `work` is all zero before the first; one given up is freed by free(work->half).
SwrAheadResult swrMakeHalfTexture(SWTexture* texture, SWHalfWork* work, int rows)
{
#if PIXEL_SIZE == 16
    if (!texture->immutable || (work->half == NULL && !swrHalfStart(texture, work))) return SWR_AHEAD_CANNOT;
    return swrHalfRows(texture, work, rows) ? SWR_AHEAD_MADE : SWR_AHEAD_MORE;
#else
    (void) texture; (void) work; (void) rows;
    return SWR_AHEAD_CANNOT;
#endif
}

// The half-size copy, while nothing has drawn from it (nothing derived from it is kept). True if it was freed.
bool swrForgetHalfTexture(SWTexture* texture)
{
    if (texture->halfBuffer == NULL || texture->halfSpans != NULL) return false;
    free(texture->halfBuffer); // with its row bounds and coverage
    texture->halfBuffer = NULL;
    texture->halfSolid = 0;
    texture->halfRowBounds = NULL;
    texture->halfFullBounds = NULL;
    texture->halfCoverage = NULL;
    return true;
}

enum { SWR_FLOWEY_PIPE_WIDTH = 190, SWR_FLOWEY_PIPE_HEIGHT = 181 };

SWTexture* swrNewFloweyPipeBackdrop(const SWTexture* pipe, int sx, int sy)
{
#ifdef SW_HAS_PREMUL_BLEND
    // Leave transparent rows under the coils so the composite stays within
    // the sparse-run cache's half-coverage limit.
    enum { WIDTH = SWR_FLOWEY_BACKDROP_WIDTH, HEIGHT = SWR_FLOWEY_BACKDROP_HEIGHT,
           PIPE_WIDTH = SWR_FLOWEY_PIPE_WIDTH, PIPE_HEIGHT = SWR_FLOWEY_PIPE_HEIGHT };
    if (sx < 0 || sy < 0 || sx + PIPE_WIDTH > pipe->width || sy + PIPE_HEIGHT > pipe->height)
        return NULL;
    SWTexture* art = calloc(1, sizeof(*art));
    if (art == NULL) return NULL;
    art->buffer = calloc(WIDTH * HEIGHT, sizeof(*art->buffer));
    if (art->buffer == NULL) {
        free(art);
        return NULL;
    }
    art->width = WIDTH;
    art->height = HEIGHT;
    art->immutable = true;
    return art;
#else
    (void) pipe; (void) sx; (void) sy;
    return NULL;
#endif
}

void swrAddFloweyPipeBackdropLayer(SWTexture* art, const SWTexture* pipe, int sx, int sy, int layer, int from, int to)
{
#ifdef SW_HAS_PREMUL_BLEND
    enum { WIDTH = SWR_FLOWEY_BACKDROP_WIDTH, PIPE_WIDTH = SWR_FLOWEY_PIPE_WIDTH, PIPE_HEIGHT = SWR_FLOWEY_PIPE_HEIGHT };
    // The six ordinary back-pipe draws in a neutral pose, at 320x240.
    // Leave the gaps transparent so the held-clear path can retain the base.
    static const int left[] = { 200, 210, 229, 15, 5, -14 };
    static const int top[] = { -10, -5, 0, -13, -8, -3 };
    if (layer < 0 || layer >= SWR_FLOWEY_BACKDROP_PIPE_LAYERS) return;
    int brightness = layer == 2 || layer == 5 ? 2 : 1;
    for (int y = swrMax(0, top[layer] + from); y < top[layer] + swrMin(to, (PIPE_HEIGHT + 1) / 2); ++y) {
        int v = 2 * (y - top[layer]);
        for (int x = swrMax(0, left[layer]); x < swrMin(WIDTH, left[layer] + PIPE_WIDTH / 2); ++x) {
            int col = x - left[layer];
            int u = 2 * (layer < 3 ? col : PIPE_WIDTH / 2 - 1 - col);
            uintpixel_t color = swrFloweyArtBlock(pipe, sx + u, sy + v, PIPE_WIDTH - u, PIPE_HEIGHT - v);
            if (!swrIsOpaque(color)) continue;
            int gray = (((color >> 10) & 31) + 2 * ((color >> 5) & 31) + (color & 31)) / 4;
            int shade = 2 + gray / 4 * brightness;
            art->buffer[y * WIDTH + x] = (uintpixel_t) (0x8000 | (shade << 10) | (shade << 5) | shade);
        }
    }
#else
    (void) art; (void) pipe; (void) sx; (void) sy; (void) layer; (void) from; (void) to;
#endif
}

SWTexture* swrMakeFloweyPipeBackdrop(const SWTexture* pipe, int sx, int sy)
{
    SWTexture* art = swrNewFloweyPipeBackdrop(pipe, sx, sy);
    for (int layer = 0; art != NULL && layer < SWR_FLOWEY_BACKDROP_PIPE_LAYERS; ++layer)
        swrAddFloweyPipeBackdropLayer(art, pipe, sx, sy, layer, 0, SWR_FLOWEY_PIPE_ROWS);
    return art;
}

void swrAddFloweyBackdropVines(SWTexture* art, const SWTexture* vine, int sx, int sy,
                               const TexturePageItem* item, unsigned layer)
{
    for (int side = 0; side < 2; ++side) swrAddFloweyBackdropVineSide(art, vine, sx, sy, item, layer, side, 0, INT_MAX);
}

void swrAddFloweyBackdropVineSide(SWTexture* art, const SWTexture* vine, int sx, int sy,
                                  const TexturePageItem* item, unsigned layer, int side, int from, int to)
{
#ifdef SW_HAS_PREMUL_BLEND
    // Back to front, using each stock layer's neutral pose at 320x240.
    static const struct { int w, h, trimX, trimY, left, right, top; } poses[SWR_FLOWEY_BACKDROP_VINE_LAYERS] = {
        { 298, 131, 2, 14, -44, 227, 95 },
        { 298, 102, 2, 12, -64, 207, 94 },
        { 297, 150, 3,  0, -55, 217, 88 },
    };
    if (layer >= SWR_FLOWEY_BACKDROP_VINE_LAYERS) return;
    int sw = poses[layer].w, sh = poses[layer].h;
    if (item->sourceWidth != sw || item->sourceHeight != sh || item->targetWidth != sw || item->targetHeight != sh ||
        item->targetX != poses[layer].trimX || item->targetY != poses[layer].trimY ||
        sx < 0 || sy < 0 || sx + sw > vine->width || sy + sh > vine->height) return;
    int width = (sw + 1) / 2, top = poses[layer].top;
    int height = swrMin((sh + 1) / 2, art->height - top);
    int left = side == 0 ? poses[layer].left : poses[layer].right;
    for (int row = from; row < swrMin(to, height); ++row) {
        int v = 2 * row;
        uintpixel_t* dst = art->buffer + (top + row) * art->width;
        for (int x = swrMax(0, left); x < swrMin(art->width, left + width); ++x) {
            int col = x - left;
            int u = 2 * (side == 0 ? width - 1 - col : col);
            uintpixel_t color = swrFloweyArtBlock(vine, sx + u, sy + v, sw - u, sh - v);
            // Keep the pipes where the two decorations meet. Half-bright
            // vines sit behind all of the live sprites and warning cues.
            if (swrIsOpaque(color) && (top + row >= 91 || !swrIsOpaque(dst[x])))
                dst[x] = 0x8000u | ((color & 0x7bdeu) >> 1);
        }
    }
#else
    (void) art; (void) vine; (void) sx; (void) sy; (void) item; (void) layer; (void) side; (void) from; (void) to;
#endif
}

void swrAddFloweyBackdropPipeSegments(SWTexture* art, SWTexture* pipe, int sx, int sy, int from, int to)
{
#ifdef SW_HAS_PREMUL_BLEND
    enum { SOURCE_W = 45, SOURCE_H = 31, STAMP_W = 17, STAMP_H = 11, PIVOT_X = 8, PIVOT_Y = 6 };
    if (sx < 0 || sy < 0 || sx + SOURCE_W > pipe->width || sy + SOURCE_H > pipe->height) return;
    // Sample the left coils from the stock vine phase at 320x240 and mirror
    // them for the right. Smaller stamps keep the scenery away from cues.
    static const struct { int16_t x, y, angle; } stamps[] = {
        { 144, 30, 50 }, { 144, 17, 90 }, { 135, 7, 130 }, { 121, 5, 170 },
        { 108, 12, 210 }, { 101, 25, 250 }, { 103, 39, 290 }, { 115, 48, 330 },
    };
    SWRenderer bake = {0};
    bake.portW = bake.maxX = art->width;
    bake.portH = bake.maxY = art->height;
    bake.blendMode = bm_normal;
    uintpixel_t tintColor = swrConvertPixel(0x777777);
    _Static_assert(2 * sizeof(stamps) / sizeof(stamps[0]) == SWR_FLOWEY_SEGMENT_STAMPS, "one for each side");
    for (int i = from / 2; i < to / 2; ++i) {
        for (int side = 0; side < 2; ++side) {
            int direction = side == 0 ? 1 : -1;
            int x = side == 0 ? stamps[i].x : 321 - stamps[i].x;
            SWRotatedCapture stamp = {0};
            swrDrawSpriteRotatedInternal(&bake.base, x - direction * PIVOT_X, stamps[i].y - PIVOT_Y,
                                         direction * STAMP_W, STAMP_H, pipe, sx, sy, SOURCE_W, SOURCE_H,
                                         tintColor, 256, direction * stamps[i].angle, PIVOT_X, PIVOT_Y, &stamp, false);
            for (int row = 0; row < stamp.height; ++row) {
                const uintpixel_t* src = stamp.pixels + row * stamp.width;
                uintpixel_t* dst = art->buffer + (stamp.y + row) * art->width + stamp.x;
                for (int col = 0; col < stamp.width; ++col)
                    if (swrIsOpaque(src[col]) && !swrIsOpaque(dst[col])) dst[col] = src[col];
            }
            free(stamp.pixels);
        }
    }
#else
    (void) art; (void) pipe; (void) sx; (void) sy; (void) from; (void) to;
#endif
}

void swrAddFloweyEyePipes(SWTexture* art, SWTexture* pipe, int sx, int sy, int from, int to)
{
#ifdef SW_HAS_PREMUL_BLEND
    enum { SOURCE_W = 45, SOURCE_H = 31 };
    if (sx < 0 || sy < 0 || sx + SOURCE_W > pipe->width || sy + SOURCE_H > pipe->height) return;

    // Bake the lower eye pipes from a stock 320x240 pose behind the
    // foreground sprites, especially the attack warning lines.
    static const struct { int16_t x, y, angle; } stamps[] = {
        { 105, 84, 30 }, { 98, 90, 50 }, { 94, 98, 70 }, { 92, 106, 90 },
        { 94, 114, 110 }, { 99, 121, 130 }, { 106, 125, 150 }, { 115, 127, 170 },
        { 124, 127, 190 }, { 132, 124, 210 },
    };
    SWRenderer bake = {0};
    bake.fb = art->buffer;
    bake.fbPitch = bake.portW = bake.maxX = art->width;
    bake.portH = bake.maxY = art->height;
    bake.blendMode = bm_normal;
    uintpixel_t tintColor = swrConvertPixel(0x808080);
    enum { SIDE = sizeof(stamps) / sizeof(stamps[0]) };
    _Static_assert(2 * SIDE == SWR_FLOWEY_EYE_STAMPS, "one for each side");
    for (int at = from; at < to; ++at) {
        int side = at / SIDE, i = at % SIDE;
        int x = side == 0 ? stamps[i].x : 300 - stamps[i].x;
        int angle = side == 0 ? stamps[i].angle : 180 - stamps[i].angle;
        swrDrawSpriteRotatedInternal(&bake.base, x, stamps[i].y, 23, 16,
                                     pipe, sx, sy, SOURCE_W, SOURCE_H, tintColor, 256, angle, 10.5f, 8.0f, NULL, false);
    }
#else
    (void) art; (void) pipe; (void) sx; (void) sy; (void) from; (void) to;
#endif
}

// The stalks' eye pipes: the empty picture, then its stamps [from, to) in order.
enum { SWR_STALK_EYES_LEFT = 60, SWR_STALK_EYES_TOP = 29 };

SWTexture* swrNewFloweyStalkEyePipes(const SWTexture* pipe, int sx, int sy)
{
#ifdef SW_HAS_PREMUL_BLEND
    enum { WIDTH = 200, HEIGHT = SWR_FLOWEY_STALK_EYES_HEIGHT, SOURCE_W = 45, SOURCE_H = 31 };
    if (sx < 0 || sy < 0 || sx + SOURCE_W > pipe->width || sy + SOURCE_H > pipe->height) return NULL;
    SWTexture* art = calloc(1, sizeof(*art));
    if (art == NULL) return NULL;
    art->buffer = calloc(WIDTH * HEIGHT, sizeof(*art->buffer));
    if (art->buffer == NULL) {
        free(art);
        return NULL;
    }
    art->width = WIDTH;
    art->height = HEIGHT;
    art->originX = SWR_STALK_EYES_LEFT;
    art->originY = SWR_STALK_EYES_TOP;
    art->immutable = true;
    return art;
#else
    (void) pipe; (void) sx; (void) sy;
    return NULL;
#endif
}

void swrAddFloweyStalkEyePipes(SWTexture* art, SWTexture* pipe, int sx, int sy, int from, int to)
{
#ifdef SW_HAS_PREMUL_BLEND
    enum { SOURCE_W = 45, SOURCE_H = 31 };
    // Stock side-stalk surrounds in a held 320x240 pose. The crop stays
    // above the vine warning lines. Mirror the texture and angle for the right.
    static const struct { int16_t x, y, angle; } stamps[] = {
        { 140, 68, 30 }, { 127, 75, 18 }, { 113, 81, 6 }, { 99, 82, -6 },
        { 87, 80, -18 }, { 78, 74, -30 }, { 73, 66, -70 }, { 73, 57, -90 },
        { 77, 49, -126 }, { 86, 44, -148 }, { 97, 43, -170 },
        { 111, 46, -192 }, { 125, 52, -214 },
    };
    SWRenderer bake = {0};
    bake.fb = art->buffer;
    bake.fbPitch = bake.portW = bake.maxX = art->width;
    bake.portH = bake.maxY = art->height;
    bake.blendMode = bm_normal;
    uintpixel_t tintColor = swrConvertPixel(0xc0c0c0);
    enum { SIDE = sizeof(stamps) / sizeof(stamps[0]) };
    _Static_assert(2 * SIDE == SWR_FLOWEY_STALK_EYE_STAMPS, "one for each side");
    for (int at = from; at < to; ++at) {
        int side = at / SIDE, i = at % SIDE;
        int direction = side == 0 ? 1 : -1;
        int x = side == 0 ? stamps[i].x : 320 - stamps[i].x;
        swrDrawSpriteRotatedInternal(&bake.base, x - SWR_STALK_EYES_LEFT - direction * 10, stamps[i].y - SWR_STALK_EYES_TOP - 7,
                                     direction * 23, 14, pipe, sx, sy, SOURCE_W, SOURCE_H,
                                     tintColor, 256, direction * stamps[i].angle, 10.5f, 7.0f, NULL, false);
    }
#else
    (void) art; (void) pipe; (void) sx; (void) sy; (void) from; (void) to;
#endif
}

void swrAddFloweyStalkEyeBacking(SWTexture* art, const SWTexture* backing, const TexturePageItem* item, int from, int to)
{
#ifdef SW_HAS_PREMUL_BLEND
    // spr_floweyx_behind at (140, 10), including its trim, starts at (70, 6) at half resolution.
    enum { LEFT = 70, TOP = 6, SOURCE_W = 354, SOURCE_H = 269 };
    int sx = item->sourceX - backing->originX, sy = item->sourceY - backing->originY;
    int top = 2 * (art->originY - TOP);
    if (item->sourceWidth != SOURCE_W || item->sourceHeight != SOURCE_H ||
        item->targetWidth != SOURCE_W || item->targetHeight != SOURCE_H ||
        item->targetX != 0 || item->targetY != 2 ||
        sx < 0 || sy < 0 || sx + SOURCE_W > backing->width || sy + SOURCE_H > backing->height ||
        top < 0 || top + 2 * art->height > SOURCE_H) return;

    // Keep the original black silhouette only inside each cached rim.
    int left = LEFT - art->originX, half = art->width / 2;
    uintpixel_t black = swrConvertPixel(0);
    for (int y = from; y < swrMin(to, art->height); ++y) {
        uintpixel_t* row = art->buffer + y * art->width;
        for (int side = 0; side < 2; ++side) {
            int first = side * half, last = first + half - 1;
            while (first < last && !swrIsOpaque(row[first])) ++first;
            while (last > first && !swrIsOpaque(row[last])) --last;
            int end = swrMin(last, left + SOURCE_W / 2);
            for (int x = swrMax(first + 1, left); x < end; ++x) {
                if (!swrIsOpaque(row[x]) &&
                    swrIsOpaque(swrFloweyArtBlock(backing, sx + 2 * (x - left), sy + top + 2 * y, 2, 2)))
                    row[x] = black;
            }
        }
    }
#else
    (void) art; (void) backing; (void) item; (void) from; (void) to;
#endif
}

bool swrDrawFloweyTrim(Renderer* renderer, SWTexture* texture, float dx, float dy, float dw, float dh,
                       int sx, int sy, int sw, int sh, uint32_t color)
{
#ifdef SW_HAS_PREMUL_BLEND
    SWRenderer* swr = (SWRenderer*) renderer;
    if (swr->scaleX != 0.5f || swr->scaleY != 0.5f || swr->blendMode != bm_normal ||
        !texture->immutable || sx < 0 || sx > 1 || sy < 0 || sy > 1 || sw < 2 || sh < 2 ||
        sw > 81 || sh > 148 || texture->width < sx + sw || texture->width > sx + sw + 1 ||
        texture->height < sy + sh || texture->height > sy + sh + 1 ||
        !isfinite(dx) || !isfinite(dy) || fabsf(dx) > 8192.0f || fabsf(dy) > 8192.0f ||
        !(fabsf(dw) >= 0.75f * sw && fabsf(dw) <= 1.1f * sw) ||
        !(dh >= 0.75f * sh && dh <= 1.1f * sh)) return false;
    // A final partial block may touch transparent padding, but never another
    // atlas item: the size checks above restrict this path to isolated crops.
    if (!swrHalfTexture(texture, sx, sy) || texture->halfPhaseX != sx || texture->halfPhaseY != sy) return false;
    SWTexture half = *texture;
    half.buffer = texture->halfBuffer;
    half.width = (texture->width + sx + 1) / 2;
    half.height = (texture->height + sy + 1) / 2;
    half.solid = texture->halfSolid;
    half.immutable = false;
    swrTransformPosIfNeeded(swr, &dx, &dy);
    swrTransformSizeIfNeeded(swr, &dw, &dh);
    // The view reads the source's halfBuffer: the source stays pinned (#103).
    SWTexturePin pin = { texture, swr->texturePins };
    swr->texturePins = &pin;
    swrOverlayFlush(swr);
    swrDrawSpriteInternal(renderer, swrFloor(dx), swrFloor(dy), swrCeiling(dw), swrCeiling(dh),
                          &half, sx, sy, (sw + 1) / 2, (sh + 1) / 2, swrConvertPixel(color), 256, false, SWR_CONTRAST_NONE);
    swr->texturePins = pin.next;
    return true;
#else
    (void) renderer; (void) texture; (void) dx; (void) dy; (void) dw; (void) dh;
    (void) sx; (void) sy; (void) sw; (void) sh; (void) color;
    return false;
#endif
}

bool swrDrawFloweyArt(Renderer* renderer, SWTexture* texture, float dx, float dy, float dw, float dh,
                      int sx, int sy, int sw, int sh, int kind, uint32_t color)
{
#ifdef SW_HAS_PREMUL_BLEND
    SWRenderer* swr = (SWRenderer*) renderer;
    bool mirrored = dw < 0.0f;
    if (swr->scaleX != 0.5f || swr->scaleY != 0.5f || swr->blendMode != bm_normal ||
        !texture->immutable || sx < 0 || sx > 1 || sy < 0 || sy > 1 ||
        sw <= 0 || sw > 171 || sh <= 0 || sh > 275 ||
        texture->width < sx + sw || texture->width > sx + sw + 1 ||
        texture->height < sy + sh || texture->height > sy + sh + 1 ||
        !(dh > 0.0f && dh <= 310.0f) || (mirrored && kind != SWR_FLOWEY_ART_ARM)) return false;
    swrTransformPosIfNeeded(swr, &dx, &dy);
    swrTransformSizeIfNeeded(swr, &dw, &dh);
    if (kind == SWR_FLOWEY_ART_SCREEN) dx += (dw - 65.0f) * 0.5f;
    if (!(fabsf(dx) < 8192.0f && fabsf(dy) < 8192.0f)) return false;

    const SWFloweyArtRows* art = swrFloweyArtRows(texture, sx, sy, sw, sh, kind);
    if (art == NULL) return false;
    int width = art->width, height = swrCeiling(dh);
    int left = swrFloor(dx) - (mirrored ? width : 0), top = swrFloor(dy);
    int clipLeft = swrMax(0, swr->portX - left), clipRight = swrMin(width, swr->maxX - left);
    int firstRow = swrMax(0, swr->portY - top), endRow = swrMin(height, swr->maxY - top);
    if (clipLeft >= clipRight || firstRow >= endRow) return true;

    const uintpixel_t* colors = (const uintpixel_t*) (art->rows + art->height);
    if (mirrored) colors += (size_t) width * art->height;
    int ystep = (art->height << 14) / height;
    const bool untinted = color == 0xffffff;
    const uintpixel_t tintColor = swrConvertPixel(color);
    swrOverlayFlush(swr);
    for (int y = firstRow; y < endRow; ++y) {
        int row = (y * ystep) >> 14;
        SWBoxRow bounds = art->rows[row];
        if (bounds.from >= bounds.to) continue;
        int first = swrMax(clipLeft, mirrored ? width - bounds.to : bounds.from);
        int end = swrMin(clipRight, mirrored ? width - bounds.from : bounds.to);
        if (first >= end) continue;
        int solidFrom = swrMin(end, swrMax(first, mirrored ? width - bounds.solidTo : bounds.solidFrom));
        int solidTo = swrMax(solidFrom, swrMin(end, mirrored ? width - bounds.solidFrom : bounds.solidTo));
        swrDirtyRow(swr, top + y, left + first, left + end);
        uintpixel_t* dst = swr->fb + (top + y) * swr->fbPitch + left + first;
        const uintpixel_t* src = colors + row * width;
        if (untinted) {
            swrCopyPixels(dst + solidFrom - first, src + solidFrom, solidTo - solidFrom);
        } else {
            for (int x = solidFrom; x < solidTo; ++x) dst[x - first] = tint(tintColor, src[x]);
        }
        for (int x = first; x < solidFrom; ++x)
            if (swrIsOpaque(src[x])) dst[x - first] = untinted ? src[x] : tint(tintColor, src[x]);
        for (int x = solidTo; x < end; ++x)
            if (swrIsOpaque(src[x])) dst[x - first] = untinted ? src[x] : tint(tintColor, src[x]);
    }
    return true;
#else
    (void) renderer; (void) texture; (void) dx; (void) dy; (void) dw; (void) dh;
    (void) sx; (void) sy; (void) sw; (void) sh; (void) color; (void) kind;
    return false;
#endif
}

#ifdef SW_HAS_PREMUL_BLEND
static bool swrDrawFloweyStalkPixels(Renderer* renderer, SWTexture* texture, float dx, float dy,
                                    int sx, int sy, int w, int h, bool mirrored, uint32_t color)
{
    SWRenderer* swr = (SWRenderer*) renderer;
    if (!isfinite(dx) || !isfinite(dy)) return false;
    swrTransformPosIfNeeded(swr, &dx, &dy);
    swrDrawSpriteInternal(renderer, swrFloor(dx), swrFloor(dy), mirrored ? -w : w, h,
                          texture, sx, sy, w, h, swrConvertPixel(color), 256, true, SWR_CONTRAST_NONE);
    return true;
}

#if defined(OF_PC) && !defined IS_BIG_ENDIAN
static void swrCaptureFloweyStalk(const SWTexture* half, int sx, int sy, int w, int h, unsigned pose)
{
    static uint16_t captured;
    static bool checked;
    static const char* dir;
    if (!checked) {
        dir = getenv("BS_FLOWEY_STALKS_OUT");
        checked = true;
    }
    if (dir == NULL || (captured & (1u << pose))) return;
    captured |= (uint16_t) (1u << pose);

    char path[512];
    int length = snprintf(path, sizeof(path), "%s/%u.rgb555", dir, pose);
    FILE* out = length >= 0 && length < (int) sizeof(path) ? fopen(path, "wbx") : NULL;
    if (out == NULL) {
        logError("SWR: Could not create Flowey stalk capture %u\n", pose);
        return;
    }
    uint16_t shape[2] = {(uint16_t) w, (uint16_t) h};
    bool ok = fwrite(shape, sizeof(*shape), 2, out) == 2;
    for (int y = 0; ok && y < h; ++y)
        ok = fwrite(half->buffer + (size_t) (sy + y) * half->width + sx, sizeof(*half->buffer), (size_t) w, out) == (size_t) w;
    if (fclose(out) != 0 || !ok) {
        remove(path);
        logError("SWR: Could not write Flowey stalk capture %u\n", pose);
    }
}
#endif
#endif

bool swrDrawPackedFloweyStalk(Renderer* renderer, SWTexture* texture, float dx, float dy, bool mirrored, uint32_t color)
{
#ifdef SW_HAS_PREMUL_BLEND
    return swrDrawFloweyStalkPixels(renderer, texture, dx, dy, 0, 0, texture->width, texture->height, mirrored, color);
#else
    (void) renderer; (void) texture; (void) dx; (void) dy; (void) mirrored; (void) color;
    return false;
#endif
}

#ifdef SW_HAS_PREMUL_BLEND
// The half-size texels of a held pose as a picture of its own that does not
// change, so that its draws can go by its runs of opaque texels
// (swrOpaqueRuns) like any other such picture. NULL if memory is short.
static SWTexture* swrCopyFloweyStalk(const SWTexture* half, int sx, int sy, int w, int h)
{
    SWTexture* copy = calloc(1, sizeof(*copy));
    uintpixel_t* buffer = copy != NULL ? malloc((size_t) w * h * sizeof(*buffer)) : NULL;
    if (buffer == NULL) {
        free(copy);
        return NULL;
    }
    for (int y = 0; y < h; ++y)
        memcpy(buffer + (size_t) y * w, half->buffer + (size_t) (sy + y) * half->width + sx, (size_t) w * sizeof(*buffer));
    copy->buffer = buffer;
    copy->width = (uint16_t) w;
    copy->height = (uint16_t) h;
    copy->immutable = true;
    return copy;
}
#endif

// Ahead of its first draw (SWRenderer_floweyAheadRun): the copy swrDrawFloweyStalkHalf would keep of a held pose, from
// its half-size copy, where its checks on the texture would let it make one. NULL where they would not, there is no
// half-size copy yet, or memory is short.
SWTexture* swrMakeFloweyStalkCopy(SWTexture* texture, int sx, int sy, int sw, int sh)
{
#ifdef SW_HAS_PREMUL_BLEND
    if (!texture->immutable || texture->halfBuffer == NULL || sx < 0 || sx > 1 || sy < 0 || sy > 1 ||
        sw < 2 || (sw & 1) || sh < 2 || texture->width < sx + sw || texture->width > sx + sw + 1 ||
        texture->height < sy + sh || texture->height > sy + sh + 1 ||
        texture->halfPhaseX != sx || texture->halfPhaseY != sy) return NULL;
    SWTexture half = *texture;
    half.buffer = texture->halfBuffer;
    half.width = (texture->width + sx + 1) / 2;
    half.height = (texture->height + sy + 1) / 2;
    return swrCopyFloweyStalk(&half, sx, sy, sw / 2, sh / 2);
#else
    (void) texture; (void) sx; (void) sy; (void) sw; (void) sh;
    return NULL;
#endif
}

bool swrDrawFloweyStalkHalf(Renderer* renderer, SWTexture* texture, float dx, float dy,
                           int sx, int sy, int sw, int sh, bool mirrored, uint32_t color, unsigned pose,
                           SWTexture** copy)
{
#ifdef SW_HAS_PREMUL_BLEND
    SWRenderer* swr = (SWRenderer*) renderer;
    if (swr->scaleX != 0.5f || swr->scaleY != 0.5f || swr->blendMode != bm_normal ||
        !texture->immutable || sx < 0 || sx > 1 || sy < 0 || sy > 1 ||
        sw < 2 || (sw & 1) || sh < 2 || texture->width < sx + sw || texture->width > sx + sw + 1 ||
        texture->height < sy + sh || texture->height > sy + sh + 1 ||
        !isfinite(dx) || !isfinite(dy)) return false;
    if (!swrHalfTexture(texture, sx, sy) || texture->halfPhaseX != sx || texture->halfPhaseY != sy)
        return false;

    /* Treat any coverage as opaque on this decorative art. Use whole 2x2
     * blocks inside the crop so a packed item's border cannot bleed in. */
    SWTexture half = *texture;
    half.buffer = texture->halfBuffer;
    half.width = (texture->width + sx + 1) / 2;
    half.height = (texture->height + sy + 1) / 2;
    half.solid = texture->halfSolid;
    half.immutable = false; // the stack view cannot own additional caches
#if defined(OF_PC) && !defined IS_BIG_ENDIAN
    swrCaptureFloweyStalk(&half, sx, sy, sw / 2, sh / 2, pose);
#else
    (void) pose;
#endif
    if (copy != NULL) {
        if (*copy == NULL) {
            SwrMadeMark made = swrMadeBegin();
            *copy = swrCopyFloweyStalk(&half, sx, sy, sw / 2, sh / 2);
            swrMadeEnd(made, SWR_MADE_STALK);
        }
        if (*copy != NULL)
            return swrDrawFloweyStalkPixels(renderer, *copy, dx, dy, 0, 0, sw / 2, sh / 2, mirrored, color);
    }
    // The view reads the source's halfBuffer: the source stays pinned (#103).
    SWTexturePin pin = { texture, swr->texturePins };
    swr->texturePins = &pin;
    bool drawn = swrDrawFloweyStalkPixels(renderer, &half, dx, dy, sx, sy, sw / 2, sh / 2, mirrored, color);
    swr->texturePins = pin.next;
    return drawn;
#else
    (void) renderer; (void) texture; (void) dx; (void) dy;
    (void) sx; (void) sy; (void) sw; (void) sh; (void) mirrored; (void) color; (void) pose; (void) copy;
    return false;
#endif
}

#if PIXEL_SIZE == 16 && !defined SW_DITHERED_BLENDING
// BS_NO_TURNED_RASTERS=1 (desktop) draws small turned sprites the ordinary way every time.
static bool swrTurnedRastersOn(void)
{
    static int off = -1;
    if (off < 0) off = getenv("BS_NO_TURNED_RASTERS") != NULL;
    return !off;
}

// BS_CHECK_TURNED_RASTERS=1 (desktop): every small turned sprite put down from a kept raster is also drawn the
// ordinary way, and the two must be the same pixel for pixel. A copy of the buffer from before, or NULL.
static uintpixel_t* swrTurnedCheckBegin(SWRenderer* swr)
{
    static int check = -1;
    if (check < 0) check = getenv("BS_CHECK_TURNED_RASTERS") != NULL;
    if (!check || swr->fb != swr->mainFb || swr->fbPitch != swr->mainWidth) return NULL;
    swrTiledOwedSettle(swr); // the copy put back later has to hold them
    size_t bytes = (size_t) swr->mainWidth * swr->mainHeight * sizeof(uintpixel_t);
    uintpixel_t* copy = (uintpixel_t*) malloc(bytes);
    if (copy == NULL) { logError("swr: BS_CHECK_TURNED_RASTERS could not allocate %zu bytes\n", bytes); abort(); }
    memcpy(copy, swr->fb, bytes);
    return copy;
}

static void swrTurnedCheckEnd(SWRenderer* swr, uintpixel_t* before, int x, int y, int w, int h, SWTexture* texture,
                              int sx, int sy, int sw, int sh, uintpixel_t packed, int opacity, float angleDeg, float pivotX, float pivotY)
{
    size_t count = (size_t) swr->mainWidth * swr->mainHeight;
    uintpixel_t* kept = (uintpixel_t*) malloc(count * sizeof(uintpixel_t));
    if (kept == NULL) { logError("swr: BS_CHECK_TURNED_RASTERS could not allocate its copy\n"); abort(); }
    memcpy(kept, swr->fb, count * sizeof(uintpixel_t));
    memcpy(swr->fb, before, count * sizeof(uintpixel_t));
    swrDrawSpriteRotatedInternal(&swr->base, x, y, w, h, texture, sx, sy, sw, sh, packed, opacity, angleDeg, pivotX, pivotY, NULL, false);
    for (size_t at = 0; at < count; at++)
        if (kept[at] != swr->fb[at]) {
            logError("swr: turned raster differs from its draw at %d,%d (%dx%d at %d,%d, angle %g, pivot %g,%g)\n",
                     (int) (at % (size_t) swr->mainWidth), (int) (at / (size_t) swr->mainWidth), w, h, x, y, angleDeg, pivotX, pivotY);
            abort();
        }
    free(kept);
}
#endif

void swrDrawSpriteRotated(
    Renderer* renderer, float dx, float dy, float dw, float dh,
    SWTexture* texture, int sx, int sy, int sw, int sh,
    uint32_t tintColor, float alpha,
    float angleDeg,
    float pivotX,
    float pivotY,
    bool floweyVine
)
{
    SWRenderer* swr = (SWRenderer*) renderer;
    
    swrTransformPosIfNeeded(swr, &dx, &dy);
    swrTransformSizeIfNeeded(swr, &pivotX, &pivotY);
    swrTransformSizeIfNeeded(swr, &dw, &dh);
    int x = swrFloor(dx), y = swrFloor(dy), w = swrCeiling(dw), h = swrCeiling(dh);
    uintpixel_t packed = swrConvertPixel(tintColor);
    int opacity = swrIntAlpha(alpha);

    bool floweyGrowth = false;
#if PIXEL_SIZE == 16 && !defined SW_DITHERED_BLENDING
    bool pipe = sw == SWR_PIPE_RASTER_W && sh == SWR_PIPE_RASTER_H;
    bool eye = sw == SWR_EYE_SIZE && sh == SWR_EYE_SIZE && (packed & 0x7fff) == 0x7fff &&
               w >= -SWR_EYE_SIZE && w <= SWR_EYE_SIZE && h >= -SWR_EYE_SIZE && h <= SWR_EYE_SIZE;
    // A long vine is kept in white and tinted where it goes (swrDrawNewRaster),
    // so that one raster serves the warning tints of a vine that has stopped.
    bool vineTint = !floweyVine && sw == SWR_VINE_W && sh == SWR_VINE_H && (packed & 0x7fff) != 0x7fff && swrVineReuseOn();
    bool vine = sw == SWR_VINE_W && sh == SWR_VINE_H && (floweyVine || vineTint || (packed & 0x7fff) == 0x7fff) &&
                ((w == SWR_VINE_W && h == SWR_VINE_H) ||
                 (w == (SWR_VINE_W + 1) / 2 && h == (SWR_VINE_H + 1) / 2)) &&
                swr->portX >= 0 && swr->portY >= 0 && swr->maxX <= 640 && swr->maxY <= 480 &&
                swr->maxX == swr->portX + swr->portW && swr->maxY == swr->portY + swr->portH;
    floweyGrowth = floweyVine && texture->immutable && swr->scaleX == 0.5f && swr->scaleY == 0.5f &&
                   w > 0 && w <= SWR_GROWTH_MAX_WIDTH &&
                   h == SWR_GROWTH_HEIGHT && pivotY == 5.5f &&
                   pivotX >= 0.0f && pivotX <= w && x >= -4096 && x <= 4096 && y >= -4096 && y <= 4096;
    // Avoid building a full-resolution raster when the coarse sampler will
    // handle the fully extended vine in the same way as the growing strike.
    bool coarseVine = vine && floweyGrowth && swrFloweyVineBlockTarget(swr) &&
                      fabsf(swrSpriteRotation(swr, angleDeg).sine) >= 0.7f;
    // Any other small opaque sprite turned by a whole number of degrees: a spinning bullet (Asriel's stars,
    // spr_regstar, turn in steps of four degrees) shows the same few pictures over and over.
    bool turned = !pipe && !vine && !eye && sw <= 64 && sh <= 64 && w != 0 && h != 0 && w >= -64 && w <= 64 && h >= -64 && h <= 64 &&
                  isfinite(angleDeg) && angleDeg == floorf(angleDeg) && angleDeg > -4096.0f && angleDeg < 4096.0f && swrTurnedRastersOn();
    // A vine fades where it stopped, so the raster kept of it is still the right one.
    bool fadingVine = vine && !floweyVine && opacity >= 4 && opacity <= 253 && swrVineReuseOn();
    if ((pipe || (vine && !coarseVine) || eye || turned) && texture->immutable &&
        sx >= 0 && sy >= 0 && sx <= texture->width - sw && sy <= texture->height - sh &&
        swr->blendMode == bm_normal && (opacity > 253 || fadingVine)) {
        SWRasterKey key = { .sx = sx, .sy = sy, .sw = sw, .sh = sh, .dw = w, .dh = h, .angle = angleDeg,
                            .px = pivotX, .py = pivotY, .tint = packed };
        bool speedVine = vine && floweyVine;
        if (vine && !(speedVine && swrFloweyVineAnchor(swr, &key, x, y))) {
            key.screenX = x; key.screenY = y;
            key.portX = swr->portX; key.portY = swr->portY;
            key.portW = swr->portW; key.portH = swr->portH;
        }
        // The fully extended Speed vine briefly changes tint without changing
        // its texture samples. Store them once and tint the covered pixels.
        vineTint = vineTint && vine;
        if (speedVine || vineTint) key.tint = swrConvertPixel(0xffffff);
        uintpixel_t* before = turned ? swrTurnedCheckBegin(swr) : NULL;
        SWRasterPath path = swrDrawRotatedRaster(swr, texture, x, y, &key, vine, speedVine, turned,
                                               speedVine || vineTint ? packed : swrConvertPixel(0xffffff), opacity);
#ifdef SW_DRAW_PROFILE
        if (pipe && swrCallNotes && swrDrawTimed) swrLastPipeRasterPath = path;
#endif
        if (before != NULL) {
            if (path == SWR_RASTER_WARM || path == SWR_RASTER_BUILT)
                swrTurnedCheckEnd(swr, before, x, y, w, h, texture, sx, sy, sw, sh, packed, opacity, angleDeg, pivotX, pivotY);
            free(before);
        }
        if (path == SWR_RASTER_WARM || path == SWR_RASTER_BUILT) return;
    }
#else
    (void) floweyVine;
#endif
    
    swrDrawSpriteRotatedInternal(
        renderer, x, y, w, h, texture, sx, sy, sw, sh, packed, opacity, angleDeg, pivotX, pivotY, NULL, floweyGrowth
    );
}

// Fills a convex polygon of up to 65 corners, given in room coordinates, by the pixel-centre rule: a pixel is
// drawn when its centre is inside, an edge counting as inside on the top and left (half-open in both directions),
// so the pixels of shapes that share an edge are drawn once. One pass of horizontal spans, each pixel blended once.
// Used for filled circles and ellipses, which the triangle fan rasterizer drew with gaps: its triangles leave out the
// row through a centre that lies exactly on a pixel row, and seams where neighbouring triangles round apart.
void swrFillConvexPolygon(Renderer* renderer, const float* xs, const float* ys, int count, uint32_t color, float alpha)
{
    SWRenderer* swr = (SWRenderer*) renderer;
    float px[65], py[65];
    int i, first = 0, last = 0;
    if (count < 3 || count > 65) return;
    for (i = 0; count > i; i++) {
        px[i] = xs[i];
        py[i] = ys[i];
        swrTransformPosIfNeeded(swr, &px[i], &py[i]);
        if (!(px[i] == px[i]) || !(py[i] == py[i])) return; // NaN
        if (py[first] > py[i]) first = i;
        if (py[i] > py[last]) last = i;
    }
    swrFillTransformedConvex(renderer, px, py, count, first, last, color, alpha);
}

// ===[ Stamped dots (speed only) ]===
// With swrFavorSpeed set, a small filled circle (at most SWR_DOT_MAX_RADIUS pixels on the screen) is not worked out as
// a polygon each time. The pixels a circle covers depend only on its radius and where its centre falls within a
// pixel; that offset is rounded to an eighth of a pixel each way, and the rows the exact fill would draw for a circle
// centred in the middle of that eighth are worked out once and kept. A dot is then stamped from them. It differs from
// the exact fill only for a centre close enough to an eighth's edge to move an edge pixel. Room 57's snow patch draws
// 400 dots of radius 2.8 a frame.
#define SWR_DOT_MAX_RADIUS 4.0f
#define SWR_DOT_STEPS 16
#define SWR_DOT_ROWS 12
typedef struct { int8_t dy, x0, x1; } SWDotSpan;
typedef struct { bool ready; uint8_t count; SWDotSpan spans[SWR_DOT_ROWS]; } SWDotPattern;
static SWDotPattern swrDots[SWR_DOT_STEPS][SWR_DOT_STEPS];
static float swrDotRadius = -1.0f;
static int swrDotSegments = -1;

// The rows swrFillTransformedConvex would fill for this circle, with no clipping, relative to (16, 16).
static void swrDotBuild(SWDotPattern* pattern, float cx, float cy, float r, int segments, const float* unitCos, const float* unitSin)
{
    float px[65], py[65];
    int i, y, first = 0, last = 0, count = segments + 1;
    pattern->count = 0;
    pattern->ready = true;
    for (i = 0; count > i; i++) {
        px[i] = i == 0 ? cx + r : cx + r * unitCos[i];
        py[i] = i == 0 ? cy : cy + r * unitSin[i];
        if (py[first] > py[i]) first = i;
        if (py[i] > py[last]) last = i;
    }
    // Every edge is tested on every row: the crossings the fill's walk down the sides finds.
    for (y = swrCeiling(py[first] - 0.5f); swrCeiling(py[last] - 0.5f) > y; y++) {
        float centre = (float) y + 0.5f, left = 0.0f, right = 0.0f;
        bool crossed = false;
        for (i = 0; count > i; i++) {
            int next = i + 1 == count ? 0 : i + 1;
            float a = py[i], b = py[next], at;
            if (!((a <= centre && centre < b) || (b <= centre && centre < a))) continue;
            at = px[i] + (centre - a) * ((px[next] - px[i]) / (py[next] - py[i]));
            if (!crossed) { left = right = at; crossed = true; }
            else if (left > at) left = at;
            else if (at > right) right = at;
        }
        if (!crossed) continue;
        int x0 = swrCeiling(left - 0.5f), x1 = swrCeiling(right - 0.5f);
        if (x0 >= x1 || pattern->count == SWR_DOT_ROWS) continue;
        pattern->spans[pattern->count].dy = (int8_t) (y - 16);
        pattern->spans[pattern->count].x0 = (int8_t) (x0 - 16);
        pattern->spans[pattern->count].x1 = (int8_t) (x1 - 16);
        pattern->count++;
    }
}

bool swrFillSmallDot(Renderer* renderer, float cx, float cy, float rx, float ry, int segments,
                     const float* unitCos, const float* unitSin, uint32_t color, float alpha)
{
    SWRenderer* swr = (SWRenderer*) renderer;
    if (!swrFavorSpeed || rx != ry || !(swr->scaleX > 0.0f) || swr->scaleX != swr->scaleY) return false;
    float r = (rx < 0.0f ? -rx : rx) * swr->scaleX;
    if (!(r > 0.0f && r <= SWR_DOT_MAX_RADIUS)) return false;
    swrTransformPosIfNeeded(swr, &cx, &cy);
    if (!(cx > -16384.0f && cx < 16384.0f && cy > -16384.0f && cy < 16384.0f)) return false;
    if (r != swrDotRadius || segments != swrDotSegments) {
        memset(swrDots, 0, sizeof(swrDots));
        swrDotRadius = r;
        swrDotSegments = segments;
    }
    int ix = swrFloor(cx), iy = swrFloor(cy);
    int qx = (int) ((cx - (float) ix) * SWR_DOT_STEPS), qy = (int) ((cy - (float) iy) * SWR_DOT_STEPS);
    if (qx < 0) qx = 0;
    if (qx > SWR_DOT_STEPS - 1) qx = SWR_DOT_STEPS - 1;
    if (qy < 0) qy = 0;
    if (qy > SWR_DOT_STEPS - 1) qy = SWR_DOT_STEPS - 1;
    SWDotPattern* pattern = &swrDots[qy][qx];
    if (!pattern->ready)
        swrDotBuild(pattern, 16.0f + ((float) qx + 0.5f) / SWR_DOT_STEPS, 16.0f + ((float) qy + 0.5f) / SWR_DOT_STEPS,
                    r, segments, unitCos, unitSin);
    int blendmode = swr->blendMode, intAlpha = swrIntAlpha(alpha);
    uintpixel_t pixel = swrConvertPixel(color);
    for (int s = 0; pattern->count > s; s++) {
        int y = iy + pattern->spans[s].dy;
        int x0 = ix + pattern->spans[s].x0, x1 = ix + pattern->spans[s].x1;
        if (y < 0 || y >= swr->height) continue;
        if (x0 < swr->portX) x0 = swr->portX;
        if (x1 > swr->maxX) x1 = swr->maxX;
        if (x0 >= x1) continue;
        uintpixel_t* line = &swr->fb[y * swr->width];
        swrDirtyRow(swr, y, x0, x1);
        for (int x = x0; x1 > x; x++) alphaBlend(&line[x], pixel, blendmode, intAlpha);
    }
    return true;
}

void swrFillTransformedConvex(Renderer* renderer, const float* px, const float* py, int count, int first, int last, uint32_t color, float alpha)
{
    SWRenderer* swr = (SWRenderer*) renderer;
    float slope[65];
    float top, bottom;
    int i, y, yStart, yEnd, blendmode, intAlpha;
    bool chains = true;
    uintpixel_t pixel;
    if (count < 3 || count > 65) return;
    top = py[first];
    bottom = py[last];
    // Rows whose centres y + 0.5 lie in [top, bottom), clipped as the triangle rasterizer clips rows.
    if (top - 0.5f > (float) swr->height || 0.0f > bottom - 0.5f) return;
    yStart = top - 0.5f > 0.0f ? swrCeiling(top - 0.5f) : 0;
    yEnd = (float) swr->height > bottom - 0.5f ? swrCeiling(bottom - 0.5f) : swr->height;
    // Each row's crossings are one edge on each side. When y never falls along either side going down from the top
    // corner (always, unless rounding has bent the outline), those two edges are found by walking down the sides,
    // rather than by testing every edge on every row: the same edges, so the same pixels.
    for (i = first; last != i; i = i + 1 == count ? 0 : i + 1)
        if (py[i] > py[i + 1 == count ? 0 : i + 1]) chains = false;
    for (i = first; last != i; i = i == 0 ? count - 1 : i - 1)
        if (py[i] > py[i == 0 ? count - 1 : i - 1]) chains = false;
    // An edge's slope is worked out once, when a row first needs it (divisions are dear on the device).
    for (i = 0; count > i; i++) {
        int next = i + 1 == count ? 0 : i + 1;
        if (!chains) slope[i] = py[next] != py[i] ? (px[next] - px[i]) / (py[next] - py[i]) : 0.0f;
    }
    blendmode = swr->blendMode;
    intAlpha = swrIntAlpha(alpha);
    pixel = swrConvertPixel(color);
    int down = first, up = first; // edges down..down+1 and up-1..up (indices wrap)
    int downSlope = -1, upSlope = -1; // the edges whose slopes are in slope[]
    for (y = yStart; yEnd > y; y++) {
        float centre = (float) y + 0.5f;
        float left = 0.0f, right = 0.0f;
        bool crossed = false;
        int x, x0, x1;
        if (chains) {
            int next = down + 1 == count ? 0 : down + 1, prev = up == 0 ? count - 1 : up - 1;
            float a, b;
            while (down != last && centre >= py[next]) { down = next; next = down + 1 == count ? 0 : down + 1; }
            while (up != last && centre >= py[prev]) { up = prev; prev = up == 0 ? count - 1 : up - 1; }
            if (down == last || up == last) continue;
            if (downSlope != down) { slope[down] = (px[next] - px[down]) / (py[next] - py[down]); downSlope = down; }
            if (upSlope != prev) { slope[prev] = (px[up] - px[prev]) / (py[up] - py[prev]); upSlope = prev; }
            a = px[down] + (centre - py[down]) * slope[down];
            b = px[prev] + (centre - py[prev]) * slope[prev];
            left = a > b ? b : a;
            right = a > b ? a : b;
            crossed = true;
        } else {
            for (i = 0; count > i; i++) {
                int next = i + 1 == count ? 0 : i + 1;
                float a = py[i], b = py[next], at;
                if (!((a <= centre && centre < b) || (b <= centre && centre < a))) continue;
                at = px[i] + (centre - a) * slope[i];
                if (!crossed) { left = right = at; crossed = true; }
                else if (left > at) left = at;
                else if (at > right) right = at;
            }
        }
        if (!crossed) continue;
        // Columns whose centres x + 0.5 lie in [left, right).
        if (left - 0.5f >= (float) swr->maxX || (float) swr->portX > right - 0.5f) continue;
        x0 = left - 0.5f > (float) swr->portX ? swrCeiling(left - 0.5f) : swr->portX;
        x1 = (float) swr->maxX > right - 0.5f ? swrCeiling(right - 0.5f) : swr->maxX;
        if (x0 >= x1) continue;
        uintpixel_t* line = &swr->fb[y * swr->width];
        swrDirtyRow(swr, y, x0, x1);
        for (x = x0; x1 > x; x++) alphaBlend(&line[x], pixel, blendmode, intAlpha);
    }
}

void swrDrawTriangle(Renderer* renderer, float x1, float y1, float x2, float y2, float x3, float y3, uint32_t color1, uint32_t color2, uint32_t color3, float alpha)
{
    SWRenderer* swr = (SWRenderer*) renderer;
    swrTransformPosIfNeeded(swr, &x1, &y1);
    swrTransformPosIfNeeded(swr, &x2, &y2);
    swrTransformPosIfNeeded(swr, &x3, &y3);
    swrDrawTriangleTransformed(
        renderer,
        x1, y1,
        x2, y2,
        x3, y3,
        swrConvertPixel(color1),
        swrConvertPixel(color2),
        swrConvertPixel(color3),
        swrIntAlpha(alpha)
    );
}
