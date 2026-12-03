/* Real-asset oracle for two Undertale bullet natives (platform/game_undertale_bullets.h):
 * obj_sinefire_asghelix's Step (Asgore's fire helix) and obj_ultimatrail's Draw
 * (the ultima bullets' tails). Each scenario runs the object's Create and then
 * the event a few times, in the interpreter and as the native, from the same
 * start, and compares every variable the event touches (value bits, type and
 * stack type), the instance's position and life, and the opcodes run: none for
 * the native, except where it must leave the event to the bytecode. The
 * renderer is absent, so the trail's lines draw nothing here; frame
 * comparisons cover the drawing. Pass data.win to the fixture. */
#include "of_game.h"
#include "of_native.h"
#include "profiler.h"
#include "spatial_grid.h"
#include "stb_ds.h"

#include <stdio.h>
#include <string.h>

enum { HELIX_CREATED, HELIX_REALS, HELIX_INTS, HELIX_BELOW, TRAIL_PLAIN, TRAIL_SHARED, TRAIL_STRING, SCENARIO_COUNT };
enum { CELLS = 13, VALUES = 2 * CELLS + 3, RUNS = 4 };
static const char *const helixEvent = "gml_Object_obj_sinefire_asghelix_Step_0";
static const char *const trailEvent = "gml_Object_obj_ultimatrail_Draw_0";

typedef struct {
    GMLReal values[VALUES];
    uint8_t types[VALUES], stackTypes[VALUES];
    float x, y;
    bool active, destroyed, forked;
    uint64_t ops;
} Outcome;

static int32_t varId(DataWin *dw, const char *name) {
    for (uint32_t v = 0; v < dw->vari.variableCount; v++)
        if (dw->vari.variables[v].instanceType == INSTANCE_SELF && dw->vari.variables[v].varID >= 0 &&
            !strcmp(dw->vari.variables[v].name, name)) return dw->vari.variables[v].varID;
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

static void record(Outcome *out, int at, RValue value) {
    out->values[at] = value.type == RVALUE_STRING ? (GMLReal) -1 : RValue_toReal(value);
    out->types[at] = value.type;
    out->stackTypes[at] = value.gmlStackType;
}

static Outcome run(DataWin *dw, int scenario, bool native) {
    bool helix = scenario <= HELIX_BELOW;
    const char *event = helix ? helixEvent : trailEvent;
    const char *objectName = helix ? "obj_sinefire_asghelix" : "obj_ultimatrail";
    int code = find(dw, event, true), object = find(dw, objectName, false);
    int createCode = find(dw, helix ? "gml_Object_obj_sinefire_asghelix_Create_0" : "gml_Object_obj_ultimatrail_Create_0", true);
    VMContext *vm = VM_create(dw);
    Runner r = {0};
    Room room = {0};
    room.width = 640;
    room.height = 480;
    r.dataWin = dw;
    r.vmContext = vm;
    r.mathEpsilon = GML_MATH_EPSILON;
    r.currentRoom = &room;
    vm->runner = &r;
    r.spatialGrid = SpatialGrid_create(640, 640);
    r.pendingRoom = -1;
    r.instancesByObject = (Instance ***) safeCalloc(dw->objt.count, sizeof(Instance **));
    r.instancesByExactObject = (Instance ***) safeCalloc(dw->objt.count, sizeof(Instance **));
    EventSlotMap_build(&r.eventSlotMap, dw);
    ResolvedEventTable_build(&r.eventTable, dw, &r.eventSlotMap);

    Instance *self = Instance_create(100001, object, (GMLReal) 301.25f, scenario == HELIX_BELOW ? 600 : (GMLReal) 122.5f);
    self->spriteIndex = dw->objt.objects[object].spriteId;
    arrput(r.instances, self);
    hmput(r.instancesById, self->instanceId, self);
    Runner_addInstanceToObjectLists(&r, self);
    RValue created = VM_executeCode(vm, createCode, self, NULL, object, EVENT_CREATE, 0, 0);
    RValue_free(&created);

    int32_t ids[3] = { -1, -1, -1 };
    RValue *alias = NULL;
    GMLArray *sharedArray = NULL;
    if (helix) {
        static const char *const names[3] = { "s", "sv", "sf" };
        for (int i = 0; i < 3; i++) ids[i] = varId(dw, names[i]);
        if (scenario == HELIX_REALS) {
            Instance_setSelfVar(self, ids[0], RValue_makeReal((GMLReal) 7.5f));
            Instance_setSelfVar(self, ids[1], RValue_makeReal((GMLReal) 2.5f));
            Instance_setSelfVar(self, ids[2], RValue_makeReal((GMLReal) 3.25f));
        }
        if (scenario == HELIX_INTS) {
            Instance_setSelfVar(self, ids[0], RValue_makeInt32(3));
            Instance_setSelfVar(self, ids[1], RValue_makeInt32(4));
            Instance_setSelfVar(self, ids[2], RValue_makeInt32(9));
        }
    } else {
        ids[0] = varId(dw, "xprev");
        ids[1] = varId(dw, "yprev");
        RValue *xs = IntRValueHashMap_findSlot(&self->selfVars, ids[0]);
        require(xs != NULL && xs->type == RVALUE_ARRAY);
        if (scenario == TRAIL_SHARED) {
            /* Another variable owns xprev's list: the first store has to copy it. */
            alias = IntRValueHashMap_getOrInsertUndefined(&self->selfVars, ids[0] + 100000);
            xs = IntRValueHashMap_findSlot(&self->selfVars, ids[0]);
            *alias = RValue_makeIndependent(*xs);
            xs->array->owner = alias;
            sharedArray = xs->array;
        }
        if (scenario == TRAIL_STRING) GMLArray_set(xs->array, 5, RValue_makeString("a")); /* not a list of numbers: the bytecode's */
    }

    if (native) {
        const OfNativeCode *spec = NULL;
        for (size_t i = 0; i < ofGame.nativeCount; i++)
            if (!strcmp(ofGame.natives[i].name, event)) spec = &ofGame.natives[i];
        require(spec != NULL);
        require(!VM_setNativeCode(vm, event, spec->length, spec->hash ^ 1, spec->native));
        ofNativeInstall(&r);
        require(vm->nativeCode != NULL && vm->nativeCode[code] != NULL);
    }
    Profiler_setEnabled(&vm->profiler, true);
    for (int n = 0; n < (scenario == HELIX_BELOW ? 1 : RUNS); n++) {
        RValue result = VM_executeCode(vm, code, self, NULL, object, helix ? EVENT_STEP : EVENT_DRAW, 0, 0);
        RValue_free(&result);
        if (!helix) { self->x += (GMLReal) 3.5f; self->y -= (GMLReal) 1.25f; } /* the bullet it trails moves on */
    }

    Outcome out;
    memset(&out, 0, sizeof(out));
    out.ops = shget(vm->profiler->entries, (char *) event).ops;
    if (helix) {
        for (int i = 0; i < 3; i++) record(&out, i, Instance_getSelfVar(self, ids[i]));
    } else {
        for (int a = 0; a < 2; a++) {
            RValue *slot = IntRValueHashMap_findSlot(&self->selfVars, ids[a]);
            require(slot != NULL && slot->type == RVALUE_ARRAY);
            for (int i = 0; i < CELLS; i++) record(&out, a * CELLS + i, GMLArray_get(slot->array, i));
            if (a == 0 && sharedArray != NULL) {
                out.forked = slot->array != sharedArray;
                /* The other variable's list is as it was: thirteen zeros. */
                for (int i = 0; i < CELLS; i++) require(RValue_toReal(GMLArray_get(alias->array, i)) == 0);
            }
        }
    }
    out.x = self->x; out.y = self->y;
    out.active = self->active; out.destroyed = self->destroyed;

    ResolvedEventTable_free(&r.eventTable);
    EventSlotMap_destroy(&r.eventSlotMap);
    SpatialGrid_free(r.spatialGrid);
    for (uint32_t n = 0; n < dw->objt.count; n++) {
        arrfree(r.instancesByObject[n]);
        arrfree(r.instancesByExactObject[n]);
    }
    free(r.instancesByObject);
    free(r.instancesByExactObject);
    arrfree(r.instances);
    hmfree(r.instancesById);
    Instance_free(self);
    VM_free(vm);
    return out;
}

int main(int argc, char **argv) {
    require(argc == 2);
    unsetenv("BS_NO_NATIVE");
    DataWinParserOptions opts = {0};
    opts.parseGen8 = opts.parseScpt = opts.parseCode = opts.parseVari = opts.parseFunc = opts.parseStrg =
        opts.parseObjt = opts.parseSprt = true;
    for (int i = 0; i < SCENARIO_COUNT; i++) {
        DataWin *dw = DataWin_parse(argv[1], opts);
        require(dw != NULL);
        Outcome a = run(dw, i, false);
        DataWin_free(dw);
        dw = DataWin_parse(argv[1], opts);
        require(dw != NULL);
        Outcome b = run(dw, i, true);
        DataWin_free(dw);
        if (i == HELIX_BELOW || i == TRAIL_STRING) require(a.ops == b.ops && b.ops > 0);
        else require(a.ops > 0 && b.ops == 0);
        /* The scenarios do what they are named for. */
        if (i == HELIX_CREATED) require(a.values[0] == RUNS && a.x != (float) 301.25f);
        if (i == HELIX_REALS) require(a.types[0] == RVALUE_REAL && a.values[0] == (GMLReal) 7.5f + RUNS);
        if (i == HELIX_INTS) require(a.types[0] == RVALUE_INT32 && a.values[0] == 3 + RUNS);
        if (i == HELIX_BELOW) require(a.destroyed);
        if (i == TRAIL_PLAIN) require(a.values[0] != a.values[1] && a.values[RUNS - 1] == (GMLReal) 301.25f && a.values[RUNS] == 0);
        if (i == TRAIL_SHARED) require(a.forked && b.forked);
        require(!memcmp(a.values, b.values, sizeof(a.values)));
        require(!memcmp(a.types, b.types, sizeof(a.types)));
        require(!memcmp(a.stackTypes, b.stackTypes, sizeof(a.stackTypes)));
        require(a.x == b.x && a.y == b.y && a.active == b.active && a.destroyed == b.destroyed && a.forked == b.forked);
        printf("bullet natives scenario %d: ops %llu interpreted, %llu native\n", i, (unsigned long long) a.ops, (unsigned long long) b.ops);
    }
    puts("PASS: helix and trail state, types, list forking, fallback and opcode counts");
    return 0;
}
