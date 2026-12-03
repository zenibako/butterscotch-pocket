/* Native stand-ins for two of Undertale's bullet events (see of_native.c).
 * Included by game_undertale.c only.
 *
 * Each does what its bytecode does, operation for operation, through the same
 * routines the interpreter uses: the built-in functions themselves (sin,
 * collision_rectangle, event_user, draw_line_width), the built-in variable
 * getters and setters, and the array store. Whatever a stand-in does not
 * mirror exactly it leaves to the bytecode, before changing anything. */

enum { BULLET_S, BULLET_SV, BULLET_SF, BULLET_XPREV, BULLET_YPREV, BULLET_VAR_COUNT };
static int32_t bulletVars[BULLET_VAR_COUNT];
enum { BULLET_FN_SIN, BULLET_FN_COLLISION_RECTANGLE, BULLET_FN_EVENT_USER, BULLET_FN_SET_COLOR, BULLET_FN_LINE_WIDTH, BULLET_FN_COUNT };
static BuiltinFunc bulletFn[BULLET_FN_COUNT];

static bool bulletResolve(VMContext *ctx) {
    if (!bulletVarsResolved) {
        static const char *const names[BULLET_VAR_COUNT] = { "s", "sv", "sf", "xprev", "yprev" };
        static const char *const functions[BULLET_FN_COUNT] = { "sin", "collision_rectangle", "event_user", "draw_set_color", "draw_line_width" };
        for (int i = 0; i < BULLET_VAR_COUNT; i++) bulletVars[i] = VM_getOrAllocateVarID(ctx, names[i]);
        for (int i = 0; i < BULLET_FN_COUNT; i++) bulletFn[i] = VM_findBuiltin(ctx, functions[i]);
        bulletVarsResolved = true;
    }
    for (int i = 0; i < BULLET_FN_COUNT; i++) if (bulletFn[i] == NULL) return false;
    return true;
}

static bool bulletNumber(RValue value) {
    return (value.type == RVALUE_INT32 || value.type == RVALUE_REAL) && isfinite(RValue_toReal(value));
}

/* A value as a push.v leaves it on the stack. */
static RValue bulletPushed(RValue value) {
    value.gmlStackType = GML_TYPE_VARIABLE;
    return value;
}

/* obj_sinefire_asghelix's Step (Asgore's fire helix, up to 256 at once):
 *
 *     s += 1
 *     x += sin(s / sv) * sf
 *     if (y > room_height + 100) instance_destroy()
 *     if (collision_rectangle(bbox_left, bbox_top, bbox_right, bbox_bottom, 744, 0, 1)) event_user(0)
 *
 * The step that destroys the fireball is the bytecode's: nothing here changes
 * y, so that test is made first, on the values the bytecode would see. */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool asgoreHelixFireStep(VMContext *ctx) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    Instance *self = ctx->currentCallFrame->self;
    Runner *runner = ctx->runner;
    if (self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || runner == NULL || !bulletResolve(ctx)) return false;
    RValue s = Instance_getSelfVar(self, bulletVars[BULLET_S]);
    RValue sv = Instance_getSelfVar(self, bulletVars[BULLET_SV]);
    RValue sf = Instance_getSelfVar(self, bulletVars[BULLET_SF]);
    if (!bulletNumber(s) || !bulletNumber(sv) || !bulletNumber(sf)) return false;
    RValue x = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_X, "x", -1);
    RValue y = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_Y, "y", -1);
    RValue roomHeight = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_ROOM_HEIGHT, "room_height", -1);
    if (!bulletNumber(x) || !bulletNumber(y) || !bulletNumber(roomHeight)) return false;
    GMLReal epsilon = runner->mathEpsilon;
    if (!isfinite(epsilon)) return false;
    /* y > room_height + 100: Add of the two (an integer when both are), then Cmp's numeric path. */
    GMLReal limit = roomHeight.type == RVALUE_INT32 ? (GMLReal) (int32_t) ((uint32_t) roomHeight.int32 + 100u)
                                                    : roomHeight.real + (GMLReal) 100;
    GMLReal diff = RValue_toReal(y) - limit;
    if (!(GMLReal_fabs(diff) <= epsilon) && !(diff < 0)) return false; /* the destroying step */

    /* s += 1 */
    RValue next = s.type == RVALUE_INT32 ? RValue_makeInt32((int32_t) ((uint32_t) s.int32 + 1u)) : RValue_makeReal(s.real + (GMLReal) 1);
    Instance_setSelfVar(self, bulletVars[BULLET_S], bulletPushed(next));
    /* x += sin(s / sv) * sf */
    RValue angle = bulletPushed(RValue_makeReal(RValue_toReal(next) / RValue_toReal(sv)));
    RValue sine = bulletFn[BULLET_FN_SIN](ctx, &angle, 1);
    /* Mul and Add of two numbers: an integer only when both are. */
    RValue product = sine.type == RVALUE_INT32 && sf.type == RVALUE_INT32
        ? RValue_makeInt32((int32_t) ((uint32_t) sine.int32 * (uint32_t) sf.int32))
        : RValue_makeReal(RValue_toReal(sine) * RValue_toReal(sf));
    RValue moved = x.type == RVALUE_INT32 && product.type == RVALUE_INT32
        ? RValue_makeInt32((int32_t) ((uint32_t) x.int32 + (uint32_t) product.int32))
        : RValue_makeReal(RValue_toReal(x) + RValue_toReal(product));
    VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_X, "x", bulletPushed(moved), -1);

    /* collision_rectangle(bbox_left, bbox_top, bbox_right, bbox_bottom, 744, 0, 1), then event_user(0) */
    RValue args[7] = {
        bulletPushed(VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_BBOX_LEFT, "bbox_left", -1)),
        bulletPushed(VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_BBOX_TOP, "bbox_top", -1)),
        bulletPushed(VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_BBOX_RIGHT, "bbox_right", -1)),
        bulletPushed(VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_BBOX_BOTTOM, "bbox_bottom", -1)),
        bulletPushed(RValue_makeInt32(744)), bulletPushed(RValue_makeInt32(0)), bulletPushed(RValue_makeInt32(1)),
    };
    RValue hit = bulletFn[BULLET_FN_COLLISION_RECTANGLE](ctx, args, 7);
    bool touching = RValue_toBool(hit);
    RValue_free(&hit);
    for (int i = 0; i < 4; i++) RValue_free(&args[i]);
    if (touching) {
        RValue zero = bulletPushed(RValue_makeInt32(0));
        RValue result = bulletFn[BULLET_FN_EVENT_USER](ctx, &zero, 1);
        RValue_free(&result);
    }
    return true;
}

/* Whether a self variable holds a list of at least `count` plain numbers. */
static bool bulletNumberList(Instance *self, int32_t id, int32_t count) {
    RValue list = Instance_getSelfVar(self, id);
    if (list.type != RVALUE_ARRAY || list.array == NULL || GMLArray_height2D(list.array) != 1 ||
        GMLArray_length1D(list.array) < count) return false;
    for (int32_t i = 0; i < count; i++) {
        RValue value = GMLArray_get(list.array, i);
        if (value.type != RVALUE_INT32 && value.type != RVALUE_REAL) return false;
    }
    return true;
}

/* obj_ultimatrail's Draw (the tail of each of Asriel's ultima bullets, up to 29 at once):
 *
 *     for (i = 12; i > 0; i -= 1) { xprev[i] = xprev[i - 1]; yprev[i] = yprev[i - 1] }
 *     xprev[0] = x; yprev[0] = y
 *     draw_set_color(image_blend)
 *     draw_line_width(xprev[10], yprev[10], xprev[12], yprev[12], 2)
 *     draw_line_width(xprev[8], yprev[8], xprev[10], yprev[10], 4)
 *     draw_line_width(xprev[4], yprev[4], xprev[8], yprev[8], 6)
 *     draw_line_width(x, y, xprev[4], yprev[4], 8)
 *
 * 425 operations, nearly all of them moving the two lists along by one. */
static bool ultimaTrailDraw(VMContext *ctx) {
    Instance *self = ctx->currentCallFrame->self;
    if (self == NULL || self->objectIndex == STRUCT_OBJECT_INDEX || ctx->runner == NULL || !bulletResolve(ctx)) return false;
    if (ctx->dataWin->gen8.wadVersion != 16) return false; /* the store below is the one this bytecode version makes */
    if (!bulletNumberList(self, bulletVars[BULLET_XPREV], 13) || !bulletNumberList(self, bulletVars[BULLET_YPREV], 13)) return false;
    RValue *xs = IntRValueHashMap_findSlot(&self->selfVars, bulletVars[BULLET_XPREV]);
    RValue *ys = IntRValueHashMap_findSlot(&self->selfVars, bulletVars[BULLET_YPREV]);
    if (xs == NULL || ys == NULL) return false;
    for (int32_t i = 12; i > 0; i--) {
        VM_arraySet(ctx, xs, i, bulletPushed(GMLArray_getOnArrayRef(xs, i - 1)));
        VM_arraySet(ctx, ys, i, bulletPushed(GMLArray_getOnArrayRef(ys, i - 1)));
    }
    RValue x = bulletPushed(VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_X, "x", -1));
    VM_arraySet(ctx, xs, 0, x);
    RValue_free(&x);
    RValue y = bulletPushed(VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_Y, "y", -1));
    VM_arraySet(ctx, ys, 0, y);
    RValue_free(&y);

    RValue blend = bulletPushed(VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_IMAGE_BLEND, "image_blend", -1));
    RValue result = bulletFn[BULLET_FN_SET_COLOR](ctx, &blend, 1);
    RValue_free(&result);
    RValue_free(&blend);
    static const struct { int8_t from, to; int16_t width; } lines[3] = { { 10, 12, 2 }, { 8, 10, 4 }, { 4, 8, 6 } };
    for (int n = 0; n < 3; n++) {
        RValue args[5] = {
            bulletPushed(GMLArray_getOnArrayRef(xs, lines[n].from)), bulletPushed(GMLArray_getOnArrayRef(ys, lines[n].from)),
            bulletPushed(GMLArray_getOnArrayRef(xs, lines[n].to)), bulletPushed(GMLArray_getOnArrayRef(ys, lines[n].to)),
            bulletPushed(RValue_makeInt32(lines[n].width)),
        };
        result = bulletFn[BULLET_FN_LINE_WIDTH](ctx, args, 5);
        RValue_free(&result);
    }
    RValue last[5] = {
        bulletPushed(VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_X, "x", -1)),
        bulletPushed(VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_Y, "y", -1)),
        bulletPushed(GMLArray_getOnArrayRef(xs, 4)), bulletPushed(GMLArray_getOnArrayRef(ys, 4)),
        bulletPushed(RValue_makeInt32(8)),
    };
    result = bulletFn[BULLET_FN_LINE_WIDTH](ctx, last, 5);
    RValue_free(&result);
    RValue_free(&last[0]);
    RValue_free(&last[1]);
    return true;
}
