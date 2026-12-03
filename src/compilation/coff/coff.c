#include <stdlib.h>
#include <string.h>

#include <unit/internal/base.h>
#include <unit/internal/errors.h>
#include <unit/internal/utils.h>

#include <unit/internal/compilation/code_buffer.h>
#include <unit/internal/compilation/compile_context.h>
#include <unit/internal/compilation/executable_formats.h>

#include <unit/internal/collections/size_map.h>
#include <unit/internal/collections/vector.h>

#include "coff_local.h"

#define WRITE_INT(name, value) _UNIT_File_Write ## name (context, file, value)
#define WRITE_U8(value) WRITE_INT(U8, value)
#define WRITE_U16(value) WRITE_INT(U16, value)
#define WRITE_U32(value) WRITE_INT(U32, value)
#define WRITE_I16(value) WRITE_INT(I16, value)

static inline UNIT_Status
write_name8(UNIT_Context *context, FILE *file, const char *name)
{
    assert(file != NULL);
    assert(name != NULL);
    char buf[8] = {0};
    size_t len = strlen(name);
    if (len > 8) {
        len = 8;
    }

    memcpy(buf, name, len);
    return _UNIT_File_WriteBytes(context, file, buf, 8);
}

#define WRITE_NAME(name)                                     \
        if (UNIT_FAILED(write_name8(context, file, name))) { \
            return _UNIT_FAIL;                               \
        }

typedef struct {
    uint32_t offset;
    uint32_t symbol_table_index;
    uint16_t type;
    int32_t addend;
} COFF_Relocation;

typedef struct {
    char name[8];
    _UNIT_Vector relocations;
    const _UNIT_CodeBuffer *data;
    uint32_t characteristics;
} COFF_Section;

static COFF_Section *
COFF_Section_New(const _UNIT_CodeBuffer *buffer, const char *name, uint32_t characteristics)
{
    assert(name != NULL);

    COFF_Section *section = _UNIT_Alloc(buffer->context, sizeof(COFF_Section));
    if (section == NULL) {
        return NULL;
    }

    section->data = buffer;
    section->characteristics = characteristics;

    assert(strlen(name) < 8);
    strcpy(section->name, name);

    if (UNIT_FAILED(_UNIT_Vector_Init(&section->relocations, buffer->context, 4, _UNIT_Dealloc))) {
        _UNIT_Dealloc(buffer->context, section);
        return NULL;
    }

    return section;
}

static void
COFF_Section_Dealloc(UNIT_Context *context, void *ptr)
{
    assert(ptr != NULL);
    COFF_Section *section = (COFF_Section *)ptr;
    _UNIT_Vector_Clear(&section->relocations);
    _UNIT_Dealloc(context, section);
}

typedef struct {
    union {
        char name[8];
        struct {
            uint32_t _padding; // First 4 bytes must be 0
            uint32_t offset_in_string_table;
        };
    };

    uint32_t section_offset;
    int16_t section_number;
    uint16_t type;
    uint8_t storage_class;
} COFF_Symbol;

typedef struct {
    _UNIT_Vector sections; // COFF_Section*
    _UNIT_Vector strings;
    _UNIT_Vector symbols;
    uint16_t machine;
} COFF_Object;

static UNIT_Status
COFF_Object_Init(COFF_Object *coff_object, UNIT_Context *context)
{
    assert(coff_object != NULL);
    assert(context != NULL);

    if (UNIT_FAILED(_UNIT_Vector_Init(&coff_object->sections,
                                      context,
                                      2,
                                      COFF_Section_Dealloc))) {
        return _UNIT_FAIL;
    }

    if (UNIT_FAILED(_UNIT_Vector_Init(&coff_object->strings,
                                      context,
                                      8,
                                      _UNIT_Dealloc))) {
        return _UNIT_FAIL;
    }

    if (UNIT_FAILED(_UNIT_Vector_Init(&coff_object->symbols,
                                      context,
                                      8,
                                      _UNIT_Dealloc))) {
        return _UNIT_FAIL;
    }

    return _UNIT_OK;
}

static void
COFF_Object_Clear(COFF_Object *coff_object)
{
    assert(coff_object != NULL);
    _UNIT_Vector_Clear(&coff_object->sections);
    _UNIT_Vector_Clear(&coff_object->strings);
    _UNIT_Vector_Clear(&coff_object->symbols);
}

static UNIT_Size
add_string(COFF_Object *coff_object, const char *string)
{
    assert(coff_object != NULL);
    assert(string != NULL);

    char *owned = _UNIT_StrDup(coff_object->strings.context, string);
    if (owned == NULL) {
        return -1;
    }

    UNIT_Size index = _UNIT_Vector_SIZE(&coff_object->strings);
    if (UNIT_FAILED(_UNIT_Vector_Append(&coff_object->strings, owned))) {
        return -1;
    }

    return index;
}

static uint32_t
get_string_table_offset(COFF_Object *coff_object,
                        UNIT_Size target_index)
{
    assert(coff_object != NULL);
    assert(target_index >= 0);
    assert(target_index < _UNIT_Vector_SIZE(&coff_object->strings));
    uint32_t offset = 4;

    for (UNIT_Size index = 0; index < target_index; ++index) {
        char *string = _UNIT_Vector_GET(&coff_object->strings, index);
        assert(string != NULL);
        offset += strlen(string) + 1;
    }

    return offset;
}

static UNIT_Size
find_symbol(COFF_Object *coff_object, const char *name)
{
    assert(coff_object != NULL);
    assert(name != NULL);

    UNIT_Size length = strlen(name);
    UNIT_Size size = _UNIT_Vector_SIZE(&coff_object->symbols);
    for (UNIT_Size index = 0; index < size; ++index) {
        COFF_Symbol *symbol = _UNIT_Vector_GET(&coff_object->symbols, index);
        assert(symbol != NULL);
        if (length < 8) {
            if (symbol->_padding != 0 && !strncmp(symbol->name, name, 8)) {
                return index;
            }
        } else {
            if (symbol->_padding != 0) {
                // Not a pointer to the string table
                continue;
            }

            UNIT_Size str_count = _UNIT_Vector_SIZE(&coff_object->strings);
            for (UNIT_Size s = 0; s < str_count; ++s) {
                const char *string = _UNIT_Vector_GET(&coff_object->strings, s);
                if (!strcmp(string, name)) {
                    return index;
                }
            }
        }
    }

    return -1;
}

static UNIT_Size
add_symbol(COFF_Object *coff_object,
           const char *name,
           uint32_t section_offset,
           int16_t section_number,
           uint8_t storage_class)
{
    assert(coff_object != NULL);
    assert(name != NULL);
    assert(section_offset >= 0);
    assert(section_number == COFF_SYM_UNDEFINED || section_number > 0);
    assert(storage_class >= 0);

    COFF_Symbol *symbol = _UNIT_Alloc(coff_object->symbols.context, sizeof(COFF_Symbol));
    if (symbol == NULL) {
        return -1;
    }

    UNIT_Size symbol_index = _UNIT_Vector_SIZE(&coff_object->symbols);
    if (UNIT_FAILED(_UNIT_Vector_Append(&coff_object->symbols, symbol))) {
        return -1;
    }

    if (strlen(name) >= 8) {
        UNIT_Size index = add_string(coff_object, name);
        if (index == -1) {
            return -1;
        }

        symbol->_padding = 0;
        symbol->offset_in_string_table = get_string_table_offset(coff_object, index);
    } else {
        memset(symbol->name, 0, 8);
        strcpy(symbol->name, name);
    }

    symbol->section_offset = section_offset;
    symbol->section_number = section_number;
    symbol->type = 0; // TODO(?)
    symbol->storage_class = storage_class;

    return symbol_index;
}

static UNIT_Size
find_or_add_symbol(COFF_Object *coff_object,
                   const char *name,
                   uint32_t section_offset,
                   int16_t section_number,
                   uint8_t storage_class)
{
    assert(coff_object != NULL);
    assert(name != NULL);
    assert(section_offset >= 0);
    assert(section_number == COFF_SYM_UNDEFINED || section_number > 0);
    assert(storage_class >= 0);

    UNIT_Size found_index = find_symbol(coff_object, name);
    if (found_index != -1) {
        return found_index;
    }

    return add_symbol(coff_object, name, section_offset, section_number, storage_class);
}

static UNIT_Status
build_defined_symbols(COFF_Object *coff_object, const _UNIT_CompileContext *compile_context)
{
    assert(coff_object != NULL);
    assert(compile_context != NULL);

    UNIT_Size size = _UNIT_Vector_SIZE(&compile_context->symbol_table.symbols);
    for (UNIT_Size index = 0; index < size; ++index) {
        _UNIT_Symbol *symbol = _UNIT_Vector_GET(&compile_context->symbol_table.symbols, index);
        assert(symbol != NULL);
        if (!symbol->is_defined) {
            continue;
        }

        if (add_symbol(coff_object,
                       symbol->name,
                       symbol->text_offset,
                       _UNIT_Vector_SIZE(&coff_object->sections),
                       COFF_SYM_CLASS_EXTERNAL) == -1) {
            return _UNIT_FAIL;
        }
    }

    return _UNIT_OK;
}

static UNIT_Status
build_relocations(COFF_Object *coff_object,
                  COFF_Section *text_section,
                  const _UNIT_CompileContext *compile_context)
{
    assert(coff_object != NULL);
    assert(compile_context != NULL);

    UNIT_Context *context = compile_context->context;
    assert(context != NULL);

    UNIT_Size size = _UNIT_Vector_SIZE(&compile_context->symbol_table.relocations);
    int8_t aarch64 = UNIT_Platform_GET_ARCH(compile_context->target) == UNIT_ARCH_AARCH64;
    for (UNIT_Size index = 0; index < size; ++index) {
        _UNIT_Relocation *relocation = _UNIT_Vector_GET(&compile_context->symbol_table.relocations,
                                                        index);
        assert(relocation != NULL);
        COFF_Relocation *coff_relocation = _UNIT_Alloc(context, sizeof(COFF_Relocation));
        if (coff_relocation == NULL) {
            return _UNIT_FAIL;
        }

        if (UNIT_FAILED(_UNIT_Vector_Append(&text_section->relocations, coff_relocation))) {
            _UNIT_Dealloc(context, coff_relocation);
            return _UNIT_FAIL;
        }

        if (relocation->type == _UNIT_RELOCATION_CALL) {
            _UNIT_Symbol *symbol = _UNIT_Vector_GET(&compile_context->symbol_table.symbols,
                                                    relocation->symbol_index);
            int16_t section_number =
                symbol->is_defined ? (_UNIT_Vector_SIZE(&coff_object->sections)) :
                COFF_SYM_UNDEFINED;
            assert(symbol->is_defined || (symbol->text_offset == 0));
            UNIT_Size symbol_table_index = find_or_add_symbol(coff_object,
                                                              symbol->name,
                                                              symbol->text_offset,
                                                              section_number,
                                                              COFF_SYM_CLASS_EXTERNAL);
            if (symbol_table_index == -1) {
                return _UNIT_FAIL;
            }

            coff_relocation->symbol_table_index = symbol_table_index;
            coff_relocation->addend = 0;
        } else {
            assert(relocation->type == _UNIT_RELOCATION_DATA);
            UNIT_Size rdata_symbol_index = find_symbol(coff_object, ".rdata");
            assert(rdata_symbol_index != -1);
            coff_relocation->symbol_table_index = rdata_symbol_index;
            coff_relocation->addend = relocation->symbol_index;
            if (aarch64) {
                // COFF's ADRP addend is a signed 21-bit byte offset. A symbol
                // at the data's exact position also handles larger offsets.
                char name[64];
                snprintf(name,
                         sizeof(name),
                         ".Lunit_string_%lld",
                         (long long)relocation->symbol_index);
                const COFF_Symbol *rdata = _UNIT_Vector_GET(&coff_object->symbols,
                                                            rdata_symbol_index);
                UNIT_Size symbol = find_or_add_symbol(coff_object,
                                                      name,
                                                      relocation->symbol_index,
                                                      rdata->section_number,
                                                      COFF_SYM_CLASS_STATIC);
                if (symbol == -1) {
                    return _UNIT_FAIL;
                }

                coff_relocation->symbol_table_index = symbol;
                coff_relocation->addend = 0;
            }
        }

        coff_relocation->offset = relocation->offset;
        coff_relocation->type = COFF_REL_AMD64_REL32;
        if (aarch64) {
            coff_relocation->type = relocation->type == _UNIT_RELOCATION_CALL
                                    ? COFF_REL_AARCH64_BRANCH26 : COFF_REL_AARCH64_PAGEBASE_REL21;
            if (relocation->type == _UNIT_RELOCATION_DATA) {
                COFF_Relocation *low = _UNIT_Alloc(context, sizeof(*low));
                if (low == NULL) {
                    return _UNIT_FAIL;
                }

                *low = *coff_relocation;
                low->offset += 4;
                low->type = COFF_REL_AARCH64_PAGEOFFSET_12A;
                if (UNIT_FAILED(_UNIT_Vector_Append(&text_section->relocations, low))) {
                    _UNIT_Dealloc(context, low);
                    return _UNIT_FAIL;
                }
            }
        }
    }

    return _UNIT_OK;
}

static UNIT_Status
build_text_section(COFF_Object *coff_object, const _UNIT_CompileContext *compile_context)
{
    assert(coff_object != NULL);
    assert(compile_context != NULL);

    COFF_Section *text_section = COFF_Section_New(&compile_context->buffer,
                                                  ".text",
                                                  COFF_SCN_CNT_CODE | COFF_SCN_MEM_EXECUTE |
                                                  COFF_SCN_MEM_READ);
    if (text_section == NULL) {
        return _UNIT_FAIL;
    }

    _UNIT_Vector_APPEND(&coff_object->sections, text_section);
    if (UNIT_FAILED(build_defined_symbols(coff_object, compile_context))) {
        return _UNIT_FAIL;
    }

    if (UNIT_FAILED(build_relocations(coff_object, text_section, compile_context))) {
        return _UNIT_FAIL;
    }

    return _UNIT_OK;
}

static UNIT_Status
build_rdata_section(COFF_Object *coff_object,
                    const _UNIT_CompileContext *compile_context)
{
    if (compile_context->string_data.constant_buffer.size == 0) {
        return _UNIT_OK;
    }

    COFF_Section *data_section = COFF_Section_New(&compile_context->string_data.constant_buffer,
                                                  ".rdata",
                                                  COFF_SCN_CNT_INITIALIZED_DATA |
                                                  COFF_SCN_MEM_READ);
    if (data_section == NULL) {
        return _UNIT_FAIL;
    }

    _UNIT_Vector_APPEND(&coff_object->sections, data_section);

    UNIT_Size rdata_symbol = add_symbol(coff_object,
                                        ".rdata",
                                        0,
                                        _UNIT_Vector_SIZE(&coff_object->sections),
                                        COFF_SYM_CLASS_STATIC);
    if (rdata_symbol == -1) {
        return _UNIT_FAIL;
    }

    return _UNIT_OK;
}

static UNIT_Status
build_coff_object(COFF_Object *coff_object, const _UNIT_CompileContext *compile_context)
{
    assert(coff_object != NULL);
    assert(compile_context != NULL);

    if (UNIT_FAILED(COFF_Object_Init(coff_object, compile_context->context))) {
        return _UNIT_FAIL;
    }

    coff_object->machine = UNIT_Platform_GET_ARCH(compile_context->target) == UNIT_ARCH_AARCH64
                           ? COFF_MACHINE_AARCH64 : COFF_MACHINE_AMD64;

    if (UNIT_FAILED(build_rdata_section(coff_object, compile_context))) {
        goto error;
    }

    if (UNIT_FAILED(build_text_section(coff_object, compile_context))) {
        goto error;
    }

    return _UNIT_OK;

error:
    COFF_Object_Clear(coff_object);
    return _UNIT_FAIL;
}

static UNIT_Status
write_coff_header(COFF_Object *coff_object, UNIT_Context *context, FILE *file)
{
    assert(coff_object != NULL);
    assert(file != NULL);
    assert(context != NULL);

    WRITE_U16(coff_object->machine);
    uint16_t num_sections = _UNIT_Vector_SIZE(&coff_object->sections);
    WRITE_U16(num_sections);
    WRITE_U32(0); // Timestamp; left zero to keep things deterministic

    uint32_t sections_size = 0;
    for (uint16_t index = 0; index < num_sections; ++index) {
        COFF_Section *section = _UNIT_Vector_GET(&coff_object->sections, index);
        assert(section != NULL);
        sections_size += COFF_RELOCATION_SIZE * _UNIT_Vector_SIZE(&section->relocations);
        sections_size += section->data->size;
    }

    uint32_t symbol_table_offset = COFF_FILE_HEADER_SIZE +
                                   (COFF_SECTION_HEADER_SIZE * num_sections)
                                   + sections_size;
    WRITE_U32(symbol_table_offset);
    WRITE_U32(_UNIT_Vector_SIZE(&coff_object->symbols));

    WRITE_U16(0); // Size of optional header
    WRITE_U16(0); // Characteristics

    return _UNIT_OK;
}

static UNIT_Status
write_section_header(UNIT_Context *context,
                     COFF_Section *section,
                     FILE *file,
                     uint32_t data_offset)
{
    assert(context != NULL);
    assert(section != NULL);
    assert(file != NULL);

    WRITE_NAME(section->name);
    WRITE_U32(0); // Virtual address
    WRITE_U32(0); // Virtual size

    WRITE_U32(section->data->size);
    WRITE_U32(data_offset);
    WRITE_U32(data_offset + section->data->size); // Offset to relocations

    WRITE_U32(0); // Offset to line numbers

    WRITE_U16(_UNIT_Vector_SIZE(&section->relocations));
    WRITE_U16(0); // Numbers of linenos

    WRITE_U32(section->characteristics);

    return _UNIT_OK;
}

static UNIT_Status
write_section_data(UNIT_Context *context, COFF_Section *section, FILE *file, uint16_t machine)
{
    assert(context != NULL);
    assert(section != NULL);
    assert(file != NULL);

    UNIT_Size count = _UNIT_Vector_SIZE(&section->relocations);
    // ARM64 data references use symbols at their exact offsets, so all its
    // relocation addends are zero and the instruction bytes are already ready.
    if (count == 0 || machine == COFF_MACHINE_AARCH64) {
        return _UNIT_File_WriteBytes(context, file, section->data->data, section->data->size);
    }

    // COFF stores relocation addends in the section bytes. Keep these changes
    // local to this export so later ELF exports and JIT compilation see the
    // original code buffer. REL32 already accounts for the four-byte displacement.
    _UNIT_CodeBuffer data = *section->data;
    data.data = _UNIT_Alloc(context, data.size);
    if (data.data == NULL) {
        return _UNIT_FAIL;
    }

    memcpy(data.data, section->data->data, data.size);
    for (UNIT_Size index = 0; index < count; ++index) {
        COFF_Relocation *relocation = _UNIT_Vector_GET(&section->relocations, index);
        _UNIT_CodeBuffer_Patch32(&data, relocation->offset, relocation->addend);
    }

    UNIT_Status status = _UNIT_File_WriteBytes(context, file, data.data, data.size);
    _UNIT_Dealloc(context, data.data);
    return status;
}

static UNIT_Status
write_section_relocations(UNIT_Context *context, COFF_Section *section, FILE *file)
{
    assert(context != NULL);
    assert(section != NULL);
    assert(file != NULL);

    UNIT_Size size = _UNIT_Vector_SIZE(&section->relocations);
    for (UNIT_Size index = 0; index < size; ++index) {
        COFF_Relocation *relocation = _UNIT_Vector_GET(&section->relocations, index);
        assert(relocation != NULL);
        WRITE_U32(relocation->offset);
        WRITE_U32(relocation->symbol_table_index);
        WRITE_U16(relocation->type);
    }

    return _UNIT_OK;
}

static UNIT_Status
write_coff_sections(COFF_Object *object, UNIT_Context *context, FILE *file)
{
    assert(object != NULL);
    assert(file != NULL);
    UNIT_Size size = _UNIT_Vector_SIZE(&object->sections);
    uint32_t data_offset = COFF_FILE_HEADER_SIZE + (size * COFF_SECTION_HEADER_SIZE);

    for (UNIT_Size index = 0; index < size; ++index) {
        COFF_Section *section = _UNIT_Vector_GET(&object->sections, index);
        assert(section != NULL);

        if (UNIT_FAILED(write_section_header(context, section, file, data_offset))) {
            return _UNIT_FAIL;
        }

        UNIT_Size relocation_offset = _UNIT_Vector_SIZE(&section->relocations) *
                                      COFF_RELOCATION_SIZE;
        data_offset += section->data->size + relocation_offset;
    }

    for (UNIT_Size index = 0; index < size; ++index) {
        COFF_Section *section = _UNIT_Vector_GET(&object->sections, index);
        assert(section != NULL);
        if (UNIT_FAILED(write_section_data(context, section, file, object->machine))) {
            return _UNIT_FAIL;
        }

        if (UNIT_FAILED(write_section_relocations(context, section, file))) {
            return _UNIT_FAIL;
        }
    }

    return _UNIT_OK;
}

static UNIT_Status
write_symbol_table(COFF_Object *object, UNIT_Context *context, FILE *file)
{
    assert(object != NULL);
    assert(context != NULL);
    assert(file != NULL);

    UNIT_Size size = _UNIT_Vector_SIZE(&object->symbols);
    for (UNIT_Size index = 0; index < size; ++index) {
        COFF_Symbol *symbol = _UNIT_Vector_GET(&object->symbols, index);
        assert(symbol != NULL);
        if (UNIT_FAILED(_UNIT_File_WriteBytes(context, file, (char *)symbol, 8))) {
            return _UNIT_FAIL;
        }

        WRITE_U32(symbol->section_offset);
        WRITE_I16(symbol->section_number);
        WRITE_U16(symbol->type);
        WRITE_U8(symbol->storage_class);
        WRITE_U8(0); // Number of aux symbols; always zero
    }

    return _UNIT_OK;
}

static UNIT_Status
write_string_table(COFF_Object *object, UNIT_Context *context, FILE *file)
{
    assert(object != NULL);
    assert(context != NULL);
    assert(file != NULL);

    uint32_t string_table_size = 4;

    UNIT_Size size = _UNIT_Vector_SIZE(&object->strings);
    for (UNIT_Size index = 0; index < size; ++index) {
        char *string = _UNIT_Vector_GET(&object->strings, index);
        assert(string != NULL);
        string_table_size += strlen(string) + 1;
    }

    WRITE_U32(string_table_size);

    for (UNIT_Size index = 0; index < size; ++index) {
        char *string = _UNIT_Vector_GET(&object->strings, index);
        assert(string != NULL);
        if (UNIT_FAILED(_UNIT_File_WriteBytes(context, file, string, strlen(string) + 1))) {
            return _UNIT_FAIL;
        }
    }

    return _UNIT_OK;
}

static UNIT_Status
write_coff_object_to_file(COFF_Object *object, UNIT_Context *context, const char *path)
{
    assert(object != NULL);
    assert(context != NULL);
    assert(path != NULL);

    FILE *file = fopen(path, "wb");
    if (!file) {
        _UNIT_SetOSError(context, "opening COFF file");
        return _UNIT_FAIL;
    }

    if (UNIT_FAILED(write_coff_header(object, context, file))) {
        goto error;
    }

    if (UNIT_FAILED(write_coff_sections(object, context, file))) {
        goto error;
    }

    if (UNIT_FAILED(write_symbol_table(object, context, file))) {
        goto error;
    }

    if (UNIT_FAILED(write_string_table(object, context, file))) {
        goto error;
    }

    fclose(file);
    return _UNIT_OK;
error:
    fclose(file);
    return _UNIT_FAIL;
}

UNIT_Status
_UNIT_COFF_WriteObjectFile(const _UNIT_CompileContext *compile_context,
                           const char *path)
{
    assert(compile_context != NULL);
    assert(path != NULL);

    COFF_Object coff_object;
    if (UNIT_FAILED(build_coff_object(&coff_object, compile_context))) {
        return _UNIT_FAIL;
    }

    if (UNIT_FAILED(write_coff_object_to_file(&coff_object, compile_context->context, path))) {
        COFF_Object_Clear(&coff_object);
        return _UNIT_FAIL;
    }

    COFF_Object_Clear(&coff_object);
    return _UNIT_OK;
}
