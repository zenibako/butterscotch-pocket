/* Asset-free check of the locals arena's slot growth (#162): a frame whose
 * slot map grew during a nested call must grow through the slot it touches,
 * and newly exposed slots must read as undefined, not a popped frame's value. */
#ifdef NDEBUG
#undef NDEBUG /* These executables must retain their behavioral checks. */
#endif
#include "../../vm.c"
#include <assert.h>
#include <stdio.h>

int main(void) {
    DataWin data = {0};
    data.gen8.wadVersion = 17;
    VMContext vm = {0};
    vm.dataWin = &data;
    vm.localsStack = calloc(VM_LOCALS_STACK_SIZE, sizeof(RValue));
    assert(vm.localsStack != NULL);
    /* Leave stale values behind, as popped callee frames do. */
    for (int i = 0; i < 8; ++i) vm.localsStack[i] = RValue_makeInt32(900 + i);

    IntIntHashMap map = {0};
    IntIntHashMap_getOrInsertSequential(&map, 100); /* slot 0, known at entry */
    CallFrame frame = {0};
    frame.currentCodeLocalsSlotMap = &map;
    frame.localVars = &vm.localsStack[0];
    frame.localVarsCount = 1;
    frame.localVars[0] = RValue_makeUndefined();
    vm.localsTop = 1;
    vm.currentCallFrame = &frame;

    /* A nested call to the same code discovered two more locals. */
    IntIntHashMap_getOrInsertSequential(&map, 101); /* slot 1 */
    IntIntHashMap_getOrInsertSequential(&map, 102); /* slot 2 */

    uint32_t slot = resolveLocalSlot(&vm, 102);
    assert(slot == 2);
    assert(frame.localVarsCount == 3 && vm.localsTop == 3);
    for (uint32_t i = 1; i < 3; ++i) assert(frame.localVars[i].type == RVALUE_UNDEFINED);

    /* Touching it again, or an earlier slot, does not grow the frame. */
    assert(resolveLocalSlot(&vm, 102) == 2 && resolveLocalSlot(&vm, 101) == 1);
    assert(frame.localVarsCount == 3 && vm.localsTop == 3);

    /* A brand new local grows by exactly one. */
    assert(resolveLocalSlot(&vm, 103) == 3);
    assert(frame.localVarsCount == 4 && vm.localsTop == 4 && frame.localVars[3].type == RVALUE_UNDEFINED);
    assert(vm.localsStack[4].type == RVALUE_INT32); /* beyond the frame: untouched */

    IntIntHashMap_free(&map);
    free(vm.localsStack);
    printf("PASS: locals arena growth through the touched slot, new slots undefined\n");
    return 0;
}
