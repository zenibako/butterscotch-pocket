/* obj_caterpillarchara's End Step (Step_2), the party members who follow
 * Kris around the field: included by game_deltarune.c after
 * game_deltarune_charbox.h, whose cbAdd/cbSub/cbCmp arithmetic it shares.
 *
 * Starting point: Cinnamon's native of the same event
 * (https://github.com/Project-Sunshine-Native/cinnamon-runner at 36d0a8f,
 * AGPL-3.0); rewritten against this game's bytecode (BS_DISASM), which is
 * the reference. While Kris moves, the bytecode shifts the 25-step trail
 * (remx, remy, facing) one place, three array stores a step: about 700 of
 * the event's 900 interpreted operations a frame in room_field2.
 *
 *     scr_depth(); depth += 5
 *     nowx = x; nowy = y; moved = 0; walk = 0; runmove = 0
 *     if (obj_mainchara.x != remx[0]) moved = 1; if (obj_mainchara.y != remy[0]) moved = 1
 *     if (moved == 1) {
 *         blushtimer = 0
 *         for (i = 25; i > 0; i -= 1) { remx[i] = remx[i-1]; remy[i] = remy[i-1]; facing[i] = facing[i-1] }
 *         remx[0] = obj_mainchara.x; remy[0] = obj_mainchara.y; facing[0] = global.facing
 *         x = remx[target] - (usprite == 192 ? 6 : 4); y = remy[target] - (usprite == 192 ? 16 : 12)
 *         if (abs(remx[target+1] - remx[target]) > 4) runmove = 1   (and the same for remy)
 *         dir = facing[target]
 *     }
 *     if (x != nowx) walk = 1; if (y != nowy) walk = 1; if (walk == 1) walkbuffer = 6
 *     if (walkbuffer > 3 && fun == 0) { walktimer += 1.5 (twice when running), wrap at 40, image_index = walktimer / 10 }
 *     if (walkbuffer <= 0 && fun == 0) { walktimer to the next x9.5; image_index = 0 }
 *     walkbuffer -= 0.75
 *     if (fun == 0) sprite_index = d/r/u/lsprite by facing[target]
 *     if (dsprite == 206 && global.interact == 0 && fun == 0) { Susie blushes when Kris stands by her facing her, 300 frames }
 *     else blushtimer = 0
 *
 * Each array store comes after the bytecode's own SETOWNER (165859 remx,
 * 165860 remy, 165643 facing). Everything read is checked before anything
 * is written; anything unusual is left to the bytecode. */
enum {
    CAT_NOWX, CAT_NOWY, CAT_MOVED, CAT_WALK, CAT_RUNMOVE, CAT_REMX, CAT_REMY, CAT_FACING, CAT_BLUSHTIMER, CAT_I,
    CAT_USPRITE, CAT_TARGET, CAT_DIR, CAT_WALKBUFFER, CAT_FUN, CAT_WALKTIMER, CAT_DSPRITE, CAT_RSPRITE, CAT_LSPRITE,
    CAT_DISTX, CAT_DISTY, CAT_DBLUSH, CAT_RBLUSH, CAT_UBLUSH, CAT_LBLUSH,
    CAT_GFACING /* the globals from here on */, CAT_INTERACT, CAT_COUNT
};
static int32_t caterpillarVars[CAT_COUNT];
static int32_t caterpillarDepthScript;
static BuiltinFunc caterpillarAbs;
static int caterpillarResolved; /* 0 unresolved, 1 compatible, -1 incompatible */

static int32_t drScopedVarID(VMContext *ctx, const char *name, int32_t scope) {
    for (uint32_t v = 0; v < ctx->dataWin->vari.variableCount; v++) {
        const Variable *variable = &ctx->dataWin->vari.variables[v];
        if (variable->instanceType == scope && variable->varID >= 0 && variable->name != NULL && !strcmp(variable->name, name)) return variable->varID;
    }
    return -1;
}

static bool caterpillarResolve(VMContext *ctx) {
    static const char *const names[CAT_COUNT] = {
        "nowx", "nowy", "moved", "walk", "runmove", "remx", "remy", "facing", "blushtimer", "i",
        "usprite", "target", "dir", "walkbuffer", "fun", "walktimer", "dsprite", "rsprite", "lsprite",
        "distfrommcx", "distfrommcy", "dsprite_blush", "rsprite_blush", "usprite_blush", "lsprite_blush",
        "facing", "interact"
    };
    caterpillarResolved = -1;
    if (!IS_WAD17_OR_HIGHER(ctx)) return false;
    ptrdiff_t slot = shgeti(ctx->codeIndexByName, "gml_Script_scr_depth");
    if (slot < 0) return false;
    caterpillarDepthScript = ctx->codeIndexByName[slot].value;
    if ((caterpillarAbs = VM_findBuiltin(ctx, "abs")) == NULL) return false;
    for (int i = 0; i < CAT_COUNT; ++i)
        if ((caterpillarVars[i] = drScopedVarID(ctx, names[i], i >= CAT_GFACING ? INSTANCE_GLOBAL : INSTANCE_SELF)) < 0) return false;
    /* obj_mainchara is object 30 in the instruction (push.v 30.x). */
    if (ctx->dataWin->objt.count <= 30 || ctx->dataWin->objt.objects[30].name == NULL ||
        strcmp(ctx->dataWin->objt.objects[30].name, "obj_mainchara")) return false;
    caterpillarResolved = 1;
    return true;
}

static RValue catGet(VMContext *ctx, int field) {
    return Instance_getSelfVar(field >= CAT_GFACING ? ctx->globalScopeInstance : ctx->currentCallFrame->self, caterpillarVars[field]);
}
static void catSet(VMContext *ctx, int field, RValue value) {
    Instance_setSelfVar(ctx->currentCallFrame->self, caterpillarVars[field], value);
}
static RValue catAt(VMContext *ctx, int field, int32_t index) {
    RValue array = catGet(ctx, field);
    return GMLArray_getOnArrayRef(&array, index);
}
static void catStore(VMContext *ctx, int field, int32_t owner, int32_t index, RValue value) {
    ctx->currentArrayOwner = (void *) (intptr_t) owner;
    RValue *slot = IntRValueHashMap_getOrInsertUndefined(&ctx->currentCallFrame->self->selfVars, caterpillarVars[field]);
    VM_arraySet(ctx, slot, index, value);
}
static RValue catAbs(VMContext *ctx, RValue value) {
    value.gmlStackType = GML_TYPE_VARIABLE;
    return caterpillarAbs(ctx, &value, 1);
}
static bool catTrail(VMContext *ctx, int field) {
    RValue array = catGet(ctx, field);
    if (array.type != RVALUE_ARRAY || array.array == NULL || GMLArray_length1D(array.array) < 26) return false;
    for (int32_t k = 0; k < 26; ++k) if (!cbNumber(GMLArray_get(array.array, k))) return false;
    return true;
}

#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static bool caterpillarEndStep(VMContext *ctx) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    Instance *self = ctx->currentCallFrame->self;
    if (self == NULL || ctx->globalScopeInstance == NULL || ctx->runner == NULL ||
        ctx->runner->mathEpsilon != GML_MATH_EPSILON) return false;
    if (caterpillarResolved == 0) caterpillarResolve(ctx);
    if (caterpillarResolved < 0) return false;
    static const int numbers[] = { CAT_BLUSHTIMER, CAT_USPRITE, CAT_TARGET, CAT_WALKBUFFER, CAT_FUN, CAT_WALKTIMER,
                                   CAT_DSPRITE, CAT_RSPRITE, CAT_LSPRITE, CAT_GFACING, CAT_INTERACT };
    for (size_t k = 0; k < sizeof(numbers) / sizeof(numbers[0]); ++k) if (!cbNumber(catGet(ctx, numbers[k]))) return false;
    if (cbCmp(catGet(ctx, CAT_DSPRITE), cbInt(206)) == 0)
        for (int k = CAT_DBLUSH; k <= CAT_LBLUSH; ++k) if (!cbNumber(catGet(ctx, k))) return false;
    if (!catTrail(ctx, CAT_REMX) || !catTrail(ctx, CAT_REMY) || !catTrail(ctx, CAT_FACING)) return false;
    GMLReal targetReal = RValue_toReal(catGet(ctx, CAT_TARGET));
    if (targetReal < 0 || targetReal > 24) return false;
    int32_t target = RValue_toInt32(catGet(ctx, CAT_TARGET));
    if (target < 0 || target > 24) return false;
    Instance *kris = VM_findInstanceByTarget(ctx, 30);
    if (kris == NULL) return false;
    RValue sx = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_X, "x", -1), sy = VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_Y, "y", -1);
    RValue kx = VMBuiltins_getVariable(ctx, kris, BUILTIN_VAR_X, "x", -1), ky = VMBuiltins_getVariable(ctx, kris, BUILTIN_VAR_Y, "y", -1);
    if (!cbNumber(sx) || !cbNumber(sy) || !cbNumber(kx) || !cbNumber(ky)) return false;

    /* No fallback after this point. */
    RValue unused = VM_callCodeIndex(ctx, caterpillarDepthScript, NULL, 0);
    RValue_free(&unused);
    VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_DEPTH, "depth", cbAdd(VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_DEPTH, "depth", -1), cbInt(5)), -1);
    catSet(ctx, CAT_NOWX, VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_X, "x", -1));
    catSet(ctx, CAT_NOWY, VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_Y, "y", -1));
    catSet(ctx, CAT_MOVED, cbReal(0)); catSet(ctx, CAT_WALK, cbReal(0)); catSet(ctx, CAT_RUNMOVE, cbReal(0));
    if (cbCmp(kx, catAt(ctx, CAT_REMX, 0)) != 0) catSet(ctx, CAT_MOVED, cbReal(1));
    if (cbCmp(ky, catAt(ctx, CAT_REMY, 0)) != 0) catSet(ctx, CAT_MOVED, cbReal(1));
    if (cbCmp(catGet(ctx, CAT_MOVED), cbInt(1)) == 0) {
        catSet(ctx, CAT_BLUSHTIMER, cbReal(0));
        RValue i = cbReal(25);
        catSet(ctx, CAT_I, i);
        while (cbCmp(i, cbInt(0)) > 0) {
            int32_t to = RValue_toInt32(i), from = RValue_toInt32(cbSub(i, cbInt(1)));
            catStore(ctx, CAT_REMX, 165859, to, catAt(ctx, CAT_REMX, from));
            catStore(ctx, CAT_REMY, 165860, to, catAt(ctx, CAT_REMY, from));
            catStore(ctx, CAT_FACING, 165643, to, catAt(ctx, CAT_FACING, from));
            i = cbSub(i, cbInt(1));
            catSet(ctx, CAT_I, i);
        }
        catStore(ctx, CAT_REMX, 165859, 0, kx);
        catStore(ctx, CAT_REMY, 165860, 0, ky);
        catStore(ctx, CAT_FACING, 165643, 0, catGet(ctx, CAT_GFACING));
        bool up = cbCmp(catGet(ctx, CAT_USPRITE), cbInt(192)) == 0;
        VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_X, "x", cbSub(catAt(ctx, CAT_REMX, target), cbInt(up ? 6 : 4)), -1);
        up = cbCmp(catGet(ctx, CAT_USPRITE), cbInt(192)) == 0;
        VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_Y, "y", cbSub(catAt(ctx, CAT_REMY, target), cbInt(up ? 16 : 12)), -1);
        RValue run = catAbs(ctx, cbSub(catAt(ctx, CAT_REMX, target + 1), catAt(ctx, CAT_REMX, target)));
        if (cbCmp(run, cbInt(4)) > 0) catSet(ctx, CAT_RUNMOVE, cbReal(1));
        RValue_free(&run);
        run = catAbs(ctx, cbSub(catAt(ctx, CAT_REMY, target + 1), catAt(ctx, CAT_REMY, target)));
        if (cbCmp(run, cbInt(4)) > 0) catSet(ctx, CAT_RUNMOVE, cbReal(1));
        RValue_free(&run);
        catSet(ctx, CAT_DIR, catAt(ctx, CAT_FACING, target));
    }
    if (cbCmp(VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_X, "x", -1), catGet(ctx, CAT_NOWX)) != 0) catSet(ctx, CAT_WALK, cbReal(1));
    if (cbCmp(VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_Y, "y", -1), catGet(ctx, CAT_NOWY)) != 0) catSet(ctx, CAT_WALK, cbReal(1));
    if (cbCmp(catGet(ctx, CAT_WALK), cbInt(1)) == 0) catSet(ctx, CAT_WALKBUFFER, cbReal(6));
    if (cbCmp(catGet(ctx, CAT_WALKBUFFER), cbInt(3)) > 0 && cbCmp(catGet(ctx, CAT_FUN), cbInt(0)) == 0) {
        catSet(ctx, CAT_WALKTIMER, cbAdd(catGet(ctx, CAT_WALKTIMER), cbReal((GMLReal) 1.5)));
        if (cbCmp(catGet(ctx, CAT_RUNMOVE), cbInt(1)) == 0) catSet(ctx, CAT_WALKTIMER, cbAdd(catGet(ctx, CAT_WALKTIMER), cbReal((GMLReal) 1.5)));
        if (cbCmp(catGet(ctx, CAT_WALKTIMER), cbInt(40)) >= 0) catSet(ctx, CAT_WALKTIMER, cbSub(catGet(ctx, CAT_WALKTIMER), cbInt(40)));
        static const int32_t steps[4] = { 0, 10, 20, 30 };
        if (cbCmp(catGet(ctx, CAT_WALKTIMER), cbInt(10)) < 0) VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_IMAGE_INDEX, "image_index", cbReal(0), -1);
        for (int k = 1; k < 4; ++k)
            if (cbCmp(catGet(ctx, CAT_WALKTIMER), cbInt(steps[k])) >= 0) VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_IMAGE_INDEX, "image_index", cbReal((GMLReal) k), -1);
    }
    if (cbCmp(catGet(ctx, CAT_WALKBUFFER), cbInt(0)) <= 0 && cbCmp(catGet(ctx, CAT_FUN), cbInt(0)) == 0) {
        if (cbCmp(catGet(ctx, CAT_WALKTIMER), cbInt(10)) < 0) catSet(ctx, CAT_WALKTIMER, cbReal((GMLReal) 9.5));
        if (cbCmp(catGet(ctx, CAT_WALKTIMER), cbInt(10)) >= 0 && cbCmp(catGet(ctx, CAT_WALKTIMER), cbInt(20)) < 0) catSet(ctx, CAT_WALKTIMER, cbReal((GMLReal) 19.5));
        if (cbCmp(catGet(ctx, CAT_WALKTIMER), cbInt(20)) >= 0 && cbCmp(catGet(ctx, CAT_WALKTIMER), cbInt(30)) < 0) catSet(ctx, CAT_WALKTIMER, cbReal((GMLReal) 29.5));
        if (cbCmp(catGet(ctx, CAT_WALKTIMER), cbInt(30)) >= 0) catSet(ctx, CAT_WALKTIMER, cbReal((GMLReal) 39.5));
        VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_IMAGE_INDEX, "image_index", cbReal(0), -1);
    }
    catSet(ctx, CAT_WALKBUFFER, cbSub(catGet(ctx, CAT_WALKBUFFER), cbReal((GMLReal) 0.75)));
    if (cbCmp(catGet(ctx, CAT_FUN), cbInt(0)) == 0) {
        static const int sprites[4] = { CAT_DSPRITE, CAT_RSPRITE, CAT_USPRITE, CAT_LSPRITE };
        for (int k = 0; k < 4; ++k)
            if (cbCmp(catAt(ctx, CAT_FACING, target), cbInt(k)) == 0)
                VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_SPRITE_INDEX, "sprite_index", catGet(ctx, sprites[k]), -1);
    }
    if (cbCmp(catGet(ctx, CAT_DSPRITE), cbInt(206)) == 0 && cbCmp(catGet(ctx, CAT_INTERACT), cbInt(0)) == 0 &&
        cbCmp(catGet(ctx, CAT_FUN), cbInt(0)) == 0) {
        catSet(ctx, CAT_DISTX, cbSub(kx, cbAdd(VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_X, "x", -1), cbInt(4))));
        catSet(ctx, CAT_DISTY, cbSub(ky, cbAdd(VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_Y, "y", -1), cbInt(12))));
        RValue dy = catAbs(ctx, catGet(ctx, CAT_DISTY));
        bool near = cbCmp(dy, cbInt(10)) <= 0;
        RValue_free(&dy);
        if (near) {
            RValue dx = catAbs(ctx, catGet(ctx, CAT_DISTX));
            near = cbCmp(dx, cbInt(16)) <= 0;
            RValue_free(&dx);
        }
        if (near) {
            if (cbCmp(catGet(ctx, CAT_DISTX), cbInt(0)) <= 0 && cbCmp(catGet(ctx, CAT_GFACING), cbInt(1)) == 0)
                catSet(ctx, CAT_BLUSHTIMER, cbAdd(catGet(ctx, CAT_BLUSHTIMER), cbInt(1)));
            if (cbCmp(catGet(ctx, CAT_DISTX), cbInt(0)) >= 0 && cbCmp(catGet(ctx, CAT_GFACING), cbInt(3)) == 0)
                catSet(ctx, CAT_BLUSHTIMER, cbAdd(catGet(ctx, CAT_BLUSHTIMER), cbInt(1)));
        } else catSet(ctx, CAT_BLUSHTIMER, cbReal(0));
        if (cbCmp(catGet(ctx, CAT_BLUSHTIMER), cbInt(300)) >= 0) {
            static const int plain[4] = { CAT_DSPRITE, CAT_RSPRITE, CAT_USPRITE, CAT_LSPRITE };
            static const int blush[4] = { CAT_DBLUSH, CAT_RBLUSH, CAT_UBLUSH, CAT_LBLUSH };
            for (int k = 0; k < 4; ++k)
                if (cbCmp(VMBuiltins_getVariable(ctx, self, BUILTIN_VAR_SPRITE_INDEX, "sprite_index", -1), catGet(ctx, plain[k])) == 0)
                    VMBuiltins_setVariable(ctx, self, BUILTIN_VAR_SPRITE_INDEX, "sprite_index", catGet(ctx, blush[k]), -1);
        }
    } else catSet(ctx, CAT_BLUSHTIMER, cbReal(0));
    return true;
}
