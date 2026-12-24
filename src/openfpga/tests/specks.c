/* Specks (swrDrawSpeck): the dust of Undertale's enemies, over a thousand small opaque sprites of one colour, each let out
 * by the next one. Two renderers draw the same made-up frames into two display buffers in turn, one of them the usual way,
 * and all of the buffer must agree at the end of every frame. Among the specks are ones that are not quite (single texels,
 * with a hole, translucent, stretched, shrunk, cut by the view), some at the same place one after the other, and fills,
 * bigger sprites and clears in the specks' own colour. BS_CHECK_CLEAR has the renderers look for drawing they did not mark
 * as well. No game data. */
#include "sw_renderer_private.h"
#include <stdio.h>
#include "../../sw/sw_drawing.c"

static unsigned specksDrawn;
static bool countSpeck(SWRenderer* swr, const SWTexture* texture, float x, float y, int dw, int dh, int sx, int sy, int sw, int sh, uint32_t tintColor)
{
    bool drawn = swrDrawSpeck(swr, texture, x, y, dw, dh, sx, sy, sw, sh, tintColor);
    specksDrawn += drawn;
    return drawn;
}
#define swrDrawSpeck countSpeck
#include "../../sw/sw_renderer.c"

enum { MAX_W = 640, MAX_H = 480, ITEMS = 12, SPECKS = 8, USUAL_WAY = 0, AS_SPECKS = 1, MOST = 300 };

/* As the runner draws instances without a Draw event: those the renderer doesn't take one by one. */
static unsigned drawnTogether;
static void drawAsInstances(Renderer* renderer, Instance* instances, int count)
{
    Instance* list[MOST];
    for (int i = 0; i < count; i++) list[i] = &instances[i];
    for (int i = 0; i < count; ) {
        int32_t drawn = renderer->vtable->drawInstances(renderer, &list[i], count - i);
        if (drawn > 1) drawnTogether += (unsigned) drawn;
        if (drawn == 0) { Renderer_drawSelf(renderer, list[i]); drawn = 1; }
        i += drawn;
    }
}

static uint32_t seed = 170;
static int below(int limit)
{
    seed = seed * 1103515245u + 12345u;
    return (int) ((seed >> 16) % (unsigned) limit);
}

static DataWin data[3];
static struct {
    SWRenderer* swr;
    uintpixel_t buffers[2][MAX_W * MAX_H];
} sides[3]; /* the third for stacksAreFolded */

/* A page for each picture, the same for both sides, with something else around it. */
static void newPages(uintpixel_t dust)
{
    static uintpixel_t pixels[128 * 128];
    for (int item = 0; item < ITEMS; item++) {
        int w = item < SPECKS ? 1 + below(below(3) ? 4 : 18) : 10 + below(90), h = item < SPECKS ? below(3) ? w : 1 + below(18) : 10 + below(90);
        int left = below(4), top = below(4), pageW = w + left + below(4), pageH = h + top + below(4);
        uintpixel_t color = below(3) ? dust : (uintpixel_t) (0x8000 | below(32768));
        if (below(12) == 0) color = 0;
        for (int i = 0; i < pageW * pageH; i++) pixels[i] = (uintpixel_t) (below(2) ? 0x8000 | below(32768) : 0);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) pixels[(top + y) * pageW + left + x] = color;
        if (below(4) == 0) pixels[(top + below(h)) * pageW + left + below(w)] = (uintpixel_t) (below(2) ? 0 : 0x8000 | below(32768));
        TexturePageItem tpag;
        memset(&tpag, 0, sizeof(tpag));
        tpag.texturePageId = (int16_t) item;
        tpag.sourceX = (uint16_t) left; tpag.sourceY = (uint16_t) top;
        tpag.targetX = (uint16_t) below(3); tpag.targetY = (uint16_t) below(3);
        tpag.sourceWidth = tpag.targetWidth = (uint16_t) w; tpag.sourceHeight = tpag.targetHeight = (uint16_t) h;
        tpag.boundingWidth = (uint16_t) (w + 4); tpag.boundingHeight = (uint16_t) (h + 4);
        bool immutable = below(4) != 0;
        for (int i = 0; i < 2; i++) {
            SWTexture* page = swrCreateTextureEx(NULL, pageW, pageH, false);
            memcpy(page->buffer, pixels, (size_t) (pageW * pageH) * sizeof(uintpixel_t));
            page->immutable = immutable;
            swrFreeTexture(sides[i].swr->textures[item]);
            sides[i].swr->textures[item] = page;
            data[i].tpag.items[item] = tpag;
        }
    }
}

/* As SWRenderer_beginFrame, with a buffer of ours for the platform's. */
static void beginFrame(int side, int turn, int width, int height)
{
    SWRenderer* swr = sides[side].swr;
    swrOverlayFlush(swr);
    swr->frameCounter++;
    swr->gameW = width; swr->gameH = height;
    swr->fb = swr->mainFb = sides[side].buffers[turn];
    swr->fbPitch = swr->width = swr->mainWidth = (uint16_t) width;
    swr->height = swr->mainHeight = (uint16_t) height;
    swr->blendMode = bm_normal;
    swrDirtyAcquire(swr, swr->fb, width, height);
}

typedef struct {
    enum { SPRITE, FILL, CLEAR, BLEND } kind;
    int item;
    float x, y, scaleX, scaleY, alpha;
    uint32_t color;
} Draw;

/* Solid draws at the same place are one blend with the colour and the opacity they come to, each pixel rounded once. */
static bool stacksAreFolded(void)
{
    static uintpixel_t solid[9 * 9];
    SWRenderer* swr = sides[2].swr;
    Renderer* renderer = &swr->base;
    for (int round = 0; round < 3000; round++) {
        SWTexture* page = swrCreateTextureEx(NULL, 9, 9, false);
        for (int i = 0; i < 81; i++) solid[i] = 0xffff;
        memcpy(page->buffer, solid, sizeof(solid));
        swrFreeTexture(swr->textures[0]);
        swr->textures[0] = page;
        data[2].tpag.items[0] = (TexturePageItem) { .sourceWidth = 9, .sourceHeight = 9, .targetWidth = 9, .targetHeight = 9, .boundingWidth = 9, .boundingHeight = 9 };
        beginFrame(2, round & 1, 320, 240);
        uint32_t ground = (uint32_t) below(0x1000000);
        renderer->vtable->clearScreen(renderer, ground, 1.0f);
        renderer->vtable->beginView(renderer, 0, 0, 320, 240, 0, 0, 320, 240, 0);
        float keep = 1, red = 0, green = 0, blue = 0;
        uintpixel_t under = (uintpixel_t) (0x8000 | swrConvertPixel(ground)), first = 0;
        int layers = 1 + below(5), firstAlpha = 0;
        for (int i = 0; i < layers; i++) {
            uint32_t color = (uint32_t) below(0x1000000);
            int alpha = below(3) == 0 ? 256 : 9 + below(240);
            renderer->vtable->drawSprite(renderer, 0, 40, 40, 0, 0, 1, 1, below(2) ? 360.0f : 0.0f, color, (float) alpha / 256.0f);
            uintpixel_t pixel = tint(swrConvertPixel(color), 0xffff);
            float cover = (float) alpha / 256.0f;
            if (i == 0) { first = pixel; firstAlpha = alpha; }
            if (alpha == 256) { keep = 0; red = green = blue = 0; } /* over whatever was there */
            else keep *= 1.0f - cover;
            red = red * (1.0f - cover) + (float) ((pixel >> 10) & 0x1F) * 256.0f * cover;
            green = green * (1.0f - cover) + (float) ((pixel >> 5) & 0x1F) * 256.0f * cover;
            blue = blue * (1.0f - cover) + (float) (pixel & 0x1F) * 256.0f * cover;
        }
        renderer->vtable->endView(renderer);
        swrOverlayFlush(swr);
        swrTiledOwedSettle(swr);
        uint32_t left = (uint32_t) (keep * 256.0f + 0.5f);
        int expected[3] = { (int) ((((under >> 10) & 0x1F) * left + (uint32_t) (red + 0.5f)) >> 8), (int) ((((under >> 5) & 0x1F) * left + (uint32_t) (green + 0.5f)) >> 8),
                            (int) (((under & 0x1F) * left + (uint32_t) (blue + 0.5f)) >> 8) };
        uintpixel_t actual = sides[2].buffers[round & 1][44 * 320 + 44];
        if ((actual & 0x7FFF) == (expected[0] << 10 | expected[1] << 5 | expected[2])) continue;
        fprintf(stderr, "FAIL: %d layers, the first %04x at %d, left %04x, not %02x %02x %02x\n", layers, first, firstAlpha, actual, expected[0], expected[1], expected[2]);
        return false;
    }
    return true;
}

int main(int argc, char** argv)
{
    int frames = argc > 1 ? atoi(argv[1]) : 3000;
    setenv("BS_CHECK_CLEAR", "1", 1);
    swrDrawTimed = false; /* timed ones are drawn one by one */
    for (int i = 0; i < 3; i++) {
        data[i].tpag.items = (TexturePageItem*) safeCalloc(ITEMS, sizeof(TexturePageItem));
        data[i].tpag.count = data[i].txtr.count = data[i].sprt.count = ITEMS;
        data[i].sprt.sprites = (Sprite*) safeCalloc(ITEMS, sizeof(Sprite));
        for (int item = 0; item < ITEMS; item++) {
            /* Each has the one after it as its second picture. */
            Sprite* sprite = &data[i].sprt.sprites[item];
            sprite->originX = sprite->originY = 1;
            sprite->textureCount = 2;
            sprite->tpagIndices = safeCalloc(2, sizeof(*sprite->tpagIndices));
            sprite->tpagIndices[0] = item; sprite->tpagIndices[1] = (item + 1) % ITEMS;
        }
        Renderer* renderer = SWRenderer_create();
        renderer->vtable->init(renderer, &data[i]);
        sides[i].swr = (SWRenderer*) renderer;
        sides[i].swr->fbIsPlatform = true;
    }
    if (!stacksAreFolded()) return 1;
    specksDrawn = 0;
    unsigned draws = 0;
    int width = 320, height = 240, zoom = 1;
    uint32_t dust = 0xffffff;
    static Draw list[MOST];
    for (int frame = 0; frame < frames; frame++) {
        if (frame % 20 == 0) {
            swrFavorSpeed = below(2) != 0;
            swrSmoothMinify = below(2) != 0;
            dust = below(3) ? 0xffffff : below(2) ? 0 : (uint32_t) below(0x1000000);
            newPages((uintpixel_t) (0x8000 | swrConvertPixel(dust)));
            width = below(3) ? 320 : 640; height = width / 4 * 3;
            zoom = width == 320 && below(4) == 0 ? 2 : 1; /* a room twice as large as the screen */
        }
        int viewX = below(3) ? 0 : below(50), viewY = below(3) ? 0 : below(50), margin = below(4) ? 0 : below(40);
        int count = 1 + below(MOST), trail = -1; /* where the last stamp of a trail is in the list (see swrDrawSprite) */
        for (int i = 0; i < count; i++) {
            Draw d = { .kind = SPRITE, .item = below(30) ? below(SPECKS) : below(ITEMS), .scaleX = 1, .scaleY = 1, .alpha = 1, .color = 0xffffff };
            d.x = (float) (viewX + below(width * zoom + 40) - 20) + (float) below(4) / 4.0f;
            d.y = (float) (viewY + below(height * zoom + 40) - 20) + (float) below(4) / 4.0f;
            if (i > 0 && below(6) == 0) { /* over the last one, mostly to be folded into it */
                d = list[i - 1];
                if (below(3)) d.alpha = (float) below(258) / 256.0f;
                if (below(3)) d.color = (uint32_t) below(0x1000000);
                if (below(3) == 0) d.item = below(SPECKS);
            } else {
                if (below(8) == 0) d.alpha = (float) below(258) / 256.0f;
                if (below(8) == 0) d.color = below(2) ? 0 : (uint32_t) below(0x1000000);
                if (below(5) == 0) d.scaleX = (float) (1 + below(9));
                if (below(12) == 0) d.scaleX = (float) (below(640) - 320) / 100.0f;
                if (below(12) == 0) d.scaleY = (float) (below(640) - 320) / 100.0f;
                int other = below(400);
                if (other < 6) { d.kind = FILL; d.color = below(2) ? dust : (uint32_t) below(0x1000000); d.item = below(3) ? 0 : 1; d.scaleX = (float) below(60); d.scaleY = (float) below(60); }
                else if (other == 6) { d.kind = CLEAR; d.color = below(2) ? dust : 0; }
                else if (other < 9) { d.kind = BLEND; d.item = below(2) ? bm_add : bm_normal; }
            }
            if (trail >= 0 && below(2)) {
                d = list[trail];
                d.x += (float) (below(3) - 1); d.y += (float) (below(3) - 1); d.alpha = 0.1f + (float) below(200) / 256.0f;
                trail = below(8) ? i : -1;
            } else if (trail < 0 && below(40) == 0) {
                d = (Draw) { .kind = SPRITE, .item = SPECKS + below(ITEMS - SPECKS), .x = d.x, .y = d.y, .scaleX = 1, .scaleY = 1, .alpha = 0.5f, .color = 0xffffff };
                trail = i;
            }
            list[i] = d;
        }
        bool clears = below(10) != 0;
        uint32_t clearColor = below(3) ? 0 : below(2) ? dust : (uint32_t) below(0x1000000);
        bool asInstances = below(2) != 0;
        static Instance instances[MOST];
        int waiting = 0;
        for (int side = 0; side < 2; side++) {
            SWRenderer* swr = sides[side].swr;
            Renderer* renderer = &swr->base;
            beginFrame(side, frame & 1, width, height);
            if (clears) renderer->vtable->clearScreen(renderer, clearColor, 1.0f);
            renderer->vtable->beginView(renderer, viewX, viewY, (width - 2 * margin) * zoom, (height - 2 * margin) * zoom, margin, margin, width - 2 * margin, height - 2 * margin, 0);
            for (int i = 0; i < count; i++) {
                const Draw* d = &list[i];
                if (side == AS_SPECKS && asInstances) {
                    if (d->kind == SPRITE) {
                        Instance* inst = &instances[waiting++];
                        memset(inst, 0, sizeof(*inst));
                        bool second = i % 7 == 0;
                        inst->spriteIndex = second ? (d->item + ITEMS - 1) % ITEMS : d->item;
                        inst->imageIndex = second ? 1.5f : 0.75f;
                        inst->x = d->x; inst->y = d->y; inst->imageXscale = d->scaleX; inst->imageYscale = d->scaleY;
                        inst->imageBlend = d->color; inst->imageAlpha = d->alpha;
                    }
                    if (d->kind != SPRITE || i == count - 1) { drawAsInstances(renderer, instances, waiting); waiting = 0; }
                    if (d->kind == SPRITE) continue;
                }
                if (d->kind == FILL && d->item == 0) renderer->vtable->drawRectangle(renderer, d->x, d->y, d->x + d->scaleX, d->y + d->scaleY, d->color, d->alpha, false);
                else if (d->kind == FILL) renderer->vtable->drawRectangle(renderer, -100, -100, 2000, 2000, d->color, d->alpha, false);
                else if (d->kind == CLEAR) renderer->vtable->clearScreen(renderer, d->color, 1.0f);
                else if (d->kind == BLEND) { swrOverlayFlushForState(swr); swr->blendMode = d->item; }
                /* A whole turn is drawn as no turn, but is never a speck. */
                else renderer->vtable->drawSprite(renderer, d->item, d->x, d->y, 1, 1, d->scaleX, d->scaleY, side == USUAL_WAY ? 360.0f : 0.0f, d->color, d->alpha);
            }
            swrOverlayFlushForState(swr);
            swr->blendMode = bm_normal;
            renderer->vtable->endView(renderer);
            swrOverlayFlush(swr);
            swrTiledOwedSettle(swr);
            if (side == USUAL_WAY && specksDrawn != draws) { fprintf(stderr, "FAIL: the usual way drew specks\n"); return 1; }
            draws = specksDrawn;
        }
        for (int i = 0; i < width * height; i++) {
            uintpixel_t usual = sides[USUAL_WAY].buffers[frame & 1][i], speck = sides[AS_SPECKS].buffers[frame & 1][i];
            if (usual == speck) continue;
            fprintf(stderr, "FAIL: frame %d: %04x at %d,%d instead of %04x\n", frame, speck, i % width, i / width, usual);
            return 1;
        }
    }
    if (specksDrawn < (unsigned) frames * 10) { fprintf(stderr, "FAIL: only %u specks in %d frames\n", specksDrawn, frames); return 1; }
    if (drawnTogether < (unsigned) frames * 2) { fprintf(stderr, "FAIL: only %u specks were drawn together\n", drawnTogether); return 1; }
    printf("PASS: %d frames alike, %u specks and %u together\n", frames, specksDrawn, drawnTogether);
    return 0;
}
