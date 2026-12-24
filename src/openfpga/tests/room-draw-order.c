/* What a room of an older game (GameMaker: Studio 1) draws, and in which order, while the game creates, destroys, moves
 * and hides things between frames and in the middle of one: what is drawn next always has to be the first of all there
 * is at that moment that comes after what was drawn last. The runner keeps a list for that, and keeps up what it can of
 * it from one change to the next; this looks at everything again each time. Asset-free.
 *
 *   <fixture> [games] [first game] */
#ifdef NDEBUG
#undef NDEBUG /* These executables must retain their behavioral checks. */
#endif
#include "../../runner.c"
#include <assert.h>
#include <stdio.h>

enum { FRAMES = 12, MAX_INSTANCES = 600, SYSTEMS_AT = 1 << 20 };

static uint32_t randomState;
static uint32_t pick(uint32_t n) {
    randomState = randomState * 1664525u + 1013904223u;
    return (uint32_t) ((uint64_t) (randomState ^ randomState >> 15) * n >> 32);
}
static bool oneIn(uint32_t n) { return pick(n) == 0; }

static DataWin data;
static GameObject objects[1];
static Sprite sprites[1];
static TexturePageItem textures[1];
static Room rooms[2];
static Runner runner;
static VMContext* vm;
static RendererVtable functions;
static Renderer renderer;
static int createdCount; /* an instance is told by its x: how many there were before it */

/* ===[ What the game does ]=== */

static RValue call(const char* function, double a, double b, double c) {
    RValue arguments[8] = { RValue_makeReal((GMLReal) a), RValue_makeReal((GMLReal) b), RValue_makeReal((GMLReal) c), RValue_makeReal(16), RValue_makeReal(16), RValue_makeReal(0), RValue_makeReal(0), RValue_makeReal((GMLReal) a) };
    return VM_findBuiltin(vm, function)(vm, arguments, 8);
}

/* Few different depths, so that much has the same one; at times the furthest there are that a float can hold */
static int32_t depths[8];
static int32_t randomDepth(void) { return depths[pick(8)]; }

static Instance* made[MAX_INSTANCES]; /* the instances there are, in the order they were made in */
static int madeCount;
static Instance* createInstanceAtItsDepth(void) {
    if (createdCount == MAX_INSTANCES) return NULL;
    objects[0].depth = oneIn(2) ? 0 : randomDepth();
    Instance* inst = Runner_createInstance(&runner, createdCount++, 0, 0);
    made[madeCount++] = inst;
    return inst;
}
static void createInstance(void) {
    Instance* inst = createInstanceAtItsDepth();
    if (inst == NULL || oneIn(2)) return;
    VMBuiltins_setVariable(vm, inst, BUILTIN_VAR_DEPTH, "depth", RValue_makeReal((GMLReal) randomDepth()), -1);
}
static Instance* randomInstance(void) {
    int32_t count = (int32_t) arrlen(runner.instances);
    return count == 0 ? NULL : runner.instances[pick((uint32_t) count)];
}
static void createSystem(void) {
    int32_t id = RValue_toInt32(call("part_system_create", 0, 0, 0));
    Particle particle = { .typeId = 0, .size = 1, .life = 1, .lifeTotal = 2 };
    arrput(runner.particleSystemPool[id].particles, particle);
    call("part_system_position", id, SYSTEMS_AT + id, 0);
    if (!oneIn(4)) call("part_system_depth", id, randomDepth(), 0);
}

static int tileChanges; /* of their depths or their number */
static uint32_t tilesMade;

static void change(void) {
    Instance* inst = randomInstance();
    int32_t systemCount = (int32_t) arrlen(runner.particleSystemPool);
    int32_t system = systemCount == 0 ? 0 : (int32_t) pick((uint32_t) systemCount);
    const Room* room = runner.currentRoom;
    switch (pick(40)) {
    case 0: case 1: case 2: case 3: case 4: case 5: createInstance(); break;
    case 6: case 7: case 8: if (inst != NULL) Runner_destroyInstance(&runner, inst, true); break;
    case 9: case 10: case 11: case 12: case 13: case 14: case 15: case 16:
        if (inst != NULL) VMBuiltins_setVariable(vm, inst, BUILTIN_VAR_DEPTH, "depth", RValue_makeReal((GMLReal) randomDepth()), -1);
        break;
    case 17: case 18: if (inst != NULL) inst->visible = !inst->visible; break;
    case 19: if (inst != NULL && !inst->destroyed) inst->active = !inst->active; break;
    case 20: { /* one that was made earlier can come later among the instances, if it is persistent */
        int32_t count = (int32_t) arrlen(runner.instances);
        if (count < 2) break;
        int32_t a = (int32_t) pick((uint32_t) count), b = (int32_t) pick((uint32_t) count);
        Instance* moved = runner.instances[a]; runner.instances[a] = runner.instances[b]; runner.instances[b] = moved;
        runner.drawableListStructureDirty = true;
        break;
    }
    case 21: case 22: call("tile_layer_hide", randomDepth(), 0, 0); break;
    case 23: case 24: call("tile_layer_show", randomDepth(), 0, 0); break;
    case 25: case 26: case 27: call("tile_layer_shift", randomDepth(), pick(9), pick(9)); break;
    case 28: {
        RValue tile[8] = { RValue_makeReal(0), RValue_makeReal(0), RValue_makeReal(0), RValue_makeReal(16), RValue_makeReal(16), RValue_makeReal(0), RValue_makeReal(0), RValue_makeReal((GMLReal) randomDepth()) };
        VM_findBuiltin(vm, "tile_add")(vm, tile, 8); tileChanges++;
        room->tiles[room->tileCount - 1].instanceID = ++tilesMade; /* one that a float can hold */
        break;
    }
    case 29: if (room->tileCount > 0) { call("tile_delete", room->tiles[pick(room->tileCount)].instanceID, 0, 0); tileChanges++; } break;
    case 30: if (oneIn(6)) { call("tile_layer_delete", randomDepth(), 0, 0); tileChanges++; } break;
    case 31:
        call("tile_layer_depth", randomDepth(), randomDepth(), 0); tileChanges++;
        createInstance(); /* only then the runner takes notice of it */
        break;
    case 32: if (systemCount < 6) createSystem(); break;
    case 33: if (systemCount > 0) call("part_system_destroy", system, 0, 0); break;
    case 34: case 35: if (systemCount > 0) call("part_system_depth", system, randomDepth(), 0); break;
    case 36: if (systemCount > 0) call("part_system_automatic_draw", system, pick(2), 0); break;
    default: break;
    }
}

/* ===[ What has to be drawn ]=== */

typedef enum { NOTHING = -1, TILE = 0, INSTANCE = 1, SYSTEM = 3 } Kind;
typedef struct { Kind kind; int32_t depth, order, index; } Thing;
static Thing last;

static bool comesBefore(const Thing* a, const Thing* b) {
    if (a->depth != b->depth) return a->depth > b->depth;
    if (a->kind != b->kind) return a->kind < b->kind;
    return a->order < b->order;
}
static void consider(Thing* next, Kind kind, int32_t depth, int32_t order, int32_t index) {
    Thing thing = { kind, depth, order, index };
    if (last.kind != NOTHING && !comesBefore(&last, &thing)) return;
    if (next->kind == NOTHING || comesBefore(&thing, next)) *next = thing;
}
/* With the hidden ones as well, it is the first of what can have a place in the runner's list. */
static Thing whatIsNext(bool hiddenOnesToo) {
    Thing next = { NOTHING, 0, 0, 0 };
    const Room* room = runner.currentRoom;
    for (uint32_t i = 0; i < room->tileCount; i++) {
        ptrdiff_t layer = hmgeti(runner.tileLayerMap, room->tiles[i].tileDepth);
        if (layer < 0 || runner.tileLayerMap[layer].value.visible) consider(&next, TILE, room->tiles[i].tileDepth, (int32_t) i, (int32_t) i);
    }
    for (int i = 0; i < arrlen(runner.instances); i++) {
        const Instance* inst = runner.instances[i];
        if (hiddenOnesToo || (inst->active && inst->visible)) consider(&next, INSTANCE, inst->depth, (int32_t) inst->instanceId, (int32_t) inst->x);
    }
    for (int i = 0; i < arrlen(runner.particleSystemPool); i++) {
        const ParticleSystem* system = &runner.particleSystemPool[i];
        if (system->used && (hiddenOnesToo || system->automaticDraw)) consider(&next, SYSTEM, system->depth, -1 - i, i);
    }
    return next;
}

/* ===[ What is drawn ]=== */

static unsigned drawnCount, runCount, runsKept, midFrameChanges;
/* tile_layer_depth alone doesn't move the tiles yet, only the next thing created or destroyed does. What is drawn
 * until then isn't checked. */
static bool tilesUnsettled;

static void drawn(Kind kind, int32_t index) {
    if (tilesUnsettled) return;
    drawnCount++;
    Thing next = whatIsNext(false);
    if (next.kind != kind || next.index != index) {
        printf("FAIL: drew %d of kind %d where %d of kind %d comes next\n", index, kind, next.index, next.kind);
        exit(1);
    }
    last = next;
}
static void checkOffset(const RoomTile* tile, float x, float y) {
    ptrdiff_t layer = hmgeti(runner.tileLayerMap, tile->tileDepth);
    assert(x == (layer < 0 ? 0 : runner.tileLayerMap[layer].value.offsetX) && y == (layer < 0 ? 0 : runner.tileLayerMap[layer].value.offsetY));
}

static uint64_t digestOf(RoomTile** tiles, const float* offsets, int32_t count) {
    uint64_t digest = (uint64_t) count;
    for (int32_t i = 0; i < count; i++) {
        digest = (digest ^ (uint64_t) (tiles[i] - runner.currentRoom->tiles)) * 0x100000001B3ull;
        digest = (digest ^ (uint64_t) (offsets[i * 2] * 65536 + offsets[i * 2 + 1])) * 0x100000001B3ull;
        digest ^= digest >> 29;
    }
    return digest;
}
static bool drawTileRun(Renderer* self, RoomTile** tiles, const float* offsets, int32_t count) {
    /* What comes under the same stamp as an earlier run has to be the same run. */
    static struct { uint32_t generation, stamp; uint64_t digest; } seen[64];
    static unsigned at;
    uint64_t digest = digestOf(tiles, offsets, count);
    assert(self->tileRunGeneration == RoomTile_generation && self->tileRunStamp != 0);
    for (int i = 0; i < 64; i++) {
        if (seen[i].generation != self->tileRunGeneration || seen[i].stamp != self->tileRunStamp) continue;
        assert(seen[i].digest == digest);
        runsKept++;
    }
    seen[at].generation = self->tileRunGeneration; seen[at].stamp = self->tileRunStamp; seen[at].digest = digest;
    at = (at + 1) % 64;

    if (oneIn(5)) return false; /* then they have to come one by one */
    runCount++;
    for (int32_t i = 0; i < count; i++) {
        drawn(TILE, (int32_t) (tiles[i] - runner.currentRoom->tiles));
        checkOffset(tiles[i], offsets[i * 2], offsets[i * 2 + 1]);
    }
    if (count > 0 && !tilesUnsettled) assert(whatIsNext(true).kind != TILE); /* all that come one after the other are in one run */
    return true;
}
static void drawTile(Renderer* self, RoomTile* tile, float offsetX, float offsetY) {
    (void) self;
    drawn(TILE, (int32_t) (tile - runner.currentRoom->tiles));
    checkOffset(tile, offsetX, offsetY);
}
static int alone; /* instances left of those that drawInstances was offered and didn't take */
static int changesLeft; /* that the game makes while this frame is drawn */
static void drawSprite(Renderer* self, int32_t texture, float x, float y, float originX, float originY, float xscale, float yscale, float angle, uint32_t color, float alpha) {
    (void) self; (void) texture; (void) y; (void) originX; (void) originY; (void) xscale; (void) yscale; (void) angle; (void) color; (void) alpha;
    if (x >= SYSTEMS_AT) { drawn(SYSTEM, (int32_t) x - SYSTEMS_AT); return; }
    drawn(INSTANCE, (int32_t) x);
    if (alone > 0) { alone--; return; } /* the game has no say between these */
    while (changesLeft > 0 && oneIn(4)) { changesLeft--; midFrameChanges++; change(); }
}

/* Instances with nothing to run in between: as many of them as the renderer likes, the next by itself. */
static unsigned drawnTogether;
static int32_t drawInstances(Renderer* self, Instance* const* instances, int32_t count) {
    (void) self;
    int32_t together = (int32_t) pick((uint32_t) count + 1);
    for (int32_t i = 0; i < together; i++) drawn(INSTANCE, (int32_t) instances[i]->x);
    drawnTogether += (unsigned) together;
    assert(alone == 0 && count > 0);
    if (together == 0) alone = count;
    return together;
}

/* The runner's lists by object have the instances in the order they were made in. */
static unsigned goneTogether;
static void cleanUp(void) {
    int kept = 0;
    for (int i = 0; i < madeCount; i++)
        if (!made[i]->destroyed) made[kept++] = made[i];
    if (madeCount - kept > 1) goneTogether++;
    madeCount = kept;
    Runner_cleanupDestroyedInstances(&runner);
    Instance** lists[2] = { runner.instancesByObject[0], runner.instancesByExactObject[0] };
    for (int l = 0; l < 2; l++) assert(arrlen(lists[l]) == kept && (kept == 0 || memcmp(lists[l], made, (size_t) kept * sizeof(*made)) == 0));
}

/* ===[ Games ]=== */

static void createEngine(void) {
    data.gen8.wadVersion = 16;
    data.detectedFormat.major = 1; data.detectedFormat.minor = 4;
    data.objt.count = 1; data.objt.objects = objects;
    objects[0].name = "object"; objects[0].parentId = -1; objects[0].spriteId = 0; objects[0].visible = true; objects[0].textureMaskId = -1;
    static uint32_t frames[1] = { 0 };
    data.sprt.count = 1; data.sprt.sprites = sprites;
    sprites[0].name = "sprite"; sprites[0].width = 16; sprites[0].height = 16; sprites[0].textureCount = 1; sprites[0].tpagIndices = (void*) frames;
    data.tpag.count = 1; data.tpag.items = textures;
    data.room.count = 2; data.room.rooms = rooms;
    static Background background;
    data.bgnd.count = 1; data.bgnd.backgrounds = &background;
    runner.dataWin = &data; runner.drawEnabled = true;
    runner.instancesByObject = safeCalloc(1, sizeof *runner.instancesByObject);
    runner.instancesByExactObject = safeCalloc(1, sizeof *runner.instancesByExactObject);
    for (int i = 0; i < OBJT_EVENT_TYPE_COUNT; i++) runner.eventSlotMap.maxSubtypeByType[i] = -1;
    for (int i = 0; i < 8; i++) runner.backgrounds[i].backgroundIndex = -1;
    vm = VM_create(&data);
    vm->runner = &runner; runner.vmContext = vm;
    functions.drawTileRun = drawTileRun; functions.drawTile = drawTile; functions.drawSprite = drawSprite;
    renderer.vtable = &functions; renderer.dataWin = &data; renderer.runner = &runner; renderer.currentShader = -1;
    runner.renderer = &renderer;
    ParticleType type = { .used = true, .sprite = 0, .scaleX = 1, .scaleY = 1, .alphaStart = 1, .alphaMiddle = 1, .alphaEnd = 1 };
    arrput(runner.particleTypePool, type);
}

/* A list that instances were only put into or taken out of has to be the one that is made from all of them. */
static unsigned listsKeptUp, listsAddedTo;
static void checkKeptList(void) {
    static Drawable kept[MAX_INSTANCES * 2 + 1200];
    if (runner.drawableListStructureDirty || tilesUnsettled || !oneIn(3)) return;
    /* One that isn't drawn by itself any more leaves the list only when that is made again. */
    for (int i = 0; i < arrlen(runner.particleSystemPool); i++)
        if (runner.particleSystemPool[i].used && !runner.particleSystemPool[i].automaticDraw) return;
    /* As rebuildDrawableCacheIfDirty does it, but this has to know whether the new ones could be put in. */
    bool added = runner.drawableListInstancesAdded, keptUp = !runner.drawableListSortDirty;
    if (added) {
        runner.drawableListInstancesAdded = false;
        if (!addLegacyInstanceDrawables(&runner)) {
            runner.drawableListStructureDirty = true;
            keptUp = false;
        }
    }
    rebuildDrawableCacheIfDirty(&runner);
    int32_t count = (int32_t) arrlen(runner.cachedDrawables);
    assert(count <= (int32_t) (sizeof kept / sizeof kept[0]));
    if (count > 0) memcpy(kept, runner.cachedDrawables, (size_t) count * sizeof(Drawable));
    runner.drawableListStructureDirty = true;
    rebuildDrawableCacheIfDirty(&runner);
    if (count != (int32_t) arrlen(runner.cachedDrawables) || (count > 0 && memcmp(kept, runner.cachedDrawables, (size_t) count * sizeof(Drawable)) != 0)) {
        printf("FAIL: the list that was kept up is another one\n");
        exit(1);
    }
    if (keptUp) listsKeptUp++;
    if (keptUp && added) listsAddedTo++;
}

static void enterRoom(int which) {
    runner.currentRoom = &rooms[which]; runner.currentRoomIndex = which;
    runner.drawableListStructureDirty = true;
    RoomTile_changed();
}

static void playGame(uint32_t game) {
    randomState = game * 2654435761u + 1;
    static const int32_t extremes[4] = { INT32_MIN, INT32_MIN + 128, INT32_MAX - 127, INT32_MAX - 255 };
    for (int i = 0; i < 8; i++) depths[i] = oneIn(12) ? extremes[pick(4)] : ((int32_t) pick(6) - 3) * (oneIn(3) ? 100000 : 1);
    runner.nextInstanceId = oneIn(3) ? 0x7FFFFFFFu - pick(40) : 100001;
    for (int r = 0; r < 2; r++) {
        static const uint32_t most[4] = { 1, 8, 60, 200 };
        rooms[r].width = 640; rooms[r].height = 480;
        rooms[r].tileCount = pick(most[pick(4)]);
        rooms[r].tiles = safeCalloc(rooms[r].tileCount + 1, sizeof(RoomTile));
        int32_t depth = randomDepth();
        for (uint32_t i = 0; i < rooms[r].tileCount; i++) {
            if (oneIn(4)) depth = randomDepth();
            rooms[r].tiles[i].tileDepth = depth; rooms[r].tiles[i].instanceID = ++tilesMade;
        }
    }
    runner.spatialGrid = SpatialGrid_create(640, 480);
    enterRoom(0);
    static const uint32_t most[4] = { 1, 12, 50, 300 };
    for (int n = (int) pick(most[pick(4)]); n > 0; n--) createInstance();
    for (int n = (int) pick(4) - 1; n > 0; n--) createSystem();

    for (int frame = 0; frame < FRAMES; frame++) {
        uint32_t orderBefore = tileOrder.stamp;
        bool sameTiles = frame > 0 && !tilesUnsettled;
        tileChanges = 0;
        if (oneIn(3)) { for (int n = (int) pick(12); n > 0; n--) createInstanceAtItsDepth(); } /* nothing else to put in order */
        else for (int n = (int) pick(oneIn(4) ? 30 : 4); n > 0; n--) change();
        if (oneIn(12)) { enterRoom((int) pick(2)); sameTiles = false; }
        tilesUnsettled = oneIn(10);
        if (tilesUnsettled) { call("tile_layer_depth", randomDepth(), randomDepth(), 0); tileChanges++; }
        functions.drawInstances = oneIn(2) ? drawInstances : NULL;
        changesLeft = oneIn(2) ? 0 : (int) pick(12);
        last.kind = NOTHING;
        checkKeptList();
        Runner_draw(&runner);
        if (tilesUnsettled) runner.drawableListStructureDirty = true;
        Thing missing = whatIsNext(false);
        if (missing.kind != NOTHING && !tilesUnsettled) { printf("FAIL: %d of kind %d was not drawn\n", missing.index, missing.kind); exit(1); }
        /* Only another depth or another number of them is a reason to put the tiles in order again. */
        if (sameTiles && tileChanges == 0) assert(tileOrder.stamp == orderBefore);
        cleanUp();
    }

    for (int i = 0; i < arrlen(runner.instances); i++) runner.instances[i]->destroyed = true;
    cleanUp();
    for (int i = 0; i < arrlen(runner.particleSystemPool); i++) call("part_system_destroy", i, 0, 0);
    arrsetlen(runner.particleSystemPool, 0);
    hmfree(runner.tileLayerMap);
    SpatialGrid_free(runner.spatialGrid);
    for (int r = 0; r < 2; r++) free(rooms[r].tiles);
    createdCount = 0; tilesMade = 0; tilesUnsettled = false;
}

int main(int argc, char** argv) {
    uint32_t games = argc > 1 ? (uint32_t) strtoul(argv[1], NULL, 0) : 3000, first = argc > 2 ? (uint32_t) strtoul(argv[2], NULL, 0) : 0;
    createEngine();
    for (uint32_t game = first; game < first + games; game++) playGame(game);
    assert(runsKept > 0 && midFrameChanges > 0 && listsKeptUp > games / 2 && listsAddedTo > games / 2 && drawnTogether > games && goneTogether > games / 2);
    printf("PASS: %u games, %u things drawn in order, %u runs of tiles, %u of them kept, %u changes in the middle of a frame, %u lists kept up, %u of them with new instances, %u instances drawn together\n", games, drawnCount, runCount, runsKept, midFrameChanges, listsKeptUp, listsAddedTo, drawnTogether);
    return 0;
}
