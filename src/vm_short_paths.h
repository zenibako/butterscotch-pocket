#ifndef _BS_VM_SHORT_PATHS_H_
#define _BS_VM_SHORT_PATHS_H_

// Short paths for what scripts do most: read and store numbers in variables, in arrays and in the built-in variables
// that are simply a field of the instance. vm.c's general code takes a few hundred instructions for each of these on the
// openFPGA Pocket's processor, most of them to find out that nothing special is going on.
//
// Every function here either does exactly what the general code would have done, or changes nothing and returns false,
// so that the general code runs. Included by vm.c only, after the functions it uses. Left out of tracing builds
// (ENABLE_VM_TRACING), because the general code is what logs, and of builds with VM_NO_SHORT_PATHS, which is how
// tests/vm-short-paths.c compares the two.

// ===[ Built-in Variables That Are Fields ]===

// Variable.instanceField: how the field is stored and what a write of it needs, above its offset in Instance.
#define INSTANCE_FIELD_SHIFT 13
#define INSTANCE_FIELD_OFFSET_MASK ((1u << INSTANCE_FIELD_SHIFT) - 1u)
typedef enum {
    INSTANCE_FIELD_NONE,
    INSTANCE_FIELD_FLOAT,       // a float that a write just stores
    INSTANCE_FIELD_PLACE,       // a float that moves the instance in the spatial grid when it changes
    INSTANCE_FIELD_FLOAT_READ,  // the kinds from here on have more to a write than this: they are only read here
    INSTANCE_FIELD_REAL_READ,
    INSTANCE_FIELD_INT32_READ,
    INSTANCE_FIELD_UINT32_READ,
    INSTANCE_FIELD_BOOL_READ
} InstanceFieldKind;

// The cases of VMBuiltins_getVariable and VMBuiltins_setVariable that do no more than this.
static uint16_t instanceFieldOf(int16_t builtinVarId) {
#define INSTANCE_FIELD(kind, member) \
    return (uint16_t) ((uint32_t) (kind) << INSTANCE_FIELD_SHIFT | (uint32_t) offsetof(Instance, member))
    requireMessage(INSTANCE_FIELD_OFFSET_MASK >= sizeof(Instance), "Instance is too big for Variable.instanceField");
    switch (builtinVarId) {
        case BUILTIN_VAR_X:                     INSTANCE_FIELD(INSTANCE_FIELD_PLACE, x);
        case BUILTIN_VAR_Y:                     INSTANCE_FIELD(INSTANCE_FIELD_PLACE, y);
        case BUILTIN_VAR_IMAGE_XSCALE:          INSTANCE_FIELD(INSTANCE_FIELD_PLACE, imageXscale);
        case BUILTIN_VAR_IMAGE_YSCALE:          INSTANCE_FIELD(INSTANCE_FIELD_PLACE, imageYscale);
        case BUILTIN_VAR_XPREVIOUS:             INSTANCE_FIELD(INSTANCE_FIELD_FLOAT, xprevious);
        case BUILTIN_VAR_YPREVIOUS:             INSTANCE_FIELD(INSTANCE_FIELD_FLOAT, yprevious);
        case BUILTIN_VAR_XSTART:                INSTANCE_FIELD(INSTANCE_FIELD_FLOAT, xstart);
        case BUILTIN_VAR_YSTART:                INSTANCE_FIELD(INSTANCE_FIELD_FLOAT, ystart);
        case BUILTIN_VAR_IMAGE_SPEED:           INSTANCE_FIELD(INSTANCE_FIELD_FLOAT, imageSpeed);
        case BUILTIN_VAR_IMAGE_INDEX:           INSTANCE_FIELD(INSTANCE_FIELD_FLOAT, imageIndex);
        case BUILTIN_VAR_IMAGE_ALPHA:           INSTANCE_FIELD(INSTANCE_FIELD_FLOAT, imageAlpha);
        case BUILTIN_VAR_FRICTION:              INSTANCE_FIELD(INSTANCE_FIELD_FLOAT, friction);
        case BUILTIN_VAR_GRAVITY:               INSTANCE_FIELD(INSTANCE_FIELD_FLOAT, gravity);
        case BUILTIN_VAR_GRAVITY_DIRECTION:     INSTANCE_FIELD(INSTANCE_FIELD_FLOAT, gravityDirection);
        case BUILTIN_VAR_SPEED:                 INSTANCE_FIELD(INSTANCE_FIELD_FLOAT_READ, speed);
        case BUILTIN_VAR_DIRECTION:             INSTANCE_FIELD(INSTANCE_FIELD_FLOAT_READ, direction);
        case BUILTIN_VAR_HSPEED:                INSTANCE_FIELD(INSTANCE_FIELD_FLOAT_READ, hspeed);
        case BUILTIN_VAR_VSPEED:                INSTANCE_FIELD(INSTANCE_FIELD_FLOAT_READ, vspeed);
        case BUILTIN_VAR_PATH_POSITION:         INSTANCE_FIELD(INSTANCE_FIELD_FLOAT_READ, pathPosition);
        case BUILTIN_VAR_IMAGE_ANGLE:           INSTANCE_FIELD(INSTANCE_FIELD_REAL_READ, imageAngle);
        case BUILTIN_VAR_SPRITE_INDEX:          INSTANCE_FIELD(INSTANCE_FIELD_INT32_READ, spriteIndex);
        case BUILTIN_VAR_DEPTH:                 INSTANCE_FIELD(INSTANCE_FIELD_INT32_READ, depth);
        case BUILTIN_VAR_LAYER:                 INSTANCE_FIELD(INSTANCE_FIELD_INT32_READ, layer);
        case BUILTIN_VAR_MASK_INDEX:            INSTANCE_FIELD(INSTANCE_FIELD_INT32_READ, maskIndex);
        case BUILTIN_VAR_OBJECT_INDEX:          INSTANCE_FIELD(INSTANCE_FIELD_INT32_READ, objectIndex);
        case BUILTIN_VAR_ID:                    INSTANCE_FIELD(INSTANCE_FIELD_UINT32_READ, instanceId);
        case BUILTIN_VAR_IMAGE_BLEND:           INSTANCE_FIELD(INSTANCE_FIELD_UINT32_READ, imageBlend);
        case BUILTIN_VAR_VISIBLE:               INSTANCE_FIELD(INSTANCE_FIELD_BOOL_READ, visible);
        case BUILTIN_VAR_SOLID:                 INSTANCE_FIELD(INSTANCE_FIELD_BOOL_READ, solid);
        case BUILTIN_VAR_PERSISTENT:            INSTANCE_FIELD(INSTANCE_FIELD_BOOL_READ, persistent);
        default:                                return INSTANCE_FIELD_NONE;
    }
#undef INSTANCE_FIELD
}

#if !defined(ENABLE_VM_TRACING) && !defined(VM_NO_SHORT_PATHS)
#define VM_SHORT_PATHS

// The interpreter's loop is big enough that the compiler would rather not put these in it.
#define VM_INLINE static ALWAYS_INLINE

// ===[ Values ]===

// Whether a value is a number: nothing to copy or count when it is stored, and nothing to free when it is replaced.
VM_INLINE bool isNumber(const RValue* val) {
    return RVALUE_REAL - RVALUE_INT32 >= (uint8_t) (val->type - RVALUE_INT32);
}

VM_INLINE GMLReal numberToReal(const RValue* val) {
#ifndef NO_RVALUE_INT64
    if (val->type == RVALUE_INT64) return (GMLReal) val->int64;
#endif
    return val->type == RVALUE_REAL ? val->real : (GMLReal) val->int32;
}

// ===[ Where Variables Are ]===

// Where an instance keeps a variable that it has.
VM_INLINE RValue* instanceVariable(const Instance* inst, int32_t varID) {
    IntRValueEntry* entries = inst->selfVars.entries;
    if (entries == nullptr) return nullptr;
    uint32_t mask = inst->selfVars.mask;
    uint32_t idx = ((uint32_t) varID * 0x9E3779B9u) & mask;
    while (entries[idx].key != varID) {
        if (entries[idx].key == INT_RVALUE_HASHMAP_EMPTY_KEY) return nullptr;
        idx = (idx + 1) & mask;
    }
    return &entries[idx].value;
}

// Where a script keeps a local that it has.
VM_INLINE RValue* localVariable(VMContext* ctx, int32_t varID) {
    CallFrame* frame = ctx->currentCallFrame;
    uint32_t localSlot = (uint32_t) varID;
    if (!(IS_WAD15_OR_HIGHER(ctx) && IS_WAD16_OR_BELOW(ctx))) {
        if (!IntIntHashMap_tryGet(frame->currentCodeLocalsSlotMap, varID, &localSlot)) return nullptr;
    }
    return frame->localVarsCount > localSlot ? &frame->localVars[localSlot] : nullptr;
}

// ===[ Reads ]===

// These write straight into the stack's slot, a field at a time: that comes out shorter than passing an RValue around.

VM_INLINE void putReal(RValue* to, GMLReal value) {
    to->real = value;
    to->type = RVALUE_REAL;
    to->ownsReference = false;
    to->gmlStackType = GML_TYPE_VARIABLE;
    to->assetRefType = 0;
}

VM_INLINE void putInstanceField(RValue* to, const Instance* inst, uint16_t instanceField) {
    const char* field = (const char*) inst + (instanceField & INSTANCE_FIELD_OFFSET_MASK);
    uint32_t kind = (uint32_t) instanceField >> INSTANCE_FIELD_SHIFT;
    if (INSTANCE_FIELD_FLOAT_READ >= kind) {
        putReal(to, *(const float*) field);
    } else if (kind == INSTANCE_FIELD_INT32_READ) {
        putReal(to, (GMLReal) *(const int32_t*) field);
    } else if (kind == INSTANCE_FIELD_UINT32_READ) {
        putReal(to, (GMLReal) *(const uint32_t*) field);
    } else if (kind == INSTANCE_FIELD_REAL_READ) {
        putReal(to, *(const GMLReal*) field);
    } else {
        *to = RValue_makeBool(*(const bool*) field);
        to->gmlStackType = GML_TYPE_VARIABLE;
    }
}

VM_INLINE void putWeakly(RValue* to, const RValue* from) {
    *to = *from;
    to->ownsReference = false;
    to->gmlStackType = GML_TYPE_VARIABLE;
}

// push.v and pushbltn.v
VM_INLINE bool tryPushVariable(VMContext* ctx, int32_t scope, uint32_t varRef) {
    const Variable* varDef = resolveVarDef(ctx, varRef);
    int32_t top = ctx->stack.top;
    RValue* to = &ctx->stack.slots[top];
    int32_t arrayIndex = -1;
    uint32_t varType = varRef & 0xF8000000u;
    if (varType == (uint32_t) VARTYPE_NORMAL << 24) {
        assert(VM_STACK_SIZE > top);
    } else if (varType == (uint32_t) VARTYPE_ARRAY << 24) {
        // On the stack: the scope, and on top of it the index
        assert(top > 1);
        top -= 2;
        to -= 2;
        if (to[0].type != RVALUE_INT32 || to[1].type != RVALUE_INT32) return false;
        scope = to[0].int32;
        arrayIndex = to[1].int32;
        if (0 > arrayIndex) return false;
    } else if (varType == (uint32_t) VARTYPE_STACKTOP << 24) {
        assert(top > 0);
        top -= 1;
        to -= 1;
        if (to[0].type != RVALUE_INT32) return false;
        scope = to[0].int32;
    } else {
        return false;
    }

    const RValue* slot;
    if (scope == INSTANCE_LOCAL) {
        slot = localVariable(ctx, varDef->varID);
    } else {
        Instance* inst;
        if (scope == INSTANCE_SELF || scope == INSTANCE_BUILTIN) inst = (Instance*) ctx->currentCallFrame->self;
        else if (scope >= 0) inst = VM_findInstanceByTarget(ctx, scope);
        else if (scope == INSTANCE_OTHER) inst = (Instance*) ctx->currentCallFrame->other;
        else if (scope == INSTANCE_GLOBAL) inst = ctx->globalScopeInstance;
        else return false;
        if (inst == nullptr) return false;

        if (varDef->varID == VARIABLE_BUILTIN) {
            // A struct has these only if they were set, as variables like any other. The game's globals are one, too.
            if (inst->objectIndex == STRUCT_OBJECT_INDEX) return false;
            if (varDef->instanceField != 0) {
                putInstanceField(to, inst, varDef->instanceField);
            } else {
                *to = VMBuiltins_getVariable(ctx, inst, varDef->builtinVarId, varDef->name, arrayIndex);
                to->gmlStackType = GML_TYPE_VARIABLE;
            }
            ctx->stack.top = top + 1;
            return true;
        }
        slot = instanceVariable(inst, varDef->varID);
    }
    if (slot == nullptr) return false;
    if (arrayIndex >= 0) {
        if (slot->type != RVALUE_ARRAY) return false;
        slot = GMLArray_slot(slot->array, arrayIndex);
        if (slot == nullptr) return false;
    }
    putWeakly(to, slot);
    ctx->stack.top = top + 1;
    return true;
}

// ===[ Stores ]===

// What storing a number in an instance's built-in variable does, whichever way the general code gets there.
VM_INLINE void storeBuiltinNumber(VMContext* ctx, Instance* inst, const Variable* varDef, RValue val, int32_t arrayIndex) {
    uint32_t kind = (uint32_t) varDef->instanceField >> INSTANCE_FIELD_SHIFT;
    if (kind == INSTANCE_FIELD_FLOAT || kind == INSTANCE_FIELD_PLACE) {
        float* field = (float*) ((char*) inst + (varDef->instanceField & INSTANCE_FIELD_OFFSET_MASK));
        float value = (float) numberToReal(&val);
        if (kind == INSTANCE_FIELD_PLACE && value == *field) return;
        *field = value;
        // An instance that is waiting to be put in its new place already needn't be marked again.
        if (kind == INSTANCE_FIELD_PLACE && !(inst->spatialGridDirty && inst->active && !inst->destroyed))
            SpatialGrid_markInstanceAsDirty(ctx->runner->spatialGrid, inst);
        return;
    }
    VMBuiltins_setVariable(ctx, inst, varDef->builtinVarId, varDef->name, val, arrayIndex);
}

// pop.v of a number into a variable or into an element of an array
VM_INLINE bool tryPopNumber(VMContext* ctx, int32_t scope, uint32_t varRef, uint8_t type2) {
    int32_t top = ctx->stack.top;
    assert(top > 0);
    top -= 1;
    int32_t arrayIndex = -1;
    const RValue* from = &ctx->stack.slots[top];
    uint32_t varType = varRef & 0xF8000000u;
    if (varType == (uint32_t) VARTYPE_ARRAY << 24) {
        // On the stack: the value, the scope, and on top of them the index
        assert(top > 1);
        top -= 2;
        from -= 2;
        if (from[1].type != RVALUE_INT32 || from[2].type != RVALUE_INT32) return false;
        scope = from[1].int32;
        arrayIndex = from[2].int32;
        if (0 > arrayIndex) return false;
    } else if (varType != (uint32_t) VARTYPE_NORMAL << 24) {
        return false;
    }
    if (!isNumber(from)) return false;

    const Variable* varDef = resolveVarDef(ctx, varRef);
    RValue* slot;
    if (scope == INSTANCE_LOCAL) {
        slot = localVariable(ctx, varDef->varID);
    } else {
        Instance* inst;
        if (scope == INSTANCE_SELF) inst = (Instance*) ctx->currentCallFrame->self;
        else if (scope == INSTANCE_GLOBAL) inst = ctx->globalScopeInstance;
        else if (scope == INSTANCE_OTHER) inst = (Instance*) ctx->currentCallFrame->other;
        else return false;
        if (inst == nullptr) return false;

        if (varDef->varID == VARIABLE_BUILTIN) {
            // A global of a built-in variable's name is the running instance's variable to the general code.
            if (scope == INSTANCE_GLOBAL || inst->objectIndex == STRUCT_OBJECT_INDEX) return false;
            RValue val = coerceIntStoreToReal(*from, type2);
            ctx->stack.top = top;
            storeBuiltinNumber(ctx, inst, varDef, val, arrayIndex);
            return true;
        }
        // The table of an instance's variables grows at a store when one more variable would fill it past three
        // quarters, whether or not the store adds one: such a store is left to the general code, so that it does.
        if ((inst->selfVars.count + 1) * 4 > inst->selfVars.capacity * 3) return false;
        slot = instanceVariable(inst, varDef->varID);
    }
    if (slot == nullptr) return false;
    if (arrayIndex >= 0) {
        // An array that VM_arraySetWithCoW would write to as it is
        if (slot->type != RVALUE_ARRAY || slot->array == nullptr) return false;
        GMLArray* arr = slot->array;
        if (IS_WAD17_OR_HIGHER(ctx)) {
            if (arr->owner != ctx->currentArrayOwner) return false;
        } else if (arr->owner != (void*) slot && (arr->owner == nullptr || arr->refCount > 1)) {
            return false;
        }
        slot = GMLArray_slot(arr, arrayIndex);
        if (slot == nullptr) return false;
    }
    if (slot->ownsReference) return false;
    ctx->stack.top = top;
    *slot = *from;
    if (from->type == RVALUE_INT32 && (type2 == GML_TYPE_INT32 || type2 == GML_TYPE_INT64 || type2 == GML_TYPE_INT16)) {
        *slot = RValue_makeReal((GMLReal) from->int32);
#ifndef NO_RVALUE_INT64
    } else if (from->type == RVALUE_INT64) {
        *slot = coerceIntStoreToReal(*from, type2);
#endif
    }
    return true;
}

// ===[ Conditions ]===

// What a comparison of a and b gives, for a cmp's function (CMPOP_*). Each function has three bits here, for a below b,
// equal to it (within epsilon) and above it.
VM_INLINE bool compareNumbers(GMLReal a, GMLReal b, GMLReal epsilon, uint8_t function) {
    enum { LESS = 1, SAME = 2, MORE = 4 };
    const uint32_t truth = LESS << 3 * CMPOP_LESS_THAN | (LESS | SAME) << 3 * CMPOP_LESS_THAN_OR_EQUAL | SAME << 3 * CMPOP_EQUAL
        | (LESS | MORE) << 3 * CMPOP_NOT_EQUAL | (SAME | MORE) << 3 * CMPOP_GREATER_THAN_OR_EQUAL | MORE << 3 * CMPOP_GREATER_THAN;
    GMLReal diff = a - b;
    uint32_t order = GMLReal_fabs(diff) <= epsilon ? 1 : diff < 0 ? 0 : 2;
    return truth >> (3 * function + order) & 1;
}

// Whether the value that a bt or bf takes is true, if it is a number
VM_INLINE bool tryPopCondition(VMContext* ctx, bool* condition) {
    assert(ctx->stack.top > 0);
    const RValue* from = &ctx->stack.slots[ctx->stack.top - 1];
    if (from->type == RVALUE_BOOL || from->type == RVALUE_INT32) *condition = from->int32 != 0;
    else if (from->type == RVALUE_REAL) *condition = (int32_t) from->real != 0;
    else return false;
    ctx->stack.top--;
    return true;
}

// Nearly every comparison and every conversion to a bool is there for the branch behind it: taking that branch in the
// same go saves going round the loop, and the bool a trip over the stack. Returns whether there was a branch to take.
VM_INLINE bool tryBranch(const uint8_t* bytecodeBase, uint32_t codeLength, uint32_t* ip, bool condition) {
    if (*ip >= codeLength) return false;
    OpWord branch = {BinaryUtils_readUint32Aligned(bytecodeBase + *ip)};
    uint8_t opcode = OpWord_opcode(branch);
    if (opcode != OP_BF && opcode != OP_BT) return false;
    *ip += condition == (opcode == OP_BT) ? OpWord_branchOffset(branch) : 4;
    return true;
}

#endif // !ENABLE_VM_TRACING && !VM_NO_SHORT_PATHS

#endif /* _BS_VM_SHORT_PATHS_H_ */
