/* vm.c without the short paths of vm_short_paths.h, its functions under other names: what tests/vm-short-paths.c
 * compares the interpreter with. A function that is new in vm.h has to be renamed here too, or it is defined twice. */
#define VM_NO_SHORT_PATHS
#define VM_arraySet General_arraySet
#define VM_buildCrossReferences General_buildCrossReferences
#define VM_callCodeIndex General_callCodeIndex
#define VM_codeHash General_codeHash
#define VM_copyStatic General_copyStatic
#define VM_create General_create
#define VM_disassemble General_disassemble
#define VM_executeCode General_executeCode
#define VM_executeCurrentBytecode General_executeCurrentBytecode
#define VM_findBuiltin General_findBuiltin
#define VM_findInstanceByTarget General_findInstanceByTarget
#define VM_free General_free
#define VM_getOrAllocateVarID General_getOrAllocateVarID
#define VM_getOrCreateStaticStruct General_getOrCreateStaticStruct
#define VM_getVariableNameByVarId General_getVariableNameByVarId
#define VM_isObjectOrDescendant General_isObjectOrDescendant
#define VM_printOpcodeProfilerReport General_printOpcodeProfilerReport
#define VM_reset General_reset
#define VM_resolveInstanceTarget General_resolveInstanceTarget
#define VM_setNativeCode General_setNativeCode
#define VM_setNativeScript General_setNativeScript
#define VM_structGetVariableByVarId General_structGetVariableByVarId
#define VM_structGetVariableByVarName General_structGetVariableByVarName
#define VM_structSet General_structSet
#define VM_structSetAndFreeVal General_structSetAndFreeVal
#define VM_writeToScriptArgs General_writeToScriptArgs
#define VM_writeToScriptArgsArrayElement General_writeToScriptArgsArrayElement
#include "../../vm.h"
/* vm.c takes back a macro of this name (vm.h has one for MSVC), so this one gives way to the engine's instead. */
#ifdef VM_registerBuiltin
#undef VM_registerBuiltin
#endif
void VM_registerBuiltin(VMContext* ctx, const char* name, BuiltinFunc func) __attribute__((weak));
#include "../../vm.c"
