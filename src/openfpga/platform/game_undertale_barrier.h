/* The barrier before Asgore's last room (room_castle_barrier): about a
 * hundred obj_finalbarrier instances, each drawing one large rectangle in a
 * colour that cycles. Their Draw and its scr_colorcycle are about 16,000
 * operations a frame there, interpreted. Included by game_undertale.c after
 * game_undertale_hotland.h; uses writer.h's uw* arithmetic and hotland.h's
 * hlNumber, hlFillRectangle and resolved draw_set_color, i and color.
 *
 * Rewritten from this game's bytecode (BS_DISASM), which is the reference:
 * the same built-in calls in the same order, i and the arrays c and u
 * written as the bytecode writes them (i through the instance, the array
 * elements through VM_arraySet, so a shared array is copied first as the
 * interpreter would), literal stores as reals. Every read is checked first,
 * so a decline writes nothing. */

enum { BR_C, BR_U, BR_M, BR_VAR_COUNT };
static int32_t brVars[BR_VAR_COUNT];
static BuiltinFunc brMakeColor;

static bool brResolve(VMContext *ctx) {
    if (barrierResolved != 0) return barrierResolved > 0;
    barrierResolved = -1;
    if (!hlResolve(ctx)) return false;
    static const char *const names[BR_VAR_COUNT] = { "c", "u", "m" };
    for (int i = 0; i < BR_VAR_COUNT; i++) if ((brVars[i] = utScopedVarID(ctx, names[i], INSTANCE_SELF)) < 0) return false;
    if ((brMakeColor = VM_findBuiltin(ctx, "make_color_rgb")) == NULL) return false;
    barrierResolved = 1;
    return true;
}

/* The three numbers of self's array var, or false. */
static bool brTriple(Instance *self, int var, RValue out[3]) {
    RValue array = Instance_getSelfVar(self, brVars[var]);
    if (array.type != RVALUE_ARRAY || array.array == NULL || GMLArray_length1D(array.array) < 3) return false;
    for (int k = 0; k < 3; k++) if (!hlNumber(out[k] = GMLArray_get(array.array, k))) return false;
    return true;
}

static void brArraySet(VMContext *ctx, Instance *self, int var, int32_t index, RValue value) {
    RValue *slot = IntRValueHashMap_findSlot(&self->selfVars, brVars[var]);
    requireMessage(slot != NULL, "barrier: array checked a moment ago is gone");
    value.gmlStackType = GML_TYPE_VARIABLE;
    VM_arraySet(ctx, slot, index, value);
}

/* scr_colorcycle:
 *
 *     for (i = 0; i < 3; i += 1) {
 *         if (c[i] < 10) u[i] = 1
 *         if (c[i] > 250) u[i] = 0
 *         if (u[i] == 1) c[i] += 2 else c[i] -= 3
 *     }
 *     color = make_color_rgb(c[0], c[1], c[2])
 *
 * i is the instance's own variable. Numbers only, in arrays of at least
 * three; anything else is the bytecode's. */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool brColorCycle(VMContext *ctx, Instance *self) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    RValue c[3], u[3];
    if (!brTriple(self, BR_C, c) || !brTriple(self, BR_U, u)) return false;
    RValue i = RValue_makeReal(0);
    i.gmlStackType = GML_TYPE_VARIABLE;
    Instance_setSelfVar(self, hlVars[HL_I], i);
    for (int32_t k = 0; uwCompare(ctx, i, RValue_makeInt32(3)) < 0; k++) {
        if (uwCompare(ctx, c[k], RValue_makeInt32(10)) < 0) { u[k] = RValue_makeReal(1); brArraySet(ctx, self, BR_U, k, u[k]); }
        if (uwCompare(ctx, c[k], RValue_makeInt32(250)) > 0) { u[k] = RValue_makeReal(0); brArraySet(ctx, self, BR_U, k, u[k]); }
        c[k] = uwCompare(ctx, u[k], RValue_makeInt32(1)) == 0 ? uwAdd(c[k], RValue_makeInt32(2)) : uwSub(c[k], RValue_makeInt32(3));
        brArraySet(ctx, self, BR_C, k, c[k]);
        i = uwAdd(i, RValue_makeInt32(1));
        i.gmlStackType = GML_TYPE_VARIABLE;
        Instance_setSelfVar(self, hlVars[HL_I], i);
    }
    RValue args[3] = { c[0], c[1], c[2] };
    for (int k = 0; k < 3; k++) args[k].gmlStackType = GML_TYPE_VARIABLE;
    RValue color = brMakeColor(ctx, args, 3);
    color.gmlStackType = GML_TYPE_VARIABLE;
    Instance_setSelfVar(self, hlVars[HL_COLOR], color);
    RValue_free(&color);
    return true;
}

static bool colorCycleScript(VMContext *ctx, RValue *args, int32_t argCount, RValue *result) {
    (void) args; (void) argCount;
    Instance *self = ctx->currentCallFrame->self;
    if (self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || ctx->runner == NULL ||
        !isfinite(ctx->runner->mathEpsilon) || !brResolve(ctx) || !brColorCycle(ctx, self)) return false;
    *result = hlFallthrough(ctx);
    return true;
}

/* obj_finalbarrier's Draw:
 *
 *     script_execute(29)    (scr_colorcycle)
 *     draw_set_color(color)
 *     ossafe_fill_rectangle(x, y, room_width / 2 + room_width / m, room_height / 2 + room_height / m)
 *
 * Taken here only while both scripts' stand-ins are installed (the same
 * bytecode); a rectangle that is not all finite numbers (m of 0) is left to
 * the bytecode. */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool finalBarrierDraw(VMContext *ctx) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    Instance *self = ctx->currentCallFrame->self;
    if (self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || ctx->runner == NULL ||
        !isfinite(ctx->runner->mathEpsilon) || !brResolve(ctx) || ctx->nativeScript == NULL) return false;
    if (ctx->dataWin->scpt.count <= 29) return false;
    int32_t cycle = ctx->dataWin->scpt.scripts[29].codeId;
    if (cycle < 0 || (uint32_t) cycle >= ctx->dataWin->code.count || ctx->nativeScript[cycle] != colorCycleScript) return false;
    ptrdiff_t slot = shgeti(ctx->codeIndexByName, "gml_Script_ossafe_fill_rectangle");
    if (slot < 0 || ctx->nativeScript[ctx->codeIndexByName[slot].value] != ossafeFillRectangle) return false;
    RValue c[3], u[3];
    if (!brTriple(self, BR_C, c) || !brTriple(self, BR_U, u)) return false;
    RValue m = Instance_getSelfVar(self, brVars[BR_M]);
    RValue x = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_X, "x", -1);
    RValue y = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_Y, "y", -1);
    RValue width = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_ROOM_WIDTH, "room_width", -1);
    RValue height = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_ROOM_HEIGHT, "room_height", -1);
    RValue osType = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_OS_TYPE, "os_type", -1);
    if (!hlNumber(m) || !hlNumber(x) || !hlNumber(y) || !hlNumber(width) || !hlNumber(height) || !hlNumber(osType)) return false;
    RValue rect[4] = {
        x,
        y,
        uwAdd(uwDiv(width, RValue_makeReal(2)), uwDiv(width, m)),
        uwAdd(uwDiv(height, RValue_makeReal(2)), uwDiv(height, m)),
    };
    if (!hlNumber(rect[2]) || !hlNumber(rect[3])) return false;
    bool cycled = brColorCycle(ctx, self);
    requireMessage(cycled, "barrier: scr_colorcycle refused arrays already checked");
    RValue color = Instance_getSelfVar(self, hlVars[HL_COLOR]);
    hlDiscard(ctx, HL_FN_COLOR, &color, 1);
    for (int k = 0; k < 4; k++) rect[k].gmlStackType = GML_TYPE_VARIABLE;
    bool drawn = hlFillRectangle(ctx, rect, 4);
    requireMessage(drawn, "barrier: ossafe_fill_rectangle refused numbers already checked");
    return true;
}
