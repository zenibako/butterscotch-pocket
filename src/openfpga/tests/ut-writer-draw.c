/* Undertale's obj_base_writer Draw (game_undertale_writer.h) against the game's
 * own bytecode, on the real data.win: the same built-in calls with the same
 * arguments in the same order, the same random sequence, the same variables
 * (self and global) and alarms. Cases the stand-in takes must run no bytecode
 * of the event (a stand-in that silently declines fails); cases it leaves to
 * the bytecode must decline before changing anything. */
#ifdef NDEBUG
#undef NDEBUG /* These executables must retain their behavioral checks. */
#endif
#include "../../vm.c"
#include "of_native.h"
#include "of_game.h"
#include <assert.h>

static const char *assetPath;
static const char *writerName = "gml_Object_obj_base_writer_Draw_0";
static unsigned writerEntries, calls;
static bool observe;
static uint64_t trace;
enum { T_FONT, T_COLOR, T_TEXT, T_SURFACE, T_RANDOM, T_ROUND, T_REAL, T_DESTROY, T_COUNT };
static const char *builtins[T_COUNT] = {"draw_set_font", "draw_set_color", "draw_text_transformed", "surface_get_width",
                                        "random", "round", "real", "instance_destroy"};
static BuiltinFunc originals[T_COUNT];
__attribute__((no_instrument_function)) void __cyg_profile_func_enter(void *fn, void *caller) {
    (void)caller;
    if (observe && fn == (void *)executeBytecodeInstructions) ++writerEntries;
}
__attribute__((no_instrument_function)) void __cyg_profile_func_exit(void *fn, void *caller) { (void)fn; (void)caller; }
static void word(uint64_t x) { trace = (trace ^ x) * 1099511628211ULL; }
static void value(RValue x) {
    word(x.type);
    if (x.type == RVALUE_STRING) {
        word(1);
        for (const unsigned char *p = (const unsigned char *)x.string; *p; ++p) word(*p);
        word(0);
    } else if (x.type == RVALUE_ARRAY) {
        word(2); int n = GMLArray_length1D(x.array); word(n);
        for (int i = 0; i < n; ++i) value(GMLArray_get(x.array, i));
    } else if (x.type == RVALUE_UNDEFINED) word(3);
    else if (x.type == RVALUE_INT32) { word(5); word((uint32_t)x.int32); }
    else { double d = (double)RValue_toReal(x); uint64_t bits; memcpy(&bits, &d, 8); word(4); word(bits); }
}
static RValue traced(int which, VMContext *vm, RValue *args, int32_t n) {
    ++calls; word(which); word(n);
    for (int i = 0; i < n; ++i) value(args[i]);
    if (getenv("UTW_V")) { fprintf(stderr, "  %s(", builtins[which]); for (int i = 0; i < n; ++i) { if (args[i].type == RVALUE_STRING) fprintf(stderr, "s'%s' ", args[i].string); else fprintf(stderr, "t%d:%.9g ", args[i].type, (double)RValue_toReal(args[i])); } fprintf(stderr, ")\n"); }
    RValue result;
    if (which == T_SURFACE) result = RValue_makeReal(640);
    else if (which == T_FONT || which == T_COLOR || which == T_TEXT || which == T_DESTROY) result = RValue_makeUndefined();
    else result = originals[which](vm, args, n);
    value(result); return result;
}
#define WRAP(n) static RValue trace##n(VMContext *vm, RValue *a, int32_t c) { return traced(n, vm, a, c); }
WRAP(0) WRAP(1) WRAP(2) WRAP(3) WRAP(4) WRAP(5) WRAP(6) WRAP(7)
static BuiltinFunc wrappers[T_COUNT] = {trace0, trace1, trace2, trace3, trace4, trace5, trace6, trace7};
static void set(VMContext *vm, Instance *inst, const char *name, RValue x) {
    Instance_setSelfVar(inst, VM_getOrAllocateVarID(vm, name), x);
}
static uint64_t stateHash(VMContext *vm, Instance *self) {
    uint64_t saved = trace, state = 0;
    for (uint32_t i = 0; i < self->selfVars.capacity; ++i) {
        IntRValueEntry *e = &self->selfVars.entries[i]; if (e->key == INT_RVALUE_HASHMAP_EMPTY_KEY) continue;
        trace = 1469598103934665603ULL;
        const char *name = VM_getVariableNameByVarId(vm, e->key);
        for (const char *p = name; *p; ++p) word((unsigned char)*p);
        value(e->value); state ^= trace;
    }
    trace = saved; return state;
}
typedef struct { uint64_t commands, state, global; unsigned calls, entries; Random random; int alarms[12]; } Outcome;
typedef struct { const char *text; int scenario; } Case;
static unsigned checks, failures;

static Outcome run(const char *text, int pos, int scenario, bool native, bool decline) {
    DataWinParserOptions opts = {0};
    opts.parseGen8 = opts.parseScpt = opts.parseCode = opts.parseVari = opts.parseFunc = opts.parseStrg = true;
    DataWin *dw = DataWin_parse(assetPath, opts); assert(dw);
    Runner r = {0}; Renderer renderer = {0}; r.dataWin = dw; r.mathEpsilon = GML_MATH_EPSILON;
    r.renderer = &renderer; r.random = Random_create(7); r.pendingRoom = -1;
    r.defaultCameras[0].allocated = true; r.defaultCameras[0].viewWidth = 320; r.defaultCameras[0].viewHeight = 240; /* display_scale 2 */
    VMContext *vm = VM_create(dw); r.vmContext = vm; vm->runner = &r;
    Instance *self = Instance_create(100001, 10, 0, 0); CallFrame caller = {0}; caller.self = self; vm->currentCallFrame = &caller;
    Instance *global = Instance_create(0, STRUCT_OBJECT_INDEX, 0, 0); vm->globalScopeInstance = global;
    const char *num[] = {"vtext", "writingx", "writingy", "writingxend", "vspacing", "myx", "myy", "mycolor", "myfont",
                         "shake", "spacing", "htextscale", "vtextscale", "halt", "stringno", "textspeed"};
    double val[] = {0, 20, 20, 290, 18, 3, 4, 16777215, 2, 0, 8, 1, 1, 0, 0, 2};
    for (unsigned i = 0; i < sizeof(val) / sizeof(val[0]); ++i) set(vm, self, num[i], RValue_makeReal(val[i]));
    set(vm, self, "writingx", RValue_makeInt32(20)); /* an integer, as most writers set it */
    set(vm, self, "stringpos", RValue_makeReal(pos));
    set(vm, self, "originalstring", RValue_makeString(text));
    GMLArray *pages = GMLArray_create(dw, 3);
    GMLArray_set(pages, 0, RValue_makeString(text));
    GMLArray_set(pages, 1, RValue_makeString("* Next page./"));
    GMLArray_set(pages, 2, RValue_makeString("%%"));
    set(vm, self, "mystring", RValue_makeArray(pages)); GMLArray_decRef(pages);
    set(vm, global, "language", RValue_makeString("en"));
    set(vm, global, "typer", RValue_makeReal(4));
    set(vm, global, "faceemotion", RValue_makeReal(0));
    set(vm, global, "facechoice", RValue_makeReal(0));
    set(vm, global, "facechange", RValue_makeReal(0));
    for (int i = 0; i < 12; ++i) self->alarm[i] = 7 + i;
    self->activeAlarmMask = 4095;
    switch (scenario) {
        case 1: set(vm, global, "typer", RValue_makeInt32(18)); break;
        case 2: set(vm, self, "myfont", RValue_makeInt32(8)); break;
        case 3: set(vm, self, "myfont", RValue_makeReal(9)); break;
        case 4: set(vm, self, "shake", RValue_makeReal(1)); break;
        case 5: set(vm, self, "shake", RValue_makeInt32(38)); break;
        case 6: set(vm, self, "writingxend", RValue_makeReal(40)); break; /* line wraps */
        case 7: set(vm, self, "spacing", RValue_makeInt32(9)); set(vm, self, "myx", RValue_makeInt32(3)); break;
        case 8: set(vm, self, "htextscale", RValue_makeReal(2)); set(vm, self, "vtextscale", RValue_makeReal(0.5)); break;
        /* left to the bytecode */
        case 20: set(vm, self, "vtext", RValue_makeReal(1)); break;
        case 21: set(vm, global, "language", RValue_makeString("ja")); break;
        case 22: set(vm, self, "shake", RValue_makeReal(39)); break;
        case 23: set(vm, self, "spacing", RValue_makeString("8")); break;
        case 24: r.mathEpsilon = NAN; break;
        default: break;
    }
    for (int i = 0; i < T_COUNT; ++i) {
        originals[i] = VM_findBuiltin(vm, builtins[i]); assert(originals[i]);
        shput(vm->builtinMap, builtins[i], wrappers[i]);
        for (uint32_t j = 0; j < dw->func.functionCount; ++j)
            if (!strcmp(dw->func.functions[j].name, builtins[i])) vm->funcCallCache[j].builtin = (void *)wrappers[i];
    }
    if (native) {
        unsetenv("BS_NO_NATIVE");
        ofNativeInstall(&r);
        bool found = false;
        for (size_t i = 0; i < ofGame.nativeCount; ++i) {
            const OfNativeCode *entry = &ofGame.natives[i];
            if (strcmp(entry->name, writerName)) continue;
            found = true;
            /* Negative registration controls: any other bytecode keeps the interpreter. */
            assert(!VM_setNativeCode(vm, entry->name, entry->length + 4, entry->hash, entry->native));
            assert(!VM_setNativeCode(vm, entry->name, entry->length, entry->hash ^ 1, entry->native));
            assert(VM_setNativeCode(vm, entry->name, entry->length, entry->hash, entry->native));
        }
        assert(found);
    }
    trace = 1469598103934665603ULL; calls = writerEntries = 0;
    int code = findCodeIndexByName(vm, writerName);
    observe = true;
    if (decline) {
        assert(native && vm->nativeCode && vm->nativeCode[code]);
        uint64_t beforeSelf = stateHash(vm, self), beforeGlobal = stateHash(vm, global);
        bool accepted = vm->nativeCode[code](vm);
        assert(!accepted);
        assert(calls == 0 && writerEntries == 0);
        assert(stateHash(vm, self) == beforeSelf && stateHash(vm, global) == beforeGlobal);
        Random initial = Random_create(7); assert(!memcmp(&r.random, &initial, sizeof(initial)));
    } else {
        RValue result = VM_executeCode(vm, code, self, NULL, CODE_NOT_RELATED_TO_EVENTS, CODE_NOT_RELATED_TO_EVENTS, CODE_NOT_RELATED_TO_EVENTS, 0);
        RValue_free(&result);
    }
    observe = false;
    Outcome out = {.commands = trace, .calls = calls, .entries = writerEntries, .random = r.random};
    memcpy(out.alarms, self->alarm, sizeof(out.alarms));
    trace = 1469598103934665603ULL;
    out.state = stateHash(vm, self);
    out.global = stateHash(vm, global);
    Instance_free(self); Instance_free(global); vm->currentCallFrame = NULL; vm->globalScopeInstance = NULL;
    VM_free(vm); DataWin_free(dw); return out;
}

/* fast: the stand-in must take the case without running the event's bytecode. */
static void pair(const char *text, int pos, int scenario, bool fast) {
    Outcome a = run(text, pos, scenario, false, false), b = run(text, pos, scenario, true, false);
    if (a.commands != b.commands || a.calls != b.calls || a.state != b.state || a.global != b.global)
        fprintf(stderr, "DIFF scenario %d pos %d \"%s\": calls %u/%u state %d global %d\n", scenario, pos, text, a.calls, b.calls,
                a.state == b.state, a.global == b.global);
    assert(a.commands == b.commands && a.calls == b.calls && a.state == b.state && a.global == b.global);
    assert(!memcmp(&a.random, &b.random, sizeof(a.random)) && !memcmp(a.alarms, b.alarms, sizeof(a.alarms)));
    assert(a.entries >= 1);
    if (fast && b.entries != 0) { fprintf(stderr, "INTERPRETED scenario %d pos %d \"%s\"\n", scenario, pos, text); ++failures; }
    ++checks;
}

int main(int argc, char **argv) {
    assert(argc == 2); assetPath = argv[1];
    static const char *const texts[] = {
        "* Howdy^1! I'm FLOWEY./",
        "* Hmm.../%",
        "\\E2* You're new to the&  UNDERGROUND^2, aren'tcha?/",
        "* \\RDown\\W here^1, LOVE is&  shared through.../^",
        "\\F1\\E0* Ready?^1 Here we go!/*",
        "* \\YYellow\\X \\BBlue\\O \\LLight\\P \\pPink\\G!/",
        "* \\SStill plain.^0 Odd.%%",
        "* Wait^0/",
        "* Short%",
        "* lilI!.SD?A'wmisjQMLKC.!OWITPRAHBGF?'J/",
    };
    for (size_t t = 0; t < sizeof(texts) / sizeof(texts[0]); ++t) {
        int length = (int)strlen(texts[t]);
        for (int pos = 0; pos <= length + 2; ++pos) pair(texts[t], pos, 0, !strchr(texts[t], '%') || pos < (int)(strchr(texts[t], '%') - texts[t]) + 1);
    }
    const char *mixed = "* lilI!.SD?A'wmisjQMLKC.!OWITPRAHBGF?'J and more words&to wrap/";
    for (int s = 1; s <= 8; ++s)
        for (int pos = 1; pos <= (int)strlen(mixed); pos += 3) pair(mixed, pos, s, true);
    /* Left to the bytecode, with nothing changed first. */
    for (int s = 20; s <= 24; ++s) { run(mixed, 12, s, true, true); ++checks; }
    static const char *const declined[] = { "* \\Cchoice/", "* \\TPpapyrus/", "* \\z4 icon/", "* caf\xc3\xa9/", "* \\E?/", "* \\Q/" };
    for (size_t i = 0; i < sizeof(declined) / sizeof(declined[0]); ++i) { run(declined[i], 12, 0, true, true); ++checks; }
    if (failures) { fprintf(stderr, "FAIL: %u writer cases still interpreted\n", failures); return 1; }
    printf("PASS: %u Undertale writer cases preserve calls, state, alarms and RNG\n", checks); return 0;
}
