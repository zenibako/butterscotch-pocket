/* Hotland's lava in one pass (SWRenderer_drawWavedPicture) against the draws it stands in for: 640 parts of a sprite
 * and a translucent rectangle. Two renderers draw the same made-up frames, one each way, into two display buffers in
 * turn, with other draws before and after, and all of the buffer must agree at the end of every frame. BS_CHECK_CLEAR
 * has the renderers look for drawing they did not mark as well. No game data. */
#include "sw_renderer_private.h"
#include <stdio.h>
#include "../../sw/sw_renderer.c"

enum { FRAMES = 6000, MAX_W = 320, MAX_H = 288, PAGE_W = 160, PAGE_H = 160, SPRITE_W = 24, SPRITE_H = 20, MAX_BANDS = 34 };
enum { WAVE, SPRITE, ITEMS };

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

static DataWin data[2];
static Side sides[2];

static void fail(const char* what, int frame)
{
    fprintf(stderr, "FAIL: %s in frame %d\n", what, frame);
    exit(1);
}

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

// The same page for both, new for each stretch of frames: a picture of random size at (3, 2), and a sprite with holes.
static void newPage(int width, int height, bool holes)
{
    static uintpixel_t pixels[PAGE_W * PAGE_H];
    uintpixel_t color = 0;
    for (int i = 0; i < PAGE_W * PAGE_H; i++) {
        if (below(3) == 0) color = (uintpixel_t) (0x8000 | below(32768));
        pixels[i] = color;
    }
    for (int y = 0; y < SPRITE_H; y++)
        for (int x = 0; x < SPRITE_W; x++)
            if ((x + y) % 7 == 0) pixels[(PAGE_H - SPRITE_H + y) * PAGE_W + x] = 0;
    if (holes) pixels[(2 + below(height)) * PAGE_W + 3 + below(width)] = 0;
    for (int i = 0; i < 2; i++) {
        SWTexture* page = swrCreateTextureEx(NULL, PAGE_W, PAGE_H, false);
        memcpy(page->buffer, pixels, sizeof(pixels));
        page->immutable = true;
        swrFreeTexture(sides[i].swr->textures[0]);
        sides[i].swr->textures[0] = page;
        TexturePageItem* wave = &data[i].tpag.items[WAVE];
        wave->sourceX = 3; wave->sourceY = 2;
        wave->sourceWidth = wave->targetWidth = wave->boundingWidth = (uint16_t) width;
        wave->sourceHeight = wave->targetHeight = wave->boundingHeight = (uint16_t) height;
        TexturePageItem* sprite = &data[i].tpag.items[SPRITE];
        sprite->sourceX = 0; sprite->sourceY = PAGE_H - SPRITE_H;
        sprite->sourceWidth = sprite->targetWidth = sprite->boundingWidth = SPRITE_W;
        sprite->sourceHeight = sprite->targetHeight = sprite->boundingHeight = SPRITE_H;
    }
}

// As SWRenderer_beginFrame, with a buffer of ours for the platform's.
static void beginFrame(Side* side, int turn, int width, int height)
{
    SWRenderer* swr = side->swr;
    swrOverlayFlush(swr);
    swr->frameCounter++;
    swr->gameW = 2 * width; swr->gameH = 2 * height;
    swr->fb = swr->mainFb = side->buffers[turn];
    swr->fbPitch = swr->width = swr->mainWidth = (uint16_t) width;
    swr->height = swr->mainHeight = (uint16_t) height;
    swr->blendMode = bm_normal;
    swrDirtyAcquire(swr, swr->fb, width, height);
}

static void gameDraws(Renderer* renderer, const SWWavedPicture* p, int width)
{
    for (int band = 0; band < p->bands; band++) {
        float x = p->x[band];
        for (int g = 0; g < p->across; g++) {
            float y = p->y + (float) (band * p->bandRows);
            for (int f = 0; f < p->down; f++) {
                renderer->vtable->drawSpritePart(renderer, p->tpagIndex, 0, (float) (band * p->bandRows), (float) width, (float) p->bandRows,
                                                 x, y, 1, 1, 0, 0, 0, 0xFFFFFF, p->alpha);
                y += (float) (p->bands * p->bandRows);
            }
            x += (float) width;
        }
    }
    renderer->vtable->drawRectangle(renderer, p->fillX1, p->fillY1, p->fillX2, p->fillY2, p->fillColor, p->fillAlpha, false);
}

static void otherDraws(Renderer* renderer, int count, uint32_t draws, float viewX, float viewY)
{
    uint32_t saved = seed;
    seed = draws;
    for (int i = 0; i < count; i++) {
        float x = viewX + (float) (below(MAX_W + 40) - 20), y = viewY + (float) (below(MAX_H + 40) - 20);
        float alpha = below(2) ? 1.0f : fraction();
        if (below(3) == 0) renderer->vtable->drawRectangle(renderer, x, y, x + (float) below(150), y + (float) below(12), (uint32_t) below(0x1000000), alpha, false);
        else renderer->vtable->drawSprite(renderer, SPRITE, x, y, 0, 0, 1, 1, 0, 0xFFFFFF, alpha);
    }
    seed = saved;
}

int main(void)
{
    setenv("BS_CHECK_CLEAR", "1", 1);
    setUp();
    unsigned drawn = 0, refused = 0, whole = 0;
    int width = 100, bands = 20, bandRows = 2, frameW = MAX_W, frameH = 240;
    bool holes = false;
    float x[MAX_BANDS];
    for (int frame = 0; frame < FRAMES; frame++) {
        if (frame % 20 == 0) {
            // The game's own picture half of the time.
            bool own = below(2) == 0;
            width = own ? 100 : 1 + below(130);
            bands = own ? 20 : 1 + below(MAX_BANDS);
            bandRows = own ? 2 : 1 + below(4);
            holes = below(8) == 0;
            newPage(width, bands * bandRows, holes);
            frameH = below(3) == 0 ? MAX_H : 240;
            swrFillExtendRows = frameH == MAX_H ? 24 : 0;
        }
        // Half of the frames as in the game: a view that fills the frame, and copies that reach past all of its sides.
        // The others have a port of their own inside the frame, or copies that leave some of it to the rectangle.
        bool asInGame = below(2) == 0;
        int portX = 0, portY = 0, portW = frameW, portH = frameH;
        if (!asInGame && below(3) == 0) {
            portX = below(120); portY = below(100);
            portW -= portX + below(120); portH -= portY + below(100);
        }
        int viewX = below(3) ? below(1500) : -below(300), viewY = below(3) ? below(900) : -below(300);
        int height = bands * bandRows;
        SWWavedPicture p = { .tpagIndex = WAVE, .bands = bands, .bandRows = bandRows, .x = x, .alpha = 1.0f };
        int startX = asInGame ? 5 + below(width) : below(60), startY = asInGame ? below(height) : below(80) - (below(4) ? 0 : 60);
        p.across = asInGame ? (portW + startX + 5 + width - 1) / width : 4 + below(3);
        p.down = asInGame ? (portH + startY + height - 1) / height : 8 - below(4);
        float left = (float) (viewX - startX), swing = 5.0f * fraction(), phase = 7.0f * fraction();
        if (below(4) == 0) left += fraction();
        for (int band = 0; band < bands; band++) x[band] = left + sinf(phase + (float) band / 3.5f) * swing;
        p.y = (float) (viewY - startY);
        if (!asInGame && below(3) == 0) p.y += fraction();
        // A hair under a whole number, where adding up the positions can round to the next one.
        if (!asInGame && below(4) == 0) { p.y = nextafterf(p.y, -INFINITY); x[below(bands)] = nextafterf(left, -INFINITY); }
        p.fillX1 = (float) viewX - 10.0f; p.fillX2 = (float) (viewX + portW) + 10.0f;
        p.fillY1 = (float) (viewY + swrFillExtendRows) - 10.0f; p.fillY2 = (float) (viewY + portH - swrFillExtendRows) + 10.0f;
        if (!asInGame && below(10) == 0) p.fillX1 += (float) below(40);
        if (!asInGame && below(10) == 0) p.fillX2 -= (float) below(40);
        if (!asInGame && below(10) == 0) p.fillY1 += (float) below(40);
        p.fillColor = below(3) ? 0 : (uint32_t) below(0x1000000);
        p.fillAlpha = below(12) ? 0.2f + 0.6f * fraction() : fraction() * 1.1f;
        if (!asInGame && below(12) == 0) p.alpha = fraction();
        uint32_t clearColor = below(3) ? 0 : (uint32_t) below(0x1000000), before = seed, after = seed ^ 0x5a5a5a5au;
        int beforeCount = below(4) ? 0 : 1 + below(6), afterCount = below(4) ? below(12) : 0;
        for (int side = 0; side < 2; side++) {
            SWRenderer* swr = sides[side].swr;
            Renderer* renderer = &swr->base;
            beginFrame(&sides[side], frame & 1, frameW, frameH);
            renderer->vtable->clearScreen(renderer, clearColor, 1.0f);
            renderer->vtable->beginView(renderer, viewX, viewY, portW, portH, 2 * portX, 2 * portY, 2 * portW, 2 * portH, 0);
            otherDraws(renderer, beforeCount, before, (float) viewX, (float) viewY);
            if (side == 0) {
                gameDraws(renderer, &p, width);
            } else if (SWRenderer_drawWavedPicture(renderer, &p)) {
                if (holes || p.alpha < 0.99f || width < 2 || bandRows < 2) fail("a picture that needs the ordinary draws was taken", frame);
                drawn++;
                whole += swr->dirtyMark == NULL;
            } else {
                gameDraws(renderer, &p, width);
                refused++;
            }
            otherDraws(renderer, afterCount, after, (float) viewX, (float) viewY);
            renderer->vtable->endView(renderer);
            swrOverlayFlush(swr);
            swrTiledOwedSettle(swr);
        }
        for (int i = 0; i < frameW * frameH; i++) {
            uintpixel_t expected = sides[0].buffers[frame & 1][i], actual = sides[1].buffers[frame & 1][i];
            if (actual == expected) continue;
            fprintf(stderr, "FAIL: frame %d, pixel %d,%d: %04x, not %04x (%dx%d picture in bands of %d, port %d,%d %dx%d)\n", frame,
                    i % frameW, i / frameW, (unsigned) actual, (unsigned) expected, width, bands * bandRows, bandRows, portX, portY, portW, portH);
            return 1;
        }
    }
    printf("waved-picture: %d frames agree, %u drawn in one pass (%u of them over the whole buffer), %u left to the ordinary draws\n",
           FRAMES, drawn, whole, refused);
    if (drawn < FRAMES / 4 || whole < FRAMES / 10) { fprintf(stderr, "FAIL: hardly any frame was drawn in one pass\n"); return 1; }
    return 0;
}
