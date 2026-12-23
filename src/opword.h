#ifndef _BS_OPWORD_H_
#define _BS_OPWORD_H_

typedef struct {
    uint32_t value;
} OpWord;

// Where's type 4? /j https://en.wikipedia.org/wiki/R4:_Ridge_Racer_Type_4

static inline uint8_t OpWord_opcode(OpWord opword) {
    return (opword.value >> 24 & 0xFF);
}

static inline uint8_t OpWord_type1(OpWord opword) {
    return (opword.value >> 16) & 0xF;
}

static inline uint8_t OpWord_type2(OpWord opword) {
    return (opword.value >> 20) & 0xF;
}

static inline int16_t OpWord_extra(OpWord opword) {
    return (int16_t) (opword.value & 0xFFFF);
}

static inline uint8_t OpWord_comparisonFunction(OpWord opword) {
    return (opword.value >> 8) & 0xF;
}

static inline bool OpWord_hasOperand(OpWord opword) {
    return (OpWord_opcode(opword) & 0x40) != 0;
}

static inline int32_t OpWord_branchOffset(OpWord opword) {
    return ((int32_t) (opword.value << 9)) >> 7;
}

// Bytes of operand after the instruction word, by type1 (GML_TYPE_*): double and int64 8; float, int32, bool,
// variable and string 4; int16 (in the word itself) and the unused codes 0. A table, not a switch: it is asked
// for on every instruction the interpreter steps over.
static const uint8_t OpWord_operandSizes[16] = { 8, 4, 4, 8, 4, 4, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0 };

static inline uint32_t OpWord_operandSize(OpWord opword) {
    return OpWord_hasOperand(opword) ? OpWord_operandSizes[OpWord_type1(opword)] : 0;
}

#endif