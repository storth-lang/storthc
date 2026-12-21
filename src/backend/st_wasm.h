#ifndef ST_WASM_H
#define ST_WASM_H

// @note: WebAssembly backend for storthc.
//
// The file is split in two layers so that the lower one can be reused and grown on its own:
//
//   1. A small, IR agnostic WebAssembly *binary writer*: opcode tables, LEB128, value types,
//      a growable byte buffer and a module builder that knows the section layout. Nothing in
//      this layer knows about storthc.
//
//   2. The IR -> WASM lowering (ST_wasm_generate), which consumes an ST_ir_module_t and uses
//      layer 1 to produce a '.wasm' binary.
//
// Execution model (see st_wasm.c for the long version):
//   - wasm32 linear memory, but the IR keeps 64 bit pointers, so every pointer is an i64 in
//     locals and is wrapped to i32 only at the memory access. Struct layouts therefore stay
//     identical to the native backends.
//   - Every IR value lives in a WASM local: integers/pointers/bools in i64 locals, floats in
//     f64 locals (f32 is only a memory / call boundary format, exactly like the x86 backend).
//   - IR basic blocks are arbitrary CFG; WASM only has structured control flow, so each
//     function is a 'loop + br_table' dispatcher over its blocks. This is correct for any
//     CFG (including goto); a Relooper/Stackifier pass can replace it later without touching
//     anything else.
//   - A downward growing shadow stack in linear memory holds allocas and multi-value return
//     buffers; the stack pointer is WASM global 0.

#include "../middle/st_ir.h"
#include "../utils/st_helper.h"
#include "../utils/st_string.h"

#define ST_WASM_MAGIC 0x6d736100u // "\0asm" little endian
#define ST_WASM_VERSION 1u
#define ST_WASM_PAGE_SIZE 65536u

// Value types (also used as the "reftype" bytes)
typedef enum {
    ST_WASM_I32 = 0x7F,
    ST_WASM_I64 = 0x7E,
    ST_WASM_F32 = 0x7D,
    ST_WASM_F64 = 0x7C,
    ST_WASM_V128 = 0x7B,
    ST_WASM_FUNCREF = 0x70,
    ST_WASM_EXTERNREF = 0x6F,
} ST_wasm_valtype_t;

// Block types: the empty block type or a value type (single result). Type indices (multi value
// blocks) are encoded as a positive s33 and are not needed by this backend.
#define ST_WASM_BLOCK_EMPTY 0x40

#define ST_WASM_FUNC_TYPE_FORM 0x60

typedef enum {
    ST_WASM_SEC_CUSTOM = 0,
    ST_WASM_SEC_TYPE = 1,
    ST_WASM_SEC_IMPORT = 2,
    ST_WASM_SEC_FUNCTION = 3,
    ST_WASM_SEC_TABLE = 4,
    ST_WASM_SEC_MEMORY = 5,
    ST_WASM_SEC_GLOBAL = 6,
    ST_WASM_SEC_EXPORT = 7,
    ST_WASM_SEC_START = 8,
    ST_WASM_SEC_ELEMENT = 9,
    ST_WASM_SEC_CODE = 10,
    ST_WASM_SEC_DATA = 11,
    ST_WASM_SEC_DATA_COUNT = 12,
} ST_wasm_section_t;

// Import / export descriptors
typedef enum {
    ST_WASM_EXT_FUNC = 0,
    ST_WASM_EXT_TABLE = 1,
    ST_WASM_EXT_MEMORY = 2,
    ST_WASM_EXT_GLOBAL = 3,
} ST_wasm_extkind_t;

#define ST_WASM_NAME_MODULE 0
#define ST_WASM_NAME_FUNCTION 1
#define ST_WASM_NAME_LOCAL 2

// Single byte opcodes: X(IDENT, byte, "text-format mnemonic")
//
// TODO: Covers the MVP instruction set plus the proposals that are standard in every engine today
// sign extension, reference types / table access, tail calls
#define ST_WASM_OPCODES(X)                                                                         \
    /* control */                                                                                  \
    X(UNREACHABLE, 0x00, "unreachable")                                                            \
    X(NOP, 0x01, "nop")                                                                            \
    X(BLOCK, 0x02, "block")                                                                        \
    X(LOOP, 0x03, "loop")                                                                          \
    X(IF, 0x04, "if")                                                                              \
    X(ELSE, 0x05, "else")                                                                          \
    X(END, 0x0B, "end")                                                                            \
    X(BR, 0x0C, "br")                                                                              \
    X(BR_IF, 0x0D, "br_if")                                                                        \
    X(BR_TABLE, 0x0E, "br_table")                                                                  \
    X(RETURN, 0x0F, "return")                                                                      \
    X(CALL, 0x10, "call")                                                                          \
    X(CALL_INDIRECT, 0x11, "call_indirect")                                                        \
    X(RETURN_CALL, 0x12, "return_call")                                                            \
    X(RETURN_CALL_INDIRECT, 0x13, "return_call_indirect")                                          \
    /* parametric */                                                                               \
    X(DROP, 0x1A, "drop")                                                                          \
    X(SELECT, 0x1B, "select")                                                                      \
    X(SELECT_T, 0x1C, "select")                                                                    \
    /* variable */                                                                                 \
    X(LOCAL_GET, 0x20, "local.get")                                                                \
    X(LOCAL_SET, 0x21, "local.set")                                                                \
    X(LOCAL_TEE, 0x22, "local.tee")                                                                \
    X(GLOBAL_GET, 0x23, "global.get")                                                              \
    X(GLOBAL_SET, 0x24, "global.set")                                                              \
    /* table */                                                                                    \
    X(TABLE_GET, 0x25, "table.get")                                                                \
    X(TABLE_SET, 0x26, "table.set")                                                                \
    /* memory */                                                                                   \
    X(I32_LOAD, 0x28, "i32.load")                                                                  \
    X(I64_LOAD, 0x29, "i64.load")                                                                  \
    X(F32_LOAD, 0x2A, "f32.load")                                                                  \
    X(F64_LOAD, 0x2B, "f64.load")                                                                  \
    X(I32_LOAD8_S, 0x2C, "i32.load8_s")                                                            \
    X(I32_LOAD8_U, 0x2D, "i32.load8_u")                                                            \
    X(I32_LOAD16_S, 0x2E, "i32.load16_s")                                                          \
    X(I32_LOAD16_U, 0x2F, "i32.load16_u")                                                          \
    X(I64_LOAD8_S, 0x30, "i64.load8_s")                                                            \
    X(I64_LOAD8_U, 0x31, "i64.load8_u")                                                            \
    X(I64_LOAD16_S, 0x32, "i64.load16_s")                                                          \
    X(I64_LOAD16_U, 0x33, "i64.load16_u")                                                          \
    X(I64_LOAD32_S, 0x34, "i64.load32_s")                                                          \
    X(I64_LOAD32_U, 0x35, "i64.load32_u")                                                          \
    X(I32_STORE, 0x36, "i32.store")                                                                \
    X(I64_STORE, 0x37, "i64.store")                                                                \
    X(F32_STORE, 0x38, "f32.store")                                                                \
    X(F64_STORE, 0x39, "f64.store")                                                                \
    X(I32_STORE8, 0x3A, "i32.store8")                                                              \
    X(I32_STORE16, 0x3B, "i32.store16")                                                            \
    X(I64_STORE8, 0x3C, "i64.store8")                                                              \
    X(I64_STORE16, 0x3D, "i64.store16")                                                            \
    X(I64_STORE32, 0x3E, "i64.store32")                                                            \
    X(MEMORY_SIZE, 0x3F, "memory.size")                                                            \
    X(MEMORY_GROW, 0x40, "memory.grow")                                                            \
    /* constants */                                                                                \
    X(I32_CONST, 0x41, "i32.const")                                                                \
    X(I64_CONST, 0x42, "i64.const")                                                                \
    X(F32_CONST, 0x43, "f32.const")                                                                \
    X(F64_CONST, 0x44, "f64.const")                                                                \
    /* i32 comparison */                                                                           \
    X(I32_EQZ, 0x45, "i32.eqz")                                                                    \
    X(I32_EQ, 0x46, "i32.eq")                                                                      \
    X(I32_NE, 0x47, "i32.ne")                                                                      \
    X(I32_LT_S, 0x48, "i32.lt_s")                                                                  \
    X(I32_LT_U, 0x49, "i32.lt_u")                                                                  \
    X(I32_GT_S, 0x4A, "i32.gt_s")                                                                  \
    X(I32_GT_U, 0x4B, "i32.gt_u")                                                                  \
    X(I32_LE_S, 0x4C, "i32.le_s")                                                                  \
    X(I32_LE_U, 0x4D, "i32.le_u")                                                                  \
    X(I32_GE_S, 0x4E, "i32.ge_s")                                                                  \
    X(I32_GE_U, 0x4F, "i32.ge_u")                                                                  \
    /* i64 comparison */                                                                           \
    X(I64_EQZ, 0x50, "i64.eqz")                                                                    \
    X(I64_EQ, 0x51, "i64.eq")                                                                      \
    X(I64_NE, 0x52, "i64.ne")                                                                      \
    X(I64_LT_S, 0x53, "i64.lt_s")                                                                  \
    X(I64_LT_U, 0x54, "i64.lt_u")                                                                  \
    X(I64_GT_S, 0x55, "i64.gt_s")                                                                  \
    X(I64_GT_U, 0x56, "i64.gt_u")                                                                  \
    X(I64_LE_S, 0x57, "i64.le_s")                                                                  \
    X(I64_LE_U, 0x58, "i64.le_u")                                                                  \
    X(I64_GE_S, 0x59, "i64.ge_s")                                                                  \
    X(I64_GE_U, 0x5A, "i64.ge_u")                                                                  \
    /* f32 comparison */                                                                           \
    X(F32_EQ, 0x5B, "f32.eq")                                                                      \
    X(F32_NE, 0x5C, "f32.ne")                                                                      \
    X(F32_LT, 0x5D, "f32.lt")                                                                      \
    X(F32_GT, 0x5E, "f32.gt")                                                                      \
    X(F32_LE, 0x5F, "f32.le")                                                                      \
    X(F32_GE, 0x60, "f32.ge")                                                                      \
    /* f64 comparison */                                                                           \
    X(F64_EQ, 0x61, "f64.eq")                                                                      \
    X(F64_NE, 0x62, "f64.ne")                                                                      \
    X(F64_LT, 0x63, "f64.lt")                                                                      \
    X(F64_GT, 0x64, "f64.gt")                                                                      \
    X(F64_LE, 0x65, "f64.le")                                                                      \
    X(F64_GE, 0x66, "f64.ge")                                                                      \
    /* i32 arithmetic */                                                                           \
    X(I32_CLZ, 0x67, "i32.clz")                                                                    \
    X(I32_CTZ, 0x68, "i32.ctz")                                                                    \
    X(I32_POPCNT, 0x69, "i32.popcnt")                                                              \
    X(I32_ADD, 0x6A, "i32.add")                                                                    \
    X(I32_SUB, 0x6B, "i32.sub")                                                                    \
    X(I32_MUL, 0x6C, "i32.mul")                                                                    \
    X(I32_DIV_S, 0x6D, "i32.div_s")                                                                \
    X(I32_DIV_U, 0x6E, "i32.div_u")                                                                \
    X(I32_REM_S, 0x6F, "i32.rem_s")                                                                \
    X(I32_REM_U, 0x70, "i32.rem_u")                                                                \
    X(I32_AND, 0x71, "i32.and")                                                                    \
    X(I32_OR, 0x72, "i32.or")                                                                      \
    X(I32_XOR, 0x73, "i32.xor")                                                                    \
    X(I32_SHL, 0x74, "i32.shl")                                                                    \
    X(I32_SHR_S, 0x75, "i32.shr_s")                                                                \
    X(I32_SHR_U, 0x76, "i32.shr_u")                                                                \
    X(I32_ROTL, 0x77, "i32.rotl")                                                                  \
    X(I32_ROTR, 0x78, "i32.rotr")                                                                  \
    /* i64 arithmetic */                                                                           \
    X(I64_CLZ, 0x79, "i64.clz")                                                                    \
    X(I64_CTZ, 0x7A, "i64.ctz")                                                                    \
    X(I64_POPCNT, 0x7B, "i64.popcnt")                                                              \
    X(I64_ADD, 0x7C, "i64.add")                                                                    \
    X(I64_SUB, 0x7D, "i64.sub")                                                                    \
    X(I64_MUL, 0x7E, "i64.mul")                                                                    \
    X(I64_DIV_S, 0x7F, "i64.div_s")                                                                \
    X(I64_DIV_U, 0x80, "i64.div_u")                                                                \
    X(I64_REM_S, 0x81, "i64.rem_s")                                                                \
    X(I64_REM_U, 0x82, "i64.rem_u")                                                                \
    X(I64_AND, 0x83, "i64.and")                                                                    \
    X(I64_OR, 0x84, "i64.or")                                                                      \
    X(I64_XOR, 0x85, "i64.xor")                                                                    \
    X(I64_SHL, 0x86, "i64.shl")                                                                    \
    X(I64_SHR_S, 0x87, "i64.shr_s")                                                                \
    X(I64_SHR_U, 0x88, "i64.shr_u")                                                                \
    X(I64_ROTL, 0x89, "i64.rotl")                                                                  \
    X(I64_ROTR, 0x8A, "i64.rotr")                                                                  \
    /* f32 arithmetic */                                                                           \
    X(F32_ABS, 0x8B, "f32.abs")                                                                    \
    X(F32_NEG, 0x8C, "f32.neg")                                                                    \
    X(F32_CEIL, 0x8D, "f32.ceil")                                                                  \
    X(F32_FLOOR, 0x8E, "f32.floor")                                                                \
    X(F32_TRUNC, 0x8F, "f32.trunc")                                                                \
    X(F32_NEAREST, 0x90, "f32.nearest")                                                            \
    X(F32_SQRT, 0x91, "f32.sqrt")                                                                  \
    X(F32_ADD, 0x92, "f32.add")                                                                    \
    X(F32_SUB, 0x93, "f32.sub")                                                                    \
    X(F32_MUL, 0x94, "f32.mul")                                                                    \
    X(F32_DIV, 0x95, "f32.div")                                                                    \
    X(F32_MIN, 0x96, "f32.min")                                                                    \
    X(F32_MAX, 0x97, "f32.max")                                                                    \
    X(F32_COPYSIGN, 0x98, "f32.copysign")                                                          \
    /* f64 arithmetic */                                                                           \
    X(F64_ABS, 0x99, "f64.abs")                                                                    \
    X(F64_NEG, 0x9A, "f64.neg")                                                                    \
    X(F64_CEIL, 0x9B, "f64.ceil")                                                                  \
    X(F64_FLOOR, 0x9C, "f64.floor")                                                                \
    X(F64_TRUNC, 0x9D, "f64.trunc")                                                                \
    X(F64_NEAREST, 0x9E, "f64.nearest")                                                            \
    X(F64_SQRT, 0x9F, "f64.sqrt")                                                                  \
    X(F64_ADD, 0xA0, "f64.add")                                                                    \
    X(F64_SUB, 0xA1, "f64.sub")                                                                    \
    X(F64_MUL, 0xA2, "f64.mul")                                                                    \
    X(F64_DIV, 0xA3, "f64.div")                                                                    \
    X(F64_MIN, 0xA4, "f64.min")                                                                    \
    X(F64_MAX, 0xA5, "f64.max")                                                                    \
    X(F64_COPYSIGN, 0xA6, "f64.copysign")                                                          \
    /* conversions */                                                                              \
    X(I32_WRAP_I64, 0xA7, "i32.wrap_i64")                                                          \
    X(I32_TRUNC_F32_S, 0xA8, "i32.trunc_f32_s")                                                    \
    X(I32_TRUNC_F32_U, 0xA9, "i32.trunc_f32_u")                                                    \
    X(I32_TRUNC_F64_S, 0xAA, "i32.trunc_f64_s")                                                    \
    X(I32_TRUNC_F64_U, 0xAB, "i32.trunc_f64_u")                                                    \
    X(I64_EXTEND_I32_S, 0xAC, "i64.extend_i32_s")                                                  \
    X(I64_EXTEND_I32_U, 0xAD, "i64.extend_i32_u")                                                  \
    X(I64_TRUNC_F32_S, 0xAE, "i64.trunc_f32_s")                                                    \
    X(I64_TRUNC_F32_U, 0xAF, "i64.trunc_f32_u")                                                    \
    X(I64_TRUNC_F64_S, 0xB0, "i64.trunc_f64_s")                                                    \
    X(I64_TRUNC_F64_U, 0xB1, "i64.trunc_f64_u")                                                    \
    X(F32_CONVERT_I32_S, 0xB2, "f32.convert_i32_s")                                                \
    X(F32_CONVERT_I32_U, 0xB3, "f32.convert_i32_u")                                                \
    X(F32_CONVERT_I64_S, 0xB4, "f32.convert_i64_s")                                                \
    X(F32_CONVERT_I64_U, 0xB5, "f32.convert_i64_u")                                                \
    X(F32_DEMOTE_F64, 0xB6, "f32.demote_f64")                                                      \
    X(F64_CONVERT_I32_S, 0xB7, "f64.convert_i32_s")                                                \
    X(F64_CONVERT_I32_U, 0xB8, "f64.convert_i32_u")                                                \
    X(F64_CONVERT_I64_S, 0xB9, "f64.convert_i64_s")                                                \
    X(F64_CONVERT_I64_U, 0xBA, "f64.convert_i64_u")                                                \
    X(F64_PROMOTE_F32, 0xBB, "f64.promote_f32")                                                    \
    X(I32_REINTERPRET_F32, 0xBC, "i32.reinterpret_f32")                                            \
    X(I64_REINTERPRET_F64, 0xBD, "i64.reinterpret_f64")                                            \
    X(F32_REINTERPRET_I32, 0xBE, "f32.reinterpret_i32")                                            \
    X(F64_REINTERPRET_I64, 0xBF, "f64.reinterpret_i64")                                            \
    /* sign extension */                                                                           \
    X(I32_EXTEND8_S, 0xC0, "i32.extend8_s")                                                        \
    X(I32_EXTEND16_S, 0xC1, "i32.extend16_s")                                                      \
    X(I64_EXTEND8_S, 0xC2, "i64.extend8_s")                                                        \
    X(I64_EXTEND16_S, 0xC3, "i64.extend16_s")                                                      \
    X(I64_EXTEND32_S, 0xC4, "i64.extend32_s")                                                      \
    /* reference types */                                                                          \
    X(REF_NULL, 0xD0, "ref.null")                                                                  \
    X(REF_IS_NULL, 0xD1, "ref.is_null")                                                            \
    X(REF_FUNC, 0xD2, "ref.func")

typedef enum {
#define X(ident, byte, text) ST_WASM_OP_##ident = byte,
    ST_WASM_OPCODES(X)
#undef X
} ST_wasm_op_t;

// Prefix byte for the extended opcode space the sub opcode follows as a u32 LEB128
#define ST_WASM_PREFIX_FC 0xFC

// Opcodes behind the 0xFC prefix: saturating float->int bulk memory and table ops
#define ST_WASM_FC_OPCODES(X)                                                                      \
    X(I32_TRUNC_SAT_F32_S, 0, "i32.trunc_sat_f32_s")                                               \
    X(I32_TRUNC_SAT_F32_U, 1, "i32.trunc_sat_f32_u")                                               \
    X(I32_TRUNC_SAT_F64_S, 2, "i32.trunc_sat_f64_s")                                               \
    X(I32_TRUNC_SAT_F64_U, 3, "i32.trunc_sat_f64_u")                                               \
    X(I64_TRUNC_SAT_F32_S, 4, "i64.trunc_sat_f32_s")                                               \
    X(I64_TRUNC_SAT_F32_U, 5, "i64.trunc_sat_f32_u")                                               \
    X(I64_TRUNC_SAT_F64_S, 6, "i64.trunc_sat_f64_s")                                               \
    X(I64_TRUNC_SAT_F64_U, 7, "i64.trunc_sat_f64_u")                                               \
    X(MEMORY_INIT, 8, "memory.init")                                                               \
    X(DATA_DROP, 9, "data.drop")                                                                   \
    X(MEMORY_COPY, 10, "memory.copy")                                                              \
    X(MEMORY_FILL, 11, "memory.fill")                                                              \
    X(TABLE_INIT, 12, "table.init")                                                                \
    X(ELEM_DROP, 13, "elem.drop")                                                                  \
    X(TABLE_COPY, 14, "table.copy")                                                                \
    X(TABLE_GROW, 15, "table.grow")                                                                \
    X(TABLE_SIZE, 16, "table.size")                                                                \
    X(TABLE_FILL, 17, "table.fill")

typedef enum {
#define X(ident, sub, text) ST_WASM_FC_##ident = sub,
    ST_WASM_FC_OPCODES(X)
#undef X
} ST_wasm_fc_op_t;

// @note: mnemonic of a single byte opcode / 0xFC sub opcode in the text format, or NULL if the
// byte is not a known opcode
const char *ST_wasm_op_name(u8 op);
const char *ST_wasm_fc_op_name(u32 sub);

typedef struct {
    u8 *items;
    u32 count, capacity;
} ST_wasm_buf_t;

void ST_wasm_buf_free(ST_wasm_buf_t *b);
void ST_wasm_buf_u8(ST_wasm_buf_t *b, u8 v);
void ST_wasm_buf_bytes(ST_wasm_buf_t *b, const void *data, u32 n);
void ST_wasm_buf_append(ST_wasm_buf_t *b, const ST_wasm_buf_t *other);

// LEB128: unsigned for sizes/indices, signed for i32.const/i64.const (and block types)
void ST_wasm_buf_u32(ST_wasm_buf_t *b, u32 v);
void ST_wasm_buf_u64(ST_wasm_buf_t *b, u64 v);
void ST_wasm_buf_s32(ST_wasm_buf_t *b, i32 v);
void ST_wasm_buf_s64(ST_wasm_buf_t *b, i64 v);

// Fixed width little endian floats (f32.const / f64.const immediates)
void ST_wasm_buf_f32(ST_wasm_buf_t *b, f32 v);
void ST_wasm_buf_f64(ST_wasm_buf_t *b, f64 v);

// 'name': vec(byte) with a u32 length prefix. Used for import/export/custom section names
void ST_wasm_buf_name(ST_wasm_buf_t *b, const char *s, u32 len);

// Instruction helpers. These only append bytes; they do not validate stack effects
void ST_wasm_op(ST_wasm_buf_t *b, ST_wasm_op_t op);
void ST_wasm_op_idx(ST_wasm_buf_t *b, ST_wasm_op_t op, u32 idx);    // local.get, br, call, ...
void ST_wasm_op_fc(ST_wasm_buf_t *b, ST_wasm_fc_op_t sub);          // 0xFC prefixed
void ST_wasm_op_i32(ST_wasm_buf_t *b, i32 v);                       // i32.const
void ST_wasm_op_i64(ST_wasm_buf_t *b, i64 v);                       // i64.const
void ST_wasm_op_f32(ST_wasm_buf_t *b, f32 v);                       // f32.const
void ST_wasm_op_f64(ST_wasm_buf_t *b, f64 v);                       // f64.const
void ST_wasm_op_mem(ST_wasm_buf_t *b, ST_wasm_op_t op, u32 align_log2, u32 offset); // load/store
void ST_wasm_op_block(ST_wasm_buf_t *b, ST_wasm_op_t op, u8 blocktype); // block / loop / if
void ST_wasm_op_call_indirect(ST_wasm_buf_t *b, u32 type_idx, u32 table_idx);
void ST_wasm_op_br_table(ST_wasm_buf_t *b, const u32 *labels, u32 n, u32 dflt);

typedef struct {
    u8 *params;
    u32 n_params;
    u8 *results;
    u32 n_results;
} ST_wasm_functype_t;

typedef struct {
    char *module;
    char *name;
    u32 type_idx;
} ST_wasm_import_t;

typedef struct {
    u32 type_idx;
    ST_wasm_buf_t body; // locals vector + expression, *without* the leading size
    char *name;         // for the name section, may be NULL
} ST_wasm_func_t;

typedef struct {
    char *name;
    u8 kind; // ST_wasm_extkind_t
    u32 idx;
} ST_wasm_export_t;

typedef struct {
    u8 type; // ST_wasm_valtype_t
    b8 is_mutable;
    i64 init; // constant initializer, encoded as an i32.const / i64.const expression
} ST_wasm_global_t;

typedef struct {
    u32 offset;
    ST_wasm_buf_t bytes;
} ST_wasm_data_t;

typedef struct {
    u32 offset; // table index of the first element
    u32 *funcs;
    u32 count;
} ST_wasm_elem_t;

typedef struct {
    ST_wasm_functype_t *types;
    u32 n_types;
    ST_wasm_import_t *imports; // function imports only; they occupy the first function indices
    u32 n_imports;
    ST_wasm_func_t *funcs;
    u32 n_funcs;
    ST_wasm_export_t *exports;
    u32 n_exports;
    ST_wasm_global_t *globals;
    u32 n_globals;
    ST_wasm_data_t *datas;
    u32 n_datas;
    ST_wasm_elem_t *elems;
    u32 n_elems;

    b8 has_table;
    u32 table_min;
    b8 has_memory;
    u32 mem_min, mem_max; // in pages, mem_max == 0 means "no maximum"
    b8 has_start;
    u32 start_func;
    b8 emit_names; // write the 'name' custom section
} ST_wasm_module_t;

void ST_wasm_module_init(ST_wasm_module_t *m);
void ST_wasm_module_free(ST_wasm_module_t *m);

// All of the 'add' functions return the index of the new entry in its own index space
u32 ST_wasm_add_type(ST_wasm_module_t *m, const u8 *params, u32 n_params, const u8 *results,
                     u32 n_results);

// Imports must be added before the first defined function because they come first in the
// function index space
u32 ST_wasm_add_import_func(ST_wasm_module_t *m, const char *module, const char *name,
                            u32 type_idx);

u32 ST_wasm_add_func(ST_wasm_module_t *m, u32 type_idx, const u8 *locals, u32 n_locals,
                     const ST_wasm_buf_t *code, const char *debug_name);

u32 ST_wasm_add_global(ST_wasm_module_t *m, u8 valtype, b8 is_mutable, i64 init);
void ST_wasm_add_export(ST_wasm_module_t *m, const char *name, ST_wasm_extkind_t kind, u32 idx);
void ST_wasm_set_memory(ST_wasm_module_t *m, u32 min_pages, u32 max_pages);
void ST_wasm_set_table(ST_wasm_module_t *m, u32 min_entries);
void ST_wasm_add_elem(ST_wasm_module_t *m, u32 table_offset, const u32 *funcs, u32 count);
void ST_wasm_add_data(ST_wasm_module_t *m, u32 offset, const void *bytes, u32 len);
void ST_wasm_set_start(ST_wasm_module_t *m, u32 func_idx);

void ST_wasm_module_encode(ST_wasm_module_t *m, ST_wasm_buf_t *out);

typedef struct {
    u32 stack_size;     // bytes of shadow stack, default 1 MiB
    u32 extra_pages;    // heap pages after the stack so the module can allocate, default 16
    b8 wasi;            // '_start' uses wasi_snapshot_preview1 (proc_exit/args_*), default 1
    b8 export_memory;   // export linear memory as "memory", default 1
    b8 export_table;    // export the indirect call table as "__indirect_function_table", default 1
    b8 export_pub_fns;  // export every 'pub' function under its own name, default 1
    b8 names;           // write the name section, default 1
} ST_wasm_options_t;

ST_wasm_options_t ST_wasm_default_options(void);

// @note: lowers the whole IR module and writes a '.wasm' binary to 'out'
b8 ST_wasm_generate_ex(FILE *out, ST_ir_module_t *m, const ST_wasm_options_t *opt, b8 emit_entry);
b8 ST_wasm_generate(FILE *out, ST_ir_module_t *m, ST_string_t src, ST_string_t file,
                    b8 emit_entry, b8 debug_info);

#endif
