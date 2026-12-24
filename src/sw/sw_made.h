#ifndef _SW_MADE_H
#define _SW_MADE_H

#include <stdint.h>

// What draws make at its first use and keep, by sort, with the time each took (less that of what it made of another
// sort): counted while swrMadeClock is set (the live Flowey benchmark), and cleared by whoever reads it. It names what
// a frame slow for its first uses was slow for.
typedef enum {
    SWR_MADE_HALF, SWR_MADE_ART, SWR_MADE_BACKDROP, SWR_MADE_EYES, SWR_MADE_STALK, SWR_MADE_SPANS, SWR_MADE_ROWS,
    SWR_MADE_BOX, SWR_MADE_TINT, SWR_MADE_RASTER, SWR_MADE_SORTS
} SwrMadeSort;
typedef struct { uint16_t count[SWR_MADE_SORTS]; uint64_t nanos[SWR_MADE_SORTS]; } SwrMade;
typedef struct { uint64_t start, inner; } SwrMadeMark;
extern uint64_t (*swrMadeClock)(void);
extern SwrMade swrMade;
SwrMadeMark swrMadeBegin(void);
void swrMadeEnd(SwrMadeMark mark, SwrMadeSort sort);

#endif
