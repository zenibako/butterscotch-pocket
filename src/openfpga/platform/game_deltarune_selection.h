/* gml_Script_scr_selectionmatrix(x, y): the shimmering frame scr_charbox
 * draws around the box of whoever is choosing in a battle. About 1,000
 * interpreted operations a battle frame:
 *
 *   slmxx = argument0; slmyy = argument1; s_siner += 2
 *   draw_set_color(charcolor); draw_rectangle(slmxx, slmyy, slmxx + 210, slmyy + 3, false)
 *   for (i = 0; i < 12; i += 1) {
 *       myxx = s_siner + i * 31.415926535897931   (10 pi: BS_DISASM shows it as 31.4159)
 *       draw_set_alpha(sin(myxx / 60))
 *       draw_line_width(slmxx, slmyy, slmxx, slmyy + 33, 2)
 *       draw_line_width(slmxx + 210, slmyy, slmxx + 210, slmyy + 33, 2)
 *       if (cos(myxx / 60) < 0) {
 *           draw_line_width(slmxx - sin(myxx / 60) * 30 + 30, slmyy, (the same), slmyy + 33, 2)
 *           draw_line_width(slmxx + 210 + sin(myxx / 60) * 30 - 30, slmyy, (the same), slmyy + 33, 2)
 *       }
 *   }
 *   draw_set_alpha(1)
 *
 * Starting point: Cinnamon's gml_script_scr_selectionmatrix
 * (https://github.com/Project-Sunshine-Native/cinnamon-runner at 36d0a8f,
 * AGPL-3.0), rewritten against this game's bytecode (BS_DISASM): every value
 * is computed step by step with charbox.h's cbAdd/cbSub/cbMul/cbDiv (int32
 * only when both operands are, GMLReal rounding per step), every variable the
 * script writes is written, and the same built-ins are called with the same
 * arguments in the same order. The arguments, s_siner and charcolor must be
 * numbers; otherwise the bytecode runs. */
enum { SM_SLMXX, SM_SLMYY, SM_SINER, SM_CHARCOLOR, SM_I, SM_MYXX, SM_VAR_COUNT };
enum { SMF_COLOR, SMF_RECT, SMF_ALPHA, SMF_SIN, SMF_COS, SMF_LINE, SMF_COUNT };
static int32_t selectionVars[SM_VAR_COUNT];
static BuiltinFunc selectionFn[SMF_COUNT];
static int selectionResolved; /* 0 unresolved, 1 compatible, -1 incompatible */

static bool selectionResolve(VMContext *ctx) {
    if (selectionResolved != 0) return selectionResolved > 0;
    selectionResolved = -1;
    static const char *const names[SM_VAR_COUNT] = { "slmxx", "slmyy", "s_siner", "charcolor", "i", "myxx" };
    static const char *const builtins[SMF_COUNT] = { "draw_set_color", "draw_rectangle", "draw_set_alpha", "sin", "cos", "draw_line_width" };
    for (int i = 0; i < SMF_COUNT; ++i) if ((selectionFn[i] = VM_findBuiltin(ctx, builtins[i])) == NULL) return false;
    for (int i = 0; i < SM_VAR_COUNT; ++i) selectionVars[i] = VM_getOrAllocateVarID(ctx, names[i]);
    selectionResolved = 1;
    return true;
}

static RValue smCall(VMContext *ctx, int fn, RValue *args, int32_t count) {
    for (int32_t i = 0; i < count; ++i) args[i].gmlStackType = GML_TYPE_VARIABLE;
    return selectionFn[fn](ctx, args, count);
}
static void smDiscard(VMContext *ctx, int fn, RValue *args, int32_t count) {
    RValue value = smCall(ctx, fn, args, count);
    RValue_free(&value);
}
static RValue smTrig(VMContext *ctx, int fn, RValue angle) {
    RValue value = smCall(ctx, fn, &angle, 1);
    if (!isNumber(value)) { RValue_free(&value); return cbReal(0); }
    return value;
}
static void smStore(Instance *self, int var, RValue value) {
    value.gmlStackType = GML_TYPE_VARIABLE;
    Instance_setSelfVar(self, selectionVars[var], value);
}
static void smLine(VMContext *ctx, RValue x1, RValue y1, RValue x2, RValue y2) {
    RValue args[5] = { x1, y1, x2, y2, cbInt(2) };
    smDiscard(ctx, SMF_LINE, args, 5);
}

#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool selectionMatrixScript(VMContext *ctx, RValue *args, int32_t argCount, RValue *result) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    Instance *self = ctx->currentCallFrame->self;
    if (self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || argCount < 2 || ctx->runner == NULL ||
        ctx->runner->mathEpsilon != GML_MATH_EPSILON || !selectionResolve(ctx)) return false;
    RValue siner = Instance_getSelfVar(self, selectionVars[SM_SINER]);
    RValue colour = Instance_getSelfVar(self, selectionVars[SM_CHARCOLOR]);
    if (!cbNumber(args[0]) || !cbNumber(args[1]) || !cbNumber(siner) || !cbNumber(colour)) return false;

    /* No fallback after this point. */
    RValue x = args[0], y = args[1];
    smStore(self, SM_SLMXX, x);
    smStore(self, SM_SLMYY, y);
    siner = cbAdd(siner, cbInt(2));
    smStore(self, SM_SINER, siner);
    smDiscard(ctx, SMF_COLOR, &colour, 1);
    RValue rectangle[5] = { x, y, cbAdd(x, cbInt(210)), cbAdd(y, cbInt(3)), RValue_makeBool(false) };
    smDiscard(ctx, SMF_RECT, rectangle, 5);
    RValue right = cbAdd(x, cbInt(210)), bottom = cbAdd(y, cbInt(33));
    RValue i = cbReal(0);
    Instance_setSelfVar(self, selectionVars[SM_I], i); /* pushi 0; pop.v.i: a real, marked as a double */
    while (cbCmp(i, cbInt(12)) < 0) {
        RValue phase = cbAdd(siner, cbMul(i, cbReal((GMLReal) 31.415926535897931)));
        smStore(self, SM_MYXX, phase);
        RValue angle = cbDiv(phase, cbReal(60));
        RValue alpha = smTrig(ctx, SMF_SIN, angle);
        smDiscard(ctx, SMF_ALPHA, &alpha, 1);
        smLine(ctx, x, y, x, bottom);
        smLine(ctx, right, y, right, bottom);
        if (cbCmp(smTrig(ctx, SMF_COS, angle), cbInt(0)) < 0) {
            RValue swing = cbMul(smTrig(ctx, SMF_SIN, angle), cbInt(30));
            RValue left = cbAdd(cbSub(x, swing), cbInt(30));
            smLine(ctx, left, y, left, bottom);
            RValue far = cbSub(cbAdd(right, swing), cbInt(30));
            smLine(ctx, far, y, far, bottom);
        }
        i = cbAdd(i, cbInt(1));
        smStore(self, SM_I, i);
    }
    RValue one = cbInt(1);
    smDiscard(ctx, SMF_ALPHA, &one, 1);
    *result = DataWin_isVersionAtLeast(ctx->dataWin, 2, 3, 1, 0) ? RValue_makeUndefined() : cbReal(0);
    return true;
}
