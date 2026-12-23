/* Stacks of mirrored layers (swrMirrorFlush), as Deltarune's character creation draws them: a picture stretched over
 * each quarter of an area, flipped so that the four meet in the middle, many times over at low opacity, with
 * translucent fills of the whole area in between. Two renderers draw the same made-up frames into two display buffers
 * in turn, one of them with every draw made on its own (swrMirrorMerge off), and all of the buffer must agree at the
 * end of every frame. With swrFavorSpeed the stack is that picture's every second pixel each way, repeated.
 * BS_CHECK_CLEAR has the renderers look for drawing they did not mark as well. No game data. */
#include "sw_renderer_private.h"
#include <math.h>
#include <stdio.h>
#include "../../sw/sw_renderer.c"

enum { FRAMES = 3000, MAX_W = 704, MAX_H = 480, PAGE_W = 256, PAGE_H = 192, ITEMS = 3, MAX_LAYERS = 15 };

static uint32_t seed = 178;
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
enum { SINGLY, MERGED };

static DataWin data[2];
static Side sides[2];

static void setUp(void)
{
    for (int i = 0; i < 2; i++) {
        data[i].tpag.items = (TexturePageItem*) safeCalloc(ITEMS, sizeof(TexturePageItem));
        data[i].tpag.count = ITEMS;
        data[i].txtr.count = 1;
        Renderer* renderer = SWRenderer_create();
        renderer->vtable->init(renderer, &data[i]);
        sides[i].swr = (SWRenderer*) renderer;
        sides[i].swr->fbIsPlatform = true;
    }
}

/* The same page for both, new for each stretch of frames. The pictures overlap on it; half of them have holes, in some
 * rows or all over. */
static void newPage(void)
{
    static uintpixel_t pixels[PAGE_W * PAGE_H];
    uintpixel_t color = 0;
    int run = 1 + below(3);
    for (int i = 0; i < PAGE_W * PAGE_H; i++) {
        if (below(run) == 0) color = (uintpixel_t) (0x8000 | below(32768));
        pixels[i] = color;
    }
    int holes = below(4);
    for (int i = 0; i < PAGE_W * PAGE_H; i++)
        if ((holes == 0 && below(9) == 0) || (holes == 1 && i / PAGE_W % 7 == 3 && below(40) == 0)) pixels[i] &= 0x7fff;
    TexturePageItem items[ITEMS];
    memset(items, 0, sizeof(items));
    for (int i = 0; i < ITEMS; i++) {
        bool own = i == 0 && below(2) == 0; /* the game's picture has this size */
        items[i].sourceWidth = own ? 162 : (uint16_t) (2 + below(i == 0 ? 200 : 70));
        items[i].sourceHeight = own ? 122 : (uint16_t) (2 + below(i == 0 ? 150 : 60));
        items[i].sourceX = (uint16_t) below(PAGE_W - items[i].sourceWidth);
        items[i].sourceY = (uint16_t) below(PAGE_H - items[i].sourceHeight);
        items[i].targetWidth = items[i].boundingWidth = items[i].sourceWidth;
        items[i].targetHeight = items[i].boundingHeight = items[i].sourceHeight;
    }
    for (int i = 0; i < 2; i++) {
        SWTexture* page = swrCreateTextureEx(NULL, PAGE_W, PAGE_H, false);
        memcpy(page->buffer, pixels, sizeof(pixels));
        page->immutable = true;
        swrFreeTexture(sides[i].swr->textures[0]);
        sides[i].swr->textures[0] = page;
        memcpy(data[i].tpag.items, items, sizeof(items));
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

static void otherDraws(Renderer* renderer, int count, int width, int height)
{
    for (int i = 0; i < count; i++) {
        float x = (float) (below(width + 40) - 20), y = (float) (below(height + 40) - 20);
        float alpha = below(2) ? 1.0f : fraction();
        if (below(3) == 0) renderer->vtable->drawRectangle(renderer, x, y, x + (float) below(150), y + (float) below(12), (uint32_t) below(0x1000000), alpha, false);
        else renderer->vtable->drawSprite(renderer, below(ITEMS), x, y, 0, 0, 0.2f + fraction(), 0.2f + fraction(), 0, 0xFFFFFF, alpha);
    }
}

typedef struct {
    int item;           /* -1: a fill of the area */
    float scaleX, scaleY, alpha;
    uint32_t color;
    int quarters;       /* 4, or fewer for one that ends early */
    float beyond;       /* how far a fill reaches past the area */
} Layer;

typedef struct { float x, y, w, h; } Area;

static void drawLayers(Renderer* renderer, const Layer* layers, int count, Area area)
{
    for (int i = 0; i < count; i++) {
        const Layer* l = &layers[i];
        /* A fill takes the row its lower edge is on as well. */
        if (l->item < 0)
            renderer->vtable->drawRectangle(renderer, area.x - area.w - l->beyond, area.y - area.h - l->beyond, area.x + area.w + l->beyond,
                                            area.y + area.h - 1 + l->beyond, l->color, l->alpha, false);
        /* What a renderer that merges layers leaves out, the other one doesn't get. */
        else if (swrMirrorMerge || swrIntAlpha(l->alpha) >= swrMirrorFaintAlpha)
            for (int q = 0; q < l->quarters; q++)
                renderer->vtable->drawSprite(renderer, l->item, area.x, area.y, 0, 0, q == 1 || q == 2 ? -l->scaleX : l->scaleX,
                                             q >= 2 ? -l->scaleY : l->scaleY, 0, l->color, l->alpha);
    }
}

/* Whether what a held stack goes over is the same in all four quarters. */
static bool mirroredUnder(const SWRenderer* swr)
{
    if (swr->mirrorUnderKnown) return true;
    if (swr->overlayCount > 0) return false; /* there is more to come on what the buffer holds */
    for (int y = 0; y < swr->mirrorH; y++) {
        const uintpixel_t* lower = &swr->fb[(swr->mirrorCy + y) * swr->fbPitch + swr->mirrorCx];
        const uintpixel_t* upper = &swr->fb[(swr->mirrorCy - 1 - y) * swr->fbPitch + swr->mirrorCx];
        for (int x = 0; x < swr->mirrorW; x++)
            if (lower[-1 - x] != lower[x] || upper[x] != lower[x] || upper[-1 - x] != lower[x]) return false;
    }
    return true;
}

int main(void)
{
    setenv("BS_CHECK_CLEAR", "1", 1);
    setUp();
    unsigned known = 0, whole = 0, read = 0, coarse = 0, coarseRead = 0, layersMerged = 0;
    int width = 320, height = 240, usualFaintAlpha = swrMirrorFaintAlpha;
    for (int frame = 0; frame < FRAMES; frame++) {
        if (frame % 20 == 0) {
            newPage();
            switch (below(10)) {
            case 0: width = 640; height = 480; break;
            case 1: width = 700; height = 200; break; /* its quarters are wider than any that are merged */
            case 2: width = 321; height = 233; break;
            case 3: width = 302; height = 150; break;
            default: width = 320; height = 240; break;
            }
        }
        /* Two frames of three as in the game: the four quarters are the screen's, and the picture reaches past them. */
        bool asInGame = below(3) != 0;
        Area area = { (float) (width / 2), (float) (height / 2), (float) ((width + 1) / 2), (float) ((height + 1) / 2) };
        const TexturePageItem* items = data[0].tpag.items;
        if (!asInGame) { /* a smaller area, most of the time inside the screen; or the whole of one side of it */
            bool wide = below(5) == 0, high = !wide && below(5) == 0;
            area.w = (float) (wide ? width / 2 : 40 + below(width / 2 - 40)); area.h = (float) (high ? height / 2 : 40 + below(height / 2 - 40));
            area.x = area.w + (float) (high ? 0 : below(width + 1 - 2 * (int) area.w));
            area.y = area.h + (float) (wide ? 0 : below(height + 1 - 2 * (int) area.h));
            if (!wide && !high && below(4) == 0) { area.x += (float) (below(40) - 20); area.y += (float) (below(40) - 20); }
        }
        /* A layer too faint to show is left out, but only if it could have been merged otherwise. */
        bool leavesOut = asInGame && width <= 640 && width % 2 == 0 && height % 2 == 0 && below(3) == 0;
        swrMirrorFaintAlpha = leavesOut ? usualFaintAlpha : 0;
        Layer layers[MAX_LAYERS];
        int count = below(20) == 0 ? 0 : 1 + below(below(6) == 0 ? MAX_LAYERS : 7);
        for (int i = 0; i < count; i++) {
            Layer* l = &layers[i];
            l->item = i > 0 && below(6) == 0 ? -1 : asInGame && below(3) ? 0 : below(ITEMS);
            l->alpha = below(12) == 0 ? fraction() * 1.1f : fraction() * 0.4f;
            l->color = below(4) ? 0xFFFFFF : (uint32_t) below(0x1000000);
            l->quarters = !leavesOut && below(60) == 0 ? below(4) : 4;
            l->beyond = asInGame && below(2) ? 10.0f : 0.0f;
            if (l->item < 0) { if (below(2)) l->color = 0; continue; }
            float fitX = area.w / (float) items[l->item].sourceWidth, fitY = area.h / (float) items[l->item].sourceHeight;
            l->scaleX = asInGame ? fitX * (1.0f + fraction()) : fitX;
            l->scaleY = asInGame ? fitY * (1.0f + fraction()) : fitY;
            if (leavesOut) { l->scaleX = fmaxf(l->scaleX, 1.0f); l->scaleY = fmaxf(l->scaleY, 1.0f); }
            else if (below(40) == 0) l->scaleX *= 0.5f;
        }
        /* A coarse frame has no other draws, so that what it should look like can be told from the exact one. */
        bool speed = below(4) == 0;
        uint32_t clearColor = below(2) ? 0 : (uint32_t) below(0x1000000);
        int beforeCount = !speed && below(4) == 0 ? 1 + below(5) : 0, afterCount = !speed && below(3) == 0 ? 1 + below(6) : 0;
        int more = below(speed ? 2 : 6) == 0 ? below(count + 1) : 0; /* over a stack that was let out: what is there is mirrored too */
        bool clears = below(10) != 0;
        uint32_t draws = seed;
        int cx = 0, cy = 0, w = 0, h = 0;
        for (int side = 0; side < 2; side++) {
            SWRenderer* swr = sides[side].swr;
            Renderer* renderer = &swr->base;
            seed = draws;
            swrMirrorMerge = side == MERGED;
            beginFrame(&sides[side], frame & 1, width, height);
            if (clears) renderer->vtable->clearScreen(renderer, clearColor, 1.0f);
            renderer->vtable->beginView(renderer, 0, 0, width, height, 0, 0, width, height, 0);
            otherDraws(renderer, beforeCount, width, height);
            for (int stack = 0; stack < (more > 0 ? 2 : 1); stack++) {
                drawLayers(renderer, layers, stack == 0 ? count : more, area);
                bool covers = false;
                if (side == MERGED && swr->mirrorLayers > 0) {
                    known += swr->mirrorUnderKnown;
                    read += !swr->mirrorUnderKnown;
                    layersMerged += (unsigned) swr->mirrorLayers;
                    covers = swr->mirrorUnderKnown && swr->clearHeld && 2 * swr->mirrorW == width && 2 * swr->mirrorH == height;
                    whole += covers;
                    if (covers) swr->dirty->known = false; /* as it is again once the clear has been written */
                    if (speed && stack == (more > 0) && swr->mirrorStage == 0 && mirroredUnder(swr)) {
                        cx = swr->mirrorCx; cy = swr->mirrorCy; w = swr->mirrorW; h = swr->mirrorH;
                        swrFavorSpeed = true;
                        coarse++;
                        coarseRead += !swr->mirrorUnderKnown;
                    }
                }
                swrOverlayFlush(swr);
                swrFavorSpeed = false;
                if (covers && swr->dirty->known) {
                    fprintf(stderr, "FAIL: frame %d: the clear was written under a stack that covers it\n", frame);
                    return 1;
                }
            }
            otherDraws(renderer, afterCount, width, height);
            renderer->vtable->endView(renderer);
            swrOverlayFlush(swr);
            swrTiledOwedSettle(swr);
        }
        const uintpixel_t* expected = sides[SINGLY].buffers[frame & 1];
        uintpixel_t* actual = sides[MERGED].buffers[frame & 1];
        for (int i = 0; i < width * height; i++) {
            int x = i % width, y = i / width, exact = i;
            if (w != 0 && x >= cx - w && x < cx + w && y >= cy - h && y < cy + h) {
                int column = x >= cx ? x - cx : cx - 1 - x, row = y >= cy ? y - cy : cy - 1 - y;
                exact = (cy + (row & ~1)) * width + cx + (column & ~1);
            }
            if (actual[i] == expected[exact]) continue;
            fprintf(stderr, "FAIL: frame %d, pixel %d,%d: %04x, not %04x (%d layers%s, quarters of %dx%d%s)\n", frame, x, y,
                    (unsigned) actual[i], (unsigned) expected[exact], count, clears ? "" : ", no clear",
                    sides[MERGED].swr->mirrorW, sides[MERGED].swr->mirrorH, w != 0 ? ", coarse" : "");
            return 1;
        }
        /* The next frame in this buffer starts from the same picture on both sides. */
        if (w != 0) memcpy(actual, expected, (size_t) (width * height) * sizeof(*actual));
    }
    printf("mirrored-layers: %d frames agree; %u stacks over one colour (%u of them in place of a clear), %u over a picture, "
           "%u coarse (%u over a picture), %u layers\n", FRAMES, known, whole, read, coarse, coarseRead, layersMerged);
    if (known < FRAMES / 4 || whole < FRAMES / 5 || known - whole < FRAMES / 40 || read < FRAMES / 10 || coarse < FRAMES / 20 ||
        coarseRead < FRAMES / 60) {
        fprintf(stderr, "FAIL: hardly any stack was merged\n");
        return 1;
    }
    return 0;
}
