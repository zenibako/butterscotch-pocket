/* Deltarune's glowing letters in one pass (SWRenderer_drawGlowingText) against the nine draws of each they stand in for.
 * Two renderers draw the same made-up frames, one each way, into two display buffers in turn, with other draws before
 * and between, and all of the buffer must agree at the end of every frame. BS_CHECK_CLEAR has the renderers look for
 * drawing they did not mark as well. No game data. */
#include "sw_renderer_private.h"
#include <stdio.h>
#include "../../sw/sw_renderer.c"

enum { MAX_W = 320, MAX_H = 240, PAGE_W = 256, PAGE_H = 256, CELL_W = 16, CELL_H = 40, FIRST = 33, GLYPHS = 90 };
enum { FONT, SPRITE, ITEMS };

static uint32_t seed = 178;
static int below(int limit)
{
    seed = seed * 1103515245u + 12345u;
    return (int) ((seed >> 16) % (unsigned) limit);
}
static float fraction(void) { return (float) below(4096) / 4096.0f; }

typedef struct {
    SWRenderer* swr;
    uintpixel_t buffers[2][MAX_W * MAX_H];
} Side;

static DataWin data[2];
static Font fonts[2];
static FontGlyph glyphs[GLYPHS];
static Side sides[2];

static void setUp(void)
{
    for (int i = 0; i < 2; i++) {
        data[i].tpag.items = (TexturePageItem*) safeCalloc(ITEMS, sizeof(TexturePageItem));
        data[i].tpag.count = ITEMS;
        data[i].txtr.count = 1;
        data[i].font.fonts = &fonts[i];
        data[i].font.count = 1;
        Renderer* renderer = SWRenderer_create();
        renderer->vtable->init(renderer, &data[i]);
        sides[i].swr = (SWRenderer*) renderer;
        sides[i].swr->fbIsPlatform = true;
    }
}

/* The same page and font for both: letters mostly of the size the game's have, white, some with a texel of another
 * colour. What is transparent has a colour here and there. */
static void newPage(void)
{
    static uintpixel_t pixels[PAGE_W * PAGE_H];
    bool blank = below(4) != 0;
    int width = below(3) ? 6 : 1 + below(9), height = below(3) ? 16 : 1 + below(33);
    memset(pixels, 0, sizeof(pixels));
    memset(glyphs, 0, sizeof(glyphs));
    for (int i = 0; i < GLYPHS; i++) {
        FontGlyph* glyph = &glyphs[i];
        bool own = below(8) == 0;
        glyph->character = (uint16_t) (FIRST + i);
        glyph->sourceX = (uint16_t) (i % (PAGE_W / CELL_W) * CELL_W);
        glyph->sourceY = (uint16_t) (i / (PAGE_W / CELL_W) * CELL_H);
        glyph->sourceWidth = (uint16_t) (own ? below(11) : width);
        glyph->sourceHeight = (uint16_t) (own ? below(36) : height);
        glyph->shift = (int16_t) (glyph->sourceWidth + 2);
        glyph->offset = (int16_t) (below(3) ? 0 : below(7) - 3);
        int ink = 1 + below(7);
        for (int y = 0; y < CELL_H; y++) for (int x = 0; x < CELL_W; x++) {
            bool in = x < glyph->sourceWidth && y < glyph->sourceHeight && below(8) < ink;
            pixels[(glyph->sourceY + y) * PAGE_W + glyph->sourceX + x] = in ? 0xFFFF : blank || below(2) ? 0 : (uintpixel_t) below(32768);
        }
        if (below(30) == 0 && glyph->sourceWidth != 0 && glyph->sourceHeight != 0)
            pixels[(glyph->sourceY + below(glyph->sourceHeight)) * PAGE_W + glyph->sourceX + below(glyph->sourceWidth)] = (uintpixel_t) (0x8000 | below(32768));
    }
    if (below(3) == 0) glyphs[below(GLYPHS)].character = '\n'; /* never drawn all the same */
    Font font = { .present = true, .scaleX = 1.0f, .scaleY = 1.0f, .tpagIndex = FONT, .glyphs = glyphs, .glyphCount = GLYPHS,
                  .maxGlyphHeight = (uint32_t) height, .ascenderOffset = below(3) ? 0 : below(9) - 4 };
    if (below(60) == 0) font.scaleX = 0.5f + fraction();
    if (below(60) == 0) font.scaleY = 0.5f + fraction();
    for (int i = 0; i < 2; i++) {
        SWTexture* page = swrCreateTextureEx(NULL, PAGE_W, PAGE_H, false);
        memcpy(page->buffer, pixels, sizeof(pixels));
        page->immutable = true;
        swrFreeTexture(sides[i].swr->textures[0]);
        sides[i].swr->textures[0] = page;
        fonts[i] = font;
        Font_buildGlyphLUT(&fonts[i]);
        data[i].tpag.items[FONT] = (TexturePageItem) { .sourceWidth = PAGE_W, .sourceHeight = PAGE_H, .targetWidth = PAGE_W, .targetHeight = PAGE_H,
                                                       .boundingWidth = PAGE_W, .boundingHeight = PAGE_H };
        data[i].tpag.items[SPRITE] = (TexturePageItem) { .sourceWidth = 90, .sourceHeight = 70, .targetWidth = 90, .targetHeight = 70,
                                                         .boundingWidth = 90, .boundingHeight = 70 };
    }
}

/* As SWRenderer_beginFrame, with a buffer of ours for the platform's. */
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

/* The order the game has them in. */
static void nineDraws(Renderer* renderer, const char* text, const SWGlowingText* glow)
{
    static const uint8_t copies[9][3] = { {0, 0, 0}, {1, 0, 1}, {2, 0, 1}, {0, 1, 1}, {0, 2, 1}, {1, 1, 2}, {2, 2, 2}, {2, 1, 2}, {1, 2, 2} };
    for (int i = 0; i < 9; i++) {
        renderer->drawAlpha = glow->alpha[copies[i][2]];
        renderer->vtable->drawText(renderer, text, glow->x[copies[i][0]], glow->y[copies[i][1]], 1.0f, 1.0f, 0.0f, -1.0f);
    }
    renderer->drawAlpha = 1.0f;
}

/* Something under the letters: rectangles and sprites, some of them taking away light, which leaves pixels without the
 * opacity bit. */
static void otherDraw(Renderer* renderer, uint32_t draw, float viewX, float viewY)
{
    uint32_t saved = seed;
    seed = draw;
    SWRenderer* swr = (SWRenderer*) renderer;
    float x = viewX + (float) (below(MAX_W + 40) - 20), y = viewY + (float) (below(MAX_H + 40) - 20), alpha = below(2) ? 1.0f : fraction();
    uint32_t color = (uint32_t) below(32768) << 9 | (uint32_t) below(512);
    swr->blendMode = below(3) ? bm_normal : below(2) ? bm_add : bm_subtract;
    if (below(3)) renderer->vtable->drawRectangle(renderer, x, y, x + (float) below(150), y + (float) below(60), color, alpha, false);
    else renderer->vtable->drawSprite(renderer, SPRITE, x, y, 0, 0, 1, 1, 0, 0xFFFFFF, alpha);
    swr->blendMode = bm_normal;
    seed = saved;
}

static float anyAlpha(float usual)
{
    switch (below(10)) {
    case 0: return (float) below(3) * 0.5f;
    case 1: return (float) (below(12) + 1) / 256.0f; /* too faint, or only just not */
    case 2: return (float) (250 + below(8)) / 256.0f;
    case 3: return fraction() * 1.2f - 0.1f;
    default: return usual;
    }
}

int main(int argc, char** argv)
{
    int frames = argc > 1 ? atoi(argv[1]) : 4000;
    setenv("BS_CHECK_CLEAR", "1", 1);
    setUp();
    unsigned drawn = 0, refused = 0, fast = 0;
    for (int frame = 0; frame < frames; frame++) {
        if (frame % 20 == 0) newPage();
        swrFavorSpeed = below(3) == 0;
        int frameW = MAX_W, frameH = below(4) ? 240 : 224;
        int portX = 0, portY = 0, portW = frameW, portH = frameH;
        bool part = below(3) == 0;
        if (part) {
            portX = below(100); portY = below(80);
            portW -= portX + below(100); portH -= portY + below(80);
        }
        int viewX = below(3) ? 0 : below(3000) - 400, viewY = below(3) ? 0 : below(3000) - 400, viewW = portW, viewH = portH;
        if (below(40) == 0) viewW = below(2) ? portW / 2 : portW - 10 + below(20);
        if (below(40) == 0) viewH = below(2) ? portH / 2 : portH - 10 + below(20);
        uint32_t clearColor = below(3) ? 0 : (uint32_t) below(0x1000000);
        int count = 1 + below(30);
        for (int side = 0; side < 2; side++) {
            Renderer* renderer = &sides[side].swr->base;
            beginFrame(&sides[side], frame & 1, frameW, frameH);
            renderer->vtable->clearScreen(renderer, clearColor, 1.0f);
            renderer->vtable->beginView(renderer, viewX, viewY, viewW, viewH, 2 * portX, 2 * portY, 2 * portW, 2 * portH, 0);
            renderer->drawFont = 0;
        }
        for (int i = below(6); i > 0; i--) {
            uint32_t draw = seed + 977u * (uint32_t) i;
            for (int side = 0; side < 2; side++) otherDraw(&sides[side].swr->base, draw, (float) viewX, (float) viewY);
        }
        /* The middle copy nearly at full strength, and all of it breathing. */
        float fade = below(3) ? 1.0f : fraction();
        SWGlowingText glow = { .alpha = { anyAlpha((0.75f + 0.15f * fraction()) * fade), anyAlpha((0.2f + 0.2f * fraction()) * fade), anyAlpha((0.04f + 0.08f * fraction()) * fade) } };
        float lineX = (float) (viewX + below(portW)), lineY = (float) (viewY + below(portH - 20));
        if (below(2) == 0) { lineX += fraction(); lineY += fraction(); }
        uint32_t color = below(3) ? 0xFFFFFF : below(4) ? 0x010101u * (uint32_t) below(256) : (uint32_t) below(0x1000000);
        for (int i = 0; i < count; i++) {
            char text[3] = { (char) (FIRST + below(GLYPHS)), 0, 0 };
            if (below(100) == 0) text[1] = 'x';
            if (below(100) == 0) text[0] = below(2) ? '\n' : (char) 200;
            float x = lineX, y = lineY;
            if (below(50) == 0) x = nextafterf(floorf(x) + 0.25f * (float) below(4), below(2) ? -INFINITY : INFINITY);
            if (below(50) == 0) y = nextafterf(floorf(y) + 0.25f * (float) below(4), below(2) ? -INFINITY : INFINITY);
            if (below(20) == 0) glow.alpha[below(3)] = anyAlpha(fraction());
            if (below(20) == 0) color = below(3) == 0 ? 0 : 0x010101u * (uint32_t) below(256);
            glow.x[0] = x; glow.x[1] = x + 1.0f; glow.x[2] = x - 1.0f;
            glow.y[0] = y; glow.y[1] = y + 1.0f; glow.y[2] = y - 1.0f;
            if (below(200) == 0) glow.x[1 + below(2)] += 1.0f;
            if (below(200) == 0) glow.y[1 + below(2)] += 1.0f;
            int halign = below(100) ? 0 : below(3), valign = below(100) ? 0 : below(3), mode = below(100) ? bm_normal : bm_add;
            for (int side = 0; side < 2; side++) {
                SWRenderer* swr = sides[side].swr;
                Renderer* renderer = &swr->base;
                renderer->drawColor = color; renderer->drawAlpha = 1.0f;
                renderer->drawHalign = halign; renderer->drawValign = valign;
                swr->blendMode = mode;
                if (side == 0) nineDraws(renderer, text, &glow);
                else if (SWRenderer_drawGlowingText(renderer, text, &glow)) { drawn++; fast += swrFavorSpeed; }
                else { nineDraws(renderer, text, &glow); refused++; }
                swr->blendMode = bm_normal;
            }
            lineX += (float) (below(4) ? 8 : below(12));
            if (below(12) == 0 || (lineX > (float) (viewX + portW) && below(8))) {
                lineX = (float) (viewX + below(portW));
                lineY = (float) (viewY + below(portH - 20));
            }
            if (below(15) == 0) {
                uint32_t draw = seed;
                for (int side = 0; side < 2; side++) otherDraw(&sides[side].swr->base, draw, (float) viewX, (float) viewY);
            }
        }
        for (int side = 0; side < 2; side++) {
            SWRenderer* swr = sides[side].swr;
            swr->base.vtable->endView(&swr->base);
            swrOverlayFlush(swr);
            swrTiledOwedSettle(swr);
        }
        for (int i = 0; i < frameW * frameH; i++) {
            uintpixel_t expected = sides[0].buffers[frame & 1][i], actual = sides[1].buffers[frame & 1][i];
            if (actual == expected) continue;
            fprintf(stderr, "FAIL: frame %d, pixel %d,%d: %04x, not %04x (%d letters, last alphas %.4f %.4f %.4f, speed %d)\n", frame, i % frameW, i / frameW,
                    (unsigned) actual, (unsigned) expected, count, (double) glow.alpha[0], (double) glow.alpha[1], (double) glow.alpha[2], (int) swrFavorSpeed);
            return 1;
        }
    }
    printf("glowing text: %d frames agree, %u letters drawn in one pass (%u of them with speed favoured), %u left to the nine draws\n", frames, drawn, fast, refused);
    if (drawn < 2 * refused) { fprintf(stderr, "FAIL: too few letters were drawn in one pass\n"); return 1; }
    return 0;
}
