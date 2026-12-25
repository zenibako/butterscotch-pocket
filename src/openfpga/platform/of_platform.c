/*
 * openfpgaOS platform backend for Butterscotch.
 *
 * Implements the platform* hooks declared in butterscotch/src/platformdefs.h
 * on top of the of_* API. The software renderer draws X1R5G5B5 pixels, which
 * is exactly OF_VIDEO_MODE_RGB555, at 320x240 or 640x480 depending on the
 * room, so presenting a frame is a mode check, one copy and a flip.
 */

#include "of.h"

#include "common.h"
#include "platformdefs.h"
#include "gettime.h"
#include "runner_keyboard.h"
#include "of_buttons.h"
#include "of_gamepad.h"

#include "of_hooks.h"
#include "of_perf.h"
#include "profiler.h"
#include "runner.h"
#include "of_bench.h"
#include "of_focus.h"
#include "of_font.h"
#include "of_loading.h"
#include "of_menu.h"
#define OF_QR_IMPLEMENTATION /* the SDK's QR module, qrcodegen and zlib writer, compiled here */
#include "of_qr.h"
#include "of_strings.h"
#include "of_native.h"
#include "of_state_requests.h"
#include "of_game.h"
#include "sw_renderer.h"
#include "sw_call_notes.h"
#include "sw_texture_pack.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if (defined(OF_NATIVE_SAVESTATES) || defined(PLATFORM_HEAP_QUERY)) && !defined(OF_PC)
#include "of_heap.h"

int platformHeapCanReserve(size_t bytes)
{
    /* Large musl mallocs need metadata/alignment in addition to the payload.
     * Refuse overflow rather than querying a smaller reserve. */
    if (!bytes || bytes > UINT32_MAX - 65536u) return 0;
    uint32_t request = (uint32_t)bytes + 65536u;
    static bool measured;
    if (!measured) {
        measured = true;
        uint64_t start = nowNanos();
        void *probe = malloc(bytes);
        int allocated = probe != NULL;
        if (probe) free(probe);
        uint64_t probeUs = (nowNanos() - start) / 1000u;
        start = nowNanos();
        int confirmed = of_heap_can_reserve(request) > 0;
        uint64_t queryUs = (nowNanos() - start) / 1000u;
        /* Separate short lines fit the on-device log. No ongoing timing. */
        logInfo("heap %uK malloc/free %uus ok=%d\n",
                (unsigned)(bytes / 1024u), (unsigned)probeUs, allocated);
        logInfo("heap query +64K %uus ok=%d\n", (unsigned)queryUs, confirmed);
        /* This first check retains the original allocation policy even if
         * the query disagrees. A failed probe still reaches the fallback. */
        return allocated;
    }
    return of_heap_can_reserve(request) > 0;
}
#endif

#define OF_HIRES_W 640
#define OF_HIRES_H 480
/* Full screen's frame: the Pocket's screen is 10:9, and the core's video.json
 * has a 320x288 10:9 scaler slot for it. */
#define OF_TALL_H 288
/* The full-size 10:9 frame some battles use (ofGame.tallBattle), on a core
 * with the 640x576 slot. The Pocket's raster runs at about 53 Hz while it is
 * shown: 576 lines do not fit the 60 Hz frame. */
#define OF_HIRES_TALL_H 576
/* Aspect Ratio: 10:9 full screen is what the player starts in. The desktop
 * build starts at 4:3 instead, as it starts in Accuracy, so frame comparisons
 * keep their reference size; BS_FULL_SCREEN=1 gives it 10:9. Benchmarks also
 * run at 4:3 unless an entry asks for --full-screen (see main.c). */
#ifdef OF_PC
static bool g_fullScreen = false;
#else
static bool g_fullScreen = true;
#endif
static bool fullScreenRoomIsShort(void);
void ofPlatformSetFullScreen(bool on) { g_fullScreen = on; }
bool ofPlatformFullScreen(void) { return g_fullScreen; }

static Runner *g_runner = NULL;
static uint16_t *g_nextFb = NULL;
static int g_nextW = 0;
static int g_nextH = 0;
/* Whether the frame being drawn is the tall 640x576 one (ofGame.tallBattle). */
bool ofPlatformTallFrame(void) {
    return g_runner != NULL && SWRenderer_mainFramebufferIsSize(g_runner->renderer, OF_HIRES_W, OF_HIRES_TALL_H);
}
static bool g_showingFramebuffer = false;
static bool g_loadingVideo = false; /* the loading screen set the video mode up */
static bool g_loadingShown = false; /* and has put a frame on screen */
static void blankDisplayBuffers(void);
static void declareScalerSlots(void);
static const char *g_inputScript = NULL;
static bool g_uncapped = false;
static bool g_hiresAvailable = true;
static bool g_hiresTallAvailable = true; /* cleared when the OS refuses 640x576 */
#ifndef OF_PC
static bool g_tallSlotDeclared = false;
#endif
/* Performance Mode: true is speed, false accuracy (see the list of what speed
 * gives up further down). Speed is what the player starts in. Accuracy is the
 * target: wherever an optimisation brings accuracy up to speed's frame rate,
 * the shortcut speed takes there should go, so that the two differ only
 * where they still have to. The desktop build starts in accuracy instead,
 * because frame comparisons are made against what the game asks for;
 * BS_SMOOTH=1 gives it speed. */
#ifdef OF_PC
static bool g_smoothLowres = false;
#else
static bool g_smoothLowres = true;
#endif
static bool inFloweyRoom(void) {
#ifdef GAME_UNDERTALE
    const Room *room = g_runner != NULL ? g_runner->currentRoom : NULL;
    return room != NULL && room->name != NULL && strcmp(room->name, "room_floweyx") == 0;
#else
    return false;
#endif
}

/* GML's sin and cos follow the choice (real_type.h): set with it and before each update, which may be a room's first.
 * Flowey's fight keeps the exact ones in Speed: on rt-os20 they cost it 0.2 ms a frame and the fast ones change no
 * pixel there, so the two settings need not differ. Elsewhere fast trig saves ~0.5 ms (Hotland). */
static void chooseTrig(void) {
#ifdef USE_FLOAT_REALS
    gmlFastTrig = g_smoothLowres && !inFloweyRoom();
#endif
}

static void setSmoothLowres(bool on) {
    g_smoothLowres = on;
    chooseTrig();
}
#define OF_MODE_SHOWN_NANOS 2000000000ull
static uint64_t g_modeShownUntil = 0;
extern bool swrSmoothMinify; /* butterscotch/src/sw/sw_drawing.c */
extern bool swrSkipFrame;
extern bool swrFavorSpeed;
static int g_modeW = 0; /* 0 until the first frame sets a mode */
static int g_modeH = 0;
static int g_modeStride = 0; /* bytes per row of the display surface */

/* Gameplay buttons also dismiss snapshot notices. */
static const uint32_t g_gameButtons[] = {
    OF_BTN_UP, OF_BTN_DOWN, OF_BTN_LEFT, OF_BTN_RIGHT,
    OF_BTN_A, OF_BTN_B, OF_BTN_X, OF_BTN_Y, OF_BTN_START,
};
static uint32_t g_blockedGameButtons = 0;
#define OF_GAME_BUTTON_COUNT (sizeof(g_gameButtons) / sizeof(g_gameButtons[0]))

/* Debug buttons ("debug mode"): the buttons that are for looking into the
 * port and not for playing. Off at start-up unless the game was started with
 * --debug; the menu switches them on or off. With them on:
 *   - R toggles the log overlay;
 *   - 640x480 rooms keep showing the selected Performance Mode;
 *   - Butterscotch's own debug hotkeys (see "Debug Features" in its README)
 *     are reached by holding Select and pressing another button, since a
 *     Pocket has no keyboard. A button pressed with Select held does not
 *     also reach the game, and that Select does not open the menu.
 * Each action that would otherwise leave the screen as it was says so in
 * the top right corner: changing room, clearing global.interact, pausing
 * ("Paused, frame N", which a step advances) and resuming. */
/* `notice` is what the top right corner says for two seconds when the hotkey
 * is used. Pause and step have none: a paused game says "Paused, frame N"
 * there for as long as it is paused, and a step changes N. */
static const struct {
    uint32_t button;
    int32_t key;
    const char *what;
    const char *notice;
} g_debugChords[] = {
    { OF_BTN_RIGHT, VK_PAGEUP,   "next room",                     "Next room" },
    { OF_BTN_LEFT,  VK_PAGEDOWN, "previous room",                 "Previous room" },
    { OF_BTN_START, VK_F8,       "pause on/off",                  NULL },
    { OF_BTN_A,     'O',         "step one frame (while paused)", NULL },
    { OF_BTN_B,     VK_F10,      "clear global.interact",         "interact = 0" },
};
#define OF_DEBUG_CHORD_COUNT (sizeof(g_debugChords) / sizeof(g_debugChords[0]))
static bool g_debugRequested = false;
static bool g_debugMode = false;
/* A key a menu row asked for, pressed on the frame the menu closes. */
static int32_t g_menuKey = 0;
/* The menu was up: the frame that follows it is not late. */
static bool g_menuClosed = false;

/* A few words in the top right corner for two seconds: what a button that
 * changes nothing else on screen just did. */
#define OF_NOTICE_NANOS 2000000000ull
static char g_notice[128];
static uint64_t g_noticeUntil = 0;
static bool g_snapshotNotice;
static bool g_sleepTest;
static const char *g_sleepTestLabel;

void ofPlatformStartSleepTest(void) {
    g_sleepTest = ofGame.sleepTest != NULL;
    if (g_sleepTest) ofSaveFsSetVolatile(true);
}

static void showNotice(const char *text) {
    g_snapshotNotice = false;
    snprintf(g_notice, sizeof(g_notice), "%s", text);
    g_noticeUntil = nowNanos() + OF_NOTICE_NANOS;
}

static void drawSnapshotNotice(uint16_t *fb, int width, int height) {
    int scale = ofFontScale(width), pad = 2 * scale;
    int lineHeight = ofFontLineHeight(scale), available = width - 2 * pad;
    if (available <= 0 || lineHeight <= 0) return;
    const char *text = g_notice;
    char line[128];
    for (int y = pad; *text && y + lineHeight + pad <= height; y += lineHeight + 2 * pad) {
        size_t count = 0, space = 0;
        while (text[count] && count < sizeof(line) - 1) {
            line[count] = text[count]; line[count + 1] = 0;
            if (ofFontWidth(line, scale) > available) break;
            if (text[count] == ' ') space = count;
            count++;
        }
        if (!count) return;
        /* Prefer whole words, but split an overlong word to keep progressing. */
        if (text[count] && space) count = space;
        memcpy(line, text, count); line[count] = 0;
        for (int row = y - pad; row < y + lineHeight + pad; row++)
            memset(fb + (size_t)row * (size_t)width, 0, (size_t)width * sizeof(*fb));
        ofFontDraw(fb, width, height, pad, y, line, 0x7FFF, scale);
        text += count;
        while (*text == ' ') text++;
    }
}

void ofPlatformSetDebugMode(bool enabled) {
    g_debugRequested = enabled;
}

static void setDebugMode(bool enabled) {
    g_debugMode = enabled;
    logInfo("Debug buttons %s\n", enabled ? "on: R log; Select + Right/Left room, Start pause, A step, B unstick, X script times, Y save log" : "off");
}

/* Script times (the menu, or Select + X with the debug buttons on; BS_PROFILE on desktop): Butterscotch's
 * GML profiler, reported to the log every so many frames. Timing every script
 * call costs time itself, so it is off until asked for. */
#define OF_PROFILE_FRAMES 60
static int g_profileFrames = 0;
static bool g_profileRequested = false;

void ofPlatformSetScriptProfile(int frames) {
    g_profileFrames = frames > 0 ? frames : OF_PROFILE_FRAMES;
    g_profileRequested = true;
}

static bool scriptProfileOn(void) {
    return g_runner != NULL && g_runner->vmContext->profiler != NULL;
}

static void setScriptProfile(bool enabled) {
    if (g_runner == NULL) return;
    if (g_profileFrames <= 0) g_profileFrames = OF_PROFILE_FRAMES;
    Profiler_setEnabled(&g_runner->vmContext->profiler, enabled);
}

/* Once per presented frame. */
static void scriptProfileFrame(void) {
    static int frames = 0;
    if (!scriptProfileOn()) {
        frames = 0;
        return;
    }
    if (++frames < g_profileFrames) return;
    ofPerfScriptReport(g_runner->vmContext->profiler, frames);
    Profiler_reset(g_runner->vmContext->profiler);
    frames = 0;
}

void ofPlatformSetInputScript(const char *script) {
    g_inputScript = script;
}

bool ofPlatformSpeedMode(void) {
    return g_smoothLowres;
}

void ofPlatformSetSmoothLowres(bool enabled) {
    setSmoothLowres(enabled);
}

void ofPlatformSetHiresAllowed(bool allowed) {
    g_hiresAvailable = allowed;
}

static int32_t visibleWidth(Runner *runner);

/* The two performance settings. Accuracy draws everything as the game asks.
 * Speed gives up four things for time:
 *   - 640x480 rooms are drawn at 320x240 with 2x2 averaging, but for the
 *     battles a game keeps at full size (speedHalfBattle);
 *   - sprite draws at 8/256 opacity or less are left out (swrFavorSpeed);
 *   - small filled circles (4 pixels across or less) are stamped from kept
 *     patterns, which can move an edge pixel (swrFillSmallDot, swrFavorSpeed);
 *   - frames are skipped when the game is running behind (below).
 *
 * Frame skipping. Without it a scene that cannot be drawn in a frame's time
 * runs the whole game slow. With it, time lost to slow frames is kept as a
 * debt; once that reaches half a frame, one frame is run without drawing to
 * the screen (swrSkipFrame) and the time it saves pays the debt, by shortening
 * the wait at the end of the frame. The game keeps its pace and loses
 * smoothness instead. Time lost oversleeping in the limiter is debt too. The
 * debt is capped, at one frame (a battle: a frame and a half), so a long stall
 * (a room load) is not chased with a burst of fast frames. No two frames in a
 * row are skipped. */
#define OF_SKIP_DEBT_NANOS 16000000ull
#define OF_SKIP_DEBT_CAP_NANOS 33000000ull
#define OF_SKIP_DEBT_CAP_BATTLE_NANOS 50000000ull
/* The limiter sleeps to this far short of its deadline and spins the rest:
 * a sleep on the Pocket comes back late by a few milliseconds. */
#define OF_SLEEP_MARGIN_NANOS 5000000
static uint64_t g_debtNanos = 0;
static uint64_t g_debtCap = OF_SKIP_DEBT_CAP_NANOS;
static bool g_skipThisFrame = false;
static int g_forceSkip = 0;
#ifdef OF_PC
static int g_dumpFrame = 0;
static int g_dumpTarget = -2;
#endif

/* A desktop test aid: skipping all but every nth frame whatever the clock
 * says. */
void ofPlatformSetForcedSkip(int every) {
    g_forceSkip = every;
}

int ofPlatformForcedSkip(void) {
    return g_forceSkip;
}

void ofPlatformCallCosts(unsigned *clock, unsigned *skippedDraw, unsigned *skippedDrawUntimed, unsigned *audioFree) {
    enum { CALLS = 4000 };
    uint64_t start = nowNanos();
    for (int i = 0; i < CALLS; i++) (void) nowNanos();
    uint64_t afterClock = nowNanos();
    *clock = (unsigned) ((afterClock - start) / CALLS);

    *skippedDraw = *skippedDrawUntimed = 0;
    Renderer *renderer = g_runner != NULL ? g_runner->renderer : NULL;
    if (renderer != NULL && renderer->dataWin->sprt.count > 0) {
        bool skipped = swrSkipFrame;
        bool timed = swrDrawTimed; /* as the last frame left it; the renderer reads the clock only when set */
        swrSkipFrame = true;
        start = nowNanos();
        for (int i = 0; i < CALLS; i++) Renderer_drawSprite(renderer, 0, i, 0.0f, 0.0f);
        uint64_t afterDraw = nowNanos();
        *skippedDraw = (unsigned) ((afterDraw - start) / CALLS);
        /* Two clock reads are the renderer's timing of the call; what is left is the call itself. */
        *skippedDrawUntimed = !timed ? *skippedDraw : *skippedDraw > 2 * *clock ? *skippedDraw - 2 * *clock : 0;
        swrSkipFrame = skipped;
    }

    start = nowNanos();
    volatile int sink = 0;
    for (int i = 0; i < CALLS; i++) sink += of_audio_free();
    *audioFree = (unsigned) ((nowNanos() - start) / CALLS);
}

void ofPlatformSpriteCosts(int *width, int *height, unsigned nanos[7], unsigned *outside, int *path) {
    int32_t w = 0, h = 0;
    uint32_t stages[SWR_PROBE_STAGES] = { 0 }, out = 0;
    *path = 0;
    if (g_runner != NULL && g_runner->renderer != NULL) swrSpriteCostProbe(g_runner->renderer, 2000, &w, &h, stages, &out, path);
    *width = (int) w; *height = (int) h; *outside = (unsigned) out;
    for (int s = 0; s < SWR_PROBE_STAGES; s++) nanos[s] = (unsigned) stages[s];
}

static void decideFrameSkip(void) {
    static int skippedInRow = 0;
    static int32_t lastShown = 0;
    static int frame = 0;
    frame++;
    int32_t shown = visibleWidth(g_runner);
    bool battle = g_smoothLowres && g_runner != NULL && ofGame.battleUiActive != NULL && ofGame.battleUiActive(g_runner);
    g_debtCap = battle ? OF_SKIP_DEBT_CAP_BATTLE_NANOS : OF_SKIP_DEBT_CAP_NANOS;
    if (g_debtNanos > g_debtCap) g_debtNanos = g_debtCap;
    bool skip = g_smoothLowres && !g_uncapped && skippedInRow == 0 && g_debtNanos >= OF_SKIP_DEBT_NANOS;
    if (g_forceSkip > 0) skip = frame % g_forceSkip != 0;
    /* Not across a change of picture size (the display mode follows the frame
     * that is drawn), not while paused or about to be (that frame is the one
     * left on screen), and not before anything has been shown. */
    if (shown != lastShown || g_nextFb == NULL || g_runner == NULL || g_runner->paused || of_btn(OF_BTN_SELECT)) skip = false;
#ifdef OF_PC
    if (g_dumpFrame == g_dumpTarget) skip = false;
#endif
    lastShown = shown;
    skippedInRow = skip ? skippedInRow + 1 : 0;
    g_skipThisFrame = skip;
    swrSkipFrame = skip;
}

void ofPlatformSetUncapped(bool uncapped) {
    g_uncapped = uncapped;
}

bool platformInit(int32_t reqW, int32_t reqH, const char *title, bool headless, bool fullscreen) {
    (void) reqW;
    (void) reqH;
    (void) title;
    (void) headless;
    (void) fullscreen;

    /* The loading screen already has the display (of_loading.c). */
    if (g_loadingVideo) return true;
    /* Stay on the text terminal until the first frame is ready, so load-time
     * log lines (and any early failure) are visible on the device. */
    blankDisplayBuffers();
    of_video_init();
    declareScalerSlots();
    of_video_set_color_mode(OF_VIDEO_MODE_RGB555);
    of_video_set_display_mode(OF_DISPLAY_TERMINAL);
    return true;
}

void platformExit(void) {
}

void platformInitFunctions(Runner *runner) {
    g_runner = runner;
    setSmoothLowres(g_smoothLowres); /* the starting choice, before the first update */
    ofButtonsInstallFonts(runner->dataWin);
    ofFontSetRunner(runner);
    ofPatchStrings(runner->dataWin);
    ofNativeInstall(runner);
    if (ofGame.installPrompts != NULL) ofGame.installPrompts(runner);
    if (ofGame.battleUiInstall != NULL) ofGame.battleUiInstall(runner);
    ofSavestateInit(runner);
    runner->setCursor = NULL;
    runner->currentCursor = GML_CR_DEFAULT;
}

/* Width of what the current room shows, in game pixels: the view if the room
 * uses one, the whole room otherwise. */
static int32_t visibleWidth(Runner *runner) {
    if (runner == NULL || runner->currentRoom == NULL) return OF_SCREEN_W;

    if (runner->viewsEnabled) {
        for (int i = 0; i < MAX_VIEWS; i++) {
            if (!runner->views[i].enabled) continue;
            GMLCamera *camera = Runner_getCameraForView(runner, i);
            return camera != NULL ? camera->viewWidth : OF_HIRES_W;
        }
    }
    return (int32_t) runner->currentRoom->width;
}

/* The renderer sizes its framebuffer from this. Undertale's window is always
 * 640x480, but overworld rooms show a 320x240 view scaled up 2x, so drawing
 * them at 320x240 loses nothing. Battles and menus use all 640x480 with small
 * fonts, and need the full resolution to stay legible. */
static int g_speedFullBattles = -1; /* 1 all battles full size, 0 all half, -2 the game's choice; -1 not decided yet */
/* The size Speed chose as the current battle started (see platformGetWindowSize).
 * A restored Memory forgets it, so a battle restored into is sized afresh. */
static bool g_wasBattle, g_battleHalf, g_battleTall;
const char *ofPlatformSpeedBattlesNote(void) {
    if (!g_smoothLowres) return "";
    if (g_speedFullBattles == 1) return ", battles at 640x480";
    if (g_speedFullBattles == 0 || ofGame.speedHalfBattle == NULL) return ", battles at 320x240";
    return g_speedFullBattles == -2 ? ", battles by list" : "";
}
void ofPlatformSetSpeedFullBattles(bool full) {
    g_speedFullBattles = full ? 1 : 0;
}

bool platformGetWindowSize(int32_t *outW, int32_t *outH) {
    if (!outW || !outH) return false;
    int32_t shown = visibleWidth(g_runner);
    static int32_t lastShown = 0;
    if (shown != lastShown) {
        logInfo("Video: room shows %d px across\n", (int) shown);
        lastShown = shown;
    }
    bool battle = g_runner != NULL && ofGame.battleUiActive != NULL && ofGame.battleUiActive(g_runner);
    /* Speed mode can keep a battle at full size where the game allows it
     * (speedFullResBattles). Where the game says which battles are too heavy
     * for that (speedHalfBattle), those are drawn at half size and the rest at
     * full size; --speed-full-battles or --speed-half-battles (on desktop also
     * BS_SPEED_FULL_BATTLES=1 or 0) puts every battle at one size. Without
     * speedHalfBattle, battles are at full size only when asked. The size
     * is chosen as a battle starts and kept until it ends, so it changes only
     * under the flash that covers the room change, never in the middle of
     * one; a battle too heavy for full speed skips frames. */
    if (g_speedFullBattles < 0) {
        const char *env = getenv("BS_SPEED_FULL_BATTLES");
        g_speedFullBattles = env == NULL ? -2 : strcmp(env, "0") != 0;
    }
    if (battle && !g_wasBattle) {
        if (g_speedFullBattles >= 0 || ofGame.speedHalfBattle == NULL) g_battleHalf = g_speedFullBattles != 1;
        else g_battleHalf = ofGame.speedHalfBattle(g_runner);
        g_battleTall = ofGame.tallBattle != NULL && ofGame.tallBattle(g_runner);
    }
    g_wasBattle = battle;
    bool lowres = g_smoothLowres && !(ofGame.speedFullResBattles && battle && !g_battleHalf);
    bool hires = g_hiresAvailable && !lowres && shown > OF_SCREEN_W;
    swrSmoothMinify = lowres;
    swrFavorSpeed = g_smoothLowres;
    if (g_runner != NULL && g_runner->renderer != NULL && ofGame.battleUiActive != NULL)
        SWRenderer_setContrastEnabled(g_runner->renderer, lowres && battle);
#ifdef GAME_UNDERTALE
    if (g_runner != NULL && g_runner->renderer != NULL)
        SWRenderer_setFloweySpeedRoom(g_runner->renderer, lowres && inFloweyRoom());
#endif
    *outW = hires ? OF_HIRES_W : OF_SCREEN_W;
    /* 10:9 full screen: 320x288, except in a room too short for it, which is
     * drawn at plain 320x240 and shown between black bands in a 320x288
     * frame (platformAcquireFramebuffer). Asked after the step, so a room
     * change this frame counts. */
    *outH = hires ? (g_fullScreen && battle && g_battleTall && g_hiresTallAvailable ? OF_HIRES_TALL_H : OF_HIRES_H)
                  : g_fullScreen && !fullScreenRoomIsShort() ? OF_TALL_H : OF_SCREEN_H;
    return true;
}

/* The core's scaler slots (its video.json), with slot 5 at 640x576 10:9 for
 * the tall battles (ofGame.tallBattle). of_video_init() puts the runtime's
 * default table back, so this runs after each of_video_init(). A runtime or
 * bitstream with a fixed table refuses it: those battles then stay at
 * 640x480. */
static void declareScalerSlots(void) {
#ifndef OF_PC
    static const of_video_scaler_slot_t slots[OF_VIDEO_SCALER_SLOTS] = {
        {320, 240}, {320, 200}, {320, 224}, {320, 256},
        {320, 288}, {640, OF_HIRES_TALL_H}, {256, 240}, {640, 480},
    };
    int rc = of_video_set_scaler_slots(slots, OF_VIDEO_SCALER_SLOTS);
    g_tallSlotDeclared = rc == 0;
    if (rc != 0) {
        if (g_hiresTallAvailable)
            logWarn("Video: scaler slots are fixed (%d), battles stay at 4:3.\n", rc);
        g_hiresTallAvailable = false;
    }
#endif
}

/* Blacks out the three display buffers, as far as the largest mode reads.
 *
 * of_video_init switches from the terminal to the app's buffers without
 * clearing them, so an old frame from the last run would show. A later
 * change of size needs no help: of_video_set_mode clears the buffers before
 * it changes the size (openfpgaOS e26e2ea). Also the renderer's: it draws in
 * place into these buffers. */
static void blankDisplayBuffers(void) {
#ifndef OF_PC
    /* Do not assume a tall allocation before registration, or clear past
     * the runtime's reported per-buffer capacity when a mode is refused. */
    of_video_caps_t caps;
    of_video_get_caps(&caps);
    uint32_t bytes = (uint32_t) OF_HIRES_W * (g_tallSlotDeclared && g_hiresTallAvailable ? OF_HIRES_TALL_H : OF_HIRES_H) * sizeof(uint16_t);
    if (bytes > caps.max_frame_bytes) bytes = caps.max_frame_bytes;
    if (bytes == 0) return;
    for (int i = 0; i < 3; i++) {
        uint8_t *buffer = of_video_buffer_addr(i);
        if (buffer == NULL) continue;
        memset(buffer, 0, bytes);
        of_cache_clean_range(buffer, bytes);
    }
    swrFramebufferTouched();
#endif
}

/* The change of screen size since the last frame shown, for the benchmark's
 * report: when it was over (0: none), and how long it took the OS. */
static uint64_t g_modeChangedAt, g_modeSetNanos;

/* Switches the display to match the frame about to be presented. */
static void matchVideoMode(int width, int height) {
    if (width == g_modeW && height == g_modeH) return;

    uint64_t start = nowNanos();
    of_video_mode_t want = { (uint16_t) width, (uint16_t) height, 0, OF_VIDEO_MODE_RGB555, 0 };
    if (of_video_set_mode(&want) < 0) {
        if (height == OF_HIRES_TALL_H) {
            /* A core without the 640x576 slot: those battles stay at 640x480. */
            logWarn("Video: %dx%d is not available, battles stay at 4:3.\n", width, height);
            g_hiresTallAvailable = false;
            return;
        }
        if (width > OF_SCREEN_W) {
            logWarn("Video: %dx%d is not available, staying at %dx%d.\n", width, height, OF_SCREEN_W, OF_SCREEN_H);
            g_hiresAvailable = false;
            return;
        }
        if (height != OF_SCREEN_H) {
            /* 320x288 refused: back to 4:3, and the next frame is sized for it. */
            logWarn("Video: %dx%d is not available, staying at 4:3.\n", width, height);
            g_fullScreen = false;
            return;
        }
        /* An OS without mode setting still has the boot 320x240 mode. */
        g_modeStride = OF_SCREEN_W * (int) sizeof(uint16_t);
    } else {
        of_video_mode_t got;
        of_video_get_mode(&got);
        g_modeStride = got.stride;
        swrFramebufferTouched(); /* the OS cleared them all */
        g_modeChangedAt = nowNanos();
        g_modeSetNanos = g_modeChangedAt - start;
        logInfo("Video: %ux%u, stride %u\n", (unsigned) got.width, (unsigned) got.height, (unsigned) got.stride);
    }
    g_modeW = width;
    g_modeH = height;
}

bool platformGetScaledWindowSize(int32_t *outW, int32_t *outH) {
    return platformGetWindowSize(outW, outH);
}

void platformSetWindowSize(int32_t width, int32_t height) {
    (void) width;
    (void) height;
}

void platformSetWindowTitle(const char *title) {
    (void) title;
}

void platformGetMousePos(double *xPos, double *yPos) {
    if (xPos) *xPos = 0.0;
    if (yPos) *yPos = 0.0;
}

/* Logs each distinct buffer the display hands out, the first few times. The
 * OS source puts app frame buffers at the uncached SDRAM alias (0x5xxxxxxx),
 * which would make every frame buffer read an AXI round trip; newer OS
 * versions move them to the cached alias. This line says which the card has. */
static void logFramebufferAddress(const void *surface) {
    static uintptr_t seen[4];
    static int count;
    uintptr_t address = (uintptr_t) surface;
    for (int i = 0; i < count; i++) {
        if (seen[i] == address) return;
    }
    if (count == (int) (sizeof(seen) / sizeof(seen[0]))) return;
    seen[count++] = address;
    logInfo("Video: frame buffer %d at 0x%08lx (%s alias)\n", count, (unsigned long) address,
            (address >> 28) == 0x5 ? "uncached" : "cached or other");
}

/* The renderer draws each frame straight into the display's back buffer, so
 * presenting is just a flip. Returns NULL (renderer keeps its own buffer and
 * the frame is copied) if the mode is unavailable or its rows are padded. */
/* Full screen: whether the room is too short for the taller frame. The view
 * grows 24 px up and 24 px down (the runner's widescreen hack); in a room
 * shorter than the grown view, that shows what lies past the room or what the
 * game keeps just outside its 4:3 view (Undertale's first room, the
 * single-screen Ruins rooms, a battle shrunk for Speed). Those rooms are drawn
 * at 320x240 instead, exactly as at 4:3, between black bands in the 320x288
 * frame (platformAcquireFramebuffer). A room without views is drawn whole,
 * so it counts as short. */
static bool fullScreenRoomIsShort(void) {
    if (g_runner == NULL || g_runner->currentRoom == NULL) return true;
    int64_t roomH = (int64_t) g_runner->currentRoom->height;
    if (!g_runner->viewsEnabled) return true;
    for (int32_t vi = 0; vi < MAX_VIEWS; vi++) {
        if (!g_runner->views[vi].enabled) continue;
        GMLCamera *camera = Runner_getCameraForView(g_runner, vi);
        if (camera == NULL) continue;
        /* Grown view height: viewHeight * 288 / 240. */
        return roomH * OF_SCREEN_H < (int64_t) camera->viewHeight * OF_TALL_H;
    }
    return true;
}
/* Full screen keeps the display at 10:9 in a room too short for it (the
 * title and Continue screens, the single-screen Ruins rooms, a battle shrunk
 * for Speed): its 320x240 picture is drawn in the middle of a 320x288 frame,
 * between black bands. The display then neither changes modes on the way in
 * and out nor shows the picture at a smaller scale. Each display buffer's
 * bands are cleared once, and again after anything else drew in that buffer
 * (a full-height frame, or whatever bumped swrFramebufferGeneration). */
#define OF_BAND_ROWS ((OF_TALL_H - OF_SCREEN_H) / 2)
static uint16_t *g_bandedPicture = NULL; /* the picture of the banded frame being drawn */
static struct {
    uint16_t *buffer;
    uint32_t generation;
} g_bandsClean[4];
static int g_bandsCleanCount = 0;

static void clearBands(uint16_t *surface) {
    uint32_t generation = swrFramebufferGeneration();
    int slot = 0;
    while (slot < g_bandsCleanCount && g_bandsClean[slot].buffer != surface) slot++;
    if (slot < g_bandsCleanCount && g_bandsClean[slot].generation == generation) return;
    size_t bandBytes = (size_t) OF_SCREEN_W * OF_BAND_ROWS * sizeof(uint16_t);
    memset(surface, 0, bandBytes);
    memset(surface + (size_t) OF_SCREEN_W * (OF_BAND_ROWS + OF_SCREEN_H), 0, bandBytes);
    if (slot == g_bandsCleanCount) {
        if (slot == (int) (sizeof(g_bandsClean) / sizeof(g_bandsClean[0]))) return;
        g_bandsClean[slot].buffer = surface;
        g_bandsCleanCount++;
    }
    g_bandsClean[slot].generation = generation;
}

uint16_t *platformAcquireFramebuffer(int width, int height) {
    /* A 320x288 frame: fades over the 4:3 view are drawn over the whole
     * frame (swrFillExtendRows). */
    swrFillExtendRows = height == OF_TALL_H ? (OF_TALL_H - OF_SCREEN_H) / 2
                      : height == OF_HIRES_TALL_H ? (OF_HIRES_TALL_H - OF_HIRES_H) / 2 : 0;
    g_bandedPicture = NULL;
    bool banded = g_fullScreen && width == OF_SCREEN_W && height == OF_SCREEN_H;
    int modeH = banded ? OF_TALL_H : height;
    matchVideoMode(width, modeH);
    if (banded && g_modeH != OF_TALL_H) {
        /* 320x288 refused (full screen is off now): plain 4:3. */
        banded = false;
        modeH = height;
        matchVideoMode(width, modeH);
    }
    if (width != g_modeW || modeH != g_modeH) return NULL;
    if (g_modeStride != width * (int) sizeof(uint16_t)) return NULL;
    uint16_t *surface = (uint16_t *) (void *) of_video_surface();
    logFramebufferAddress(surface);
    if (!banded) {
        g_bandsCleanCount = 0; /* drawn over the bands, or another size */
        return surface;
    }
    clearBands(surface);
    g_bandedPicture = surface + (size_t) OF_SCREEN_W * OF_BAND_ROWS;
    return g_bandedPicture;
}

void platformSetNextFramebuffer(uint16_t *framebuffer, int width, int height, int bpp) {
    if (bpp != 16) {
        g_nextFb = NULL;
        return;
    }
    if (framebuffer != NULL && framebuffer == g_bandedPicture && width == OF_SCREEN_W && height == OF_SCREEN_H) {
        /* The frame shown is the whole 320x288 buffer, bands and all: what
         * is drawn over it (notices, the menu) and what presents it go by
         * that. */
        framebuffer -= (size_t) OF_SCREEN_W * OF_BAND_ROWS;
        height = OF_TALL_H;
    }
    g_nextFb = framebuffer;
    g_nextW = width;
    g_nextH = height;
}

#ifdef OF_PC
/* Desktop-only verification aid: BS_DUMP_FRAME=<n> writes frame n of the
 * RGB555 output to BS_DUMP_PATH (default frame.ppm) and exits. */
static void writePictureTo(const char *path, const uint16_t *fb, int width, int height) {
    FILE *f = fopen(path, "wb");
    if (f == NULL) exit(1);
    fprintf(f, "P6\n%d %d\n255\n", width, height);
    for (int i = 0; i < width * height; i++) {
        uint16_t p = fb[i];
        uint8_t rgb[3] = {
            (uint8_t) (((p >> 10) & 0x1F) << 3),
            (uint8_t) (((p >> 5) & 0x1F) << 3),
            (uint8_t) ((p & 0x1F) << 3),
        };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

static void writeFrameTo(const char *path, bool thenExit) {
    writePictureTo(path, g_nextFb, g_nextW, g_nextH);
    if (thenExit) exit(0);
}

static void writeFrameDump(void) {
    const char *path = getenv("BS_DUMP_PATH");
    writeFrameTo(path != NULL ? path : "frame.ppm", true);
}

/* BS_DUMP_EVERY=<n> also writes every nth frame on the way there, to
 * <BS_DUMP_DIR>/f<frame>.ppm, to follow a long scripted run. */
static void dumpFrameIfRequested(bool drawn) {
    static int every = 0;
    if (g_dumpTarget == -2) {
        const char *env = getenv("BS_DUMP_FRAME");
        g_dumpTarget = env != NULL ? atoi(env) : -1;
        env = getenv("BS_DUMP_EVERY");
        every = env != NULL ? atoi(env) : 0;
    }
    /* A skipped frame counts but has no picture. */
    if (!drawn) {
        g_dumpFrame++;
        return;
    }
    int frame = g_dumpFrame;
    int target = g_dumpTarget;
    if (every > 0 && frame > 0 && frame % every == 0) {
        const char *dir = getenv("BS_DUMP_DIR");
        char path[512];
        snprintf(path, sizeof(path), "%s/f%06d.ppm", dir != NULL ? dir : ".", frame);
        writeFrameTo(path, false);
    }
    g_dumpFrame++;
    if (target < 0 || frame != target) return;
    writeFrameDump();
}
#endif

static int g_scriptFrame = 0; /* frames of scripted input so far (runInputScript) */

#ifdef OF_PC
/* BS_ITEM_LOG=<file> (desktop) writes a line for each texture item the first
 * time it is drawn in each visit to a room: frame, room, TPAG index, page,
 * width, height, and the sprite, font or background the item belongs to ("-"
 * for none). tools/battle_prefetch_table.py makes the battle prefetch table
 * from it. */
static const char *itemAsset(const DataWin *dw, int32_t item) {
    static const DataWin *mapped;
    static const char **names;
    if (mapped != dw) {
        mapped = dw;
        free(names);
        names = calloc(dw->tpag.count, sizeof(*names));
        if (names == NULL) return "-";
        for (uint32_t i = 0; i < dw->sprt.count; ++i) {
            const Sprite *sprite = &dw->sprt.sprites[i];
            for (uint32_t f = 0; sprite->tpagIndices != NULL && f < sprite->textureCount; ++f) {
                int32_t t = sprite->tpagIndices[f];
                if (t >= 0 && (uint32_t) t < dw->tpag.count && names[t] == NULL) names[t] = sprite->name;
            }
        }
        for (uint32_t i = 0; i < dw->font.count; ++i) {
            int32_t t = dw->font.fonts[i].tpagIndex;
            if (t >= 0 && (uint32_t) t < dw->tpag.count && names[t] == NULL) names[t] = dw->font.fonts[i].name;
        }
        for (uint32_t i = 0; i < dw->bgnd.count; ++i) {
            int32_t t = dw->bgnd.backgrounds[i].tpagIndex;
            if (t >= 0 && (uint32_t) t < dw->tpag.count && names[t] == NULL) names[t] = dw->bgnd.backgrounds[i].name;
        }
    }
    return names != NULL && item >= 0 && (uint32_t) item < dw->tpag.count && names[item] != NULL ? names[item] : "-";
}

void platformItemUsed(int32_t item, int page, int width, int height);
void platformItemUsed(int32_t item, int page, int width, int height) {
    static FILE *out;
    static bool tried;
    static uint32_t *seen;
    static const Room *room;
    static uint32_t visit;
    if (!tried) {
        tried = true;
        const char *path = getenv("BS_ITEM_LOG");
        if (path != NULL && (out = fopen(path, "w")) != NULL) seen = calloc(65536, sizeof(*seen));
    }
    if (out == NULL || seen == NULL || item < 0 || item >= 65536 || g_runner == NULL) return;
    if (g_runner->currentRoom != room) {
        room = g_runner->currentRoom;
        ++visit;
    }
    if (seen[item] == visit) return;
    seen[item] = visit;
    fprintf(out, "%d %s %d %d %d %d %s\n", g_scriptFrame, room != NULL && room->name != NULL ? room->name : "?", (int) item,
            page, width, height, itemAsset(g_runner->dataWin, item));
}

/* For BS_AUDIO_LOG (desktop): where a sound effect was started, as "at
 * <frame> in <room> by <object>", the object being the one whose code is
 * running ("-" for none). tools/battle_prefetch_table.py reads it. */
void platformSoundSource(char *out, size_t size) {
    const char *roomName = "?", *object = "-";
    if (g_runner != NULL) {
        if (g_runner->currentRoom != NULL && g_runner->currentRoom->name != NULL) roomName = g_runner->currentRoom->name;
        const VMContext *ctx = g_runner->vmContext;
        const Instance *self = ctx != NULL && ctx->currentCallFrame != NULL ? ctx->currentCallFrame->self : NULL;
        if (self != NULL && self->objectIndex >= 0 && (uint32_t) self->objectIndex < g_runner->dataWin->objt.count &&
            g_runner->dataWin->objt.objects[self->objectIndex].name != NULL)
            object = g_runner->dataWin->objt.objects[self->objectIndex].name;
    }
    snprintf(out, size, "at %d in %s by %s", g_scriptFrame, roomName, object);
}
#endif
int ofPlatformScriptFrame(void) {
    return g_scriptFrame;
}

#ifdef OF_PC
/* BS_FRAME_LOG=<file> (desktop) writes one line per drawn frame: frame,
 * room, width, step/draw/out/audio microseconds, calls per draw kind, and the
 * 32x16 tiles the renderer had marked as drawn in the buffer it cleared last
 * (swrDirtyLastTiles), a measure of how much of the screen a frame touches.
 * BS_OBJECTS=<frame> logs the objects that have instances on that frame. */
static void frameLog(void) {
    static FILE *out = NULL;
    static int state = 0;
    if (state == 0) {
        const char *path = getenv("BS_FRAME_LOG");
        out = path != NULL ? fopen(path, "w") : NULL;
        state = out != NULL ? 1 : 2;
    }
    const char *objects = getenv("BS_OBJECTS");
    if (objects != NULL && g_runner != NULL && g_scriptFrame == atoi(objects)) {
        char line[2048] = "";
        size_t used = 0;
        int count = (int) arrlen(g_runner->instances);
        for (int i = 0; i < count; i++) {
            Instance *inst = g_runner->instances[i];
            if (inst == NULL || inst->destroyed || inst->objectIndex < 0 || (uint32_t) inst->objectIndex >= g_runner->dataWin->objt.count) continue;
            const char *name = g_runner->dataWin->objt.objects[inst->objectIndex].name;
            if (name == NULL || strstr(line, name) != NULL) continue;
            int n = snprintf(line + used, sizeof(line) - used, "%s ", name);
            if (n < 0 || (size_t) n >= sizeof(line) - used) break;
            used += (size_t) n;
        }
        logInfo("Objects at %d in %s: %s\n", g_scriptFrame, g_runner->currentRoom ? g_runner->currentRoom->name : "?", line);
    }
    if (state != 1 || g_runner == NULL) return;
    /* Peeks, so a benchmark's sums stay whole; the line is this frame's
     * share. A benchmark taking the sums starts them over: then the whole
     * sum is the share. */
    static OfPerfTotals last;
    OfPerfTotals now, t;
    ofPerfPeekTotals(&now);
    if (now.frames < last.frames) memset(&last, 0, sizeof(last));
    t = now;
    for (int k = 0; k < OF_PHASES; k++) t.phaseNanos[k] -= last.phaseNanos[k];
    for (int k = 0; k < OF_DRAW_KINDS; k++) t.drawCalls[k] -= last.drawCalls[k];
    last = now;
    fprintf(out, "%d %s %d %llu %llu %llu %llu", g_scriptFrame, g_runner->currentRoom ? g_runner->currentRoom->name : "?", g_nextW,
            (unsigned long long) (t.phaseNanos[OF_PHASE_STEP] / 1000), (unsigned long long) (t.phaseNanos[OF_PHASE_DRAW] / 1000),
            (unsigned long long) (t.phaseNanos[OF_PHASE_OUT] / 1000), (unsigned long long) (t.phaseNanos[OF_PHASE_AUDIO] / 1000));
    for (int k = 0; k < OF_DRAW_KINDS; k++) fprintf(out, " %llu", (unsigned long long) t.drawCalls[k]);
    fprintf(out, " %u\n", swrDirtyLastTiles);
    fflush(out);
}
#endif

static void noteItemLoads(void);

void platformSwapBuffers(void) {
    if (g_nextFb == NULL) return;
    ofPerfDetailAlways(g_debugMode);
    if (g_skipThisFrame) {
        /* Nothing was drawn: the frame is counted and the last picture stays up. */
        scriptProfileFrame();
        ofPerfFrame(NULL, 0, 0);
        ofFocusPresent(g_runner,true);
        noteItemLoads();
        ofBenchFrame(g_runner, true);
#ifdef OF_PC
        dumpFrameIfRequested(false);
#endif
        ofPerfPhase(OF_PHASE_OTHER);
        ofFocusEnd(0);
        return;
    }
#ifdef OF_PC
    /* BS_OVERLAY=1 turns both overlays on, to check them in frame dumps. */
    static bool overlaysChecked = false;
    if (!overlaysChecked) {
        overlaysChecked = true;
        if (getenv("BS_OVERLAY") != NULL) {
            ofPerfToggle();
            ofPerfToggleLog();
        }
    }
#endif
    scriptProfileFrame();
#ifdef OF_PC
    /* BS_SLOW_DRAW_US=n spends n microseconds on every drawn frame, as the
     * Pocket's slower drawing would, so that frame skipping can be tried here. */
    static long slowDraw = -1;
    if (slowDraw < 0) slowDraw = getenv("BS_SLOW_DRAW_US") != NULL ? atol(getenv("BS_SLOW_DRAW_US")) : 0;
    if (slowDraw > 0) {
        uint64_t until = nowNanos() + (uint64_t) slowDraw * 1000u;
        while (nowNanos() < until) {
        }
    }
#endif
    /* Words drawn over the picture are not the renderer's: it then clears
     * the whole of this buffer next time it gets it. */
    /* A tall battle's rows below the 4:3 view (ofGame.tallBattleMaskBottom)
     * are blacked here, after the game's drawing and before the overlays.
     * The renderer is not told: it may think it left something there, but
     * the rows are blacked again every frame. */
    if (g_nextH == OF_HIRES_TALL_H && ofGame.tallBattleMaskBottom) {
        int rows = (OF_HIRES_TALL_H - OF_HIRES_H) / 2;
        memset(g_nextFb + (size_t) (g_nextH - rows) * g_nextW, 0, (size_t) rows * g_nextW * sizeof(uint16_t));
    }
    bool overlaid = ofPerfFrame(g_nextFb, g_nextW, g_nextH);
    ofFocusPresent(g_runner,false);
    /* The selected Performance Mode:
     * for a moment after the menu changes it, and in debug mode for as
     * long as a 640x480 room is showing. */
    static bool wasPaused = false;
    bool paused = g_runner != NULL && g_runner->paused;
    if (wasPaused && !paused) showNotice("Resumed");
    wasPaused = paused;
    bool drawnOver = true;
    if (g_snapshotNotice) {
        drawSnapshotNotice(g_nextFb, g_nextW, g_nextH);
    } else if (g_sleepTestLabel) {
        ofPerfDrawMode(g_nextFb, g_nextW, g_nextH, g_sleepTestLabel);
    } else if (paused) {
        /* A paused game presents this frame and then no more until it is
         * stepped or resumed, so the words stay up with it. That is also
         * why this comes before a notice: one caught here would stay up
         * for as long as the pause. */
        char text[32];
        snprintf(text, sizeof(text), "Paused, frame %d", g_runner->frameCount);
        ofPerfDrawMode(g_nextFb, g_nextW, g_nextH, text);
    } else if (nowNanos() < g_noticeUntil) {
        ofPerfDrawMode(g_nextFb, g_nextW, g_nextH, g_notice);
    } else if (nowNanos() < g_modeShownUntil || g_debugMode) {
        ofPerfDrawMode(g_nextFb, g_nextW, g_nextH, g_smoothLowres ? "Speed" : "Accuracy");
    } else {
        drawnOver = false;
    }
    if (overlaid || drawnOver) swrFramebufferTouched();
#ifdef OF_PC
    frameLog();
#endif
    noteItemLoads();
    ofBenchFrame(g_runner, false);
#ifdef OF_PC
    dumpFrameIfRequested(true);
#endif

    if (!g_showingFramebuffer) {
        of_video_set_display_mode(OF_DISPLAY_FRAMEBUFFER);
        g_showingFramebuffer = true;
        ofLoadingEnd();
    }

    matchVideoMode(g_nextW, g_nextH);
    if (g_nextW != g_modeW || g_nextH != g_modeH) return; /* mode refused; the next frame is drawn at 320x240 */

    uint8_t *dst = of_video_surface();
    size_t rowBytes = (size_t) g_nextW * sizeof(uint16_t);
    if ((uint8_t *) g_nextFb == dst) {
        /* Drawn in place (platformAcquireFramebuffer): nothing to copy. */
    } else if ((size_t) g_modeStride == rowBytes) {
        swrFramebufferTouched(); /* dst may be a buffer the renderer draws in another time */
        memcpy(dst, g_nextFb, rowBytes * (size_t) g_nextH);
    } else {
        swrFramebufferTouched();
        for (int y = 0; y < g_nextH; y++)
            memcpy(dst + (size_t) y * g_modeStride, g_nextFb + (size_t) y * g_nextW, rowBytes);
    }
    uint64_t flipStart = nowNanos();
    bool submitted = true;
#ifdef OF_PC
    /* BS_NOFLIP=1 never presents: the desktop window waits for vsync on every flip, which caps a long scripted
     * run at the display's refresh rate. */
    static int noFlip = -1;
    if (noFlip < 0) noFlip = getenv("BS_NOFLIP") != NULL;
    submitted = !noFlip;
#endif
    if (submitted) of_video_flip();
    uint64_t flipNanos=nowNanos() - flipStart;
    ofBenchAddFlipTime(flipNanos, submitted);
    if (g_modeChangedAt != 0) {
        ofBenchNoteModeChange(g_modeSetNanos, flipStart - g_modeChangedAt, flipNanos);
        g_modeChangedAt = 0;
    }
#ifndef OF_PC
    ofLogSetConsole(false);
#endif
    ofPerfPhase(OF_PHASE_OTHER);
    ofFocusEnd(flipNanos);
}

/* Switches to a mode the log screen can draw straight into. */
static bool useLogMode(int width, int height) {
    matchVideoMode(width, height);
    return g_modeW == width && g_modeH == height && g_modeStride == width * (int) sizeof(uint16_t);
}

/* Shows the recent log full-screen and never returns. Used for the benchmark
 * report and for fatal errors: the OS text terminal does not display once the
 * app has switched to its own 16-bit video modes, so the text is drawn into
 * the framebuffer instead. Returns false if no frame has been drawn yet, in
 * which case the OS terminal is still on screen and the caller can use it. */
bool ofPlatformShowLogAndHalt(void) {
    if (g_nextFb == NULL || !g_showingFramebuffer) return false;

    /* 640x480 where the core has it: the game's font at its own size fits
     * about twice the text per line that 320x240 does. */
    int width = OF_HIRES_W, height = OF_HIRES_H;
    if (!g_hiresAvailable || !useLogMode(width, height)) {
        width = OF_SCREEN_W;
        height = OF_SCREEN_H;
        if (!useLogMode(width, height)) return false;
    }
    g_nextW = width;
    g_nextH = height;

    /* A finished benchmark opens on a QR code of its report: a phone photo
     * of it gets the text off the Pocket without the SD card, and
     * tools/pq1-decode.py reads it back. After a fatal error the log comes
     * first, since the error can be read there; the QR code then holds the
     * log's end. Any button switches between the two. */
    static of_qr_t qr;
    size_t qrLen = 0;
    bool keepEnd = false;
    const char *qrText = ofLogQrText(&qrLen, &keepEnd);
    bool showQr = !keepEnd, qrMade = false;
    /* The code keeps below the corner label, clear of its quiet zone. */
    int labelScale = ofFontScale(g_nextW);
    int qrTop = ofFontLineHeight(labelScale) + 4 * labelScale;
#ifdef OF_PC
    if (getenv("BS_DUMP_QR") != NULL) showQr = true;
    if (getenv("BS_DUMP_LOG") != NULL) showQr = false;
#endif
    for (;;) {
        if (showQr && !qrMade) {
            qrMade = true;
            if (!of_qr_make(&qr, ofLogHeader(), qrText, qrLen, keepEnd, g_nextW, g_nextH - qrTop))
                ofLogPrint("QR code: could not be made\n");
        }
        g_nextFb = (uint16_t *) (void *) of_video_surface();
        swrFramebufferTouched();
        if (showQr && qr.size > 0) {
            for (int i = 0; i < qrTop * g_nextW; i++) g_nextFb[i] = 0x7FFF;
            of_qr_draw16(&qr, g_nextFb + qrTop * g_nextW, g_nextW, g_nextH - qrTop, g_nextW, 0x0000, 0x7FFF);
            ofPerfDrawMode(g_nextFb, g_nextW, g_nextH, "Any button: log");
        } else {
            ofPerfDrawLogScreen(g_nextFb, g_nextW, g_nextH);
            ofPerfDrawMode(g_nextFb, g_nextW, g_nextH, "Any button: QR code");
        }
#ifdef OF_PC
        if (getenv("BS_DUMP_PATH") != NULL) writeFrameDump();
        exit(0);
#endif
        of_video_flip();
        of_input_poll();
        /* Any button: the Pocket's face buttons carry no letters. */
        if (of_btn_pressed(0xFFFF)) showQr = !showQr;
        usleep(100000);
    }
}

/* The loading screen (of_loading.c) draws straight into the display's
 * buffers until the game's first frame: at 320x288 in 10:9 full screen, as
 * the game's frames will be, else (or where the core refuses 320x288) at
 * 320x240. Each buffer is cleared the first time it comes round; after that
 * only the bar is drawn over. */
uint16_t *ofPlatformLoadingSurface(bool *fresh, int *height) {
    if (g_showingFramebuffer) return NULL; /* the game has the screen */
    if (!g_loadingVideo) {
        blankDisplayBuffers();
        of_video_init();
        declareScalerSlots();
        of_video_set_color_mode(OF_VIDEO_MODE_RGB555);
        g_loadingVideo = true;
    }
    *height = g_fullScreen ? OF_LOADING_TALL_HEIGHT : OF_LOADING_HEIGHT;
    if (!useLogMode(OF_LOADING_WIDTH, *height)) {
        /* 320x288 refused (full screen is off now): 4:3. */
        if (*height == OF_LOADING_HEIGHT) return NULL;
        *height = OF_LOADING_HEIGHT;
        if (!useLogMode(OF_LOADING_WIDTH, *height)) return NULL;
    }
    uint16_t *surface = (uint16_t *) (void *) of_video_surface();
    static uint16_t *seen[4];
    static int count = 0;
    static int seenHeight = 0;
    if (*height != seenHeight) count = 0; /* a new size: every buffer needs clearing again */
    seenHeight = *height;
    *fresh = true;
    for (int i = 0; i < count; i++)
        if (seen[i] == surface) *fresh = false;
    if (*fresh && count < (int) (sizeof(seen) / sizeof(seen[0]))) seen[count++] = surface;
    swrFramebufferTouched();
    return surface;
}

void ofPlatformLoadingFlip(void) {
    of_video_flip();
    /* Off the terminal once there is a frame to show instead. */
    if (!g_loadingShown) {
        of_video_set_display_mode(OF_DISPLAY_FRAMEBUFFER);
        g_loadingShown = true;
    }
}

void *platformGetProcAddress(const char *name) {
    (void) name;
    return NULL;
}

/* Room jumps for scripted runs: on a given frame, set some of the game's
 * globals and go to a room, to reach a scene without playing up to it. The
 * game's own state is otherwise whatever it was, so this only suits rooms
 * that set themselves up. */
static const OfJump *g_jumps = NULL;
static int g_jumpCount = 0;

void ofPlatformSetJumps(const OfJump *jumps, int count) {
    g_jumps = jumps;
    g_jumpCount = count;
}

/* "name=1,other[2]=3": numeric globals, or elements of existing global arrays. */
static void setGlobals(const char *spec) {
    VMContext *vm = g_runner->vmContext;
    for (const char *p = spec; *p != '\0';) {
        char name[64];
        size_t n = strcspn(p, "=[");
        if (n == 0 || n >= sizeof(name)) break;
        memcpy(name, p, n);
        name[n] = '\0';
        int index = p[n] == '[' ? atoi(p + n + 1) : -1;
        const char *eq = strchr(p, '=');
        if (eq == NULL) break;
        RValue value = RValue_makeReal((GMLReal) atof(eq + 1));
        int32_t id = VM_getOrAllocateVarID(vm, name);
        if (index < 0) {
            Instance_setSelfVar(vm->globalScopeInstance, id, value);
        } else {
            RValue array = Instance_getSelfVar(vm->globalScopeInstance, id);
            if (array.type == RVALUE_ARRAY) GMLArray_set(array.array, index, value);
            else logWarn("Jump: global.%s is not an array\n", name);
        }
        const char *comma = strchr(eq, ',');
        if (comma == NULL) break;
        p = comma + 1;
    }
}

/* An instance of the object with this name, at (0, 0), as the game's own instance_create would make it. */
static void createObject(const char *name) {
    for (uint32_t i = 0; i < g_runner->dataWin->objt.count; i++) {
        const char *objectName = g_runner->dataWin->objt.objects[i].name;
        if (objectName == NULL || strcmp(objectName, name) != 0) continue;
        Runner_createInstance(g_runner, 0, 0, (int32_t) i);
        return;
    }
    logWarn("Jump: no object %s\n", name);
}

/* ===[ Loading a battle's textures and sounds ahead ]===
 *
 * A battle's first draws read its textures from the card: each read costs
 * 6-10 ms back to back and 14-21 ms after a pause (2026-11-13, BsRead), and
 * Froggit's entry made 21 of them in one update. A sound's first play reads it
 * whole, about 47 ms (2026-11-15). Where the game names what a starting battle
 * will draw and play first (battlePrefetch: its textures, its first enemy
 * speech bubble's, the sounds of its first turns and that bubble's voice, in
 * order of first use), they are loaded during the encounter instead, from the
 * "!" until the battle room starts.
 *
 * The reads are made in the background (ofBgReadStart): the Pocket's host
 * fills the OS's staging memory while the CPU goes on with the game, so the
 * encounter keeps its pace. Loading an entry has two halves. Its reads are
 * worked out (swrTexturePackPlanRect for a texture item, the sound's place in
 * the pack for a sound) and made one after another, a piece in flight at a
 * time: started at the start of an update, between draw calls
 * (ofPrefetchTick) and while the update waits for its time, as soon as the one
 * before has finished, up to OF_PREFETCH_AHEAD_BYTES ahead of the loading.
 * Then, in order of first use, an entry whose reads are all in is loaded from
 * them (decoded one tile at a time, or kept as the sound): in an update's spare time,
 * or up to OF_PREFETCH_LATE_NANOS past it. When the battle room starts, the
 * unfinished entries are dropped, rather than drained without a budget, and
 * are read at their first draw or play as before.
 * (Loading in the update itself instead, with the reads waited for: BsBubble
 * rc.50 and rc.51 loaded everything but at 60-75 ms an update, making the "!"
 * and then the heart's fall visibly choppy.)
 * Nothing drawn or played changes, only when the reads happen. A read that
 * does not go as planned (the game read something in between) is made at the
 * load as before. --no-prefetch, or BS_PREFETCH=0 on desktop, turns this off
 * to compare. Without a frame limit (desktop runs, the benchmark) everything
 * is loaded in the encounter's first update, reading as it goes. */
#define OF_PREFETCH_MAX 400 /* Photoshop Flowey's fight asks for 361 */
#define OF_PREFETCH_AHEAD_BYTES (192u * 1024u)
#define OF_PREFETCH_AHEAD_ENTRIES 16
#define OF_PREFETCH_LATE_NANOS 4000000ull
#define OF_PREFETCH_MARGIN_NANOS 2000000ull
#define OF_PREFETCH_SPANS 16
static int g_prefetchOn = -1; /* -1: not decided yet */
static int32_t g_prefetchEntries[OF_PREFETCH_MAX];
static int g_prefetchCount, g_prefetchNext, g_prefetchBattle, g_prefetchItemCount, g_prefetchSoundCount;
static bool g_prefetchArmed = true;

/* An entry's reads: not worked out yet, being made, or all in (or none to make). */
enum { PF_NEW, PF_READING, PF_READY };
typedef struct {
    uint8_t state;
    /* Items: SWRenderer_planItem's result (the reads, or -1 or -2), -3 when a read failed.
     * Sounds: ofAudioPlanSound's result, -3 when the read failed. */
    int8_t plan;
    uint32_t bytes; /* held for it, read or being read */
    uint8_t *sound; /* a sound's data */
} PrefetchSlot;
static PrefetchSlot g_slots[OF_PREFETCH_MAX];
/* The entry being read: its reads, the one being made and how far it has got. */
static int g_readEntry, g_readSpan, g_readSpanCount;
static uint32_t g_readSpans[OF_PREFETCH_SPANS][2];
static uint32_t g_readDone, g_readPiece, g_aheadBytes;
static uint8_t *g_readBuf; /* an item's read being made */
static bool g_reading;
static void *g_prefetchItemWork; /* private partial texture; published only when complete */
static uint64_t g_lateUsed; /* this update's loading past its time */
static bool g_fightHeavy; /* battlePrefetch said so (OF_PREFETCH_FIGHT's left is 0) */
static unsigned g_fightLateAt; /* the burst's update that last loaded a piece past its time (OF_PREFETCH_FIGHT) */

static struct {
    unsigned loaded, present, full, updates, lateUpdates, sounds, soundsThere, itemsLeft, soundsLeft, loadReads;
    unsigned done[2]; /* completed pieces so far: texture tiles, sounds */
    uint32_t bgReads;
    uint64_t lateNanos, loadNanos, bgNanos, settleNanos;
    uint64_t doneNanos[2], doneMost[2]; /* and the time they took, in all and the most for one */
} g_burst;
static uint32_t g_burstBgReads;
static uint64_t g_burstBgNanos, g_burstSettleNanos;

void ofPlatformSetPrefetch(bool on) {
    g_prefetchOn = on;
}

static int g_floweyPreloadOn = -1; /* -1: not decided yet */

void ofPlatformSetFloweyPreload(bool on) {
    g_floweyPreloadOn = on;
}

bool ofPlatformFloweyPreload(void) {
    if (g_floweyPreloadOn < 0) {
        const char *env = getenv("BS_FLOWEY_PRELOAD");
        g_floweyPreloadOn = env == NULL || strcmp(env, "0") != 0;
    }
    return g_floweyPreloadOn != 0;
}

/* Flowey's art made ahead (ofPlatformPrefetchFloweyAhead), a piece at a time, each as soon as the
 * items it is made from are in, in the spare time the burst's own loading leaves: a piece is begun
 * if it is expected to end in the update's spare time, going by what a texel of its sort of work
 * has cost lately (in ns per 1024 texels), or a guess before any. Such a wait must end: a piece is
 * never expected to take over OF_AHEAD_MOST_NANOS (the renderer cuts them to 4 or 5 ms), however
 * long one took, an interrupted one say, and after OF_AHEAD_PATIENCE updates without a piece one is
 * made whether it fits or not. (Going by the most a texel had ever cost, for whole copies of up to
 * 34 ms, the largest never fitted and all the rest waited behind them; BsFlowey3, 2026-12-24.)
 * The costs are kept for later bursts: one opening teaches the next. */
#define OF_AHEAD_GUESS_PER_KTEXEL 1536000ull /* 1.5 us a texel: about 140 cycles at 95 MHz */
#define OF_AHEAD_LEAST_TEXELS 1024u /* what a small piece counts as: it has costs whatever its size */
#define OF_AHEAD_MOST_NANOS 8000000ull
#define OF_AHEAD_PATIENCE 8
#define OF_AHEAD_FIGHT_PATIENCE 4 /* while his fight goes on (OF_PREFETCH_FIGHT) */
static const int32_t *g_aheadHalves;
static int g_aheadHalfCount;
static bool g_aheadAsked, g_ahead, g_aheadDone;
static uint64_t g_aheadPerKtexel[SWR_FLOWEY_AHEAD_SORTS];
static struct {
    unsigned pieces[SWR_FLOWEY_AHEAD_SORTS];
    uint64_t nanos[SWR_FLOWEY_AHEAD_SORTS], most;
    /* Updates of the burst, from 1: when the items were all in, the first and last piece, and the last look for one. */
    unsigned itemsIn, first, last, waited, forced;
    uint64_t spareNanos, spareLeast; /* what the updates left before any of this work */
} g_aheadRun;

void ofPlatformPrefetchFloweyAhead(const int32_t *halves, int count) {
    g_aheadHalves = halves;
    g_aheadHalfCount = count;
    g_aheadAsked = true;
}

#ifdef OF_PC
/* BS_POCKET_COSTS="<ns a texel>,<ms a read>,<us an item's piece>,<ms an update>" (desktop, tests): during
 * Flowey's fake opening the work made ahead takes as long as on the Pocket, which the desktop does in
 * a hundredth of the time. Measured there (BsFlowey3, 2026-12-24): 1390 ns a texel over 23 half-size
 * copies, 19.8 ms a background read, 292 ms of loading for its 39 items. What the update itself takes
 * comes out of its spare time. */
static unsigned g_pocketCosts[4];

unsigned ofPocketCost(int which) {
    static bool read;
    if (!read) {
        read = true;
        const char *env = getenv("BS_POCKET_COSTS");
        if (env != NULL) sscanf(env, "%u,%u,%u,%u", &g_pocketCosts[0], &g_pocketCosts[1], &g_pocketCosts[2], &g_pocketCosts[3]);
    }
    return g_pocketCosts[which];
}

static void pocketTakes(uint64_t start, uint64_t nanos) {
    if (g_ahead) while (nowNanos() - start < nanos) { }
}
#else
#define ofPocketCost(which) 0u
#define pocketTakes(start, nanos) ((void) (start))
#endif

/* Loaded strictly in an update's spare time, and not at all without a frame limit:
 * what is loaded ahead of nothing in particular (see OF_PREFETCH_WARMUP). */
static bool prefetchSpareOnly(int battle) {
    return battle == OF_PREFETCH_WARMUP || battle == OF_PREFETCH_ROOM || battle == OF_PREFETCH_FIGHT;
}

/* Whether a piece expected to take `guess` may be loaded past the update's time. Flowey's fight
 * (OF_PREFETCH_FIGHT) can go on for hundreds of updates without spare time, so one piece, of a
 * millisecond or two, is let in every other update: far less than the 25 to 70 ms that an
 * item read at its first draw holds up. While its long vines are out, its slowest part, one in
 * four updates, and no copies: with more the Pocket showed 21 pictures a second there against
 * 25 (BsFlowey4, 2026-12-25). */
static bool prefetchMayBeLate(uint64_t guess) {
    if (g_prefetchBattle == OF_PREFETCH_FIGHT) return g_burst.updates - g_fightLateAt >= (g_fightHeavy ? 4u : 2u);
    return !prefetchSpareOnly(g_prefetchBattle) && g_lateUsed + guess <= OF_PREFETCH_LATE_NANOS;
}

/* Whether entry g_prefetchNext was there when its reads were worked out: passing it by takes no time. */
static bool prefetchNextIsThere(void) {
    int plan = g_slots[g_prefetchNext].plan;
    return g_prefetchEntries[g_prefetchNext] >= 0 ? plan == -1 : plan == 1;
}

static bool prefetchOn(void) {
    if (g_prefetchOn < 0) {
        const char *env = getenv("BS_PREFETCH");
        g_prefetchOn = env == NULL || strcmp(env, "0") != 0;
    }
    return g_prefetchOn != 0 && ofGame.battlePrefetch != NULL;
}

/* How long one piece of `entry` (a texture tile or a sound) from its reads
 * is expected to take: the mean of those of its kind so far in this
 * burst, or a guess before any. With `most`, the longest one so far if longer. */
#define OF_PREFETCH_ITEM_GUESS_NANOS 1000000ull
#define OF_PREFETCH_SOUND_GUESS_NANOS 500000ull
static uint64_t prefetchGuess(int32_t entry, bool most) {
    int kind = entry < 0;
    uint64_t usual = kind ? OF_PREFETCH_SOUND_GUESS_NANOS : OF_PREFETCH_ITEM_GUESS_NANOS;
    if (g_burst.done[kind] == 0) return usual;
    if (most) {
        // These are tile-sized pieces, not entire textures. An allocation or
        // interrupted piece must not permanently block every later piece.
        uint64_t estimate = g_burst.doneMost[kind] > usual ? g_burst.doneMost[kind] : usual;
        return estimate < OF_PREFETCH_LATE_NANOS / 2 ? estimate : OF_PREFETCH_LATE_NANOS / 2;
    }
    return g_burst.doneNanos[kind] / g_burst.done[kind];
}

/* Works out the reads of entry g_readEntry. */
static void prefetchPlan(void) {
    PrefetchSlot *slot = &g_slots[g_readEntry];
    int32_t entry = g_prefetchEntries[g_readEntry];
    g_readSpan = g_readSpanCount = 0;
    g_readDone = 0;
    slot->state = PF_READY;
    if (entry >= 0) {
        int count = SWRenderer_planItem(g_runner->renderer, entry, g_readSpans, OF_PREFETCH_SPANS);
        slot->plan = (int8_t) count;
        g_readSpanCount = count;
    } else {
        uint32_t offset = 0, bytes = 0;
        slot->plan = (int8_t) ofAudioPlanSound(OF_PREFETCH_SOUND_INDEX(entry), &offset, &bytes);
        if (slot->plan == 0 && (slot->sound = malloc(bytes)) != NULL) {
            g_readSpans[0][0] = offset;
            g_readSpans[0][1] = bytes;
            g_readSpanCount = 1;
            slot->bytes = bytes;
            g_aheadBytes += bytes;
        }
    }
    if (g_readSpanCount > 0) slot->state = PF_READING;
}

/* The piece in flight is over: read (`ok`), or not, and then the entry's reads
 * are given up and it is left to its first use. */
static void prefetchPieceDone(bool ok) {
    g_reading = false;
    PrefetchSlot *slot = &g_slots[g_readEntry];
    bool sound = g_prefetchEntries[g_readEntry] < 0;
    if (ok) {
        g_readDone += g_readPiece;
        if (g_readDone < g_readSpans[g_readSpan][1]) return;
        /* The pack holds an item's reads until the item is loaded (or frees one it has no room for). */
        if (!sound && !swrTexturePackStage(g_readSpans[g_readSpan][0], g_readSpans[g_readSpan][1],
                                          (uint16_t *) g_readBuf, g_readEntry)) {
            slot->plan = -3;
            g_aheadBytes -= g_readSpans[g_readSpan][1];
        }
        g_readBuf = NULL;
        g_readDone = 0;
        if (++g_readSpan < g_readSpanCount) return;
    } else {
        if (sound) {
            free(slot->sound);
            slot->sound = NULL;
        } else {
            if (g_readBuf != NULL) g_aheadBytes -= g_readSpans[g_readSpan][1];
            free(g_readBuf);
            g_readBuf = NULL;
        }
        slot->plan = -3;
    }
    slot->state = PF_READY;
    g_readEntry++;
}

/* Starts the next read, if there is one to make and room to read ahead. */
static bool prefetchStartRead(void) {
    uint32_t most = ofBgReadMax();
    if (most == 0) return false;
    while (g_readEntry < g_prefetchCount) {
        PrefetchSlot *slot = &g_slots[g_readEntry];
        if (slot->state == PF_NEW) {
            if (g_readEntry > g_prefetchNext &&
                (g_aheadBytes >= OF_PREFETCH_AHEAD_BYTES || g_readEntry - g_prefetchNext >= OF_PREFETCH_AHEAD_ENTRIES)) return false;
            prefetchPlan();
        }
        if (slot->state != PF_READING) {
            g_readEntry++;
            continue;
        }
        bool sound = g_prefetchEntries[g_readEntry] < 0;
        uint32_t size = g_readSpans[g_readSpan][1];
        if (!sound && g_readDone == 0 && g_readBuf == NULL &&
            swrTexturePackHasStaged(g_readSpans[g_readSpan][0], size, g_readEntry)) {
            if (++g_readSpan == g_readSpanCount) {
                slot->state = PF_READY;
                ++g_readEntry;
            }
            continue;
        }
        if (!sound && g_readBuf == NULL) {
            g_readBuf = malloc(size);
            if (g_readBuf == NULL) {
                prefetchPieceDone(false);
                continue;
            }
            slot->bytes += size;
            g_aheadBytes += size;
        }
        uint32_t want = size - g_readDone < most ? size - g_readDone : most;
        uint32_t at = g_readSpans[g_readSpan][0] + g_readDone;
        uint8_t *dest = (sound ? slot->sound : g_readBuf) + g_readDone;
        if (!ofBgReadStart(sound ? ofAudioPackPath() : swrTexturePackFile(), sound ? at : at + swrTexturePackOffset(), want, dest))
            return false;
        g_readPiece = want;
        g_reading = true;
        return true;
    }
    return false;
}

/* Takes a finished read and starts the next. */
static void prefetchPumpReads(void) {
    if (g_prefetchCount == 0) return;
    int result = ofBgReadPoll();
    if (result == OF_BG_BUSY) return;
    if (g_reading && (result == OF_BG_DONE || result == OF_BG_FAILED)) prefetchPieceDone(result == OF_BG_DONE);
    prefetchStartRead();
}

void ofPrefetchTick(void) {
    if (g_prefetchCount != 0 && !g_uncapped && g_runner != NULL && g_runner->renderer != NULL) prefetchPumpReads();
}

static void prefetchCount(int kind, uint64_t took) {
    ++g_burst.done[kind];
    g_burst.doneNanos[kind] += took;
    if (took > g_burst.doneMost[kind]) g_burst.doneMost[kind] = took;
    g_burst.loadNanos += took;
}

/* Loads entry g_prefetchNext from its reads. */
static void prefetchLoad(void) {
    int index = g_prefetchNext;
    PrefetchSlot *slot = &g_slots[index];
    int32_t entry = g_prefetchEntries[index];
    uint64_t start = nowNanos();
    if (entry >= 0) {
        if (slot->plan >= -1) {
            SwrTexturePackReadTotals before, after;
            swrTexturePackGetReadTotals(&before);
            int result = SWRenderer_prefetchItemStep(g_runner->renderer, entry, &g_prefetchItemWork);
            pocketTakes(start, ofPocketCost(2) * 1000ull);
            if (result == 4) {
                prefetchCount(0, nowNanos() - start);
                return;
            }
            if (result == 0) ++g_burst.loaded;
            else if (result == 1) ++g_burst.present;
            else if (result == 3) ++g_burst.full;
            else ++g_burst.itemsLeft;
            swrTexturePackGetReadTotals(&after);
            g_burst.loadReads += (unsigned) ((after.directReads + after.stdioReads) - (before.directReads + before.stdioReads));
        } else {
            ++g_burst.itemsLeft; /* read at its first draw */
        }
        g_aheadBytes -= swrTexturePackUnstage(index);
    } else if (slot->sound != NULL) {
        int result = ofAudioAdoptSound(OF_PREFETCH_SOUND_INDEX(entry), slot->sound);
        slot->sound = NULL;
        if (result == 0) ++g_burst.sounds;
        else if (result == 1) ++g_burst.soundsThere;
    } else if (slot->plan == 1) {
        ++g_burst.soundsThere;
    } else if (slot->plan == 0 || slot->plan == -3) {
        ++g_burst.soundsLeft; /* read at its first play */
    }
    ++g_prefetchNext;
    if (entry < 0) g_aheadBytes -= slot->bytes;
    slot->bytes = 0;
    prefetchCount(entry < 0, nowNanos() - start);
}

/* Loads the entries whose reads are in, while each is expected to end before
 * `until` or within what is left of this update's allowance past it. */
static void prefetchLoadReady(uint64_t until) {
    uint64_t spareEnd = until > OF_PREFETCH_MARGIN_NANOS ? until - OF_PREFETCH_MARGIN_NANOS : 0;
    while (g_prefetchNext < g_prefetchCount && g_slots[g_prefetchNext].state == PF_READY) {
        uint64_t now = nowNanos();
        uint64_t guess = prefetchGuess(g_prefetchEntries[g_prefetchNext], true);
        bool spare = now + guess <= spareEnd;
        if (!spare && !prefetchNextIsThere()) {
            if (!prefetchMayBeLate(guess)) break;
            g_fightLateAt = g_burst.updates;
        }
        prefetchLoad();
        uint64_t end = nowNanos();
        uint64_t from = now > spareEnd ? now : spareEnd;
        if (end > from) g_lateUsed += end - from;
        prefetchPumpReads(); /* keep the card busy */
    }
}

/* Flowey's art ahead, while each piece is expected to end before `until`. */
static void prefetchAhead(uint64_t until) {
    if (!g_ahead || g_aheadDone) return;
    uint64_t spareEnd = until > OF_PREFETCH_MARGIN_NANOS ? until - OF_PREFETCH_MARGIN_NANOS : 0;
    if (g_prefetchNext >= g_prefetchCount && g_aheadRun.itemsIn == 0) g_aheadRun.itemsIn = g_burst.updates;
    /* An item that can be loaded goes first: what is not in at the room's start is read at a draw. In the
     * fight a copy is made as soon as its picture is in, as the attack it is for may be the next. */
    bool fight = g_prefetchBattle == OF_PREFETCH_FIGHT;
    unsigned patience = fight ? OF_AHEAD_FIGHT_PATIENCE : OF_AHEAD_PATIENCE;
    while (fight || g_prefetchNext >= g_prefetchCount || g_slots[g_prefetchNext].state != PF_READY) {
        unsigned sort = 0;
        unsigned texels = SWRenderer_floweyAheadNext(g_runner->renderer, g_aheadHalves, g_aheadHalfCount, &sort);
        if (texels == 0 || sort >= SWR_FLOWEY_AHEAD_SORTS) {
            /* None now: more once other items are in, if any are to come. */
            g_aheadDone = g_prefetchNext >= g_prefetchCount;
            g_aheadRun.waited = g_burst.updates;
            return;
        }
        uint64_t perKtexel = g_aheadPerKtexel[sort] != 0 ? g_aheadPerKtexel[sort] : OF_AHEAD_GUESS_PER_KTEXEL;
        uint64_t counted = texels > OF_AHEAD_LEAST_TEXELS ? texels : OF_AHEAD_LEAST_TEXELS;
        uint64_t expected = counted * perKtexel / 1024u;
        if (expected > OF_AHEAD_MOST_NANOS) expected = OF_AHEAD_MOST_NANOS;
        uint64_t now = nowNanos();
        bool fits = now + expected <= spareEnd;
        if (!fits && ((fight && g_fightHeavy) || g_burst.updates - g_aheadRun.waited < patience)) return;
        g_aheadRun.forced += !fits;
        g_aheadRun.waited = g_burst.updates;
        SWRenderer_floweyAheadRun(g_runner->renderer, g_aheadHalves, g_aheadHalfCount);
        pocketTakes(now, (uint64_t) texels * ofPocketCost(0));
        uint64_t took = nowNanos() - now;
        /* Up at once, down slowly: the longer ones are what an update has to have room for. */
        uint64_t seen = took * 1024u / counted;
        g_aheadPerKtexel[sort] = seen > perKtexel || g_aheadPerKtexel[sort] == 0 ? seen : (perKtexel * 7u + seen) / 8u;
        ++g_aheadRun.pieces[sort];
        g_aheadRun.nanos[sort] += took;
        if (took > g_aheadRun.most) g_aheadRun.most = took;
        if (g_aheadRun.first == 0) g_aheadRun.first = g_burst.updates;
        g_aheadRun.last = g_burst.updates;
        prefetchPumpReads(); /* keep the card busy */
        if (!fits) return;
    }
}

/* Ends Flowey's art ahead with its burst: kept if his room has started, else dropped. */
static void prefetchAheadEnd(void) {
    if (!g_ahead) return;
    bool keep = false;
#ifdef GAME_UNDERTALE
    const Room *room = g_runner != NULL ? g_runner->currentRoom : NULL;
    keep = room != NULL && room->name != NULL && strcmp(room->name, "room_floweyx") == 0;
#endif
    char left[256] = "";
    if (g_runner != NULL && g_runner->renderer != NULL) {
        SWRenderer_floweyAheadLeft(g_runner->renderer, g_aheadHalves, g_aheadHalfCount, left, sizeof(left));
        SWRenderer_floweyAheadEnd(g_runner->renderer, g_aheadHalves, g_aheadHalfCount, keep);
    }
    unsigned pieces = 0;
    uint64_t nanos = 0;
    for (int i = 0; i < SWR_FLOWEY_AHEAD_SORTS; ++i) {
        pieces += g_aheadRun.pieces[i];
        nanos += g_aheadRun.nanos[i];
    }
    logInfo("Prefetch: Flowey's art made ahead: %u pieces (%s), %u ms, most %u ms; %s\n", pieces, g_aheadDone ? "all" : "not all",
            (unsigned) (nanos / 1000000u), (unsigned) (g_aheadRun.most / 1000000u),
            keep ? "kept for his room" : "dropped, his room not entered");
    if (ofBenchLivePacing()) { /* enough to tell what went wrong from one run */
        unsigned updates = g_burst.updates != 0 ? g_burst.updates : 1;
        logInfo("  ahead: items in at update %u, pieces from %u to %u of %u, %u without room; spare %u ms mean, %u least\n",
                g_aheadRun.itemsIn, g_aheadRun.first, g_aheadRun.last, g_burst.updates, g_aheadRun.forced,
                (unsigned) (g_aheadRun.spareNanos / updates / 1000000u), (unsigned) (g_aheadRun.spareLeast / 1000000u));
        static const char *const names[SWR_FLOWEY_AHEAD_SORTS] = { "backdrop", "copies", "rows", "eye pipes", "stalks" };
        for (int i = 0; i < SWR_FLOWEY_AHEAD_SORTS; ++i)
            logInfo("  ahead: %s %u pieces %u ms\n", names[i], g_aheadRun.pieces[i], (unsigned) (g_aheadRun.nanos[i] / 1000000u));
        logInfo("  ahead: not made: %s\n", left);
    }
    g_ahead = g_aheadDone = false;
}

/* Frees what the burst still holds; entries not loaded are left to their first use. */
static void prefetchDrop(void) {
    SWRenderer_prefetchCancel(&g_prefetchItemWork);
    ofBgReadSettle();
    int result = ofBgReadPoll();
    if (g_reading) prefetchPieceDone(result == OF_BG_DONE);
    for (int i = g_prefetchNext; i < g_prefetchCount; ++i) {
        free(g_slots[i].sound);
        g_slots[i].sound = NULL;
    }
    free(g_readBuf);
    g_readBuf = NULL;
    swrTexturePackUnstage(INT32_MAX);
    g_aheadBytes = 0;
}

static void prefetchEnd(void) {
    prefetchAheadEnd();
    if (g_prefetchCount == 0) return;
    /* The encounter's deadline is real: never drain ready textures here.
     * Unfinished data is dropped; first use retains the ordinary loading path. */
    for (int i = g_prefetchNext; i < g_prefetchCount; ++i) {
        if (g_prefetchEntries[i] >= 0) ++g_burst.itemsLeft;
        else ++g_burst.soundsLeft;
    }
    prefetchDrop();
    uint32_t reads;
    uint64_t readNanos, settleNanos;
    ofBgReadTotals(&reads, &readNanos, &settleNanos);
    g_burst.bgReads = reads - g_burstBgReads;
    g_burst.bgNanos = readNanos - g_burstBgNanos;
    g_burst.settleNanos = settleNanos - g_burstSettleNanos;
    char label[32];
    if (g_prefetchBattle == OF_PREFETCH_WARMUP) snprintf(label, sizeof(label), "common");
    else if (g_prefetchBattle == OF_PREFETCH_ROOM) snprintf(label, sizeof(label), "next room");
    else if (g_prefetchBattle == OF_PREFETCH_ATTACK) snprintf(label, sizeof(label), "attack");
    else if (g_prefetchBattle == OF_PREFETCH_FIGHT) snprintf(label, sizeof(label), "his fight");
    else snprintf(label, sizeof(label), "battle %d", g_prefetchBattle);
    logInfo("Prefetch: %s: %u of %u items loaded (%u there, %u no room, %u not reached), %u reads in the background "
            "(%u ms; others waited %u ms for them) and %u at loading, %u ms of loading, %u ms past update times over %u of %u updates\n",
            label, g_burst.loaded, (unsigned) g_prefetchItemCount, g_burst.present, g_burst.full,
            g_burst.itemsLeft, (unsigned) g_burst.bgReads, (unsigned) (g_burst.bgNanos / 1000000u),
            (unsigned) (g_burst.settleNanos / 1000000u), g_burst.loadReads, (unsigned) (g_burst.loadNanos / 1000000u),
            (unsigned) (g_burst.lateNanos / 1000000u), g_burst.lateUpdates, g_burst.updates);
    if (g_prefetchSoundCount != 0)
        logInfo("Prefetch: %s: %u of %u sounds loaded (%u there, %u not reached)\n", label, g_burst.sounds,
                (unsigned) g_prefetchSoundCount, g_burst.soundsThere, g_burst.soundsLeft);
    ofBenchNotePrefetch(g_burst.loaded, g_burst.full, g_burst.itemsLeft, g_burst.updates, g_burst.bgReads + g_burst.loadReads,
                        g_burst.bgNanos, g_burst.loadNanos);
    g_prefetchCount = g_prefetchNext = g_prefetchItemCount = g_prefetchSoundCount = 0;
}

/* After a state is restored: the encounter it was loading for may be gone. */
static void prefetchAbort(void) {
    prefetchAheadEnd();
    if (g_prefetchCount != 0) prefetchDrop();
    ofBgReadReset();
    g_prefetchCount = g_prefetchNext = g_prefetchItemCount = g_prefetchSoundCount = 0;
    g_prefetchArmed = true;
}

/* Without a frame limit: everything at once, reading as it goes. */
static void prefetchAll(void) {
    SwrTexturePackReadTotals before, after;
    swrTexturePackGetReadTotals(&before);
    while (g_prefetchNext < g_prefetchCount) {
        int32_t entry = g_prefetchEntries[g_prefetchNext++];
        uint64_t start = nowNanos();
        if (entry >= 0) {
            int result = SWRenderer_prefetchItem(g_runner->renderer, (int16_t) entry);
            if (result == 0) ++g_burst.loaded;
            else if (result == 1) ++g_burst.present;
            else if (result == 3) ++g_burst.full;
        } else {
            int result = ofAudioPreloadSound(OF_PREFETCH_SOUND_INDEX(entry));
            if (result == 0) ++g_burst.sounds;
            else if (result == 1) ++g_burst.soundsThere;
        }
        prefetchCount(entry < 0, nowNanos() - start);
    }
    swrTexturePackGetReadTotals(&after);
    g_burst.loadReads += (unsigned) ((after.directReads + after.stdioReads) - (before.directReads + before.stdioReads));
    ++g_burst.updates;
}

/* Hands the items the renderer loaded at a draw since the last call to the
 * benchmark (and, in a battle, to the battle's count). Called before a frame
 * is counted, so a load made while drawing the frame that ends a section is
 * the section's, and once an update for loads made where no frame was
 * counted (a room change). */
static void noteItemLoads(void) {
    if (g_runner == NULL || g_runner->renderer == NULL) return;
    unsigned loads;
    uint64_t loadNanos;
    SWRenderer_takeItemLoads(&loads, &loadNanos);
    if (loads == 0) return;
    ofBenchNoteItemLoads(loads, loadNanos);
    if (ofGame.battleUiActive != NULL && ofGame.battleUiActive(g_runner)) ofBenchNoteBattleLoads(loads, loadNanos);
}

/* Loads and makes ahead what there is time for; in Flowey's fight the copies go first (see prefetchAhead). */
static void prefetchWork(uint64_t until) {
    bool copiesFirst = g_prefetchBattle == OF_PREFETCH_FIGHT;
    if (copiesFirst) prefetchAhead(until);
    prefetchLoadReady(until);
    if (!copiesFirst) prefetchAhead(until);
}

/* While an update waits for its time: loads what has been read, keeps the card
 * busy, and counts how far loading ran past the update's time. */
static uint64_t prefetchWait(uint64_t until) {
    if (g_prefetchCount == 0 || g_runner == NULL || g_runner->renderer == NULL) return 0;
    uint64_t entered = nowNanos();
    pocketTakes(entered, ofPocketCost(3) * 1000000ull); /* the update's own work, before its wait */
    uint64_t start = nowNanos(), workStart = start;
    uint64_t active = 0;
    ++g_burst.updates;
    if (g_ahead) {
        uint64_t now = nowNanos(), spare = until > now ? until - now : 0;
        g_aheadRun.spareNanos += spare;
        if (spare < g_aheadRun.spareLeast) g_aheadRun.spareLeast = spare;
    }
    prefetchPumpReads();
    prefetchWork(until);
    active += nowNanos() - workStart;
    uint64_t waitEnd = until > OF_PREFETCH_MARGIN_NANOS ? until - OF_PREFETCH_MARGIN_NANOS : 0;
    while ((g_prefetchNext < g_prefetchCount || (g_ahead && !g_aheadDone)) && nowNanos() + 1000000u < waitEnd) {
        workStart = nowNanos();
        prefetchPumpReads();
        prefetchWork(until);
        active += nowNanos() - workStart;
        usleep(250);
    }
    uint64_t end = nowNanos();
    uint64_t from = start > until ? start : until;
    if (end > from) {
        g_burst.lateNanos += end - from;
        ++g_burst.lateUpdates;
    }
    return active;
}

/* Once an update, before it runs: starts a burst as an encounter begins, ends
 * it as the battle room starts, and counts the items battles still load at a draw. */
static void prefetchCheck(void) {
    if (g_runner == NULL || g_runner->renderer == NULL) return;
    noteItemLoads();
    if (!prefetchOn()) return;
    int battleId = 0, left = -1;
    int32_t entries[OF_PREFETCH_MAX];
    g_lateUsed = 0;
    g_aheadAsked = false;
    // Until the old burst is settled its read state still refers to its list.
    int count = ofGame.battlePrefetch(g_runner, entries, OF_PREFETCH_MAX, &battleId, &left);
    g_fightHeavy = battleId == OF_PREFETCH_FIGHT && left == 0;
    /* Not asked for any more (his opening left, the burst going on as a warm-up): ended here. */
    if (g_ahead && !g_aheadAsked) prefetchAheadEnd();
    if (g_uncapped && prefetchSpareOnly(battleId)) count = 0;
    if (count == 0) {
        prefetchEnd();
        g_prefetchArmed = true;
        return;
    }
    /* A next room's burst holds the common warm-up after its own items, so
     * the warm-up asked for in that room goes on with it rather than starting
     * over (BsTown5, 2026-11-22: restarting it read the warm-up again in Snowdin
     * Town's first steps, its slowest frame 92.9 -> 154.3 ms). */
    bool sameBurst = battleId == g_prefetchBattle ||
                     (battleId == OF_PREFETCH_WARMUP && g_prefetchBattle == OF_PREFETCH_ROOM);
    if (!g_prefetchArmed && !sameBurst) {
        // The actual encounter takes over from common-asset warming. Keep
        // completed cache entries; cancel private partial/read-ahead work.
        prefetchEnd();
        g_prefetchArmed = true;
    }
    if (!g_prefetchArmed) {
        prefetchPumpReads(); /* a read through the update */
        return;
    }
    g_prefetchArmed = false;
    memset(&g_burst, 0, sizeof(g_burst));
    memset(g_slots, 0, sizeof(g_slots));
    ofBgReadTotals(&g_burstBgReads, &g_burstBgNanos, &g_burstSettleNanos);
    g_prefetchCount = count;
    memcpy(g_prefetchEntries, entries, (size_t) count * sizeof(entries[0]));
    g_prefetchNext = g_readEntry = 0;
    g_fightLateAt = 0;
    g_reading = false;
    g_aheadBytes = 0;
    g_prefetchBattle = battleId;
    g_ahead = g_aheadAsked && (battleId == OF_PREFETCH_ROOM || battleId == OF_PREFETCH_FIGHT);
    g_aheadDone = false;
    memset(&g_aheadRun, 0, sizeof(g_aheadRun));
    g_aheadRun.spareLeast = UINT64_MAX;
    g_prefetchItemCount = g_prefetchSoundCount = 0;
    for (int i = 0; i < count; ++i) {
        if (g_prefetchEntries[i] >= 0) ++g_prefetchItemCount;
        else ++g_prefetchSoundCount;
    }
    if (g_uncapped && !prefetchSpareOnly(battleId)) {
        prefetchAll();
        return;
    }
    swrTexturePackPlanReset();
    prefetchPumpReads();
}

/* Scripted input for repeatable runs (the benchmark, and BS_SCRIPT on
 * desktop):
 *   "300:Z,340:D,341:Z,400:R*90"
 * presses a key on the given frame and releases it two frames later, or
 * after N frames with "*N".
 * Keys: U D L R (arrows), Z X C, E (Enter). */
static void runInputScript(void) {
    int frame = ++g_scriptFrame;
    const char *script = g_inputScript;
    if (g_runner != NULL) {
        for (int i = 0; i < g_jumpCount; i++) {
            if (g_jumps[i].frame != frame) continue;
            if (g_jumps[i].set != NULL) setGlobals(g_jumps[i].set);
            if (g_jumps[i].create != NULL) createObject(g_jumps[i].create);
            if (g_jumps[i].room >= 0) g_runner->pendingRoom = g_jumps[i].room;
        }
    }
#ifdef OF_PC
    /* BS_GOTO="<frame>:<room index>" jumps to a room, to reach a scene without playing up to it. The game's own
     * state is whatever it was, so this only suits rooms that set themselves up. */
    const char *jump = getenv("BS_GOTO");
    if (jump != NULL && g_runner != NULL && frame == atoi(jump) && strchr(jump, ':') != NULL) {
        const char *target = strchr(jump, ':') + 1;
        int room = atoi(target);
        if (*target < '0' || *target > '9') { /* a room's name */
            room = -1;
            for (uint32_t i = 0; i < g_runner->dataWin->room.count; i++)
                if (g_runner->dataWin->room.rooms[i].name != NULL && strcmp(g_runner->dataWin->room.rooms[i].name, target) == 0) room = (int) i;
            if (room < 0) logWarn("BS_GOTO: no room %s\n", target);
        }
        if (room >= 0) g_runner->pendingRoom = room;
    }
    /* BS_SET="<frame>:name=1,other[2]=3" sets numeric globals (or elements of existing global arrays). */
    const char *set = getenv("BS_SET");
    if (set != NULL && g_runner != NULL && frame == atoi(set) && strchr(set, ':') != NULL)
        setGlobals(strchr(set, ':') + 1);
#endif
    if (script == NULL || g_runner == NULL) return;

    for (const char *p = script; *p != '\0';) {
        int at = atoi(p);
        const char *colon = strchr(p, ':');
        if (colon == NULL) break;
        int32_t key = 0;
        switch (colon[1]) {
            case 'U': key = VK_UP; break;
            case 'D': key = VK_DOWN; break;
            case 'L': key = VK_LEFT; break;
            case 'R': key = VK_RIGHT; break;
            case 'E': key = VK_ENTER; break;
            default:  key = colon[1]; break;
        }
        int hold = colon[2] == '*' ? atoi(colon + 3) : 2;
        if (frame == at) RunnerKeyboard_onKeyDown(g_runner->keyboard, key);
        if (frame == at + hold) RunnerKeyboard_onKeyUp(g_runner->keyboard, key);
        const char *comma = strchr(colon, ',');
        if (comma == NULL) break;
        p = comma + 1;
    }
}

/* ===[ The menu ]===
 *
 * Select (pressed and let go on its own) opens it over the paused game; see
 * of_menu.c for how it looks and moves. It holds the debug and performance
 * settings that used to be button chords, so none of them has to be
 * remembered. (The Pocket's own core menu cannot hold them: the hardware
 * gives a core no menu variables of its own. interact.json entries can only
 * write the Analogizer registers and the app id that an instance file sets.)
 * Everything it sets lasts until the core is left, like the chords did. */

static void toggleSpeed(void) {
    setSmoothLowres(!g_smoothLowres);
    g_modeShownUntil = nowNanos() + OF_MODE_SHOWN_NANOS;
    logInfo("Video: %s\n", g_smoothLowres ? "Speed" : "Accuracy");
}

static void toggleScriptTimes(void) {
    /* The report goes to the log, so bring that up with it. */
    bool enable = !scriptProfileOn();
    setScriptProfile(enable);
    if (enable) ofPerfShowLog();
    logInfo("Debug: script times %s\n", enable ? "on, every 2 s" : "off");
}

static const char *onOff(bool on) {
    return on ? "On" : "Off";
}

static bool menuResume(int direction) {
    (void) direction;
    return true;
}

static const char *menuVideoValue(void) {
    return g_smoothLowres ? "Speed" : "Accuracy";
}

static bool menuVideo(int direction) {
    (void) direction;
    toggleSpeed();
    return false;
}

/* Aspect Ratio: 4:3, or 10:9 full screen (320x240 rooms drawn at 320x288,
 * see ofPlatformSetFullScreen). The entry's --full-screen sets the starting
 * value; it takes effect from the next frame drawn. The menu closes, so the
 * change shows at once. */
static const char *menuAspectValue(void) {
    return g_fullScreen ? "10:9" : "4:3";
}

static bool menuAspect(int direction) {
    (void) direction;
    g_fullScreen = !g_fullScreen;
    logInfo("Video: aspect ratio %s\n", g_fullScreen ? "10:9" : "4:3");
    showNotice(g_fullScreen ? "Aspect ratio 10:9" : "Aspect ratio 4:3");
    return true;
}

static const char *menuFrameTimesValue(void) {
    return onOff(ofPerfOverlayOn());
}

static bool menuFrameTimes(int direction) {
    (void) direction;
    ofPerfToggle();
    return false;
}

static const char *menuLogValue(void) {
    return onOff(ofPerfLogOn());
}

static bool menuLog(int direction) {
    (void) direction;
    ofPerfToggleLog();
    return false;
}

static const char *menuScriptTimesValue(void) {
    return onOff(scriptProfileOn());
}

static bool menuScriptTimes(int direction) {
    (void) direction;
    toggleScriptTimes();
    return false;
}

static const char *menuDebugValue(void) {
    return onOff(g_debugMode);
}

static bool menuDebug(int direction) {
    (void) direction;
    setDebugMode(!g_debugMode);
    return false;
}

/* Rows that act on the game press one of Butterscotch's debug keys as the
 * menu closes, the way the chords do. */
static bool pressAfterMenu(int32_t key, const char *notice, const char *what) {
    g_menuKey = key;
    showNotice(notice);
    logInfo("Debug: %s\n", what);
    return true;
}

static bool menuNextRoom(int direction) {
    (void) direction;
    return pressAfterMenu(VK_PAGEUP, "Next room", "next room");
}

static bool menuPreviousRoom(int direction) {
    (void) direction;
    return pressAfterMenu(VK_PAGEDOWN, "Previous room", "previous room");
}

static bool menuUnstick(int direction) {
    (void) direction;
    return pressAfterMenu(VK_F10, "interact = 0", "clear global.interact");
}

static bool g_qrAfterMenu = false; /* "Show log as QR code" was chosen; runMenu shows it once the menu closes */

static bool menuShowLogQr(int direction) {
    (void) direction;
    g_qrAfterMenu = true;
    return true;
}

static bool menuSaveLog(int direction) {
    (void) direction;
    bool saved = ofLogDump();
    showNotice(saved ? "Log saved" : "Log not saved");
    logInfo("Debug: log %s\n", saved ? "written to the spare save slot; quit from the Analogue menu to keep it" : "could not be written");
    return true;
}

static const char *const g_audioModeNames[OF_AUDIO_MODE_COUNT] = { "Normal", "Disabled", "Music only", "Sound only" };

static void setAudioMode(OfAudioMode mode) {
    ofAudioSetMode(mode);
    logInfo("Debug: audio mode %s%s\n", g_audioModeNames[mode],
            mode == OF_AUDIO_DISABLED ? "" : "; what was playing unheard is rough until it next starts");
}

static const char *menuAudioValue(void) {
    return g_audioModeNames[ofAudioMode()];
}

static bool menuAudio(int direction) {
    int step = direction < 0 ? OF_AUDIO_MODE_COUNT - 1 : 1;
    setAudioMode((OfAudioMode) (((int) ofAudioMode() + step) % OF_AUDIO_MODE_COUNT));
    return false;
}

static const char *menuSnapshotValue(void) {
    return ofSavestateReason(g_runner) ? "Unavailable" : "Ready in game";
}
static bool menuSnapshotReason(int direction) {
    (void)direction;
    const char *why = ofSavestateReason(g_runner);
    showNotice(why ? why : "Use Pocket controls to save");
    return true;
}

static const OfMenuRow g_debugRows[] = {
    { "Save log to SD card", NULL, menuSaveLog, NULL,
      "Writes the debug log. Quit through the Analogue menu to keep it." },
    { "Show log as QR code", NULL, menuShowLogQr, NULL,
      "Shows the last report, or the log's end, as QR codes to photograph." },
    { "Save-state status", menuSnapshotValue, menuSnapshotReason, NULL,
      "Checks this scene. Use Pocket controls to save or load a Memory." },
    { "Audio mode", menuAudioValue, menuAudio, NULL,
      "Isolates music or effects to diagnose audio problems." },
    { "Show frame times", menuFrameTimesValue, menuFrameTimes, NULL,
      "Shows frame times and skipped frames over the game." },
    { "Show log overlay", menuLogValue, menuLog, NULL,
      "Shows recent debug messages over the game." },
    { "Show script times in log", menuScriptTimesValue, menuScriptTimes, NULL,
      "Profiles slow scripts in the log. Adds some overhead." },
    { "Enable debug buttons", menuDebugValue, menuDebug, NULL,
      "Enables R for logs and Select chords for debug actions." },
    { "Next room", NULL, menuNextRoom, NULL,
      "Warps forward one room. May disrupt game progress." },
    { "Previous room", NULL, menuPreviousRoom, NULL,
      "Warps back one room. May disrupt game progress." },
    { "Clear interact", NULL, menuUnstick, NULL,
      "Resets the interaction flag to debug a stuck cutscene." },
};

static const OfMenuPage g_debugPage = { "DEBUG", g_debugRows, (int) (sizeof(g_debugRows) / sizeof(g_debugRows[0])) };

static const OfMenuRow g_menuRows[] = {
    { "Resume", NULL, menuResume, NULL,
      "Closes this menu and returns to the game." },
    { "Performance Mode", menuVideoValue, menuVideo, NULL,
      "Speed favors frame rate. Accuracy preserves visual detail." },
    { "Aspect Ratio", menuAspectValue, menuAspect, NULL,
      "10:9 fills the screen in most rooms. 4:3 keeps the original framing." },
    { "Debug", NULL, NULL, &g_debugPage,
      "Opens logs, performance tools and troubleshooting actions." },
};

#ifdef OF_PC
static bool g_menuDump = false;
#endif
static uint8_t *g_menuShownIn = NULL; /* the display buffer the menu last showed a picture in */

static void menuPresent(const uint16_t *fb) {
    uint8_t *dst = of_video_surface();
    g_menuShownIn = dst;
    size_t rowBytes = (size_t) g_nextW * sizeof(uint16_t);
    for (int y = 0; y < g_nextH; y++) memcpy(dst + (size_t) y * (size_t) g_modeStride, fb + (size_t) y * (size_t) g_nextW, rowBytes);
#ifdef OF_PC
    if (g_menuDump) {
        const char *path = getenv("BS_DUMP_PATH");
        writePictureTo(path != NULL ? path : "frame.ppm", fb, g_nextW, g_nextH);
    }
    static int noFlip = -1;
    if (noFlip < 0) noFlip = getenv("BS_NOFLIP") != NULL;
    if (noFlip) return;
#endif
    of_video_flip();
}

static void menuIdle(void) {
    platformBusyTick();
    ofSavestateMenuPoll();
}
/* Most pages of the log's end: more is too many photos to take. */
#define OF_LOG_QR_END_PAGES 4
/* Room kept in front of the log text for the cut note. */
#define OF_LOG_QR_NOTE_ROOM 64

/* Text the QR screen pages through: the last report whole, else the end of
 * the log, as much of it as OF_LOG_QR_END_PAGES codes hold. A cut log end
 * starts with a line saying so; `all` needs OF_LOG_QR_NOTE_ROOM writable
 * bytes in front of it for that line. */
static int logQrPages(char *all, size_t len, bool keepEnd, int width, int height, const char **text,
                      size_t *starts) {
    *text = all;
    int maxPages = keepEnd ? OF_LOG_QR_END_PAGES : OF_QR_MAX_PAGES;
    int pages = of_qr_paginate(all, len, width, height, starts, maxPages);
    if (!keepEnd || pages <= 0 || starts[pages] >= len) return pages;
    /* Too long for every page: keep the end instead, from a line start,
     * further in each try until it fits with the note. */
    size_t fits = starts[pages] - starts[0];
    for (int tries = 0; tries < 8; tries++) {
        size_t from = len - fits + fits / 16 * (size_t) tries;
        while (from < len && all[from - 1] != '\n') from++;
        char note[OF_LOG_QR_NOTE_ROOM];
        int n = snprintf(note, sizeof(note), "(log cut: its first %lu bytes are left out)\n", (unsigned long) from);
        if (n < 0 || n >= (int) sizeof(note)) return 0;
        char *start = all + from - n; /* over the bytes left out, or the room in front */
        memcpy(start, note, (size_t) n);
        *text = start;
        size_t textLen = len - from + (size_t) n;
        pages = of_qr_paginate(start, textLen, width, height, starts, maxPages);
        if (pages > 0 && starts[pages] >= textLen) break;
    }
    return pages;
}

/* "Show log as QR code": the codes one page at a time over a white screen,
 * at 640x480 where the core has it. Left/right turn the page; any other
 * button goes back to the game. tools/pq1-decode.py joins the photos. */
static void showLogQrScreen(void) {
    int gameW = g_nextW, gameH = g_nextH;
    uint16_t *gameFb = g_nextFb;
    size_t gameBytes = (size_t) gameW * (size_t) gameH * sizeof(uint16_t);
    uint16_t *game = (uint16_t *) malloc(gameBytes);
    if (game == NULL) {
        logWarn("QR code: no memory for it\n");
        return;
    }
    /* The game's picture, to put back: the menu left it in the buffer it showed last. */
    if (g_menuShownIn != NULL && g_modeStride == gameW * (int) sizeof(uint16_t)) memcpy(game, g_menuShownIn, gameBytes);
    else memcpy(game, g_nextFb, gameBytes);

    int width = OF_HIRES_W, height = OF_HIRES_H;
    if (!g_hiresAvailable || !useLogMode(width, height)) {
        width = OF_SCREEN_W;
        height = OF_SCREEN_H;
        if (!useLogMode(width, height)) width = 0;
    }
    if (width > 0) {
        g_nextW = width;
        g_nextH = height;
        int labelScale = ofFontScale(width);
        int qrTop = ofFontLineHeight(labelScale) + 4 * labelScale;
        static of_qr_t qr;
        static size_t starts[OF_QR_MAX_PAGES + 1];
        /* Paging takes a few seconds on the Pocket: say so over a white
         * screen first, instead of showing the new mode's stale buffer. */
        {
            uint16_t *fb = (uint16_t *) (void *) of_video_surface();
            g_nextFb = fb;
            swrFramebufferTouched();
            for (int i = 0; i < width * height; i++) fb[i] = 0x7FFF;
            ofPerfDrawMode(fb, width, height, "Making the QR codes...");
            of_video_flip();
        }
        /* A copy: a line logged from here on can move the log's history. */
        size_t logLen = 0;
        bool keepEnd = false;
        const char *logText = ofLogQrText(&logLen, &keepEnd);
        char *copy = (char *) malloc(OF_LOG_QR_NOTE_ROOM + logLen + 1);
        const char *text = NULL;
        int pages = 0;
        if (copy != NULL) {
            memcpy(copy + OF_LOG_QR_NOTE_ROOM, logText, logLen);
            copy[OF_LOG_QR_NOTE_ROOM + logLen] = '\0';
            pages = logQrPages(copy + OF_LOG_QR_NOTE_ROOM, logLen, keepEnd, width, height - qrTop, &text, starts);
        }
        logInfo("QR code: %d page%s\n", pages, pages == 1 ? "" : "s");
        menuIdle(); /* a Memory request made while paging */
        int page = 0, made = -1;
#ifdef OF_PC
        const char *wantPage = getenv("BS_QR_PAGE");
        if (wantPage != NULL && pages > 0) page = ((atoi(wantPage) % pages) + pages) % pages;
#endif
        for (bool open = pages > 0; open;) {
            if (made != page) {
                made = page;
                if (!of_qr_make_page(&qr, text, starts, page, pages, width, height - qrTop)) {
                    ofLogPrint("QR code: could not be made\n");
                    break;
                }
            }
            uint16_t *fb = (uint16_t *) (void *) of_video_surface();
            /* g_nextFb and g_nextW/H stay a pair: a refused Memory request
             * (menuIdle) draws its notice over the frame they name. */
            g_nextFb = fb;
            swrFramebufferTouched();
            for (int i = 0; i < qrTop * width; i++) fb[i] = 0x7FFF;
            of_qr_draw16(&qr, fb + qrTop * width, width, height - qrTop, width, 0x0000, 0x7FFF);
            char label[64];
            if (pages > 1) snprintf(label, sizeof(label), "Page %d/%d. Left/right: page. Other: back", page + 1, pages);
            else snprintf(label, sizeof(label), "Any button: back");
            ofPerfDrawMode(fb, width, height, label);
#ifdef OF_PC
            if (g_menuDump) {
                const char *path = getenv("BS_DUMP_PATH");
                writePictureTo(path != NULL ? path : "frame.ppm", fb, width, height);
                exit(0);
            }
#endif
            of_video_flip();
            for (;;) {
                menuIdle();
                usleep(16000);
                of_input_poll();
                if (of_btn_pressed(OF_BTN_LEFT)) page = (page + pages - 1) % pages;
                else if (of_btn_pressed(OF_BTN_RIGHT)) page = (page + 1) % pages;
                else if (of_btn_pressed(0xFFFF)) open = false;
                else continue;
                break;
            }
        }
        free(copy);
    }

    g_nextFb = gameFb;
    g_nextW = gameW;
    g_nextH = gameH;
    matchVideoMode(gameW, gameH);
    if (g_modeW == gameW && g_modeH == gameH) menuPresent(game);
    g_modeChangedAt = 0; /* shown already; the time until the game goes on is not its first frame's */
    swrFramebufferTouched();
    free(game);
}

static void runMenu(void) {
    /* Over the picture last shown, at the size it was shown. */
    if (g_nextFb == NULL || !g_showingFramebuffer || g_nextW != g_modeW || g_nextH != g_modeH) return;
    static const OfMenu menu = {
        { "BUTTERSCOTCH", g_menuRows, (int) (sizeof(g_menuRows) / sizeof(g_menuRows[0])) }, menuPresent, menuIdle,
    };
    AudioSystem *audio = g_runner->audioSystem;
    bool wasPaused = g_runner->paused;
    if (!wasPaused) audio->vtable->pauseAll(audio);
    logInfo("Menu\n");
    if (!ofMenuRun(&menu, g_nextFb, g_nextW, g_nextH)) logWarn("Menu: no memory for it\n");
    swrFramebufferTouched(); /* the menu drew into the display's buffers */
    if (g_qrAfterMenu) {
        g_qrAfterMenu = false;
        showLogQrScreen();
    }
    /* The menu drew into the display's buffers, which can include the one
     * the last frame was drawn in; the game's picture is now in the buffer it
     * showed last. A paused game shows that one again (the log screen too). */
    if (g_menuShownIn != NULL && g_modeStride == g_nextW * (int) sizeof(uint16_t)) g_nextFb = (uint16_t *) (void *) g_menuShownIn;
    if (!wasPaused) audio->vtable->resumeAll(audio);
    /* The time the menu was up is not a slow frame to report or catch up on. */
    ofPerfRestartClock();
    g_menuClosed = true;
}

/* Returns true when the app should quit; a Pocket core never does. */
bool platformHandleEvents(void) {
    ofPerfPhase(OF_PHASE_STEP);
    chooseTrig();
    ofFocusInput(g_runner,g_scriptFrame+1);
    of_input_poll();

    /* A Pocket menu can hide the game longer than a timed toast lasts.
     * Keep rejection visible until a fresh game-button press. */
    if (g_snapshotNotice) for (size_t i = 0; i < OF_GAME_BUTTON_COUNT; i++) {
        if (of_btn_pressed(g_gameButtons[i])) {
            g_snapshotNotice = false; g_noticeUntil = 0; break;
        }
    }

    static bool chordUsed = false;
    static int32_t keyToRelease = 0;
    if (g_debugRequested) {
        g_debugRequested = false;
        setDebugMode(true);
    }
    if (of_btn_pressed(OF_BTN_SELECT)) chordUsed = false;
    /* Select on its own, let go: the menu. */
    bool openMenu = of_btn_released(OF_BTN_SELECT) && !chordUsed;
#ifdef OF_PC
    /* BS_MENU="<frame>[:<buttons>]" opens the menu on that frame and presses the buttons in it, one a frame
     * (U D L R, A B); with BS_DUMP_PATH the menu as the buttons leave it is written there and the run ends. */
    static int menuFrame = 0;
    const char *menuAt = getenv("BS_MENU");
    if (menuAt != NULL && ++menuFrame == atoi(menuAt)) {
        openMenu = true;
        const char *colon = strchr(menuAt, ':');
        ofMenuScript(colon != NULL ? colon + 1 : "");
        g_menuDump = getenv("BS_DUMP_PATH") != NULL;
    }
#endif
    /* Frame stepping is the one hotkey the runner itself gates on this. */
    if (g_runner != NULL) g_runner->debugMode = g_debugMode;
    if (g_runner != NULL && keyToRelease != 0) {
        RunnerKeyboard_onKeyUp(g_runner->keyboard, keyToRelease);
        keyToRelease = 0;
    }
    bool chording = g_debugMode && of_btn(OF_BTN_SELECT);
    if (g_debugMode && of_btn_pressed(OF_BTN_R1)) ofPerfToggleLog();
    runInputScript();
    prefetchCheck();
    decideFrameSkip();
    if (g_runner == NULL) return false;
    if (g_profileRequested) {
        g_profileRequested = false;
        setScriptProfile(true);
    }

    if (openMenu) {
        runMenu();
#ifdef OF_PC
        if (g_menuDump) exit(0);
#endif
        /* What was pressed in the menu is not for the game. */
        of_input_poll();
        chording = false;
        if (g_menuKey != 0) {
            RunnerKeyboard_onKeyDown(g_runner->keyboard, g_menuKey);
            keyToRelease = g_menuKey;
            g_menuKey = 0;
        }
        g_runner->debugMode = g_debugMode;
    }

    if (chording && of_btn_pressed(OF_BTN_X)) {
        toggleScriptTimes();
        chordUsed = true;
        showNotice(scriptProfileOn() ? "Script times on" : "Script times off");
    }
    if (chording && of_btn_pressed(OF_BTN_DOWN)) {
        /* Off, or back to everything from whichever mode the menu left. */
        bool mute = ofAudioMode() == OF_AUDIO_NORMAL;
        setAudioMode(mute ? OF_AUDIO_DISABLED : OF_AUDIO_NORMAL);
        chordUsed = true;
        showNotice(mute ? "Sound off" : "Sound on");
    }
    if (chording && of_btn_pressed(OF_BTN_Y)) {
        bool saved = ofLogDump();
        chordUsed = true;
        showNotice(saved ? "Log saved" : "Log not saved");
        logInfo("Debug: log %s\n", saved ? "written to the spare save slot; quit from the Analogue menu to keep it" : "could not be written");
    }
    if (chording) {
        /* One hotkey per frame; it is released on the next. */
        for (size_t i = 0; i < OF_DEBUG_CHORD_COUNT && keyToRelease == 0; i++) {
            if (!of_btn_pressed(g_debugChords[i].button)) continue;
            RunnerKeyboard_onKeyDown(g_runner->keyboard, g_debugChords[i].key);
            keyToRelease = g_debugChords[i].key;
            chordUsed = true;
            if (g_debugChords[i].notice != NULL) showNotice(g_debugChords[i].notice);
            if (g_debugChords[i].key == 'O' && !g_runner->paused) showNotice("Pause first: " OF_ICON_SELECT " + " OF_ICON_START);
            logInfo("Debug: %s\n", g_debugChords[i].what);
        }
    }

    uint32_t buttons = 0;
    for (size_t i = 0; i < OF_GAME_BUTTON_COUNT; i++)
        if (of_btn(g_gameButtons[i])) buttons |= g_gameButtons[i];
#ifdef OF_PC
    buttons |= ofGamepadScriptButtons(getenv("BS_PAD"), g_scriptFrame);
#endif
    /* A menu-closing button must be released before it reaches gameplay.
     * Undertale derives its own presses from held joystick state. */
    buttons = ofGamepadFilterButtons(&g_blockedGameButtons, buttons, chording || openMenu);
    ofGamepadPoll(g_runner->gamepads, buttons, openMenu);
    if (g_sleepTest) {
        int32_t pendingBefore = g_runner->pendingRoom;
        g_sleepTestLabel = ofGame.sleepTest(g_runner);
        if (g_runner->pendingRoom != pendingBefore) {
            /* Consume the checkpoint's input, including Start's confirm
             * alias, until release rather than carrying it into the scene. */
            g_blockedGameButtons |= buttons;
            ofGamepadPoll(g_runner->gamepads, 0, true);
        }
    }
    return false;
}

void platformSleepUntil(uint64_t time) {
    if (g_uncapped) return;
    uint64_t start = nowNanos();
    if (!g_smoothLowres || g_menuClosed) {
        g_menuClosed = false;
        g_debtNanos = 0;
    } else if (start > time) {
        g_debtNanos += start - time;
        if (g_debtNanos > g_debtCap) g_debtNanos = g_debtCap;
    } else {
        uint64_t paid = time - start < g_debtNanos ? time - start : g_debtNanos;
        time -= paid;
        g_debtNanos -= paid;
    }
    /* Up to the time it is to sleep until, less any catching up. */
    uint64_t prefetchNanos = prefetchWait(time);
    int64_t remaining = (int64_t) time - (int64_t) nowNanos();
    if (remaining > OF_SLEEP_MARGIN_NANOS + 1000000)
        usleep((useconds_t) ((remaining - OF_SLEEP_MARGIN_NANOS) / 1000));
    while (nowNanos() < time) {
    }
    uint64_t end = nowNanos();
    /* Coming back late is lost time like any other, to be made up the same way. */
    if (g_smoothLowres && end > time && start <= time) {
        g_debtNanos += end - time;
        if (g_debtNanos > g_debtCap) g_debtNanos = g_debtCap;
    }
    uint64_t elapsed = end - start;
    ofPerfAddSleep(elapsed > prefetchNanos ? elapsed - prefetchNanos : 0);
    ofBenchPacedFrame(g_runner, g_scriptFrame, start, end);
}

void ofPlatformSnapshotNotice(const char *text) {
    showNotice(text);
    g_snapshotNotice = true; g_noticeUntil = UINT64_MAX;
    if (!g_nextFb || g_nextW <= 0 || g_nextH <= 0 || !g_showingFramebuffer ||
        g_nextW != g_modeW || g_nextH != g_modeH) return;
    drawSnapshotNotice(g_nextFb, g_nextW, g_nextH);
    swrFramebufferTouched();
    uint8_t *surface = of_video_surface();
    if ((uint8_t *)g_nextFb != surface) {
        for (int y = 0; y < g_nextH; y++)
            memcpy(surface + (size_t)y * (size_t)g_modeStride, g_nextFb + (size_t)y * (size_t)g_nextW,
                   (size_t)g_nextW * sizeof(uint16_t));
    }
    of_video_flip();
}

void ofPlatformSnapshotGet(uint32_t values[3]) {
    values[0] = (uint32_t)g_scriptFrame;
#ifdef OF_PC
    values[1] = (uint32_t)g_dumpFrame;
#else
    values[1] = 0;
#endif
    values[2] = (g_smoothLowres ? 1u : 0u) | (g_fullScreen ? 2u : 0u);
}

void ofPlatformSnapshotResumed(Runner *runner, const uint32_t values[3]) {
    prefetchAbort();
    g_snapshotNotice = false; g_noticeUntil = 0;
    /* The battle on screen may not be the one the size was chosen for. */
    g_wasBattle = false;
    g_scriptFrame = (int)values[0];
    setSmoothLowres((values[2] & 1u) != 0);
    g_fullScreen = (values[2] & 2u) != 0;
#ifdef OF_PC
    g_dumpFrame = (int)values[1];
    (void)runner;
#else
    /* The device's input edge history is new on wake; a key held in the old
     * state must not remain stuck waiting for a release that will never come. */
    memset(runner->keyboard->keyDown, 0, sizeof(runner->keyboard->keyDown));
    memset(runner->keyboard->keyPressed, 0, sizeof(runner->keyboard->keyPressed));
    memset(runner->keyboard->keyReleased, 0, sizeof(runner->keyboard->keyReleased));
    of_input_poll();
    uint32_t buttons = 0;
    for (size_t i = 0; i < OF_GAME_BUTTON_COUNT; i++)
        if (of_btn(g_gameButtons[i])) buttons |= g_gameButtons[i];
    g_blockedGameButtons = 0;
    ofGamepadPoll(runner->gamepads, buttons, true);
#endif
    /* The display buffers need not hold what was drawn in them before. */
    swrFramebufferTouched();
    /* Old presentation timing must not cause frame skips after restore. */
    g_debtNanos = 0; g_skipThisFrame = false;
    ofPerfRestartClock();
}
