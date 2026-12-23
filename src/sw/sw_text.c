#include <stdlib.h>
#include <limits.h>
#include <float.h>
#include "text_utils.h"
#include "sw_renderer_private.h"

#ifdef SW_PLATFORM_BUTTON_GLYPHS
extern void* platformButtonGlyphTexture(uint16_t codepoint);
#endif

#define SWR_DEBUG_FONT_LINE_HEIGHT  16
#define SWR_DEBUG_FONT_CHAR_WIDTH   8

// ==== Internal structures ====

typedef struct
{
    Font* font;
    TexturePageItem* fontTpag; // single TPAG for regular fonts (NULL for sprite fonts)
    int fontTpagIndex;
    int fontPageId;
    Sprite* spriteFontSprite; // source sprite for sprite fonts (NULL for regular fonts)
}
SwrFontState;

// ==== Internal functions ====

/* Some pixel fonts have a transparent row before their doubled strokes.
 * Averaging from the glyph rectangle's first row splits those strokes into
 * gray edges. Verify every glyph's complete 2x2 pixel grid (either phase on
 * each axis), so half-size text can use the ordinary point sampler instead.
 * Checking the whole font avoids mistaking a small font's one doubled glyph
 * for a doubled font. The font owns this check across texture cache evictions. */
static bool swrGlyphHasPixelBlocks(const SWTexture* texture, int sx, int sy, int sw, int sh, bool* ink)
{
#if PIXEL_SIZE == 16
    for (int phase = 0; phase < 4; ++phase) {
        bool matches = true, anyInk = false;
        for (int y = 0; y < sh && matches; ++y) {
            int partnerY = y + (((y + (phase >> 1)) & 1) ? -1 : 1);
            for (int x = 0; x < sw; ++x) {
                int partnerX = x + (((x + (phase & 1)) & 1) ? -1 : 1);
                uintpixel_t pixel = texture->buffer[(sy + y) * texture->width + sx + x];
                uintpixel_t px = partnerX >= 0 && partnerX < sw ?
                    texture->buffer[(sy + y) * texture->width + sx + partnerX] : 0;
                uintpixel_t py = partnerY >= 0 && partnerY < sh ?
                    texture->buffer[(sy + partnerY) * texture->width + sx + x] : 0;
                anyInk |= (pixel & TRANSPARENT_MASK) != 0;
                if (!(pixel & TRANSPARENT_MASK)) pixel = 0;
                if (!(px & TRANSPARENT_MASK)) px = 0;
                if (!(py & TRANSPARENT_MASK)) py = 0;
                if (pixel != px || pixel != py) { matches = false; break; }
            }
        }
        if (matches) { *ink |= anyInk; return true; }
    }
#else
    (void) texture; (void) sx; (void) sy; (void) sw; (void) sh; (void) ink;
#endif
    return false;
}

static bool swrFontHasDoubledPixels(Font* font, const TexturePageItem* item, const SWTexture* texture)
{
    if (font->swrDoubledPixels != 0) return font->swrDoubledPixels == 1;
    bool ink = false;
    for (uint32_t i = 0; i < font->glyphCount; ++i) {
        const FontGlyph* glyph = &font->glyphs[i];
#ifdef SW_PLATFORM_BUTTON_GLYPHS
        // Generated prompts live outside this font's atlas.
        if (platformButtonGlyphTexture(glyph->character) != NULL) continue;
#endif
        int sx = item->sourceX + glyph->sourceX - texture->originX;
        int sy = item->sourceY + glyph->sourceY - texture->originY;
        int sw = glyph->sourceWidth, sh = glyph->sourceHeight;
        if (sw == 0 || sh == 0) continue;
        if (sx < 0 || sy < 0 || sx + sw > texture->width || sy + sh > texture->height) return false;
        if (!swrGlyphHasPixelBlocks(texture, sx, sy, sw, sh, &ink)) {
            font->swrDoubledPixels = 2;
            return false;
        }
    }
    font->swrDoubledPixels = ink ? 1 : 2;
    return ink;
}

FORCE_INLINE void swrPlotPixel_(Renderer* renderer, int x, int y, uintpixel_t color, int blendmode, int alpha)
{
    SWRenderer* swr = (SWRenderer*) renderer;
    
    if (x < swr->portX || y < swr->portY) return;
    if (x >= swr->maxX || y >= swr->maxY) return;
    
    swrDirtyRow(swr, y, x, x + 1);
    alphaBlend(&swr->fb[y * swr->fbPitch + x], color, blendmode, alpha);
}

static bool swrResolveFontState(SWRenderer* swr, DataWin* dw, Font* font, SwrFontState* state)
{
    state->font = font;
    state->fontTpag = NULL;
    state->fontTpagIndex = 0;
    state->spriteFontSprite = NULL;
    
    if (font->isSpriteFont)
    {
        state->spriteFontSprite = &dw->sprt.sprites[font->spriteIndex];
    }
    else
    {
        state->fontTpagIndex = font->tpagIndex;
        if (state->fontTpagIndex < 0) return false;
        
        state->fontTpag = &dw->tpag.items[state->fontTpagIndex];
        int16_t pageId = state->fontTpag->texturePageId;
        if (0 > pageId || (uint32_t) pageId >= swr->totalTextureCount) return false;
        if (!swrTextureForItem(swr, state->fontTpagIndex)) return false;
        
        state->fontPageId = pageId;
    }
    
    return true;
}

static bool swrResolveGlyph(
    SWRenderer* swr, DataWin* dw, SwrFontState* state, FontGlyph* glyph, float cursorX, float cursorY,
    int* tpagIndex, int* pageId, int* sx, int* sy, int* sw, int* sh, float* dx, float* dy
)
{
    Font* font = state->font;
    if (font->isSpriteFont && state->spriteFontSprite != NULL)
    {
        Sprite* sprite = state->spriteFontSprite;
        int32_t glyphIndex = (int32_t) (glyph - font->glyphs);
        if (0 > glyphIndex ||  glyphIndex >= (int32_t) sprite->textureCount) return false;

        int32_t tpagIdx = sprite->tpagIndices[glyphIndex];
        if (0 > tpagIdx) return false;

        TexturePageItem* glyphTpag = &dw->tpag.items[tpagIdx];
        int16_t pid = glyphTpag->texturePageId;
        if (0 > pid || (uint32_t) pid >= swr->totalTextureCount) return false;
        if (!swrTextureForItem(swr, tpagIdx)) return false;

        *tpagIndex = tpagIdx;
        *pageId = glyphTpag->texturePageId;
        
        *sx = glyphTpag->sourceX;
        *sy = glyphTpag->sourceY;
        *sw = glyphTpag->sourceWidth;
        *sh = glyphTpag->sourceHeight;
        
        *dx = cursorX + glyph->offset;
        *dy = cursorY + glyphTpag->targetY - sprite->originY;
    }
    else
    {
        *tpagIndex = state->fontTpagIndex;
        *pageId = state->fontPageId;
        
        *sx = state->fontTpag->sourceX + glyph->sourceX;
        *sy = state->fontTpag->sourceY + glyph->sourceY;
        *sw = glyph->sourceWidth;
        *sh = glyph->sourceHeight;
        
        *dx = cursorX + glyph->offset;
        *dy = cursorY;
    }
    
    return true;
}

#ifdef SW_ENABLE_DEBUG_FONT

#include "sw_debug_font.h"

static void swrDrawDebugFontChar(SWRenderer* swr, char chr, int ax, int ay, uint32_t color, float alphaf)
{
    if (chr == ' ')
        return;
    if (chr < '!' || chr > '~')
        chr = '?';
    
    int alpha = swrIntAlpha(alphaf);
    int blendmode = swr->blendMode;
    
    uintpixel_t actualColor = swrConvertPixel(color);
    for (int y = 0; y < SWR_DEBUG_FONT_LINE_HEIGHT; y++)
    {
        for (int x = 0; x < SWR_DEBUG_FONT_CHAR_WIDTH; x++)
        {
            uint8_t row = swrDebugFont1bpp[chr * SWR_DEBUG_FONT_LINE_HEIGHT + y];
            
            if (row & (1 << (SWR_DEBUG_FONT_CHAR_WIDTH - 1 - x)))
                swrPlotPixel_(&swr->base, ax + x, ay + y, actualColor, blendmode, alpha);
        }
    }
}

#endif

// ==== Exposed interface ====

void swrDrawText(SWRenderer* swr, const char* text, float x, float y, float xscale, float yscale, float angleDeg, int32_t color, float alpha, float lineSeparation)
{
    Renderer* renderer = &swr->base;
    DataWin* dwin = renderer->dataWin;
    
    int32_t fontIndex = renderer->drawFont;
    if (0 > fontIndex || dwin->font.count <= (uint32_t) fontIndex) return;

    Font* font = &dwin->font.fonts[fontIndex];
    
    SwrFontState fontState;
    memset(&fontState, 0, sizeof fontState); // silence warning treated as error
    
    if (!swrResolveFontState(swr, dwin, font, &fontState)) return;
    
    // TODO: do we need to mirror the way the text scrolls too?!
    float cosA = 1.0f, sinA = 0.0f, angleRad = 0.0f;
    bool mustRotate = swrMustRotateSensitive(angleDeg);
    if (UNLIKELY(mustRotate))
    {
        angleRad = GMLReal_radians(-angleDeg);
#if defined(OF_FAST_LOOP) && !defined(OF_PC) && defined(USE_FLOAT_REALS)
        exactSinCosf(angleRad, &sinA, &cosA); /* musl's sinf and cosf, bit for bit */
#else
        cosA = cosf(angleRad);
        sinA = sinf(angleRad);
#endif
    }
    
    int textLen = (int) strlen(text);
    int lineCount = TextUtils_countLines(text, textLen);
    float lineStride = (0.0f > lineSeparation) ? TextUtils_lineStride(font) : (lineSeparation / (font->scaleY != 0.0f ? font->scaleY : 1.0f));

    // Vertical alignment offset
    float totalHeight = (float) lineCount * lineStride;
    float valignOffset = 0;
    if (renderer->drawValign == 1) valignOffset = -totalHeight / 2.0f;
    else if (renderer->drawValign == 2) valignOffset = -totalHeight;
    
    xscale *= font->scaleX;
    yscale *= font->scaleY;

    // Iterate through lines. HTML5 subtracts ascenderOffset from the per-line y offset
    // (see yyFont.GR_Text_Draw), shifting glyphs up so the baseline aligns with the drawn y.
    float cursorY = valignOffset - (float) font->ascenderOffset;
    int32_t lineStart = 0;

    for (int32_t lineIdx = 0; lineCount > lineIdx; lineIdx++) {
        // Find end of current line
        int32_t lineEnd = lineStart;
        while (textLen > lineEnd && !TextUtils_isNewlineChar(text[lineEnd])) {
            lineEnd++;
        }
        int32_t lineLen = lineEnd - lineStart;

        // Horizontal alignment offset for this line
        float lineWidth = TextUtils_measureLineWidth(font, text + lineStart, lineLen);
        float halignOffset = 0;
        if (renderer->drawHalign == 1) halignOffset = -lineWidth / 2.0f;
        else if (renderer->drawHalign == 2) halignOffset = -lineWidth;

        float cursorX = halignOffset;

        // Render each glyph in the line - decode each codepoint once and carry it forward as next iteration's ch (also used for kerning)
        int32_t pos = 0;
        uint16_t ch = 0;
        bool hasCh = false;
        if (lineLen > pos) {
            ch = TextUtils_decodeUtf8(text + lineStart, lineLen, &pos);
            hasCh = true;
        }

        while (hasCh) {
            FontGlyph* glyph = TextUtils_findGlyph(font, ch);

            uint16_t nextCh = 0;
            bool hasNext = lineLen > pos;
            if (hasNext) nextCh = TextUtils_decodeUtf8(text + lineStart, lineLen, &pos);

            if (glyph != nullptr) {
                bool drewSuccessfully = false;
                if (glyph->sourceWidth != 0 && glyph->sourceHeight != 0) {
                    int fontTpagIndex = 0, pageId = 0;
                    int sx, sy, sw, sh, dw, dh;
                    float dx, dy;
                    SWTexture* texture = NULL;
                    bool resolved = false;
#ifdef SW_PLATFORM_BUTTON_GLYPHS
                    texture = (SWTexture*) platformButtonGlyphTexture(ch);
                    if (texture != NULL) {
                        sx = sy = 0;
                        sw = texture->width; sh = texture->height;
                        dx = cursorX + glyph->offset; dy = cursorY;
                        resolved = true;
                    } else
#endif
                    if (swrResolveGlyph(swr, dwin, &fontState, glyph, cursorX, cursorY,
                            &fontTpagIndex, &pageId, &sx, &sy, &sw, &sh, &dx, &dy)) {
                        texture = swrTextureForItem(swr, fontTpagIndex);
                        resolved = texture != NULL;
                    }
                    if (resolved)
                    {
                        dx *= xscale; dx += x;
                        dy *= xscale; dy += y;
                        dw = swrCeiling(xscale * glyph->sourceWidth);
                        dh = swrCeiling(yscale * glyph->sourceHeight);
                        
                        // TODO: at 640x480, for some reason, without this fixup the
                        // letters in the "Name the fallen human." screen don't shake
                        dx = roundf(dx * 2) / 2;
                        dy = roundf(dy * 2) / 2;
                        
                        // Resolving the glyph has already loaded this; it is the cached texture.
                        if (texture != NULL)
                        {
                            sx -= texture->originX;
                            sy -= texture->originY;
                        
                            if (UNLIKELY(mustRotate))
                            {
                                dx -= x;
                                dy -= y;
                                float ndx = cosA * dx - sinA * dy;
                                float ndy = sinA * dx + cosA * dy;
                                ndx += x;
                                ndy += y;
                                swrDrawSpriteRotated(renderer, ndx, ndy, dw, dh, texture, sx, sy, sw, sh, color, alpha, angleDeg, 0.0f, 0.0f, false);
                            }
                            else
                            {
                                unsigned fontFlags = (uint32_t) renderer->drawFont < swr->contrastFontCount ?
                                    swr->contrastFonts[renderer->drawFont] : 0;
                                bool doubled = swrFavorSpeed && swrSmoothMinify && !font->isSpriteFont &&
                                    font->antiAliasing == 0 && texture->immutable &&
                                    xscale * swr->scaleX == 0.5f && yscale * swr->scaleY == 0.5f &&
                                    swrFontHasDoubledPixels(font, fontState.fontTpag, texture);
                                if (doubled)
                                    swrDrawDoubledGlyph(renderer, dx, dy, dw, dh, texture, sx, sy, sw, sh, color, alpha);
                                // The platform opts bubble fonts into black ink and HUD fonts into
                                // white ink independently; other colors retain their ordinary sampling.
                                else if (!font->isSpriteFont && font->antiAliasing == 0 &&
                                         (((fontFlags & SWR_FONT_BUBBLE_CONTRAST) && (color & 0xFFFFFF) == 0) ||
                                          ((fontFlags & SWR_FONT_WHITE_CONTRAST) && (color & 0xFFFFFF) == 0xFFFFFF)))
                                    swrDrawContrastSprite(renderer, dx, dy, dw, dh, texture, sx, sy, sw, sh, color, alpha,
                                                          (color & 0xFFFFFF) == 0 ? SWR_CONTRAST_BUBBLE_GLYPH : SWR_CONTRAST_UI_GLYPH);
                                else
                                    swrDrawSprite(renderer, dx, dy, dw, dh, texture, sx, sy, sw, sh, color, alpha);
                            }
                        
                            drewSuccessfully = true;
                        }
                    }
                }

                cursorX += glyph->shift;
                if (drewSuccessfully && hasNext) {
                    cursorX += TextUtils_getKerningOffset(glyph, nextCh);
                }
            }

            ch = nextCh;
            hasCh = hasNext;
        }

        cursorY += lineStride;
        // Skip past the newline, treating \r\n and \n\r as single breaks
        if (textLen > lineEnd) {
            lineStart = TextUtils_skipNewline(text, lineEnd, textLen);
        } else {
            lineStart = lineEnd;
        }
    }
}

#ifdef SW_HAS_PREMUL_BLEND
// ==== Glowing text ====
//
// The nine copies of a letter have one colour, so what they leave of a pixel depends only on how many of each lot cover
// it: the middle one, those a pixel to a side and those a pixel off both ways, in that order. That is looked up, and
// every pixel is read and written once.

enum { SWR_GLOW_MAX_W = 8, SWR_GLOW_MAX_H = 32 };

// The nine texels around a pixel as bits, three to a column with the upper one lowest: those that each lot puts on it.
enum { SWR_GLOW_MIDDLE = 0x010, SWR_GLOW_SIDES = 0x0AA, SWR_GLOW_CORNERS = 0x145 };

typedef struct {
    union {
        uint8_t level[32];   // of each level of a channel, what is left of it
        uint32_t words[8];
    } after[50];             // by the copies over it: 1 for the middle one, 2 for each at a side and 10 for each at a corner
    uint8_t copies[512];     // that sum for each set of texels
    int level, alpha[3];     // what `after` was made for: the text's colour, a grey, and the lots' alphas
} SWGlowTable;

static const SWGlowTable* swrGlowTable(int level, const int alpha[3])
{
    static SWGlowTable table;
    if (table.copies[SWR_GLOW_MIDDLE] == 0) {
        for (int texels = 1; texels < 512; texels++) {
            int one = texels & -texels;
            table.copies[texels] = (uint8_t) (table.copies[texels ^ one] + (one & SWR_GLOW_MIDDLE ? 1 : one & SWR_GLOW_SIDES ? 2 : 10));
        }
        for (int i = 0; i < 32; i++) table.after[0].level[i] = (uint8_t) i;
    } else if (table.level == level && table.alpha[0] == alpha[0] && table.alpha[1] == alpha[1] && table.alpha[2] == alpha[2]) {
        return &table;
    }
    table.level = level;
    memcpy(table.alpha, alpha, sizeof(table.alpha));
    for (int copies = 1; copies < 50; copies++) {
        // The last of them goes over what the others left, as swrDrawSpriteUnpinned blends it. Two levels to a multiply.
        int lot = copies >= 10 ? 2 : copies >= 2 ? 1 : 0, others = copies - (lot == 2 ? 10 : lot == 1 ? 2 : 1);
        uint32_t cover = alpha[lot] > 253 ? 256 : (uint32_t) alpha[lot], add = (uint32_t) level * cover * 0x10001;
        for (int i = 0; i < 8; i++) {
            uint32_t under = table.after[others].words[i];
            uint32_t even = (under & 0x00FF00FF) * (256 - cover) + add, odd = ((under >> 8) & 0x00FF00FF) * (256 - cover) + add;
            table.after[copies].words[i] = ((even >> 8) & 0x00FF00FF) | (odd & 0xFF00FF00);
        }
    }
    return &table;
}

// Draws the w x h texels at (sx, sy) with their top left corner at each of x by y, of which the second is a pixel further
// and the third a pixel back.
static bool swrDrawGlow(SWRenderer* swr, const SWTexture* texture, int sx, int sy, int w, int h, const int x[3], const int y[3],
                        uintpixel_t tintColor, const int alpha[3])
{
    int left = x[2], top = y[2], level = tint(tintColor, 0xFFFF) & 0x1F;
    if (swr->blendMode != bm_normal || tint(tintColor, 0xFFFF) != (0x8000 | level * 0x421) ||
        w * h < 2 || w > SWR_GLOW_MAX_W || h > SWR_GLOW_MAX_H ||
        sx < 0 || sy < 0 || sx + w > texture->width || sy + h > texture->height ||
        x[1] != x[0] + 1 || x[2] != x[0] - 1 || y[1] != y[0] + 1 || y[2] != y[0] - 1 ||
        left < swr->portX || top < swr->portY || x[1] + w > swr->maxX || y[1] + h > swr->maxY) return false;

    // The opaque texels of each row, three bits apart. All of them have to be white.
    uint32_t rows[SWR_GLOW_MAX_H + 4];
    int32_t missing = 0;
    rows[0] = rows[1] = rows[h + 2] = rows[h + 3] = 0;
    for (int row = 0; row < h; row++) {
        const uintpixel_t* first = &texture->buffer[(sy + row) * texture->width + sx];
        uint32_t texels = 0;
        for (const uintpixel_t* texel = first + w; texel != first;) {
            int32_t color = (int16_t) *--texel, opaque = color >> 31; // all ones when it is
            texels = (texels << 3) - (uint32_t) opaque;
            missing |= ~color & opaque;
        }
        rows[row + 2] = texels << 6;
    }
    if (missing != 0) return false;

    // The copies too faint to draw.
    uint32_t seen = 0;
    int faintest = swrFavorSpeed ? 9 : 4;
    if (alpha[0] >= faintest) seen |= SWR_GLOW_MIDDLE;
    if (alpha[1] >= faintest) seen |= SWR_GLOW_SIDES;
    if (alpha[2] >= faintest) seen |= SWR_GLOW_CORNERS;
    if (seen == 0) return true;

    const SWGlowTable* table = swrGlowTable(level, alpha);
    swrDirtyRect(swr, left, top, x[1] + w, y[1] + h);
    for (int row = 0; row < h + 2; row++) {
        uint32_t texels = rows[row] | rows[row + 1] << 1 | rows[row + 2] << 2;
        for (uintpixel_t* dst = &swr->fb[(top + row) * swr->fbPitch + left]; texels != 0; texels >>= 3, dst++) {
            uint32_t around = texels & seen;
            if (around == 0) continue;
            const uint8_t* after = table->after[table->copies[around]].level;
            uint32_t under = *dst;
            *dst = (uintpixel_t) (0x8000 | after[(under >> 10) & 0x1F] << 10 | after[(under >> 5) & 0x1F] << 5 | after[under & 0x1F]);
        }
    }
    return true;
}
#endif

bool swrDrawGlowingText(SWRenderer* swr, const char* text, const SWGlowingText* glow)
{
#ifdef SW_HAS_PREMUL_BLEND
    const Renderer* renderer = &swr->base;
    const DataWin* dwin = renderer->dataWin;
    swrOverlayFlush(swr);
    // One plain character of a font on a texture page, at its own size and drawn to the right of its place.
    uint8_t character = (uint8_t) text[0];
    if (character == 0 || character >= 128 || text[1] != 0 || TextUtils_isNewlineChar(text[0]) ||
        renderer->drawFont < 0 || (uint32_t) renderer->drawFont >= dwin->font.count) return false;
    const Font* font = &dwin->font.fonts[renderer->drawFont];
    const FontGlyph* glyph = font->glyphLUT[character];
    if (glyph == NULL || font->isSpriteFont || font->tpagIndex < 0 || renderer->drawHalign != 0 || renderer->drawValign != 0 ||
        font->scaleX != 1.0f || font->scaleY != 1.0f || swr->scaleX != 1.0f || swr->scaleY != 1.0f) return false;
    const SWTexture* texture = swrTextureForItem(swr, font->tpagIndex);
    if (texture == NULL) return false;

    // Where the copies land, worked out as swrDrawText and swrDrawSprite do it.
    int x[3], y[3], alpha[3];
    for (int i = 0; i < 3; i++) {
        float dx = (float) glyph->offset + glow->x[i], dy = -(float) font->ascenderOffset + glow->y[i];
        dx = roundf(dx * 2) / 2;
        dy = roundf(dy * 2) / 2;
        swrTransformPosIfNeeded(swr, &dx, &dy);
        x[i] = swrFloor(dx);
        y[i] = swrFloor(dy);
        alpha[i] = swrIntAlpha(glow->alpha[i]);
    }
    const TexturePageItem* tpag = &dwin->tpag.items[font->tpagIndex];
    return swrDrawGlow(swr, texture, tpag->sourceX + glyph->sourceX - texture->originX, tpag->sourceY + glyph->sourceY - texture->originY,
                       glyph->sourceWidth, glyph->sourceHeight, x, y, swrConvertPixel(renderer->drawColor), alpha);
#else
    (void) swr; (void) text; (void) glow;
    return false;
#endif
}

#ifdef SW_ENABLE_DEBUG_FONT

void swrDrawDebugText(SWRenderer* swr, const char* text, int x, int y, uint32_t color, float alpha)
{
    int px = 0;
    int py = 0;
    
    while (*text)
    {
        char chr = *text;
        text++;
        
        if (chr == '\n') {
            px = 0;
            py += SWR_DEBUG_FONT_LINE_HEIGHT;
            continue;
        }
        
        swrDrawDebugFontChar(swr, chr, x + px, y + py, color, alpha);
        px += SWR_DEBUG_FONT_CHAR_WIDTH;
    }
}

#else

void swrDrawDebugText(SWRenderer* swr, const char* text, int x, int y, uint32_t color, float alpha)
{
    (void) swr;
    (void) text;
    (void) x;
    (void) y;
    (void) color;
    (void) alpha;
}

#endif
