#include <unit/internal/errors.h>

#include <string.h>

#include "aarch64_local.h"

// Instruction layouts are private to the encoder.
#define AARCH64_INSTRUCTION_SIZE 4
#define AARCH64_HALFWORD_BITS 16
#define AARCH64_MOV_WIDE_HALFWORDS 4
#define AARCH64_PAGE_SHIFT 12
#define AARCH64_FRAME_ALLOCATION_INSTRUCTIONS (AARCH64_MOV_WIDE_HALFWORDS + 1)
#define AARCH64_STACK_PROBE_INSTRUCTIONS 6
#define AARCH64_JIT_TRAMPOLINE_INSTRUCTIONS 2

#define AARCH64_RN_SHIFT 5
#define AARCH64_RM_SHIFT 16
#define AARCH64_RA_SHIFT 10
#define AARCH64_IMM12_SHIFT 10
#define AARCH64_IMM16_SHIFT 5
#define AARCH64_MOV_WIDE_HW_SHIFT 21
#define AARCH64_BRANCH19_SHIFT 5
#define AARCH64_LITERAL_IMM19_SHIFT 5
#define AARCH64_ADR_IMMLO_SHIFT 29
#define AARCH64_ADR_IMMHI_SHIFT 5
#define AARCH64_ADR_IMMLO_BITS 2
#define AARCH64_BITFIELD_IMMS_SHIFT 10

#define AARCH64_IMM12_MASK UINT32_C(0x00000fff)
#define AARCH64_IMM12_FIELD_MASK UINT32_C(0x003ffc00)
#define AARCH64_IMM16_MASK UINT32_C(0x0000ffff)
#define AARCH64_BRANCH26_MASK UINT32_C(0x03ffffff)
#define AARCH64_BRANCH26_RANGE (INT64_C(1) << 27)
#define AARCH64_ADR_IMMLO_MASK UINT32_C(0x00000003)
#define AARCH64_ADR_IMMHI_MASK UINT32_C(0x0007ffff)
#define AARCH64_ADR_IMMEDIATE_MASK UINT32_C(0x60ffffe0)

#define AARCH64_ADD_SUB_SHIFT_12 UINT32_C(0x00400000)
#define AARCH64_EXTEND_UXTX UINT32_C(0x00006000)
#define AARCH64_LOAD_BIT UINT32_C(0x00400000)

// Opcodes have zeroed operand fields, except for registers fixed by an alias.
#define AARCH64_OP_MOVZ64 UINT32_C(0xd2800000)
#define AARCH64_OP_MOVK64 UINT32_C(0xf2800000)
#define AARCH64_OP_MOV_REG64 UINT32_C(0xaa0003e0)
#define AARCH64_OP_ADD_IMM64 UINT32_C(0x91000000)
#define AARCH64_OP_SUB_IMM64 UINT32_C(0xd1000000)
#define AARCH64_OP_SUBS_IMM64 UINT32_C(0xf1000000)
#define AARCH64_OP_ADD_REG64 UINT32_C(0x8b000000)
#define AARCH64_OP_SUB_REG64 UINT32_C(0xcb000000)
#define AARCH64_OP_SUBS_REG64 UINT32_C(0xeb000000)
#define AARCH64_OP_ADD_EXT64 UINT32_C(0x8b200000)
#define AARCH64_OP_SUB_EXT64 UINT32_C(0xcb200000)
#define AARCH64_OP_MUL64 UINT32_C(0x9b007c00)
#define AARCH64_OP_MSUB64 UINT32_C(0x9b008000)
#define AARCH64_OP_SDIV64 UINT32_C(0x9ac00c00)
#define AARCH64_OP_SBFM64 UINT32_C(0x93400000)
#define AARCH64_OP_UBFM64 UINT32_C(0xd3400000)
#define AARCH64_OP_STR8_UNSIGNED_OFFSET UINT32_C(0x39000000)
#define AARCH64_OP_STR16_UNSIGNED_OFFSET UINT32_C(0x79000000)
#define AARCH64_OP_STR32_UNSIGNED_OFFSET UINT32_C(0xb9000000)
#define AARCH64_OP_STR64_UNSIGNED_OFFSET UINT32_C(0xf9000000)
#define AARCH64_OP_LDR64_UNSIGNED_OFFSET (AARCH64_OP_STR64_UNSIGNED_OFFSET | AARCH64_LOAD_BIT)
#define AARCH64_OP_LDR_LITERAL64 UINT32_C(0x58000000)
#define AARCH64_OP_ADRP UINT32_C(0x90000000)
#define AARCH64_OP_B UINT32_C(0x14000000)
#define AARCH64_OP_BL UINT32_C(0x94000000)
#define AARCH64_OP_B_COND UINT32_C(0x54000000)
#define AARCH64_OP_BR UINT32_C(0xd61f0000)
#define AARCH64_OP_BRK UINT32_C(0xd4200000)
#define AARCH64_OP_RET UINT32_C(0xd65f0000)
#define AARCH64_NOP UINT32_C(0xd503201f)

// Frame records save/restore FP and LR with a 16-byte update of SP.
#define AARCH64_FRAME_SAVE UINT32_C(0xa9bf7bfd)
#define AARCH64_FRAME_RESTORE UINT32_C(0xa8c17bfd)

enum {
    AARCH64_CONDITION_EQ = 0,
    AARCH64_CONDITION_NE = 1,
    AARCH64_CONDITION_LO = 3,
    AARCH64_CONDITION_GE = 10,
    AARCH64_CONDITION_LT = 11,
    AARCH64_CONDITION_GT = 12,
    AARCH64_CONDITION_LE = 13,
};

// Flipping the low bit selects the inverse condition.
#define AARCH64_COND_INVERT 1

#define EMIT(expr)                     \
        do {                           \
            if (UNIT_FAILED((expr))) { \
                return _UNIT_FAIL;     \
            }                          \
        } while (0)

UNIT_Status
AArch64_MoveImmediate(_UNIT_CodeBuffer *buffer, AArch64_Register dst, uint64_t value)
{
    uint32_t instruction = AARCH64_OP_MOVZ64
                           | ((value & AARCH64_IMM16_MASK) << AARCH64_IMM16_SHIFT) | dst;
    EMIT(_UNIT_CodeBuffer_Emit32(buffer, instruction));
    for (unsigned int half = 1; half < AARCH64_MOV_WIDE_HALFWORDS; ++half) {
        uint32_t halfword = (value >> (half * AARCH64_HALFWORD_BITS)) & AARCH64_IMM16_MASK;
        if (halfword != 0) {
            instruction = AARCH64_OP_MOVK64 | (half << AARCH64_MOV_WIDE_HW_SHIFT)
                          | (halfword << AARCH64_IMM16_SHIFT) | dst;
            EMIT(_UNIT_CodeBuffer_Emit32(buffer, instruction));
        }
    }

    return _UNIT_OK;
}

UNIT_Status
AArch64_MoveRegister(_UNIT_CodeBuffer *buffer, AArch64_Register dst, AArch64_Register src)
{
    if (dst == src) {
        return _UNIT_OK;
    }

    return _UNIT_CodeBuffer_Emit32(buffer, AARCH64_OP_MOV_REG64 | (src << AARCH64_RM_SHIFT) | dst);
}

static UNIT_Status
encode_binary(_UNIT_CodeBuffer *buffer,
              uint32_t opcode,
              AArch64_Register dst,
              AArch64_Register left,
              AArch64_Register right)
{
    uint32_t instruction = opcode | (right << AARCH64_RM_SHIFT)
                           | (left << AARCH64_RN_SHIFT) | dst;
    return _UNIT_CodeBuffer_Emit32(buffer, instruction);
}

UNIT_Status
AArch64_Add(_UNIT_CodeBuffer *buffer,
            AArch64_Register dst,
            AArch64_Register left,
            AArch64_Register right)
{
    return encode_binary(buffer, AARCH64_OP_ADD_REG64, dst, left, right);
}

UNIT_Status
AArch64_Subtract(_UNIT_CodeBuffer *buffer,
                 AArch64_Register dst,
                 AArch64_Register left,
                 AArch64_Register right)
{
    return encode_binary(buffer, AARCH64_OP_SUB_REG64, dst, left, right);
}

UNIT_Status
AArch64_Multiply(_UNIT_CodeBuffer *buffer,
                 AArch64_Register dst,
                 AArch64_Register left,
                 AArch64_Register right)
{
    return encode_binary(buffer, AARCH64_OP_MUL64, dst, left, right);
}

UNIT_Status
AArch64_Divide(_UNIT_CodeBuffer *buffer,
               AArch64_Register dst,
               AArch64_Register left,
               AArch64_Register right)
{
    return encode_binary(buffer, AARCH64_OP_SDIV64, dst, left, right);
}

UNIT_Status
AArch64_MultiplySubtract(_UNIT_CodeBuffer *buffer,
                         AArch64_Register dst,
                         AArch64_Register left,
                         AArch64_Register right,
                         AArch64_Register accumulator)
{
    uint32_t instruction = AARCH64_OP_MSUB64 | (right << AARCH64_RM_SHIFT)
                           | (left << AARCH64_RN_SHIFT) | (accumulator << AARCH64_RA_SHIFT) | dst;
    return _UNIT_CodeBuffer_Emit32(buffer, instruction);
}

UNIT_Status
AArch64_Compare(_UNIT_CodeBuffer *buffer, AArch64_Register left, AArch64_Register right)
{
    return encode_binary(buffer, AARCH64_OP_SUBS_REG64, AARCH64_REG_ZR, left, right);
}

UNIT_Status
AArch64_Convert(_UNIT_CodeBuffer *buffer, AArch64_Register reg, UNIT_IntegerType type)
{
    unsigned int width;
    int8_t is_signed;
    switch (type) {
        case UNIT_TYPE_INT8: {
            width = 8;
            is_signed = 1;
            break;
        }
        case UNIT_TYPE_UINT8: {
            width = 8;
            is_signed = 0;
            break;
        }
        case UNIT_TYPE_INT16: {
            width = 16;
            is_signed = 1;
            break;
        }
        case UNIT_TYPE_UINT16: {
            width = 16;
            is_signed = 0;
            break;
        }
        case UNIT_TYPE_INT32: {
            width = 32;
            is_signed = 1;
            break;
        }
        case UNIT_TYPE_UINT32: {
            width = 32;
            is_signed = 0;
            break;
        }
        default: {
            return _UNIT_OK;
        }
    }

    uint32_t instruction = (is_signed ? AARCH64_OP_SBFM64 : AARCH64_OP_UBFM64)
                           | ((width - 1) << AARCH64_BITFIELD_IMMS_SHIFT)
                           | (reg << AARCH64_RN_SHIFT) | reg;
    return _UNIT_CodeBuffer_Emit32(buffer, instruction);
}

UNIT_Status
AArch64_CallSymbol(_UNIT_CodeBuffer *buffer, UNIT_Size *patch_offset)
{
    *patch_offset = _UNIT_CodeBuffer_CurrentIndex(buffer);
    return _UNIT_CodeBuffer_Emit32(buffer, AARCH64_OP_BL);
}

UNIT_Status
AArch64_Jump(_UNIT_CodeBuffer *buffer, UNIT_Size *patch_offset)
{
    *patch_offset = _UNIT_CodeBuffer_CurrentIndex(buffer);
    return _UNIT_CodeBuffer_Emit32(buffer, AARCH64_OP_B);
}

static uint32_t
condition_code(AArch64_Condition condition)
{
    switch (condition) {
        case AARCH64_COND_EQ: {
            return AARCH64_CONDITION_EQ;
        }
        case AARCH64_COND_NE: {
            return AARCH64_CONDITION_NE;
        }
        case AARCH64_COND_GE: {
            return AARCH64_CONDITION_GE;
        }
        case AARCH64_COND_LT: {
            return AARCH64_CONDITION_LT;
        }
        case AARCH64_COND_GT: {
            return AARCH64_CONDITION_GT;
        }
        case AARCH64_COND_LE: {
            return AARCH64_CONDITION_LE;
        }
        default: {
            _UNIT_Unreachable();
        }
    }
}

UNIT_Status
AArch64_JumpCondition(_UNIT_CodeBuffer *buffer,
                      AArch64_Condition condition,
                      UNIT_Size *patch_offset)
{
    uint32_t branch = AARCH64_OP_B_COND | (2u << AARCH64_BRANCH19_SHIFT)
                      | (condition_code(condition) ^ AARCH64_COND_INVERT);
    EMIT(_UNIT_CodeBuffer_Emit32(buffer, branch));
    return AArch64_Jump(buffer, patch_offset);
}

UNIT_Status
AArch64_LoadDataAddress(_UNIT_CodeBuffer *buffer, AArch64_Register dst, UNIT_Size *patch_offset)
{
    *patch_offset = _UNIT_CodeBuffer_CurrentIndex(buffer);
    EMIT(_UNIT_CodeBuffer_Emit32(buffer, AARCH64_OP_ADRP | dst));
    uint32_t instruction = AARCH64_OP_ADD_IMM64 | (dst << AARCH64_RN_SHIFT) | dst;
    return _UNIT_CodeBuffer_Emit32(buffer, instruction);
}

UNIT_Status
AArch64_Break(_UNIT_CodeBuffer *buffer)
{
    return _UNIT_CodeBuffer_Emit32(buffer, AARCH64_OP_BRK);
}

static uint32_t
memory_opcode(UNIT_Size width)
{
    switch (width) {
        case 1: {
            return AARCH64_OP_STR8_UNSIGNED_OFFSET;
        }
        case 2: {
            return AARCH64_OP_STR16_UNSIGNED_OFFSET;
        }
        case 4: {
            return AARCH64_OP_STR32_UNSIGNED_OFFSET;
        }
        case 8: {
            return AARCH64_OP_STR64_UNSIGNED_OFFSET;
        }
        default: {
            _UNIT_Unreachable();
        }
    }
}

UNIT_Status
AArch64_Load(_UNIT_CodeBuffer *buffer,
             AArch64_Register dst,
             AArch64_Register address,
             UNIT_Size width)
{
    uint32_t instruction = memory_opcode(width) | AARCH64_LOAD_BIT
                           | (address << AARCH64_RN_SHIFT) | dst;
    return _UNIT_CodeBuffer_Emit32(buffer, instruction);
}

UNIT_Status
AArch64_Store(_UNIT_CodeBuffer *buffer,
              AArch64_Register src,
              AArch64_Register address,
              UNIT_Size width)
{
    return _UNIT_CodeBuffer_Emit32(buffer,
                                   memory_opcode(width) | (address << AARCH64_RN_SHIFT) | src);
}

UNIT_Status
AArch64_StackAddress(_UNIT_CodeBuffer *buffer, AArch64_Register dst, UNIT_Size offset)
{
    assert(offset >= 0);
    if (offset <= AARCH64_IMM12_MASK) {
        uint32_t instruction = AARCH64_OP_ADD_IMM64 | (AARCH64_SP << AARCH64_RN_SHIFT)
                               | ((uint32_t)offset << AARCH64_IMM12_SHIFT) | dst;
        return _UNIT_CodeBuffer_Emit32(buffer, instruction);
    }

    EMIT(AArch64_MoveImmediate(buffer, dst, offset));
    return encode_binary(buffer, AARCH64_OP_ADD_EXT64 | AARCH64_EXTEND_UXTX, dst, AARCH64_SP, dst);
}

UNIT_Status
AArch64_LoadStack(_UNIT_CodeBuffer *buffer, AArch64_Register dst, UNIT_Size offset)
{
    assert(offset >= 0 && offset % AARCH64_REGISTER_SIZE == 0);
    if (offset / AARCH64_REGISTER_SIZE <= AARCH64_IMM12_MASK) {
        uint32_t immediate = offset / AARCH64_REGISTER_SIZE;
        uint32_t instruction = AARCH64_OP_LDR64_UNSIGNED_OFFSET
                               | (AARCH64_SP << AARCH64_RN_SHIFT)
                               | (immediate << AARCH64_IMM12_SHIFT) | dst;
        return _UNIT_CodeBuffer_Emit32(buffer, instruction);
    }

    EMIT(AArch64_StackAddress(buffer, AARCH64_ADDRESS, offset));
    return AArch64_Load(buffer, dst, AARCH64_ADDRESS, AARCH64_REGISTER_SIZE);
}

UNIT_Status
AArch64_StoreStack(_UNIT_CodeBuffer *buffer, AArch64_Register src, UNIT_Size offset)
{
    assert(offset >= 0 && offset % AARCH64_REGISTER_SIZE == 0);
    if (offset / AARCH64_REGISTER_SIZE <= AARCH64_IMM12_MASK) {
        uint32_t immediate = offset / AARCH64_REGISTER_SIZE;
        uint32_t instruction = AARCH64_OP_STR64_UNSIGNED_OFFSET
                               | (AARCH64_SP << AARCH64_RN_SHIFT)
                               | (immediate << AARCH64_IMM12_SHIFT) | src;
        return _UNIT_CodeBuffer_Emit32(buffer, instruction);
    }

    assert(src != AARCH64_ADDRESS);
    EMIT(AArch64_StackAddress(buffer, AARCH64_ADDRESS, offset));
    return AArch64_Store(buffer, src, AARCH64_ADDRESS, AARCH64_REGISTER_SIZE);
}

UNIT_Status
AArch64_Prologue(_UNIT_CodeBuffer *buffer, int8_t probe_stack, UNIT_Size *frame_patch)
{
    EMIT(_UNIT_CodeBuffer_Emit32(buffer, AARCH64_FRAME_SAVE));
    uint32_t instruction = AARCH64_OP_ADD_IMM64
                           | (AARCH64_SP << AARCH64_RN_SHIFT) | AARCH64_REG_FP;
    EMIT(_UNIT_CodeBuffer_Emit32(buffer, instruction));
    *frame_patch = _UNIT_CodeBuffer_CurrentIndex(buffer);
    int frame_instructions = AARCH64_FRAME_ALLOCATION_INSTRUCTIONS
                             + (probe_stack ? AARCH64_STACK_PROBE_INSTRUCTIONS : 0);
    for (int i = 0; i < frame_instructions; ++i) {
        EMIT(_UNIT_CodeBuffer_Emit32(buffer, AARCH64_NOP));
    }

    return _UNIT_OK;
}

UNIT_Status
AArch64_Epilogue(_UNIT_CodeBuffer *buffer)
{
    uint32_t restore_sp = AARCH64_OP_ADD_IMM64
                          | (AARCH64_REG_FP << AARCH64_RN_SHIFT) | AARCH64_SP;
    EMIT(_UNIT_CodeBuffer_Emit32(buffer, restore_sp));
    EMIT(_UNIT_CodeBuffer_Emit32(buffer, AARCH64_FRAME_RESTORE));
    return _UNIT_CodeBuffer_Emit32(buffer, AARCH64_OP_RET | (AARCH64_REG_LR << AARCH64_RN_SHIFT));
}

void
AArch64_PatchFrameSize(_UNIT_CodeBuffer *buffer,
                       UNIT_Size offset,
                       UNIT_Size frame_size,
                       int8_t probe_stack)
{
    for (unsigned int halfword = 0; halfword < AARCH64_MOV_WIDE_HALFWORDS; ++halfword) {
        unsigned int shift = halfword * AARCH64_HALFWORD_BITS;
        uint32_t value = ((uint64_t)frame_size >> shift) & AARCH64_IMM16_MASK;
        uint32_t instruction = halfword == 0 ? AARCH64_OP_MOVZ64 : AARCH64_OP_MOVK64;
        instruction |= (halfword << AARCH64_MOV_WIDE_HW_SHIFT)
                       | (value << AARCH64_IMM16_SHIFT) | AARCH64_SCRATCH;

        _UNIT_CodeBuffer_Patch32(buffer,
                                 offset + halfword * AARCH64_INSTRUCTION_SIZE,
                                 instruction);
    }

    offset += AARCH64_MOV_WIDE_HALFWORDS * AARCH64_INSTRUCTION_SIZE;

    if (probe_stack) {
        // Windows grows stacks through a guard page. Touch each page rather
        // than skipping over it when allocating a large frame.
        static const uint32_t probe[AARCH64_STACK_PROBE_INSTRUCTIONS] = {
            // CMP X16, #1, LSL #12
            AARCH64_OP_SUBS_IMM64 | AARCH64_ADD_SUB_SHIFT_12 | (1u << AARCH64_IMM12_SHIFT)
            | (AARCH64_SCRATCH << AARCH64_RN_SHIFT) | AARCH64_REG_ZR,
            // B.LO remainder
            AARCH64_OP_B_COND | AARCH64_CONDITION_LO
            | ((AARCH64_STACK_PROBE_INSTRUCTIONS - 1) << AARCH64_BRANCH19_SHIFT),
            // SUB SP, SP, #1, LSL #12
            AARCH64_OP_SUB_IMM64 | AARCH64_ADD_SUB_SHIFT_12 | (1u << AARCH64_IMM12_SHIFT)
            | (AARCH64_SP << AARCH64_RN_SHIFT) | AARCH64_SP,
            // STR XZR, [SP]
            AARCH64_OP_STR64_UNSIGNED_OFFSET | (AARCH64_SP << AARCH64_RN_SHIFT) | AARCH64_REG_ZR,
            // SUB X16, X16, #1, LSL #12
            AARCH64_OP_SUB_IMM64 | AARCH64_ADD_SUB_SHIFT_12 | (1u << AARCH64_IMM12_SHIFT)
            | (AARCH64_SCRATCH << AARCH64_RN_SHIFT) | AARCH64_SCRATCH,
            // B probe
            AARCH64_OP_B |
            ((uint32_t)(1 - AARCH64_STACK_PROBE_INSTRUCTIONS) & AARCH64_BRANCH26_MASK),
        };
        for (UNIT_Size i = 0; i < AARCH64_STACK_PROBE_INSTRUCTIONS; ++i) {
            _UNIT_CodeBuffer_Patch32(buffer, offset + i * AARCH64_INSTRUCTION_SIZE, probe[i]);
        }

        offset += sizeof(probe);
    }

    // SUB SP, SP, X16, UXTX
    _UNIT_CodeBuffer_Patch32(buffer,
                             offset,
                             AARCH64_OP_SUB_EXT64 | AARCH64_EXTEND_UXTX
                             | (AARCH64_SCRATCH << AARCH64_RM_SHIFT)
                             | (AARCH64_SP << AARCH64_RN_SHIFT) | AARCH64_SP);
}

UNIT_Status
AArch64_PatchJumps(_UNIT_CompileContext *context)
{
    _UNIT_JumpTable *table = &context->jump_table;
    for (UNIT_Size i = 0; i < _UNIT_Vector_SIZE(&table->pending_jumps); ++i) {
        const _UNIT_PendingJump *jump = _UNIT_Vector_GET(&table->pending_jumps, i);
        UNIT_Size target = _UNIT_SizeMap_GET(&table->label_offsets, jump->label_index);

        int64_t displacement = target - jump->patch_offset;
        if (displacement % AARCH64_INSTRUCTION_SIZE != 0 || displacement < -AARCH64_BRANCH26_RANGE
            || displacement >= AARCH64_BRANCH26_RANGE) {
            _UNIT_SetError(context->context,
                           UNIT_ERROR_INVALID_USAGE,
                           "AArch64 branch exceeds the relative addressing range");
            return _UNIT_FAIL;
        }

        uint32_t immediate = (uint32_t)(displacement / AARCH64_INSTRUCTION_SIZE)
                             & AARCH64_BRANCH26_MASK;
        _UNIT_CodeBuffer_Patch32(&context->buffer, jump->patch_offset, AARCH64_OP_B | immediate);
    }

    return _UNIT_OK;
}

UNIT_Size
AArch64_TrampolineSize(void)
{
    return AARCH64_JIT_TRAMPOLINE_INSTRUCTIONS * AARCH64_INSTRUCTION_SIZE + sizeof(uint64_t);
}

UNIT_Size
AArch64_JITLimit(void)
{
    return AARCH64_BRANCH26_RANGE - AARCH64_INSTRUCTION_SIZE;
}

void
AArch64_WriteTrampoline(void *buffer, const void *target)
{
    // LDR X16, #8; BR X16; .quad target. Preserve LR and arguments.
    static const uint32_t jump[AARCH64_JIT_TRAMPOLINE_INSTRUCTIONS] = {
        AARCH64_OP_LDR_LITERAL64
        | (AARCH64_JIT_TRAMPOLINE_INSTRUCTIONS << AARCH64_LITERAL_IMM19_SHIFT) | AARCH64_REG_X16,
        AARCH64_OP_BR | (AARCH64_REG_X16 << AARCH64_RN_SHIFT),
    };
    uint64_t address = (uintptr_t)target;
    memcpy(buffer, jump, sizeof(jump));
    memcpy((char *)buffer + sizeof(jump), &address, sizeof(address));
}

void
AArch64_PatchCall(void *patch, const void *target)
{
    int64_t displacement = (const char *)target - (char *)patch;
    uint32_t instruction = AARCH64_OP_BL
                           | ((uint32_t)(displacement / AARCH64_INSTRUCTION_SIZE)
                              & AARCH64_BRANCH26_MASK);
    memcpy(patch, &instruction, sizeof(instruction));
}

void
AArch64_PatchDataAddress(void *patch, const void *data)
{
    int64_t pages = ((int64_t)(uintptr_t)data >> AARCH64_PAGE_SHIFT)
                    - ((int64_t)(uintptr_t)patch >> AARCH64_PAGE_SHIFT);
    uint32_t adrp, add;
    memcpy(&adrp, patch, sizeof(adrp));
    memcpy(&add, (char *)patch + AARCH64_INSTRUCTION_SIZE, sizeof(add));
    uint32_t immlo = (uint32_t)pages & AARCH64_ADR_IMMLO_MASK;
    uint32_t immhi = ((uint32_t)pages >> AARCH64_ADR_IMMLO_BITS) & AARCH64_ADR_IMMHI_MASK;
    adrp = (adrp & ~AARCH64_ADR_IMMEDIATE_MASK)
           | (immlo << AARCH64_ADR_IMMLO_SHIFT) | (immhi << AARCH64_ADR_IMMHI_SHIFT);
    add = (add & ~AARCH64_IMM12_FIELD_MASK)
          | (((uintptr_t)data & AARCH64_IMM12_MASK) << AARCH64_IMM12_SHIFT);
    memcpy(patch, &adrp, sizeof(adrp));
    memcpy((char *)patch + AARCH64_INSTRUCTION_SIZE, &add, sizeof(add));
}
