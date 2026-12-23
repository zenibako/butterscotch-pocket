/* OpWord_operandSize's table (opword.h) against the switch it replaced, for
 * every opcode byte and every type1 nibble (the only bits it reads). */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "../../rvalue.h"
#include "../../opword.h"
static uint32_t bySwitch(OpWord opword) {
    if (!OpWord_hasOperand(opword)) return 0;
    switch (OpWord_type1(opword)) {
        case GML_TYPE_DOUBLE: return 8;
        case GML_TYPE_INT64: return 8;
        case GML_TYPE_FLOAT: return 4;
        case GML_TYPE_INT32: return 4;
        case GML_TYPE_BOOL: return 4;
        case GML_TYPE_VARIABLE: return 4;
        case GML_TYPE_STRING: return 4;
        case GML_TYPE_INT16: return 0;
        default: return 0;
    }
}
int main(void) {
    unsigned checks = 0;
    for (uint32_t op = 0; op < 256; ++op)
        for (uint32_t t1 = 0; t1 < 16; ++t1)
            for (uint32_t rest = 0; rest < 4; ++rest) {
                OpWord w = {op << 24 | (rest * 0x5u) << 20 | t1 << 16 | (rest * 0x3a5bu & 0xffff)};
                assert(OpWord_operandSize(w) == bySwitch(w)); ++checks;
            }
    printf("PASS: %u opwords size their operands as before\n", checks);
    return 0;
}
