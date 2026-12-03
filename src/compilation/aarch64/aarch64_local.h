#ifndef UNIT_AARCH64_LOCAL_H
#define UNIT_AARCH64_LOCAL_H

#include <unit/internal/compilation/compile_context.h>

typedef unsigned int AArch64_Register;

enum {
    AARCH64_REG_X0 = 0,
    AARCH64_REG_X1,
    AARCH64_REG_X2,
    AARCH64_REG_X3,
    AARCH64_REG_X4,
    AARCH64_REG_X5,
    AARCH64_REG_X6,
    AARCH64_REG_X7,
    AARCH64_REG_X8,
    AARCH64_REG_X9,
    AARCH64_REG_X10,
    AARCH64_REG_X11,
    AARCH64_REG_X12,
    AARCH64_REG_X13,
    AARCH64_REG_X14,
    AARCH64_REG_X15,
    AARCH64_REG_X16,
    AARCH64_REG_X17,
    AARCH64_REG_X18,
    AARCH64_REG_X19,
    AARCH64_REG_X20,
    AARCH64_REG_X21,
    AARCH64_REG_X22,
    AARCH64_REG_X23,
    AARCH64_REG_X24,
    AARCH64_REG_X25,
    AARCH64_REG_X26,
    AARCH64_REG_X27,
    AARCH64_REG_X28,
    AARCH64_REG_X29,
    AARCH64_REG_X30,
    AARCH64_REG_SP,
    AARCH64_REG_ZR = AARCH64_REG_SP,
    AARCH64_REG_FP = AARCH64_REG_X29,
    AARCH64_REG_LR = AARCH64_REG_X30,
};

typedef enum {
    AARCH64_COND_EQ,
    AARCH64_COND_NE,
    AARCH64_COND_GE,
    AARCH64_COND_LT,
    AARCH64_COND_GT,
    AARCH64_COND_LE,
} AArch64_Condition;

// X16 and X17 are reserved for lowering and linker veneers. X18 is platform
// reserved; X29 and X30 hold the frame pointer and return address.
#define AARCH64_SCRATCH AARCH64_REG_X16
#define AARCH64_ADDRESS AARCH64_REG_X17
#define AARCH64_SP AARCH64_REG_SP
#define AARCH64_REGISTER_SIZE 8
#define AARCH64_FRAME_RECORD_SIZE (2 * AARCH64_REGISTER_SIZE)
#define AARCH64_ARGUMENT_REGISTER_COUNT 8
#define AARCH64_STACK_ALIGNMENT 16

UNIT_Status
AArch64_MoveImmediate(_UNIT_CodeBuffer *buffer, AArch64_Register dst, uint64_t value);

UNIT_Status
AArch64_MoveRegister(_UNIT_CodeBuffer *buffer, AArch64_Register dst, AArch64_Register src);

UNIT_Status
AArch64_LoadStack(_UNIT_CodeBuffer *buffer, AArch64_Register dst, UNIT_Size offset);

UNIT_Status
AArch64_StoreStack(_UNIT_CodeBuffer *buffer, AArch64_Register src, UNIT_Size offset);

UNIT_Status
AArch64_StackAddress(_UNIT_CodeBuffer *buffer, AArch64_Register dst, UNIT_Size offset);

UNIT_Status
AArch64_Load(_UNIT_CodeBuffer *buffer,
             AArch64_Register dst,
             AArch64_Register address,
             UNIT_Size width);

UNIT_Status
AArch64_Store(_UNIT_CodeBuffer *buffer,
              AArch64_Register src,
              AArch64_Register address,
              UNIT_Size width);

UNIT_Status
AArch64_Add(_UNIT_CodeBuffer *buffer,
            AArch64_Register dst,
            AArch64_Register left,
            AArch64_Register right);

UNIT_Status
AArch64_Subtract(_UNIT_CodeBuffer *buffer,
                 AArch64_Register dst,
                 AArch64_Register left,
                 AArch64_Register right);

UNIT_Status
AArch64_Multiply(_UNIT_CodeBuffer *buffer,
                 AArch64_Register dst,
                 AArch64_Register left,
                 AArch64_Register right);

UNIT_Status
AArch64_Divide(_UNIT_CodeBuffer *buffer,
               AArch64_Register dst,
               AArch64_Register left,
               AArch64_Register right);

// dst = accumulator - left * right
UNIT_Status
AArch64_MultiplySubtract(_UNIT_CodeBuffer *buffer,
                         AArch64_Register dst,
                         AArch64_Register left,
                         AArch64_Register right,
                         AArch64_Register accumulator);

UNIT_Status
AArch64_Compare(_UNIT_CodeBuffer *buffer, AArch64_Register left, AArch64_Register right);

UNIT_Status
AArch64_Convert(_UNIT_CodeBuffer *buffer, AArch64_Register reg, UNIT_IntegerType type);

UNIT_Status
AArch64_CallSymbol(_UNIT_CodeBuffer *buffer, UNIT_Size *patch_offset);

UNIT_Status
AArch64_Jump(_UNIT_CodeBuffer *buffer, UNIT_Size *patch_offset);

UNIT_Status
AArch64_JumpCondition(_UNIT_CodeBuffer *buffer,
                      AArch64_Condition condition,
                      UNIT_Size *patch_offset);

UNIT_Status
AArch64_LoadDataAddress(_UNIT_CodeBuffer *buffer, AArch64_Register dst, UNIT_Size *patch_offset);

UNIT_Status
AArch64_Break(_UNIT_CodeBuffer *buffer);

UNIT_Status
AArch64_Prologue(_UNIT_CodeBuffer *buffer, int8_t probe_stack, UNIT_Size *frame_patch);

UNIT_Status
AArch64_Epilogue(_UNIT_CodeBuffer *buffer);

void
AArch64_PatchFrameSize(_UNIT_CodeBuffer *buffer,
                       UNIT_Size offset,
                       UNIT_Size frame_size,
                       int8_t probe_stack);

UNIT_Status
AArch64_PatchJumps(_UNIT_CompileContext *context);

UNIT_Size
AArch64_TrampolineSize(void);

UNIT_Size
AArch64_JITLimit(void);

void
AArch64_WriteTrampoline(void *buffer, const void *target);

void
AArch64_PatchCall(void *patch, const void *target);

void
AArch64_PatchDataAddress(void *patch, const void *data);

#endif
