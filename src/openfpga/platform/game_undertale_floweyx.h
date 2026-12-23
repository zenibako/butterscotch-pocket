/* Two of the Photoshop Flowey fight's busiest Step events, run natively in
 * every mode: obj_mouthball_s (the trailing balls of the mouth attack) and
 * obj_floweyx_flame (the homing flames). Included by game_undertale.c after
 * game_undertale_pipes.h; uses writer.h's uwAdd/uwSub/uwMul/uwCompare and
 * hotland.h's hlNumber.
 *
 * Starting point: Cinnamon's natives of the same names
 * (gml_object_obj_mouthball_s_step_0, gml_object_obj_floweyx_flame_step_0),
 * https://github.com/Project-Sunshine-Native/cinnamon-runner at 36d0a8f,
 * AGPL-3.0. Rewritten against this game's bytecode (BS_DISASM), which is the
 * reference: every built-in variable is read and written through the VM's
 * own getters and setters at the point the bytecode reads or writes it (so
 * hspeed's and vspeed's side effects on speed and direction, and the float
 * fields' rounding, are the VM's), and the same built-in calls are made in
 * the same order. Every read is checked first, so a decline writes nothing. */

enum { FX_FN_SIN, FX_FN_DESTROY, FX_FN_MERGE, FX_FN_COUNT };
enum { FX_NOWSIZE, FX_SIZE, FX_SINER, FX_DONT, FX_XPREV2, FX_YPREV2, FX_XPREV3, FX_YPREV3, FX_XPREV4, FX_YPREV4, FX_PARENT, FX_RP, FX_VAR_COUNT };
static BuiltinFunc fxFn[FX_FN_COUNT];
static int32_t fxVars[FX_VAR_COUNT], fxHeartObject;

static bool fxResolve(VMContext *ctx) {
    if (floweyxStepResolved != 0) return floweyxStepResolved > 0;
    floweyxStepResolved = -1;
    static const char *const functions[FX_FN_COUNT] = { "sin", "instance_destroy", "merge_color" };
    static const char *const names[FX_VAR_COUNT] = { "nowsize", "size", "siner", "dont", "xprev2", "yprev2", "xprev3", "yprev3", "xprev4", "yprev4", "parent", "rp" };
    for (int i = 0; i < FX_FN_COUNT; i++) if ((fxFn[i] = VM_findBuiltin(ctx, functions[i])) == NULL) return false;
    for (int i = 0; i < FX_VAR_COUNT; i++) if ((fxVars[i] = utScopedVarID(ctx, names[i], INSTANCE_SELF)) < 0) return false;
    fxHeartObject = -1;
    for (uint32_t i = 0; i < ctx->dataWin->objt.count; i++)
        if (ctx->dataWin->objt.objects[i].name != NULL && strcmp(ctx->dataWin->objt.objects[i].name, "obj_vsflowey_heart") == 0) fxHeartObject = (int32_t) i;
    if (fxHeartObject < 0) return false;
    floweyxStepResolved = 1;
    return true;
}

static RValue fxCall(VMContext *ctx, int fn, RValue *args, int32_t count) {
    for (int32_t i = 0; i < count; i++) args[i].gmlStackType = GML_TYPE_VARIABLE;
    return fxFn[fn](ctx, args, count);
}

static void fxDestroy(VMContext *ctx) {
    RValue result = fxCall(ctx, FX_FN_DESTROY, NULL, 0);
    RValue_free(&result);
}

static RValue fxSelf(Instance *self, int var) { return Instance_getSelfVar(self, fxVars[var]); }

static void fxStore(Instance *self, int var, RValue value) {
    value.gmlStackType = GML_TYPE_VARIABLE;
    Instance_setSelfVar(self, fxVars[var], value);
}

static RValue fxGet(VMContext *ctx, Instance *inst, int16_t id, const char *name) {
    return VMBuiltins_getVariable(ctx, inst, id, name, -1);
}

static void fxSet(VMContext *ctx, Instance *inst, int16_t id, const char *name, RValue value) {
    VMBuiltins_setVariable(ctx, inst, id, name, value, -1);
}

static Instance *fxEventSelf(VMContext *ctx) {
    Instance *self = ctx->currentCallFrame->self;
    if (self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || ctx->runner == NULL ||
        !isfinite(ctx->runner->mathEpsilon) || !fxResolve(ctx)) return NULL;
    return self;
}

/* obj_mouthball_s Step:
 *
 *     if (nowsize < size) nowsize += 0.1
 *     if (nowsize > size) nowsize = size
 *     image_xscale = nowsize + sin(siner / 6) * 0.1
 *     image_yscale = nowsize + sin(siner / 6) * 0.1
 *     if (dont == 0) {
 *         xprev4 = xprev3; yprev4 = yprev3; xprev3 = xprev2; yprev3 = yprev2
 *         xprev2 = xprevious; yprev2 = yprevious
 *         x = parent.xprev4; y = parent.yprev4
 *     }
 *     if (dont == 1) instance_destroy()
 *     siner += 1
 *
 * parent is read as an integer (conv.v.i): an instance id or an object's
 * first active instance; anything else is the bytecode's. */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool mouthballStep(VMContext *ctx) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    Instance *self = fxEventSelf(ctx);
    if (self == NULL) return false;
    RValue nowsize = fxSelf(self, FX_NOWSIZE), size = fxSelf(self, FX_SIZE), siner = fxSelf(self, FX_SINER), dont = fxSelf(self, FX_DONT);
    if (!hlNumber(nowsize) || !hlNumber(size) || !hlNumber(siner) || !hlNumber(dont)) return false;
    bool follows = uwCompare(ctx, dont, RValue_makeInt32(0)) == 0;
    Instance *parent = NULL;
    RValue history[4];
    if (follows) {
        static const int moved[4] = { FX_XPREV3, FX_YPREV3, FX_XPREV2, FX_YPREV2 };
        for (int k = 0; k < 4; k++) if (!hlNumber(history[k] = fxSelf(self, moved[k]))) return false;
        RValue target = fxSelf(self, FX_PARENT);
        if (!hlNumber(target)) return false;
        GMLReal id = RValue_toReal(target);
        if (id < 0 || id > (GMLReal) INT32_MAX || id != (GMLReal) (int32_t) id) return false;
        parent = VM_findInstanceByTarget(ctx, (int32_t) id);
        if (parent == NULL) return false;
        /* The parent's history is read after this instance's own has moved. */
        if (parent != self && (!hlNumber(Instance_getSelfVar(parent, fxVars[FX_XPREV4])) ||
                               !hlNumber(Instance_getSelfVar(parent, fxVars[FX_YPREV4])))) return false;
    }

    if (uwCompare(ctx, nowsize, size) < 0) {
        nowsize = uwAdd(nowsize, RValue_makeReal((GMLReal) 0.1));
        fxStore(self, FX_NOWSIZE, nowsize);
    }
    if (uwCompare(ctx, nowsize, size) > 0) {
        nowsize = size;
        fxStore(self, FX_NOWSIZE, nowsize);
    }
    for (int axis = 0; axis < 2; axis++) {
        RValue angle = uwDiv(siner, RValue_makeReal(6));
        RValue wave = fxCall(ctx, FX_FN_SIN, &angle, 1);
        RValue scale = uwAdd(nowsize, uwMul(wave, RValue_makeReal((GMLReal) 0.1)));
        RValue_free(&wave);
        if (axis == 0) fxSet(ctx, self, BUILTIN_VAR_IMAGE_XSCALE, "image_xscale", scale);
        else fxSet(ctx, self, BUILTIN_VAR_IMAGE_YSCALE, "image_yscale", scale);
    }
    if (follows) {
        fxStore(self, FX_XPREV4, history[0]);
        fxStore(self, FX_YPREV4, history[1]);
        fxStore(self, FX_XPREV3, history[2]);
        fxStore(self, FX_YPREV3, history[3]);
        fxStore(self, FX_XPREV2, fxGet(ctx, self, BUILTIN_VAR_XPREVIOUS, "xprevious"));
        fxStore(self, FX_YPREV2, fxGet(ctx, self, BUILTIN_VAR_YPREVIOUS, "yprevious"));
        fxSet(ctx, self, BUILTIN_VAR_X, "x", Instance_getSelfVar(parent, fxVars[FX_XPREV4]));
        fxSet(ctx, self, BUILTIN_VAR_Y, "y", Instance_getSelfVar(parent, fxVars[FX_YPREV4]));
    }
    if (uwCompare(ctx, dont, RValue_makeInt32(1)) == 0) fxDestroy(ctx);
    fxStore(self, FX_SINER, uwAdd(siner, RValue_makeInt32(1)));
    return true;
}

/* obj_floweyx_flame Step:
 *
 *     image_angle = direction; friction = 0.3
 *     if (hspeed > 0) hspeed -= 0.1
 *     if (hspeed < 0) hspeed += 0.1
 *     if (obj_vsflowey_heart.x + 8 > x) hspeed += 0.1
 *     if (obj_vsflowey_heart.y + 8 > y) vspeed += 0.1
 *     if (obj_vsflowey_heart.y + 8 < y) vspeed -= 0.12
 *     if (obj_vsflowey_heart.x + 8 < x) hspeed -= 0.1
 *     if (y > 380) hspeed *= 1.12
 *     image_xscale = size; image_yscale = size
 *     if (image_index > 9 && rp < 2) { image_index = 5; rp += 1 }
 *     if (image_index > 18) {
 *         if (image_alpha > 0.8) image_alpha = 0.8
 *         image_blend = merge_color(image_blend, 16776960, 0.1)
 *         image_alpha -= 0.05
 *         if (image_alpha <= 0.1) instance_destroy()
 *     }
 *     if (image_index >= 40) instance_destroy()
 *
 * The heart is obj_vsflowey_heart's first active instance; with none, the
 * bytecode's own warning and zero stand. */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool floweyxFlameStep(VMContext *ctx) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    Instance *self = fxEventSelf(ctx);
    if (self == NULL) return false;
    Instance *heart = VM_findInstanceByTarget(ctx, fxHeartObject);
    RValue size = fxSelf(self, FX_SIZE);
    if (heart == NULL || !hlNumber(size)) return false;
    RValue image = fxGet(ctx, self, BUILTIN_VAR_IMAGE_INDEX, "image_index");
    bool rewinds = uwCompare(ctx, image, RValue_makeInt32(9)) > 0;
    RValue rp = RValue_makeReal(0);
    if (rewinds && !hlNumber(rp = fxSelf(self, FX_RP))) return false;

    RValue zero = RValue_makeInt32(0), eight = RValue_makeInt32(8);
    RValue tenth = RValue_makeReal((GMLReal) 0.1);
    fxSet(ctx, self, BUILTIN_VAR_IMAGE_ANGLE, "image_angle", fxGet(ctx, self, BUILTIN_VAR_DIRECTION, "direction"));
    fxSet(ctx, self, BUILTIN_VAR_FRICTION, "friction", RValue_makeReal((GMLReal) 0.3));
#define FX_HSPEED() fxGet(ctx, self, BUILTIN_VAR_HSPEED, "hspeed")
#define FX_VSPEED() fxGet(ctx, self, BUILTIN_VAR_VSPEED, "vspeed")
#define FX_SET_HSPEED(v) fxSet(ctx, self, BUILTIN_VAR_HSPEED, "hspeed", (v))
#define FX_SET_VSPEED(v) fxSet(ctx, self, BUILTIN_VAR_VSPEED, "vspeed", (v))
    if (uwCompare(ctx, FX_HSPEED(), zero) > 0) FX_SET_HSPEED(uwSub(FX_HSPEED(), tenth));
    if (uwCompare(ctx, FX_HSPEED(), zero) < 0) FX_SET_HSPEED(uwAdd(FX_HSPEED(), tenth));
    RValue heartX = uwAdd(fxGet(ctx, heart, BUILTIN_VAR_X, "x"), eight);
    if (uwCompare(ctx, heartX, fxGet(ctx, self, BUILTIN_VAR_X, "x")) > 0) FX_SET_HSPEED(uwAdd(FX_HSPEED(), tenth));
    RValue heartY = uwAdd(fxGet(ctx, heart, BUILTIN_VAR_Y, "y"), eight);
    if (uwCompare(ctx, heartY, fxGet(ctx, self, BUILTIN_VAR_Y, "y")) > 0) FX_SET_VSPEED(uwAdd(FX_VSPEED(), tenth));
    heartY = uwAdd(fxGet(ctx, heart, BUILTIN_VAR_Y, "y"), eight);
    if (uwCompare(ctx, heartY, fxGet(ctx, self, BUILTIN_VAR_Y, "y")) < 0) FX_SET_VSPEED(uwSub(FX_VSPEED(), RValue_makeReal((GMLReal) 0.12)));
    heartX = uwAdd(fxGet(ctx, heart, BUILTIN_VAR_X, "x"), eight);
    if (uwCompare(ctx, heartX, fxGet(ctx, self, BUILTIN_VAR_X, "x")) < 0) FX_SET_HSPEED(uwSub(FX_HSPEED(), tenth));
    if (uwCompare(ctx, fxGet(ctx, self, BUILTIN_VAR_Y, "y"), RValue_makeInt32(380)) > 0)
        FX_SET_HSPEED(uwMul(FX_HSPEED(), RValue_makeReal((GMLReal) 1.12)));
#undef FX_HSPEED
#undef FX_VSPEED
#undef FX_SET_HSPEED
#undef FX_SET_VSPEED
    fxSet(ctx, self, BUILTIN_VAR_IMAGE_XSCALE, "image_xscale", size);
    fxSet(ctx, self, BUILTIN_VAR_IMAGE_YSCALE, "image_yscale", size);
    if (rewinds && uwCompare(ctx, rp, RValue_makeInt32(2)) < 0) {
        fxSet(ctx, self, BUILTIN_VAR_IMAGE_INDEX, "image_index", RValue_makeReal(5)); /* pop.v.i: a real */
        fxStore(self, FX_RP, uwAdd(rp, RValue_makeInt32(1)));
    }
    if (uwCompare(ctx, fxGet(ctx, self, BUILTIN_VAR_IMAGE_INDEX, "image_index"), RValue_makeInt32(18)) > 0) {
        if (uwCompare(ctx, fxGet(ctx, self, BUILTIN_VAR_IMAGE_ALPHA, "image_alpha"), RValue_makeReal((GMLReal) 0.8)) > 0)
            fxSet(ctx, self, BUILTIN_VAR_IMAGE_ALPHA, "image_alpha", RValue_makeReal((GMLReal) 0.8));
        RValue call[3] = { fxGet(ctx, self, BUILTIN_VAR_IMAGE_BLEND, "image_blend"), RValue_makeInt32(16776960), tenth };
        RValue blend = fxCall(ctx, FX_FN_MERGE, call, 3);
        fxSet(ctx, self, BUILTIN_VAR_IMAGE_BLEND, "image_blend", blend);
        RValue_free(&blend);
        RValue alpha = uwSub(fxGet(ctx, self, BUILTIN_VAR_IMAGE_ALPHA, "image_alpha"), RValue_makeReal((GMLReal) 0.05));
        fxSet(ctx, self, BUILTIN_VAR_IMAGE_ALPHA, "image_alpha", alpha);
        if (uwCompare(ctx, fxGet(ctx, self, BUILTIN_VAR_IMAGE_ALPHA, "image_alpha"), tenth) <= 0) fxDestroy(ctx);
    }
    if (uwCompare(ctx, fxGet(ctx, self, BUILTIN_VAR_IMAGE_INDEX, "image_index"), RValue_makeInt32(40)) >= 0) fxDestroy(ctx);
    return true;
}
