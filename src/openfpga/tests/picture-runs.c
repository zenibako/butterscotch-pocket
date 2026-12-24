/* Pictures copied by their runs of opaque texels (swrOpaqueRuns), and rasters kept from turned draws (swrDrawNewRaster),
 * as Undertale's Photoshop Flowey needs them: big pictures drawn upright, mirrored or not and stretched in height only,
 * over a clear that is still held back and over each other; three background pipes at a time, darkened or not and all
 * a little stretched (swrPipeLayerByRuns); small parts and a vine turned to angles that come back; and vines that have stopped,
 * drawn in place for many frames, white or in warning tints (one raster for all of a vine's tints). Two renderers draw the
 * same made-up frames into two display buffers in turn, one of them without any of this, and all of the buffer must agree at the
 * end of every frame: its textures may change, or with swrFavorSpeed, which only halves those that may not, it forgets what it
 * kept before every draw. BS_CHECK_CLEAR has the renderers look for drawing they did not mark as well. No game data. */
#include "sw_renderer_private.h"
#include <math.h>
#include <stdio.h>
#include "../../sw/sw_drawing.c"
#include "../../sw/sw_renderer.c"

enum { MAX_W = 640, MAX_H = 480, ITEMS = 10, PIPES = 0, PART = 1, VINE = 2, EYE = 3, PICTURES = 4 };

static uint32_t seed = 177;
static int below(int limit)
{
    seed = seed * 1103515245u + 12345u;
    return (int) ((seed >> 16) % (unsigned) limit);
}
static float fraction(void) { return (float) below(1024) / 1024.0f; }

typedef struct {
    SWRenderer* swr;
    uintpixel_t buffers[2][MAX_W * MAX_H];
} Side;
enum { ONE_BY_ONE, BY_RUNS };

static DataWin data[2];
static Side sides[2];

static void setUp(void)
{
    for (int i = 0; i < 2; i++) {
        data[i].tpag.items = (TexturePageItem*) safeCalloc(ITEMS, sizeof(TexturePageItem));
        data[i].tpag.count = data[i].txtr.count = ITEMS;
        Renderer* renderer = SWRenderer_create();
        renderer->vtable->init(renderer, &data[i]);
        sides[i].swr = (SWRenderer*) renderer;
        sides[i].swr->fbIsPlatform = true;
    }
}

/* A page for each picture, the same for both sides: bars with gaps between them, a few holes, or specks that are not worth
 * keeping runs of. Some of it is the clear's colour. For Speed most of them are made of blocks of two by two texels: half as
 * large, none of those is partly covered. */
static void newPages(bool speed)
{
    static uintpixel_t pixels[(511 + 8) * (300 + 8)];
    for (int item = 0; item < ITEMS; item++) {
        int w = item == PIPES ? 190 : item == PART ? SWR_PIPE_RASTER_W : item == VINE ? SWR_VINE_W : item == EYE ? SWR_EYE_SIZE : below(4) == 0 ? 1 + below(30) : 30 + below(270);
        int h = item == PIPES ? 181 : item == PART ? SWR_PIPE_RASTER_H : item == VINE ? SWR_VINE_H : item == EYE ? SWR_EYE_SIZE : below(4) == 0 ? 1 + below(30) : 30 + below(230);
        int block = speed && below(4) != 0 ? 2 : 1;
        int left = below(4) / block * block, top = below(4) / block * block;
        int pageW = (w + left + below(4)) / block * block, pageH = (h + top + below(4)) / block * block;
        int blacks = below(4), kind = below(item < PICTURES && below(4) != 0 ? 2 : 5), bar = 6 + below(60), gap = 1 + below(30), color = 0x8000;
        if (below(4) == 0) { bar = 6 + below(12); gap = 30 + below(90); }
        if (block == 2) { kind %= 2; pageW += block; pageH += block; }
        for (int i = 0; i < pageW * pageH; i++) {
            int x = i % pageW / block, y = i / pageW / block;
            bool in = kind == 3 ? below(3) != 0 : kind == 4 || ((x + (y / 9) * 13 + (kind == 1 ? y : 0)) % (bar + gap) < bar && (kind != 2 || below(90) != 0));
            if (below(5) == 0) color = below(4) < blacks ? 0x8000 : 0x8000 | below(32768);
            pixels[i] = (uintpixel_t) (in ? color : below(8) == 0 && kind == 2 ? below(32768) : 0);
        }
        TexturePageItem tpag;
        memset(&tpag, 0, sizeof(tpag));
        tpag.texturePageId = (int16_t) item;
        tpag.sourceX = (uint16_t) left; tpag.sourceY = (uint16_t) top;
        tpag.sourceWidth = tpag.targetWidth = tpag.boundingWidth = (uint16_t) w;
        tpag.sourceHeight = tpag.targetHeight = tpag.boundingHeight = (uint16_t) h;
        for (int i = 0; i < 2; i++) {
            SWTexture* page = swrCreateTextureEx(NULL, pageW, pageH, false);
            memcpy(page->buffer, pixels, (size_t) (pageW * pageH) * sizeof(uintpixel_t));
            page->immutable = speed || i == BY_RUNS;
            swrFreeTexture(sides[i].swr->textures[item]);
            sides[i].swr->textures[item] = page;
            data[i].tpag.items[item] = tpag;
        }
    }
}

/* As SWRenderer_beginFrame, with a buffer of ours for the platform's. */
static void beginFrame(Side* side, int turn, int width, int height)
{
    SWRenderer* swr = side->swr;
    swrOverlayFlush(swr);
    swr->frameCounter++;
    swr->gameW = width; swr->gameH = height;
    swr->fb = swr->mainFb = side->buffers[turn];
    swr->fbPitch = swr->width = swr->mainWidth = (uint16_t) width;
    swr->height = swr->mainHeight = (uint16_t) height;
    swr->blendMode = bm_normal;
    swrDirtyAcquire(swr, swr->fb, width, height);
}

typedef struct {
    int item;
    float x, y, originX, originY, scaleX, scaleY, angle, alpha;
    uint32_t color;
} Draw;

typedef struct {
    float angle, scaleX, scaleY;
    int pivotX, pivotY; /* in half texels, -1 for the middle */
} Pose;

static float pivot(int halves, int size) { return halves < 0 ? (float) (size / 2) : (float) (halves % (2 * size + 1)) / 2; }

static void forget(SWTexture* texture)
{
    swrFreeRotatedRasters(texture);
    free(texture->runs); texture->runs = NULL; texture->runsWanted = false;
    free(texture->tinted); texture->tinted = NULL;
}

int main(int argc, char** argv)
{
    int frames = argc > 1 ? atoi(argv[1]) : 2000;
    enum { MOST = 48, POSES = 12, STOPPED = 8 };
    setenv("BS_CHECK_CLEAR", "1", 1);
    setUp();
    unsigned upright = 0, mirrored = 0, pipesByRuns = 0, pipesTinted = 0, kept = 0, shown = 0, stoppedTinted = 0;
    Draw stopped[STOPPED];
    bool stoppedShown[STOPPED];
    int width = 320, height = 240, zoom = 1;
    uint32_t tints[3] = { 0x999999, 0x999999, 0xffffff }; /* of the background pipes */
    Pose poses[POSES];
    for (int frame = 0; frame < frames; frame++) {
        if (frame % 20 == 0) {
            swrFavorSpeed = below(4) == 0;
            newPages(swrFavorSpeed);
            width = below(3) ? 320 : 640; height = width / 4 * 3;
            zoom = width == 320 && below(3) == 0 ? 2 : 1; /* a room twice as large as the screen */
            for (int i = 0; i < POSES; i++)
                poses[i] = (Pose) { below(6) ? (float) (below(720) - 360) : (float) below(720) + fraction(),
                                    (below(3) ? 1.0f : 0.5f + fraction()) * (below(3) ? 1.0f : -1.0f),
                                    (below(3) ? 1.0f : 0.5f + fraction()) * (below(3) ? 1.0f : -1.0f),
                                    below(2) ? -1 : below(1000), below(2) ? -1 : below(1000) };
            for (int i = 0; i < STOPPED; i++) {
                const TexturePageItem* t = &data[0].tpag.items[VINE];
                stopped[i] = (Draw) { .item = VINE, .x = (float) (below(width * zoom + 80) - 40), .y = (float) (below(height * zoom + 80) - 40),
                                      .originX = pivot(below(2) ? -1 : below(1000), t->sourceWidth), .originY = pivot(below(2) ? -1 : below(1000), t->sourceHeight),
                                      .scaleX = 1.0f, .scaleY = 1.0f, .angle = (float) below(360) + fraction(), .alpha = 1.0f, .color = 0xffffff };
                stoppedShown[i] = false;
            }
        }
        static const uint32_t warnings[3] = { 0xffe0e0, 0xffc0a0, 0xf0b0b0 };
        bool stoppedNow[STOPPED] = { false };
        if (below(8) == 0) {
            tints[0] = below(2) ? 0x999999 : (uint32_t) below(0x1000000);
            tints[1] = below(4) ? tints[0] : (uint32_t) below(0x1000000);
            tints[2] = below(4) ? 0xffffff : below(2) ? tints[below(2)] : (uint32_t) below(0x1000000);
        }
        Draw draws[MOST];
        int count = 0;
        for (int side = 0; side < 2 && below(8) != 0; side++) /* the three pipes on the right, then on the left */
            for (int i = 0; i < 3; i++)
                draws[count++] = (Draw) { .item = PIPES, .x = (float) (side ? 170 - 25 * i : width * zoom - 210 + 30 * i), .y = (float) (below(30) - 26 + 9 * i),
                                          .scaleX = (below(3) ? 0.98f + 0.04f * fraction() : below(2) ? 1.0f : 0.7f + 0.6f * fraction()) * (side ? -1.0f : 1.0f),
                                          .scaleY = below(3) ? 1.0f : 0.95f + 0.1f * fraction(), .alpha = 1.0f, .color = tints[i] };
        for (int i = 0; i < STOPPED && below(5) != 0; i++) { /* some of the stopped vines, each in its warning tint of the moment */
            int which = below(STOPPED);
            if (below(4) == 0) stopped[which].color = below(4) ? warnings[below(3)] : 0xffffff;
            stoppedNow[which] = true;
            draws[count++] = stopped[which];
        }
        for (int more = 2 + below(MOST - count - 2); more > 0; more--) {
            Draw d = { .alpha = below(12) ? 1.0f : fraction(), .color = below(5) ? 0xffffff : (uint32_t) below(0x1000000) };
            d.item = below(3) == 0 ? PART + below(3) : PICTURES + below(ITEMS - PICTURES);
            const TexturePageItem* t = &data[0].tpag.items[d.item];
            d.x = (float) (below(width * zoom + 80) - 40); d.y = (float) (below(height * zoom + 80) - 40);
            if (d.item < PICTURES || below(5) == 0) {
                const Pose* pose = &poses[below(POSES)];
                d.angle = pose->angle; d.scaleX = pose->scaleX; d.scaleY = pose->scaleY;
                if (d.item == VINE) d.scaleX = d.scaleY = 1.0f;
                d.originX = pivot(pose->pivotX, t->sourceWidth); d.originY = pivot(pose->pivotY, t->sourceHeight);
            } else {
                d.scaleX = below(8) ? 1.0f : below(4) ? 0.95f + 0.1f * fraction() : 0.3f + 2.0f * fraction();
                d.scaleY = below(3) ? 0.95f + 0.1f * fraction() : below(4) ? 1.0f : 0.3f + 2.0f * fraction();
                if (below(5) == 0) d.scaleX = d.scaleY = zoom == 2 ? 2.0f : 0.5f;
                if (below(2)) { d.x += (float) t->sourceWidth * d.scaleX; d.scaleX = -d.scaleX; }
                if (below(10) == 0) { d.y += (float) t->sourceHeight * d.scaleY; d.scaleY = -d.scaleY; }
            }
            draws[count++] = d;
        }
        bool clears = below(10) != 0;
        uint32_t clearColor = below(3) ? 0 : (uint32_t) below(0x1000000);
        for (int side = 0; side < 2; side++) {
            SWRenderer* swr = sides[side].swr;
            Renderer* renderer = &swr->base;
            beginFrame(&sides[side], frame & 1, width, height);
            if (clears) renderer->vtable->clearScreen(renderer, clearColor, 1.0f);
            renderer->vtable->beginView(renderer, 0, 0, width * zoom, height * zoom, 0, 0, width, height, 0);
            for (int i = 0; i < count; i++) {
                const Draw* d = &draws[i];
                if (side == ONE_BY_ONE && swrFavorSpeed) forget(swr->textures[d->item]);
                renderer->vtable->drawSprite(renderer, d->item, d->x, d->y, d->originX, d->originY, d->scaleX, d->scaleY, d->angle, d->color, d->alpha);
                if (side == ONE_BY_ONE) continue;
                const SWTexture* texture = swr->textures[d->item];
                bool runs = texture->runs != NULL && texture->runs->worth;
                if (d->item >= PICTURES && runs && d->angle == 0 && d->alpha == 1.0f && d->color == 0xffffff) {
                    upright += d->scaleX == 1.0f;
                    mirrored += d->scaleX == -1.0f;
                }
                for (int k = 0; k < STOPPED; k++)
                    if (d->item == VINE && memcmp(d, &stopped[k], sizeof(*d)) == 0 && stoppedShown[k] && d->color != 0xffffff) stoppedTinted++;
                if (d->item == PIPES) { pipesByRuns += runs; pipesTinted += runs && d->color != 0xffffff && texture->tinted != NULL && texture->tintedAs == swrConvertPixel(d->color); }
            }
            renderer->vtable->endView(renderer);
            swrOverlayFlush(swr);
            swrTiledOwedSettle(swr);
        }
        for (int k = 0; k < STOPPED; k++) stoppedShown[k] |= stoppedNow[k];
        for (int item = 0; item < ITEMS; item++) {
            const SWTexture* texture = sides[ONE_BY_ONE].swr->textures[item];
            if (!texture->immutable && (texture->runs != NULL || texture->tinted != NULL)) {
                fprintf(stderr, "FAIL: frame %d: something was kept of a texture that may change\n", frame);
                return 1;
            }
            texture = sides[BY_RUNS].swr->textures[item];
            SWRotatedRasterCache* caches[] = { texture->rotatedRasters, texture->eyeRasters, texture->stationaryRasters };
            for (int i = 0; i < 3; i++) kept += caches[i] != NULL ? (unsigned) caches[i]->builds * (caches[i]->frame == sides[BY_RUNS].swr->frameCounter) : 0;
        }
        shown += (unsigned) count;
        const uintpixel_t* expected = sides[ONE_BY_ONE].buffers[frame & 1];
        const uintpixel_t* actual = sides[BY_RUNS].buffers[frame & 1];
        for (int i = 0; i < width * height; i++) {
            if (actual[i] == expected[i]) continue;
            fprintf(stderr, "FAIL: frame %d, pixel %d,%d: %04x, not %04x (%d draws%s)\n", frame, i % width, i / width,
                    (unsigned) actual[i], (unsigned) expected[i], count, clears ? "" : ", no clear");
            return 1;
        }
    }
    printf("picture-runs: %d frames agree, %u draws; by runs: %u upright, %u of them mirrored, %u background pipes (%u darkened); "
           "%u new poses of turned ones; %u stopped vines in a warning tint\n", frames, shown, upright + mirrored, mirrored, pipesByRuns, pipesTinted, kept,
           stoppedTinted);
    unsigned enough = (unsigned) frames / 2;
    if (upright < enough || mirrored < enough || pipesTinted < enough || kept < enough || stoppedTinted < enough) {
        fprintf(stderr, "FAIL: hardly anything was drawn that way\n");
        return 1;
    }
    return 0;
}
