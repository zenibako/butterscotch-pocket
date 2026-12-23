/* The Draw events of Photoshop Flowey's three pipe pairs
 * (obj_floweypipetest, _2 and _3), run natively in every mode, included by
 * game_undertale.c after game_undertale_hotland.h, whose hlNumber/hlCall
 * helpers and writer.h's uwAdd/uwSub/uwMul/uwDiv/uwCompare they share.
 * Speed mode's floweyPipeDraw (game_undertale_flowey.h) still runs first
 * and keeps only the state; when it declines, this one runs the event.
 *
 * Starting point: Cinnamon's natives of the same names
 * (gml_object_obj_floweypipetest_draw_0, gml_object_obj_floweypipetest_2_draw_0,
 * gml_object_obj_floweypipetest_3_draw_0),
 * https://github.com/Project-Sunshine-Native/cinnamon-runner at 36d0a8f,
 * AGPL-3.0. Rewritten against this game's bytecode (BS_DISASM), which is the
 * reference: every value is computed step by step as the VM does (int32 or
 * real, rounded to GMLReal at each step), every variable the event writes is
 * written, and the same built-in calls are made with the same arguments in
 * the same order.
 *
 * Each event, with N, the curve constants and the draw arguments differing
 * per pipe:
 *
 *     if (frozen == 0) siner += 1
 *     if (flash == 0) { image_blend = 16777215; blend2 = 16777215 }
 *     if (flash == 1) { [draw_set_color(65535)] draw_set_alpha(sin(siner / 3) / 2)
 *                       draw_ellipse_color(...); draw_set_alpha(1); image_blend = make_color_rgb(...) }
 *     if (flash == 2) { the same for the right pipe, setting blend2 }
 *     [if (global.debug == 1) the flash keys]      (pipes 2 and 3: left to the bytecode)
 *     for (i = 0; i < N; i += 1) { offx, offy, offs; [offv]; draw_sprite_ext(...) }
 *     for (i = 0; i < N; i += 1) { offx2, offy2, offs2; [offv2]; draw_sprite_ext(...) }
 *
 * where offs = sin((siner + i * 4) / 6) * 2, then (offs - 1) / 3 if it is
 * over 1 and 0 otherwise, and global.soul_rescue picks the grey, unswollen
 * draw for the rescued side.
 *
 * Every read is checked first (numbers only), so a decline leaves nothing
 * written. In the Photoshop fight the 78 pipe draws are each frame's largest
 * interpreted cost (about 2400 to 3000 operations per pipe pair). */

enum { PX_FN_SIN, PX_FN_COS, PX_FN_ALPHA, PX_FN_COLOR, PX_FN_ELLIPSE, PX_FN_RGB, PX_FN_SPRITE_EXT, PX_FN_COUNT };
enum { PX_FROZEN, PX_SINER, PX_FLASH, PX_BLEND2, PX_I, PX_OP, PX_OFFX, PX_OFFY, PX_OFFS, PX_OFFV,
       PX_OFFX2, PX_OFFY2, PX_OFFS2, PX_OFFV2, PX_MAGIC, PX_MAGIC2, PX_MAGIC3, PX_VAR_COUNT };
enum { PX_G_SOUL_RESCUE, PX_G_DEBUG, PX_GLOBAL_COUNT };
static BuiltinFunc pxFn[PX_FN_COUNT];
static int32_t pxVars[PX_VAR_COUNT], pxGlobals[PX_GLOBAL_COUNT];

static bool pxResolve(VMContext *ctx) {
    if (pipeExactResolved != 0) return pipeExactResolved > 0;
    pipeExactResolved = -1;
    static const char *const functions[PX_FN_COUNT] = { "sin", "cos", "draw_set_alpha", "draw_set_color", "draw_ellipse_color", "make_color_rgb", "draw_sprite_ext" };
    static const char *const names[PX_VAR_COUNT] = { "frozen", "siner", "flash", "blend2", "i", "op", "offx", "offy", "offs", "offv",
        "offx2", "offy2", "offs2", "offv2", "magicfactor", "magicfactor2", "magicfactor3" };
    static const char *const globals[PX_GLOBAL_COUNT] = { "soul_rescue", "debug" };
    for (int i = 0; i < PX_FN_COUNT; i++) if ((pxFn[i] = VM_findBuiltin(ctx, functions[i])) == NULL) return false;
    for (int i = 0; i < PX_VAR_COUNT; i++) if ((pxVars[i] = utScopedVarID(ctx, names[i], INSTANCE_SELF)) < 0) return false;
    for (int i = 0; i < PX_GLOBAL_COUNT; i++) if ((pxGlobals[i] = utScopedVarID(ctx, globals[i], INSTANCE_GLOBAL)) < 0) return false;
    pipeExactResolved = 1;
    return true;
}

static RValue pxCall(VMContext *ctx, int fn, RValue *args, int32_t count) {
    for (int32_t i = 0; i < count; i++) args[i].gmlStackType = GML_TYPE_VARIABLE;
    return pxFn[fn](ctx, args, count);
}

static void pxDiscard(VMContext *ctx, int fn, RValue *args, int32_t count) {
    RValue result = pxCall(ctx, fn, args, count);
    RValue_free(&result);
}

/* sin or cos of a number: the built-in's own result. */
static RValue pxTrig(VMContext *ctx, int fn, RValue angle) {
    RValue result = pxCall(ctx, fn, &angle, 1);
    if (result.type != RVALUE_INT32 && result.type != RVALUE_REAL) {
        RValue_free(&result);
        return RValue_makeReal(0);
    }
    return result;
}

static void pxStore(Instance *self, int var, RValue value) {
    value.gmlStackType = GML_TYPE_VARIABLE;
    Instance_setSelfVar(self, pxVars[var], value);
}
/* A Pop.v.i of a whole-number literal: stored as a real, which RValue_makeReal marks as a double. */
static void pxStoreLiteral(Instance *self, int var, int32_t value) {
    Instance_setSelfVar(self, pxVars[var], RValue_makeReal((GMLReal) value));
}

static RValue pxI(int32_t value) { return RValue_makeInt32(value); }
static RValue pxD(GMLReal value) { return RValue_makeReal(value); }

typedef struct {
    Instance *self;
    RValue siner, x, y, op, sprite, image, rescue;
} PxState;

/* draw_set_alpha(sin(siner / 3) / 2), the flash branches' first step after the colour. */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static void pxFlashAlpha(VMContext *ctx, const PxState *s) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    RValue alpha = uwDiv(pxTrig(ctx, PX_FN_SIN, uwDiv(s->siner, pxD(3))), pxD(2));
    pxDiscard(ctx, PX_FN_ALPHA, &alpha, 1);
}

static void pxEllipse(VMContext *ctx, RValue x1, RValue y1, RValue x2, RValue y2, int32_t colour) {
    RValue call[7] = { x1, y1, x2, y2, pxI(colour), pxI(0), pxI(0) };
    pxDiscard(ctx, PX_FN_ELLIPSE, call, 7);
    RValue one = pxI(1);
    pxDiscard(ctx, PX_FN_ALPHA, &one, 1);
}

static RValue pxRgb(VMContext *ctx, RValue r, RValue g, RValue b) {
    RValue call[3] = { r, g, b };
    RValue result = pxCall(ctx, PX_FN_RGB, call, 3);
    return result;
}

/* k - sin(siner / 3) * m, and the same with sin(siner / 3) / 2 (pipe 2's left flash). */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static RValue pxFlashWave(VMContext *ctx, const PxState *s, int32_t k, int32_t m, bool halved) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    RValue wave = pxTrig(ctx, PX_FN_SIN, uwDiv(s->siner, pxD(3)));
    if (halved) wave = uwDiv(wave, pxD(2));
    return uwSub(pxI(k), uwMul(wave, pxI(m)));
}

static void pxSprite(VMContext *ctx, const PxState *s, RValue x, RValue y, RValue xscale, RValue yscale, RValue angle, RValue colour) {
    RValue call[9] = { s->sprite, s->image, x, y, xscale, yscale, angle, colour, pxI(1) };
    pxDiscard(ctx, PX_FN_SPRITE_EXT, call, 9);
}

/* offs = sin((siner + i * 4) / 6) * 2; offs = offs > 1 ? (offs - 1) / 3 : 0, stored at each step. */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static RValue pxSwell(VMContext *ctx, const PxState *s, RValue i, int var) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    RValue offs = uwMul(pxTrig(ctx, PX_FN_SIN, uwDiv(uwAdd(s->siner, uwMul(i, pxI(4))), pxD(6))), pxI(2));
    pxStore(s->self, var, offs);
    if (uwCompare(ctx, offs, pxI(1)) > 0) {
        offs = uwDiv(uwSub(offs, pxI(1)), pxD(3));
        pxStore(s->self, var, offs);
    } else {
        offs = pxD(0);
        pxStoreLiteral(s->self, var, 0);
    }
    return offs;
}

/* cos((i + siner) / 6), the bob shared by every pipe's offy. */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static RValue pxBob(VMContext *ctx, const PxState *s, RValue i) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    return pxTrig(ctx, PX_FN_COS, uwDiv(uwAdd(i, s->siner), pxD(6)));
}

/* Reads and checks everything the event reads before it writes anything. */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool pxBegin(VMContext *ctx, PxState *s, bool hasDebug) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    Instance *self = ctx->currentCallFrame->self;
    if (self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || ctx->globalScopeInstance == NULL || ctx->runner == NULL ||
        !isfinite(ctx->runner->mathEpsilon) || !pxResolve(ctx)) return false;
    s->self = self;
    RValue frozen = Instance_getSelfVar(self, pxVars[PX_FROZEN]);
    RValue flash = Instance_getSelfVar(self, pxVars[PX_FLASH]);
    s->siner = Instance_getSelfVar(self, pxVars[PX_SINER]);
    s->op = Instance_getSelfVar(self, pxVars[PX_OP]);
    s->rescue = Instance_getSelfVar(ctx->globalScopeInstance, pxGlobals[PX_G_SOUL_RESCUE]);
    if (!hlNumber(frozen) || !hlNumber(flash) || !hlNumber(s->siner) || !hlNumber(s->op) || !hlNumber(s->rescue)) return false;
    /* With flash 1 or 2 only one of the two tints is rewritten; otherwise neither is. */
    if (uwCompare(ctx, flash, pxI(0)) != 0 && !hlNumber(Instance_getSelfVar(self, pxVars[PX_BLEND2]))) return false;
    if (hasDebug) {
        RValue debug = Instance_getSelfVar(ctx->globalScopeInstance, pxGlobals[PX_G_DEBUG]);
        if (!hlNumber(debug) || uwCompare(ctx, debug, pxI(1)) == 0) return false;
    }
    s->x = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_X, "x", -1);
    s->y = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_Y, "y", -1);
    s->sprite = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_SPRITE_INDEX, "sprite_index", -1);
    s->image = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_INDEX, "image_index", -1);
    if (!hlNumber(s->x) || !hlNumber(s->y) || !hlNumber(s->sprite) || !hlNumber(s->image)) return false;

    if (uwCompare(ctx, frozen, pxI(0)) == 0) {
        s->siner = uwAdd(s->siner, pxI(1));
        pxStore(self, PX_SINER, s->siner);
    }
    if (uwCompare(ctx, flash, pxI(0)) == 0) {
        /* push.i 16777215; pop.v.i: stored as a real */
        VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_IMAGE_BLEND, "image_blend", pxD(16777215), -1);
        pxStoreLiteral(self, PX_BLEND2, 16777215);
    }
    return true;
}

static RValue pxImageBlend(VMContext *ctx, const PxState *s) {
    return VMBuiltins_getVariable(ctx, s->self, BUILTIN_VAR_IMAGE_BLEND, "image_blend", -1);
}

static bool pxFlashIs(VMContext *ctx, const PxState *s, int32_t value) {
    return uwCompare(ctx, Instance_getSelfVar(s->self, pxVars[PX_FLASH]), pxI(value)) == 0;
}

#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool floweyPipeExact1(VMContext *ctx) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    PxState s;
    if (!pxBegin(ctx, &s, false)) return false;
    if (pxFlashIs(ctx, &s, 1)) {
        RValue colour = pxI(65535);
        pxDiscard(ctx, PX_FN_COLOR, &colour, 1);
        pxFlashAlpha(ctx, &s);
        pxEllipse(ctx, uwSub(s.x, pxI(70)), uwAdd(s.y, pxI(50)), uwAdd(s.x, pxI(30)), uwSub(s.y, pxI(40)), 16776960);
        RValue blend = pxRgb(ctx, pxFlashWave(ctx, &s, 100, 100, false), pxI(230), pxI(255));
        VMBuiltins_setVariable(ctx, s.self, BUILTIN_VAR_IMAGE_BLEND, "image_blend", blend, -1);
        RValue_free(&blend);
    }
    if (pxFlashIs(ctx, &s, 2)) {
        RValue colour = pxI(65535);
        pxDiscard(ctx, PX_FN_COLOR, &colour, 1);
        pxFlashAlpha(ctx, &s);
        RValue mirror = uwAdd(s.x, s.op);
        pxEllipse(ctx, uwAdd(mirror, pxI(70)), uwAdd(s.y, pxI(50)), uwSub(uwAdd(s.x, s.op), pxI(30)), uwSub(s.y, pxI(40)), 4235519);
        pxStore(s.self, PX_BLEND2, pxRgb(ctx, pxI(230), pxI(180), pxFlashWave(ctx, &s, 100, 100, false)));
    }
    for (int side = 0; side < 2; side++) {
        RValue i = pxD(0);
        pxStoreLiteral(s.self, PX_I, 0);
        while (uwCompare(ctx, i, pxI(10)) < 0) {
            RValue angle = uwDiv(uwSub(i, pxI(45)), pxD(3));
            RValue across = uwMul(pxTrig(ctx, PX_FN_SIN, angle), pxI(60));
            RValue offx = side == 0 ? uwSub(uwAdd(s.x, across), uwMul(i, pxI(2)))
                                    : uwAdd(uwAdd(uwSub(s.x, across), uwMul(i, pxI(2))), s.op);
            pxStore(s.self, side == 0 ? PX_OFFX : PX_OFFX2, offx);
            RValue base = uwAdd(s.y, uwMul(pxTrig(ctx, PX_FN_COS, angle), pxI(50)));
            RValue bob = pxBob(ctx, &s, i);
            RValue offy = uwAdd(base, uwMul(bob, pxI(8)));
            int offyVar = side == 0 ? PX_OFFY : PX_OFFY2, offsVar = side == 0 ? PX_OFFS : PX_OFFS2;
            pxStore(s.self, offyVar, offy);
            RValue offs = pxSwell(ctx, &s, i, offsVar);
            RValue tilt = side == 0 ? uwAdd(uwMul(i, pxI(20)), pxI(30)) : uwAdd(uwMul(i, pxI(-20)), pxI(150));
            RValue tint;
            if (uwCompare(ctx, s.rescue, pxI(side + 1)) < 0) {
                tint = side == 0 ? pxImageBlend(ctx, &s) : Instance_getSelfVar(s.self, pxVars[PX_BLEND2]);
            } else {
                offy = uwAdd(base, uwMul(bob, pxI(4)));
                pxStore(s.self, offyVar, offy);
                offs = pxD(0);
                pxStoreLiteral(s.self, offsVar, 0);
                tint = pxI(8421504);
            }
            RValue scale = uwAdd(pxI(1), offs);
            pxSprite(ctx, &s, offx, offy, scale, scale, tilt, tint);
            i = uwAdd(i, pxI(1));
            pxStore(s.self, PX_I, i);
        }
    }
    return true;
}

#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool floweyPipeExact2(VMContext *ctx) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    PxState s;
    RValue magic[3];
    Instance *self = ctx->currentCallFrame->self;
    if (self == NULL || !pxResolve(ctx)) return false;
    for (int k = 0; k < 3; k++) if (!hlNumber(magic[k] = Instance_getSelfVar(self, pxVars[PX_MAGIC + k]))) return false;
    if (!pxBegin(ctx, &s, true)) return false;
    if (pxFlashIs(ctx, &s, 1)) {
        pxFlashAlpha(ctx, &s);
        pxEllipse(ctx, uwSub(s.x, pxI(85)), uwAdd(s.y, pxI(40)), uwAdd(s.x, pxI(85)), uwSub(s.y, pxI(40)), 16711680);
        RValue green = pxFlashWave(ctx, &s, 120, 100, true);
        RValue red = pxFlashWave(ctx, &s, 120, 100, true);
        RValue blend = pxRgb(ctx, red, green, pxI(255));
        VMBuiltins_setVariable(ctx, s.self, BUILTIN_VAR_IMAGE_BLEND, "image_blend", blend, -1);
        RValue_free(&blend);
    }
    if (pxFlashIs(ctx, &s, 2)) {
        pxFlashAlpha(ctx, &s);
        pxEllipse(ctx, uwAdd(uwSub(s.x, pxI(105)), s.op), uwAdd(s.y, pxI(40)), uwAdd(uwAdd(s.x, pxI(85)), s.op), uwSub(s.y, pxI(40)), 16711935);
        pxStore(s.self, PX_BLEND2, pxRgb(ctx, pxI(230), pxFlashWave(ctx, &s, 100, 100, false), pxI(200)));
    }
    for (int side = 0; side < 2; side++) {
        RValue i = pxD(0);
        pxStoreLiteral(s.self, PX_I, 0);
        while (uwCompare(ctx, i, pxI(13)) < 0) {
            RValue across = uwMul(pxTrig(ctx, PX_FN_SIN, uwDiv(uwSub(i, pxI(49)), pxD(3))), pxI(85));
            RValue offx = side == 0 ? uwAdd(s.x, across) : uwAdd(uwSub(s.x, across), s.op);
            pxStore(s.self, side == 0 ? PX_OFFX : PX_OFFX2, offx);
            RValue base = uwAdd(s.y, uwMul(pxTrig(ctx, PX_FN_COS, uwDiv(uwSub(i, pxI(3)), pxD((GMLReal) 2.2))), pxI(40)));
            RValue offy = uwAdd(base, uwMul(pxBob(ctx, &s, i), pxI(8)));
            pxStore(s.self, side == 0 ? PX_OFFY : PX_OFFY2, offy);
            RValue offs = pxSwell(ctx, &s, i, side == 0 ? PX_OFFS : PX_OFFS2);
            /* offv = i * -12 - 330, then i * -20 - 310 past 5 and i * -22 - 310 past 7;
             * offv2 = i * 12 + magicfactor, then i * 30 + magicfactor2 and i * 20 + magicfactor3. */
            int offvVar = side == 0 ? PX_OFFV : PX_OFFV2;
            RValue offv = side == 0 ? uwSub(uwMul(i, pxI(-12)), pxI(330)) : uwAdd(uwMul(i, pxI(12)), magic[0]);
            pxStore(s.self, offvVar, offv);
            if (uwCompare(ctx, i, pxI(5)) > 0) {
                offv = side == 0 ? uwSub(uwMul(i, pxI(-20)), pxI(310)) : uwAdd(uwMul(i, pxI(30)), magic[1]);
                pxStore(s.self, offvVar, offv);
            }
            if (uwCompare(ctx, i, pxI(7)) > 0) {
                offv = side == 0 ? uwSub(uwMul(i, pxI(-22)), pxI(310)) : uwAdd(uwMul(i, pxI(20)), magic[2]);
                pxStore(s.self, offvVar, offv);
            }
            if (uwCompare(ctx, s.rescue, pxI(side + 3)) < 0) {
                RValue swollen = uwAdd(pxI(1), offs);
                RValue squash = uwSub(swollen, uwMul(pxTrig(ctx, PX_FN_SIN, uwDiv(i, pxD(5))), pxD((GMLReal) 0.3)));
                RValue xscale = side == 0 ? swollen : uwSub(pxI(-1), offs);
                RValue tint = side == 0 ? pxImageBlend(ctx, &s) : Instance_getSelfVar(s.self, pxVars[PX_BLEND2]);
                pxSprite(ctx, &s, offx, offy, xscale, squash, offv, tint);
            } else {
                pxSprite(ctx, &s, offx, offy, pxI(side == 0 ? 1 : -1), pxI(1), offv, pxI(8421504));
            }
            i = uwAdd(i, pxI(1));
            pxStore(s.self, PX_I, i);
        }
    }
    return true;
}

#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool floweyPipeExact3(VMContext *ctx) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    PxState s;
    if (!pxBegin(ctx, &s, true)) return false;
    if (pxFlashIs(ctx, &s, 1)) {
        pxFlashAlpha(ctx, &s);
        pxEllipse(ctx, uwSub(s.x, pxI(45)), uwAdd(s.y, pxI(40)), uwAdd(s.x, pxI(45)), uwSub(s.y, pxI(40)), 32768);
        RValue blue = pxFlashWave(ctx, &s, 100, 100, false);
        RValue red = pxFlashWave(ctx, &s, 100, 100, false);
        RValue blend = pxRgb(ctx, red, pxI(255), blue);
        VMBuiltins_setVariable(ctx, s.self, BUILTIN_VAR_IMAGE_BLEND, "image_blend", blend, -1);
        RValue_free(&blend);
    }
    if (pxFlashIs(ctx, &s, 2)) {
        pxFlashAlpha(ctx, &s);
        pxEllipse(ctx, uwAdd(uwSub(s.x, pxI(45)), s.op), uwAdd(s.y, pxI(40)), uwAdd(uwAdd(s.x, pxI(45)), s.op), uwSub(s.y, pxI(40)), 65535);
        pxStore(s.self, PX_BLEND2, pxRgb(ctx, pxI(230), pxI(230), pxFlashWave(ctx, &s, 130, 120, false)));
    }
    for (int side = 0; side < 2; side++) {
        RValue i = pxD(0);
        pxStoreLiteral(s.self, PX_I, 0);
        while (uwCompare(ctx, i, pxI(16)) < 0) {
            RValue angle = uwDiv(uwSub(i, pxI(34)), pxD(3));
            RValue across = uwMul(pxTrig(ctx, PX_FN_SIN, angle), pxI(45));
            RValue offx = side == 0 ? uwAdd(s.x, across) : uwAdd(uwSub(s.x, across), s.op);
            pxStore(s.self, side == 0 ? PX_OFFX : PX_OFFX2, offx);
            RValue base = uwAdd(s.y, uwMul(pxTrig(ctx, PX_FN_COS, angle), pxI(40)));
            RValue offy = uwAdd(base, uwMul(pxBob(ctx, &s, i), pxI(8)));
            pxStore(s.self, side == 0 ? PX_OFFY : PX_OFFY2, offy);
            RValue offs = pxSwell(ctx, &s, i, side == 0 ? PX_OFFS : PX_OFFS2);
            RValue tilt = side == 0 ? uwAdd(uwMul(i, pxI(20)), pxI(50)) : uwSub(uwMul(i, pxI(-20)), pxI(50));
            if (uwCompare(ctx, s.rescue, pxI(side + 5)) < 0) {
                RValue scale = uwAdd(pxI(1), offs);
                RValue tint = side == 0 ? pxImageBlend(ctx, &s) : Instance_getSelfVar(s.self, pxVars[PX_BLEND2]);
                pxSprite(ctx, &s, offx, offy, scale, scale, tilt, tint);
            } else {
                pxSprite(ctx, &s, offx, offy, pxI(1), pxI(1), tilt, pxI(8421504));
            }
            i = uwAdd(i, pxI(1));
            pxStore(s.self, PX_I, i);
        }
    }
    return true;
}

static bool floweyPipeNative1(VMContext *ctx) { return floweyPipeDraw1(ctx) || floweyPipeExact1(ctx); }
static bool floweyPipeNative2(VMContext *ctx) { return floweyPipeDraw2(ctx) || floweyPipeExact2(ctx); }
static bool floweyPipeNative3(VMContext *ctx) { return floweyPipeDraw3(ctx) || floweyPipeExact3(ctx); }
