/* Native stand-ins for Undertale's bullet events (see of_native.c).
 * Included by game_undertale.c only.
 *
 * Each does what its bytecode does, operation for operation, through the same
 * routines the interpreter uses: the built-in functions themselves (sin,
 * collision_rectangle, event_user) and the built-in variable getters and
 * setters. Whatever a stand-in does not
 * mirror exactly it leaves to the bytecode, before changing anything. */

enum { BULLET_S, BULLET_SV, BULLET_SF, BULLET_VAR_COUNT };
static int32_t bulletVars[BULLET_VAR_COUNT];
enum { BULLET_FN_SIN, BULLET_FN_COLLISION_RECTANGLE, BULLET_FN_EVENT_USER, BULLET_FN_COUNT };
static BuiltinFunc bulletFn[BULLET_FN_COUNT];

static bool bulletResolve(VMContext *ctx) {
    if (!bulletVarsResolved) {
        static const char *const names[BULLET_VAR_COUNT] = { "s", "sv", "sf" };
        static const char *const functions[BULLET_FN_COUNT] = { "sin", "collision_rectangle", "event_user" };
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
