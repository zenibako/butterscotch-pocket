# Desktop capture tools

Run the `make` command from the checkout root. Run the `scripts/` examples
from the skill directory (`.agents/skills/butterscotch-pocket-verify`), not its
`references/` subdirectory. Invoke desktop binaries with the game-data directory
as the working directory, as described below.

Desktop binaries open `data.win` in the current directory, so run them from
`src/openfpga/games/<game>/` (`scripts/bs-frames.sh -g <game>` does this for you).
Build with `make -C src/openfpga undertale_pc` (this never touches the
SD-card tree). Then, from this skill's directory:

```bash
scripts/bs-frames.sh -s assets/flowey.script 1700 2400      # dump frames 1700 and 2400
scripts/bs-frames.sh -s assets/flowey.script -e BS_SMOOTH=1 -p s 2400
python3 scripts/ppmtool.py cmp before2400.ppm f2400.ppm     # "identical" or what differs
python3 scripts/ppmtool.py png f2400.ppm battle.png 2       # PNG, enlarged 2x, to look at
python3 scripts/ppmtool.py crop f2400.ppm text.png 380 120 240 120 3
```

`bs-frames.sh` runs each frame from a clean save state with seed 7 and no
frame pacing, in `$BS_RUN_DIR` (default `/tmp/butterscotch-pocket-run-<game>`), and
leaves the last run's log in `<prefix>last.log`. Use the Read tool on a PNG
to look at it.

Environment variables the desktop build understands (all are ignored on the
device):

| Variable | Effect |
|---|---|
| `BS_DUMP_FRAME=n`, `BS_DUMP_PATH=f.ppm` | write frame n and exit |
| `BS_PAD="30:A,700:R*400"` | physical Pocket gameplay buttons through the GameMaker gamepad API; U D L R, A B X Y, E (Start); `*N` holds N frames. Use this for controller behavior; keyboard scripts/recordings exercise a different input path |
| `BS_SCRIPT="30:Z,700:R*400"` | press keys on given frames; `*N` holds for N frames. Keys: U D L R, Z X C, E (Enter) |
| `BS_SEED=n` | fix the game's random seed |
| `BS_UNCAPPED=1` | no frame pacing (runs as fast as the display flip allows) |
| `BS_SMOOTH=1` | Speed mode, as selected in the menu: 640x480 rooms shrink to 320x240 with 2x2 averaging except eligible Undertale battles; faint mirrored layers are left out. (Frame skipping needs frame pacing, so it never happens with `BS_UNCAPPED`.) |
| `BS_SKIP=n` | draw only every nth frame, whatever the mode. A frame captured this way must be identical to one from a run without it: a difference means something drawn on a skipped frame mattered to a later one |
| `BS_MIRROR_FAINT=a`, `BS_NO_MIRROR=1` | fix the faint-layer threshold (of 256) whatever the mode; draw mirrored layers the ordinary way |
| `BS_OVERLAY=1` | turn on the frame-time and log overlays |
| `BS_DEBUG=1` | debug mode, as the menu's "Enable debug buttons" sets it on the device: the Accuracy/Speed mark in 640x480 rooms, and the runner's debug hotkeys. Script them by key code: `!` next room, `"` previous room, `w` pause, `O` step, `y` clear `global.interact` |
| `BS_AUDIO_DUMP=f.raw` | write the mixed output, 48 kHz stereo s16le |
| `BS_AUDIO_LOG=1` | log every sound effect as it starts |
| `BS_DUMP_STATE=n` | print every instance and its variables at frame n |
| `BS_DISASM=name` | print that code entry's bytecode at start (`*` for all, about a million lines) |
| `BS_DUMP_EVERY=n`, `BS_DUMP_DIR=d` | also write every nth frame to `d/f<frame>.ppm` on the way to `BS_DUMP_FRAME` |
| `BS_NOFLIP=1` | never present to the window; without it a run is capped at the display's 60 fps even with `BS_UNCAPPED` |
| `BS_FRAME_LOG=frames.log` | rows for drawn frames with frame index, room, width, then step, draw, out and audio in microseconds, per-kind draw-call counts, and `swrDirtyLastTiles`; phase times and call counts may include intervening skipped updates, which produce no row |
| `BS_RECORD=f.json` | write every key press and release, by frame, when the run ends (Butterscotch's `--record-inputs`) |
| `BS_PLAYBACK=f.json` | replay a recording (`--playback-inputs`). With `BS_RECORD` as well it replays, then records what follows, so a recording can be extended |
| `BS_PROFILE=n` | log the heaviest game scripts every n frames; the report the menu's "Show script times in log" gives on the device (see the perf skill) |
| `BS_MENU="frame:buttons"` | open the Select menu on that frame and press the buttons in it, one a frame (U D L R, A B, S for Select). With `BS_DUMP_PATH` the menu as they leave it is written there and the run ends; without, the game goes on once the menu is closed (end with S; B closes from the first page and goes back from the Debug page). The first page is Resume, Performance Mode, Aspect Ratio, Debug: `DDDA` opens Debug with Save log to SD card selected; `DDDADA` opens Show log as QR code, whose first page is then written to `BS_DUMP_PATH` (`BS_QR_PAGE=n` for page n, from 0); `DDDADDD` selects Audio mode, and each `R` there moves it on through Normal, Disabled, Music only, Sound only |
| `BS_EXIT_FRAME=n` | leave the main loop at frame n, the ordinary way out (a frame dump exits on the spot) |
| `BS_NO_LAYER_BATCH=1`, `BS_CHECK_LAYER_BATCH=1`, `BS_LAYER_BATCH_NO_MIRROR=1`, `BS_LAYER_BATCH_NO_SHIFT=1` | layer batches (Asriel's backdrops, `spr_asrielbg`, put down a row at a time): off, drawing every part the ordinary way; or every frame both ways, stopping with the first pixel that differs; or with the mirror shortcut off, so that each half of a mirrored set is worked out on its own instead of one half being copied to the other; or with moved sets off, so that a shaken view's set is made ready and checked as a new one instead of being drawn from the kept set's rows moved sideways (under the check, a moved set is compared against the ordinary draws too). The check compares every set of draws the rows could take, also on frames where they would not be used (many tiles already drawn in); it has nothing to compare where the draws are not gathered at all (another target or blend mode, shrunk or upside-down parts, a single part). `BS_NO_NATIVE=1` turns the batches off too |
| `BS_NO_TURNED_RASTERS=1`, `BS_CHECK_TURNED_RASTERS=1` | small opaque sprites turned by a whole number of degrees (Asriel's spinning stars), kept as rasters per angle and put down from them: off, drawing each the ordinary way; or every one put down from a raster drawn the ordinary way as well, stopping with the first pixel that differs. The check compares only draws onto the main frame buffer while its pitch equals its width; draws onto other surfaces, or with another pitch, are put down from the raster unchecked |
| `BS_NO_COVERED_SKIP=1`, `BS_CHECK_COVERED=1` | the rows of a held tiled background (Deltarune's battle grid) that last frame's opaque panel covered, left unwritten until something needs them: off, writing every row; or filled with magenta while they are left out, so that a draw using one without marking it first shows up in a frame comparison |
| `BS_NO_NATIVE=1` | run every game script in the interpreter, leaving out the native stand-ins of `platform/of_native.c`; frames must match with and without |
| `BS_CODEHASH=name` | print a code entry's length and bytecode hash, for a row of the table in `of_native.c` |
| `BS_GOTO="frame:room"` | jump to a room index on that frame; the game's own state is left as it was |
| `BS_SET="frame:name=1,arr[2]=3"` | set numeric globals (or elements of existing global arrays) on that frame |

From `src/openfpga/games/undertale/`, `../../undertale_pc --bench` runs the
built-in benchmark and exercises the scripted path and final report screen.

For a desktop A/B, run the same benchmark arguments on both binaries in
separate disposable working directories containing links to the same game
assets. Set `SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy BS_NOFLIP=1`. For
output checks, use `BS_DUMP_EVERY` and compare the captured frame names and
bytes. With `BS_SKIP=2`, capture every frame in the unskipped reference so
the runs share frame numbers.

For throughput checks, disable captures and use `BS_FRAME_LOG`. Alternate
baseline/candidate order between pairs, discard the warm-up pair and check
the expected frame count and room before comparing each measured section.
Average draw time over the measured frames of each run and report the
median paired change per mode. Keep desktop throughput separate from
Pocket timings.
