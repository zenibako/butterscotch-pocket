/* The interpreter's short paths (vm_short_paths.h) against the general code: the same random scripts, run by the
 * engine's vm.c and by a copy of it without the short paths (vm-general.c), have to leave the same state behind, value
 * for value and message for message. The two sides run in two processes that start as copies of each other, so that
 * addresses agree as well: an array knows its owner by address. Asset-free.
 *
 *   <fixture> [programs] [first program]
 *
 * A program that ends differently is printed, with both sides' state. */
#ifdef NDEBUG
#undef NDEBUG /* These executables must retain their behavioral checks. */
#endif
#include "runner.h"
#include "vm.h"
#include "op.h"
#include "cmpop.h"
#include "vm_builtins.h"
#include "gml_array.h"
#include "instance.h"
#include "spatial_grid.h"
#include "profiler.h"
#include "log.h"
#include "stb_ds.h"
#include "utils.h"
#include <assert.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

RValue General_executeCode(VMContext* ctx, int32_t codeIndex, Instance* selfInstance, Instance* otherInstance, int32_t eventObjectIndex, int32_t eventType, int32_t eventSubtype, int32_t argCount);

enum { PROGRAMS_PER_WORLD = 24 }; /* so that a program also finds what earlier ones left behind */

/* ===[ Random numbers ]=== */

static uint32_t randomState;
static uint32_t pick(uint32_t n) {
    randomState = randomState * 1664525u + 1013904223u;
    return (uint32_t) ((uint64_t) (randomState ^ randomState >> 15) * n >> 32);
}
static bool oneIn(uint32_t n) { return pick(n) == 0; }

/* ===[ The game ]=== */

enum { ROOT, SCRIPT_A, SCRIPT_B, CODES };
enum { FUNC_NUMBER, FUNC_VALUE, FUNC_SAME, FUNC_COUNT, FUNC_SCRIPT_A, FUNC_SCRIPT_B, FUNC_UNKNOWN, FUNCTIONS };
static char* functionNames[FUNCTIONS] = { "test_number", "test_value", "test_same", "test_count", "script_a", "script_b", "test_unknown" };

/* What a variable may hold decides what a program may do with it: an ordering comparison of an array, say, aborts. */
enum { NUMBERS = 6, ANYTHINGS = 6, NUMBER_ARRAYS = 4, ANYTHING_ARRAYS = 2, COUNTERS = 9, LOCALS = 6 };
enum {
    VAR_NUMBER = 0, VAR_ANYTHING = VAR_NUMBER + NUMBERS, VAR_NUMBER_ARRAY = VAR_ANYTHING + ANYTHINGS,
    VAR_ANYTHING_ARRAY = VAR_NUMBER_ARRAY + NUMBER_ARRAYS, VAR_COUNTER = VAR_ANYTHING_ARRAY + ANYTHING_ARRAYS,
    VAR_LOCAL = VAR_COUNTER + COUNTERS, VAR_ARGUMENT = VAR_LOCAL + LOCALS, VAR_BUILTIN = VAR_ARGUMENT + 4
};
/* Ids that fall on the same places of a table of variables */
static const int32_t namedIds[VAR_LOCAL] = { 1, 17, 33, 5, 9, 2, 18, 34, 50, 3, 7, 66, 4, 20, 36, 52, 68, 8, 100, 101, 102, 103, 104, 105, 106, 107, 108 };

/* The built-in variables, and what may be stored in them */
typedef enum { READ_ONLY, ANY_NUMBER, SMALL_INTEGER, YES_OR_NO, ARRAY_OF_INTEGERS } BuiltinWrites;
static const struct { const char* name; BuiltinWrites writes; } builtins[] = {
    { "x", ANY_NUMBER }, { "y", ANY_NUMBER }, { "xprevious", ANY_NUMBER }, { "yprevious", ANY_NUMBER },
    { "xstart", ANY_NUMBER }, { "ystart", ANY_NUMBER }, { "image_index", ANY_NUMBER }, { "image_speed", ANY_NUMBER },
    { "image_xscale", ANY_NUMBER }, { "image_yscale", ANY_NUMBER }, { "image_angle", ANY_NUMBER }, { "image_alpha", ANY_NUMBER },
    { "friction", ANY_NUMBER }, { "gravity", ANY_NUMBER }, { "gravity_direction", ANY_NUMBER },
    { "speed", ANY_NUMBER }, { "direction", ANY_NUMBER }, { "hspeed", ANY_NUMBER }, { "vspeed", ANY_NUMBER },
    { "path_position", ANY_NUMBER }, { "path_speed", ANY_NUMBER }, { "path_index", READ_ONLY },
    { "image_blend", SMALL_INTEGER }, { "sprite_index", SMALL_INTEGER }, { "mask_index", SMALL_INTEGER }, { "depth", SMALL_INTEGER },
    { "visible", YES_OR_NO }, { "solid", YES_OR_NO }, { "persistent", YES_OR_NO },
    { "id", READ_ONLY }, { "object_index", READ_ONLY }, { "layer", READ_ONLY }, { "image_number", READ_ONLY },
    { "sprite_width", READ_ONLY }, { "sprite_height", READ_ONLY }, { "room", READ_ONLY }, { "instance_count", READ_ONLY },
    { "score", ANY_NUMBER }, { "alarm", ARRAY_OF_INTEGERS }, { "view_xview", ARRAY_OF_INTEGERS }
};
enum { BUILTINS = sizeof builtins / sizeof *builtins, VARIABLES = VAR_BUILTIN + BUILTINS };

enum { OBJECT_PARENT, OBJECT_CHILD, OBJECT_MANY, OBJECT_NONE, OBJECTS };
enum { INSTANCES = 6, STRUCTS = 2, FIRST_ID = INSTANCE_ID_BASE + 1 };
enum { NEW_NUMBERS = INSTANCES + STRUCTS + 1 }; /* what testValue takes for a new array of numbers */
static const int32_t instanceObjects[INSTANCES] = { OBJECT_PARENT, OBJECT_CHILD, OBJECT_MANY, OBJECT_MANY, OBJECT_MANY, OBJECT_CHILD };

static DataWin data;
static CodeEntry codes[CODES];
static Function functions[FUNCTIONS];
static Variable variables[VARIABLES];
static GameObject objects[OBJECTS];
static Sprite sprites[3];
static Room room;
static Runner runner;
static VMContext* vm;
static Instance* instances[INSTANCES + STRUCTS]; /* the structs last */
static int wad;

/* ===[ Writing bytecode ]=== */

enum { WORDS = 60000 };
static uint32_t words[WORDS];
static int32_t used;
static int32_t loopDepth, codeBeingWritten;

/* The type an instruction gives for a value. An immediate is pushed as an INT16 and is an INT32 to the next instruction. */
enum { D = GML_TYPE_DOUBLE, I = GML_TYPE_INT32, L = GML_TYPE_INT64, B = GML_TYPE_BOOL, V = GML_TYPE_VARIABLE, S = GML_TYPE_STRING, E = GML_TYPE_INT16 };

static void word(uint32_t value) { assert(used < WORDS); words[used++] = value; }
static void op(int opcode, int type2, int type1, int extra) { word((uint32_t) opcode << 24 | (uint32_t) type2 << 20 | (uint32_t) type1 << 16 | (uint16_t) extra); }
static void pushImmediate(int value) { op(OP_PUSH_IMMEDIATE, 0, E, value); }
static void pushInteger(int32_t value) { op(OP_PUSH, 0, I, 0); word((uint32_t) value); }
static void pushLong(int32_t value) { op(OP_PUSH, 0, L, 0); word((uint32_t) value); word(value < 0 ? 0xFFFFFFFFu : 0); }
static void pushDouble(double value) { uint32_t parts[2]; memcpy(parts, &value, 8); op(OP_PUSH, 0, D, 0); word(parts[0]); word(parts[1]); }
static void convert(int from, int to) { if (from != to) op(OP_CONV, to, from, 0); }
/* With the scope on the stack (VARTYPE_ARRAY, VARTYPE_STACKTOP), the instruction's own means nothing and is 0 here. */
static void withVariable(int opcode, int type2, int type1, int scope, int varType, int variable) { op(opcode, type2, type1, scope); word((uint32_t) varType << 24 | (uint32_t) variable); }
static int branch(int opcode) { word((uint32_t) opcode << 24); return used - 1; }
static void setTarget(int from, int to) { words[from] = (words[from] & 0xFF000000u) | ((uint32_t) (to - from) & 0x7FFFFFu); }

static int number(int depth);
static int anything(int depth);
static void statements(int depth);

/* A scope whose variables a program may read or store by itself. A struct is self at times, or other. */
static int plainScope(void) {
    static const int scopes[] = { INSTANCE_SELF, INSTANCE_SELF, INSTANCE_SELF, INSTANCE_SELF, INSTANCE_OTHER, INSTANCE_GLOBAL, INSTANCE_GLOBAL, OBJECT_PARENT, OBJECT_CHILD, OBJECT_MANY };
    return oneIn(60) ? OBJECT_NONE : scopes[pick(sizeof scopes / sizeof *scopes)];
}
/* One that is on the stack: also an instance by its id, one of them inactive, one destroyed and one missing. */
static int stackScope(void) {
    if (oneIn(3)) return FIRST_ID + (int) pick(oneIn(20) ? INSTANCES + 1 : INSTANCES);
    return plainScope();
}
static void pushScope(int scope) { if (scope >= INSTANCE_ID_BASE) pushInteger(scope); else pushImmediate(scope); }

/* The index of an element, never negative; at times in a later row of an old game's array */
static void pushIndex(void) {
    switch (pick(8)) {
    case 0: withVariable(OP_PUSH, 0, V, INSTANCE_SELF, VARTYPE_NORMAL, VAR_NUMBER + (int) pick(NUMBERS)); convert(V, I); pushImmediate(7); op(OP_AND, I, I, 0); break;
    case 1: if (wad == 16) { pushInteger(GML_LEGACY_ARRAY_STRIDE * (1 + (int) pick(2)) + (int) pick(4)); break; } /* fall through */
    default: pushImmediate((int) pick(9)); break;
    }
}

/* A variable of any kind, by whichever instruction may read it */
static void pushVariable(int first, int count) {
    int variable = first + (int) pick((uint32_t) count);
    int scope = plainScope();
    if (first >= VAR_LOCAL && first < VAR_ARGUMENT) scope = INSTANCE_LOCAL;
    if (scope == INSTANCE_LOCAL) { withVariable(oneIn(2) ? OP_PUSH : OP_PUSH_LOCAL, 0, V, scope, VARTYPE_NORMAL, variable); return; }
    if (scope == INSTANCE_GLOBAL && oneIn(2)) { withVariable(OP_PUSH_GLOBAL, 0, V, scope, VARTYPE_NORMAL, variable); return; }
    if (oneIn(4)) {
        scope = stackScope();
#if IS_WAD17_OR_HIGHER_ENABLED
        if (wad == 17 && oneIn(2)) { /* the instance itself is on the stack, as a value */
            pushImmediate(INSTANCES + (int) pick(STRUCTS + 1)); convert(I, V); op(OP_CALL, 0, I, 1); word(FUNC_VALUE);
            scope = INSTANCE_STACKTOP;
        }
#endif
        pushScope(scope);
        withVariable(OP_PUSH, 0, V, 0, VARTYPE_STACKTOP, variable);
        return;
    }
#if IS_WAD17_OR_HIGHER_ENABLED
    if (wad == 17 && oneIn(10)) { withVariable(OP_PUSH, 0, V, 1 + (int) pick(INSTANCES), VARTYPE_INSTANCE, variable); return; }
#endif
    withVariable(OP_PUSH, 0, V, scope, VARTYPE_NORMAL, variable);
}
static void pushBuiltin(void) {
    int builtin = (int) pick(oneIn(2) ? 14 : BUILTINS), variable = VAR_BUILTIN + builtin;
    if (builtins[builtin].writes == ARRAY_OF_INTEGERS) {
        pushScope(stackScope()); pushImmediate((int) pick(3));
        withVariable(OP_PUSH, 0, V, 0, VARTYPE_ARRAY, variable);
    } else if (oneIn(6)) withVariable(OP_PUSH_BUILTIN, 0, V, oneIn(2) ? INSTANCE_SELF : INSTANCE_BUILTIN, VARTYPE_NORMAL, variable);
    else pushVariable(variable, 1);
}
static void pushElement(int first, int count) {
    int scope = first >= VAR_LOCAL && first < VAR_ARGUMENT ? INSTANCE_LOCAL : stackScope();
#if IS_WAD17_OR_HIGHER_ENABLED
    if (wad == 17 && scope != INSTANCE_LOCAL && oneIn(6)) {
        pushImmediate(INSTANCES + (int) pick(STRUCTS)); convert(I, V); op(OP_CALL, 0, I, 1); word(FUNC_VALUE);
        scope = INSTANCE_STACKTOP;
    }
#endif
    pushScope(scope); pushIndex();
    withVariable(OP_PUSH, 0, V, 0, VARTYPE_ARRAY, first + (int) pick((uint32_t) count));
}
static void pushArgument(void) {
    int variable = VAR_ARGUMENT + (int) pick(4);
    if (wad == 17) withVariable(OP_PUSH, 0, V, INSTANCE_ARG, VARTYPE_NORMAL, variable);
    else withVariable(oneIn(2) ? OP_PUSH : OP_PUSH_BUILTIN, 0, V, oneIn(2) ? INSTANCE_SELF : INSTANCE_BUILTIN, VARTYPE_NORMAL, variable);
}
/* Arguments are pushed last to first. */
static void call(int function, int arguments, int depth) {
    for (int i = 0; i < arguments; i++) convert(anything(depth - 1), V);
    op(OP_CALL, 0, I, arguments); word((uint32_t) function);
}

/* Code that leaves a number on the stack. Returns the type that the next instruction gives for it. */
static int number(int depth) {
    static const int arithmetic[] = { OP_ADD, OP_SUB, OP_MUL };
    switch (pick(depth > 0 ? 18 : 9)) {
    case 0: case 1: pushImmediate((int) pick(12) - 3); return I;
    case 2: if (oneIn(2)) { pushInteger((int32_t) pick(40) - 20); return I; } /* small, so that products of these fit */
        pushInteger((int32_t) pick(2000000000) - 1000000000); convert(I, D);
        return D;
    case 3: pushDouble(oneIn(3) ? (double) (int) pick(100) / 8 - 5 : (double) pick(1000000) / 1e6); return D;
    case 4: case 5: pushVariable(VAR_NUMBER, NUMBERS); return V;
    case 6: pushVariable(VAR_LOCAL, 2); return V;
    case 7: pushBuiltin(); return V;
    case 8:
        if (wad == 17 && oneIn(4)) { pushLong((int32_t) pick(40) - 20); convert(L, V); return V; }
        pushImmediate((int) pick(16)); convert(I, V); op(OP_CALL, 0, I, 1); word(FUNC_NUMBER);
        return V;
    case 9: pushElement(VAR_NUMBER_ARRAY, NUMBER_ARRAYS); return V;
    case 10: pushElement(VAR_LOCAL + 4, 2); return V;
    case 11: { int type = number(depth - 1); op(OP_NEG, 0, type, 0); return type; }
    case 12: { int type = number(depth - 1); if (type == I) { convert(I, D); type = D; } pushDouble((double) (int) pick(9) / 2 - 2); op(OP_DIV, type, D, 0); return type; }
    case 13: {
        int type = number(depth - 1); pushImmediate(1 + (int) pick(9));
        if (oneIn(2)) { op(OP_MOD, type, I, 0); return type; }
        op(OP_REM, type, I, 0); convert(V, D); /* div: an integer, and as big as a */
        return D;
    }
    case 14: { /* a double after these, because the result can be as big as an integer gets */
        static const int bits[] = { OP_AND, OP_OR, OP_XOR };
        convert(number(depth - 1), I); pushImmediate((int) pick(32)); op(bits[pick(3)], I, I, 0); convert(I, D);
        return D;
    }
    default: {
        int operation = arithmetic[pick(3)], a = number(depth - 1);
        if (operation == OP_MUL && a == V) { convert(V, D); a = D; } /* integers that a variable holds would grow without end */
        int b = number(depth - 1);
        if (operation == OP_MUL && b == V) { convert(V, D); b = D; }
        op(operation, a, b, 0);
        return a == V || b == V ? V : a == D || b == D ? D : I;
    }
    }
}

/* Code that leaves any value on the stack */
static int anything(int depth) {
    switch (pick(depth > 0 ? 13 : 8)) {
    case 0: op(OP_PUSH, 0, S, 0); word(pick(data.strg.count)); return S;
    case 1: case 2: pushVariable(VAR_ANYTHING, ANYTHINGS); return V;
    case 3: pushVariable(VAR_LOCAL + 2, 2); return V;
    case 4: pushVariable(VAR_NUMBER_ARRAY, NUMBER_ARRAYS + ANYTHING_ARRAYS); return V;
    case 5: pushImmediate((int) pick(16)); convert(I, V); op(OP_CALL, 0, I, 1); word(FUNC_VALUE); return V;
    case 6: if (codeBeingWritten != ROOT) { pushArgument(); return V; } /* fall through */
    case 7: return number(depth);
    case 8: pushElement(VAR_ANYTHING_ARRAY, ANYTHING_ARRAYS); return V;
    case 9: call(FUNC_SAME, 1, depth); return V;
    case 10: call(FUNC_COUNT, (int) pick(4), depth); return V;
    default: return number(depth);
    }
}

/* A call of another script. It has to come first: a value of a variable on the stack doesn't outlive a store in that
 * variable, and a script may make one. */
static bool callScript(void) {
    if (codeBeingWritten == SCRIPT_B) return false;
    call(codeBeingWritten == ROOT && oneIn(2) ? FUNC_SCRIPT_A : FUNC_SCRIPT_B, (int) pick(4), 2);
    return true;
}

/* Code that leaves the answer to a question on the stack */
static int condition(int depth) {
    switch (pick(depth > 0 ? 10 : 6)) {
    case 0: { int type = anything(depth); if (type == S) convert(S, V), type = V; convert(type, B); return B; }
    case 1: { int a = anything(depth); convert(a, V); int b = anything(depth); convert(b, V); op(OP_CMP, V, V, (oneIn(2) ? CMPOP_EQUAL : CMPOP_NOT_EQUAL) << 8); return B; }
    case 6: { int type = condition(depth - 1); convert(type, B); op(OP_NOT, 0, B, 0); return B; }
    case 7: case 8: { /* && and ||, which skip what need not be looked at */
        bool both = oneIn(2);
        convert(condition(depth - 1), B);
        int skip = branch(both ? OP_BF : OP_BT);
        convert(condition(depth - 1), B);
        int end = branch(OP_B);
        setTarget(skip, used); pushImmediate(both ? 0 : 1);
        setTarget(end, used);
        return B;
    }
    default: { int a = number(depth), b = number(depth); op(OP_CMP, a, b, (1 + (int) pick(6)) << 8); return B; }
    }
}

/* The scope that a variable is stored in, given one for reading. Built-in variables are no globals. And a string or an
 * array isn't stored in every instance of an object at once: it may be the very one that one of them has there now,
 * which is gone as soon as that one is stored. */
static int storeScope(int variable, int scope) {
    if (variable >= VAR_LOCAL && variable < VAR_ARGUMENT) return INSTANCE_LOCAL;
    if (variable >= VAR_BUILTIN) return scope == INSTANCE_GLOBAL ? INSTANCE_SELF : scope;
    return variable >= VAR_ANYTHING && scope >= 0 && scope < INSTANCE_ID_BASE ? INSTANCE_SELF : scope;
}
/* Stores the value on the stack, of the given type, in a variable. */
static void popVariable(int type, int variable) {
    int scope = storeScope(variable, plainScope());
    if (scope != INSTANCE_LOCAL && oneIn(6)) {
        scope = storeScope(variable, stackScope());
#if IS_WAD17_OR_HIGHER_ENABLED
        if (wad == 17 && oneIn(2)) {
            pushImmediate(INSTANCES + (int) pick(STRUCTS)); convert(I, V); op(OP_CALL, 0, I, 1); word(FUNC_VALUE);
            scope = INSTANCE_STACKTOP;
        }
#endif
        pushScope(scope);
        withVariable(OP_POP, type, V, 0, VARTYPE_STACKTOP, variable);
        return;
    }
#if IS_WAD17_OR_HIGHER_ENABLED
    if (wad == 17 && scope != INSTANCE_LOCAL && oneIn(10)) { withVariable(OP_POP, type, V, 1 + (int) pick(INSTANCES), VARTYPE_INSTANCE, variable); return; }
#endif
    withVariable(OP_POP, oneIn(4) && type == I ? E : type, V, scope, VARTYPE_NORMAL, variable);
}
static void popElement(int type, int variable) {
    pushScope(variable >= VAR_LOCAL && variable < VAR_ARGUMENT ? INSTANCE_LOCAL : stackScope()); pushIndex();
    withVariable(OP_POP, type, V, 0, VARTYPE_ARRAY, variable);
}

static void storeBuiltin(int depth) {
    int builtin;
    do builtin = (int) pick(oneIn(2) ? 14 : BUILTINS); while (builtins[builtin].writes == READ_ONLY);
    int type = I;
    if (builtins[builtin].writes == ANY_NUMBER) type = number(depth);
    else if (builtins[builtin].writes == YES_OR_NO) type = condition(depth);
    else pushImmediate((int) pick(4) - 1);
    if (builtins[builtin].writes != ARRAY_OF_INTEGERS) { popVariable(type, VAR_BUILTIN + builtin); return; }
    pushScope(stackScope()); pushImmediate((int) pick(3));
    withVariable(OP_POP, type, V, 0, VARTYPE_ARRAY, VAR_BUILTIN + builtin);
}

/* The rest of a += b, a -= b or a *= b, with a on the stack */
static void change(int depth) {
    static const int arithmetic[] = { OP_ADD, OP_SUB };
    if (oneIn(3)) { pushDouble((double) (int) pick(9) / 4 - 1); op(OP_MUL, V, D, 0); }
    else { int operation = arithmetic[pick(2)]; op(operation, V, number(depth), 0); }
}
/* a += b, of a variable, of an instance's by way of the stack, and of an array's element */
static void compound(int depth) {
    int variable = oneIn(2) ? VAR_NUMBER + (int) pick(NUMBERS) : VAR_BUILTIN + (int) pick(14);
    int scope = storeScope(variable, plainScope());
    switch (pick(3)) {
    case 0:
        withVariable(OP_PUSH, 0, V, scope, VARTYPE_NORMAL, variable);
        change(depth);
        withVariable(OP_POP, V, V, scope, VARTYPE_NORMAL, variable);
        break;
    case 1:
        pushScope(scope); op(OP_DUP, 0, I, 0);
        withVariable(OP_PUSH, 0, V, 0, VARTYPE_STACKTOP, variable);
        change(depth);
        withVariable(OP_POP, V, I, 0, VARTYPE_STACKTOP, variable);
        break;
    default:
        variable = oneIn(3) ? VAR_LOCAL + 4 + (int) pick(2) : VAR_NUMBER_ARRAY + (int) pick(NUMBER_ARRAYS);
        pushScope(variable >= VAR_LOCAL ? INSTANCE_LOCAL : plainScope()); pushIndex(); op(OP_DUP, 0, I, 1);
        withVariable(OP_PUSH, 0, V, 0, VARTYPE_ARRAY, variable);
        change(depth);
        withVariable(OP_POP, V, I, 0, VARTYPE_ARRAY, variable);
        break;
    }
}

static void statement(int depth) {
    switch (pick(depth > 0 ? 25 : 17)) {
    case 0: case 1: case 2: {
        int type = L;
        if (oneIn(20)) pushLong((int32_t) pick(40) - 20);
        else type = number(2);
        popVariable(type, VAR_NUMBER + (int) pick(NUMBERS));
        break;
    }
    case 3: popVariable(number(2), VAR_LOCAL + (int) pick(2)); break;
    case 4: case 5: popVariable(anything(2), oneIn(3) ? VAR_LOCAL + 2 + (int) pick(2) : VAR_ANYTHING + (int) pick(ANYTHINGS)); break;
    case 6: case 7: case 8: storeBuiltin(1); break;
    case 9: case 10: popElement(number(1), oneIn(4) ? VAR_LOCAL + 4 + (int) pick(2) : VAR_NUMBER_ARRAY + (int) pick(NUMBER_ARRAYS)); break;
    case 11: { /* a value that was made for this element: an array may not end up in itself */
        int type = V;
        if (oneIn(2)) type = number(1);
        else { pushImmediate((int) pick(INSTANCES)); convert(I, V); op(OP_CALL, 0, I, 1); word(FUNC_VALUE); }
        popElement(type, VAR_ANYTHING_ARRAY + (int) pick(ANYTHING_ARRAYS));
        break;
    }
    case 12: case 13: compound(1); break;
    case 14: { /* a new array, or one that two variables share from here on */
        bool numbers = oneIn(2);
        if (oneIn(4)) {
            pushImmediate(NEW_NUMBERS); convert(I, V); op(OP_CALL, 0, I, 1); word(FUNC_VALUE);
            popVariable(V, VAR_NUMBER_ARRAY + (int) pick(NUMBER_ARRAYS));
            break;
        }
        if (numbers && oneIn(3)) { pushVariable(VAR_LOCAL + 4, 2); popVariable(V, VAR_NUMBER_ARRAY + (int) pick(NUMBER_ARRAYS)); }
        else if (numbers) { pushVariable(VAR_NUMBER_ARRAY, NUMBER_ARRAYS); popVariable(V, oneIn(3) ? VAR_LOCAL + 4 + (int) pick(2) : VAR_NUMBER_ARRAY + (int) pick(NUMBER_ARRAYS)); }
        else { pushVariable(VAR_ANYTHING_ARRAY, ANYTHING_ARRAYS); popVariable(V, VAR_ANYTHING_ARRAY + (int) pick(ANYTHING_ARRAYS)); }
        break;
    }
    case 15: anything(2); op(OP_POPZ, 0, V, 0); break;
    case 16:
        if (!callScript()) break;
        if (oneIn(2)) op(OP_POPZ, 0, V, 0);
        else popVariable(V, VAR_ANYTHING + (int) pick(ANYTHINGS));
        break;
    case 17: case 18: case 19: { /* if, else */
        if (oneIn(8) && callScript()) convert(V, B);
        else if (oneIn(12)) anything(1); /* a branch takes any value */
        else condition(2);
        int skip = branch(OP_BF);
        statements(depth - 1);
        if (oneIn(2)) { int end = branch(OP_B); setTarget(skip, used); statements(depth - 1); setTarget(end, used); }
        else setTarget(skip, used);
        break;
    }
    case 20: { /* repeat */
        pushImmediate((int) pick(4)); op(OP_DUP, 0, I, 0); pushImmediate(0); op(OP_CMP, I, I, CMPOP_LESS_THAN_OR_EQUAL << 8);
        int skip = branch(OP_BT), start = used;
        statements(depth - 1);
        pushImmediate(1); op(OP_SUB, I, I, 0); op(OP_DUP, 0, I, 0); convert(I, B);
        setTarget(branch(OP_BT), start); setTarget(skip, used);
        op(OP_POPZ, 0, I, 0);
        break;
    }
    case 21: { /* while, with a counter of its own */
        int counter = VAR_COUNTER + codeBeingWritten * 3 + loopDepth;
        if (loopDepth == 3) break;
        loopDepth++;
        pushImmediate(0); withVariable(OP_POP, I, V, INSTANCE_GLOBAL, VARTYPE_NORMAL, counter);
        int start = used;
        withVariable(OP_PUSH, 0, V, INSTANCE_GLOBAL, VARTYPE_NORMAL, counter); pushImmediate((int) pick(4)); op(OP_CMP, V, I, CMPOP_LESS_THAN << 8);
        int end = branch(OP_BF);
        statements(depth - 1);
        withVariable(OP_PUSH, 0, V, INSTANCE_GLOBAL, VARTYPE_NORMAL, counter); pushImmediate(1); op(OP_ADD, V, I, 0);
        withVariable(OP_POP, V, V, INSTANCE_GLOBAL, VARTYPE_NORMAL, counter);
        setTarget(branch(OP_B), start); setTarget(end, used);
        loopDepth--;
        break;
    }
    case 22: case 23: { /* with */
        pushScope(oneIn(8) ? INSTANCE_ALL : oneIn(8) ? INSTANCE_NOONE : stackScope() == INSTANCE_GLOBAL ? INSTANCE_OTHER : OBJECT_MANY);
        int skip = branch(OP_PUSH_ENV), start = used;
        statements(depth - 1);
        setTarget(skip, used); setTarget(branch(OP_POP_ENV), start);
        break;
    }
    default: { /* switch */
        int ends[3], cases = 1 + (int) pick(3), starts[3];
        pushVariable(VAR_NUMBER, NUMBERS);
        for (int i = 0; i < cases; i++) { op(OP_DUP, 0, V, 0); pushImmediate(i); op(OP_CMP, V, I, CMPOP_EQUAL << 8); starts[i] = branch(OP_BT); }
        int none = branch(OP_B);
        for (int i = 0; i < cases; i++) { setTarget(starts[i], used); statements(depth - 1); ends[i] = branch(OP_B); }
        setTarget(none, used);
        for (int i = 0; i < cases; i++) setTarget(ends[i], used);
        op(OP_POPZ, 0, V, 0);
        break;
    }
    }
}
static void statements(int depth) { for (int n = 1 + (int) pick(4); n > 0; n--) statement(depth); }

static void writeProgram(void) {
    used = 0;
    for (int code = 0; code < CODES; code++) {
        codeBeingWritten = code; loopDepth = 0;
        codes[code].offset = (uint32_t) used * 4;
#if IS_WAD17_OR_HIGHER_ENABLED
        if (wad == 17) { pushImmediate(1 + (int) pick(3)); op(OP_BREAK, 0, E, BREAK_SETOWNER); }
#endif
        for (int n = 4 + (int) pick(8); n > 0; n--) statement(2);
        if (oneIn(3)) op(OP_EXIT, 0, I, 0);
        else { convert(anything(2), V); op(OP_RET, 0, V, 0); }
        codes[code].length = (uint32_t) used * 4; /* where it ends, counted like the instruction pointer */
    }
}

/* ===[ The functions that scripts call ]=== */

static const double specialNumbers[16] = { 0, -0.0, 1, -1, 0.5, 0.49999, 1e-7, 1e-4, 2147483648.0, -1e30, 3.25, 7, 255, 100001, NAN, INFINITY };
static RValue testNumber(VMContext* ctx, RValue* args, int32_t count) {
    (void) ctx; assert(count == 1);
    int32_t which = RValue_toInt32(args[0]) & 15;
    return which == 11 ? RValue_makeInt32(7) : which == 12 ? RValue_makeBool(true) : RValue_makeReal((GMLReal) specialNumbers[which]);
}
/* 0 to 5 make a new value; from INSTANCES on: a struct, and something that isn't one */
static RValue testValue(VMContext* ctx, RValue* args, int32_t count) {
    assert(count == 1);
    int32_t which = RValue_toInt32(args[0]) & 15;
    switch (which) {
    case 0: return RValue_makeOwnedString(safeStrdup("made here"));
    case 1: return RValue_makeString("constant");
    case 2: case 3: {
        GMLArray* array = GMLArray_create(ctx->dataWin, 0);
        for (int32_t i = 0; i < which; i++) GMLArray_set(array, i, i == 1 ? RValue_makeString("element") : RValue_makeReal((GMLReal) i));
        return RValue_makeArray(array);
    }
    case 4: return RValue_makeUndefined();
    case 5: return RValue_makeInt64(5);
    case INSTANCES: case INSTANCES + 1: return RValue_makeStructAndIncRef(instances[which]);
    case INSTANCES + 2: return RValue_makeReal(FIRST_ID);
    case NEW_NUMBERS: {
        GMLArray* array = GMLArray_create(ctx->dataWin, 0);
        for (int32_t i = 0; i < 4; i++) GMLArray_set(array, i, RValue_makeReal((GMLReal) i / 4));
        return RValue_makeArray(array);
    }
    case NEW_NUMBERS + 1: return RValue_makeAssetRef(2, 1);
    default: return RValue_makeBool(which & 1);
    }
}
static RValue testSame(VMContext* ctx, RValue* args, int32_t count) { (void) ctx; assert(count == 1); return RValue_makeIndependent(args[0]); }
static RValue testCount(VMContext* ctx, RValue* args, int32_t count) { (void) ctx; (void) args; return RValue_makeInt32(count); }

/* ===[ What is left behind ]=== */

static uint64_t digest;
static bool printing;
static void note(const char* what, uint64_t value) {
    digest = (digest ^ value) * 0x100000001B3ull;
    digest ^= digest >> 29;
    if (printing) printf(" %s=%llx", what, (unsigned long long) value);
}
static void noteBytes(const char* what, const void* bytes, size_t size) {
    uint64_t value = 0xCBF29CE484222325ull;
    for (size_t i = 0; i < size; i++) value = (value ^ ((const uint8_t*) bytes)[i]) * 0x100000001B3ull;
    note(what, value);
}
static void noteReal(const char* what, GMLReal value) {
    /* The sign of a NaN is the compiler's choice: it says whether a processor's a - b was turned around. */
    if (value != value) note(what, 0x7FF8000000000000ull);
    else noteBytes(what, &value, sizeof value);
    if (printing) printf("(%g)", (double) value);
}
static void noteValue(const char* what, const RValue* slot, int depth) {
    note(what, (uint64_t) slot->type << 16 | (uint64_t) slot->ownsReference << 8 | slot->gmlStackType);
    note("asset", slot->assetRefType);
    switch (slot->type) {
    case RVALUE_REAL: noteReal("real", slot->real); break;
    case RVALUE_INT32: case RVALUE_BOOL: note("int", (uint32_t) slot->int32); break;
#ifndef NO_RVALUE_INT64
    case RVALUE_INT64: note("int64", (uint64_t) slot->int64); break;
#endif
    case RVALUE_STRING: noteBytes("string", slot->string, strlen(slot->string)); if (printing) printf("(%s)", slot->string); break;
    case RVALUE_STRUCT: note("struct", slot->structInst->instanceId); note("refs", (uint32_t) slot->structInst->refCount); break;
    case RVALUE_ARRAY: {
        const GMLArray* array = slot->array;
        note("refs", (uint32_t) array->refCount);
        note("owner", wad == 17 ? (uintptr_t) array->owner : array->owner == (const void*) slot ? 1 : array->owner != NULL ? 2 : 0);
        int rows = array->type == GML_LEGACY_ARRAY ? array->legacy.rowCount : 1;
        note("rows", (uint32_t) rows);
        for (int r = 0; r < rows; r++) {
            int length = array->type == GML_LEGACY_ARRAY ? array->legacy.rows[r].length : array->modern.length;
            const RValue* elements = array->type == GML_LEGACY_ARRAY ? array->legacy.rows[r].data : array->modern.data;
            note("length", (uint32_t) length);
            note("capacity", (uint32_t) (array->type == GML_LEGACY_ARRAY ? array->legacy.rows[r].capacity : array->modern.capacity));
            assert(depth < 6);
            for (int i = 0; i < length; i++) noteValue("element", &elements[i], depth + 1);
        }
        break;
    }
    default: break;
    }
}
static void noteInstance(const char* what, const Instance* inst) {
    if (printing) printf("\n%s %u:", what, inst->instanceId);
    note("capacity", inst->selfVars.capacity); note("count", inst->selfVars.count);
    for (uint32_t i = 0; i < inst->selfVars.capacity; i++) {
        note("\n  key", (uint32_t) inst->selfVars.entries[i].key);
        if (inst->selfVars.entries[i].key != INT_RVALUE_HASHMAP_EMPTY_KEY) noteValue("value", &inst->selfVars.entries[i].value, 0);
    }
    const float floats[] = { inst->x, inst->y, inst->xprevious, inst->yprevious, inst->xstart, inst->ystart, inst->imageIndex, inst->imageSpeed, inst->imageXscale, inst->imageYscale,
        inst->imageAlpha, inst->speed, inst->direction, inst->hspeed, inst->vspeed, inst->friction, inst->gravity, inst->gravityDirection, inst->pathPosition, inst->pathSpeed };
    for (size_t i = 0; i < sizeof floats / sizeof *floats; i++) noteReal("field", (GMLReal) floats[i]);
    noteReal("angle", inst->imageAngle);
    note("flags", (uint64_t) inst->visible | (uint64_t) inst->solid << 1 | (uint64_t) inst->persistent << 2 | (uint64_t) inst->spatialGridDirty << 3 | (uint64_t) inst->active << 4 | (uint64_t) inst->destroyed << 5);
    note("sprite", (uint32_t) inst->spriteIndex); note("mask", (uint32_t) inst->maskIndex); note("depth", (uint32_t) inst->depth); note("blend", inst->imageBlend);
    note("refs", (uint32_t) inst->refCount); note("alarms", inst->activeAlarmMask); noteBytes("alarm", inst->alarm, sizeof inst->alarm);
    note("cells", (uint64_t) arrlen(inst->collisionCells));
}
static void noteWorld(void) {
    noteInstance("global", vm->globalScopeInstance);
    for (int i = 0; i < INSTANCES + STRUCTS; i++) noteInstance("instance", instances[i]);
    if (printing) printf("\nrest:");
    note("stack", (uint32_t) vm->stack.top); note("locals", vm->localsTop); note("saved", (uint32_t) vm->savearefBalance); note("env", vm->envStack != NULL);
    note("instances", (uint64_t) arrlen(runner.instances)); note("structs", (uint64_t) arrlen(runner.structInstances)); note("snapshots", (uint64_t) arrlen(runner.instanceSnapshots));
    note("dirty", (uint64_t) arrlen(runner.spatialGrid->dirtyInstances));
    for (int i = 0; i < arrlen(runner.spatialGrid->dirtyInstances); i++) note("dirty", (uint32_t) runner.spatialGrid->dirtyInstances[i]);
    for (int i = 0; i < arrlen(runner.deferredInstanceDepthChanges); i++) note("deeper", (uint32_t) runner.deferredInstanceDepthChanges[i]);
    noteReal("score", (GMLReal) runner.score); note("sort", runner.drawableListSortDirty);
    for (int i = 0; i < 3; i++) if (Runner_getCameraForView(&runner, i) != NULL) noteReal("view", (GMLReal) Runner_getCameraForView(&runner, i)->viewX);
    if (vm->profiler != NULL) {
        note("instructions", vm->profiler->instructionCount);
        for (int i = 0; i < shlen(vm->profiler->entries); i++) { note("ops", vm->profiler->entries[i].value.ops); note("calls", vm->profiler->entries[i].value.calls); }
    }
    if (printing) printf("\n");
}

/* The engine's messages are part of what a program does. */
static void message(const char* kind, const char* format, va_list arguments) {
    char text[2048];
    vsnprintf(text, sizeof text, format, arguments);
    /* Some name an array by its address, which is the heap's business. */
    for (char* at = text; (at = strstr(at, "0x")) != NULL;) { at += 2; memset(at, '0', strspn(at, "0123456789abcdef")); }
    noteBytes(kind, text, strlen(text));
    if (printing) printf("\n%s: %s", kind, text);
}
#define LOGGER(name, kind) \
    void vLog##name(const char* format, va_list arguments) { message(kind, format, arguments); } \
    void log##name(const char* format, ...) { va_list arguments; va_start(arguments, format); message(kind, format, arguments); va_end(arguments); }
LOGGER(Info, "info") LOGGER(Warn, "warning") LOGGER(Error, "error") LOGGER(Debug, "debug")

/* ===[ Running ]=== */

static RValue randomElement(void) {
    switch (pick(4)) {
    case 0: return RValue_makeInt32((int32_t) pick(9));
    case 1: return RValue_makeBool(oneIn(2));
    default: return RValue_makeReal((GMLReal) (int) pick(1000) / 8 - 20);
    }
}
static void giveVariables(Instance* inst) {
    int used_ = (int) pick(4) + 1;
    for (int variable = 0; variable < VAR_COUNTER; variable++) {
        if ((int) pick(5) >= used_) continue;
        int32_t id = namedIds[variable];
        if (variable < VAR_ANYTHING) Instance_setSelfVar(inst, id, randomElement());
        else if (variable < VAR_NUMBER_ARRAY) {
            RValue which = RValue_makeInt32((int32_t) pick(9)), value = testValue(vm, &which, 1);
            Instance_setSelfVar(inst, id, value);
            RValue_free(&value);
        } else for (int i = (int) pick(6); i >= 0; i--) {
            RValue* slot = IntRValueHashMap_getOrInsertUndefined(&inst->selfVars, id);
            vm->currentArrayOwner = (void*) (uintptr_t) (1 + pick(3));
            VM_arraySet(vm, slot, wad == 16 && oneIn(9) ? GML_LEGACY_ARRAY_STRIDE + i : i, randomElement());
        }
    }
}
static void createWorld(void) {
    runner.nextInstanceId = FIRST_ID + 100;
    runner.spatialGrid = SpatialGrid_create((uint32_t) room.width, (uint32_t) room.height);
    vm->globalScopeInstance = Instance_create(0, STRUCT_OBJECT_INDEX, 0, 0);
    for (int i = 0; i < INSTANCES; i++) {
        Instance* inst = instances[i] = Instance_create((uint32_t) (FIRST_ID + i), instanceObjects[i], (GMLReal) pick(600), (GMLReal) pick(400));
        inst->spriteIndex = (int32_t) pick(4) - 1;
        hmput(runner.instancesById, inst->instanceId, inst);
        arrput(runner.instances, inst);
        arrput(runner.instancesByObject[inst->objectIndex], inst);
        if (inst->objectIndex == OBJECT_CHILD) arrput(runner.instancesByObject[OBJECT_PARENT], inst);
    }
    /* One is inactive and one destroyed, while both are still in the grid and due to move there. */
    for (int due = 0; due < 2; due++) {
        for (int i = 0; i < INSTANCES; i++) SpatialGrid_markInstanceAsDirty(runner.spatialGrid, instances[i]);
        if (due == 0) SpatialGrid_syncGrid(&runner, runner.spatialGrid);
    }
    instances[4]->active = false;
    instances[5]->destroyed = true;
    for (int i = 0; i < STRUCTS; i++) instances[INSTANCES + i] = Runner_createStruct(&runner);
    for (int i = 0; i < INSTANCES + STRUCTS; i++) giveVariables(instances[i]);
    giveVariables(vm->globalScopeInstance);
    if (oneIn(4)) Profiler_setEnabled(&vm->profiler, true);
}
static void freeWorld(void) {
    Profiler_setEnabled(&vm->profiler, false);
    IntRValueHashMap_freeAllValues(&vm->globalScopeInstance->selfVars); /* first: they refer to each other */
    for (int i = 0; i < INSTANCES + STRUCTS; i++) IntRValueHashMap_freeAllValues(&instances[i]->selfVars);
    for (int i = 0; i < INSTANCES + STRUCTS; i++) Instance_free(instances[i]);
    Instance_free(vm->globalScopeInstance); vm->globalScopeInstance = NULL;
    hmfree(runner.instancesById); arrfree(runner.instances); arrfree(runner.structInstances); arrfree(runner.instanceSnapshots); arrfree(runner.deferredInstanceDepthChanges);
    for (int i = 0; i < OBJECTS; i++) arrfree(runner.instancesByObject[i]);
    SpatialGrid_free(runner.spatialGrid);
}

typedef RValue (*Interpreter)(VMContext*, int32_t, Instance*, Instance*, int32_t, int32_t, int32_t, int32_t);

/* Runs a world's programs from the first on, and gives the digest of what each of them left behind. */
static void runWorld(Interpreter interpreter, uint32_t world, int programs, uint64_t* digests, int print) {
    randomState = world * 2654435761u + (uint32_t) wad;
    createWorld();
    for (int program = 0; program < programs; program++) {
        digest = 0;
        printing = false;
        randomState = (world * PROGRAMS_PER_WORLD + (uint32_t) program) * 2246822519u + (uint32_t) wad;
        writeProgram();
        if (vm->codeLocalsSlotMaps != NULL) for (int code = 0; code < CODES; code++) IntIntHashMap_free(&vm->codeLocalsSlotMaps[code]);
        if (oneIn(3)) SpatialGrid_syncGrid(&runner, runner.spatialGrid);
        Instance* self = instances[pick(INSTANCES + STRUCTS)];
        Instance* other = oneIn(12) ? NULL : instances[pick(INSTANCES + STRUCTS)];
        printing = program == print;
        if (printing) for (int code = 0; code < CODES; code++) VM_disassemble(vm, code);
        RValue result = interpreter(vm, ROOT, self, other, 0, 3, 0, 0);
        noteValue("result", &result, 0);
        RValue_free(&result);
        noteWorld();
        digests[program] = digest;
    }
    printing = false;
    freeWorld();
}

/* Runs a world on both sides, each in a process of its own. */
static void runBoth(uint32_t world, int programs, uint64_t* digests, int print) {
    const Interpreter sides[2] = { VM_executeCode, General_executeCode };
    static const char* names[2] = { "with the short paths", "the general code" };
    for (int side = 0; side < 2; side++) {
        fflush(NULL);
        pid_t child = fork();
        assert(child >= 0);
        if (child == 0) {
            if (print >= 0) printf("\n===== program %u, %s\n", world * PROGRAMS_PER_WORLD + (uint32_t) print, names[side]);
            runWorld(sides[side], world, programs, digests + side * PROGRAMS_PER_WORLD, print);
            fflush(NULL);
            _exit(0);
        }
        int status;
        assert(waitpid(child, &status, 0) == child);
        if (status != 0) { fprintf(stderr, "FAIL: WAD %d, world %u, %s: ended with status %x\n", wad, world, names[side], status); exit(1); }
    }
}

static void createGame(void) {
    static char* strings[] = { "", "1", "2.5", "text", "another text" };
    static uint32_t textures[8];
    memset(&data, 0, sizeof data); memset(&runner, 0, sizeof runner);
    data.gen8.wadVersion = (uint8_t) wad;
    data.bytecodeBuffer = (uint8_t*) words;
    data.strg.count = sizeof strings / sizeof *strings; data.strg.strings = (void*) strings;
    data.code.count = CODES; data.code.entries = codes;
    codes[ROOT].name = "root"; codes[SCRIPT_A].name = "script_a"; codes[SCRIPT_B].name = "script_b";
    for (int i = 0; i < CODES; i++) codes[i].localsCount = LOCALS;
    data.func.functionCount = FUNCTIONS; data.func.functions = functions;
    for (int i = 0; i < FUNCTIONS; i++) functions[i].name = functionNames[i];
    data.vari.variableCount = VARIABLES; data.vari.variables = variables;
    static char names[VARIABLES][24];
    for (int i = 0; i < VARIABLES; i++) {
        snprintf(names[i], sizeof names[i], "v%d", i);
        variables[i] = (Variable) { .name = names[i], .instanceType = INSTANCE_SELF, .varID = i < VAR_LOCAL ? namedIds[i] : i - VAR_LOCAL };
        if (i >= VAR_LOCAL) variables[i].instanceType = INSTANCE_LOCAL;
        if (i >= VAR_ARGUMENT) {
            snprintf(names[i], sizeof names[i], "argument%d", i - VAR_ARGUMENT);
            if (i >= VAR_BUILTIN) snprintf(names[i], sizeof names[i], "%s", builtins[i - VAR_BUILTIN].name);
            variables[i].instanceType = INSTANCE_BUILTIN;
            variables[i].varID = wad == 17 && i < VAR_BUILTIN ? 200 + i : VARIABLE_BUILTIN;
        }
    }
    data.objt.count = OBJECTS; data.objt.objects = objects;
    static const char* objectNames[OBJECTS] = { "parent", "child", "many", "none" };
    for (int i = 0; i < OBJECTS; i++) { objects[i].name = (void*) objectNames[i]; objects[i].parentId = i == OBJECT_CHILD ? OBJECT_PARENT : -1; objects[i].spriteId = -1; }
    data.sprt.count = 3; data.sprt.sprites = sprites;
    for (int i = 0; i < 3; i++) { sprites[i].name = (void*) "sprite"; sprites[i].width = 16u << i; sprites[i].height = 20; sprites[i].textureCount = 1u + 3u * (uint32_t) i; sprites[i].tpagIndices = (void*) textures; sprites[i].marginRight = (16 << i) - 1; sprites[i].marginBottom = 19; }
    room.width = 640; room.height = 480;
    runner.dataWin = &data; runner.currentRoom = &room; runner.pendingRoom = -1; runner.mathEpsilon = GML_MATH_EPSILON;
    runner.deferInstanceDepthChanges = true;
    for (int i = 0; i < 3; i++) { runner.views[i].cameraId = i; runner.defaultCameras[i].allocated = true; }
    runner.instancesByObject = safeCalloc(OBJECTS, sizeof *runner.instancesByObject);
    vm = VM_create(&data);
    vm->runner = &runner; runner.vmContext = vm;
    vm->alwaysLogUnknownFunctions = true;
    static const BuiltinFunc tests[] = { testNumber, testValue, testSame, testCount };
    for (int i = 0; i < 4; i++) { vm->funcCallCache[i].builtin = (void*) tests[i]; vm->funcCallCache[i].scriptCodeIndex = -1; }
    assert(vm->funcCallCache[FUNC_SCRIPT_A].scriptCodeIndex == SCRIPT_A && vm->funcCallCache[FUNC_SCRIPT_B].scriptCodeIndex == SCRIPT_B);
}

int main(int argc, char** argv) {
    uint32_t programs = argc > 1 ? (uint32_t) strtoul(argv[1], NULL, 0) : 24000, first = argc > 2 ? (uint32_t) strtoul(argv[2], NULL, 0) : 0;
    uint64_t* digests = mmap(NULL, 2 * PROGRAMS_PER_WORLD * sizeof *digests, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    assert(digests != MAP_FAILED);
    static const int versions[] = {
#ifdef ENABLE_WAD16
        16,
#endif
#ifdef ENABLE_WAD17
        17,
#endif
    };
    for (size_t v = 0; v < sizeof versions / sizeof *versions; v++) {
        wad = versions[v];
        createGame();
        for (uint32_t world = first / PROGRAMS_PER_WORLD; world < (first + programs + PROGRAMS_PER_WORLD - 1) / PROGRAMS_PER_WORLD; world++) {
            /* An old game's array takes the variable at its owner's address for its owner, even if that is another one by
             * now. Where the heap isn't the same in both processes (macOS) that can happen on one side only, but not
             * time after time. */
            int different = 0;
            for (int attempt = 0; attempt < 4 && different < PROGRAMS_PER_WORLD; attempt++) {
                runBoth(world, PROGRAMS_PER_WORLD, digests, -1);
                for (different = 0; different < PROGRAMS_PER_WORLD && digests[different] == digests[PROGRAMS_PER_WORLD + different]; different++) {}
            }
            if (different < PROGRAMS_PER_WORLD) {
                runBoth(world, different + 1, digests, different);
                printf("FAIL: WAD %d, program %u ends differently\n", wad, world * PROGRAMS_PER_WORLD + (uint32_t) different);
                return 1;
            }
        }
        printf("PASS: WAD %d, %u random programs end alike with the short paths and without\n", wad, programs);
    }
    return 0;
}
