#ifndef _SW_DRAWING_H
#define _SW_DRAWING_H

#include "sw_made.h"

enum {
    SWR_LINE_ALIGN_CENTER,
    SWR_LINE_ALIGN_M1,
    SWR_LINE_ALIGN_P1,
};

bool swrSwitchToSurface(Renderer* renderer, int32_t targetSurfaceId, bool restoreOldView);
void swrFreeRotatedRasters(SWTexture* texture);
// When true, sprites drawn at roughly half size are box-filtered instead of point-sampled.
extern bool swrSmoothMinify;
// Frame skipping: while true, nothing is drawn to the screen. The game's Draw
// events still run (games keep logic in them), and drawing to surfaces still
// happens because a surface outlives the frame; only the pixel work for the
// screen itself is left out. The platform sets it before a frame it will not
// present and must not change it between beginFrame and endFrameEnd.
extern bool swrSkipFrame;
#define SWR_SKIPPED(swr) (swrSkipFrame && !(swr)->drawingToSurface)
extern bool swrMirrorMerge;
extern bool swrFavorSpeed;
// When false, GMS2 tile layers are drawn cell by cell through drawSpritePart (for comparing).
extern bool swrTileLayerFast;
bool swrMirrorHoldFill(Renderer* renderer, float x1, float y1, float x2, float y2, uintpixel_t pxcolor, float alpha);

void swrPlotPixel(Renderer* renderer, float x, float y, uintpixel_t color, float alpha);
void swrDrawLine(Renderer* renderer, float x1, float y1, float x2, float y2, float width, uintpixel_t color, uintpixel_t color2, float alpha, int alignment);

// Flowey's kept art, whole and in pieces: some rows [from, to) of a layer, or some of its turned stamps.
typedef enum { SWR_AHEAD_CANNOT, SWR_AHEAD_MORE, SWR_AHEAD_MADE } SwrAheadResult;
enum {
    SWR_FLOWEY_BACKDROP_PIPE_LAYERS = 6,
    SWR_FLOWEY_PIPE_ROWS = 91,
    SWR_FLOWEY_SEGMENT_STAMPS = 16, // a left and a right one at a time
    SWR_FLOWEY_EYE_STAMPS = 20,
    SWR_FLOWEY_STALK_EYE_STAMPS = 26,
    SWR_FLOWEY_STALK_EYES_HEIGHT = 65
};
SWTexture* swrMakeFloweyPipeBackdrop(const SWTexture* pipe, int sx, int sy);
SWTexture* swrNewFloweyPipeBackdrop(const SWTexture* pipe, int sx, int sy);
void swrAddFloweyPipeBackdropLayer(SWTexture* art, const SWTexture* pipe, int sx, int sy, int layer, int from, int to);
SwrAheadResult swrMakeFloweyArtRows(SWTexture* texture, int sx, int sy, int sw, int sh, int kind, SWFloweyArtWork* work, int rows);
bool swrForgetFloweyArtRows(SWTexture* texture);
SwrAheadResult swrMakeHalfTexture(SWTexture* texture, SWHalfWork* work, int rows);
bool swrForgetHalfTexture(SWTexture* texture);
void swrAddFloweyEyePipes(SWTexture* art, SWTexture* pipe, int sx, int sy, int from, int to);
SWTexture* swrNewFloweyStalkEyePipes(const SWTexture* pipe, int sx, int sy);
void swrAddFloweyStalkEyePipes(SWTexture* art, SWTexture* pipe, int sx, int sy, int from, int to);
void swrAddFloweyStalkEyeBacking(SWTexture* art, const SWTexture* backing, const TexturePageItem* item, int from, int to);
void swrAddFloweyBackdropPipeSegments(SWTexture* art, SWTexture* pipe, int sx, int sy, int from, int to);
enum {
    SWR_FLOWEY_BACKDROP_WIDTH = 320,
    SWR_FLOWEY_BACKDROP_HEIGHT = 184,
    SWR_FLOWEY_BACKDROP_VINE_LAYERS = 3,
    SWR_FLOWEY_BACKDROP_SHADOW = SWR_FLOWEY_BACKDROP_VINE_LAYERS
};
void swrAddFloweyBackdropVines(SWTexture* art, const SWTexture* vine, int sx, int sy,
                               const TexturePageItem* item, unsigned layer);
// Some rows of one of its two sides (0 the left), the left first: swrAddFloweyBackdropVines in pieces.
void swrAddFloweyBackdropVineSide(SWTexture* art, const SWTexture* vine, int sx, int sy,
                                  const TexturePageItem* item, unsigned layer, int side, int from, int to);
// With `copy` set, the pose is drawn from a copy of its texels kept there,
// made on its first draw; NULL draws it straight from the half-size copy.
bool swrDrawFloweyStalkHalf(Renderer* renderer, SWTexture* texture, float dx, float dy,
                           int sx, int sy, int sw, int sh, bool mirrored, uint32_t color, unsigned pose,
                           SWTexture** copy);
SWTexture* swrMakeFloweyStalkCopy(SWTexture* texture, int sx, int sy, int sw, int sh);
bool swrDrawPackedFloweyStalk(Renderer* renderer, SWTexture* texture, float dx, float dy, bool mirrored, uint32_t color);
enum { SWR_FLOWEY_ART_NONE, SWR_FLOWEY_ART_ARM, SWR_FLOWEY_ART_CASE, SWR_FLOWEY_ART_SCREEN };
bool swrDrawFloweyTrim(Renderer* renderer, SWTexture* texture, float dx, float dy, float dw, float dh,
                       int sx, int sy, int sw, int sh, uint32_t color);
bool swrDrawFloweyArt(Renderer* renderer, SWTexture* texture, float dx, float dy, float dw, float dh,
                      int sx, int sy, int sw, int sh, int kind, uint32_t color);
void swrDrawRectangle(Renderer* renderer, float x1, float y1, float x2, float y2, uintpixel_t color, float alpha);
void swrDrawRectangleColor(Renderer* renderer, float x1, float y1, float x2, float y2, uintpixel_t color1, uintpixel_t color2, uintpixel_t color3, uintpixel_t color4, float alpha);
void swrFillRectangle(Renderer* renderer, float x1, float y1, float x2, float y2, uintpixel_t color, float alpha);
void swrFillRectangleColor(Renderer* renderer, float x1, float y1, float x2, float y2, uintpixel_t color1, uintpixel_t color2, uintpixel_t color3, uintpixel_t color4, float alpha);
// Draws whatever solid overlay swrDrawSprite is holding back. Anything else
// that reads or writes pixels, or changes where they go, must call this first.
void swrOverlayFlush(SWRenderer* swr);
// Layer batches (sw_drawing.c): swrDrawSprite's arguments; true if the draw was taken and will be put down later.
bool swrLayerBatchAdd(Renderer* renderer, float dx, float dy, float dw, float dh, SWTexture* texture, int sx, int sy, int sw, int sh, uint32_t tintColor, float alpha);
void swrLayerBatchFree(SWRenderer* swr);
// Puts down the draws gathered so far, which are older than whatever comes next. swrOverlayFlush does it for a
// draw that writes; a draw that may be held back instead of written (a plain sprite, a rectangle, tiles, a
// clear) has to do it first, or the gathered draws would later go down over it.
void swrLayerBatchSettle(SWRenderer* swr);
// What the kept tables take, in bytes (0 when none are kept), and how often they stood in for the draws.
size_t swrLayerBatchBytes(const SWRenderer* swr, uint32_t* used, uint32_t* drawn);
// Ends a sprite trail being thinned with speed favoured (see swrDrawSprite).
void swrTrailEnd(void);
// Draws the tile pictures being held (sw_renderer.c); NULL for whichever renderer holds them.
void swrTileRunsFlush(SWRenderer* swr);
void swrClearSettle(SWRenderer* swr);
bool swrDrawSpriteTiledRows(SWRenderer* swr, SWTexture* texture, int sx, int sy, int sw, int sh,
                            int firstX, int firstY, int tileW, int tileH, int countX, int countY,
                            uint32_t color, float alphaf);
bool swrTiledHold(SWRenderer* swr, SWTexture* texture, int sx, int sy, int sw, int sh,
                  int firstX, int firstY, int tileW, int tileH, int countX, int countY,
                  uint32_t color, float alphaf);
void swrTiledHeldWrite(SWRenderer* swr, uintpixel_t color);
// Rows of a held background left unwritten because a fill is expected to cover them: written now, or no longer
// needed. Anything that reads the main buffer, or writes it without marking it first, settles them.
void swrTiledOwedSettle(SWRenderer* swr);
void swrTiledOwedDrop(SWRenderer* swr);
bool swrFillHold(SWRenderer* swr, uintpixel_t pxcolor, int alphaInt);
void swrFillHeldDrop(void);
// Whether a held tiled pass reads from the texture itself (one too big to copy).
bool swrTiledHeldUses(const SWRenderer* swr, const SWTexture* texture);
// The held clear and tiled passes written a stretch at a time instead of whole (see swrRunsDrawOverHeld).
// Begin says whether they can be; End lets them go.
bool swrTiledHeldSpanBegin(SWRenderer* swr);
void swrTiledHeldSpan(SWRenderer* swr, int y, int x0, int x1);
void swrTiledHeldSpanEnd(SWRenderer* swr);
void swrGridFlush(SWRenderer* swr);
bool swrGridHeld(void);
bool swrTilePicturesHeld(void);
void swrHeldUnderDiscard(SWRenderer* swr);
bool swrFillCoversMain(SWRenderer* swr, float x1, float y1, float x2, float y2, float alpha);
bool swrFillCoversWhole(SWRenderer* swr, float x1, float y1, float x2, float y2);
// SWRenderer_drawWavedPicture's pixels: the picture is at (sx, sy) of the texture, and the fill reaches from fillY1 to fillY2.
bool swrDrawWavedPicture(SWRenderer* swr, const SWTexture* texture, int sx, int sy, int width, const SWWavedPicture* picture,
                         float fillY1, float fillY2);
void swrOverlayFlushForState(SWRenderer* swr);
// The longest side, in pixels, of what swrDrawSpeck draws
#define SWR_SPECK_MAX_SIDE 16
typedef struct {
    float x, y;        // where the picture goes, as SWRenderer_drawSprite works it out
    int16_t w, h;      // its size there
    uintpixel_t color; // of all of it, tinted
} SWSpeck;
// Draws specks of one opaque colour each, in order, and returns how many: the next one has to take the usual way.
int32_t swrDrawSpecks(SWRenderer* swr, const SWSpeck* specks, int32_t count);
bool swrDrawSpeck(SWRenderer* swr, const SWTexture* texture, float x, float y, int dw, int dh, int sx, int sy, int sw, int sh, uint32_t tintColor);
void swrDrawSprite(Renderer* renderer, float dx, float dy, float dw, float dh, SWTexture* texture, int sx, int sy, int sw, int sh, uint32_t tintColor, float alpha);
enum { SWR_CONTRAST_NONE, SWR_CONTRAST_GLYPH, SWR_CONTRAST_BUTTON, SWR_CONTRAST_UI_GLYPH, SWR_CONTRAST_BUBBLE_GLYPH };
void swrDrawContrastSprite(Renderer* renderer, float dx, float dy, float dw, float dh, SWTexture* texture,
                           int sx, int sy, int sw, int sh, uint32_t tintColor, float alpha, int contrast);
// Returns false without drawing if the selected source or transform is unsupported.
bool swrDrawHintedGlyph(Renderer* renderer, float dx, float dy, float dw, float dh, SWTexture* texture,
                        int sx, int sy, int sw, int sh, uint32_t tintColor, float alpha,
                        const SWHintedGlyphAsset* asset);
// Point-samples a verified doubled font at exact half size; otherwise draws normally.
void swrDrawDoubledGlyph(Renderer* renderer, float dx, float dy, float dw, float dh, SWTexture* texture, int sx, int sy, int sw, int sh, uint32_t tintColor, float alpha);
void swrDrawSpriteRotated(Renderer* renderer, float dx, float dy, float dw, float dh, SWTexture* texture, int sx, int sy, int sw, int sh, uint32_t tintColor, float alpha, float angleDeg, float pivotX, float pivotY, bool floweyVine);
void swrDrawTriangle(Renderer* renderer, float x1, float y1, float x2, float y2, float x3, float y3, uint32_t color1, uint32_t color2, uint32_t color3, float alpha);
/* A convex polygon in room coordinates, filled in one colour by pixel centres (top-left rule). */
void swrFillConvexPolygon(Renderer* renderer, const float* xs, const float* ys, int count, uint32_t color, float alpha);
/* The same, for corners already in buffer coordinates, none NaN, with the indices of the first topmost and the first
 * bottommost corner (what swrFillConvexPolygon finds). */
void swrFillTransformedConvex(Renderer* renderer, const float* px, const float* py, int count, int first, int last, uint32_t color, float alpha);
/* Speed only (swrFavorSpeed): a small filled circle in room coordinates stamped from a kept pattern instead of filled
 * as a polygon. False, having drawn nothing, when it does not apply. */
bool swrFillSmallDot(Renderer* renderer, float cx, float cy, float rx, float ry, int segments,
                     const float* unitCos, const float* unitSin, uint32_t color, float alpha);

#endif//_SW_DRAWING_H
