#include <unit/internal/errors.h>
#include <unit/internal/compilation/architectures.h>
#include <unit/internal/ir/basic_block.h>

#include <string.h>

#include "aarch64_local.h"

#define EMIT(expr)                     \
        do {                           \
            if (UNIT_FAILED((expr))) { \
                return _UNIT_FAIL;     \
            }                          \
        } while (0)

// All allocated registers are caller-saved and separate from X0-X7 arguments.
// This also lets arguments be assigned without destructive parallel moves.
static const AArch64_Register register_map[] = {
    AARCH64_REG_X9, AARCH64_REG_X10, AARCH64_REG_X11, AARCH64_REG_X12,
    AARCH64_REG_X13, AARCH64_REG_X14, AARCH64_REG_X15, AARCH64_REG_X8
};

static AArch64_Register
item_register(const _UNIT_MachineItem *item)
{
    assert(item->type == _UNIT_TYPE_REGISTER && item->value >= 0 && item->value < 8);
    return register_map[item->value];
}

static UNIT_Size
stack_offset(const _UNIT_CompileContext *context, const _UNIT_MachineItem *item)
{
    assert(item->type == _UNIT_TYPE_MEMORY && item->value >= 0);
    return context->stack_frame.outgoing_size + item->value * AARCH64_REGISTER_SIZE;
}

static UNIT_Status
load_item(_UNIT_CompileContext *context, AArch64_Register reg, const _UNIT_MachineItem *item)
{
    _UNIT_CodeBuffer *buffer = &context->buffer;
    switch (item->type) {
        case _UNIT_TYPE_REGISTER: {
            return AArch64_MoveRegister(buffer, reg, item_register(item));
        }
        case _UNIT_TYPE_CONSTANT: {
            return AArch64_MoveImmediate(buffer, reg, item->value);
        }
        case _UNIT_TYPE_MEMORY: {
            return AArch64_LoadStack(buffer, reg, stack_offset(context, item));
        }
        default: {
            _UNIT_Unreachable();
        }
    }
}

static UNIT_Status
store_item(_UNIT_CompileContext *context, const _UNIT_MachineItem *item, AArch64_Register reg)
{
    if (item->type == _UNIT_TYPE_REGISTER) {
        return AArch64_MoveRegister(&context->buffer, item_register(item), reg);
    }

    return AArch64_StoreStack(&context->buffer, reg, stack_offset(context, item));
}

static UNIT_Status
append_relocation(_UNIT_CompileContext *context, _UNIT_Relocation *relocation)
{
    if (relocation == NULL) {
        return _UNIT_FAIL;
    }

    if (UNIT_FAILED(_UNIT_Vector_Append(&context->symbol_table.relocations, relocation))) {
        _UNIT_Relocation_Free(context->context, relocation);
        return _UNIT_FAIL;
    }

    return _UNIT_OK;
}

static UNIT_Status
call_symbol(_UNIT_CompileContext *context, UNIT_Size symbol)
{
    UNIT_Size offset;
    EMIT(AArch64_CallSymbol(&context->buffer, &offset));
    return append_relocation(context, _UNIT_Relocation_NewCall(context->context, offset, symbol));
}

static UNIT_Status
append_jump(_UNIT_CompileContext *context, UNIT_Size offset, UNIT_Size label)
{
    _UNIT_PendingJump *jump = _UNIT_PendingJump_New(context->context, offset, label);
    if (jump == NULL) {
        return _UNIT_FAIL;
    }

    if (UNIT_FAILED(_UNIT_Vector_Append(&context->jump_table.pending_jumps, jump))) {
        _UNIT_PendingJump_Free(context->context, jump);
        return _UNIT_FAIL;
    }

    return _UNIT_OK;
}

static UNIT_Status
emit_jump(_UNIT_CompileContext *context, UNIT_Size label)
{
    UNIT_Size offset;
    EMIT(AArch64_Jump(&context->buffer, &offset));
    return append_jump(context, offset, label);
}

static UNIT_Status
compare_items(_UNIT_CompileContext *context,
              const _UNIT_MachineItem *left,
              const _UNIT_MachineItem *right)
{
    EMIT(load_item(context, AARCH64_SCRATCH, left));
    EMIT(load_item(context, AARCH64_REG_X0, right));
    return AArch64_Compare(&context->buffer, AARCH64_SCRATCH, AARCH64_REG_X0);
}

static UNIT_Status
lower_call(_UNIT_CompileContext *context,
           const _UNIT_BasicBlock *block,
           UNIT_Size index,
           const _UNIT_MachineItem *destination,
           const _UNIT_MachineItem *symbol,
           const _UNIT_Vector *arguments)
{
    _UNIT_CodeBuffer *buffer = &context->buffer;
    UNIT_Size saved[8];
    int8_t save[8] = {0};
    for (UNIT_Size reg = 0; reg < 8; ++reg) {
        if (!(destination != NULL && destination->type == _UNIT_TYPE_REGISTER
              && destination->value == reg)
            && _UNIT_RegisterAllocator_IsLive(&context->register_allocator, block, index, reg)
            && _UNIT_RegisterAllocator_IsLive(&context->register_allocator,
                                              block,
                                              index + 1,
                                              reg)) {
            saved[reg] = _UNIT_StackFrame_AllocateSlot(&context->stack_frame);
            EMIT(AArch64_StoreStack(buffer,
                                    register_map[reg],
                                    context->stack_frame.outgoing_size + saved[reg]));
            save[reg] = 1;
        }
    }

    UNIT_Size count = _UNIT_Vector_SIZE(arguments);
    for (UNIT_Size arg = AARCH64_ARGUMENT_REGISTER_COUNT; arg < count; ++arg) {
        EMIT(load_item(context, AARCH64_SCRATCH, _UNIT_Vector_GET(arguments, arg)));
        EMIT(AArch64_StoreStack(buffer,
                                AARCH64_SCRATCH,
                                (arg - AARCH64_ARGUMENT_REGISTER_COUNT) * AARCH64_REGISTER_SIZE));
    }

    for (UNIT_Size arg = 0; arg < count && arg < AARCH64_ARGUMENT_REGISTER_COUNT; ++arg) {
        EMIT(load_item(context, arg, _UNIT_Vector_GET(arguments, arg)));
    }

    EMIT(call_symbol(context, symbol->value));
    if (destination != NULL) {
        EMIT(store_item(context, destination, AARCH64_REG_X0));
    }

    for (UNIT_Size reg = 0; reg < 8; ++reg) {
        if (save[reg]) {
            EMIT(AArch64_LoadStack(buffer,
                                   register_map[reg],
                                   context->stack_frame.outgoing_size + saved[reg]));
            _UNIT_StackFrame_FreeSlot(&context->stack_frame, saved[reg]);
        }
    }

    return _UNIT_OK;
}

static UNIT_Status
lower_operation(_UNIT_CompileContext *context,
                const _UNIT_BasicBlock *block,
                UNIT_Size instruction_index,
                const _UNIT_MachineOperation *operation,
                const UNIT_Size *argument_slots)
{
    _UNIT_CodeBuffer *buffer = &context->buffer;
    _UNIT_MachineItem *destination =
        _UNIT_MachineDestination_GetPointerNullable(operation->destination);
    const _UNIT_MachineItem *left = operation->argument_1;
    const _UNIT_MachineItem *right = operation->argument_2;

    assert(operation->instruction != _UNIT_I_PHI);

    switch (operation->instruction) {
        case _UNIT_I_LOAD: {
            EMIT(load_item(context, AARCH64_SCRATCH, left));
            return store_item(context, destination, AARCH64_SCRATCH);
        }
        case _UNIT_I_CALL_SYMBOL: {
            return lower_call(context,
                              block,
                              instruction_index,
                              destination,
                              left,
                              right->call_args);
        }
        case _UNIT_I_LOAD_STRING: {
            UNIT_Size data = _UNIT_SizeMap_GET(&context->string_data.string_offsets, left->value);
            UNIT_Size offset;
            EMIT(AArch64_LoadDataAddress(buffer, AARCH64_SCRATCH, &offset));
            EMIT(append_relocation(context,
                                   _UNIT_Relocation_NewData(context->context, offset, data)));
            return store_item(context, destination, AARCH64_SCRATCH);
        }
        case _UNIT_I_EXIT: {
            // Use the C runtime so exit works for every supported operating system.
            EMIT(load_item(context, AARCH64_REG_X0, left));
            UNIT_Size symbol_index;
            _UNIT_Vector *symbols = &context->symbol_table.symbols;
            for (symbol_index = 0; symbol_index < _UNIT_Vector_SIZE(symbols); ++symbol_index) {
                const _UNIT_Symbol *symbol = _UNIT_Vector_GET(symbols, symbol_index);
                if (strcmp(symbol->name, "exit") == 0) {
                    break;
                }
            }

            if (symbol_index == _UNIT_Vector_SIZE(symbols)) {
                _UNIT_Symbol *symbol = _UNIT_Symbol_New(context->context, "exit");
                if (symbol == NULL) {
                    return _UNIT_FAIL;
                }

                if (UNIT_FAILED(_UNIT_Vector_Append(symbols, symbol))) {
                    _UNIT_Dealloc(context->context, symbol->name);
                    _UNIT_Dealloc(context->context, symbol);
                    return _UNIT_FAIL;
                }
            }

            EMIT(call_symbol(context, symbol_index));
            return AArch64_Break(buffer); // If exit returns
        }
        case _UNIT_I_RETURN_VALUE: {
            EMIT(load_item(context, AARCH64_REG_X0, left));
            return AArch64_Epilogue(buffer);
        }

        case _UNIT_I_LOAD_ARGUMENT: {
            if (left->value < 0
                || left->value > (INT64_MAX - AARCH64_FRAME_RECORD_SIZE) / AARCH64_REGISTER_SIZE) {
                _UNIT_SetError(context->context,
                               UNIT_ERROR_INVALID_USAGE,
                               "invalid argument index");
                return _UNIT_FAIL;
            }

            if (left->value < AARCH64_ARGUMENT_REGISTER_COUNT) {
                EMIT(AArch64_LoadStack(buffer,
                                       AARCH64_SCRATCH,
                                       argument_slots[left->value]));
            } else {
                // The incoming stack starts above the saved frame pointer and LR.
                UNIT_Size offset = AARCH64_FRAME_RECORD_SIZE
                                   + (left->value - AARCH64_ARGUMENT_REGISTER_COUNT) *
                                   AARCH64_REGISTER_SIZE;
                EMIT(AArch64_MoveImmediate(buffer, AARCH64_ADDRESS, offset));
                EMIT(AArch64_Add(buffer, AARCH64_ADDRESS, AARCH64_REG_FP, AARCH64_ADDRESS));
                EMIT(AArch64_Load(buffer, AARCH64_SCRATCH, AARCH64_ADDRESS, AARCH64_REGISTER_SIZE));
            }

            return store_item(context, destination, AARCH64_SCRATCH);
        }
        case _UNIT_I_COMPARE_EQUAL: {
            return compare_items(context, left, right);
        }
        case _UNIT_I_JUMP: {
            return emit_jump(context, left->value);
        }
        case _UNIT_I_JUMP_LABEL: {
            return _UNIT_SizeMap_Set(&context->jump_table.label_offsets,
                                     destination->value,
                                     _UNIT_CodeBuffer_CurrentIndex(buffer));
        }
        case _UNIT_I_JUMP_IF_EQUAL:
        case _UNIT_I_JUMP_IF_NOT_EQUAL:
        case _UNIT_I_JUMP_IF_GREATER:
        case _UNIT_I_JUMP_IF_LESS:
        case _UNIT_I_JUMP_IF_GREATER_EQUAL:
        case _UNIT_I_JUMP_IF_LESS_EQUAL: {
            AArch64_Condition condition;
            switch (operation->instruction) {
                case _UNIT_I_JUMP_IF_EQUAL: {
                    condition = AARCH64_COND_EQ;
                    break;
                }
                case _UNIT_I_JUMP_IF_NOT_EQUAL: {
                    condition = AARCH64_COND_NE;
                    break;
                }
                case _UNIT_I_JUMP_IF_GREATER: {
                    condition = AARCH64_COND_GT;
                    break;
                }
                case _UNIT_I_JUMP_IF_LESS: {
                    condition = AARCH64_COND_LT;
                    break;
                }
                case _UNIT_I_JUMP_IF_GREATER_EQUAL: {
                    condition = AARCH64_COND_GE;
                    break;
                }
                default: {
                    condition = AARCH64_COND_LE;
                    break;
                }
            }
            EMIT(compare_items(context, left, right));
            UNIT_Size offset;
            EMIT(AArch64_JumpCondition(buffer, condition, &offset));
            return append_jump(context, offset, destination->value);
        }
        case _UNIT_I_ADD:
        case _UNIT_I_SUB:
        case _UNIT_I_MUL:
        case _UNIT_I_DIV:
        case _UNIT_I_MOD: {
            EMIT(load_item(context, AARCH64_SCRATCH, left));
            EMIT(load_item(context, AARCH64_REG_X0, right));
            switch (operation->instruction) {
                case _UNIT_I_ADD: {
                    EMIT(AArch64_Add(buffer, AARCH64_SCRATCH, AARCH64_SCRATCH, AARCH64_REG_X0));
                    break;
                }
                case _UNIT_I_SUB: {
                    EMIT(AArch64_Subtract(buffer,
                                          AARCH64_SCRATCH,
                                          AARCH64_SCRATCH,
                                          AARCH64_REG_X0));
                    break;
                }
                case _UNIT_I_MUL: {
                    EMIT(AArch64_Multiply(buffer,
                                          AARCH64_SCRATCH,
                                          AARCH64_SCRATCH,
                                          AARCH64_REG_X0));
                    break;
                }
                case _UNIT_I_DIV: {
                    EMIT(AArch64_Divide(buffer, AARCH64_SCRATCH, AARCH64_SCRATCH, AARCH64_REG_X0));
                    break;
                }
                default: {
                    EMIT(AArch64_Divide(buffer, AARCH64_REG_X1, AARCH64_SCRATCH, AARCH64_REG_X0));
                    EMIT(AArch64_MultiplySubtract(buffer,
                                                  AARCH64_SCRATCH,
                                                  AARCH64_REG_X1,
                                                  AARCH64_REG_X0,
                                                  AARCH64_SCRATCH));
                    break;
                }
            }

            return store_item(context, destination, AARCH64_SCRATCH);
        }
        case _UNIT_I_CONVERT: {
            EMIT(load_item(context, AARCH64_SCRATCH, left));
            EMIT(AArch64_Convert(buffer, AARCH64_SCRATCH, (UNIT_IntegerType)right->value));
            return store_item(context, destination, AARCH64_SCRATCH);
        }
        case _UNIT_I_READ_BYTES: {
            EMIT(load_item(context, AARCH64_SCRATCH, left));
            EMIT(AArch64_Load(buffer, AARCH64_SCRATCH, AARCH64_SCRATCH, right->value));
            return store_item(context, destination, AARCH64_SCRATCH);
        }
        case _UNIT_I_WRITE_BYTES: {
            EMIT(load_item(context, AARCH64_SCRATCH, destination));
            EMIT(load_item(context, AARCH64_REG_X0, left));
            return AArch64_Store(buffer, AARCH64_REG_X0, AARCH64_SCRATCH, right->value);
        }
        case _UNIT_I_ADDRESS_OF: {
            EMIT(AArch64_StackAddress(buffer, AARCH64_SCRATCH, stack_offset(context, left)));
            return store_item(context, destination, AARCH64_SCRATCH);
        }
        default: {
            _UNIT_Unreachable();
        }
    }
}

static UNIT_Status
compile_block(_UNIT_CompileContext *compile_context,
              const _UNIT_BasicBlock *block,
              const UNIT_Size *argument_slots)
{
    for (UNIT_Size index = 0; index < _UNIT_Vector_SIZE(&block->instructions); ++index) {
        const _UNIT_MachineOperation *operation = _UNIT_Vector_GET(&block->instructions, index);
        EMIT(lower_operation(compile_context, block, index, operation, argument_slots));
    }

    return _UNIT_OK;
}

UNIT_Status
_UNIT_AArch64_Compile(_UNIT_Translation *translation, _UNIT_CompileContext *context)
{
    EMIT(_UNIT_RegisterAllocator_AnalyzeLiveness(&context->register_allocator, translation));

    const _UNIT_RegisterAllocator *allocator = &context->register_allocator;
    _UNIT_StackFrame *frame = &context->stack_frame;
    UNIT_Size stack_arguments = allocator->max_call_arguments > AARCH64_ARGUMENT_REGISTER_COUNT
                                ? allocator->max_call_arguments -
                                AARCH64_ARGUMENT_REGISTER_COUNT : 0;
    frame->outgoing_size = stack_arguments * AARCH64_REGISTER_SIZE;
    frame->outgoing_size = (frame->outgoing_size + AARCH64_STACK_ALIGNMENT - 1)
                           & ~(UNIT_Size)(AARCH64_STACK_ALIGNMENT - 1);

    _UNIT_CodeBuffer *buffer = &context->buffer;
    UNIT_Size frame_patch;
    int8_t probe_stack = UNIT_Platform_GET_ABI(context->target) == UNIT_ABI_WIN64;
    EMIT(AArch64_Prologue(buffer, probe_stack, &frame_patch));

    // Incoming argument registers must survive calls and later LOAD_ARGUMENTs.
    UNIT_Size argument_slots[AARCH64_ARGUMENT_REGISTER_COUNT] = {0};
    for (UNIT_Size arg = 0; arg < AARCH64_ARGUMENT_REGISTER_COUNT; ++arg) {
        if (allocator->used_arguments & (UINT64_C(1) << arg)) {
            argument_slots[arg] = frame->outgoing_size + _UNIT_StackFrame_AllocateSlot(frame);
            EMIT(AArch64_StoreStack(buffer, arg, argument_slots[arg]));
        }
    }

    for (UNIT_Size index = 0; index < _UNIT_Vector_SIZE(&translation->blocks); ++index) {
        const _UNIT_BasicBlock *block = _UNIT_Vector_GET(&translation->blocks, index);
        EMIT(compile_block(context, block, argument_slots));
    }

    UNIT_Size frame_size = frame->outgoing_size + frame->next_slot * AARCH64_REGISTER_SIZE;
    frame_size = (frame_size + AARCH64_STACK_ALIGNMENT - 1)
                 & ~(UNIT_Size)(AARCH64_STACK_ALIGNMENT - 1);
    AArch64_PatchFrameSize(buffer, frame_patch, frame_size, probe_stack);
    return AArch64_PatchJumps(context);
}
