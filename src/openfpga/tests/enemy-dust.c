/* Real-asset oracle for Undertale's enemy dust natives (platform/game_undertale_dust.h):
 * obj_vaporized_new's Draw and obj_whtpxlgrav's Create and end. Each game runs
 * the object's Create and then its Draw until the picture is read, in the
 * interpreter and with the natives, from the same start, on pictures of the
 * game's own and on made-up ones. After every Draw everything must be the same:
 * all of the object's variables (value bits, type and stack type), its alarm
 * and life, every particle with its variables, and the random numbers. With
 * the natives none of the four events may run bytecode, except where a value
 * isn't what they expect and all of the Draw is the bytecode's. The renderer is
 * absent, so nothing is drawn here; frame comparisons cover that. Pass data.win. */
#include "of_game.h"
#include "of_native.h"
#include "profiler.h"
#include "spatial_grid.h"
#include "stb_ds.h"

#include <stdio.h>
#include <string.h>

enum { OWN_PICTURES = 60, MADE_UP = 340, GAMES = OWN_PICTURES + MADE_UP, MOST_FRAMES = 80 };
static const char *const drawEvent = "gml_Object_obj_vaporized_new_Draw_0";
static const char *const particleEvents[3] = { "gml_Object_obj_whtpxlgrav_Create_0", "gml_Object_obj_whtpxlgrav_Other_7", "gml_Object_obj_whtpxlgrav_Other_0" };

typedef struct { uint64_t frames[MOST_FRAMES]; int count, particles; uint64_t drawOps, particleOps; bool destroyed, runs; } Outcome;

static uint32_t seed;
static int below(int n) { seed = seed * 1103515245u + 12345u; return (int) ((seed >> 16) % (uint32_t) n); }

static uint64_t hash;
static void word(uint64_t x) { hash = (hash ^ x) * 1099511628211ULL; }
static void number(float x) { uint32_t bits; memcpy(&bits, &x, sizeof(bits)); word(bits); }

static int32_t varId(DataWin *dw, const char *name) {
    for (uint32_t v = 0; v < dw->vari.variableCount; v++)
        if (dw->vari.variables[v].instanceType == INSTANCE_SELF && dw->vari.variables[v].varID >= 0 && !strcmp(dw->vari.variables[v].name, name))
            return dw->vari.variables[v].varID;
    require(false);
    return -1;
}

static int find(DataWin *dw, const char *name, bool code) {
    uint32_t count = code ? dw->code.count : dw->objt.count;
    for (uint32_t n = 0; n < count; n++) {
        const char *entry = code ? dw->code.entries[n].name : dw->objt.objects[n].name;
        if (entry != NULL && !strcmp(entry, name)) return (int) n;
    }
    require(false);
    return -1;
}

/* The variables in any order: where one is in the table depends on when it was first set. */
static void instance(const Instance *inst) {
    uint64_t before = hash, sum = 0;
    for (uint32_t n = 0; n < (uint32_t) inst->selfVars.capacity; n++) {
        const IntRValueEntry *entry = &inst->selfVars.entries[n];
        if (entry->key == INT_RVALUE_HASHMAP_EMPTY_KEY) continue;
        hash = 14695981039346656037ULL;
        word((uint32_t) entry->key); word(entry->value.type); word(entry->value.gmlStackType);
        if (entry->value.type == RVALUE_STRING) for (const char *c = entry->value.string; *c; c++) word((uint8_t) *c);
        else if (entry->value.type == RVALUE_INT32) word((uint32_t) entry->value.int32);
        else { require(entry->value.type == RVALUE_REAL); number((float) entry->value.real); }
        sum += hash;
    }
    hash = before;
    word(sum); word(inst->instanceId); word((uint32_t) inst->objectIndex); word(inst->active); word(inst->destroyed);
    word((uint32_t) inst->alarm[0]); word(inst->activeAlarmMask); word((uint32_t) inst->spriteIndex);
    number(inst->x); number(inst->y); number(inst->hspeed); number(inst->vspeed); number(inst->speed); number(inst->direction);
    number(inst->gravity); number(inst->gravityDirection); number(inst->imageXscale); number(inst->imageYscale); number(inst->imageIndex);
}

static void run1(VMContext *vm, int code, Instance *self, int event, int subevent) {
    RValue result = VM_executeCode(vm, code, self, NULL, self->objectIndex, event, subevent, 0);
    RValue_free(&result);
}

/* Lines of letters below, at and above every limit the event compares them with. */
static char *madeUpPicture(void) {
    static const char edges[] = "&'()*+,5PQRSTUVWXYZxyz|";
    char *picture = safeMalloc(8000);
    int length = 0, lines = 1 + below(40);
    for (int line = 0; line < lines; line++) {
        int letters = below(12);
        for (int n = 0; n < letters; n++) picture[length++] = below(3) ? edges[below((int) sizeof(edges) - 1)] : (char) (33 + below(92));
        picture[length++] = line == lines - 1 ? '~' : '}';
    }
    picture[length] = '\0';
    return picture;
}

static uint64_t opsOf(VMContext *vm, const char *event) { return shget(vm->profiler->entries, (char *) event).ops; }

static Outcome run(VMContext *vm, int game, bool native) {
    DataWin *dw = vm->dataWin;
    int code = find(dw, drawEvent, true), object = find(dw, "obj_vaporized_new", false), created = find(dw, "gml_Object_obj_vaporized_new_Create_0", true);
    int end = find(dw, particleEvents[1], true), outside = find(dw, particleEvents[2], true);
    seed = (uint32_t) game * 7919u + 1u;
    Runner r = {0};
    Room room = {0};
    room.width = 640;
    room.height = 480;
    r.dataWin = dw;
    r.vmContext = vm;
    r.mathEpsilon = GML_MATH_EPSILON;
    r.currentRoom = &room;
    r.nextInstanceId = 100002;
    vm->runner = &r;
    r.spatialGrid = SpatialGrid_create(640, 640);
    r.pendingRoom = -1;
    r.instancesByObject = (Instance ***) safeCalloc(dw->objt.count, sizeof(Instance **));
    r.instancesByExactObject = (Instance ***) safeCalloc(dw->objt.count, sizeof(Instance **));
    Random_setSeed(&r.random, 1234u + (uint32_t) game);
    EventSlotMap_build(&r.eventSlotMap, dw);
    ResolvedEventTable_build(&r.eventTable, dw, &r.eventSlotMap);

    Instance *self = Instance_create(100001, object, (GMLReal) below(400) + (GMLReal) 0.25, (GMLReal) below(300) + (GMLReal) (below(2) * 0.7));
    self->spriteIndex = below(400);
    self->imageXscale = below(2) ? 2 : 1;
    self->imageYscale = self->imageXscale;
    arrput(r.instances, self);
    hmput(r.instancesById, self->instanceId, self);
    Runner_addInstanceToObjectLists(&r, self);
    /* Create asks scr_newvapordata for picture 0: another one is asked for below. */
    run1(vm, created, self, EVENT_CREATE, 0);
    Outcome out = {0};
    bool bytecodes = false;
    if (game < OWN_PICTURES) {
        CallFrame frame = {0}; /* the script is called from an event of the object's */
        frame.self = self;
        frame.eventObjectIndex = object;
        vm->currentCallFrame = &frame;
        int script = find(dw, "gml_Script_scr_newvapordata", true);
        RValue which = RValue_makeInt32(game);
        RValue result = VM_callCodeIndex(vm, script, &which, 1);
        RValue_free(&result);
        vm->currentCallFrame = NULL;
    } else {
        char *picture = madeUpPicture();
        Instance_setSelfVar(self, varId(dw, "mydata"), RValue_makeString(picture));
        free(picture);
        Instance_setSelfVar(self, varId(dw, "wd"), RValue_makeReal((GMLReal) (below(2) ? 119 + below(4) : 40)));
        Instance_setSelfVar(self, varId(dw, "spec"), RValue_makeReal((GMLReal) (below(4) == 0)));
        Instance_setSelfVar(self, varId(dw, "myvapor"), RValue_makeReal((GMLReal) below(3)));
        if (below(8) == 0) { Instance_setSelfVar(self, varId(dw, "line"), below(2) ? RValue_makeInt32(below(5)) : RValue_makeReal((GMLReal) 2.5)); bytecodes = true; }
        else if (below(8) == 0) Instance_setSelfVar(self, varId(dw, "line"), RValue_makeReal((GMLReal) below(5)));
        if (below(12) == 0) Instance_setSelfVar(self, varId(dw, "finishedreading"), RValue_makeReal((GMLReal) 1));
    }
    RValue data = Instance_getSelfVar(self, varId(dw, "mydata"));
    bool readable = data.type == RVALUE_STRING && strchr(data.string, '~') != NULL; /* the event would look for the end for ever */

    if (native) {
        for (size_t i = 0; i < ofGame.nativeCount; i++)
            if (!strcmp(ofGame.natives[i].name, drawEvent)) require(!VM_setNativeCode(vm, drawEvent, ofGame.natives[i].length, ofGame.natives[i].hash ^ 1, ofGame.natives[i].native));
        ofNativeInstall(&r);
        require(vm->nativeCode != NULL && vm->nativeCode[code] != NULL && vm->nativeCode[end] != NULL && vm->nativeCode[outside] != NULL);
    }
    Profiler_setEnabled(&vm->profiler, true);
    uint64_t drawBefore = opsOf(vm, drawEvent), particleBefore = 0;
    for (int i = 0; i < 3; i++) particleBefore += opsOf(vm, particleEvents[i]);
    while (readable && out.count < MOST_FRAMES && !self->destroyed) {
        run1(vm, code, self, EVENT_DRAW, 0);
        for (int n = 1; n < (int) arrlen(r.instances); n++)
            if (!r.instances[n]->destroyed && below(5) == 0) run1(vm, below(2) ? end : outside, r.instances[n], EVENT_OTHER, OTHER_ANIMATION_END);
        hash = 14695981039346656037ULL;
        for (int n = 0; n < (int) arrlen(r.instances); n++) {
            instance(r.instances[n]);
            if (n > 0 && r.instances[n]->imageXscale != 1) out.runs = true;
        }
        for (size_t n = 0; n < sizeof(r.random); n++) word(((const uint8_t *) &r.random)[n]);
        out.frames[out.count++] = hash;
    }
    out.particles = (int) arrlen(r.instances) - 1;
    out.destroyed = self->destroyed;
    out.drawOps = opsOf(vm, drawEvent) - drawBefore;
    for (int i = 0; i < 3; i++) out.particleOps += opsOf(vm, particleEvents[i]);
    out.particleOps -= particleBefore;
    if (native && readable) require(bytecodes ? out.drawOps > 0 : out.drawOps == 0);

    ResolvedEventTable_free(&r.eventTable);
    EventSlotMap_destroy(&r.eventSlotMap);
    SpatialGrid_free(r.spatialGrid);
    for (uint32_t n = 0; n < dw->objt.count; n++) {
        arrfree(r.instancesByObject[n]);
        arrfree(r.instancesByExactObject[n]);
    }
    free(r.instancesByObject);
    free(r.instancesByExactObject);
    for (int n = 0; n < (int) arrlen(r.instances); n++) Instance_free(r.instances[n]);
    arrfree(r.instances);
    hmfree(r.instancesById);
    vm->runner = NULL;
    return out;
}

int main(int argc, char **argv) {
    require(argc == 2);
    unsetenv("BS_NO_NATIVE");
    DataWinParserOptions opts = {0};
    opts.parseGen8 = opts.parseScpt = opts.parseCode = opts.parseVari = opts.parseFunc = opts.parseStrg = opts.parseObjt = opts.parseSprt = true;
    VMContext *vms[2]; /* one interprets, the other has the natives; each has the data file to itself, as it changes it */
    for (int i = 0; i < 2; i++) {
        DataWin *dw = DataWin_parse(argv[1], opts);
        require(dw != NULL);
        vms[i] = VM_create(dw);
    }
    int own = 0, frames = 0, particles = 0, ended = 0, wide = 0;
    for (int game = 0; game < GAMES; game++) {
        Outcome a = run(vms[0], game, false), b = run(vms[1], game, true);
        if (a.count != b.count || a.particles != b.particles || a.destroyed != b.destroyed || memcmp(a.frames, b.frames, sizeof(a.frames)) != 0) {
            int n = 0;
            while (n < a.count && a.frames[n] == b.frames[n]) n++;
            fprintf(stderr, "FAIL: game %d differs from frame %d on (%d and %d frames, %d and %d particles)\n", game, n, a.count, b.count, a.particles, b.particles);
            return 1;
        }
        require(b.particleOps == 0 && (a.particles == 0 || a.particleOps > 0) && (a.count == 0 || a.drawOps > 0));
        if (game < OWN_PICTURES && a.count > 0) own++;
        frames += a.count; particles += a.particles; ended += a.destroyed; wide += a.runs;
    }
    require(own > 20 && ended > GAMES / 2 && wide > 20);
    printf("PASS: %d pictures (%d of the game's own), %d frames, %d particles, the same with the natives\n", GAMES, own, frames, particles);
    return 0;
}
