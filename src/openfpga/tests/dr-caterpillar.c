/* Deltarune's obj_caterpillarchara End Step stand-in
 * (game_deltarune_caterpillar.h) against the game's own bytecode, on the
 * real data.win. Each case runs once interpreted and once with the
 * stand-in, and must leave the same self and global variables (the trail
 * arrays' contents and owners included), x, y, depth, sprite_index and
 * image_index. Cases the stand-in takes run no bytecode but scr_depth's;
 * cases it leaves to the bytecode must decline before changing anything. */
#ifdef NDEBUG
#undef NDEBUG /* These executables must retain their behavioral checks. */
#endif
#include "../../vm.c"
#include "of_native.h"
#include "of_game.h"
#include <assert.h>

static const char *assetPath;
static const char *eventName = "gml_Object_obj_caterpillarchara_Step_2";
static unsigned entries;
static bool observe;
static uint64_t trace;
__attribute__((no_instrument_function)) void __cyg_profile_func_enter(void *fn, void *caller) {
    (void)caller;
    if (observe && fn == (void *)executeBytecodeInstructions) ++entries;
}
__attribute__((no_instrument_function)) void __cyg_profile_func_exit(void *fn, void *caller) { (void)fn; (void)caller; }
static void word(uint64_t x) { trace = (trace ^ x) * 1099511628211ULL; }
static void value(RValue x) {
    word(x.type);
    if (x.type == RVALUE_ARRAY && x.array != NULL) {
        int n = GMLArray_length1D(x.array); word((uint64_t)n); word((uint64_t)(uintptr_t)x.array->owner);
        for (int i = 0; i < n; ++i) value(GMLArray_get(x.array, i));
    } else if (x.type == RVALUE_INT32) word((uint32_t)x.int32);
    else if (x.type == RVALUE_REAL) { GMLReal r = x.real; uint32_t b; memcpy(&b, &r, sizeof(b)); word(b); }
    else if (x.type == RVALUE_STRING) { for (const char *p = x.string; *p; ++p) word((unsigned char)*p); }
    else word(0xdead);
}
static int32_t scoped(VMContext *vm, const char *name, int32_t scope) {
    for (uint32_t v = 0; v < vm->dataWin->vari.variableCount; v++) {
        const Variable *variable = &vm->dataWin->vari.variables[v];
        if (variable->instanceType == scope && variable->varID >= 0 && variable->name && !strcmp(variable->name, name)) return variable->varID;
    }
    return VM_getOrAllocateVarID(vm, name);
}
static void set(VMContext *vm, Instance *inst, const char *name, RValue x, int32_t scope) { Instance_setSelfVar(inst, scoped(vm, name, scope), x); }
static uint64_t vars(VMContext *vm, Instance *inst) {
    uint64_t saved = trace, state = 0;
    for (uint32_t i = 0; i < inst->selfVars.capacity; ++i) {
        IntRValueEntry *e = &inst->selfVars.entries[i]; if (e->key == INT_RVALUE_HASHMAP_EMPTY_KEY) continue;
        trace = 1469598103934665603ULL; word((uint64_t)e->key); value(e->value); state ^= trace;
    }
    trace = saved; return state;
}
static uint64_t stateHash(VMContext *vm, Instance *self, Instance *global) {
    uint64_t state = vars(vm, self) ^ vars(vm, global) * 31;
    trace = 1469598103934665603ULL;
    float f[] = {self->x, self->y, self->imageIndex};
    for (int i = 0; i < 3; ++i) { uint32_t b; memcpy(&b, &f[i], 4); word(b); }
    word((uint64_t)(int64_t)self->depth); word((uint64_t)(int64_t)self->spriteIndex);
    word((uint64_t)(uintptr_t)vm->currentArrayOwner);
    return state ^ trace * 7;
}

typedef struct {
    float x, y, kx, ky; int moveKind; /* 0 still, 1 Kris moved, 2 Kris ran */
    double target, usprite, walkbuffer, fun, walktimer, blushtimer, dsprite, gfacing, interact; bool intTrail;
} Case;
typedef struct { uint64_t state; unsigned entries; } Outcome;
static unsigned checks;

static Outcome run(const Case *k, bool native, bool decline, int breakWhat) {
    DataWinParserOptions opts = {0};
    opts.parseGen8 = opts.parseScpt = opts.parseCode = opts.parseVari = opts.parseFunc = opts.parseStrg = true;
    opts.parseSprt = opts.parseObjt = true;
    DataWin *dw = DataWin_parse(assetPath, opts); assert(dw);
    Runner r = {0}; Renderer renderer = {0}; r.dataWin = dw; r.mathEpsilon = GML_MATH_EPSILON;
    r.renderer = &renderer; r.random = Random_create(7); r.pendingRoom = -1;
    r.spatialGrid = SpatialGrid_create(640, 480);
    r.instancesByObject = calloc(dw->objt.count, sizeof(Instance **));
    VMContext *vm = VM_create(dw); r.vmContext = vm; vm->runner = &r;
    int32_t cat = -1;
    for (uint32_t o = 0; o < dw->objt.count; ++o) if (dw->objt.objects[o].name && !strcmp(dw->objt.objects[o].name, "obj_caterpillarchara")) cat = (int32_t)o;
    assert(cat >= 0 && !strcmp(dw->objt.objects[30].name, "obj_mainchara"));
    Instance *self = Instance_create(100001, cat, k->x, k->y), *kris = Instance_create(100002, 30, k->kx, k->ky);
    kris->active = self->active = true; arrput(r.instancesByObject[30], kris);
    self->spriteIndex = 5; self->depth = 0;
    CallFrame caller = {0}; caller.self = self; vm->currentCallFrame = &caller;
    Instance *global = Instance_create(0, STRUCT_OBJECT_INDEX, 0, 0); vm->globalScopeInstance = global;
    const char *trails[3] = {"remx", "remy", "facing"};
    for (int t = 0; t < 3; ++t) {
        GMLArray *a = GMLArray_create(dw, 26);
        for (int i = 0; i < 26; ++i) {
            double v = t == 0 ? k->kx - (k->moveKind ? 2 * i + (k->moveKind == 2 ? 3 * i : 0) : 0) : t == 1 ? k->ky + (k->moveKind ? i : 0) : (i % 4);
            if (t == 0 && i == 0 && k->moveKind) v = k->kx - 2;
            RValue x = k->intTrail ? RValue_makeInt32((int32_t)v) : RValue_makeReal((GMLReal)v);
            GMLArray_growTo(a, i + 1); RValue_writeIntoSlotStealingOwnershipOrCopying(GMLArray_slot(a, i), x);
        }
        if (breakWhat == 1 && t == 1) RValue_writeIntoSlotStealingOwnershipOrCopying(GMLArray_slot(a, 7), RValue_makeString("x"));
        set(vm, self, trails[t], RValue_makeArray(a), INSTANCE_SELF); GMLArray_decRef(a);
    }
    const char *num[] = {"target", "usprite", "walkbuffer", "fun", "walktimer", "blushtimer", "dsprite", "rsprite", "lsprite",
                         "dsprite_blush", "rsprite_blush", "usprite_blush", "lsprite_blush"};
    double val[] = {k->target, k->usprite, k->walkbuffer, k->fun, k->walktimer, k->blushtimer, k->dsprite, 201, 203, 210, 211, 212, 213};
    for (unsigned i = 0; i < sizeof(val) / sizeof(val[0]); ++i) set(vm, self, num[i], RValue_makeReal((GMLReal)val[i]), INSTANCE_SELF);
    if (breakWhat == 2) set(vm, self, "target", RValue_makeReal(25), INSTANCE_SELF);
    if (breakWhat == 3) set(vm, self, "walktimer", RValue_makeReal(NAN), INSTANCE_SELF);
    set(vm, global, "facing", RValue_makeReal((GMLReal)k->gfacing), INSTANCE_GLOBAL);
    set(vm, global, "interact", RValue_makeReal((GMLReal)k->interact), INSTANCE_GLOBAL);
    if (breakWhat == 4) { arrfree(r.instancesByObject[30]); r.instancesByObject[30] = NULL; }
    if (native) {
        unsetenv("BS_NO_NATIVE");
        ofNativeInstall(&r);
        bool found = false;
        for (size_t i = 0; i < ofGame.nativeCount; ++i) {
            const OfNativeCode *e = &ofGame.natives[i];
            if (strcmp(e->name, eventName)) continue;
            found = true;
            assert(!VM_setNativeCode(vm, e->name, e->length + 4, e->hash, e->native));
            assert(!VM_setNativeCode(vm, e->name, e->length, e->hash ^ 1, e->native));
            assert(VM_setNativeCode(vm, e->name, e->length, e->hash, e->native));
        }
        assert(found);
    }
    int code = findCodeIndexByName(vm, eventName);
    entries = 0; observe = true;
    if (decline) {
        uint64_t before = stateHash(vm, self, global);
        bool accepted = vm->nativeCode[code](vm);
        assert(!accepted && entries == 0 && stateHash(vm, self, global) == before);
    } else {
        RValue result = VM_executeCode(vm, code, self, NULL, CODE_NOT_RELATED_TO_EVENTS, CODE_NOT_RELATED_TO_EVENTS, CODE_NOT_RELATED_TO_EVENTS, 0);
        RValue_free(&result);
    }
    observe = false;
    Outcome out = {.state = stateHash(vm, self, global), .entries = entries};
    Instance_free(self); Instance_free(kris); Instance_free(global); vm->currentCallFrame = NULL; vm->globalScopeInstance = NULL;
    for (uint32_t o = 0; o < dw->objt.count; ++o) arrfree(r.instancesByObject[o]);
    free(r.instancesByObject); SpatialGrid_free(r.spatialGrid); VM_free(vm); DataWin_free(dw);
    return out;
}

static void pair(const Case *k) {
    Outcome a = run(k, false, false, 0), b = run(k, true, false, 0);
    if (a.state != b.state) fprintf(stderr, "DIFF case %u (move %d target %g fun %g)\n", checks, k->moveKind, k->target, k->fun);
    assert(a.state == b.state);
    assert(b.entries == 1); /* scr_depth's own bytecode only */
    assert(a.entries > b.entries);
    ++checks;
}

int main(int argc, char **argv) {
    assert(argc == 2); assetPath = argv[1];
    const Case cases[] = {
        {.x = 100, .y = 100, .kx = 120, .ky = 110, .moveKind = 1, .target = 12, .usprite = 190, .walkbuffer = 0, .walktimer = 3, .dsprite = 200, .gfacing = 1},
        {.x = 100, .y = 100, .kx = 120, .ky = 110, .moveKind = 2, .target = 12, .usprite = 192, .walkbuffer = 2, .walktimer = 38.5, .dsprite = 200, .gfacing = 3},
        {.x = 100, .y = 100, .kx = 120, .ky = 110, .moveKind = 0, .target = 24, .usprite = 190, .walkbuffer = 5, .walktimer = 12, .dsprite = 200, .gfacing = 2},
        {.x = 100, .y = 100, .kx = 120, .ky = 110, .moveKind = 0, .target = 0, .usprite = 190, .walkbuffer = -1, .walktimer = 25, .dsprite = 200, .gfacing = 0},
        {.x = 100, .y = 100, .kx = 120, .ky = 110, .moveKind = 0, .target = 3, .usprite = 190, .walkbuffer = -1, .walktimer = 31, .dsprite = 200, .gfacing = 0, .fun = 1},
        {.x = 100, .y = 100, .kx = 120, .ky = 110, .moveKind = 1, .target = 12, .usprite = 190, .walkbuffer = 4, .walktimer = 9, .dsprite = 200, .gfacing = 0, .intTrail = true},
        {.x = 100, .y = 100, .kx = 120, .ky = 110, .moveKind = 0, .target = 6, .usprite = 190, .walkbuffer = 0, .walktimer = 12, .dsprite = 200, .gfacing = 0},
        {.x = 100, .y = 100, .kx = 120, .ky = 110, .moveKind = 0, .target = 7, .usprite = 190, .walkbuffer = 0, .walktimer = 21, .dsprite = 200, .gfacing = 0},
        /* Susie (dsprite 206) next to Kris, who faces her: the blush count, and at 300 the blush sprites */
        {.x = 110, .y = 100, .kx = 110, .ky = 112, .moveKind = 0, .target = 12, .usprite = 190, .walkbuffer = 0, .walktimer = 0, .dsprite = 206, .gfacing = 1, .blushtimer = 5},
        {.x = 110, .y = 100, .kx = 110, .ky = 112, .moveKind = 0, .target = 1, .usprite = 190, .walkbuffer = 0, .walktimer = 0, .dsprite = 206, .gfacing = 3, .blushtimer = 299},
        {.x = 110, .y = 100, .kx = 110, .ky = 112, .moveKind = 0, .target = 2, .usprite = 190, .walkbuffer = 0, .walktimer = 0, .dsprite = 206, .gfacing = 3, .blushtimer = 299, .interact = 1},
        {.x = 110, .y = 100, .kx = 160, .ky = 112, .moveKind = 1, .target = 5, .usprite = 190, .walkbuffer = 0, .walktimer = 0, .dsprite = 206, .gfacing = 1, .blushtimer = 50},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) pair(&cases[i]);
    for (int b = 1; b <= 4; ++b) { run(&cases[0], true, true, b); ++checks; } /* a string in the trail, target 25, NaN walktimer, no Kris */
    printf("PASS: %u caterpillar cases preserve variables, trails and owners\n", checks);
    return 0;
}
