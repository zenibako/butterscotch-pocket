/* Native stand-ins for Hotland's lava (see of_native.c), included by
 * game_undertale.c after game_undertale_writer.h, whose uwAdd/uwSub/uwMul/
 * uwDiv/uwCompare arithmetic they share.
 *
 * Starting point: Cinnamon's gml_object_obj_true_lavawaver_draw_0,
 * gml_object_obj_true_antiwaver_draw_0 and gml_script_ossafe_fill_rectangle,
 * https://github.com/Project-Sunshine-Native/cinnamon-runner at 36d0a8f,
 * AGPL-3.0. Rewritten against this game's bytecode (BS_DISASM), which is the
 * reference: Cinnamon draws the lava's parts through the renderer itself;
 * here the same built-in calls are made with the same arguments in the same
 * order, so what is drawn, and how, is the bytecode's own.
 *
 * In room_fire7 the three are 24000 of the room's 26000 interpreted
 * operations a frame: scr_true_lavawaver's 640 draw_sprite_part calls a
 * lava strip, and each obj_true_antiwaver's eight translucent bands, each
 * one an ossafe_fill_rectangle call. */

enum { HL_FN_SIN, HL_FN_SPRITE_PART, HL_FN_RECTANGLE, HL_FN_ALPHA, HL_FN_COLOR, HL_FN_COUNT };
enum { HL_A, HL_SINER, HL_I, HL_VAR_COUNT };
static BuiltinFunc hlFn[HL_FN_COUNT];
static int32_t hlVars[HL_VAR_COUNT];

static bool hlResolve(VMContext *ctx) {
    if (hotlandVarsResolved != 0) return hotlandVarsResolved > 0;
    hotlandVarsResolved = -1;
    static const char *const functions[HL_FN_COUNT] = { "sin", "draw_sprite_part", "draw_rectangle", "draw_set_alpha", "draw_set_color" };
    static const char *const names[HL_VAR_COUNT] = { "a", "siner", "i" };
    for (int i = 0; i < HL_FN_COUNT; i++) if ((hlFn[i] = VM_findBuiltin(ctx, functions[i])) == NULL) return false;
    for (int i = 0; i < HL_VAR_COUNT; i++) hlVars[i] = VM_getOrAllocateVarID(ctx, names[i]);
    hotlandVarsResolved = 1;
    return true;
}

static bool hlNumber(RValue value) {
    return (value.type == RVALUE_INT32 || value.type == RVALUE_REAL) && isfinite(RValue_toReal(value));
}

static RValue hlCall(VMContext *ctx, int fn, RValue *args, int32_t count) {
    for (int32_t i = 0; i < count; i++) args[i].gmlStackType = GML_TYPE_VARIABLE;
    return hlFn[fn](ctx, args, count);
}

static void hlDiscard(VMContext *ctx, int fn, RValue *args, int32_t count) {
    RValue result = hlCall(ctx, fn, args, count);
    RValue_free(&result);
}

/* What a script that ends without exit returns. */
static RValue hlFallthrough(VMContext *ctx) {
    return DataWin_isVersionAtLeast(ctx->dataWin, 2, 3, 1, 0) ? RValue_makeUndefined() : RValue_makeReal(0.0);
}

/* ossafe_fill_rectangle(x1, y1, x2, y2):
 *
 *     if (x1 > x2) swap; if (y1 > y2) swap
 *     if (os_type == 14 || os_type == 12) { x2 += 1; y2 += 1 }
 *     draw_rectangle(x1, y1, x2, y2, 0)
 *
 * Numbers only; anything else is the bytecode's. */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool hlFillRectangle(VMContext *ctx, RValue *args, int32_t argCount) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    if (argCount < 4 || !isfinite(ctx->runner->mathEpsilon)) return false;
    for (int i = 0; i < 4; i++) if (!hlNumber(args[i])) return false;
    RValue osType = VMBuiltins_getVariable(ctx, ctx->currentCallFrame->self, BUILTIN_VAR_OS_TYPE, "os_type", -1);
    if (!hlNumber(osType)) return false;
    RValue x1 = args[0], y1 = args[1], x2 = args[2], y2 = args[3];
    if (uwCompare(ctx, x1, x2) > 0) { RValue t = x1; x1 = x2; x2 = t; }
    if (uwCompare(ctx, y1, y2) > 0) { RValue t = y1; y1 = y2; y2 = t; }
    if (uwCompare(ctx, osType, RValue_makeInt32(14)) == 0 || uwCompare(ctx, osType, RValue_makeInt32(12)) == 0) {
        x2 = uwAdd(x2, RValue_makeInt32(1));
        y2 = uwAdd(y2, RValue_makeInt32(1));
    }
    RValue call[5] = { x1, y1, x2, y2, RValue_makeInt32(0) };
    hlDiscard(ctx, HL_FN_RECTANGLE, call, 5);
    return true;
}

static bool ossafeFillRectangle(VMContext *ctx, RValue *args, int32_t argCount, RValue *result) {
    if (!hlResolve(ctx) || !hlFillRectangle(ctx, args, argCount)) return false;
    *result = hlFallthrough(ctx);
    return true;
}

/* scr_true_lavawaver(b, c), from obj_true_lavawaver's Draw:
 *
 *     a += 3
 *     for (i = 0; i < 40; i += 2) {
 *         a += 1; xx = x + sin(a / b) * c
 *         for (g = 0; g < 4; g += 1) {
 *             yy = y + i
 *             for (f = 0; f < 8; f += 1) { draw_sprite_part(sprite_index, image_index, 0, i, sprite_width, 2, xx, yy); yy += 40 }
 *             xx += 100
 *         }
 *     }
 *
 * The loop counters start from pushi 0 stored with pop.v.i, so they are reals. */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool trueLavawaver(VMContext *ctx, RValue *args, int32_t argCount, RValue *result) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    Instance *self = ctx->currentCallFrame->self;
    if (self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || argCount < 2 || !hlResolve(ctx)) return false;
    RValue b = args[0], c = args[1];
    RValue a = Instance_getSelfVar(self, hlVars[HL_A]);
    if (!hlNumber(a) || !hlNumber(b) || !hlNumber(c) || !isfinite(ctx->runner->mathEpsilon)) return false;
    RValue x = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_X, "x", -1);
    RValue y = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_Y, "y", -1);
    RValue width = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_SPRITE_WIDTH, "sprite_width", -1);
    RValue image = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_INDEX, "image_index", -1);
    RValue sprite = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_SPRITE_INDEX, "sprite_index", -1);
    if (!hlNumber(x) || !hlNumber(y) || !hlNumber(width) || !hlNumber(image) || !hlNumber(sprite)) return false;
    a = uwAdd(a, RValue_makeInt32(3));
    for (RValue i = RValue_makeReal(0); uwCompare(ctx, i, RValue_makeInt32(40)) < 0; i = uwAdd(i, RValue_makeInt32(2))) {
        a = uwAdd(a, RValue_makeInt32(1));
        RValue angle = uwDiv(a, b);
        RValue s = hlCall(ctx, HL_FN_SIN, &angle, 1);
        RValue xx = uwAdd(x, uwMul(s, c));
        RValue_free(&s);
        for (RValue g = RValue_makeReal(0); uwCompare(ctx, g, RValue_makeInt32(4)) < 0; g = uwAdd(g, RValue_makeInt32(1))) {
            RValue yy = uwAdd(y, i);
            for (RValue f = RValue_makeReal(0); uwCompare(ctx, f, RValue_makeInt32(8)) < 0; f = uwAdd(f, RValue_makeInt32(1))) {
                RValue call[8] = { sprite, image, RValue_makeInt32(0), i, width, RValue_makeInt32(2), xx, yy };
                hlDiscard(ctx, HL_FN_SPRITE_PART, call, 8);
                yy = uwAdd(yy, RValue_makeInt32(40));
            }
            xx = uwAdd(xx, RValue_makeInt32(100));
        }
    }
    a.gmlStackType = GML_TYPE_VARIABLE;
    Instance_setSelfVar(self, hlVars[HL_A], a);
    *result = hlFallthrough(ctx);
    return true;
}

/* obj_true_antiwaver's Draw:
 *
 *     siner += 1
 *     for (i = 0; i < 8; i += 1) {
 *         draw_set_alpha((sin(siner / 12) * 0.5 + 0.5) * (1 - i / 8))
 *         draw_set_color(0)
 *         ossafe_fill_rectangle(x, y + 16 - i * 5, x + 20 * image_xscale, y + 20 - i * 5)
 *         draw_set_alpha(1)
 *     }
 *
 * i is the instance's own variable; ossafe_fill_rectangle is taken here only
 * while its own stand-in is installed (the same bytecode). */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool trueAntiwaverDraw(VMContext *ctx) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    Instance *self = ctx->currentCallFrame->self;
    if (self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || !hlResolve(ctx) || !isfinite(ctx->runner->mathEpsilon)) return false;
    ptrdiff_t slot = shgeti(ctx->codeIndexByName, "gml_Script_ossafe_fill_rectangle");
    if (slot < 0 || ctx->nativeScript == NULL || ctx->nativeScript[ctx->codeIndexByName[slot].value] != ossafeFillRectangle) return false;
    RValue siner = Instance_getSelfVar(self, hlVars[HL_SINER]);
    RValue x = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_X, "x", -1);
    RValue y = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_Y, "y", -1);
    RValue xscale = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_XSCALE, "image_xscale", -1);
    RValue osType = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_OS_TYPE, "os_type", -1);
    if (!hlNumber(siner) || !hlNumber(x) || !hlNumber(y) || !hlNumber(xscale) || !hlNumber(osType)) return false;
    siner = uwAdd(siner, RValue_makeInt32(1));
    siner.gmlStackType = GML_TYPE_VARIABLE;
    Instance_setSelfVar(self, hlVars[HL_SINER], siner);
    RValue i = RValue_makeReal(0);
    while (uwCompare(ctx, i, RValue_makeInt32(8)) < 0) {
        RValue angle = uwDiv(siner, RValue_makeReal((GMLReal) 12));
        RValue s = hlCall(ctx, HL_FN_SIN, &angle, 1);
        RValue wave = uwAdd(uwMul(s, RValue_makeReal((GMLReal) 0.5)), RValue_makeReal((GMLReal) 0.5));
        RValue_free(&s);
        RValue fade = uwSub(RValue_makeInt32(1), uwDiv(i, RValue_makeReal((GMLReal) 8)));
        RValue alpha = uwMul(wave, fade);
        hlDiscard(ctx, HL_FN_ALPHA, &alpha, 1);
        RValue black = RValue_makeInt32(0);
        hlDiscard(ctx, HL_FN_COLOR, &black, 1);
        RValue step = uwMul(i, RValue_makeInt32(5));
        RValue rect[4] = {
            x,
            uwSub(uwAdd(y, RValue_makeInt32(16)), step),
            uwAdd(x, uwMul(RValue_makeInt32(20), xscale)),
            uwSub(uwAdd(y, RValue_makeInt32(20)), step),
        };
        for (int k = 0; k < 4; k++) rect[k].gmlStackType = GML_TYPE_VARIABLE;
        bool drawn = hlFillRectangle(ctx, rect, 4);
        requireMessage(drawn, "antiwaver: ossafe_fill_rectangle refused numbers already checked");
        RValue one = RValue_makeInt32(1);
        hlDiscard(ctx, HL_FN_ALPHA, &one, 1);
        i = uwAdd(i, RValue_makeInt32(1));
        i.gmlStackType = GML_TYPE_VARIABLE;
        Instance_setSelfVar(self, hlVars[HL_I], i);
    }
    return true;
}

