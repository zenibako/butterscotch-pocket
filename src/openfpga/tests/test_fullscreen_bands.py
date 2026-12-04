"""10:9 full screen draws a 320x240 frame between black bands in a 320x288 one."""
from pathlib import Path
import subprocess
import tempfile

source = (Path(__file__).resolve().parents[1] / 'platform/of_platform.c').read_text()


def extract(start_text, end_text):
    start = source.index(start_text)
    return source[start:source.index(end_text, start) + len(end_text)]


code = extract('#define OF_BAND_ROWS', 'void platformSetNextFramebuffer(')
setnext = source.index('void platformSetNextFramebuffer(')
body = source.index('{', setnext)
end, depth = body + 1, 1
while depth:
    depth += (source[end] == '{') - (source[end] == '}')
    end += 1
code = code[:-len('void platformSetNextFramebuffer(')] + source[setnext:end]
pre = r'''
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <stdio.h>
#define OF_SCREEN_W 320
#define OF_SCREEN_H 240
#define OF_TALL_H 288
#define OF_HIRES_W 640
#define OF_HIRES_H 480
#define OF_HIRES_TALL_H 576
static bool g_fullScreen, g_refuseTall;
static int g_modeW, g_modeH, g_modeStride, swrFillExtendRows, switches;
static uint32_t generation;
static uint16_t *g_nextFb; static int g_nextW, g_nextH;
static uint16_t buffers[3][320 * 288]; static int current;
static uint32_t swrFramebufferGeneration(void) { return generation; }
static void logFramebufferAddress(const void *s) { (void) s; }
static uint16_t *of_video_surface(void) { return buffers[current]; }
static void matchVideoMode(int w, int h) {
    if (w == g_modeW && h == g_modeH) return;
    if (h == OF_TALL_H && g_refuseTall) { g_fullScreen = false; return; }
    g_modeW = w; g_modeH = h; g_modeStride = w * 2; switches++;
}
'''
post = r'''
static void frame(int h) { /* the renderer: a picture of 0x1111, then presenting it */
    uint16_t *fb = platformAcquireFramebuffer(320, h);
    assert(fb != NULL);
    for (int i = 0; i < 320 * h; i++) fb[i] = 0x1111;
    platformSetNextFramebuffer(fb, 320, h, 16);
}
static void bandsBlack(int b) {
    for (int y = 0; y < 288; y++) {
        bool band = y < 24 || y >= 264;
        for (int x = 0; x < 320; x++) assert((buffers[b][y * 320 + x] == 0) == band);
    }
}
int main(void) {
    memset(buffers, 0x55, sizeof(buffers));
    g_fullScreen = true;
    frame(288); /* a tall room */
    assert(g_modeH == 288 && g_nextH == 288 && g_nextFb == buffers[0] && swrFillExtendRows == 24);
    current = 1; frame(240); /* a short room: same mode, a banded frame */
    assert(g_modeH == 288 && switches == 1 && swrFillExtendRows == 0);
    assert(g_nextFb == buffers[1] && g_nextW == 320 && g_nextH == 288);
    bandsBlack(1);
    current = 0; frame(240); bandsBlack(0); /* the tall frame's bands are cleared too */
    for (int i = 0; i < 320 * 24; i++) buffers[0][i] = 0x7FFF; /* something drawn over a band... */
    current = 0; frame(240);
    assert(buffers[0][0] == 0x7FFF); /* ...stays until the platform says the buffer was touched */
    generation++;
    frame(240); bandsBlack(0);
    current = 2; frame(288); current = 0; frame(288); current = 0; frame(240); bandsBlack(0); /* after a tall frame */
    g_fullScreen = false; frame(240); /* 4:3: plain 320x240 */
    assert(g_modeH == 240 && g_nextH == 240 && g_nextFb == buffers[0]);
    g_fullScreen = true; g_refuseTall = true; g_modeH = 0; g_modeW = 0;
    frame(240); /* a core without 320x288: 4:3, and full screen off */
    assert(!g_fullScreen && g_modeH == 240 && g_nextH == 240 && g_nextFb == buffers[0]);
    puts("PASS: full screen bands short rooms in a 320x288 frame and keeps the bands black");
}
'''
with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    (root / 'test.c').write_text(pre + code + post)
    subprocess.run(['clang', '-std=c11', '-Wall', '-Wno-unused-function', '-fsanitize=address,undefined',
                    str(root / 'test.c'), '-o', str(root / 'test')], check=True)
    subprocess.run([str(root / 'test')], check=True)
