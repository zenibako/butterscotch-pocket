#ifndef OF_BENCH_H
#define OF_BENCH_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Built-in benchmark: a fixed, scripted run through a few scenes of the game
 * the core was built for, with a fixed seed and no frame pacing. Undertale's
 * plays the opening (intro skip, naming, the first room, Flowey's dialogue
 * and the first battle); Deltarune's plays its opening, then jumps to the
 * town, a Dark World field and a battle there. It reports the average time per
 * frame for each section, so two builds, OS versions or CPU variants can be
 * compared on the device. Started with "--bench" in the app arguments.
 */
void ofBenchStart(void);
/* "--bench-battles": the game's battle tour instead, if it has one (false if not). Each section is one battle.
 * With livePacing ("--bench-battles-live", Speed mode) the frame limiter and adaptive skipping stay on and the
 * report gives drawn and skipped frames and the rate actually reached, as the Flowey live tour does. */
bool ofBenchStartTour(bool livePacing);
/* "--bench-battles-list 4,81,101": the battle tour visits these battles instead of its own (before ofBenchStartTour). */
void ofBenchSetTourList(const char *list);
/* "--bench-bullet-hell": the game's bullet tour instead, if it has one (false if not); live pacing as for the battle tour. */
bool ofBenchStartBulletTour(bool livePacing);
/* "--bench-chaos-saber": the short Asriel encounter, if available. */
bool ofBenchStartChaosSaber(void);
/* The game's Flowey checkpoint tour, optionally with normal gameplay pacing. */
bool ofBenchStartFloweyTour(bool livePacing);
/* "--bench-room" (or "--bench-snow"): the game's single-room benchmark, if it has one: Undertale's
 * room 57 snow patch, Deltarune's room 85 dancers. */
bool ofBenchStartRoom(void);
/* "--bench-town": the game's town walk, if it has one: Undertale's room 68 Snowdin Town. */
bool ofBenchStartTown(void);
/* "--bench-bridge": the game's bridge walk, if it has one, with the frame limit on (see OfGame.bridgeScript).
 * Section times then include the limiter's waits; the slowest frames and the loads are the measure. */
bool ofBenchStartBridge(void);
bool ofBenchStartHotland(void);
/* Whether the run keeps the frame limit on (a live-paced tour or the bridge walk). */
bool ofBenchPaced(void);
bool ofBenchLivePacing(void);
/* Interactive sleep checkpoints, with ordinary progress kept in memory. */
void ofPlatformStartSleepTest(void);
/* The tour advances on each eligible swap, including adaptive skips. */
typedef struct Runner Runner;
void ofBenchFrame(Runner *runner, bool skipped);
/* Complete a live sample using the frame limiter's existing clock reads. */
void ofBenchPacedFrame(Runner *runner, int scriptUpdate, uint64_t waitStart, uint64_t waitEnd);

/* Time spent inside the display flip, reported separately from the rest. */
void ofBenchAddFlipTime(uint64_t nanos, bool submitted);

/* Platform hooks the benchmark drives. */
bool ofPlatformShowLogAndHalt(void);
void ofPlatformSetHiresAllowed(bool allowed);
void ofPlatformSetSmoothLowres(bool enabled);
/* Speed mode keeps battles at full size where the game allows it (speedFullResBattles); off by default. */
/* Speed mode's battle size: every battle at full size (true) or every one at half size (false), instead of
 * the game's own choice per battle (ofGame.speedHalfBattle). --speed-full-battles / --speed-half-battles. */
void ofPlatformSetSpeedFullBattles(bool full);
void ofPlatformSetPrefetch(bool on);
/* Undertale: Photoshop Flowey's opening textures read during the fake opening before his room (see
 * floweyOpeningPrefetch). On unless --no-flowey-preload, or BS_FLOWEY_PRELOAD=0 on desktop. */
void ofPlatformSetFloweyPreload(bool on);
bool ofPlatformFloweyPreload(void);
/* With the burst floweyOpeningPrefetch asks for: once its items are in, Flowey's first Speed
 * frames' kept art and half-size copies are made from them in spare time (SWRenderer_floweyAheadNext);
 * `halves` are the items drawn at half size. Asked for on each update the burst is asked for. */
void ofPlatformPrefetchFloweyAhead(const int32_t *halves, int count);
/* Full screen (prototype): 320-wide frames are drawn at 320x288, the Pocket's 10:9 screen shape, with the
 * room view grown 24 px up and 24 px down, evenly about its centre, to fill it (the runner's widescreen hack).
 * Rooms too short for the grown view are drawn at 320x240, as at 4:3; in the others a fade or flash over the 4:3
 * view is drawn over the whole frame (swrFillExtendRows). 640x480 frames stay 4:3:
 * the core has no 640x576 mode. On by default on the Pocket, off on desktop and in benchmarks; --full-screen
 * and --no-full-screen choose, as does BS_FULL_SCREEN=1/0 on desktop. */
void ofPlatformSetFullScreen(bool on);
bool ofPlatformFullScreen(void);
/* For a report's title: which of those Speed is using, once a frame has been drawn ("" in Accuracy). */
const char *ofPlatformSpeedBattlesNote(void);
/* The selected Performance Mode. */
bool ofPlatformSpeedMode(void);
void ofSaveFsSetVolatile(bool enabled);
void ofPlatformSetInputScript(const char *script);
/* On `frame` of a scripted run: set the globals in `set` ("name=1,other[2]=3", or NULL), create an
 * instance of the object named `create` at (0, 0) (or NULL), and go to `room` (an index, or -1 to stay).
 * The table must outlive the run. */
typedef struct {
    int frame;
    int room;
    const char *set;
    const char *create;
} OfJump;
void ofPlatformSetJumps(const OfJump *jumps, int count);
/* Turns debug mode (overlays and Select-chord hotkeys) on from start-up; see of_platform.c. */
void ofPlatformSetDebugMode(bool enabled);
/* Turns the script profiler on from the start, reporting every `frames` frames (0: the default). */
void ofPlatformSetScriptProfile(int frames);
void ofPlatformSetUncapped(bool uncapped);
void ofPlatformSetForcedSkip(int every);
int ofPlatformForcedSkip(void);
/* What a 4 KB direct read costs, in tenths of a millisecond, by what came
 * just before it: a texture read after a texture read, a texture read after a
 * music read, a music read after a texture read, a music read after a music
 * read, a texture read after 100 ms without reads, and a texture read after a
 * read of data.win. Where the textures ride in the music file, the second and
 * third are far jumps within one file and the last is a change of file. All
 * zero where reads are not direct. */
enum { OF_READ_TEX_TEX, OF_READ_MUSIC_TEX, OF_READ_TEX_MUSIC, OF_READ_MUSIC_MUSIC, OF_READ_IDLE_TEX, OF_READ_FILE_TEX, OF_READ_COSTS };
void ofPlatformReadCosts(unsigned tenths[OF_READ_COSTS]);
/* A direct read, for the live report's read table: kind as in OF_READLOG_*, and what came
 * before it: OF_READ_AFTER_TEX or _MUSIC within 50 ms, otherwise _IDLE. */
enum { OF_READ_AFTER_TEX, OF_READ_AFTER_MUSIC, OF_READ_AFTER_IDLE, OF_READ_AFTERS };
void ofBenchNoteRead(int kind, int after, uint64_t nanos);
/* A prefetch burst as its battle starts (items loaded ahead, their reads and
 * time), and items a battle loaded at a draw instead; see prefetchCheck. */
void ofBenchNotePrefetch(unsigned items, unsigned noRoom, unsigned left, unsigned updates, unsigned reads,
                         uint64_t readNanos, uint64_t nanos);
void ofBenchNoteBattleLoads(unsigned items, uint64_t nanos);
/* A frame that changed the screen's size: blacking out what could show
 * meanwhile, the OS's change, drawing the frame and flipping it. */
void ofBenchNoteModeChange(uint64_t blankNanos, uint64_t setNanos, uint64_t drawNanos, uint64_t flipNanos);
/* Texture items loaded at a draw, anywhere (the town walk's frame table). */
void ofBenchNoteItemLoads(unsigned items, uint64_t nanos);
/* What a call costs on this machine, in nanoseconds, each averaged over a few
 * thousand: reading the clock; a sprite draw on a skipped frame, which goes
 * through everything a draw does up to the first pixel and stops there; the
 * same draw without the renderer's own timing around it; asking how full the
 * audio queue is. */
/* The renderer's sprite cost probe (swrSpriteCostProbe) on the game's renderer. */
void ofPlatformSpriteCosts(int *width, int *height, unsigned nanos[7], unsigned *outside, int *path);
void ofPlatformCallCosts(unsigned *clock, unsigned *skippedDraw, unsigned *skippedDrawUntimed, unsigned *audioFree);

#endif /* OF_BENCH_H */
