/* The loading screen's progress bar and failure screen (src/openfpga/platform/of_loading.c).
 *
 * Replays an Undertale load as the Pocket logged it (2026-11-06, rc.25) against a data file with the same chunk
 * table, and checks that the bar only grows, follows the clock closely, and fills at the first room. Then checks
 * what the failure screen says for each kind of failure. With OF_LOADING_PREVIEW_DIR set it also writes the
 * screens as PNG files there (the text in the OS terminal font, as on the device before data.win has loaded). */
#define OF_PC 1
#define OF_GAME_NAME "undertale"
#define OF_LOG_SLOT_FILE "undertale_1.sav"
#include "../src/openfpga/platform/of_loading.c"
#include "../src/openfpga/platform/debug_font.c"
#include "qrcodegen/qrcodegen_impl.h" /* the SDK's copy */
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include <assert.h>
#include <stdlib.h>

const OfGame ofGame = { .title = "Undertale", .dataFiles = "data.win, textures.bin and music.bin" };

static bool g_console = true;
void ofLogSetConsole(bool enabled) { g_console = enabled; }
static const char *g_lastError = "";
const char *ofLogLastError(void) { return g_lastError; }
void ofLogPrint(const char *format, ...) { (void) format; }

/* With g_fontFails set, asking for the game's font fails the way a texture
 * load that runs out of memory would: a new error, and the app halting again. */
static bool g_fontFails = false;
void ofLoadingFail(const char *why, bool logSaved);
bool ofFontReady(void) {
    if (g_fontFails) {
        g_fontFails = false;
        g_lastError = "FATAL: calloc(262144) failed at src/sw/sw_texture_lru.c:120";
        ofLoadingFail("abort() called (see message above)", false);
    }
    return false;
}
/* ofFontDraw before the game's font is ready: of_perf.c's 6x12 fallback, copied. */
int ofFontLineHeight(int scale) { (void) scale; return OF_LOG_CELL_H; }
int ofFontWidth(const char *text, int scale) { (void) scale; return (int) strlen(text) * OF_LOG_CELL_W; }
int ofFontDraw(uint16_t *fb, int width, int height, int x, int y, const char *text, uint16_t color, int scale) {
    (void) scale;
    for (; *text != '\0'; text++, x += OF_LOG_CELL_W) {
        char c = *text;
        if (c < DEBUGFONT_FIRST_CP || c > DEBUGFONT_LAST_CP) continue;
        const DebugFontGlyphEntry *glyph = &debugFontGlyphs[c - DEBUGFONT_FIRST_CP];
        for (int gy = 0; gy < glyph->h; gy += 3)
            for (int gx = 0; gx < glyph->w; gx += 3) {
                int sum = 0;
                for (int sy = 0; sy < 3 && gy + sy < glyph->h; sy++)
                    for (int sx = 0; sx < 3 && gx + sx < glyph->w; sx++)
                        sum += debugFontPixels[(glyph->y + gy + sy) * DEBUGFONT_ATLAS_W + glyph->x + gx + sx];
                if (sum < 80 * 9) continue;
                int px = x + (glyph->xoffset + gx) / 3, py = y + (glyph->yoffset + gy) / 3;
                if (px >= 0 && px < width && py >= 0 && py < height) fb[py * width + px] = color;
            }
    }
    return x;
}

static uint16_t g_fb[OF_LOADING_WIDTH * OF_LOADING_TALL_HEIGHT];
static int g_flips = 0;
static int g_height = OF_LOADING_HEIGHT; /* the surface's height: OF_LOADING_TALL_HEIGHT in 10:9 full screen */
uint16_t *ofPlatformLoadingSurface(bool *fresh, int *height) {
    *fresh = g_flips == 0;
    *height = g_height;
    return g_fb;
}
void ofPlatformLoadingFlip(void) { g_flips++; }

static void preview(const char *name) {
    const char *dir = getenv("OF_LOADING_PREVIEW_DIR");
    if (dir == NULL) return;
    static uint8_t rgb[OF_LOADING_WIDTH * OF_LOADING_TALL_HEIGHT * 3];
    for (int i = 0; i < OF_LOADING_WIDTH * g_height; i++) {
        uint16_t p = g_fb[i];
        rgb[i * 3] = (uint8_t) (((p >> 10) & 31) * 255 / 31);
        rgb[i * 3 + 1] = (uint8_t) (((p >> 5) & 31) * 255 / 31);
        rgb[i * 3 + 2] = (uint8_t) ((p & 31) * 255 / 31);
    }
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.png", dir, name);
    assert(stbi_write_png(path, OF_LOADING_WIDTH, g_height, 3, rgb, OF_LOADING_WIDTH * 3));
}

/* Undertale's chunks (KB) and when the Pocket started each, in seconds. */
static const struct { const char *name; uint32_t kb; double at; } g_chunks[] = {
    { "GEN8", 1, 2.95 }, { "OPTN", 0, 2.96 }, { "LANG", 0, 2.96 }, { "EXTN", 0, 2.97 }, { "SOND", 17, 2.97 },
    { "AGRP", 0, 2.98 }, { "SPRT", 1930, 2.99 }, { "BGND", 5, 4.88 }, { "PATH", 3, 4.91 }, { "SCPT", 2, 4.92 },
    { "GLOB", 0, 4.93 }, { "SHDR", 0, 4.93 }, { "FONT", 145, 4.93 }, { "TMLN", 0, 5.15 }, { "OBJT", 731, 5.16 },
    { "ROOM", 4401, 6.11 }, { "DAFL", 0, 9.88 }, { "TPAG", 166, 9.88 }, { "CODE", 5141, 10.16 },
    { "VARI", 213, 14.93 }, { "FUNC", 108, 15.16 }, { "STRG", 2791, 15.34 }, { "TXTR", 12423, 15.47 },
    { "AUDO", 33398, 15.73 },
};
#define CHUNKS (int) (sizeof(g_chunks) / sizeof(g_chunks[0]))
/* After the data file: the line, and when it was logged. */
static const struct { const char *format, *text; double at; } g_after[] = {
    { "Loaded \"%s\"", "Loaded \"UNDERTALE\"", 15.75 },
    { "VM: Initialized with %u functions mapped\n", "VM: Initialized with 6509 functions mapped\n", 16.48 },
    { "SWRenderer initialized.\n", "SWRenderer initialized.\n", 16.83 },
    { "Audio: pack with %u tracks.\n", "Audio: pack with 443 tracks.\n", 16.94 },
    { "Buttons: attack prompt %s\n", "Buttons: attack prompt installed\n", 17.14 },
    { "Runner: built without physics support\n", "Runner: built without physics support\n", 17.80 },
    { "Runner: Room loaded: %s\n", "Runner: Room loaded: room_start\n", 19.51 },
};
#define LOAD_SECONDS 19.51

static void makeDataWin(const char *path) {
    FILE *f = fopen(path, "wb");
    assert(f != NULL);
    uint32_t form = 0;
    for (int i = 0; i < CHUNKS; i++) form += 8 + g_chunks[i].kb * 1024u;
    fwrite("FORM", 1, 4, f);
    fwrite(&form, 4, 1, f); /* little-endian hosts only, as the device */
    long at = 8;
    for (int i = 0; i < CHUNKS; i++) {
        uint32_t length = g_chunks[i].kb * 1024u;
        fseek(f, at, SEEK_SET);
        fwrite(g_chunks[i].name, 1, 4, f);
        fwrite(&length, 4, 1, f);
        at += 8 + (long) length;
    }
    fclose(f);
}

static int g_last = 0;
static double g_worst = 0; /* furthest the bar strays from the clock, in thousandths */
static void check(double at) {
    int now = ofLoadingPermille();
    assert(now >= g_last);
    g_last = now;
    double off = now - at / LOAD_SECONDS * 1000.0;
    if (off < 0) off = -off;
    if (off > g_worst) g_worst = off;
}

/* `count` reads spread over the stage that ends at `end`, checked as they go. */
static void ticks(int count, double start, double end) {
    for (int i = 1; i <= count; i++) {
        ofLoadingTick();
        check(start + (end - start) * i / count);
    }
}

static void testLoad(void) {
    const char *path = "of_loading_test.win";
    makeDataWin(path);
    ofLoadingBegin();
    assert(ofLoadingActive() && !g_console && g_flips == 1);
    ofLoadingPlan(path);
    remove(path);

    ticks((int) (2791 / 64), 0.0, g_chunks[0].at); /* the strings, read before the first chunk */
    for (int i = 0; i < CHUNKS; i++) {
        char text[64];
        snprintf(text, sizeof(text), "DataWin: %s, %u KB\n", g_chunks[i].name, g_chunks[i].kb);
        ofLoadingNote("DataWin: %.4s, %u KB%s\n", text);
        check(g_chunks[i].at);
        double end = i + 1 < CHUNKS ? g_chunks[i + 1].at : g_after[0].at;
        uint32_t read = strcmp(g_chunks[i].name, "TXTR") == 0 ? 256 : strcmp(g_chunks[i].name, "AUDO") == 0 ? 0
                      : strcmp(g_chunks[i].name, "STRG") == 0 ? 0 : g_chunks[i].kb;
        ticks((int) ((read + 63) / 64), g_chunks[i].at, end);
    }
    int beforeAfter = ofLoadingPermille();
    for (size_t i = 0; i < sizeof(g_after) / sizeof(g_after[0]); i++) {
        ofLoadingNote(g_after[i].format, g_after[i].text);
        check(g_after[i].at);
    }
    assert(beforeAfter > 700 && beforeAfter < 850);
    assert(ofLoadingPermille() == 1000);
    printf("loading bar: %d flips, at most %.0f thousandths off the clock\n", g_flips, g_worst);
    assert(g_worst < 120);
    assert(g_flips < 300);

    ofLoadingEnd();
    assert(!ofLoadingActive() && g_console);
}

/* Without a plan (a data file it couldn't read ahead), the reads still move the bar, short of the data file's end. */
static void testNoPlan(void) {
    ofLoadingBegin();
    assert(ofLoadingPermille() == 0);
    ofLoadingPlan("of_loading_test_missing.win");
    for (int i = 0; i < 200; i++) {
        ofLoadingTick();
        if (i % 20 == 0) ofLoadingNote("DataWin: %.4s, %u KB%s\n", "DataWin: CODE, 5141 KB\n");
    }
    int during = ofLoadingPermille();
    assert(during > 100 && during < 800);
    ofLoadingNote("Loaded \"%s\"", "Loaded \"UNDERTALE\"");
    assert(ofLoadingPermille() == 800);
    ofLoadingEnd();
}

/* A line that ends in spaces past the right edge stops at the end of the text. */
static void testWrapTrailingSpace(void) {
    int line = lineHeight();
    assert(drawWrapped(NULL, 0, 0, 0, 0, 3 * 8, "abc ", 0) == line);
    assert(drawWrapped(NULL, 0, 0, 0, 0, 3 * 8, "abc   ", 0) == line);
    assert(drawWrapped(NULL, 0, 0, 0, 0, 3 * 8, "abc def ", 0) == 2 * line);
}

static void testDescribe(void) {
    OfLoadError e;
    ofLoadingDescribe(&e, "Undertale", "data.win, textures.bin and music.bin", "Cannot open data.win", "app exited",
                      false, NULL);
    /* It names the tools that build the files, not files to go and copy, and links the guide. */
    assert(strstr(e.reason, "aren't on the SD card") && strstr(e.hint, "Pocket Sync") && strstr(e.hint, "prepare-data"));
    assert(strcmp(e.detail, "Cannot open data.win") == 0 && strcmp(e.qr, OF_INSTALL_GUIDE_URL) == 0);
    ofLoadingDescribe(&e, "Undertale", "x", "FATAL: malloc(4507012) failed at src/data_win.c:3290", "abort() called", false, NULL);
    assert(strstr(e.reason, "memory") && e.hint == NULL && e.qr == NULL);
    ofLoadingDescribe(&e, "Undertale", "x", "DataWin: short read on chunk CODE (expected 5264384, got 0)", "app exited",
                      false, NULL);
    assert(strstr(e.reason, "could not be read") && e.hint != NULL && e.qr != NULL);
    ofLoadingDescribe(&e, "Undertale", "x", "", "app exited", true, NULL);
    assert(strstr(e.reason, "stopped") && strcmp(e.detail, "app exited") == 0 && e.qr == NULL);
}

static void testScreens(void) {
    memset(g_fb, 0, sizeof(g_fb));
    ofLoadingDrawBar(g_fb, OF_LOADING_WIDTH, OF_LOADING_HEIGHT, 420, 0x7FFF, OF_TRACK);
    /* The bar sits near the bottom, white then grey along it, with only the heart's outline above it. */
    for (int y = 0; y < heartStripTop(OF_LOADING_HEIGHT); y++)
        for (int x = 0; x < OF_LOADING_WIDTH; x++) assert(g_fb[y * OF_LOADING_WIDTH + x] == 0);
    int row = barTop(OF_LOADING_HEIGHT) * OF_LOADING_WIDTH;
    assert(g_fb[row + barLeft(OF_LOADING_WIDTH)] == 0x7FFF && g_fb[row + OF_LOADING_WIDTH - barLeft(OF_LOADING_WIDTH) - 1] == OF_TRACK);
    preview("loading-bar");

    /* The heart is over the bar's head: its tip on the bottom row, its middle on the bar, centred on the head, the
     * bar running into its outline from both sides; and it leaves nothing behind when it moves on. */
    int front = OF_LOADING_WIDTH * 420 / 1000;
    int bottom = (OF_LOADING_HEIGHT - 1) * OF_LOADING_WIDTH;
    assert(g_fb[bottom + front] == OF_HEART);
    assert(g_fb[bottom + front - 1] == OF_BLACK && g_fb[bottom + front + 1] == OF_BLACK);
    assert(heartTop(OF_LOADING_HEIGHT) + OF_HEART_H / 2 == barTop(OF_LOADING_HEIGHT) + barHeight(OF_LOADING_HEIGHT) / 2);
    assert(g_fb[row + front - OF_HEART_W / 2 - 2] == 0x7FFF && g_fb[row + front + OF_HEART_W / 2 + 2] == OF_TRACK);
    assert(g_fb[bottom + front - 3] == 0 && g_fb[bottom + front + 3] == 0);
    ofLoadingDrawBar(g_fb, OF_LOADING_WIDTH, OF_LOADING_HEIGHT, 900, 0x7FFF, OF_TRACK);
    int hearts = 0;
    for (int y = heartStripTop(OF_LOADING_HEIGHT); y < OF_LOADING_HEIGHT; y++)
        for (int x = 0; x < OF_LOADING_WIDTH; x++)
            if (g_fb[y * OF_LOADING_WIDTH + x] == OF_HEART) {
                assert(x > OF_LOADING_WIDTH * 900 / 1000 - OF_HEART_W);
                hearts++;
            }
    assert(hearts == 27); /* the heart's pixels, once */
    for (int x = 0; x < OF_LOADING_WIDTH * 900 / 1000 - OF_HEART_W; x++)
        assert(g_fb[row + x] == 0x7FFF && g_fb[row - OF_LOADING_WIDTH + x] == 0 && g_fb[bottom + x] == 0);
    /* At either end it stays whole on screen. */
    ofLoadingDrawBar(g_fb, OF_LOADING_WIDTH, OF_LOADING_HEIGHT, 0, 0x7FFF, OF_TRACK);
    assert(g_fb[bottom + 1 + OF_HEART_W / 2] == OF_HEART);
    preview("loading-bar-start");
    ofLoadingDrawBar(g_fb, OF_LOADING_WIDTH, OF_LOADING_HEIGHT, 1000, 0x7FFF, OF_TRACK);
    assert(g_fb[bottom + OF_LOADING_WIDTH - 2 - OF_HEART_W / 2] == OF_HEART);
    ofLoadingDrawBar(g_fb, OF_LOADING_WIDTH, OF_LOADING_HEIGHT, 420, 0x7FFF, OF_TRACK);

    static const char *const cases[][3] = {
        { "missing", "Cannot open data.win", "app exited" },
        { "bad-data", "DataWin: short read on chunk CODE (expected 5264384, got 1048576)", "app exited" },
    };
    for (int i = 0; i < 2; i++) {
        OfLoadError e;
        ofLoadingDescribe(&e, "Undertale", "data.win, textures.bin and music.bin", cases[i][1], cases[i][2], false,
                          "Quit from the Analogue menu to save the log: the entry's _1.sav file in Saves/butterscotch/common.");
        ofLoadingDrawError(g_fb, OF_LOADING_WIDTH, OF_LOADING_HEIGHT, &e, i == 0 ? 0 : 520);
        assert(g_fb[row + barLeft(OF_LOADING_WIDTH)] == OF_RED);
        /* The code's quiet zone is white at its top right corner, level with the title, and no text runs into
         * it: the column left of it, up to the gap, is black on every row the code covers. */
        int side = drawQr(NULL, 0, 0, 0, 0, OF_INSTALL_GUIDE_URL);
        int qrRight = OF_LOADING_WIDTH - OF_QR_MARGIN, qrTop = OF_LOADING_HEIGHT / 6;
        assert(side == (33 + 2 * OF_QR_QUIET) * OF_QR_SCALE);
        assert(g_fb[qrTop * OF_LOADING_WIDTH + qrRight - 1] == OF_WHITE);
        assert(g_fb[(qrTop + side - 1) * OF_LOADING_WIDTH + qrRight - side] == OF_WHITE);
        for (int y = qrTop; y < qrTop + side; y++)
            for (int x = qrRight - side - OF_QR_GAP; x < qrRight - side; x++)
                assert(g_fb[y * OF_LOADING_WIDTH + x] == OF_BLACK);
        char name[64];
        snprintf(name, sizeof(name), "loading-error-%s", cases[i][0]);
        preview(name);
    }
}

/* A long logged error stops above the footer instead of running into it. */
static void testLongDetail(void) {
    OfLoadError e;
    ofLoadingDescribe(&e, "Undertale", "data.win, textures.bin and music.bin",
                      "Cannot open data.win: a very long logged error that wraps over many lines of the narrow column "
                      "beside the QR code, longer than any real one, to reach the footer rows at the bottom",
                      "app exited", false, "Quit from the Analogue menu to save the log: the entry's _1.sav file in "
                      "Saves/butterscotch/common.");
    ofLoadingDrawError(g_fb, OF_LOADING_WIDTH, OF_LOADING_HEIGHT, &e, 0);
    int line = lineHeight();
    int footerTop = barTop(OF_LOADING_HEIGHT) - line / 2 - 3 * line;
    int grey = 0;
    for (int y = 0; y < OF_LOADING_HEIGHT; y++)
        for (int x = 0; x < OF_LOADING_WIDTH; x++)
            if (g_fb[y * OF_LOADING_WIDTH + x] == OF_GREY) {
                assert(y < footerTop - line / 2);
                grey++;
            }
    assert(grey > 0);
    preview("loading-error-long-detail");
}

/* 10:9 full screen: the same screens at 320x288, the bar and its heart on the bottom rows, the whole frame
 * drawn (the loading screen clears and presents all of it). */
static void testTall(void) {
    const int h = OF_LOADING_TALL_HEIGHT;
    g_height = h;
    for (int i = 0; i < OF_LOADING_WIDTH * h; i++) g_fb[i] = 0x1234;
    g_flips = 0;
    ofLoadingBegin();
    assert(g_flips == 1);
    for (int i = 0; i < OF_LOADING_WIDTH * h; i++) assert(g_fb[i] != 0x1234);
    ofLoadingDrawBar(g_fb, OF_LOADING_WIDTH, h, 420, 0x7FFF, OF_TRACK);
    assert(barTop(h) == barTop(OF_LOADING_HEIGHT) + h - OF_LOADING_HEIGHT && barHeight(h) == barHeight(OF_LOADING_HEIGHT));
    int front = OF_LOADING_WIDTH * 420 / 1000;
    assert(g_fb[(h - 1) * OF_LOADING_WIDTH + front] == OF_HEART);
    assert(g_fb[barTop(h) * OF_LOADING_WIDTH] == 0x7FFF);
    for (int y = 0; y < heartStripTop(h); y++)
        for (int x = 0; x < OF_LOADING_WIDTH; x++) assert(g_fb[y * OF_LOADING_WIDTH + x] == 0);
    preview("loading-bar-10x9");
    OfLoadError e;
    ofLoadingDescribe(&e, "Undertale", "data.win, textures.bin and music.bin", "Cannot open data.win", "app exited",
                      false, "Quit from the Analogue menu to save the log: the entry's _1.sav file in Saves/butterscotch/common.");
    ofLoadingDrawError(g_fb, OF_LOADING_WIDTH, h, &e, 0);
    assert(g_fb[barTop(h) * OF_LOADING_WIDTH] == OF_RED);
    preview("loading-error-10x9");
    ofLoadingEnd();
    g_height = OF_LOADING_HEIGHT;
}

/* A failure while choosing the failure screen's font keeps the first error on it. */
static void testFailReentry(void) {
    static uint16_t expected[OF_LOADING_WIDTH * OF_LOADING_HEIGHT];
    OfLoadError e;
    ofLoadingDescribe(&e, ofGame.title, ofGame.dataFiles, "Cannot open data.win", "app exited", false, NULL);
    ofLoadingDrawError(expected, OF_LOADING_WIDTH, OF_LOADING_HEIGHT, &e, 0);

    ofLoadingBegin();
    g_lastError = "Cannot open data.win";
    g_fontFails = true;
    ofLoadingFail("app exited", false);
    assert(!g_fontFails && g_gameFont == 0);
    assert(memcmp(g_fb, expected, sizeof(expected)) == 0);
    ofLoadingEnd();
}

int main(void) {
    testLoad();
    testNoPlan();
    testWrapTrailingSpace();
    testDescribe();
    testScreens();
    testLongDetail();
    testFailReentry();
    testTall();
    printf("loading screen: passed\n");
    return 0;
}
