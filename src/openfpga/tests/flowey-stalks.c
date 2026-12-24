/* The held side-stalk poses of Undertale's Photoshop Flowey in Speed, drawn from copies kept of their half-size texels
 * (swrDrawFloweyStalkHalf with a copy), and baked poses that may be drawn by their runs: the same as drawing them texel by
 * texel each time. Two renderers draw the same made-up frames into two display buffers in turn, one of them with neither,
 * and all of the buffer must agree at the end of every frame. The poses are drawn mirrored or not, tinted or not, partly
 * off the screen and over each other, over a clear that is still held back or over other drawing. BS_CHECK_CLEAR has the
 * renderers look for drawing they did not mark as well. No game data. */
#include "sw_renderer_private.h"
#include <math.h>
#include <stdio.h>
#include "../../sw/sw_drawing.c"
#include "../../sw/sw_renderer.c"

enum { W = 320, H = 240, POSES = 6, MOST = 12, FILLER = POSES };

static uint32_t seed = 62;
static int below(int limit)
{
    seed = seed * 1103515245u + 12345u;
    return (int) ((seed >> 16) % (unsigned) limit);
}

typedef struct {
    SWRenderer* swr;
    uintpixel_t buffers[2][W * H];
    SWTexture* baked[POSES];   /* half-size poses as the texture pack holds them */
    SWTexture* copies[POSES];  /* what the side with copies keeps of each pose */
} Side;
enum { ONE_BY_ONE, KEPT };

static DataWin data[2];
static Side sides[2];
static int crop[POSES][4]; /* sx, sy, sw, sh of each pose on its page */

static void setUp(void)
{
    for (int i = 0; i < 2; i++) {
        data[i].tpag.items = (TexturePageItem*) safeCalloc(POSES + 1, sizeof(TexturePageItem));
        data[i].tpag.count = data[i].txtr.count = POSES + 1;
        Renderer* renderer = SWRenderer_create();
        renderer->vtable->init(renderer, &data[i]);
        sides[i].swr = (SWRenderer*) renderer;
        sides[i].swr->fbIsPlatform = true;
    }
}

/* A page for each pose, the same for both sides: a stalk of bars and blobs with gaps and holes, some of its texels the
 * clear's colour, at a border of zero or one texel; and a baked half-size pose of about the same look. A last page is
 * something else to draw under them. */
static bool newPages(void)
{
    static uintpixel_t pixels[(263 + 2) * (254 + 2)]; /* the widest page, the last one's, by the tallest, a pose's */
    for (int item = 0; item <= POSES; item++) {
        int sx = below(2), sy = below(2);
        int sw = item == FILLER ? 64 + below(200) : 2 * (8 + below(100)), sh = item == FILLER ? 32 + below(200) : 2 * (8 + below(120));
        int pageW = sx + sw + below(2), pageH = sy + sh + below(2);
        int stem = 4 + below(30), wobble = 1 + below(20), color = 0x8000, blacks = below(3);
        for (int i = 0; i < pageW * pageH; i++) {
            int x = i % pageW, y = i / pageW;
            int middle = pageW / 2 + (int) (wobble * sinf((float) y / (float) (5 + wobble)));
            bool in = abs(x - middle) < stem && below(40) != 0;
            if (below(9) == 0) in = below(3) == 0; /* specks and holes */
            if (below(6) == 0) color = below(4) < blacks ? 0x8000 : 0x8000 | below(32768);
            pixels[i] = (uintpixel_t) (in ? color : below(10) == 0 ? below(32768) : 0);
        }
        if (item < POSES) {
            crop[item][0] = sx; crop[item][1] = sy; crop[item][2] = sw; crop[item][3] = sh;
        }
        TexturePageItem tpag;
        memset(&tpag, 0, sizeof(tpag));
        tpag.texturePageId = (int16_t) item;
        tpag.sourceX = (uint16_t) sx; tpag.sourceY = (uint16_t) sy;
        tpag.sourceWidth = tpag.targetWidth = tpag.boundingWidth = (uint16_t) sw;
        tpag.sourceHeight = tpag.targetHeight = tpag.boundingHeight = (uint16_t) sh;
        for (int i = 0; i < 2; i++) {
            Side* side = &sides[i];
            SWTexture* page = swrCreateTextureEx(NULL, pageW, pageH, false);
            memcpy(page->buffer, pixels, (size_t) (pageW * pageH) * sizeof(uintpixel_t));
            page->immutable = true;
            page->halfPhaseX = (uint8_t) sx; page->halfPhaseY = (uint8_t) sy;
            swrFreeTexture(side->swr->textures[item]);
            side->swr->textures[item] = page;
            data[i].tpag.items[item] = tpag;
            if (item == FILLER) continue;
            /* A pose's copy is made once and kept: its page never changes in the game. New pages, new copies. */
            swrFreeTexture(side->copies[item]);
            side->copies[item] = NULL;
            swrFreeTexture(side->baked[item]);
            /* As the pack is baked: the pose's texels from its half-size copy (see swrCaptureFloweyStalk). */
            if (!swrHalfTexture(page, sx, sy)) return false;
            int halfW = (pageW + sx + 1) / 2;
            SWTexture* baked = swrCreateTextureEx(NULL, sw / 2, sh / 2, false);
            for (int y = 0; y < sh / 2; y++)
                memcpy(baked->buffer + y * (sw / 2), page->halfBuffer + (sy + y) * halfW + sx, (size_t) (sw / 2) * sizeof(uintpixel_t));
            baked->solid = 2;
            baked->immutable = i == KEPT; /* as swrDrawFloweySideStalk marks a loaded one */
            side->baked[item] = baked;
        }
    }
    return true;
}

/* As SWRenderer_beginFrame, with a buffer of ours for the platform's. */
static void beginFrame(Side* side, int turn)
{
    SWRenderer* swr = side->swr;
    swrOverlayFlush(swr);
    swr->frameCounter++;
    swr->gameW = W; swr->gameH = H;
    swr->fb = swr->mainFb = side->buffers[turn];
    swr->fbPitch = swr->width = swr->mainWidth = W;
    swr->height = swr->mainHeight = H;
    swr->blendMode = bm_normal;
    swrDirtyAcquire(swr, swr->fb, W, H);
}

typedef struct {
    int pose;
    bool baked, mirrored, filler;
    float x, y;
    uint32_t color;
} Draw;

int main(int argc, char** argv)
{
    int frames = argc > 1 ? atoi(argv[1]) : 3000;
    setenv("BS_CHECK_CLEAR", "1", 1);
    swrFavorSpeed = true;
    setUp();
    unsigned copied = 0, copiedMirrored = 0, bakedByRuns = 0, tinted = 0, shown = 0;
    for (int frame = 0; frame < frames; frame++) {
        if (frame % 30 == 0 && !newPages()) {
            fprintf(stderr, "FAIL: no memory for a half-size copy\n");
            return 1;
        }
        Draw draws[MOST];
        int count = 1 + below(MOST);
        for (int i = 0; i < count; i++) {
            Draw d = { .pose = below(POSES), .baked = below(4) == 0, .mirrored = below(2) == 0, .filler = below(8) == 0,
                       .color = below(4) ? 0xffffff : (uint32_t) below(0x1000000) };
            /* The room is 640x480 on a 320x240 screen; some poses are cut by its edges. */
            d.x = (float) (below(760) - 60) + (float) below(4) * 0.25f;
            d.y = (float) (below(600) - 60) + (float) below(4) * 0.25f;
            draws[i] = d;
        }
        bool clears = below(6) != 0;
        uint32_t clearColor = below(3) ? 0 : (uint32_t) below(0x1000000);
        for (int s = 0; s < 2; s++) {
            Side* side = &sides[s];
            SWRenderer* swr = side->swr;
            Renderer* renderer = &swr->base;
            beginFrame(side, frame & 1);
            if (clears) renderer->vtable->clearScreen(renderer, clearColor, 1.0f);
            renderer->vtable->beginView(renderer, 0, 0, 2 * W, 2 * H, 0, 0, W, H, 0);
            for (int i = 0; i < count; i++) {
                const Draw* d = &draws[i];
                if (d->filler) {
                    renderer->vtable->drawSprite(renderer, FILLER, d->x, d->y, 0, 0, 1.0f, 1.0f, 0.0f, 0xffffff, 1.0f);
                    continue;
                }
                const int* c = crop[d->pose];
                bool drawn = d->baked
                    ? swrDrawPackedFloweyStalk(renderer, side->baked[d->pose], d->x, d->y, d->mirrored, d->color)
                    : swrDrawFloweyStalkHalf(renderer, swr->textures[d->pose], d->x, d->y, c[0], c[1], c[2], c[3],
                                             d->mirrored, d->color, (unsigned) d->pose, s == KEPT ? &side->copies[d->pose] : NULL);
                if (!drawn) {
                    fprintf(stderr, "FAIL: frame %d: a pose was not drawn\n", frame);
                    return 1;
                }
                if (s == ONE_BY_ONE) continue;
                const SWTexture* used = d->baked ? side->baked[d->pose] : side->copies[d->pose];
                bool runs = used != NULL && used->runs != NULL && used->runs->worth;
                if (runs && d->color == 0xffffff) {
                    if (d->baked) bakedByRuns++;
                    else { copied++; copiedMirrored += d->mirrored; }
                }
                tinted += used != NULL && d->color != 0xffffff;
            }
            renderer->vtable->endView(renderer);
            swrOverlayFlush(swr);
            swrTiledOwedSettle(swr);
        }
        for (int pose = 0; pose < POSES; pose++)
            if (sides[ONE_BY_ONE].copies[pose] != NULL || sides[ONE_BY_ONE].baked[pose]->runs != NULL) {
                fprintf(stderr, "FAIL: frame %d: the side without copies kept something of pose %d\n", frame, pose);
                return 1;
            }
        shown += (unsigned) count;
        const uintpixel_t* expected = sides[ONE_BY_ONE].buffers[frame & 1];
        const uintpixel_t* actual = sides[KEPT].buffers[frame & 1];
        for (int i = 0; i < W * H; i++) {
            if (actual[i] == expected[i]) continue;
            fprintf(stderr, "FAIL: frame %d, pixel %d,%d: %04x, not %04x (%d draws%s)\n", frame, i % W, i / W,
                    (unsigned) actual[i], (unsigned) expected[i], count, clears ? "" : ", no clear");
            return 1;
        }
    }
    printf("flowey-stalks: %d frames agree, %u draws; by runs: %u from copies (%u of them mirrored), %u baked; %u tinted\n",
           frames, shown, copied, copiedMirrored, bakedByRuns, tinted);
    unsigned enough = (unsigned) frames / 4;
    if (copied < enough || copiedMirrored < enough / 2 || bakedByRuns < enough / 3 || tinted < enough) {
        fprintf(stderr, "FAIL: hardly anything was drawn that way\n");
        return 1;
    }
    for (int s = 0; s < 2; s++)
        for (int pose = 0; pose < POSES; pose++) {
            swrFreeTexture(sides[s].copies[pose]);
            swrFreeTexture(sides[s].baked[pose]);
        }
    return 0;
}
