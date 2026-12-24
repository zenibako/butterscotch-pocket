#ifndef _SW_RENDERER_H
#define _SW_RENDERER_H

#include "renderer.h"

Renderer* SWRenderer_create(void);

typedef struct {
    int blendMode;
    int writeMask;
    bool usingAlphaBlendState;
} SWRendererSnapshotState;

/* Returns false only when an SW renderer still has in-flight draw work. */
bool SWRenderer_snapshotGetState(Renderer* renderer, SWRendererSnapshotState* state);
void SWRenderer_snapshotApplyState(Renderer* renderer, const SWRendererSnapshotState* state);

void SWRenderer_clearFrameBuffer(Renderer* renderer, uint32_t color);
/* Screen draws can be omitted on a skip. User surfaces still receive draws. */
bool SWRenderer_isSkippingScreen(const Renderer* renderer);

// Platform opt-in for selected UI assets; only exact half-size Speed draws are adjusted.
void SWRenderer_setContrastAssets(Renderer* renderer, const char* const* sprites, size_t spriteCount,
                                 const char* const* fonts, size_t fontCount);
// Add transparent-ink sprites and white HUD fonts to the configured asset set.
void SWRenderer_setContrastGlyphAssets(Renderer* renderer, const char* const* sprites, size_t spriteCount,
                                      const char* const* fonts, size_t fontCount);
// Exact, immutable white labels only: source <=64x16, sampled at 2:1.
// The fingerprint is FNV-1a over little-endian RGB555 texels. Definitions must
// outlive the renderer; mismatches keep the ordinary selected-UI sampler.
typedef struct {
    const char* spriteName;
    uint16_t width, height;
    uint32_t sourceHash;
    uint8_t patchX, patchWidth;
    uint8_t patchRows[8]; // optional <=8-pixel-wide replacement, MSB at patchWidth-1
} SWHintedGlyphAsset;
void SWRenderer_setHintedGlyphAssets(Renderer* renderer, const SWHintedGlyphAsset* assets, size_t count);
void SWRenderer_setContrastEnabled(Renderer* renderer, bool enabled);
// Sprites whose translucent part draws are gathered and put down from a table (layer batches, sw_drawing.c).
void SWRenderer_setLayerBatchSprites(Renderer* renderer, const char* const* sprites, size_t spriteCount);
// Bytes the layer batch keeps now; optionally the frames drawn from it, and those drawn the ordinary way.
size_t SWRenderer_layerBatchBytes(Renderer* renderer, uint32_t* used, uint32_t* drawn);
void SWRenderer_setFloweySpeedAssets(Renderer* renderer);
void SWRenderer_setFloweySpeedRoom(Renderer* renderer, bool active);
void SWRenderer_drawFloweyStalkEyePipes(Renderer* renderer);
// Flowey's first Speed frames' kept art and half-size copies, made ahead in pieces from items
// already in (`halves`: the items drawn at half size; at most 61). Next picks a piece and gives
// its size in texels and its sort of work (0 when none can be made now), Run makes it, Left names
// what is not made, and End drops what is half made, and with `keep` false what was made ahead
// and never drawn by.
enum { SWR_FLOWEY_AHEAD_SORTS = 5 };
unsigned SWRenderer_floweyAheadNext(Renderer* renderer, const int32_t* halves, int count, unsigned* sort);
void SWRenderer_floweyAheadLeft(Renderer* renderer, const int32_t* halves, int count, char* out, size_t size);
void SWRenderer_floweyAheadRun(Renderer* renderer, const int32_t* halves, int count);
void SWRenderer_floweyAheadEnd(Renderer* renderer, const int32_t* halves, int count, bool keep);
/* Loads a TPAG item ahead of its first draw, into free cache room only; see
 * swrPrefetchItem. Returns its SwrPrefetch result: 0 loaded, 1 already there,
 * 2 not one loaded on its own (or it failed), 3 no free room. */
int SWRenderer_prefetchItem(Renderer* renderer, int32_t tpagIndex);
/* One staged tile at a time; 4 means pending. Cancel before destroying the renderer. */
int SWRenderer_prefetchItemStep(Renderer* renderer, int32_t tpagIndex, void** state);
void SWRenderer_prefetchCancel(void** state);
/* The texture-pack reads SWRenderer_prefetchItem would make for the item (see swrPlanItem), as
 * { start, size } pairs in pack offsets: how many, -1 when it would not load it now, -2 when they cannot be
 * planned (more than `max`, at most 16). */
int SWRenderer_planItem(Renderer* renderer, int32_t tpagIndex, uint32_t (*spans)[2], int max);
/* Items loaded for a draw since the last call (not prefetched), and their time. */
void SWRenderer_takeItemLoads(unsigned* count, uint64_t* nanos);
// Texture pages and items given up so far (evicted or unloaded).
unsigned SWRenderer_textureEvictions(void);
/* Whether a filled draw_circle/draw_ellipse with this centre and these radii would put nothing on the target: it
 * lies wholly outside, beyond a pixel's margin. False for any renderer but this one. Such a call still settles held
 * layers, so a caller may leave one out only when a draw since the last thing held has done that already. */
bool SWRenderer_filledEllipseOutside(Renderer* renderer, float cx, float cy, float rx, float ry);
/* Renderer_drawCircle(renderer, cx, cy, radius, false) less the settling of held layers, for a caller that knows a
 * draw since the last thing held has settled them already. False, having drawn nothing, for any renderer but this. */
bool SWRenderer_drawFilledCircleSettled(Renderer* renderer, float cx, float cy, float radius);
/* Hotland's lava (obj_true_lavawaver): a picture cut into bands of rows, each shifted sideways by itself, copied
 * across and down, and one translucent fill of the whole view over all of it. The game makes 640 draw_sprite_part
 * calls and a rectangle of that. Here the picture is darkened first and each pixel is written once. */
typedef struct {
    int32_t tpagIndex;
    int bands, bandRows;                    // the picture's rows, all of them, from the top
    const float* x;                         // where each band's first copy goes, as the game gives it to draw_sprite_part
    float y;                                // the same for the first band; each next one is bandRows further down
    int across, down;                       // copies, a picture's width and height apart
    float alpha;                            // the parts'
    float fillX1, fillY1, fillX2, fillY2;   // the rectangle, as given to drawRectangle
    uint32_t fillColor;
    float fillAlpha;
} SWWavedPicture;
/* Returns false, having drawn nothing, when those draws might come out differently: the caller then makes them. */
bool SWRenderer_drawWavedPicture(Renderer* renderer, const SWWavedPicture* picture);
/* Deltarune's glowing writer (special 2): a character nine times over itself, in the middle, then a pixel to each side,
 * then a pixel off both ways, each lot with an alpha of its own. Here every pixel is read and written once. */
typedef struct {
    float x[3], y[3]; // the middle copy's place, then a pixel further and a pixel back, as the game gives them to draw_text
    float alpha[3];   // that of the middle copy, of the four at its sides and of the four at its corners
} SWGlowingText;
/* Takes the text as drawText does. Returns false, having drawn nothing, when those draws might come out differently: the
 * caller then makes them. */
bool SWRenderer_drawGlowingText(Renderer* renderer, const char* text, const SWGlowingText* glow);
/* Whether that ever draws with this renderer, for a caller to ask before it works the alphas out. */
bool SWRenderer_drawsGlowingText(const Renderer* renderer);
// The renderer clears a platform display buffer only where it drew since that
// buffer's last clear. A platform that writes into one of those buffers itself
// (an overlay, a menu, a copy) calls this, so the next clear is a whole one.
void swrFramebufferTouched(void);
// Bumped by each swrFramebufferTouched call: a platform that keeps its own note of what a display buffer holds checks
// it against this.
uint32_t swrFramebufferGeneration(void);
/* Main framebuffer for the draw in progress, not the last presented frame. */
bool SWRenderer_mainFramebufferIsSize(Renderer* renderer, int width, int height);
// Full screen (the Pocket port's 320x288): a game draws its fades and flashes over its own 4:3 view, which is this
// many rows short of the frame at the top and at the bottom. A solid fill or solid sprite that covers the whole width
// and reaches both of those edges is drawn over the whole height instead. 0 (the default) leaves draws as they are.
extern int swrFillExtendRows;
// Tiles (32x16) marked as drawn in the buffer the renderer cleared last, before that clear: a measure of how much of
// the screen the frame drawn in it touched. 0 when the buffer was not tracked.
extern uint32_t swrDirtyLastTiles;

#endif//_SW_RENDERER_H
