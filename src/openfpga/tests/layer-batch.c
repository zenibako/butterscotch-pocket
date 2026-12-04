/* Layer batches keep their place in the drawing order. Translucent parts are
 * gathered (swrLayerBatchAdd) instead of drawn; whatever is drawn after them
 * must end up over them, also when that later draw is one the renderer holds
 * back itself (a solid overlay, a thinned trail stamp, a clear, a mirrored
 * layer). Each scenario draws the same things twice into a small buffer, the
 * parts gathered and the parts drawn where they stand, and compares every
 * pixel. No game data. */
#include "sw/sw_drawing.c"
#include <stdio.h>

enum { WIDTH = 48, HEIGHT = 32, PIXELS = WIDTH * HEIGHT };
enum { PLAIN_SPRITE, SOLID_OVERLAY, FADED_OVERLAY, TWO_OVERLAYS, OPAQUE_SCREEN, FADED_RECTANGLE, TRAIL_STAMPS, FLIPPED_PAIR,
       ANOTHER_TINT, SCENARIO_COUNT };
static const char* const scenarioNames[SCENARIO_COUNT] = {
    "a plain opaque sprite", "a solid opaque overlay", "a solid translucent overlay", "two overlays on one area",
    "an opaque rectangle over the screen", "a translucent rectangle", "trail stamps with speed favoured", "a flipped pair",
    "a part with another tint",
};

static SWTexture* picture(void)
{
    // A few colours in blocks, with holes: what a layered backdrop is cut from.
    static const uintpixel_t colors[] = { 0xfc00, 0x83e0, 0x801f, 0, 0xffff, 0xfc1f };
    SWTexture* texture = swrCreateTextureEx(NULL, 24, 16, false);
    texture->immutable = true;
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 24; x++)
            texture->buffer[y * 24 + x] = colors[((x / 3) + 2 * (y / 4)) % 6];
    return texture;
}

static SWTexture* solid(uintpixel_t color)
{
    SWTexture* texture = swrCreateTextureEx(NULL, 8, 8, false);
    texture->immutable = true;
    for (int i = 0; i < 64; i++) texture->buffer[i] = color;
    return texture;
}

static void part(SWRenderer* swr, bool gather, float dx, float dy, float dw, float dh, SWTexture* texture, int sx, int sy, int sw, int sh,
                 uint32_t color, float alpha)
{
    // As SWRenderer_drawSpritePart: a gathered part settles nothing; one drawn where it stands settles what is held first.
    if (gather && swrLayerBatchAdd(&swr->base, dx, dy, dw, dh, texture, sx, sy, sw, sh, color, alpha)) return;
    if (gather) { fprintf(stderr, "FAIL: a part was not gathered\n"); exit(1); }
    swrOverlayFlush(swr);
    swrDrawSprite(&swr->base, dx, dy, dw, dh, texture, sx, sy, sw, sh, color, alpha);
}

static void sprite(SWRenderer* swr, float dx, float dy, float dw, float dh, SWTexture* texture, int sx, int sy, int sw, int sh,
                   uint32_t color, float alpha)
{
    // As SWRenderer_drawSprite's plain branch.
    swr->overlayMergeAllowed = true;
    swrDrawSprite(&swr->base, dx, dy, dw, dh, texture, sx, sy, sw, sh, color, alpha);
    swr->overlayMergeAllowed = false;
}

static void draw(int scenario, bool gather, uintpixel_t* fb)
{
    SWTexture* layers = picture();
    SWTexture* red = solid(0xfc00);
    SWTexture* white = solid(0xffff);
    for (int i = 0; i < PIXELS; i++) fb[i] = 0x8000;
    SWRenderer swr = {0};
    swr.fb = swr.mainFb = fb;
    swr.fbPitch = swr.width = swr.mainWidth = WIDTH;
    swr.height = swr.mainHeight = HEIGHT;
    swr.portW = swr.maxX = WIDTH;
    swr.portH = swr.maxY = HEIGHT;
    swr.scaleX = swr.scaleY = 1.0f;
    swr.blendMode = bm_normal;
    bool speed = swrFavorSpeed;
    swrFavorSpeed = scenario == TRAIL_STAMPS;

    // Three layers of one picture, one tint and alpha, enlarged 1, 2 and 3 times and overlapping.
    part(&swr, gather, 4, 2, 20, 12, layers, 2, 1, 20, 12, 0x80c0ff, 0.5f);
    part(&swr, gather, 10, 4, 32, 24, layers, 0, 2, 16, 12, 0x80c0ff, 0.5f);
    part(&swr, gather, 0, 8, 45, 24, layers, 5, 4, 15, 8, 0x80c0ff, 0.5f);
    if (gather && (swr.layerBatch == NULL || swr.layerBatch->count != 3)) { fprintf(stderr, "FAIL: three parts were not held\n"); exit(1); }

    switch (scenario) {
        case PLAIN_SPRITE: sprite(&swr, 6, 5, 24, 16, layers, 0, 0, 24, 16, 0xffffff, 1.0f); break;
        case SOLID_OVERLAY: sprite(&swr, 8, 6, 30, 20, red, 0, 0, 8, 8, 0xffffff, 1.0f); break;
        case FADED_OVERLAY: sprite(&swr, 0, 0, WIDTH, HEIGHT, white, 0, 0, 8, 8, 0x000000, 0.51f); break;
        case TWO_OVERLAYS:
            sprite(&swr, 0, 0, WIDTH, HEIGHT, white, 0, 0, 8, 8, 0x000000, 0.25f);
            sprite(&swr, 0, 0, WIDTH, HEIGHT, white, 0, 0, 8, 8, 0x000000, 0.25f);
            break;
        case OPAQUE_SCREEN: swrFillRectangle(&swr.base, 0, 0, WIDTH, HEIGHT, 0x83e0, 1.0f); break;
        case FADED_RECTANGLE: swrFillRectangle(&swr.base, 3, 3, 40, 28, 0xfc1f, 0.4f); break;
        case TRAIL_STAMPS:
            for (int i = 0; i < 4; i++) sprite(&swr, 6 + i, 5, 24, 16, layers, 0, 0, 24, 16, 0xffffff, 0.3f);
            break;
        case FLIPPED_PAIR:
            sprite(&swr, 2, 4, 20, 16, layers, 0, 0, 20, 16, 0xffffff, 0.6f);
            sprite(&swr, 46, 4, -20, 16, layers, 0, 0, 20, 16, 0xffffff, 0.6f);
            break;
        case ANOTHER_TINT:
            // Ends the batch from inside swrLayerBatchAdd and begins the next.
            part(&swr, gather, 12, 0, 30, 30, layers, 0, 0, 10, 10, 0xff4040, 0.5f);
            part(&swr, gather, 0, 0, 30, 30, layers, 0, 0, 10, 10, 0xff4040, 0.5f);
            break;
    }
    swrOverlayFlush(&swr);
    if (swr.layerBatch != NULL && swr.layerBatch->count != 0) { fprintf(stderr, "FAIL: parts still held after the flush\n"); exit(1); }
    swrFavorSpeed = speed;
    swrLayerBatchFree(&swr);
    swrFreeTexture(layers);
    swrFreeTexture(red);
    swrFreeTexture(white);
}

// A mirrored pair in a port narrower than the buffer, with a tile something was drawn in: the set's first frame
// goes down the ordinary way and is held against the rows, and must pass; the next is made from the rows. The
// image of the side worked out would reach two columns past the port's edge, where nothing is drawn.
enum { WIDE = 96, WIDE_PIXELS = WIDE * HEIGHT };

static void drawNarrow(bool gather, uintpixel_t* fb, SWRenderer* swr, SWDirtyBuffer* d, SWTexture* layers)
{
    for (int i = 0; i < WIDE_PIXELS; i++) fb[i] = 0x8000;
    for (int x = 80; x < 85; x++) fb[5 * WIDE + x] = 0xfc00; // something drawn before, in tile (2, 0)
    memset(d, 0, sizeof(*d));
    d->fb = fb; d->width = WIDE; d->height = HEIGHT; d->known = true; d->color = 0x8000;
    d->rows[0] = 1u << 2;
    swr->fb = swr->mainFb = fb;
    swr->fbPitch = swr->width = swr->mainWidth = WIDE;
    swr->height = swr->mainHeight = HEIGHT;
    swr->portX = 8; swr->portW = 80; swr->maxX = 88;
    swr->portH = swr->maxY = HEIGHT;
    swr->scaleX = swr->scaleY = 1.0f;
    swr->blendMode = bm_normal;
    swr->dirty = swr->dirtyMark = d;
    // (Positions are the port's: the pair lands on columns 50 to 69 and, clipped at the port's edge, 8 to 25.)
    part(swr, gather, 42, 2, 20, 28, layers, 2, 1, 20, 14, 0x80c0ff, 0.5f);
    part(swr, gather, 18, 2, -20, 28, layers, 2, 1, 20, 14, 0x80c0ff, 0.5f);
    swrOverlayFlush(swr);
}

static unsigned long checkNarrowPort(void)
{
    static uintpixel_t expected[WIDE_PIXELS], actual[WIDE_PIXELS];
    SWTexture* layers = picture();
    SWRenderer plain = {0}, batched = {0};
    SWDirtyBuffer d;
    drawNarrow(false, expected, &plain, &d, layers);
    for (int frame = 0; frame < 2; frame++) {
        drawNarrow(true, actual, &batched, &d, layers);
        if (memcmp(expected, actual, sizeof(expected)) != 0) { fprintf(stderr, "FAIL: narrow port, frame %d differs\n", frame); exit(1); }
        const SWLayerBatch* b = batched.layerBatch;
        if (b == NULL || !b->mirrored || b->refusedCount != 0 || b->checkedCount != 1 || b->used != (uint32_t) frame) {
            fprintf(stderr, "FAIL: narrow port, frame %d: mirrored %d, sets passed %d, refused %d, frames from the rows %u\n", frame,
                    b != NULL && b->mirrored, b != NULL ? b->checkedCount : -1, b != NULL ? b->refusedCount : -1, b != NULL ? (unsigned) b->used : 0u);
            exit(1);
        }
    }
    // The scenario is the one meant: the flipped draw is cut at the port's edge, and the unflipped one is whole.
    int cut = 0, kept = 0, whole = 0;
    for (int y = 0; y < HEIGHT; y++) {
        cut += expected[y * WIDE + 6] != 0x8000 || expected[y * WIDE + 7] != 0x8000;
        kept += expected[y * WIDE + 8] != 0x8000 || expected[y * WIDE + 9] != 0x8000;
        whole += expected[y * WIDE + 68] != 0x8000 || expected[y * WIDE + 69] != 0x8000;
    }
    if (cut != 0 || kept == 0 || whole == 0) { fprintf(stderr, "FAIL: narrow port: the pair is not clipped as meant (%d, %d, %d)\n", cut, kept, whole); exit(1); }
    swrLayerBatchFree(&batched);
    swrFreeTexture(layers);
    return 2 * WIDE_PIXELS;
}

// A mirrored set of enlarged pairs cut off at both edges of the screen, shaken sideways from frame to frame (as
// Asriel's backdrop is), with a tile something was drawn in. The first frame goes down the ordinary way and is
// held against the rows; each shaken one after it is the kept set moved and must be made from the kept rows, with
// the columns the move brings in made a pixel at a time; one back in place is the kept set itself.
static void drawMoved(bool gather, uintpixel_t* fb, SWRenderer* swr, SWDirtyBuffer* d, SWTexture* layers, int shake, int sx)
{
    for (int i = 0; i < WIDE_PIXELS; i++) fb[i] = 0x8000;
    for (int x = 70; x < 75; x++) fb[20 * WIDE + x] = 0xfc00; // something drawn before, in tile (2, 1)
    memset(d, 0, sizeof(*d));
    d->fb = fb; d->width = WIDE; d->height = HEIGHT; d->known = true; d->color = 0x8000;
    d->rows[1] = 1u << 2;
    swr->fb = swr->mainFb = fb;
    swr->fbPitch = swr->width = swr->mainWidth = WIDE;
    swr->height = swr->mainHeight = HEIGHT;
    swr->portX = 0; swr->portW = swr->maxX = WIDE;
    swr->portH = swr->maxY = HEIGHT;
    swr->scaleX = swr->scaleY = 1.0f;
    swr->blendMode = bm_normal;
    swr->dirty = swr->dirtyMark = d;
    for (int i = 0; i < 3; i++) {
        float w = (float) (20 * (i + 1));
        part(swr, gather, (float) (48 + shake + 4 * i), 2, w, 28, layers, sx, 1, 20, 14, 0x80c0ff, 0.5f);
        part(swr, gather, (float) (48 + shake - 4 * i), 2, -w, 28, layers, sx, 1, 20, 14, 0x80c0ff, 0.5f);
    }
    swrOverlayFlush(swr);
}

static unsigned long checkMoved(void)
{
    static const int shakes[] = { 0, 1, -2, 3, -5, 0, 2 };
    enum { FRAMES = sizeof(shakes) / sizeof(shakes[0]) };
    static uintpixel_t expected[WIDE_PIXELS], actual[WIDE_PIXELS];
    SWTexture* layers = picture();
    SWRenderer plain = {0}, batched = {0};
    SWDirtyBuffer d;
    uint32_t moves = 0;
    for (int frame = 0; frame < FRAMES; frame++) {
        int sx = 2 + frame % 3;
        drawMoved(false, expected, &plain, &d, layers, shakes[frame], sx);
        drawMoved(true, actual, &batched, &d, layers, shakes[frame], sx);
        if (memcmp(expected, actual, sizeof(expected)) != 0) { fprintf(stderr, "FAIL: shaken set, frame %d differs\n", frame); exit(1); }
        const SWLayerBatch* b = batched.layerBatch;
        moves += shakes[frame] != 0;
        if (b == NULL || !b->mirrored || b->refusedCount != 0 || b->checkedCount != 1 || b->moves != moves || b->used != (uint32_t) frame) {
            fprintf(stderr, "FAIL: shaken set, frame %d: mirrored %d, sets passed %d, refused %d, frames from the rows %u, moved %u\n", frame,
                    b != NULL && b->mirrored, b != NULL ? b->checkedCount : -1, b != NULL ? b->refusedCount : -1,
                    b != NULL ? (unsigned) b->used : 0u, b != NULL ? (unsigned) b->moves : 0u);
            exit(1);
        }
        // The scenario is the one meant: the outer pairs reach past both edges.
        int left = 0, right = 0;
        for (int y = 0; y < HEIGHT; y++) { left += expected[y * WIDE] != 0x8000; right += expected[y * WIDE + WIDE - 1] != 0x8000; }
        if (left == 0 || right == 0) { fprintf(stderr, "FAIL: shaken set, frame %d: the pairs do not reach the edges\n", frame); exit(1); }
    }
    swrLayerBatchFree(&batched);
    swrFreeTexture(layers);
    return 2 * FRAMES * WIDE_PIXELS;
}

int main(void)
{
    // The cases count on the batch's ordinary behaviour, whatever the shell has exported: gathering on, the mirror
    // shortcut and moved sets on, and a set compared on its first frame only (BS_CHECK_LAYER_BATCH also counts every
    // later one).
    unsetenv("BS_NO_LAYER_BATCH");
    unsetenv("BS_CHECK_LAYER_BATCH");
    unsetenv("BS_LAYER_BATCH_NO_MIRROR");
    unsetenv("BS_LAYER_BATCH_NO_SHIFT");
    static uintpixel_t expected[PIXELS], actual[PIXELS];
    unsigned long checks = 0;
    int failed = 0;
    for (int scenario = 0; scenario < SCENARIO_COUNT; scenario++) {
        draw(scenario, false, expected);
        draw(scenario, true, actual);
        for (int i = 0; i < PIXELS; i++) {
            if (actual[i] == expected[i]) continue;
            fprintf(stderr, "FAIL: %s after gathered parts: pixel %d,%d is %04x, %04x when the parts are drawn where they stand\n",
                    scenarioNames[scenario], i % WIDTH, i / WIDTH, (unsigned) actual[i], (unsigned) expected[i]);
            failed++;
            break;
        }
        // The later draw is over the parts, not under them and not alone.
        int changed = 0;
        for (int i = 0; i < PIXELS; i++) changed += expected[i] != 0x8000;
        if (changed == 0) { fprintf(stderr, "FAIL: %s drew nothing\n", scenarioNames[scenario]); return 1; }
        checks += PIXELS;
    }
    if (failed != 0) return 1;
    checks += checkNarrowPort();
    checks += checkMoved();
    printf("PASS: %lu pixels, %d later draws over gathered layers, a mirrored pair in a narrow port, a shaken set\n", checks, SCENARIO_COUNT);
    return 0;
}
