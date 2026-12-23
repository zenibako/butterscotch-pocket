/* Native stand-ins for Hotland's and Waterfall's busiest scenery (see
 * of_native.c), included by game_undertale.c after game_undertale_writer.h,
 * whose uwAdd/uwSub/uwMul/uwDiv/uwCompare arithmetic they share.
 *
 * Starting point: Cinnamon's natives of the same names
 * (gml_object_obj_true_lavawaver_draw_0, gml_object_obj_true_antiwaver_draw_0,
 * gml_script_ossafe_fill_rectangle, gml_object_obj_conveyor_parent_draw_0,
 * gml_object_obj_brightwaterfall_draw_0, gml_object_obj_glowparticle_1_step_0,
 * gml_object_obj_cogsmall_draw_0, gml_object_obj_hotland_bottomedge_draw_0,
 * gml_object_obj_hotland_rededge_draw_0, gml_object_obj_bouncersteam_step_0, gml_object_obj_steamplume2_step_0,
 * gml_object_obj_roundedge_draw_0),
 * https://github.com/Project-Sunshine-Native/cinnamon-runner at 36d0a8f,
 * AGPL-3.0. Rewritten against this game's bytecode (BS_DISASM), which is the
 * reference: where Cinnamon draws through the renderer itself, here the same
 * built-in calls are made with the same arguments in the same order, so
 * what is drawn, and how, is the bytecode's own. obj_bounceright's idle Step
 * is this port's own.
 *
 * In room_fire7 the lava is 24000 of the room's 26000 interpreted
 * operations a frame: scr_true_lavawaver's 640 draw_sprite_part calls a
 * lava strip, and each obj_true_antiwaver's eight translucent bands, each
 * one an ossafe_fill_rectangle call. */

enum { HL_FN_SIN, HL_FN_SPRITE_PART, HL_FN_RECTANGLE, HL_FN_ALPHA, HL_FN_COLOR, HL_FN_SPRITE_EXT, HL_FN_RANDOM, HL_FN_DESTROY, HL_FN_SPRITE, HL_FN_CIRCLE_PRECISION, HL_FN_LENGTHDIR_X, HL_FN_LENGTHDIR_Y, HL_FN_CIRCLE, HL_FN_ABS, HL_FN_SPRITE_PART_EXT, HL_FN_HSV, HL_FN_COUNT };
enum { HL_A, HL_SINER, HL_I, HL_AP, HL_J, HL_CK, HL_COGNO, HL_OFFX, HL_OFFY, HL_SIZE, HL_BTIME, HL_CON, HL_GOLDSHIFT, HL_T, HL_AA,
       HL_EDGE, HL_PART, HL_W0, HL_H0, HL_WP, HL_HP, HL_LSIDE, HL_RSIDE, HL_SIDE, HL_CURX, HL_COL, HL_COLOR, HL_IMAGE, HL_ROTSPEED, HL_FTIMER, HL_BOFF, HL_COFF, HL_VAR_COUNT };
static BuiltinFunc hlFn[HL_FN_COUNT];
static int32_t hlVars[HL_VAR_COUNT];

static bool hlResolve(VMContext *ctx) {
    if (hotlandVarsResolved != 0) return hotlandVarsResolved > 0;
    hotlandVarsResolved = -1;
    static const char *const functions[HL_FN_COUNT] = { "sin", "draw_sprite_part", "draw_rectangle", "draw_set_alpha", "draw_set_color", "draw_sprite_ext", "random", "instance_destroy", "draw_sprite", "draw_set_circle_precision", "lengthdir_x", "lengthdir_y", "draw_circle", "abs", "draw_sprite_part_ext", "make_color_hsv" };
    static const char *const names[HL_VAR_COUNT] = { "a", "siner", "i", "ap", "j", "ck", "cogno", "offx", "offy", "size", "btime", "con", "goldshift", "t", "aa",
        "edge", "part", "w0", "h0", "wp", "hp", "lside", "rside", "side", "curx", "col", "color", "image", "rotspeed", "ftimer", "boff", "coff" };
    for (int i = 0; i < HL_FN_COUNT; i++) if ((hlFn[i] = VM_findBuiltin(ctx, functions[i])) == NULL) return false;
    for (int i = 0; i < HL_VAR_COUNT; i++) if ((hlVars[i] = utScopedVarID(ctx, names[i], INSTANCE_SELF)) < 0) return false;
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

/* obj_true_lavawaver's Draw:
 *
 *     siner += 1
 *     scr_true_lavawaver(boff, coff)
 *     draw_set_alpha(sin(siner / 12) * 0.3 + 0.5)
 *     draw_set_color(0)
 *     ossafe_fill_rectangle(view_xview[0] - 10, view_yview[0] - 10, view_xview[0] + 330, view_yview[0] + 250)
 *     draw_set_alpha(1)
 *
 * The script's 640 parts and the rectangle over them go to SWRenderer_drawWavedPicture, which writes each pixel once.
 * Everything is worked out before anything changes: when that function will not take them (or any value is not what
 * this expects), nothing has happened and the bytecode draws them as before. The positions it adds up are the
 * script's: xx = x + sin(a / b) * c for each band, xx += 100 per copy across, and yy = y + i, yy += 40 per copy down,
 * all in floats, as in a build with float reals. */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool trueLavawaverDraw(VMContext *ctx) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    enum { BANDS = 20, BAND_ROWS = 2, ACROSS = 4, DOWN = 8 };
    if (sizeof(GMLReal) != sizeof(float)) return false;
    Instance *self = ctx->currentCallFrame->self;
    Renderer *renderer = ctx->runner->renderer;
    if (self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || renderer == NULL || !hlResolve(ctx) ||
        !isfinite(ctx->runner->mathEpsilon)) return false;
    ptrdiff_t slot = shgeti(ctx->codeIndexByName, "gml_Script_ossafe_fill_rectangle");
    if (slot < 0 || ctx->nativeScript == NULL || ctx->nativeScript[ctx->codeIndexByName[slot].value] != ossafeFillRectangle) return false;
    RValue siner = Instance_getSelfVar(self, hlVars[HL_SINER]);
    RValue b = Instance_getSelfVar(self, hlVars[HL_BOFF]);
    RValue c = Instance_getSelfVar(self, hlVars[HL_COFF]);
    RValue a = Instance_getSelfVar(self, hlVars[HL_A]);
    RValue x = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_X, "x", -1);
    RValue y = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_Y, "y", -1);
    RValue width = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_SPRITE_WIDTH, "sprite_width", -1);
    RValue image = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_INDEX, "image_index", -1);
    RValue sprite = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_SPRITE_INDEX, "sprite_index", -1);
    RValue xview = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_VIEW_XVIEW, "view_xview", 0);
    RValue yview = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_VIEW_YVIEW, "view_yview", 0);
    RValue osType = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_OS_TYPE, "os_type", -1);
    if (!hlNumber(siner) || !hlNumber(b) || !hlNumber(c) || !hlNumber(a) || !hlNumber(x) || !hlNumber(y) || !hlNumber(width) ||
        !hlNumber(image) || !hlNumber(sprite) || !hlNumber(xview) || !hlNumber(yview) || !hlNumber(osType)) return false;

    // The parts draw_sprite_part would make: their item, unclipped, a picture's width across.
    int32_t subimg = RValue_toInt32(image);
    if (subimg < 0) subimg = (int32_t) self->imageIndex;
    int32_t tpagIndex = Renderer_resolveTPAGIndex(ctx->dataWin, RValue_toInt32(sprite), subimg);
    if (tpagIndex < 0) return false;
    const TexturePageItem *tpag = &ctx->dataWin->tpag.items[tpagIndex];
    if (tpag->targetX != 0 || tpag->targetY != 0 || (float) RValue_toReal(width) != (float) tpag->sourceWidth ||
        tpag->sourceHeight != BANDS * BAND_ROWS || tpag->sourceWidth != 100) return false; // the script steps by 100

    // scr_true_lavawaver(boff, coff): where each band's first copy goes.
    float xs[BANDS];
    RValue a1 = uwAdd(a, RValue_makeInt32(3));
    for (int band = 0; band < BANDS; band++) {
        a1 = uwAdd(a1, RValue_makeInt32(1));
        RValue angle = uwDiv(a1, b);
        RValue s = hlCall(ctx, HL_FN_SIN, &angle, 1);
        if (!hlNumber(s)) { RValue_free(&s); return false; }
        RValue xx = uwAdd(x, uwMul(s, c));
        RValue_free(&s);
        xs[band] = (float) RValue_toReal(xx);
    }
    // The rectangle: its alpha, and its corners as ossafe_fill_rectangle gives them to draw_rectangle.
    RValue siner1 = uwAdd(siner, RValue_makeInt32(1));
    RValue angle = uwDiv(siner1, RValue_makeReal((GMLReal) 12));
    RValue s = hlCall(ctx, HL_FN_SIN, &angle, 1);
    if (!hlNumber(s)) { RValue_free(&s); return false; }
    RValue fade = uwAdd(uwMul(s, RValue_makeReal((GMLReal) 0.3)), RValue_makeReal((GMLReal) 0.5));
    RValue_free(&s);
    RValue x1 = uwSub(xview, RValue_makeInt32(10)), y1 = uwSub(yview, RValue_makeInt32(10));
    RValue x2 = uwAdd(xview, RValue_makeInt32(330)), y2 = uwAdd(yview, RValue_makeInt32(250));
    if (uwCompare(ctx, x1, x2) > 0 || uwCompare(ctx, y1, y2) > 0) return false;
    if (uwCompare(ctx, osType, RValue_makeInt32(14)) == 0 || uwCompare(ctx, osType, RValue_makeInt32(12)) == 0) {
        x2 = uwAdd(x2, RValue_makeInt32(1));
        y2 = uwAdd(y2, RValue_makeInt32(1));
    }
    const SWWavedPicture lava = {
        .tpagIndex = tpagIndex, .bands = BANDS, .bandRows = BAND_ROWS, .x = xs, .y = (float) RValue_toReal(y),
        .across = ACROSS, .down = DOWN, .alpha = renderer->drawAlpha,
        .fillX1 = (float) RValue_toReal(x1), .fillY1 = (float) RValue_toReal(y1),
        .fillX2 = (float) RValue_toReal(x2), .fillY2 = (float) RValue_toReal(y2),
        .fillColor = RValue_toColour(RValue_makeInt32(0)), .fillAlpha = (float) RValue_toReal(fade),
    };
    if (!SWRenderer_drawWavedPicture(renderer, &lava)) return false;

    // Drawn: the state the bytecode would leave.
    siner1.gmlStackType = GML_TYPE_VARIABLE;
    Instance_setSelfVar(self, hlVars[HL_SINER], siner1);
    a1.gmlStackType = GML_TYPE_VARIABLE;
    Instance_setSelfVar(self, hlVars[HL_A], a1);
    hlDiscard(ctx, HL_FN_ALPHA, &fade, 1);
    RValue black = RValue_makeInt32(0);
    hlDiscard(ctx, HL_FN_COLOR, &black, 1);
    RValue one = RValue_makeInt32(1);
    hlDiscard(ctx, HL_FN_ALPHA, &one, 1);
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
    /* The corners overflow to infinity only for a huge scale or place, which the bytecode draws and
     * hlFillRectangle refuses: leave that to the bytecode while nothing has been written. */
    if (!hlNumber(uwAdd(x, uwMul(RValue_makeInt32(20), xscale)))) return false;
    for (int k = 0; k < 8; k++) {
        RValue step = uwMul(RValue_makeReal((GMLReal) k), RValue_makeInt32(5));
        if (!hlNumber(uwSub(uwAdd(y, RValue_makeInt32(16)), step)) || !hlNumber(uwSub(uwAdd(y, RValue_makeInt32(20)), step))) return false;
    }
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

/* obj_conveyor_parent's Draw (Hotland's conveyor belts, a 20x20 sprite tiled
 * image_xscale by image_yscale times):
 *
 *     for (i = 0; i < image_yscale; i += 1)
 *         for (j = 0; j < image_xscale; j += 1)
 *             draw_sprite_ext(sprite_index, image_index, x + j * 20, y + i * 20, 1, 1, 0, 16777215, image_alpha)
 *
 * A belt longer than 4096 tiles is left to the bytecode. */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool conveyorParentDraw(VMContext *ctx) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    Instance *self = ctx->currentCallFrame->self;
    if (self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || !hlResolve(ctx) || !isfinite(ctx->runner->mathEpsilon)) return false;
    RValue xscale = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_XSCALE, "image_xscale", -1);
    RValue yscale = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_YSCALE, "image_yscale", -1);
    RValue alpha = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_ALPHA, "image_alpha", -1);
    RValue x = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_X, "x", -1);
    RValue y = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_Y, "y", -1);
    RValue image = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_INDEX, "image_index", -1);
    RValue sprite = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_SPRITE_INDEX, "sprite_index", -1);
    if (!hlNumber(xscale) || !hlNumber(yscale) || !hlNumber(alpha) || !hlNumber(x) || !hlNumber(y) || !hlNumber(image) || !hlNumber(sprite)) return false;
    if (RValue_toReal(xscale) * RValue_toReal(yscale) > 4096) return false;
    for (RValue i = RValue_makeReal(0); uwCompare(ctx, i, yscale) < 0; i = uwAdd(i, RValue_makeInt32(1))) {
        for (RValue j = RValue_makeReal(0); uwCompare(ctx, j, xscale) < 0; j = uwAdd(j, RValue_makeInt32(1))) {
            RValue call[9] = {
                sprite, image, uwAdd(x, uwMul(j, RValue_makeInt32(20))), uwAdd(y, uwMul(i, RValue_makeInt32(20))),
                RValue_makeInt32(1), RValue_makeInt32(1), RValue_makeInt32(0), RValue_makeInt32(16777215), alpha,
            };
            hlDiscard(ctx, HL_FN_SPRITE_EXT, call, 9);
        }
    }
    return true;
}

/* obj_glowparticle_1's Step (Waterfall's drifting glow, dozens at once):
 *
 *     if (ap == 0) image_alpha += 0.25
 *     if (image_alpha > 0.6) ap = 1
 *     direction += random(6) - 3
 *     speed += random(0.04) - 0.02
 *     image_alpha -= 0.01
 *     if (image_alpha < 0.02) instance_destroy()
 *
 * The built-in variables go through the runner's own setters (direction and
 * speed set hspeed and vspeed) and are read back after each store. */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool glowParticleStep(VMContext *ctx) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    Instance *self = ctx->currentCallFrame->self;
    if (self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || !hlResolve(ctx) || !isfinite(ctx->runner->mathEpsilon)) return false;
    RValue ap = Instance_getSelfVar(self, hlVars[HL_AP]);
    RValue alpha = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_ALPHA, "image_alpha", -1);
    RValue direction = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_DIRECTION, "direction", -1);
    RValue speed = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_SPEED, "speed", -1);
    if (!hlNumber(ap) || !hlNumber(alpha) || !hlNumber(direction) || !hlNumber(speed)) return false;
    if (uwCompare(ctx, ap, RValue_makeInt32(0)) == 0) {
        VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_IMAGE_ALPHA, "image_alpha", uwAdd(alpha, RValue_makeReal((GMLReal) 0.25)), -1);
        alpha = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_ALPHA, "image_alpha", -1);
    }
    if (uwCompare(ctx, alpha, RValue_makeReal((GMLReal) 0.6)) > 0) {
        RValue one = RValue_makeReal(1);
        one.gmlStackType = GML_TYPE_VARIABLE;
        Instance_setSelfVar(self, hlVars[HL_AP], one);
    }
    RValue range = RValue_makeInt32(6);
    RValue r = hlCall(ctx, HL_FN_RANDOM, &range, 1);
    VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_DIRECTION, "direction", uwAdd(direction, uwSub(r, RValue_makeInt32(3))), -1);
    RValue_free(&r);
    speed = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_SPEED, "speed", -1); /* direction's setter keeps it, read it as the bytecode would */
    range = RValue_makeReal((GMLReal) 0.04);
    r = hlCall(ctx, HL_FN_RANDOM, &range, 1);
    VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_SPEED, "speed", uwAdd(speed, uwSub(r, RValue_makeReal((GMLReal) 0.02))), -1);
    RValue_free(&r);
    alpha = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_ALPHA, "image_alpha", -1);
    VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_IMAGE_ALPHA, "image_alpha", uwSub(alpha, RValue_makeReal((GMLReal) 0.01)), -1);
    alpha = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_ALPHA, "image_alpha", -1);
    if (uwCompare(ctx, alpha, RValue_makeReal((GMLReal) 0.02)) < 0) {
        RValue result = hlFn[HL_FN_DESTROY](ctx, NULL, 0);
        RValue_free(&result);
    }
    return true;
}

static void hlStore(Instance *self, int var, RValue value) {
    value.gmlStackType = GML_TYPE_VARIABLE;
    Instance_setSelfVar(self, hlVars[var], value);
}

static void hlSprite(VMContext *ctx, int32_t sprite, RValue image, RValue x, RValue y) {
    RValue call[4] = { RValue_makeInt32(sprite), image, x, y };
    hlDiscard(ctx, HL_FN_SPRITE, call, 4);
}

/* obj_brightwaterfall's Draw (Waterfall's glowing falls), a 20-pixel tile
 * frame around image_xscale by image_yscale cells, its frame siner / 5:
 *
 *     siner += 1
 *     if (image_xscale == 1) draw_sprite(1034, siner / 5, x, y)
 *     if (image_xscale > 1) {
 *         draw_sprite(1038, siner / 5, x, y)
 *         for (i = 1; i < image_xscale + 1; i += 1)
 *             if (i < image_xscale) draw_sprite(1036, siner / 5, x + i * 20, y)
 *             else { draw_sprite(1037, siner / 5, x + i * 20 - 20, y); break }
 *     }
 *     if (image_yscale > 1 && image_xscale == 1)
 *         for (i = 1; i <= image_yscale; i += 1) draw_sprite(1041, siner / 5, x, y + i * 20)
 *     if (image_yscale > 1 && image_xscale > 1)
 *         for (j = 1; j <= image_yscale; j += 1) {
 *             if (j < image_yscale) draw_sprite(1039, siner / 5, x, y + j * 20)
 *             if (j == image_yscale) draw_sprite(1044, siner / 5, x, y + j * 20 - 20)
 *             for (i = 1; i <= image_xscale; i += 1) {
 *                 if (j < image_yscale) draw_sprite(i == image_xscale ? 1040 : 1041, siner / 5,
 *                                                   x + i * 20 - (i == image_xscale ? 20 : 0), y + j * 20)
 *                 if (j == image_yscale) draw_sprite(i == image_xscale ? 1043 : 1042, siner / 5,
 *                                                    x + i * 20 - (i == image_xscale ? 20 : 0), y + j * 20 - 20)
 *             }
 *         }
 *
 * i and j are the instance's own variables, stored as the bytecode stores
 * them. Falls of more than 4096 cells are left to the bytecode. */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool brightWaterfallDraw(VMContext *ctx) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    Instance *self = ctx->currentCallFrame->self;
    if (self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || !hlResolve(ctx) || !isfinite(ctx->runner->mathEpsilon)) return false;
    RValue siner = Instance_getSelfVar(self, hlVars[HL_SINER]);
    RValue xscale = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_XSCALE, "image_xscale", -1);
    RValue yscale = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_YSCALE, "image_yscale", -1);
    RValue x = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_X, "x", -1);
    RValue y = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_Y, "y", -1);
    if (!hlNumber(siner) || !hlNumber(xscale) || !hlNumber(yscale) || !hlNumber(x) || !hlNumber(y)) return false;
    if (fabs((double) RValue_toReal(xscale) * (double) RValue_toReal(yscale)) > 4096) return false;
    siner = uwAdd(siner, RValue_makeInt32(1));
    hlStore(self, HL_SINER, siner);
    RValue frame = uwDiv(siner, RValue_makeReal(5));
    RValue one = RValue_makeInt32(1), twenty = RValue_makeInt32(20);
    if (uwCompare(ctx, xscale, one) == 0) hlSprite(ctx, 1034, frame, x, y);
    if (uwCompare(ctx, xscale, one) > 0) {
        hlSprite(ctx, 1038, frame, x, y);
        RValue i = RValue_makeReal(1);
        hlStore(self, HL_I, i);
        while (uwCompare(ctx, i, uwAdd(xscale, one)) < 0) {
            if (uwCompare(ctx, i, xscale) < 0) hlSprite(ctx, 1036, frame, uwAdd(x, uwMul(i, twenty)), y);
            else { hlSprite(ctx, 1037, frame, uwSub(uwAdd(x, uwMul(i, twenty)), twenty), y); break; }
            i = uwAdd(i, one);
            hlStore(self, HL_I, i);
        }
    }
    if (uwCompare(ctx, yscale, one) > 0 && uwCompare(ctx, xscale, one) == 0) {
        RValue i = RValue_makeReal(1);
        hlStore(self, HL_I, i);
        while (uwCompare(ctx, i, yscale) <= 0) {
            hlSprite(ctx, 1041, frame, x, uwAdd(y, uwMul(i, twenty)));
            i = uwAdd(i, one);
            hlStore(self, HL_I, i);
        }
    }
    if (uwCompare(ctx, yscale, one) > 0 && uwCompare(ctx, xscale, one) > 0) {
        RValue j = RValue_makeReal(1);
        hlStore(self, HL_J, j);
        while (uwCompare(ctx, j, yscale) <= 0) {
            RValue row = uwAdd(y, uwMul(j, twenty));
            if (uwCompare(ctx, j, yscale) < 0) hlSprite(ctx, 1039, frame, x, row);
            if (uwCompare(ctx, j, yscale) == 0) hlSprite(ctx, 1044, frame, x, uwSub(row, twenty));
            RValue i = RValue_makeReal(1);
            hlStore(self, HL_I, i);
            while (uwCompare(ctx, i, xscale) <= 0) {
                RValue column = uwAdd(x, uwMul(i, twenty));
                bool last = uwCompare(ctx, i, xscale) == 0;
                if (uwCompare(ctx, j, yscale) < 0) hlSprite(ctx, last ? 1040 : 1041, frame, last ? uwSub(column, twenty) : column, row);
                if (uwCompare(ctx, j, yscale) == 0) hlSprite(ctx, last ? 1043 : 1042, frame, last ? uwSub(column, twenty) : column, uwSub(row, twenty));
                i = uwAdd(i, one);
                hlStore(self, HL_I, i);
            }
            j = uwAdd(j, one);
            hlStore(self, HL_J, j);
        }
    }
    return true;
}

static void hlSpriteExt(VMContext *ctx, RValue sprite, RValue image, RValue x, RValue y, RValue xscale, RValue yscale, RValue alpha) {
    RValue call[9] = { sprite, image, x, y, xscale, yscale, RValue_makeInt32(0), RValue_makeInt32(16777215), alpha };
    hlDiscard(ctx, HL_FN_SPRITE_EXT, call, 9);
}

/* obj_cogsmall's Draw (Hotland's spinning cogs, cogno teeth each):
 *
 *     if (ck == 0) siner += 6
 *     if (ck == 1) siner -= 6
 *     draw_set_circle_precision(image_xscale >= 2 ? 8 : 4)
 *     for (i = 0; i < cogno; i += 1) {
 *         draw_set_color(128)
 *         r = image_xscale < 2 ? 0.3 : 0.4         (both tests made, as written)
 *         a = i / cogno * 360 + siner
 *         draw_circle(x - r * image_xscale + lengthdir_x(8, a) * image_xscale,
 *                     y - r * image_yscale + lengthdir_y(8, a) * image_yscale, 2 * image_xscale, 0)
 *     }
 *     if (image_xscale < 2) draw_sprite_ext(sprite_index, 0, x + offx, y + offy, image_xscale, image_yscale, 0, 16777215, 1)
 *     if (image_xscale >= 2) draw_sprite_ext(976, 0, x + offx, y + offy, image_xscale / 2, image_yscale / 2, 0, 16777215, 1)
 *
 * lengthdir_y's argument list is built (and called) before lengthdir_x's,
 * as the bytecode does. A cog of more than 4096 teeth is the bytecode's. */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool cogSmallDraw(VMContext *ctx) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    Instance *self = ctx->currentCallFrame->self;
    if (self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || !hlResolve(ctx) || !isfinite(ctx->runner->mathEpsilon)) return false;
    RValue ck = Instance_getSelfVar(self, hlVars[HL_CK]);
    RValue siner = Instance_getSelfVar(self, hlVars[HL_SINER]);
    RValue cogno = Instance_getSelfVar(self, hlVars[HL_COGNO]);
    RValue offx = Instance_getSelfVar(self, hlVars[HL_OFFX]);
    RValue offy = Instance_getSelfVar(self, hlVars[HL_OFFY]);
    RValue xscale = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_XSCALE, "image_xscale", -1);
    RValue yscale = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_YSCALE, "image_yscale", -1);
    RValue x = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_X, "x", -1);
    RValue y = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_Y, "y", -1);
    RValue sprite = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_SPRITE_INDEX, "sprite_index", -1);
    if (!hlNumber(ck) || !hlNumber(siner) || !hlNumber(cogno) || !hlNumber(offx) || !hlNumber(offy) || !hlNumber(xscale) ||
        !hlNumber(yscale) || !hlNumber(x) || !hlNumber(y) || !hlNumber(sprite)) return false;
    if (RValue_toReal(cogno) > 4096) return false;
    RValue six = RValue_makeInt32(6), two = RValue_makeInt32(2), eight = RValue_makeInt32(8);
    if (uwCompare(ctx, ck, RValue_makeInt32(0)) == 0) { siner = uwAdd(siner, six); hlStore(self, HL_SINER, siner); }
    if (uwCompare(ctx, ck, RValue_makeInt32(1)) == 0) { siner = uwSub(siner, six); hlStore(self, HL_SINER, siner); }
    RValue precision = RValue_makeInt32(uwCompare(ctx, xscale, two) >= 0 ? 8 : 4);
    hlDiscard(ctx, HL_FN_CIRCLE_PRECISION, &precision, 1);
    RValue i = RValue_makeReal(0);
    hlStore(self, HL_I, i);
    while (uwCompare(ctx, i, cogno) < 0) {
        RValue color = RValue_makeInt32(128);
        hlDiscard(ctx, HL_FN_COLOR, &color, 1);
        for (int pass = 0; pass < 2; pass++) {
            if (pass == 0 ? uwCompare(ctx, xscale, two) >= 0 : uwCompare(ctx, xscale, two) < 0) continue;
            RValue r = RValue_makeReal((GMLReal) (pass == 0 ? 0.3 : 0.4));
            RValue angle = uwAdd(uwMul(uwDiv(i, cogno), RValue_makeInt32(360)), siner);
            RValue args[2] = { eight, angle };
            RValue dy = hlCall(ctx, HL_FN_LENGTHDIR_Y, args, 2);
            RValue cy = uwAdd(uwSub(y, uwMul(r, yscale)), uwMul(dy, yscale));
            RValue_free(&dy);
            args[0] = eight; args[1] = angle;
            RValue dx = hlCall(ctx, HL_FN_LENGTHDIR_X, args, 2);
            RValue cx = uwAdd(uwSub(x, uwMul(r, xscale)), uwMul(dx, xscale));
            RValue_free(&dx);
            RValue call[4] = { cx, cy, uwMul(two, xscale), RValue_makeInt32(0) };
            hlDiscard(ctx, HL_FN_CIRCLE, call, 4);
        }
        i = uwAdd(i, RValue_makeInt32(1));
        hlStore(self, HL_I, i);
    }
    if (uwCompare(ctx, xscale, two) < 0)
        hlSpriteExt(ctx, sprite, RValue_makeInt32(0), uwAdd(x, offx), uwAdd(y, offy), xscale, yscale, RValue_makeInt32(1));
    if (uwCompare(ctx, xscale, two) >= 0)
        hlSpriteExt(ctx, RValue_makeInt32(976), RValue_makeInt32(0), uwAdd(x, offx), uwAdd(y, offy),
                    uwDiv(xscale, RValue_makeReal(2)), uwDiv(yscale, RValue_makeReal(2)), RValue_makeInt32(1));
    return true;
}

/* obj_hotland_bottomedge's Draw (the lit lower rim of Hotland's walkways),
 * frames siner / 2:
 *
 *     siner += 1
 *     if (image_xscale >= 0) {
 *         for (i = 0; i < image_xscale; i += 1)
 *             draw_sprite(i == 0 ? 980 : i == image_xscale - 1 ? 983 : 979, siner / 2, x + (i == 0 ? 0 : i * 20), y)
 *         draw_set_color(0)
 *         if (room == 171) draw_sprite_ext(978, 0, x, y + 19, 20 * image_xscale, 1, 0, 16777215, 1)
 *     } else {
 *         draw_sprite(983, siner / 2, x - 20, y)
 *         for (i = 1; i < -image_xscale; i += 1) draw_sprite(979, siner / 2, x - i * 20 - 20, y)
 *     } */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool hotlandBottomEdgeDraw(VMContext *ctx) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    Instance *self = ctx->currentCallFrame->self;
    if (self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || !hlResolve(ctx) || !isfinite(ctx->runner->mathEpsilon)) return false;
    RValue siner = Instance_getSelfVar(self, hlVars[HL_SINER]);
    RValue xscale = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_XSCALE, "image_xscale", -1);
    RValue x = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_X, "x", -1);
    RValue y = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_Y, "y", -1);
    RValue room = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_ROOM, "room", -1);
    if (!hlNumber(siner) || !hlNumber(xscale) || !hlNumber(x) || !hlNumber(y) || !hlNumber(room)) return false;
    if (fabs((double) RValue_toReal(xscale)) > 4096) return false;
    siner = uwAdd(siner, RValue_makeInt32(1));
    hlStore(self, HL_SINER, siner);
    RValue frame = uwDiv(siner, RValue_makeReal(2)), one = RValue_makeInt32(1), twenty = RValue_makeInt32(20);
    if (uwCompare(ctx, xscale, RValue_makeInt32(0)) >= 0) {
        RValue i = RValue_makeReal(0);
        hlStore(self, HL_I, i);
        while (uwCompare(ctx, i, xscale) < 0) {
            if (uwCompare(ctx, i, RValue_makeInt32(0)) == 0) hlSprite(ctx, 980, frame, x, y);
            else hlSprite(ctx, uwCompare(ctx, i, uwSub(xscale, one)) == 0 ? 983 : 979, frame, uwAdd(x, uwMul(i, twenty)), y);
            i = uwAdd(i, one);
            hlStore(self, HL_I, i);
        }
        RValue black = RValue_makeInt32(0);
        hlDiscard(ctx, HL_FN_COLOR, &black, 1);
        if (uwCompare(ctx, room, RValue_makeInt32(171)) == 0)
            hlSpriteExt(ctx, RValue_makeInt32(978), RValue_makeInt32(0), x, uwAdd(y, RValue_makeInt32(19)), uwMul(twenty, xscale), one, one);
    } else {
        hlSprite(ctx, 983, frame, uwSub(x, twenty), y);
        RValue i = RValue_makeReal(1);
        hlStore(self, HL_I, i);
        RValue span = RValue_makeReal(-RValue_toReal(xscale));
        while (uwCompare(ctx, i, span) < 0) {
            hlSprite(ctx, 979, frame, uwSub(uwSub(x, uwMul(i, twenty)), twenty), y);
            i = uwAdd(i, one);
            hlStore(self, HL_I, i);
        }
    }
    return true;
}

/* obj_hotland_rededge's Draw (the glowing red rims, 40-pixel tiles down):
 *
 *     siner += 1
 *     for (i = 0; i < image_yscale; i += 1) {
 *         if (i == 0) draw_sprite_ext(982, image_index, x, y + i * 40, 1, 1, 0, 16777215, abs(sin(siner / 16)))
 *         if (i > 0) draw_sprite_ext(sprite_index, image_index, x, y + i * 40, 1, 1, 0, 16777215, abs(sin(siner / 16)))
 *     }
 *
 * sin and abs are called each time, through the built-ins, so speed mode's
 * fast trig is the bytecode's own. */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool hotlandRedEdgeDraw(VMContext *ctx) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    Instance *self = ctx->currentCallFrame->self;
    if (self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || !hlResolve(ctx) || !isfinite(ctx->runner->mathEpsilon)) return false;
    RValue siner = Instance_getSelfVar(self, hlVars[HL_SINER]);
    RValue yscale = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_YSCALE, "image_yscale", -1);
    RValue x = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_X, "x", -1);
    RValue y = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_Y, "y", -1);
    RValue image = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_INDEX, "image_index", -1);
    RValue sprite = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_SPRITE_INDEX, "sprite_index", -1);
    if (!hlNumber(siner) || !hlNumber(yscale) || !hlNumber(x) || !hlNumber(y) || !hlNumber(image) || !hlNumber(sprite)) return false;
    if (RValue_toReal(yscale) > 4096) return false;
    siner = uwAdd(siner, RValue_makeInt32(1));
    hlStore(self, HL_SINER, siner);
    RValue one = RValue_makeInt32(1), zero = RValue_makeInt32(0);
    RValue i = RValue_makeReal(0);
    hlStore(self, HL_I, i);
    while (uwCompare(ctx, i, yscale) < 0) {
        for (int pass = 0; pass < 2; pass++) {
            if (pass == 0 ? uwCompare(ctx, i, zero) != 0 : uwCompare(ctx, i, zero) <= 0) continue;
            RValue angle = uwDiv(siner, RValue_makeReal(16));
            RValue s = hlCall(ctx, HL_FN_SIN, &angle, 1);
            RValue alpha = hlCall(ctx, HL_FN_ABS, &s, 1);
            RValue_free(&s);
            hlSpriteExt(ctx, pass == 0 ? RValue_makeInt32(982) : sprite, image, x, uwAdd(y, uwMul(i, RValue_makeInt32(40))), one, one, alpha);
            RValue_free(&alpha);
        }
        i = uwAdd(i, one);
        hlStore(self, HL_I, i);
    }
    return true;
}

/* obj_bouncersteam's Step (the puffs Hotland's bounce pads leave):
 *
 *     size += 0.08; image_xscale = size; image_yscale = size
 *     image_alpha -= 0.07
 *     if (image_alpha < 0.1) instance_destroy()
 *     image_angle += 6
 *
 * As in the bytecode, the event goes on after instance_destroy(). */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool bouncerSteamStep(VMContext *ctx) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    Instance *self = ctx->currentCallFrame->self;
    if (self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || !hlResolve(ctx) || !isfinite(ctx->runner->mathEpsilon)) return false;
    RValue size = Instance_getSelfVar(self, hlVars[HL_SIZE]);
    RValue alpha = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_ALPHA, "image_alpha", -1);
    RValue angle = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_ANGLE, "image_angle", -1);
    if (!hlNumber(size) || !hlNumber(alpha) || !hlNumber(angle)) return false;
    size = uwAdd(size, RValue_makeReal((GMLReal) 0.08));
    hlStore(self, HL_SIZE, size);
    VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_IMAGE_XSCALE, "image_xscale", size, -1);
    VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_IMAGE_YSCALE, "image_yscale", size, -1);
    alpha = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_ALPHA, "image_alpha", -1);
    VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_IMAGE_ALPHA, "image_alpha", uwSub(alpha, RValue_makeReal((GMLReal) 0.07)), -1);
    alpha = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_ALPHA, "image_alpha", -1);
    if (uwCompare(ctx, alpha, RValue_makeReal((GMLReal) 0.1)) < 0) {
        RValue result = hlFn[HL_FN_DESTROY](ctx, NULL, 0);
        RValue_free(&result);
    }
    angle = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_ANGLE, "image_angle", -1);
    VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_IMAGE_ANGLE, "image_angle", uwAdd(angle, RValue_makeInt32(6)), -1);
    return true;
}

/* obj_bounceright's Step (Hotland's bounce pads), when idle: of its 1300
 * bytes, a pad that isn't mid-bounce runs only btime -= 1 and the tests
 * that find con in none of 1, 2, 4, 5, 6 or 8 and goldshift not 1. Those
 * tests are made first, with nothing changed; a pad doing anything else
 * (or with goldshift == 1) is left to the bytecode. */
static bool bounceRightStep(VMContext *ctx) {
    Instance *self = ctx->currentCallFrame->self;
    if (self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || !hlResolve(ctx) || !isfinite(ctx->runner->mathEpsilon)) return false;
    RValue btime = Instance_getSelfVar(self, hlVars[HL_BTIME]);
    RValue con = Instance_getSelfVar(self, hlVars[HL_CON]);
    RValue goldshift = Instance_getSelfVar(self, hlVars[HL_GOLDSHIFT]);
    if (!hlNumber(btime) || !hlNumber(con) || !hlNumber(goldshift)) return false;
    static const int32_t active[] = { 1, 2, 4, 5, 6, 8 };
    for (size_t k = 0; k < sizeof(active) / sizeof(active[0]); k++)
        if (uwCompare(ctx, con, RValue_makeInt32(active[k])) == 0) return false;
    if (uwCompare(ctx, goldshift, RValue_makeInt32(1)) == 0) return false;
    hlStore(self, HL_BTIME, uwSub(btime, RValue_makeInt32(1)));
    return true;
}

/* obj_steamplume2's Step (the plumes over Hotland's vents):
 *
 *     image_xscale += 0.1; image_yscale += 0.1
 *     t += 1
 *     if (t > 7) image_alpha -= 0.08
 *     if (image_alpha <= 0.02) instance_destroy()
 *     image_angle += aa
 *
 * Built-ins are read back after each store, as the bytecode reads them. */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool steamPlumeStep(VMContext *ctx) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    Instance *self = ctx->currentCallFrame->self;
    if (self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || !hlResolve(ctx) || !isfinite(ctx->runner->mathEpsilon)) return false;
    RValue t = Instance_getSelfVar(self, hlVars[HL_T]);
    RValue aa = Instance_getSelfVar(self, hlVars[HL_AA]);
    if (!hlNumber(t) || !hlNumber(aa)) return false;
    RValue tenth = RValue_makeReal((GMLReal) 0.1);
    RValue v = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_XSCALE, "image_xscale", -1);
    VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_IMAGE_XSCALE, "image_xscale", uwAdd(v, tenth), -1);
    v = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_YSCALE, "image_yscale", -1);
    VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_IMAGE_YSCALE, "image_yscale", uwAdd(v, tenth), -1);
    t = uwAdd(t, RValue_makeInt32(1));
    hlStore(self, HL_T, t);
    if (uwCompare(ctx, t, RValue_makeInt32(7)) > 0) {
        v = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_ALPHA, "image_alpha", -1);
        VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_IMAGE_ALPHA, "image_alpha", uwSub(v, RValue_makeReal((GMLReal) 0.08)), -1);
    }
    v = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_ALPHA, "image_alpha", -1);
    if (uwCompare(ctx, v, RValue_makeReal((GMLReal) 0.02)) <= 0) {
        RValue result = hlFn[HL_FN_DESTROY](ctx, NULL, 0);
        RValue_free(&result);
    }
    v = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_ANGLE, "image_angle", -1);
    VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_IMAGE_ANGLE, "image_angle", uwAdd(v, aa), -1);
    return true;
}

/* obj_roundedge's Draw, the rainbow rim of Star Blazing (battle 255):
 *
 *     if (edge == 0) edge = 0.1;  if (part == 0) part = 1
 *     wp = w0 / part; hp = h0 / part
 *     lside = view_xview[0]; rside = view_xview[0] + view_wview[0]
 *     side = 0; curx = 0; size = 1
 *     col += 1; color = make_color_hsv(col, 233, 200); if (col > 254) col = 0
 *     for (i = 0; i < part; i += 1) {
 *         draw_sprite_part_ext(image, image_index, wp*i + x, 0, wp*i, 999,
 *             room_width/2 + wp*i - 6, 0 - wp*i/2, i, i, color, image_alpha)
 *         draw_sprite_part_ext(image, image_index, wp*i + x, 0, wp*i, 999,
 *             room_width/2 - wp*i + 6, 0 - wp*i/2, -i, i, color, image_alpha)
 *     }
 *     x += rotspeed; if (x > 800) x -= 800; if (x < 0) x += 800
 *     ftimer += 1
 *     ... the white flash and obj_asriel_body's cue while 630 < ftimer < 685 ...
 *     draw_set_alpha(1)
 *
 * The flash frames are the bytecode's: declined before anything changes. */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool roundedgeDraw(VMContext *ctx) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    Instance *self = ctx->currentCallFrame->self;
    if (self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || !hlResolve(ctx) || !isfinite(ctx->runner->mathEpsilon)) return false;
    static const int numbers[] = { HL_EDGE, HL_PART, HL_W0, HL_H0, HL_COL, HL_IMAGE, HL_ROTSPEED, HL_FTIMER };
    for (size_t k = 0; k < sizeof(numbers) / sizeof(numbers[0]); k++)
        if (!hlNumber(Instance_getSelfVar(self, hlVars[numbers[k]]))) return false;
    RValue ftimer = uwAdd(Instance_getSelfVar(self, hlVars[HL_FTIMER]), RValue_makeInt32(1));
    if (uwCompare(ctx, ftimer, RValue_makeInt32(630)) > 0 && uwCompare(ctx, ftimer, RValue_makeInt32(685)) < 0) return false;
    RValue part = Instance_getSelfVar(self, hlVars[HL_PART]);
    if (RValue_toReal(part) > 4096) return false;
    RValue x = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_X, "x", -1);
    RValue alpha = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_ALPHA, "image_alpha", -1);
    RValue imageIndex = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_INDEX, "image_index", -1);
    RValue roomWidth = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_ROOM_WIDTH, "room_width", -1);
    RValue xview = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_VIEW_XVIEW, "view_xview", 0);
    RValue wview = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_VIEW_WVIEW, "view_wview", 0);
    if (!hlNumber(x) || !hlNumber(alpha) || !hlNumber(imageIndex) || !hlNumber(roomWidth) || !hlNumber(xview) || !hlNumber(wview)) return false;

    if (uwCompare(ctx, Instance_getSelfVar(self, hlVars[HL_EDGE]), RValue_makeInt32(0)) == 0) hlStore(self, HL_EDGE, RValue_makeReal((GMLReal) 0.1));
    if (uwCompare(ctx, part, RValue_makeInt32(0)) == 0) { part = RValue_makeReal(1); hlStore(self, HL_PART, part); }
    RValue wp = uwDiv(Instance_getSelfVar(self, hlVars[HL_W0]), part);
    hlStore(self, HL_WP, wp);
    hlStore(self, HL_HP, uwDiv(Instance_getSelfVar(self, hlVars[HL_H0]), part));
    hlStore(self, HL_LSIDE, xview);
    hlStore(self, HL_RSIDE, uwAdd(xview, wview));
    hlStore(self, HL_SIDE, RValue_makeReal(0));
    hlStore(self, HL_CURX, RValue_makeReal(0));
    hlStore(self, HL_SIZE, RValue_makeReal(1));
    RValue col = uwAdd(Instance_getSelfVar(self, hlVars[HL_COL]), RValue_makeInt32(1));
    hlStore(self, HL_COL, col);
    RValue hsv[3] = { col, RValue_makeInt32(233), RValue_makeInt32(200) };
    hlStore(self, HL_COLOR, hlCall(ctx, HL_FN_HSV, hsv, 3));
    RValue color = Instance_getSelfVar(self, hlVars[HL_COLOR]);
    if (uwCompare(ctx, col, RValue_makeInt32(254)) > 0) hlStore(self, HL_COL, RValue_makeReal(0));
    RValue image = Instance_getSelfVar(self, hlVars[HL_IMAGE]);
    RValue half = uwDiv(roomWidth, RValue_makeReal(2));
    RValue i = RValue_makeReal(0);
    hlStore(self, HL_I, i);
    while (uwCompare(ctx, i, part) < 0) {
        RValue w = uwMul(wp, i);
        RValue y = uwSub(RValue_makeInt32(0), uwDiv(w, RValue_makeReal(2)));
        RValue left = uwAdd(w, x);
        RValue right[12] = { image, imageIndex, left, RValue_makeInt32(0), w, RValue_makeInt32(999),
            uwSub(uwAdd(half, w), RValue_makeInt32(6)), y, i, i, color, alpha };
        hlDiscard(ctx, HL_FN_SPRITE_PART_EXT, right, 12);
        RValue mirror[12] = { image, imageIndex, left, RValue_makeInt32(0), w, RValue_makeInt32(999),
            uwAdd(uwSub(half, w), RValue_makeInt32(6)), y, RValue_makeReal(-RValue_toReal(i)), i, color, alpha };
        hlDiscard(ctx, HL_FN_SPRITE_PART_EXT, mirror, 12);
        i = uwAdd(i, RValue_makeInt32(1));
        hlStore(self, HL_I, i);
    }
    x = uwAdd(x, Instance_getSelfVar(self, hlVars[HL_ROTSPEED]));
    VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_X, "x", x, -1);
    x = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_X, "x", -1);
    if (uwCompare(ctx, x, RValue_makeInt32(800)) > 0) {
        VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_X, "x", uwSub(x, RValue_makeInt32(800)), -1);
        x = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_X, "x", -1);
    }
    if (uwCompare(ctx, x, RValue_makeInt32(0)) < 0)
        VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_X, "x", uwAdd(x, RValue_makeInt32(800)), -1);
    hlStore(self, HL_FTIMER, ftimer);
    RValue one = RValue_makeInt32(1);
    hlDiscard(ctx, HL_FN_ALPHA, &one, 1);
    return true;
}
