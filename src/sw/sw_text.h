#ifndef _SW_TEXT_H
#define _SW_TEXT_H

void swrDrawText(SWRenderer* swr, const char* text, float x, float y, float xscale, float yscale, float angleDeg, int32_t color, float alpha, float lineSeparation);
bool swrDrawGlowingText(SWRenderer* swr, const char* text, const SWGlowingText* glow); // see SWRenderer_drawGlowingText
void swrDrawDebugText(SWRenderer* swr, const char* text, int x, int y, uint32_t color, float alpha);

#endif