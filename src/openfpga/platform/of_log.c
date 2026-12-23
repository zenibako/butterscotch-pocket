/*
 * Log sink for Butterscotch: prefixes every line with seconds since start,
 * so load stages can be timed from the on-device terminal.
 */

#include "log.h"
#include "gettime.h"
#include "of_hooks.h"
#include "of_perf.h"
#ifndef OF_HOST_TOOL
#include "of_loading.h"
#endif
#include "of_save_format.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The last few lines, kept for the on-screen log overlay. */
static char g_lines[OF_LOG_LINES][OF_LOG_LINE_LEN];
static int g_lineHead = 0; /* line currently being written */
static int g_linePos = 0;

/* Writing a line to the OS console costs about 20 ms on the Pocket, and the
 * console is not visible once the game has its own video mode, so the
 * platform turns it off after the first frame. The overlay buffer is kept. */
static bool g_console = true;

void ofLogSetConsole(bool enabled) {
    g_console = enabled;
}

/* The Makefile names these after the game being built. */
#ifndef OF_GAME_NAME
#error "OF_GAME_NAME is not set; build with the Makefile (GAME=undertale or GAME=deltarune)"
#endif
#ifndef OF_LOG_SLOT_FILE
#error "OF_LOG_SLOT_FILE is not set; build with the Makefile"
#endif

/* Everything logged since start, kept by the SDK's log module (of_log.h),
 * which also writes it to the log's save slot and picks the report for the
 * QR code. Butterscotch keeps more than the SDK's default. */
#ifdef OF_HOST_TOOL
/* The host tools (mktexpack, the Go plugin's C reference build) build
 * without the SDK and never save or show a log. */
static void of_log_puts(const char *text) {
    (void) text;
}
#else
#define OF_LOG_HISTORY_BYTES (160u * 1024u)
#define OF_LOG_IMPLEMENTATION
#include "of_log.h"

/* The log goes to the game's second save slot file (<game>_1.sav), which the
 * core definition already names and no game uses. A core can only write to
 * its save slots, and the Pocket copies those back to the card
 * (Saves/butterscotch/common/) when the core is left through the Analogue
 * menu: this is how a log gets off the device without a screenshot, which
 * holds 21 short lines. What the file held from earlier runs is kept in
 * front of this run's log: every benchmark report whole, then as much of
 * the file's end as fits. Each run's own log starts with a
 * "Butterscotch log" line. */
#define OF_LOG_HEADER "Butterscotch log, " OF_GAME_NAME "\n"

bool ofLogDump(void) {
    ofBgReadSettle(); /* the OS refuses other reads while a background one is in flight */
    static const of_log_file_t file = {
        .path = OF_LOG_SLOT_FILE,
        .marker = "Butterscotch log, ",
        .file_line = "Butterscotch log, file for " OF_GAME_NAME
                     ": reports from earlier runs, the end of the last log, then this run\n\n",
        .run_line = OF_LOG_HEADER,
        .slot_bytes = OF_SAVE_SLOT_BYTES,
    };
    return of_log_save(&file);
}

const char *ofLogHeader(void) {
    return OF_LOG_HEADER;
}

const char *ofLogQrText(size_t *len, bool *keepEnd) {
    return of_log_qr_text(len, keepEnd);
}
#endif /* OF_HOST_TOOL */

static void keepText(const char *text) {
    of_log_puts(text);
    for (; *text != '\0'; text++) {
        if (*text == '\n') {
            g_lineHead = (g_lineHead + 1) % OF_LOG_LINES;
            g_linePos = 0;
            g_lines[g_lineHead][0] = '\0';
        } else if (g_linePos < OF_LOG_LINE_LEN - 1) {
            g_lines[g_lineHead][g_linePos++] = *text;
            g_lines[g_lineHead][g_linePos] = '\0';
        }
    }
}

const char *ofLogLine(int age) {
    if (age < 0 || age >= OF_LOG_LINES - 1) return "";
    /* The head line is still being written; age 0 is the last complete one. */
    return g_lines[(g_lineHead - 1 - age + 2 * OF_LOG_LINES) % OF_LOG_LINES];
}

/* Load breakdown: DATAWIN_LOG_CHUNKS makes the loader log "DataWin: NAME, ..."
 * as it starts each chunk. Time between consecutive lines is the time spent
 * on the earlier chunk; the slowest few are kept so the benchmark report can
 * show where loading time goes after the boot log has scrolled away. */
#define OF_LOAD_TOP 4
static char g_chunkName[5];
static uint64_t g_chunkStart = 0;
static struct { char name[5]; unsigned ms; } g_slowest[OF_LOAD_TOP];
static char g_loadSummary[OF_LOG_LINE_LEN];
static char g_loadPhases[OF_LOG_LINE_LEN];

static void finishChunk(uint64_t now) {
    if (g_chunkStart == 0) return;
    unsigned ms = (unsigned) ((now - g_chunkStart) / 1000000u);
    for (int i = 0; i < OF_LOAD_TOP; i++) {
        if (ms <= g_slowest[i].ms) continue;
        for (int j = OF_LOAD_TOP - 1; j > i; j--) g_slowest[j] = g_slowest[j - 1];
        memcpy(g_slowest[i].name, g_chunkName, sizeof(g_chunkName));
        g_slowest[i].ms = ms;
        break;
    }
    g_chunkStart = 0;
}

/* Room loads announce themselves in the log; their time goes into the
 * slow-frame report (see of_perf.h). The host tools share this file
 * but have no frames to report on. */
#ifdef OF_HOST_TOOL
static void trackFrameLoads(const char *format, const char *text, uint64_t now) {
    (void) format; (void) text; (void) now;
}
#else
static void trackFrameLoads(const char *format, const char *text, uint64_t now) {
    static uint64_t roomStart = 0;
    ofLoadingNote(format, text);
    if (strncmp(format, "Room changed:", 13) == 0) {
        roomStart = now;
        ofAudioRoomChange();
    } else if (strncmp(format, "Runner: Room loaded:", 20) == 0) {
        if (roomStart != 0) ofPerfAddLoad(OF_LOAD_ROOM, now - roomStart);
        roomStart = 0;
    }
}
#endif

static void trackLoad(const char *format, const char *text, uint64_t now) {
    trackFrameLoads(format, text, now);
    if (strncmp(format, "DataWin: phases:", 16) == 0) {
        /* Keep the loader's own phase totals, minus the "DataWin: " prefix. */
        snprintf(g_loadPhases, sizeof(g_loadPhases), "%s", text + 9);
        size_t len = strlen(g_loadPhases);
        if (len > 0 && g_loadPhases[len - 1] == '\n') g_loadPhases[len - 1] = '\0';
    } else if (strncmp(format, "DataWin: %.4s", 13) == 0) {
        finishChunk(now);
        memcpy(g_chunkName, text + 9, 4);
        g_chunkName[4] = '\0';
        g_chunkStart = now;
    } else if (strncmp(format, "Loaded \"", 8) == 0 || strncmp(format, "Unknown chunk", 13) == 0) {
        finishChunk(now);
        int n = snprintf(g_loadSummary, sizeof(g_loadSummary), "slowest chunks:");
        for (int i = 0; i < OF_LOAD_TOP && g_slowest[i].ms > 0; i++)
            n += snprintf(g_loadSummary + n, sizeof(g_loadSummary) - (size_t) n, " %s %u.%us", g_slowest[i].name,
                          g_slowest[i].ms / 1000, (g_slowest[i].ms % 1000) / 100);
    }
}

const char *ofLogLoadSummary(void) {
    return g_loadSummary;
}

const char *ofLogLoadPhases(void) {
    return g_loadPhases;
}

void ofLogPrint(const char *format, ...) {
    char text[256];
    va_list va;
    va_start(va, format);
    vsnprintf(text, sizeof(text), format, va);
    va_end(va);
    if (g_console) fputs(text, stdout);
    keepText(text);
}

/* The last error logged, for the loading screen's error (of_loading.c). An
 * error can be logged in pieces; a new one starts at the start of a line. */
static char g_lastError[OF_LOG_LINE_LEN];

const char *ofLogLastError(void) {
    return g_lastError;
}

static void keepError(const char *text, bool newError) {
    if (newError) g_lastError[0] = '\0';
    size_t len = strlen(g_lastError);
    size_t room = sizeof(g_lastError) - 1 - len, add = strlen(text);
    if (add > room) add = room;
    memcpy(g_lastError + len, text, add);
    len += add;
    g_lastError[len] = '\0';
    while (len > 0 && (g_lastError[len - 1] == '\n' || g_lastError[len - 1] == ' ')) g_lastError[--len] = '\0';
}

void platformLog(const logType type, const char *format, va_list va) {
    static uint64_t start = 0;
    static bool atLineStart = true;
    char text[256];

    uint64_t now = nowNanos();
    if (start == 0) start = now;

    if (atLineStart) {
        unsigned ms = (unsigned) ((now - start) / 1000000u);
        snprintf(text, sizeof(text), "[%3u.%02u] ", ms / 1000, (ms % 1000) / 10);
        if (g_console) fputs(text, stdout);
        keepText(text);
    }

    const char *prefix = "";
    switch (type) {
        case LOG_TYPE_WARNING: prefix = "Warning: "; break;
        case LOG_TYPE_ERROR:   prefix = "Error: ";   break;
        case LOG_TYPE_DEBUG:   prefix = "Debug: ";   break;
        case LOG_TYPE_NORMAL:  break;
    }
    if (g_console) fputs(prefix, stdout);
    keepText(prefix);

    vsnprintf(text, sizeof(text), format, va);
    if (g_console) fputs(text, stdout);
    keepText(text);
    if (type == LOG_TYPE_ERROR) keepError(text, atLineStart);
    trackLoad(format, text, now);

    size_t len = strlen(format);
    atLineStart = len > 0 && format[len - 1] == '\n';
}
