/* Undertale's Hotland lava stand-ins (game_undertale_hotland.h) against the
 * game's own bytecode, on the real data.win: obj_true_lavawaver's Draw (its
 * scr_true_lavawaver), obj_true_antiwaver's Draw and ossafe_fill_rectangle
 * called on its own. Each case runs once interpreted and once with the
 * stand-ins, and must make the same built-in calls with the same arguments
 * (types included) in the same order and leave the same self variables. Cases
 * the stand-ins take must run no bytecode of their own (a stand-in that
 * silently declines fails); cases they leave to the bytecode must decline
 * before changing anything. */
#ifdef NDEBUG
#undef NDEBUG /* These executables must retain their behavioral checks. */
#endif
#include "../../vm.c"
#include "of_native.h"
#include "of_game.h"
#include <assert.h>

static const char *assetPath;
static unsigned entries, calls;
static bool observe;
static uint64_t trace;
enum { T_SIN, T_PART, T_RECT, T_ALPHA, T_COLOR, T_EXT, T_SPRITE, T_RANDOM, T_DESTROY, T_PRECISION, T_LDX, T_LDY, T_CIRCLE, T_ABS, T_PARTEXT, T_HSV, T_COUNT };
static const char *builtins[T_COUNT] = {"sin", "draw_sprite_part", "draw_rectangle", "draw_set_alpha", "draw_set_color", "draw_sprite_ext", "draw_sprite", "random", "instance_destroy", "draw_set_circle_precision", "lengthdir_x", "lengthdir_y", "draw_circle", "abs", "draw_sprite_part_ext", "make_color_hsv"};
static BuiltinFunc originals[T_COUNT];
__attribute__((no_instrument_function)) void __cyg_profile_func_enter(void *fn, void *caller) {
    (void)caller;
    if (observe && fn == (void *)executeBytecodeInstructions) ++entries;
}
__attribute__((no_instrument_function)) void __cyg_profile_func_exit(void *fn, void *caller) { (void)fn; (void)caller; }
static void word(uint64_t x) { trace = (trace ^ x) * 1099511628211ULL; }
static void value(RValue x) {
    word(x.type);
    if (x.type == RVALUE_STRING) {
        for (const unsigned char *p = (const unsigned char *)x.string; *p; ++p) word(*p);
        word(0);
    } else if (x.type == RVALUE_INT32) word((uint32_t)x.int32);
    else if (x.type == RVALUE_REAL) { GMLReal r = x.real; uint32_t bits; memcpy(&bits, &r, sizeof(bits)); word(bits); }
    else word(0xdead);
}
static RValue traced(int which, VMContext *vm, RValue *args, int32_t n) {
    ++calls; word(which); word(n);
    for (int i = 0; i < n; ++i) value(args[i]);
    RValue result = which == T_SIN || which == T_RANDOM || which == T_LDX || which == T_LDY || which == T_ABS || which == T_HSV ?  originals[which](vm, args, n) : RValue_makeUndefined();
    value(result); return result;
}
#define WRAP(n) static RValue trace##n(VMContext *vm, RValue *a, int32_t c) { return traced(n, vm, a, c); }
WRAP(0) WRAP(1) WRAP(2) WRAP(3) WRAP(4) WRAP(5) WRAP(6) WRAP(7) WRAP(8) WRAP(9) WRAP(10) WRAP(11) WRAP(12) WRAP(13) WRAP(14) WRAP(15)
static BuiltinFunc wrappers[T_COUNT] = {trace0, trace1, trace2, trace3, trace4, trace5, trace6, trace7, trace8, trace9, trace10, trace11, trace12, trace13, trace14, trace15};
static int32_t utScopedVarID(VMContext *vm, const char *name, int32_t scope) {
    for (uint32_t v = 0; v < vm->dataWin->vari.variableCount; v++) {
        const Variable *variable = &vm->dataWin->vari.variables[v];
        if (variable->instanceType == scope && variable->varID >= 0 && variable->name != NULL && !strcmp(variable->name, name)) return variable->varID;
    }
    return -1;
}
/* By VARI scope, the id the events' own instructions use (i and j are also locals' names). */
static void set(VMContext *vm, Instance *inst, const char *name, RValue x) {
    int32_t id = utScopedVarID(vm, name, INSTANCE_SELF);
    Instance_setSelfVar(inst, id >= 0 ? id : VM_getOrAllocateVarID(vm, name), x);
}
static void bits(float f) { uint32_t b; memcpy(&b, &f, sizeof(b)); word(b); }
static uint64_t stateHash(VMContext *vm, Instance *self) {
    uint64_t saved = trace, state = 0;
    for (uint32_t i = 0; i < self->selfVars.capacity; ++i) {
        IntRValueEntry *e = &self->selfVars.entries[i]; if (e->key == INT_RVALUE_HASHMAP_EMPTY_KEY) continue;
        trace = 1469598103934665603ULL;
        for (const char *p = VM_getVariableNameByVarId(vm, e->key); *p; ++p) word((unsigned char)*p);
        value(e->value); state ^= trace;
    }
    trace = 1469598103934665603ULL;
    bits(self->imageAlpha); bits(self->direction); bits(self->speed); bits(self->hspeed); bits(self->vspeed); bits((float) self->imageAngle); bits(self->imageXscale); bits(self->imageYscale); word(self->destroyed); bits(self->x);
    state ^= trace * 31;
    trace = saved; return state;
}

typedef struct { uint64_t commands, state; unsigned calls, entries; } Outcome;
enum { K_LAVA, K_ANTI, K_RECT, K_CONV, K_GLOW, K_FALL, K_COG, K_BOTTOM, K_RED, K_STEAM, K_PAD, K_PLUME, K_EDGE, K_KINDS };
static const char *const codeNames[] = {"gml_Object_obj_true_lavawaver_Draw_0", "gml_Object_obj_true_antiwaver_Draw_0", "gml_Script_ossafe_fill_rectangle", "gml_Object_obj_conveyor_parent_Draw_0", "gml_Object_obj_glowparticle_1_Step_0", "gml_Object_obj_brightwaterfall_Draw_0", "gml_Object_obj_cogsmall_Draw_0", "gml_Object_obj_hotland_bottomedge_Draw_0", "gml_Object_obj_hotland_rededge_Draw_0", "gml_Object_obj_bouncersteam_Step_0", "gml_Object_obj_bounceright_Step_0", "gml_Object_obj_steamplume2_Step_0", "gml_Object_obj_roundedge_Draw_0"};
static const char *const nativeNames[] = {"gml_Script_scr_true_lavawaver", "gml_Object_obj_true_antiwaver_Draw_0", "gml_Script_ossafe_fill_rectangle", "gml_Object_obj_conveyor_parent_Draw_0", "gml_Object_obj_glowparticle_1_Step_0", "gml_Object_obj_brightwaterfall_Draw_0", "gml_Object_obj_cogsmall_Draw_0", "gml_Object_obj_hotland_bottomedge_Draw_0", "gml_Object_obj_hotland_rededge_Draw_0", "gml_Object_obj_bouncersteam_Step_0", "gml_Object_obj_bounceright_Step_0", "gml_Object_obj_steamplume2_Step_0", "gml_Object_obj_roundedge_Draw_0"};
typedef struct { RValue a, b, c, siner, ap, rect[4]; float x, y, xscale, yscale, alpha, direction, speed; int room; } Case;
static unsigned checks, failures;

static Outcome run(int kind, const Case *k, bool native, bool decline) {
    DataWinParserOptions opts = {0};
    opts.parseGen8 = opts.parseScpt = opts.parseCode = opts.parseVari = opts.parseFunc = opts.parseStrg = true;
    opts.parseSprt = opts.parseTpag = opts.parseTxtr = true;
    DataWin *dw = DataWin_parse(assetPath, opts); assert(dw);
    Runner r = {0}; Renderer renderer = {0}; r.dataWin = dw; r.mathEpsilon = GML_MATH_EPSILON;
    r.renderer = &renderer; r.random = Random_create(7); r.pendingRoom = -1;
    r.spatialGrid = SpatialGrid_create(640, 480); /* the image_xscale/angle setters mark it */
    VMContext *vm = VM_create(dw); r.vmContext = vm; vm->runner = &r;
    Instance *self = Instance_create(100001, 10, k->x, k->y); CallFrame caller = {0}; caller.self = self; vm->currentCallFrame = &caller;
    Instance *global = Instance_create(0, STRUCT_OBJECT_INDEX, 0, 0); vm->globalScopeInstance = global;
    self->spriteIndex = 5; self->imageIndex = 0; self->imageXscale = k->xscale; self->imageYscale = k->yscale != 0 ? k->yscale : 1; self->imageAlpha = k->alpha != 0 ? k->alpha : 1;
    set(vm, self, "siner", k->siner); set(vm, self, "a", k->a); set(vm, self, "boff", k->b); set(vm, self, "coff", k->c);
    r.currentRoomIndex = k->room;
    if (kind == K_COG) { set(vm, self, "ck", k->ap); set(vm, self, "cogno", k->a); set(vm, self, "offx", k->b); set(vm, self, "offy", k->c); }
    if (kind == K_STEAM) { set(vm, self, "size", k->a); self->imageAlpha = k->alpha; self->imageAngle = k->direction; }
    if (kind == K_PLUME) { set(vm, self, "t", k->a); set(vm, self, "aa", k->b); self->imageAlpha = k->alpha; self->imageAngle = k->direction; }
    Room room = {0}; room.width = 640; room.height = 480;
    if (kind == K_EDGE) { /* part in .a, w0 .b, col .c, ftimer .ap, rotspeed .siner, h0 edge image in .rect */
        r.currentRoom = &room;
        set(vm, self, "part", k->a); set(vm, self, "w0", k->b); set(vm, self, "col", k->c); set(vm, self, "ftimer", k->ap);
        set(vm, self, "rotspeed", k->siner); set(vm, self, "h0", k->rect[0]); set(vm, self, "edge", k->rect[1]); set(vm, self, "image", k->rect[2]);
        set(vm, self, "falpha", RValue_makeReal(0)); self->imageAlpha = k->alpha;
    }
    if (kind == K_PAD) { set(vm, self, "btime", k->a); set(vm, self, "con", k->b); set(vm, self, "goldshift", k->c); }
    if (kind == K_GLOW) { set(vm, self, "ap", k->ap); self->direction = k->direction; self->speed = k->speed; self->imageAlpha = k->alpha; }
    for (int i = 0; i < T_COUNT; ++i) {
        originals[i] = VM_findBuiltin(vm, builtins[i]); assert(originals[i]);
        shput(vm->builtinMap, builtins[i], wrappers[i]);
        for (uint32_t j = 0; j < dw->func.functionCount; ++j)
            if (!strcmp(dw->func.functions[j].name, builtins[i])) vm->funcCallCache[j].builtin = (void *)wrappers[i];
    }
    if (native) {
        unsetenv("BS_NO_NATIVE");
        ofNativeInstall(&r);
        for (int n = 0; n < K_KINDS; ++n) {
            bool script = n == K_LAVA || n == K_RECT, found = false;
            size_t count = script ? ofGame.nativeScriptCount : ofGame.nativeCount;
            for (size_t i = 0; i < count; ++i) {
                const char *name = script ? ofGame.nativeScripts[i].name : ofGame.natives[i].name;
                if (strcmp(name, nativeNames[n])) continue;
                found = true;
                if (script) {
                    const OfNativeScript *e = &ofGame.nativeScripts[i]; /* other bytecode keeps the interpreter */
                    assert(!VM_setNativeScript(vm, e->name, e->length + 4, e->hash, e->native));
                    assert(!VM_setNativeScript(vm, e->name, e->length, e->hash ^ 1, e->native));
                    assert(VM_setNativeScript(vm, e->name, e->length, e->hash, e->native));
                } else {
                    const OfNativeCode *e = &ofGame.natives[i];
                    assert(!VM_setNativeCode(vm, e->name, e->length + 4, e->hash, e->native));
                    assert(!VM_setNativeCode(vm, e->name, e->length, e->hash ^ 1, e->native));
                    assert(VM_setNativeCode(vm, e->name, e->length, e->hash, e->native));
                }
            }
            assert(found);
        }
    }
    trace = 1469598103934665603ULL; calls = entries = 0;
    int code = findCodeIndexByName(vm, codeNames[kind]);
    RValue rect[4]; memcpy(rect, k->rect, sizeof(rect));
    observe = true;
    if (decline) {
        uint64_t before = stateHash(vm, self);
        bool accepted;
        if (kind != K_LAVA && kind != K_RECT) accepted = vm->nativeCode[code](vm);
        else {
            RValue out = RValue_makeUndefined();
            int target = kind == K_LAVA ? findCodeIndexByName(vm, nativeNames[K_LAVA]) : code;
            RValue args[2] = {k->b, k->c};
            accepted = vm->nativeScript[target](vm, kind == K_LAVA ? args : rect, kind == K_LAVA ? 2 : 4, &out);
        }
        assert(!accepted && calls == 0 && entries == 0 && stateHash(vm, self) == before);
    } else if (kind == K_RECT) {
        RValue result = VM_callCodeIndex(vm, code, rect, 4);
        value(result); RValue_free(&result);
    } else {
        RValue result = VM_executeCode(vm, code, self, NULL, CODE_NOT_RELATED_TO_EVENTS, CODE_NOT_RELATED_TO_EVENTS, CODE_NOT_RELATED_TO_EVENTS, 0);
        RValue_free(&result);
    }
    observe = false;
    Outcome out = {.commands = trace, .calls = calls, .entries = entries};
    out.state = stateHash(vm, self);
    Instance_free(self); Instance_free(global); vm->currentCallFrame = NULL; vm->globalScopeInstance = NULL;
    SpatialGrid_free(r.spatialGrid); VM_free(vm); DataWin_free(dw); return out;
}

static void pair(int kind, const Case *k) {
    Outcome a = run(kind, k, false, false), b = run(kind, k, true, false);
    if (a.commands != b.commands || a.calls != b.calls || a.state != b.state)
        fprintf(stderr, "DIFF %s case %u: calls %u/%u state %d\n", codeNames[kind], checks, a.calls, b.calls, a.state == b.state);
    assert(a.commands == b.commands && a.calls == b.calls && a.state == b.state && (a.calls > 0 || kind == K_CONV || kind == K_FALL || kind == K_BOTTOM || kind == K_RED || kind == K_STEAM || kind == K_PAD || kind == K_PLUME));
    /* lavawaver's Draw stays bytecode, its script must not; the other two run no bytecode at all */
    unsigned expected = kind == K_LAVA ? 1 : 0;
    if (b.entries != expected) { fprintf(stderr, "INTERPRETED %s case %u (%u entries)\n", codeNames[kind], checks, b.entries); ++failures; }
    ++checks;
}

#define I(v) RValue_makeInt32(v)
#define R(v) RValue_makeReal((GMLReal)(v))
int main(int argc, char **argv) {
    assert(argc == 2); assetPath = argv[1];
    const Case lava[] = {
        {.a = R(0), .b = R(12), .c = R(3), .siner = R(0), .x = 0, .y = 400, .xscale = 1},
        {.a = I(17), .b = I(10), .c = I(4), .siner = I(5), .x = 13.25f, .y = 380.5f, .xscale = 1},
        {.a = R(1234.5), .b = R(-7.5), .c = R(-2.25), .siner = R(99), .x = -40, .y = 0, .xscale = 2},
        {.a = I(2147483646), .b = I(9), .c = I(1), .siner = R(1), .x = 5, .y = 5, .xscale = -1}, /* a wraps as int32 */
        {.a = R(3), .b = I(0), .c = R(2), .siner = R(1), .x = 5, .y = 5, .xscale = 1},            /* a / 0 */
    };
    const Case anti[] = {
        {.siner = R(0), .x = 100, .y = 200, .xscale = 1},
        {.siner = I(37), .x = 10.5f, .y = 33.75f, .xscale = 2.5f},
        {.siner = R(-12.3), .x = -5, .y = 0, .xscale = -1},
        {.siner = I(2147483647), .x = 1, .y = 1, .xscale = 1}, /* siner wraps */
    };
    const Case rect[] = {
        {.rect = {R(0), R(0), R(320), R(240)}, .siner = R(0), .xscale = 1},
        {.rect = {I(330), I(250), I(-10), I(-10)}, .siner = R(0), .xscale = 1},   /* both swapped, integers */
        {.rect = {R(5.5), I(9), I(5), R(9.0000001)}, .siner = R(0), .xscale = 1}, /* within epsilon: no swap */
        {.rect = {R(-1), R(7), R(-3), R(2)}, .siner = R(0), .xscale = 1},
    };
    for (size_t i = 0; i < sizeof(lava) / sizeof(lava[0]); ++i) pair(K_LAVA, &lava[i]);
    for (size_t i = 0; i < sizeof(anti) / sizeof(anti[0]); ++i) pair(K_ANTI, &anti[i]);
    for (size_t i = 0; i < sizeof(rect) / sizeof(rect[0]); ++i) pair(K_RECT, &rect[i]);
    const Case conv[] = {
        {.siner = R(0), .x = 40, .y = 60, .xscale = 3, .yscale = 2},
        {.siner = R(0), .x = 10.5f, .y = -3.25f, .xscale = 1, .yscale = 7, .alpha = 0.5f},
        {.siner = R(0), .x = 0, .y = 0, .xscale = 2.5f, .yscale = 1.0000001f}, /* fractional: ceil, and within epsilon */
        {.siner = R(0), .x = 0, .y = 0, .xscale = -2, .yscale = 3},             /* draws nothing: calls 0 */
    };
    for (size_t i = 0; i < sizeof(conv) / sizeof(conv[0]); ++i) pair(K_CONV, &conv[i]);
    const Case glow[] = {
        {.ap = R(0), .alpha = 0.1f, .direction = 90, .speed = 0.5f},
        {.ap = I(0), .alpha = 0.5f, .direction = 359, .speed = 1}, /* ap set to 1 */
        {.ap = R(1), .alpha = 0.3f, .direction = 0, .speed = 0},
        {.ap = R(1), .alpha = 0.025f, .direction = 45, .speed = 2}, /* instance_destroy() (traced, not run: the fixture has no room) */
        {.ap = R(0.0000001), .alpha = 0.2f, .direction = 180, .speed = 0.25f}, /* == 0 within epsilon */
    };
    for (size_t i = 0; i < sizeof(glow) / sizeof(glow[0]); ++i) pair(K_GLOW, &glow[i]);
    const Case fall[] = {
        {.siner = R(0), .x = 100, .y = 20, .xscale = 1, .yscale = 1},
        {.siner = I(7), .x = 100, .y = 20, .xscale = 1, .yscale = 4},
        {.siner = R(12.5), .x = 10, .y = 0, .xscale = 5, .yscale = 1},
        {.siner = R(3), .x = 10, .y = 0, .xscale = 4, .yscale = 3},
        {.siner = R(99), .x = -3.5f, .y = 7.25f, .xscale = 2.5f, .yscale = 3.5f},  /* fractional: break leaves i */
        {.siner = I(2147483647), .x = 0, .y = 0, .xscale = 3, .yscale = 2},        /* siner wraps */
        {.siner = R(1), .x = 0, .y = 0, .xscale = 0.5f, .yscale = 0.5f},           /* only siner */
    };
    for (size_t i = 0; i < sizeof(fall) / sizeof(fall[0]); ++i) pair(K_FALL, &fall[i]);
    /* cog: ck in .ap, cogno in .a, offx/offy in .b/.c */
    const Case cog[] = {
        {.ap = R(0), .a = R(8), .b = R(-10), .c = R(-10), .siner = R(0), .x = 100, .y = 80, .xscale = 1, .yscale = 1},
        {.ap = I(1), .a = I(6), .b = I(0), .c = R(2.5), .siner = I(30), .x = 40.5f, .y = 7, .xscale = 2, .yscale = 2},
        {.ap = R(2), .a = R(5), .b = R(1), .c = R(1), .siner = R(-17.25), .x = 0, .y = 0, .xscale = 1.5f, .yscale = 0.75f},
        {.ap = R(0), .a = R(0), .b = R(0), .c = R(0), .siner = I(2147483645), .x = 3, .y = 3, .xscale = 3, .yscale = 3}, /* no teeth; siner wraps */
        {.ap = R(0), .a = R(7.5), .b = R(0), .c = R(0), .siner = R(1), .x = 3, .y = 3, .xscale = 1.9999999f, .yscale = 1}, /* >= 2 within epsilon */
    };
    for (size_t i = 0; i < sizeof(cog) / sizeof(cog[0]); ++i) pair(K_COG, &cog[i]);
    const Case bottom[] = {
        {.siner = R(0), .x = 20, .y = 100, .xscale = 1, .room = 12},
        {.siner = I(5), .x = 20, .y = 100, .xscale = 6, .room = 171},
        {.siner = R(3), .x = -5.5f, .y = 1, .xscale = 4.5f, .room = 171},
        {.siner = R(3), .x = 200, .y = 1, .xscale = -5, .room = 171},
        {.siner = R(3), .x = 200, .y = 1, .xscale = -0.5f, .room = 0},
        {.siner = R(1), .x = 0, .y = 0, .xscale = 0, .room = 171},
    };
    for (size_t i = 0; i < sizeof(bottom) / sizeof(bottom[0]); ++i) pair(K_BOTTOM, &bottom[i]);
    const Case red[] = {
        {.siner = R(0), .x = 10, .y = 10, .yscale = 1, .xscale = 1},
        {.siner = I(40), .x = 10, .y = 10, .yscale = 5, .xscale = 1},
        {.siner = R(-3.5), .x = 1.25f, .y = -8, .yscale = 2.5f, .xscale = 1},
        {.siner = R(2), .x = 0, .y = 0, .yscale = -1, .xscale = 1},
    };
    for (size_t i = 0; i < sizeof(red) / sizeof(red[0]); ++i) pair(K_RED, &red[i]);
    const Case edge[] = { /* Star Blazing: part 40, w0 640, h0 480 */
        {.a = R(40), .b = R(640), .c = R(17), .ap = R(10), .siner = R(4), .rect = {R(480), R(0.1), I(5)}, .x = 300, .alpha = 1},
        {.a = R(40), .b = R(640), .c = R(254), .ap = R(629), .siner = R(4), .rect = {R(480), R(0.1), I(5)}, .x = 798, .alpha = 0.5f},
        {.a = R(40), .b = R(640), .c = I(255), .ap = R(684), .siner = R(-4), .rect = {R(480), R(0.1), I(5)}, .x = 2, .alpha = 0.5f},
        {.a = R(0), .b = I(333), .c = R(0), .ap = R(0), .siner = R(2.5), .rect = {I(7), R(0), R(5)}, .x = -1.5f, .alpha = 0.75f},
        {.a = R(3.5), .b = R(100.25), .c = R(-3), .ap = I(700), .siner = I(801), .rect = {R(1), R(2), R(5)}, .x = 0, .alpha = 1},
        {.a = R(1e-9), .b = R(9), .c = R(1), .ap = R(1), .siner = R(0), .rect = {R(1), R(1), R(5)}, .x = 10, .alpha = 1},
    };
    for (size_t i = 0; i < sizeof(edge) / sizeof(edge[0]); ++i) pair(K_EDGE, &edge[i]);
    const Case edgeFlash[] = { /* the white flash and the cue stay the bytecode's; a string anywhere declines */
        {.a = R(40), .b = R(640), .c = R(1), .ap = R(630), .siner = R(4), .rect = {R(480), R(0.1), I(5)}, .x = 300, .alpha = 1},
        {.a = R(40), .b = R(640), .c = R(1), .ap = R(670), .siner = R(4), .rect = {R(480), R(0.1), I(5)}, .x = 300, .alpha = 1},
        {.a = R(40), .b = R(640), .c = R(1), .ap = R(683), .siner = R(4), .rect = {R(480), R(0.1), I(5)}, .x = 300, .alpha = 1},
        {.a = R(40), .b = R(640), .c = RValue_makeString("1"), .ap = R(1), .siner = R(4), .rect = {R(480), R(0.1), I(5)}, .x = 300, .alpha = 1},
        {.a = R(40), .b = R(640), .c = R(1), .ap = R(1), .siner = R(NAN), .rect = {R(480), R(0.1), I(5)}, .x = 300, .alpha = 1},
    };
    for (size_t i = 0; i < sizeof(edgeFlash) / sizeof(edgeFlash[0]); ++i) { run(K_EDGE, &edgeFlash[i], true, true); ++checks; }
    const Case steam[] = {  /* size in .a, image_angle in .direction */
        {.a = R(1), .alpha = 1, .direction = 0, .xscale = 1},
        {.a = I(2), .alpha = 0.15f, .direction = 357, .xscale = 1},  /* destroyed, then turned */
        {.a = R(0.3), .alpha = 0.17f, .direction = 12.5f, .xscale = 1}, /* 0.1 within epsilon? */
    };
    for (size_t i = 0; i < sizeof(steam) / sizeof(steam[0]); ++i) pair(K_STEAM, &steam[i]);
    const Case pad[] = {  /* btime, con, goldshift in .a, .b, .c */
        {.a = R(10), .b = R(0), .c = R(0), .xscale = 1},
        {.a = I(-2147483647 - 1), .b = I(3), .c = I(0), .xscale = 1}, /* btime wraps */
        {.a = R(0), .b = R(7), .c = R(2), .xscale = 1},
        {.a = R(0), .b = R(1.5), .c = R(0.5), .xscale = 1},
    };
    for (size_t i = 0; i < sizeof(pad) / sizeof(pad[0]); ++i) pair(K_PAD, &pad[i]);
    const Case plume[] = {  /* t, aa in .a, .b; image_angle in .direction */
        {.a = R(0), .b = R(3), .alpha = 1, .direction = 10, .xscale = 0.5f, .yscale = 0.5f},
        {.a = I(7), .b = I(-4), .alpha = 0.09f, .direction = 0, .xscale = 1, .yscale = 1},  /* fades and is destroyed */
        {.a = R(6.5), .b = R(0.25), .alpha = 0.5f, .direction = 359.5f, .xscale = 2, .yscale = 1},
        {.a = I(2147483647), .b = R(1), .alpha = 0.5f, .direction = 1, .xscale = 1, .yscale = 1}, /* t wraps */
    };
    for (size_t i = 0; i < sizeof(plume) / sizeof(plume[0]); ++i) pair(K_PLUME, &plume[i]);
    /* Left to the bytecode, with nothing changed first. */
    const Case lavaDecline[] = {
        {.a = RValue_makeString("3"), .b = R(12), .c = R(3), .siner = R(0), .xscale = 1},
        {.a = R(0), .b = RValue_makeString("12"), .c = R(3), .siner = R(0), .xscale = 1},
        {.a = R(NAN), .b = R(12), .c = R(3), .siner = R(0), .xscale = 1},
        {.a = R(0), .b = R(12), .c = RValue_makeUndefined(), .siner = R(0), .xscale = 1},
    };
    const Case antiDecline[] = {{.siner = RValue_makeString("1"), .xscale = 1}, {.siner = R(INFINITY), .xscale = 1}};
    const Case rectDecline[] = {{.rect = {RValue_makeString("0"), R(0), R(1), R(1)}, .siner = R(0), .xscale = 1},
                                {.rect = {R(0), R(NAN), R(1), R(1)}, .siner = R(0), .xscale = 1}};
    for (size_t i = 0; i < 4; ++i) { run(K_LAVA, &lavaDecline[i], true, true); ++checks; }
    for (size_t i = 0; i < 2; ++i) { run(K_ANTI, &antiDecline[i], true, true); ++checks; }
    for (size_t i = 0; i < 2; ++i) { run(K_RECT, &rectDecline[i], true, true); ++checks; }
    const Case convDecline[] = {{.siner = R(0), .xscale = 100, .yscale = 50}, {.siner = R(0), .xscale = INFINITY, .yscale = 1}};
    for (size_t i = 0; i < 2; ++i) { run(K_CONV, &convDecline[i], true, true); ++checks; }
    const Case glowDecline[] = {{.ap = RValue_makeString("0"), .alpha = 0.5f}, {.ap = RValue_makeUndefined(), .alpha = 0.5f}};
    for (size_t i = 0; i < 2; ++i) { run(K_GLOW, &glowDecline[i], true, true); ++checks; }
    const Case fallDecline[] = {{.siner = RValue_makeString("1"), .xscale = 2, .yscale = 2}, {.siner = R(0), .xscale = 100, .yscale = 100}};
    for (size_t i = 0; i < 2; ++i) { run(K_FALL, &fallDecline[i], true, true); ++checks; }
    const Case cogDecline[] = {{.ap = RValue_makeString("0"), .a = R(4), .b = R(0), .c = R(0), .siner = R(0), .xscale = 1, .yscale = 1},
                               {.ap = R(0), .a = R(4), .b = RValue_makeUndefined(), .c = R(0), .siner = R(0), .xscale = 1, .yscale = 1}};
    for (size_t i = 0; i < 2; ++i) { run(K_COG, &cogDecline[i], true, true); ++checks; }
    const Case edgeDecline[] = {{.siner = RValue_makeString("0"), .xscale = 3, .yscale = 3}, {.siner = R(NAN), .xscale = 3, .yscale = 3}};
    for (size_t i = 0; i < 2; ++i) { run(K_BOTTOM, &edgeDecline[i], true, true); run(K_RED, &edgeDecline[i], true, true); checks += 2; }
    const Case steamDecline[] = {{.a = RValue_makeString("1"), .alpha = 1, .xscale = 1}, {.a = RValue_makeUndefined(), .alpha = 1, .xscale = 1}};
    for (size_t i = 0; i < 2; ++i) { run(K_STEAM, &steamDecline[i], true, true); ++checks; }
    const Case plumeDecline[] = {{.a = R(0), .b = RValue_makeString("2"), .alpha = 1, .xscale = 1}, {.a = RValue_makeUndefined(), .b = R(1), .alpha = 1, .xscale = 1}};
    for (size_t i = 0; i < 2; ++i) { run(K_PLUME, &plumeDecline[i], true, true); ++checks; }
    /* A pad mid-bounce (con 1, 2, 4, 5, 6 or 8), one with goldshift == 1, and odd values: the bytecode's. */
    const Case padDecline[] = {
        {.a = R(0), .b = R(1), .c = R(0), .xscale = 1}, {.a = R(0), .b = I(2), .c = R(0), .xscale = 1}, {.a = R(0), .b = R(4), .c = R(0), .xscale = 1},
        {.a = R(0), .b = R(5.0000001), .c = R(0), .xscale = 1}, {.a = R(0), .b = R(6), .c = R(0), .xscale = 1}, {.a = R(0), .b = R(8), .c = R(0), .xscale = 1},
        {.a = R(0), .b = R(0), .c = R(1), .xscale = 1}, {.a = RValue_makeString("3"), .b = R(0), .c = R(0), .xscale = 1},
        {.a = R(0), .b = RValue_makeUndefined(), .c = R(0), .xscale = 1},
    };
    for (size_t i = 0; i < sizeof(padDecline) / sizeof(padDecline[0]); ++i) { run(K_PAD, &padDecline[i], true, true); ++checks; }
    if (failures) { fprintf(stderr, "FAIL: %u Hotland cases still interpreted\n", failures); return 1; }
    printf("PASS: %u Hotland and Waterfall cases preserve calls, arguments and variables\n", checks); return 0;
}
