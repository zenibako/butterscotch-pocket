/* Compare the row fast path with the general per-pixel compositor, including
 * transparent destinations, odd alignment/length and clipped surface pitches. */
#include "sw/sw_drawing.c"
#include <stdio.h>

static unsigned long checks;
static bool negativeControl;

static void checkFloweyPipeBackdrop(void)
{
    SWTexture* pipe = swrCreateTextureEx(NULL, 192, 183, false);
    for (int y = 41; y < 43; ++y)
        for (int x = 1; x < 3; ++x)
            pipe->buffer[y * pipe->width + x] = 0xffff;
    SWTexture* art = swrMakeFloweyPipeBackdrop(pipe, 1, 1);
    if (art == NULL || art->width != 320 || !art->immutable ||
        !swrIsOpaque(art->buffer[10 * art->width + 200]) ||
        art->buffer[7 * art->width + 109] != art->buffer[10 * art->width + 200] ||
        !swrIsOpaque(art->buffer[20 * art->width + 229]) ||
        art->buffer[17 * art->width + 80] != art->buffer[20 * art->width + 229] ||
        art->buffer[20 * art->width + 229] == art->buffer[10 * art->width + 200] ||
        art->buffer[10 * art->width + 199] || art->buffer[21 * art->width + 229]) {
        fprintf(stderr, "FAIL: static Flowey pipe placement and masking\n");
        exit(1);
    }
    swrFreeTexture(art);
    swrFreeTexture(pipe);
}

static void checkSame(const void* a, const void* b, size_t bytes, const char* what)
{
    ++checks;
    if (memcmp(a, b, bytes) == 0) return;
    fprintf(stderr, "FAIL: %s made in pieces is not the one made whole\n", what);
    exit(1);
}

// What is made ahead a few rows or stamps at a time (SWRenderer_floweyAheadRun) is what a draw makes whole.
static void checkPieces(void)
{
    uint32_t random = 12345;
    for (int test = 0; test < 240; ++test) {
        // Sprites of odd and even sizes at either phase: solid, with holes a block wide, and with ragged ones.
        int w = 1 + test * 7 % 45, h = 1 + test * 13 % 39, holes = test % 3, rows = 1 + test % 5;
        SWTexture* whole = swrCreateTextureEx(NULL, w, h, false);
        SWTexture* pieces = swrCreateTextureEx(NULL, w, h, false);
        whole->immutable = pieces->immutable = true;
        whole->halfPhaseX = pieces->halfPhaseX = test & 1;
        whole->halfPhaseY = pieces->halfPhaseY = test >> 1 & 1;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                random = random * 1664525u + 1013904223u;
                bool hole = holes == 1 ? ((x + whole->halfPhaseX) / 2 + (y + whole->halfPhaseY) / 2) % 3 == 0 : holes == 2 && random >> 29 == 0;
                whole->buffer[y * w + x] = pieces->buffer[y * w + x] = hole ? 0 : (uintpixel_t) (0x8000 | (random >> 12 & 0x7fff));
            }
        swrHalfTexture(whole, 0, 0);
        SWHalfWork work = {0};
        int calls = 1;
        while (swrMakeHalfTexture(pieces, &work, rows) == SWR_AHEAD_MORE) ++calls;
        int halfW, halfH;
        swrHalfSize(whole, &halfW, &halfH);
        if (calls != (halfH + rows - 1) / rows || pieces->halfBuffer == NULL || pieces->halfSolid != whole->halfSolid ||
            (pieces->halfCoverage == NULL) != (whole->halfCoverage == NULL)) {
            fprintf(stderr, "FAIL: a half-size copy in pieces: %d calls, solid %d for %d\n", calls, pieces->halfSolid, whole->halfSolid);
            exit(1);
        }
        checkSame(pieces->halfBuffer, whole->halfBuffer, (size_t) halfW * halfH * sizeof(uintpixel_t), "a half-size copy");
        checkSame(pieces->halfRowBounds, whole->halfRowBounds, (size_t) halfH * 4 * sizeof(uint16_t), "a half-size copy's bounds");
        if (whole->halfCoverage != NULL) checkSame(pieces->halfCoverage, whole->halfCoverage, (size_t) halfW * halfH, "a half-size copy's coverage");

        for (int kind = SWR_FLOWEY_ART_ARM; kind <= SWR_FLOWEY_ART_CASE; ++kind) {
            const SWFloweyArtRows* art = swrFloweyArtRows(whole, 0, 0, w, h, kind);
            SWFloweyArtWork artWork = {0};
            while (swrMakeFloweyArtRows(pieces, 0, 0, w, h, kind, &artWork, 2 * rows) == SWR_AHEAD_MORE) { }
            size_t bytes = sizeof(*art) + art->height * sizeof(SWBoxRow) +
                           (size_t) art->width * art->height * sizeof(uintpixel_t) * (kind == SWR_FLOWEY_ART_ARM ? 2 : 1);
            checkSame(pieces->floweyArtRows, art, bytes, "a sprite's kept rows");
            swrForgetFloweyArtRows(whole);
            swrForgetFloweyArtRows(pieces);
        }
        swrFreeTexture(whole);
        swrFreeTexture(pieces);
    }

    SWTexture* pipe = swrCreateTextureEx(NULL, 192, 183, false);
    pipe->immutable = true;
    for (int i = 0; i < pipe->width * pipe->height; ++i) {
        random = random * 1664525u + 1013904223u;
        pipe->buffer[i] = random >> 30 == 0 ? 0 : (uintpixel_t) (0x8000 | (random >> 12 & 0x7fff));
    }
    SWTexture* whole = swrMakeFloweyPipeBackdrop(pipe, 1, 1);
    SWTexture* pieces = swrNewFloweyPipeBackdrop(pipe, 1, 1);
    for (int layer = 0; layer < SWR_FLOWEY_BACKDROP_PIPE_LAYERS; ++layer)
        for (int y = 0; y < SWR_FLOWEY_PIPE_ROWS; y += 32) swrAddFloweyPipeBackdropLayer(pieces, pipe, 1, 1, layer, y, y + 32);
    TexturePageItem vine = { .sourceWidth = 298, .sourceHeight = 131, .targetWidth = 298, .targetHeight = 131, .targetX = 2, .targetY = 14 };
    SWTexture* leaves = swrCreateTextureEx(NULL, 298, 131, false);
    for (int i = 0; i < leaves->width * leaves->height; ++i) leaves->buffer[i] = pipe->buffer[i % (pipe->width * pipe->height)];
    swrAddFloweyBackdropVines(whole, leaves, 0, 0, &vine, 0);
    for (int side = 0; side < 2; ++side)
        for (int y = 0; y < 75; y += 20) swrAddFloweyBackdropVineSide(pieces, leaves, 0, 0, &vine, 0, side, y, y + 20);
    swrAddFloweyBackdropPipeSegments(whole, pipe, 1, 1, 0, SWR_FLOWEY_SEGMENT_STAMPS);
    swrAddFloweyEyePipes(whole, pipe, 1, 1, 0, SWR_FLOWEY_EYE_STAMPS);
    for (int at = 0; at < SWR_FLOWEY_SEGMENT_STAMPS; at += 4) swrAddFloweyBackdropPipeSegments(pieces, pipe, 1, 1, at, at + 4);
    for (int at = 0; at < SWR_FLOWEY_EYE_STAMPS; at += 4) swrAddFloweyEyePipes(pieces, pipe, 1, 1, at, at + 4);
    checkSame(pieces->buffer, whole->buffer, (size_t) whole->width * whole->height * sizeof(uintpixel_t), "the pipe backdrop");
    swrFreeTexture(whole);
    swrFreeTexture(pieces);

    TexturePageItem behind = { .sourceWidth = 354, .sourceHeight = 269, .targetWidth = 354, .targetHeight = 269, .targetY = 2 };
    SWTexture* backing = swrCreateTextureEx(NULL, 354, 269, false);
    for (int i = 0; i < backing->width * backing->height; ++i) backing->buffer[i] = i % 7 == 0 ? 0 : 0x8000;
    whole = swrNewFloweyStalkEyePipes(pipe, 1, 1);
    pieces = swrNewFloweyStalkEyePipes(pipe, 1, 1);
    swrAddFloweyStalkEyePipes(whole, pipe, 1, 1, 0, SWR_FLOWEY_STALK_EYE_STAMPS);
    swrAddFloweyStalkEyeBacking(whole, backing, &behind, 0, SWR_FLOWEY_STALK_EYES_HEIGHT);
    for (int at = 0; at < SWR_FLOWEY_STALK_EYE_STAMPS; at += 4)
        swrAddFloweyStalkEyePipes(pieces, pipe, 1, 1, at, swrMin(at + 4, SWR_FLOWEY_STALK_EYE_STAMPS));
    for (int y = 0; y < SWR_FLOWEY_STALK_EYES_HEIGHT; y += 15) swrAddFloweyStalkEyeBacking(pieces, backing, &behind, y, y + 15);
    checkSame(pieces->buffer, whole->buffer, (size_t) whole->width * whole->height * sizeof(uintpixel_t), "the stalks' eye pipes");
    swrFreeTexture(whole);
    swrFreeTexture(pieces);
    swrFreeTexture(backing);
    swrFreeTexture(leaves);
    swrFreeTexture(pipe);
}

static void checkFloweyArt(void)
{
    enum { WIDTH = 6, HEIGHT = 4 };
    const uintpixel_t colors[] = {0, 0xfc00, 0x83e0, 0x801f};
    SWTexture* texture = swrCreateTextureEx(NULL, 9, 5, false);
    texture->immutable = true;
    for (int y = 1; y < 5; ++y)
        for (int x = 1; x < 9; ++x)
            texture->buffer[y * 9 + x] = colors[(x - 1) / 2];
    uintpixel_t actual[WIDTH * HEIGHT] = {0};
    SWRenderer swr = {0};
    swr.fb = swr.mainFb = actual;
    swr.fbPitch = WIDTH;
    swr.portW = swr.maxX = WIDTH;
    swr.portH = swr.maxY = HEIGHT;
    swr.scaleX = swr.scaleY = 0.5f;
    swr.blendMode = bm_normal;
    if (!swrDrawFloweyArt(&swr.base, texture, 6, -2, -8, 4, 1, 1, 8, 4, SWR_FLOWEY_ART_ARM, 0xffffff) ||
        !swrDrawFloweyArt(&swr.base, texture, 6, 2, 8, 4, 1, 1, 8, 4, SWR_FLOWEY_ART_ARM, 0xffffff) ||
        !swrIsOpaque(actual[0]) || !swrIsOpaque(actual[1]) || actual[2] || actual[3] ||
        actual[WIDTH + 3] || actual[WIDTH + 4] != colors[1] ||
        actual[WIDTH + 5] != actual[0] || actual[3 * WIDTH + 5]) {
        fprintf(stderr, "FAIL: Flowey art opacity and mirrored clipping\n");
        exit(1);
    }
    checks += WIDTH * HEIGHT;
    uintpixel_t expected[WIDTH * HEIGHT];
    memcpy(expected, actual, sizeof(expected));
    for (unsigned shade = 0; shade < 256; ++shade) {
        uint32_t color = shade * 0x010101u;
        uintpixel_t tintColor = swrConvertPixel(color);
        memset(actual, 0, sizeof(actual));
        if (!swrDrawFloweyArt(&swr.base, texture, 6, -2, -8, 4, 1, 1, 8, 4, SWR_FLOWEY_ART_ARM, color) ||
            !swrDrawFloweyArt(&swr.base, texture, 6, 2, 8, 4, 1, 1, 8, 4, SWR_FLOWEY_ART_ARM, color)) {
            fprintf(stderr, "FAIL: cached Flowey fade rejected shade %u\n", shade);
            exit(1);
        }
        for (int i = 0; i < WIDTH * HEIGHT; ++i) {
            uintpixel_t faded = swrIsOpaque(expected[i]) ? tint(tintColor, expected[i]) : expected[i];
            if (actual[i] != faded) {
                fprintf(stderr, "FAIL: cached Flowey fade shade %u pixel %d\n", shade, i);
                exit(1);
            }
        }
        checks += WIDTH * HEIGHT;
    }
    swrFreeTexture(texture);
}

static void checkFloweyTvPalette(void)
{
    enum { WIDTH = 65, SOURCE_WIDTH = 90 };
    SWTexture* texture = swrCreateTextureEx(NULL, SOURCE_WIDTH, 2, false);
    texture->immutable = true;
    for (int i = 0; i < 2 * SOURCE_WIDTH; ++i)
        texture->buffer[i] = i % 3 ? 0x8000 : 0xffff;
    uintpixel_t actual[2 * WIDTH] = {0};
    SWRenderer swr = {0};
    swr.fb = swr.mainFb = actual;
    swr.fbPitch = swr.portW = swr.maxX = WIDTH;
    swr.portH = swr.maxY = 2;
    swr.scaleX = swr.scaleY = 0.5f;
    swr.blendMode = bm_normal;
    if (!swrDrawFloweyArt(&swr.base, texture, 0, 0, 130, 4, 0, 0, SOURCE_WIDTH, 2, SWR_FLOWEY_ART_SCREEN, 0xffffff))
        exit(1);
    int step = (SOURCE_WIDTH << 14) / WIDTH;
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < WIDTH; ++x) {
            if (actual[y * WIDTH + x] == texture->buffer[y * SOURCE_WIDTH + ((x * step) >> 14)]) continue;
            fprintf(stderr, "FAIL: Flowey TV nearest-neighbor palette\n");
            exit(1);
        }
    }
    checks += 2 * WIDTH;
    swrFreeTexture(texture);
}

static void checkFloweyStalkHalf(void)
{
    enum { WIDTH = 4, HEIGHT = 3, TEX_WIDTH = 8, TEX_HEIGHT = 6 };
    const uintpixel_t colors[] = { 0xfc00, 0x83e0, 0x801f };
    SWTexture* texture = swrCreateTextureEx(NULL, TEX_WIDTH, TEX_HEIGHT, false);
    texture->immutable = true;
    // A loaded item sets its half-size phase from where its art starts inside the border (#61): here, 1 each way.
    texture->halfPhaseX = texture->halfPhaseY = 1;
    for (int y = 1; y < 5; ++y)
        for (int x = 1; x < 7; ++x)
            texture->buffer[y * TEX_WIDTH + x] = colors[(x - 1) / 2];
    uintpixel_t actual[WIDTH * HEIGHT] = {0};
    SWRenderer swr = {0};
    swr.fb = swr.mainFb = actual;
    swr.fbPitch = WIDTH;
    swr.portW = swr.maxX = WIDTH;
    swr.portH = swr.maxY = HEIGHT;
    swr.scaleX = swr.scaleY = 0.5f;
    swr.blendMode = bm_normal;
    const uint32_t shade = 0x999999;
    uintpixel_t tintColor = swrConvertPixel(shade);
    if (!swrDrawFloweyStalkHalf(&swr.base, texture, 4, -2, 1, 1, 6, 4, true, 0xffffff, 0, NULL) ||
        !swrDrawFloweyStalkHalf(&swr.base, texture, 4, 2, 1, 1, 6, 4, false, shade, 0, NULL) ||
        actual[0] != colors[1] || actual[1] != colors[0] || actual[2] || actual[3] ||
        actual[6] != tint(tintColor, colors[0]) || actual[7] != tint(tintColor, colors[1]) ||
        actual[10] != tint(tintColor, colors[0]) || actual[11] != tint(tintColor, colors[1])) {
        fprintf(stderr, "FAIL: Flowey stalk half-size cache and clipping\n");
        exit(1);
    }
    uintpixel_t packedPixels[] = { colors[0], colors[1], colors[2], colors[0], colors[1], colors[2] };
    SWTexture packed = { .buffer = packedPixels, .width = 3, .height = 2, .solid = 2 };
    uintpixel_t baked[WIDTH * HEIGHT] = {0};
    swr.fb = swr.mainFb = baked;
    if (!swrDrawPackedFloweyStalk(&swr.base, &packed, 4, -2, true, 0xffffff) ||
        !swrDrawPackedFloweyStalk(&swr.base, &packed, 4, 2, false, shade) ||
        memcmp(actual, baked, sizeof(actual)) != 0) {
        fprintf(stderr, "FAIL: baked Flowey stalk differs from runtime sampling\n");
        exit(1);
    }
    checks += 2 * WIDTH * HEIGHT;
    swrFreeTexture(texture);
}

static void checkBackdropRows(void)
{
    enum { WIDTH = 112, HEIGHT = 140, SRC_W = 171, SRC_H = 275 };
    static uintpixel_t actual[WIDTH * HEIGHT], expected[WIDTH * HEIGHT];
    SWTexture* texture = swrCreateTextureEx(NULL, SRC_W + 2, SRC_H + 2, false);
    texture->immutable = true;
    for (int y = 0; y < SRC_H + 2; ++y) {
        for (int x = 0; x < SRC_W + 2; ++x) {
            if (x >= y % 9 && (x > 70 || (x + 2 * y) % 11 != 0))
                texture->buffer[y * (SRC_W + 2) + x] = (uintpixel_t) (0x8000 | ((x * 37 + y * 571) & 0x7fff));
        }
    }
    SWTexture* referenceTexture = swrCopyTexture(texture);
    SWRenderer batch = {0};
    batch.fb = batch.mainFb = actual;
    batch.fbPitch = WIDTH;
    batch.portW = batch.maxX = WIDTH;
    batch.portH = batch.maxY = HEIGHT;
    batch.blendMode = bm_normal;
    SWRenderer reference = batch;
    reference.fb = reference.mainFb = expected;
    swrFavorSpeed = swrSmoothMinify = true;
    const int placements[][4] = {
        {2, 3, 86, 129}, {38, 24, 86, 135}, {38, -8, 86, 130},
        {-3, 1, 86, 134}, {1, 2, 84, 134},
    };
    const void* cache = NULL;
    for (int i = 0; i < (int) (sizeof(placements) / sizeof(placements[0])); ++i) {
        int dx = placements[i][0], dy = placements[i][1], dw = placements[i][2], dh = placements[i][3];
        for (int n = 0; n < WIDTH * HEIGHT; ++n)
            actual[n] = expected[n] = (uintpixel_t) (0x8000 | ((n * 7919) & 0x7fff));
        swrDrawSpriteInternal(&batch.base, dx, dy, dw, dh, texture, 1, 1, SRC_W, SRC_H,
                              0xffff, 256, false, SWR_CONTRAST_NONE);
        swrDrawSpriteInternal(&reference.base, dx, dy, dw, dh, referenceTexture, 1, 1, SRC_W, SRC_H,
                              0xffff, 256, false, SWR_CONTRAST_NONE);
        if (i == 0) cache = texture->boxRows;
        if (cache == NULL || texture->boxRows != cache || memcmp(actual, expected, sizeof(actual))) {
            fprintf(stderr, "FAIL: backdrop box row draw %d\n", i);
            exit(1);
        }
        checks += WIDTH * HEIGHT;
    }
    swrFavorSpeed = swrSmoothMinify = false;
    swrFreeTexture(referenceTexture);
    swrFreeTexture(texture);
}

static void checkPipeLayers(void)
{
    enum { WIDTH = 200, HEIGHT = 156, SRC_W = 190, SRC_H = 181 };
    static uintpixel_t actual[WIDTH * HEIGHT], expected[WIDTH * HEIGHT];
    SWTexture* texture = swrCreateTextureEx(NULL, SRC_W, SRC_H, false);
    texture->immutable = true;
    for (int y = 0; y < SRC_H; ++y) {
        for (int x = 0; x < SRC_W; ++x) {
            if (x > 9 + y % 23 && x < SRC_W - 6 - y % 29 && (x + 2 * y) % 31 != 0)
                texture->buffer[y * SRC_W + x] = (uintpixel_t) (0x8000 | ((x * 57 + y * 277) & 0x7fff));
        }
    }
    for (int speed = 0; speed < 2; ++speed) {
        swrFavorSpeed = swrSmoothMinify = speed != 0;
        for (int flip = 0; flip < 2; ++flip) {
            for (int interrupt = 0; interrupt < 2; ++interrupt) {
                SWRenderer batch = {0};
                batch.fb = batch.mainFb = actual;
                batch.fbPitch = WIDTH;
                batch.portX = batch.viewX = 7;
                batch.portY = batch.viewY = 3;
                batch.maxX = WIDTH - 4;
                batch.maxY = HEIGHT - 6;
                batch.portW = batch.maxX - batch.portX;
                batch.portH = batch.maxY - batch.portY;
                batch.scaleX = batch.scaleY = 1.0f;
                batch.blendMode = bm_normal;
                batch.overlayMergeAllowed = true;
                SWRenderer reference = batch;
                reference.fb = reference.mainFb = expected;
                SWTexture* referenceTexture = swrCopyTexture(texture);
                referenceTexture->immutable = true;
                for (int i = 0; i < WIDTH * HEIGHT; ++i)
                    actual[i] = expected[i] = (uintpixel_t) (0x8000 | ((i * 7919) & 0x7fff));
                for (int layer = 0; layer < 3; ++layer) {
                    int w = (speed ? 95 : 190) + layer - 1;
                    int h = speed ? 91 : 181;
                    int x = (flip ? 73 + w - layer * 10 : -10 + layer * 11);
                    int y = -5 + layer * 7;
                    uint32_t tint = layer == 2 ? 0xffffff : 0x999999;
                    swrDrawSprite(&batch.base, x, y, flip ? -w : w, h, texture, 0, 0, SRC_W, SRC_H, tint, 1.0f);
                    swrDrawSpriteInternal(&reference.base, x, y, flip ? -w : w, h, referenceTexture,
                                          0, 0, SRC_W, SRC_H, swrConvertPixel(tint), 256, false, SWR_CONTRAST_NONE);
                    int pending = interrupt && layer == 2 ? 1 : (layer + 1) % 3;
                    if (batch.pipeCount != pending) exit(1);
                    if (interrupt && layer == 1) swrOverlayFlush(&batch);
                }
                swrOverlayFlush(&batch);
                swrOverlayFlush(&reference);
                if (memcmp(actual, expected, sizeof(actual))) {
                    fprintf(stderr, "FAIL: pipe composite speed=%d flip=%d interrupted=%d\n", speed, flip, interrupt);
                    exit(1);
                }
                checks += WIDTH * HEIGHT;
                swrFreeTexture(referenceTexture);
            }
        }
    }
    swrFavorSpeed = swrSmoothMinify = false;
    swrFreeTexture(texture);
}

static void checkBoxSampleSpan(void)
{
    enum { UNIT = 1 << 14, WIDTH = 96 };
    const uint16_t bounds[] = { 4, 25, 18, 52, 0, 0 };
    for (int a = 0; a < 3; ++a) {
        for (int rows = 1; rows <= 2; ++rows) {
            int b = rows == 2 && a < 2 ? a + 1 : -1;
            for (int left = 0; left < 54; left += 3) {
                for (int right = left; right < 55; right += 5) {
                    for (int step = 25000; step < 50000; step += 4223) {
                        int from = 0, to = WIDTH;
                        swrBoxSampleSpan(bounds, a, b, left, right, step, UNIT, &from, &to);
                        for (int x = 0; x < WIDTH; ++x) {
                            int col = left + x * step / UNIT;
                            bool touched = false;
                            for (int k = 0; k < 2; ++k) {
                                int row = k == 0 ? a : b;
                                if (row < 0) continue;
                                for (int tap = col; tap <= col + 1 && tap <= right; ++tap)
                                    touched |= tap >= bounds[2 * row] && tap < bounds[2 * row + 1];
                            }
                            if (touched && (x < from || x >= to)) {
                                fprintf(stderr, "FAIL: box sample excluded opaque tap at %d\n", x);
                                exit(1);
                            }
                            ++checks;
                        }
                    }
                }
            }
        }
    }
    int from = 0, to = WIDTH;
    swrBoxSampleSpan(bounds, 0, 1, 2, 95, UNIT * 2, UNIT, &from, &to);
    if (from != 1 || to != 25) exit(1);
}

static void checkPointSampleSpan(void)
{
    enum { UNIT = 1 << 14, WIDTH = 19 };
    for (int flip = 0; flip < 2; ++flip) {
        for (int left = 0; left < 62; left += 3) {
            for (int end = left; end <= 65; end += 5) {
                for (int step = UNIT; step <= 3 * UNIT; step += 4097) {
                    const uint16_t bounds[] = { (uint16_t) left, (uint16_t) end };
                    int from = 0, to = WIDTH;
                    swrPointSampleSpan(bounds, 7, WIDTH, step, UNIT, flip != 0, &from, &to);
                    for (int x = 0; x < WIDTH; ++x) {
                        int col = 7 + (flip ? WIDTH - 1 - x : x) * step / UNIT;
                        if ((col >= left && col < end) != (x >= from && x < to)) {
                            fprintf(stderr, "FAIL: point sample span flip=%d at %d\n", flip, x);
                            exit(1);
                        }
                        ++checks;
                    }
                }
            }
        }
    }
}

static void checkTranslatedRotation(int sourceWidth, int sourceHeight, bool eye)
{
    enum { WIDTH = 64, HEIGHT = 56 };
    int texWidth = sourceWidth + 2, texHeight = sourceHeight + 2;
    uintpixel_t source[47 * 42];
    uintpixel_t actual[WIDTH * HEIGHT], expected[WIDTH * HEIGHT];
    for (int i = 0; i < texWidth * texHeight; ++i)
        source[i] = (i % 7 < 3) ? 0 : (uintpixel_t) (0x8000 | ((i * 491) & 0x7fff));
    SWTexture texture = { .buffer = source, .width = (uint16_t) texWidth, .height = (uint16_t) texHeight, .immutable = true };
    SWRenderer swr = {0};
    swr.fb = swr.mainFb = actual;
    swr.fbPitch = WIDTH;
    swr.portX = 2;
    swr.portY = 3;
    swr.maxX = WIDTH - 2;
    swr.maxY = HEIGHT - 3;
    swr.portW = swr.maxX - swr.portX;
    swr.portH = swr.maxY - swr.portY;
    swr.viewX = swr.portX;
    swr.viewY = swr.portY;
    swr.scaleX = swr.scaleY = 1.0f;
    swr.blendMode = bm_normal;

    static const int places[][2] = { {18, 12}, {-9, 2}, {56, 45}, {3, -7} };
    for (int flip = 0; flip < 2; ++flip) {
        for (unsigned i = 0; i < sizeof(places) / sizeof(places[0]); ++i) {
            SWDirtyBuffer dirty = { .width = WIDTH, .height = HEIGHT };
            swr.dirtyMark = &dirty;
            for (int j = 0; j < WIDTH * HEIGHT; ++j)
                actual[j] = expected[j] = (uintpixel_t) (0x8000 | ((j * 7919) & 0x7fff));
            int w = eye ? 20 : flip ? 22 : 23, h = eye ? 20 : 16;
            int x = places[i][0] + (flip ? w : 0), y = places[i][1];
            int width = flip ? -w : w;
            uint32_t color = eye ? 0xffffff : 0x808080;
            float px = eye ? 10.0f : 10.5f, py = eye ? 10.0f : 8.0f;
            swr.fb = actual;
            swrDrawSpriteRotated(&swr.base, x, y, width, h, &texture, 1, 1, sourceWidth, sourceHeight,
                                 color, 1.0f, 37.0f, px, py, false);
            swr.fb = expected;
            swrDrawSpriteRotatedInternal(&swr.base, x, y, width, h, &texture, 1, 1, sourceWidth, sourceHeight,
                                         swrConvertPixel(color), 256, 37.0f, px, py, NULL, false);
            SWRotatedRasterCache* cache = eye ? texture.eyeRasters : texture.rotatedRasters;
            if (memcmp(actual, expected, sizeof(actual)) || cache == NULL || cache->count != flip + 1) {
                fprintf(stderr, "FAIL: translated raster flip=%d placement=%u\n", flip, i);
                exit(1);
            }
            for (int j = 0; j < WIDTH * HEIGHT; ++j) {
                uintpixel_t under = (uintpixel_t) (0x8000 | ((j * 7919) & 0x7fff));
                int row = (j / WIDTH) >> SWR_DIRTY_TILE_H_SHIFT;
                uint32_t tile = 1u << ((j % WIDTH) >> SWR_DIRTY_TILE_W_SHIFT);
                if (actual[j] != under && !(dirty.rows[row] & tile)) {
                    fprintf(stderr, "FAIL: translated raster missed dirty tile at pixel %d\n", j);
                    exit(1);
                }
            }
            checks += WIDTH * HEIGHT;
        }
    }
    swrFreeRotatedRasters(&texture);
    if (texture.rotatedRasters != NULL || texture.eyeRasters != NULL || swrRotatedRasterBytes != 0) exit(1);
}

static void checkStationaryVine(bool speedVine)
{
    enum { WIDTH = 112, HEIGHT = 96, SRC_W = 513, SRC_H = 35 };
    uintpixel_t source[SRC_W * SRC_H], actual[WIDTH * HEIGHT], expected[WIDTH * HEIGHT];
    for (int i = 0; i < SRC_W * SRC_H; ++i)
        source[i] = i % 9 < 3 ? 0 : (uintpixel_t) (0x8000 | ((i * 491) & 0x7fff));
    SWTexture texture = { .buffer = source, .width = SRC_W, .height = SRC_H, .immutable = true };
    SWRenderer swr = {0};
    swr.fbPitch = WIDTH;
    swr.scaleX = swr.scaleY = 1.0f;
    swr.blendMode = bm_normal;
    swr.portH = swr.maxY = HEIGHT;
    const uint32_t tints[] = {0xffffff, 0xffa0a0, 0xffcfcf, 0xffeaea};
    for (int frame = 0; frame < 4; ++frame) {
        swr.frameCounter = (uint32_t) frame;
        swr.portX = swr.viewX = frame < 2 ? 0 : 15;
        swr.maxX = WIDTH;
        swr.portW = WIDTH - swr.portX;
        for (int i = 0; i < WIDTH * HEIGHT; ++i)
            actual[i] = expected[i] = (uintpixel_t) (0x8000 | ((i * 7919) & 0x7fff));
        swr.fb = swr.mainFb = actual;
        uint32_t color = speedVine ? tints[frame] : 0xffffff;
        swrDrawSpriteRotated(&swr.base, -10, 70, 256, 17, &texture, 1, 1, 511, 33,
                             color, 1.0f, 37.2f, 6.5f, 5.5f, speedVine);
        swr.fb = expected;
        swrDrawSpriteRotatedInternal(&swr.base, -10, 70, 256, 17, &texture, 1, 1, 511, 33,
                                     swrConvertPixel(color), 256, 37.2f, 6.5f, 5.5f, NULL, false);
        if (memcmp(actual, expected, sizeof(actual)) || texture.stationaryRasters == NULL ||
            texture.stationaryRasters->count != 1 + frame / 2) {
            fprintf(stderr, "FAIL: stationary vine speed=%d frame=%d\n", speedVine, frame);
            exit(1);
        }
        checks += WIDTH * HEIGHT;
    }
    swrFreeRotatedRasters(&texture);
    if (texture.stationaryRasters != NULL || swrRotatedRasterBytes != 0) exit(1);
}

static void checkShakenVine(void)
{
    enum { WIDTH = 320, HEIGHT = 240, PITCH = 322, SRC_W = 513, SRC_H = 35 };
    uintpixel_t* source = malloc(SRC_W * SRC_H * sizeof(*source));
    uintpixel_t* actual = malloc(PITCH * HEIGHT * sizeof(*actual));
    uintpixel_t* expected = malloc(PITCH * HEIGHT * sizeof(*expected));
    if (source == NULL || actual == NULL || expected == NULL) exit(1);
    for (int i = 0; i < SRC_W * SRC_H; ++i)
        source[i] = i % 9 < 3 ? 0 : (uintpixel_t) (0x8000 | ((i * 491) & 0x7fff));
    SWTexture texture = { .buffer = source, .width = SRC_W, .height = SRC_H, .immutable = true };
    SWRenderer swr = {0};
    swr.fbPitch = PITCH;
    swr.scaleX = swr.scaleY = 0.5f;
    swr.blendMode = bm_normal;
    // A padded framebuffer exercises the full-detail stationary cache.
    // The tightly packed 320x240 target uses the paired Speed sampler.
    swr.portW = swr.maxX = WIDTH;
    swr.portH = swr.maxY = HEIGHT;
    const int offsets[] = { 0, 4, -4, 3, -3, 8, -8, 0 };
    const uint32_t tints[] = {0xffffff, 0xffa0a0, 0xffcfcf, 0xffeaea};
    for (unsigned frame = 0; frame < sizeof(offsets) / sizeof(offsets[0]); ++frame) {
        swr.frameCounter = frame;
        swr.viewX = offsets[frame];
        swr.viewY = offsets[sizeof(offsets) / sizeof(offsets[0]) - 1 - frame];
        for (int i = 0; i < PITCH * HEIGHT; ++i)
            actual[i] = expected[i] = (uintpixel_t) (0x8000 | ((i * 7919) & 0x7fff));
        const uint32_t color = tints[frame % 4];
        const float angle = 263.271f;
        swr.fb = swr.mainFb = actual;
        swrDrawSpriteRotated(&swr.base, 17.0f, 181.0f, 511, 33, &texture, 1, 1, 511, 33,
                             color, 1.0f, angle, 13.0f, 11.0f, true);
        swr.fb = expected;
        swrDrawSpriteRotatedInternal(&swr.base, swrFloor((17.0f - swr.viewX) * 0.5f),
                                     swrFloor((181.0f - swr.viewY) * 0.5f), 256, 17, &texture, 1, 1, 511, 33,
                                     swrConvertPixel(color), 256, angle, 6.5f, 5.5f, NULL, false);
        if (memcmp(actual, expected, PITCH * HEIGHT * sizeof(*actual)) ||
            texture.stationaryRasters == NULL || texture.stationaryRasters->count != 1) {
            fprintf(stderr, "FAIL: shaken vine output or cache reuse on frame %u\n", frame);
            exit(1);
        }
        checks += PITCH * HEIGHT;
    }
    swrFreeRotatedRasters(&texture);
    if (texture.stationaryRasters != NULL || swrRotatedRasterBytes != 0) exit(1);
    free(expected);
    free(actual);
    free(source);
}

// A stopped vine under a shaking camera, drawn as any turned sprite: from the raster made where it stopped, moved by
// whole pixels, with what comes in at the edges drawn anew. Each frame has to be what a plain draw gives, also when the
// vine fades; a faint draw makes no raster of its own.
static void checkMovedVine(void)
{
    enum { WIDTH = 320, HEIGHT = 240, SRC_W = 513, SRC_H = 35 };
    static uintpixel_t source[SRC_W * SRC_H], actual[WIDTH * HEIGHT], expected[WIDTH * HEIGHT];
    static const int places[][2] = { {34, 362}, {600, 470}, {10, 6}, {320, 482}, {636, 90}, {-4, 200} };
    static const int shakes[][2] = { {0, 0}, {4, -6}, {-5, 3}, {0, 6}, {-6, 0}, {16, 16}, {-16, -15}, {2, 0}, {0, 0}, {40, 0} };
    static const uint32_t tints[] = {0xffffff, 0xffa0a0, 0xffcfcf};
    static const float fades[] = {0.99f, 0.9f, 0.5f, 0.31f, 0.1f, 0.016f, 0.004f, 0.0f};
    for (int i = 0; i < SRC_W * SRC_H; ++i)
        source[i] = i % 9 < 2 ? 0 : (uintpixel_t) (0x8000 | ((i * 491) & 0x7fff));
    for (int angle = 0; angle < 24; ++angle) {
        float turn = angle * 15.0f + 0.271f * (float) (angle % 5);
        const int* place = places[angle % 6];
        SWTexture texture = { .buffer = source, .width = SRC_W, .height = SRC_H, .immutable = true };
        SWRenderer swr = {0};
        swr.fbPitch = WIDTH;
        swr.scaleX = swr.scaleY = 0.5f;
        swr.blendMode = bm_normal;
        swr.portW = swr.maxX = WIDTH;
        swr.portH = swr.maxY = HEIGHT;
        enum { SHAKES = sizeof(shakes) / sizeof(shakes[0]), FADES = sizeof(fades) / sizeof(fades[0]) };
        for (unsigned drawn = 0; drawn < SHAKES * (1 + FADES); ++drawn) {
            unsigned frame = drawn % SHAKES;
            float alpha = drawn < SHAKES ? 1.0f : fades[drawn / SHAKES - 1];
            int before = texture.stationaryRasters == NULL ? 0 : texture.stationaryRasters->count;
            swr.frameCounter = drawn;
            swr.viewX = shakes[frame][0];
            swr.viewY = shakes[frame][1];
            for (int i = 0; i < WIDTH * HEIGHT; ++i)
                actual[i] = expected[i] = (uintpixel_t) (0x8000 | ((i * 7919) & 0x7fff));
            uint32_t color = tints[frame % 3];
            swr.fb = swr.mainFb = actual;
            swrDrawSpriteRotated(&swr.base, (float) place[0], (float) place[1], 511, 33, &texture, 1, 1, 511, 33,
                                 color, alpha, turn, 13.0f, 11.0f, false);
            swr.fb = swr.mainFb = expected;
            swrDrawSpriteRotatedInternal(&swr.base, swrFloor((place[0] - swr.viewX) * 0.5f),
                                         swrFloor((place[1] - swr.viewY) * 0.5f), 256, 17, &texture, 1, 1, 511, 33,
                                         swrConvertPixel(color), swrIntAlpha(alpha), turn, 6.5f, 5.5f, NULL, false);
            // Too far away at the end: a raster of its own.
            int kept = texture.stationaryRasters == NULL ? 0 : texture.stationaryRasters->count;
            int most = drawn >= SHAKES ? before : shakes[frame][0] == 40 ? 2 : 1;
            if (memcmp(actual, expected, sizeof(actual)) || kept > most ||
                swr.portX != 0 || swr.portY != 0 || swr.portW != WIDTH || swr.portH != HEIGHT ||
                swr.maxX != WIDTH || swr.maxY != HEIGHT) {
                fprintf(stderr, "FAIL: moved vine at %g degrees, frame %u, opacity %g, %d kept\n", turn, frame, alpha, kept);
                exit(1);
            }
            checks += WIDTH * HEIGHT;
        }
        // The ones that point into the picture have to have been kept, or nothing was moved here.
        if (angle == 1 && texture.stationaryRasters == NULL) exit(1);
        swrFreeRotatedRasters(&texture);
    }
    if (swrRotatedRasterBytes != 0) exit(1);
}

static void checkGrowingVine(void)
{
    enum { WIDTH = 112, HEIGHT = 96, SRC_W = 511, SRC_H = 33 };
    uintpixel_t source[SRC_W * SRC_H], actual[WIDTH * HEIGHT], expected[WIDTH * HEIGHT];
    for (int i = 0; i < SRC_W * SRC_H; ++i) {
        int x = i % SRC_W, y = i / SRC_W;
        // Vary the opaque rows by column and leave whole empty blocks.
        // Keep a lone opaque texel in the last, partial column block.
        bool opaque = (x / 32) % 3 != 1 && y >= x / 32 && y < x / 32 + 13 && i % 9 >= 3;
        opaque |= x == SRC_W - 1 && y == SRC_H - 1;
        source[i] = opaque ? (uintpixel_t) (0x8000 | ((i * 491) & 0x7fff)) : 0;
    }
    SWTexture texture = { .buffer = source, .width = SRC_W, .height = SRC_H, .immutable = true };
    SWRenderer swr = {0};
    swr.fbPitch = WIDTH;
    swr.scaleX = swr.scaleY = 0.5f;
    swr.portX = 2;
    swr.portY = 3;
    swr.maxX = WIDTH;
    swr.maxY = HEIGHT;
    swr.portW = WIDTH - swr.portX;
    swr.portH = HEIGHT - swr.portY;
    swr.blendMode = bm_normal;
    const int widths[] = {36, 63, 64, 65, 66, 87, 107, 128, 148, 169, 189, 210, 230, 250, 271};
    const float angles[] = {45.0f, 49.0f, 67.25f, 83.6f, 89.999f, 90.0f, 90.001f,
                            120.0f, 135.0f, 225.0f, 231.54f, 254.88f, 269.999f, 270.0f,
                            270.001f, 278.4f, 311.01f, 315.0f};
    const int positions[] = {-9, 45, 102};
    const uint32_t colors[] = {0xffa0a0, 0x808080, 0xffffff};
    for (unsigned a = 0; a < sizeof(angles) / sizeof(angles[0]); ++a) {
        for (unsigned i = 0; i < sizeof(widths) / sizeof(widths[0]); ++i) {
            int w = widths[i], x = positions[(i + a / 3) % 3], y = angles[a] < 180.0f ? 80 : -14;
            uintpixel_t tintColor = swrConvertPixel(colors[(i + a) % 3]);
            float pivot = w * (13.0f / SRC_W);
            for (int j = 0; j < WIDTH * HEIGHT; ++j)
                actual[j] = expected[j] = (uintpixel_t) (0x8000 | ((j * 7919) & 0x7fff));
            swr.fb = swr.mainFb = actual;
            swrDrawSpriteRotatedInternal(&swr.base, x, y, w, 17, &texture, 0, 0, SRC_W, SRC_H,
                                         tintColor, 256, angles[a], pivot, 5.5f, NULL, true);
            swr.fb = expected;
            swrDrawSpriteRotatedInternal(&swr.base, x, y, w, 17, &texture, 0, 0, SRC_W, SRC_H,
                                         tintColor, 256, angles[a], pivot, 5.5f, NULL, false);
            if (memcmp(actual, expected, sizeof(actual)) || texture.vineGrowthRows == NULL) {
                fprintf(stderr, "FAIL: growing vine angle=%g width=%d\n", (double) angles[a], w);
                exit(1);
            }
            checks += WIDTH * HEIGHT;
        }
    }
    swrFreeRotatedRasters(&texture);
    if (texture.vineGrowthRows != NULL) exit(1);
}

static void checkHalfTint(void)
{
    for (unsigned src = 0; src <= 0xffff; src++) {
        uintpixel_t expected = tint(0xc210, (uintpixel_t) src);
        if (swrTintHalf((uintpixel_t) src) != expected) {
            fprintf(stderr, "FAIL: half tint src=%x\n", src);
            exit(1);
        }
        ++checks;
    }
}

static void checkDoubledSprite(void)
{
    enum { SRC_PITCH = 9, DST_PITCH = 20, ROWS = 10 };
    uintpixel_t source[SRC_PITCH * ROWS];
    _Alignas(uint32_t) uintpixel_t actual[DST_PITCH * ROWS];
    uintpixel_t expected[DST_PITCH * ROWS];
    for (int i = 0; i < SRC_PITCH * ROWS; i++)
        source[i] = (uintpixel_t) ((i % 3 ? 0x8000 : 0) | ((i * 491) & 0x7fff));

    for (int width = 2; width <= 16; width += 2) {
        for (int height = 1; height <= 8; height++) {
            for (int flip = 0; flip < 2; flip++) {
                for (int i = 0; i < DST_PITCH * ROWS; i++)
                    actual[i] = expected[i] = (uintpixel_t) (i * 7919);
                for (int y = 0; y < height; y++) {
                    for (int x = 0; x < width; x++) {
                        int col = flip ? width - 1 - x : x;
                        uintpixel_t texel = source[(1 + y / 2) * SRC_PITCH + 1 + col / 2];
                        if (swrIsOpaque(texel)) expected[(1 + y) * DST_PITCH + 2 + x] = texel;
                    }
                }
                swrCopyDoubledSprite(actual + DST_PITCH + 2, DST_PITCH, source + SRC_PITCH + 1,
                                     SRC_PITCH, width, height, flip != 0);
                if (memcmp(actual, expected, sizeof(actual))) {
                    fprintf(stderr, "FAIL: doubled sprite width=%d height=%d flip=%d\n", width, height, flip);
                    exit(1);
                }
                checks += DST_PITCH * ROWS;
            }
        }
    }
}

static void checkTintedDoubledSprite(void)
{
    enum { SRC_PITCH = 10, SRC_ROWS = 10, MAX_PITCH = 20, DST_ROWS = 13 };
    uintpixel_t source[SRC_PITCH * SRC_ROWS];
    _Alignas(uint32_t) uintpixel_t actual[MAX_PITCH * DST_ROWS], reference[MAX_PITCH * DST_ROWS];
    SWTexture texture = {0};
    texture.buffer = source;
    texture.width = SRC_PITCH;
    texture.height = SRC_ROWS;
    for (int i = 0; i < SRC_PITCH * SRC_ROWS; i++)
        source[i] = (uintpixel_t) ((i % 3 ? 0x8000 : 0) | ((i * 491) & 0x7fff));

    for (int pitch = 19; pitch <= MAX_PITCH; pitch++) {
        for (int x = -2; x <= 3; x++) {
            for (int clip = 0; clip < 2; clip++) {
                for (int flip = 0; flip < 2; flip++) {
                    for (int i = 0; i < MAX_PITCH * DST_ROWS; i++)
                        actual[i] = reference[i] = (uintpixel_t) (i * 7919);
                    SWRenderer swr = {0};
                    swr.portW = swr.maxX = 13 + clip;
                    swr.portH = swr.maxY = 10 + clip;
                    swr.fbPitch = (uint16_t) pitch;
                    swr.blendMode = bm_normal;
                    int dx = x + (flip ? 16 : 0);
                    int dw = flip ? -16 : 16;
                    swr.fb = swr.mainFb = reference;
                    texture.immutable = false; // Use the scalar renderer as the oracle.
                    swrDrawSpriteInternal(&swr.base, dx, 1, dw, 16, &texture, 1, 1, 8, 8, 0xda95, 256, false, SWR_CONTRAST_NONE);
                    swr.fb = swr.mainFb = actual;
                    texture.immutable = true;
                    swrProbePath = 0;
                    swrDrawSpriteInternal(&swr.base, dx, 1, dw, 16, &texture, 1, 1, 8, 8, 0xda95, 256, false, SWR_CONTRAST_NONE);
                    if (swrProbePath != SWR_PROBE_PATH_TINTED_DOUBLED || memcmp(actual, reference, sizeof(actual))) {
                        fprintf(stderr, "FAIL: tinted doubled sprite at x=%d pitch=%d clip=%d flip=%d (path=%d)\n",
                                x, pitch, clip, flip, swrProbePath);
                        exit(1);
                    }
                    checks += MAX_PITCH * DST_ROWS;
                }
            }
        }
    }
}

static void checkHalfBlend(void)
{
    // The packed average must never carry across channels or use the opacity bit.
    for (unsigned i = 0; i < 65536; i++) {
        for (unsigned c = 0; c < 32; c++) {
            uintpixel_t src = (uintpixel_t) (0x8000u | (c << 10) | ((31u - c) << 5) | c);
            uintpixel_t expected = (uintpixel_t) i;
            alphaBlend(&expected, src, bm_normal, 128);
            if (swrBlendHalf((uintpixel_t) i, src) != expected) {
                fprintf(stderr, "FAIL: half blend dst=%x src=%x\n", i, (unsigned) src);
                exit(1);
            }
            ++checks;
        }
    }
    // Accuracy takes swrBlendHalf for translucent rows at 128 too, so it must give what swrBlendPremultiplied gives
    // there, for every destination and a spread of opaque sources.
    for (unsigned i = 0; i < 65536; i++) {
        for (unsigned s = 0x8000u; s < 0x10000u; s += 0x95u) {
            uintpixel_t src = (uintpixel_t) s;
            uintpixel_t expected = swrBlendPremultiplied((uintpixel_t) i, swrSpreadRedBlue(src) * 128u, swrGreen(src) * 128u, 128u);
            if (swrBlendHalf((uintpixel_t) i, src) != expected) {
                fprintf(stderr, "FAIL: half blend against premultiplied dst=%x src=%x\n", i, (unsigned) src);
                exit(1);
            }
            ++checks;
        }
    }
}

static void checkRow(int offset, int width, int alpha, uintpixel_t color, unsigned first)
{
    enum { COUNT = 260 };
    uintpixel_t actual[COUNT], expected[COUNT];
    for (unsigned i = 0; i < COUNT; i++)
        actual[i] = expected[i] = (uintpixel_t) (first + i);
    SWRenderer swr = {0};
    swr.fb = actual;
    swr.fbPitch = COUNT;
    swr.portX = offset;
    swr.maxX = offset + width;
    swr.maxY = 1;
    swr.blendMode = bm_normal;
    for (int i = offset; i < offset + width; i++)
        alphaBlend(&expected[i], color, bm_normal, alpha);
    swrDrawHLineInt(&swr.base, offset - 2, 0, width + 4, color, color, alpha);
    if (negativeControl) actual[offset] ^= 1;
    if (memcmp(actual, expected, sizeof(actual))) {
        fprintf(stderr, "FAIL: offset=%d width=%d alpha=%d color=%x first=%u\n",
                offset, width, alpha, color, first);
        exit(1);
    }
    checks += COUNT;
}

static void checkPitch(int pitch, int alpha, uintpixel_t color, int pattern)
{
    uintpixel_t actual[5 * 24], expected[5 * 24];
    for (unsigned i = 0; i < sizeof(actual) / sizeof(actual[0]); i++) {
        uintpixel_t under = pattern == 0 ? 0x8000 : pattern == 1 ? 0xffff :
                            pattern == 2 ? (i & 1 ? 0x7fff : 0x8421) : (uintpixel_t) (i * 7919);
        actual[i] = expected[i] = under;
    }
    SWRenderer swr = {0};
    swr.fb = actual;
    swr.fbPitch = (uint16_t) pitch;
    swr.portX = 2;
    swr.maxX = 21;
    swr.portY = 1;
    swr.maxY = 4;
    swr.blendMode = bm_normal;
    for (int y = 1; y < 4; y++)
        for (int x = 2; x < 21; x++)
            alphaBlend(&expected[y * pitch + x], color, bm_normal, alpha);
    for (int y = 0; y < 5; y++)
        swrDrawHLineInt(&swr.base, -1, y, 25, color, color, alpha);
    if (memcmp(actual, expected, sizeof(actual))) {
        fprintf(stderr, "FAIL: pitch=%d alpha=%d color=%x pattern=%d\n", pitch, alpha, color, pattern);
        exit(1);
    }
    checks += sizeof(actual) / sizeof(actual[0]);
}

static int randomBelow(unsigned* seed, int limit)
{
    *seed = *seed * 1103515245u + 12345u;
    return (int) (*seed >> 16) % limit;
}

// Frames of a scrolling two-pass grid with fills and sprites over it, drawn with rows left out where the
// last frame's fill covered them and drawn whole: the buffers must agree at the end of every frame.
static void checkCoveredRows(void)
{
    enum { WIDTH = 160, HEIGHT = 96, SIDE = 25, FRAMES = 4000 };
    static uintpixel_t actual[WIDTH * HEIGHT], expected[WIDTH * HEIGHT];
    uintpixel_t cells[SIDE * SIDE], dots[12 * 12];
    for (int i = 0; i < SIDE * SIDE; ++i) cells[i] = i % SIDE == 3 || i / SIDE == 5 ? 0xd00d : 0;
    for (int i = 0; i < 12 * 12; ++i) dots[i] = i % 5 ? (uintpixel_t) (0x8000 | i * 211) : 0;
    SWTexture* grid = swrCreateTextureEx(NULL, SIDE, SIDE, false);
    SWTexture* sprite = swrCreateTextureEx(NULL, 12, 12, false);
    memcpy(grid->buffer, cells, sizeof(cells));
    memcpy(sprite->buffer, dots, sizeof(dots));
    grid->immutable = sprite->immutable = true;
    unsigned seed = 172, owed = 0, dropped = 0, after = 0;
    int panel = 60;
    for (int frame = 0; frame < FRAMES; ++frame) {
        for (int i = 0; i < WIDTH * HEIGHT; ++i) {
            actual[i] = 0xfc1f; // what an owed row must never show
            expected[i] = 0x83e0;
        }
        if (randomBelow(&seed, 8) == 0) panel = randomBelow(&seed, HEIGHT);
        unsigned draws = seed;
        for (int whole = 0; whole < 2; ++whole) {
            SWRenderer swr = {0};
            swr.fb = swr.mainFb = whole ? expected : actual;
            swr.fbPitch = swr.width = swr.mainWidth = swr.portW = swr.maxX = WIDTH;
            swr.height = swr.mainHeight = swr.portH = swr.maxY = HEIGHT;
            swr.scaleX = swr.scaleY = 1.0f;
            swr.blendMode = bm_normal;
            seed = draws;
            swr.clearHeld = true;
            swr.clearHeldColor = 0x8000;
            for (int pass = 0; pass < 2; ++pass) {
                int at = pass ? -frame / 2 % SIDE : frame % SIDE - SIDE;
                if (!swrTiledHold(&swr, grid, 0, 0, SIDE, SIDE, at, at, SIDE, SIDE, 9, 7, 0xffffff, pass ? 0.5f : 1.0f)) exit(1);
            }
            if (randomBelow(&seed, 3) == 0) swrFillHold(&swr, 0x8000, 128);
            // The whole drawing leaves nothing out and must not disturb what the other one learned.
            static int nextY0, nextY1, nextHeight;
            if (whole) swrTiledOwed.coverHeight = 0;
            swrClearSettle(&swr);
            bool isOwed = swrTiledOwed.y0 != swrTiledOwed.y1;
            if (whole && isOwed) exit(1);
            owed += isOwed;
            for (int d = randomBelow(&seed, 5); d >= 0; --d) {
                if (d == 0 && randomBelow(&seed, 6) != 0) {
                    swrFillRectangle(&swr.base, -3, (float) panel, WIDTH + 5, HEIGHT, 0x8000, 1.0f);
                    dropped += !whole && isOwed && swrTiledOwed.y0 == swrTiledOwed.y1;
                } else if (randomBelow(&seed, 2)) {
                    int x = randomBelow(&seed, WIDTH) - 10, y = randomBelow(&seed, randomBelow(&seed, 3) ? 45 : HEIGHT) - 10;
                    swrDrawSprite(&swr.base, x, y, 12, 12, sprite, 0, 0, 12, 12, 0xffffff, randomBelow(&seed, 2) ? 1.0f : 0.5f);
                } else {
                    int x = randomBelow(&seed, WIDTH), y = randomBelow(&seed, randomBelow(&seed, 3) ? 45 : HEIGHT);
                    swrFillRectangle(&swr.base, (float) x, (float) y, (float) (x + randomBelow(&seed, 40)), (float) (y + randomBelow(&seed, 20)), 0xfc00, randomBelow(&seed, 2) ? 1.0f : 0.4f);
                }
            }
            swrOverlayFlush(&swr);
            after += !whole && swrTiledOwed.y0 != swrTiledOwed.y1;
            swrTiledOwedSettle(&swr);
            if (!whole) {
                nextY0 = swrTiledOwed.coverY0; nextY1 = swrTiledOwed.coverY1; nextHeight = swrTiledOwed.coverHeight;
            } else {
                swrTiledOwed.coverY0 = nextY0; swrTiledOwed.coverY1 = nextY1; swrTiledOwed.coverHeight = nextHeight;
            }
        }
        if (memcmp(actual, expected, sizeof(actual))) {
            fprintf(stderr, "FAIL: rows left out under a fill, frame %d\n", frame);
            exit(1);
        }
        checks += WIDTH * HEIGHT;
    }
    if (owed < FRAMES / 4 || dropped < FRAMES / 8 || after == 0) {
        fprintf(stderr, "FAIL: covered rows hardly tried (%u owed, %u dropped, %u at the end)\n", owed, dropped, after);
        exit(1);
    }
    memset(&swrTiledOwed, 0, sizeof(swrTiledOwed));
    swrFreeTexture(grid);
    swrFreeTexture(sprite);
}

// A mirrored layer looks at the picture under it before it draws, to see whether that is mirrored too. Over rows
// left out it must see the grid that belongs there, not the plain panel the buffer still holds from last frame.
static void checkCoveredMirror(void)
{
    enum { WIDTH = 320, HEIGHT = 240, PANEL = 160, SIDE = 25 };
    static uintpixel_t actual[WIDTH * HEIGHT], expected[WIDTH * HEIGHT];
    SWTexture* grid = swrCreateTextureEx(NULL, SIDE, SIDE, false);
    SWTexture* layer = swrCreateTextureEx(NULL, 128, 32, false);
    for (int i = 0; i < SIDE * SIDE; ++i) grid->buffer[i] = i % SIDE == 3 || i / SIDE == 5 ? 0xd00d : 0;
    for (int i = 0; i < 128 * 32; ++i) layer->buffer[i] = (uintpixel_t) (0x8000 | i * 13);
    grid->immutable = layer->immutable = true;
    bool merge = swrMirrorMerge;
    swrMirrorMerge = true;
    memset(&swrTiledOwed, 0, sizeof(swrTiledOwed));
    for (int whole = 0; whole < 2; ++whole) {
        for (int frame = 0; frame < 2; ++frame) {
            SWRenderer swr = {0};
            swr.fb = swr.mainFb = whole ? expected : actual;
            swr.fbPitch = swr.width = swr.mainWidth = swr.portW = swr.maxX = WIDTH;
            swr.height = swr.mainHeight = swr.portH = swr.maxY = HEIGHT;
            swr.scaleX = swr.scaleY = 1.0f;
            swr.blendMode = bm_normal;
            swr.clearHeld = true;
            swr.clearHeldColor = 0x8000;
            if (!swrTiledHold(&swr, grid, 0, 0, SIDE, SIDE, 0, 0, SIDE, SIDE, 13, 10, 0xffffff, 1.0f)) exit(1);
            if (whole) swrTiledOwed.coverHeight = 0;
            swrClearSettle(&swr);
            if (frame == 0) {
                swrFillRectangle(&swr.base, 0, PANEL, WIDTH, HEIGHT, 0x8000, 1.0f);
                continue;
            }
            if ((swrTiledOwed.y0 != swrTiledOwed.y1) == (whole != 0)) {
                fprintf(stderr, "FAIL: mirrored layer: rows %s\n", whole ? "left out of the whole drawing" : "not left out");
                exit(1);
            }
            for (int quarter = 0; quarter < 4; ++quarter)
                swrDrawSprite(&swr.base, 160, 200, quarter == 1 || quarter == 2 ? -128 : 128, quarter >= 2 ? -32 : 32,
                              layer, 0, 0, 128, 32, 0xffffff, 0.5f);
            if (swr.mirrorLayers != 1) {
                fprintf(stderr, "FAIL: the mirrored layer was not held\n");
                exit(1);
            }
            swrOverlayFlush(&swr);
            swrTiledOwedSettle(&swr);
        }
    }
    if (memcmp(actual, expected, sizeof(actual))) {
        fprintf(stderr, "FAIL: mirrored layer over rows left out\n");
        exit(1);
    }
    checks += WIDTH * HEIGHT;
    swrMirrorMerge = merge;
    memset(&swrTiledOwed, 0, sizeof(swrTiledOwed));
    swrFreeTexture(grid);
    swrFreeTexture(layer);
}

// Frames drawn into two buffers in turn, as a battle draws them: a grid, a plain clear or a picture, a panel over its
// lower rows and things over that. What a buffer still holds from its last frame is left alone where that is known to be right,
// and each frame has to come out as in a renderer that knows nothing of the one before.
static void checkKeptPanel(void)
{
    enum { WIDTH = 160, HEIGHT = 104, SIDE = 25, FRAMES = 12000, GRID = 0, PLAIN = 1, PICTURE = 2 };
    static uintpixel_t buffers[2][WIDTH * HEIGHT], expected[WIDTH * HEIGHT];
    static SWDirtyBuffer dirty[2];
    SWTexture* grid = swrCreateTextureEx(NULL, SIDE, SIDE, false);
    SWTexture* sprite = swrCreateTextureEx(NULL, 24, 12, false);
    SWTexture* picture = swrCreateTextureEx(NULL, 120, 80, false);
    for (int i = 0; i < SIDE * SIDE; ++i) grid->buffer[i] = i % SIDE == 3 || i / SIDE == 5 ? 0xd00d : 0;
    for (int i = 0; i < 24 * 12; ++i) sprite->buffer[i] = i % 5 == 0 ? 0 : i % 3 ? 0x8000 : (uintpixel_t) (0x8000 | i * 211);
    for (int i = 0; i < 120 * 80; ++i) picture->buffer[i] = i % 120 / 20 + i / 120 / 20 == 4 ? (uintpixel_t) (0x8000 | i) : 0x8000;
    grid->immutable = sprite->immutable = picture->immutable = true;
    memset(&swrTiledOwed, 0, sizeof(swrTiledOwed));
    for (int b = 0; b < 2; ++b) {
        dirty[b].fb = buffers[b];
        dirty[b].width = WIDTH;
        dirty[b].height = HEIGHT;
    }
    unsigned seed = 175;
    int panelTop = 60, panelBottom = HEIGHT, busy = 3, scene = GRID;
    uintpixel_t panelColor = 0x8000;
    unsigned long kept = 0;
    for (int frame = 0; frame < FRAMES; ++frame) {
        if (randomBelow(&seed, 60) == 0) { panelTop = randomBelow(&seed, HEIGHT); panelBottom = randomBelow(&seed, 3) ? HEIGHT : panelTop + randomBelow(&seed, 60); }
        if (randomBelow(&seed, 200) == 0) panelColor = randomBelow(&seed, 3) ? 0x8000 : 0x9ce7;
        if (randomBelow(&seed, 100) == 0) busy = 1 + randomBelow(&seed, 8);
        if (randomBelow(&seed, 50) == 0) scene = randomBelow(&seed, 2) ? GRID : 1 + randomBelow(&seed, 2);
        // Something else wrote into the buffer: nothing is known of it any more (swrFramebufferTouched).
        if (randomBelow(&seed, 80) == 0) {
            dirty[frame & 1].known = false;
            dirty[frame & 1].tilePicture.count = 0;
            for (int i = 0; i < WIDTH * HEIGHT; ++i) buffers[frame & 1][i] = (uintpixel_t) (0x8000 | i);
        }
        unsigned draws = seed;
        static int nextY0, nextY1, nextWidth, nextHeight;
        for (int whole = 0; whole < 2; ++whole) {
            SWRenderer swr = {0};
            swr.fb = swr.mainFb = whole ? expected : buffers[frame & 1];
            swr.fbPitch = swr.width = swr.mainWidth = swr.portW = swr.maxX = WIDTH;
            swr.height = swr.mainHeight = swr.portH = swr.maxY = HEIGHT;
            swr.scaleX = swr.scaleY = 1.0f;
            swr.blendMode = bm_normal;
            if (!whole) swr.dirty = swr.dirtyMark = &dirty[frame & 1];
            seed = draws;
            swr.clearHeld = true;
            swr.clearHeldColor = randomBelow(&seed, 10) ? 0x8000 : 0x9ce7;
            for (int pass = 0; pass < 2 && scene == GRID; ++pass) {
                int at = pass ? -frame / 2 % SIDE : frame % SIDE - SIDE;
                if (!swrTiledHold(&swr, grid, 0, 0, SIDE, SIDE, at, at, SIDE, SIDE, 9, 7, 0xffffff, pass ? 0.5f : 1.0f)) exit(1);
            }
            if (scene == PICTURE) swrDrawSprite(&swr.base, 10, 5, 120, 80, picture, 0, 0, 120, 80, 0xffffff, 1.0f);
            if (whole) swrTiledOwed.coverHeight = 0; // leaves nothing out
            for (int d = randomBelow(&seed, busy + 1), panelAt = randomBelow(&seed, 3) ? d : randomBelow(&seed, d + 1); d >= 0; --d) {
                swrClearSettle(&swr);
                if (d == panelAt && randomBelow(&seed, 15) != 0) {
                    if (!whole && swrTiledOwed.y0 != swrTiledOwed.y1 && dirty[frame & 1].known && dirty[frame & 1].color == panelColor)
                        for (int r = panelTop / 16 + 1; r < panelBottom / 16; ++r) kept += 5 - swrBitCount(dirty[frame & 1].rows[r] & 31);
                    swrFillRectangle(&swr.base, -3, (float) panelTop, WIDTH + 5, (float) panelBottom, panelColor, 1.0f);
                } else {
                    int x = randomBelow(&seed, WIDTH + 20) - 20, y = randomBelow(&seed, HEIGHT + 20) - 20;
                    int right = x + 1 + randomBelow(&seed, 80), bottom = y + 1 + randomBelow(&seed, 50);
                    switch (randomBelow(&seed, 8)) {
                    case 0: case 1: swrFillRectangle(&swr.base, (float) x, (float) y, (float) right, (float) bottom, 0x8000, 1.0f); break;
                    case 2: swrFillRectangle(&swr.base, (float) x, (float) y, (float) right, (float) bottom, 0xfc00, 1.0f); break;
                    case 3: swrFillRectangle(&swr.base, (float) x, (float) y, (float) right, (float) bottom, 0x8000, 0.5f); break;
                    case 4: swrDrawLine(&swr.base, (float) x, (float) y, (float) right, (float) bottom, 1.0f, 0xfe88, 0xfe88, 1.0f, SWR_LINE_ALIGN_CENTER); break;
                    case 5: if (randomBelow(&seed, 6) == 0) swrFillRectangle(&swr.base, 0, 0, WIDTH, HEIGHT, 0x8000, 0.7f); break;
                    default: swrDrawSprite(&swr.base, x, y, randomBelow(&seed, 4) ? 24 : -24, 12, sprite, 0, 0, 24, 12, 0xffffff, randomBelow(&seed, 3) ? 1.0f : 0.5f); break;
                    }
                }
            }
            swrOverlayFlush(&swr);
            swrTiledOwedSettle(&swr);
            // The whole drawing must not disturb what the other one learned.
            if (!whole) {
                nextY0 = swrTiledOwed.coverY0; nextY1 = swrTiledOwed.coverY1; nextWidth = swrTiledOwed.coverWidth; nextHeight = swrTiledOwed.coverHeight;
            } else {
                swrTiledOwed.coverY0 = nextY0; swrTiledOwed.coverY1 = nextY1; swrTiledOwed.coverWidth = nextWidth; swrTiledOwed.coverHeight = nextHeight;
            }
        }
        for (int i = 0; i < WIDTH * HEIGHT; ++i) {
            if (buffers[frame & 1][i] == expected[i]) continue;
            fprintf(stderr, "FAIL: kept panel, frame %d at %d,%d: %04x, should be %04x\n", frame, i % WIDTH, i / WIDTH, buffers[frame & 1][i], expected[i]);
            exit(1);
        }
        checks += WIDTH * HEIGHT;
    }
    if (kept < FRAMES) {
        fprintf(stderr, "FAIL: hardly anything of a panel was kept (%lu tiles in %d frames)\n", kept, FRAMES);
        exit(1);
    }
    memset(&swrTiledOwed, 0, sizeof(swrTiledOwed));
    swrFreeTexture(grid);
    swrFreeTexture(sprite);
    swrFreeTexture(picture);
}

int main(int argc, char** argv)
{
    (void) argv;
    checkFloweyPipeBackdrop();
    checkPieces();
    checkFloweyArt();
    checkFloweyTvPalette();
    checkFloweyStalkHalf();
    checkBackdropRows();
    checkPipeLayers();
    checkBoxSampleSpan();
    checkPointSampleSpan();
    checkTranslatedRotation(45, 31, false);
    checkTranslatedRotation(40, 40, true);
    checkStationaryVine(false);
    checkStationaryVine(true);
    checkShakenVine();
    checkMovedVine();
    checkGrowingVine();
    checkHalfTint();
    checkDoubledSprite();
    checkTintedDoubledSprite();
    checkHalfBlend();
    checkCoveredRows();
    checkCoveredMirror();
    checkKeptPanel();
    negativeControl = argc > 1;
    if (negativeControl) checkRow(1, 1, 133, 0x8000, 0);
    static const uintpixel_t colors[] = {0, 0x8000, 0xffff, 0xfc00, 0x83e0, 0x801f, 0x1234};
    /* Every 16-bit destination at every partial opacity, for each source: blended directly, as a colour and alpha not
     * used just before are, and then from the tables made once they have covered SWR_SOLID_TABLE_PIXELS. */
    for (unsigned c = 0; c < sizeof(colors) / sizeof(colors[0]); c++) {
        for (int alpha = 4; alpha <= 253; alpha++) {
            for (unsigned first = 0; first < 65536; first += 256) {
                swrSolidKey[2] = ~0u;
                checkRow(2, 256, alpha, colors[c], first - 2);
            }
            for (unsigned first = 0; first < 65536 + SWR_SOLID_TABLE_PIXELS; first += 256)
                checkRow(2, 256, alpha, colors[c], first - 2);
        }
    }
    for (int offset = 1; offset <= 2; offset++)
        for (int width = 0; width < 40; width++)
            for (int alpha = 0; alpha <= 256; alpha++)
                checkRow(offset, width, alpha, 0x8d67, 0x7ff0);
    for (int pitch = 23; pitch <= 24; pitch++)
        for (int alpha = 0; alpha <= 256; alpha++)
            for (unsigned c = 0; c < sizeof(colors) / sizeof(colors[0]); c++)
                for (int pattern = 0; pattern < 4; pattern++)
                    checkPitch(pitch, alpha, colors[c], pattern);
    printf("solid-fill: %lu pixel/guard comparisons passed\n", checks);
    return 0;
}
