#ifndef ST_TYPES_H
#define ST_TYPES_H

#include "../utils/st_ht.h"
#include "../utils/st_types.h"
#include "st_ast.h"

typedef enum {
    ST_TY_VOID,
    ST_TY_BOOL,
    ST_TY_CHAR,
    ST_TY_STRING,
    ST_TY_ANY,
    ST_TY_INT,
    ST_TY_FLOAT,
    ST_TY_UNTYPED_INT,
    ST_TY_UNTYPED_FLOAT,
    ST_TY_PTR,
    ST_TY_ARRAY,
    ST_TY_DYN_ARRAY,
    ST_TY_SLICE,
    ST_TY_STRUCT,
    ST_TY_ENUM,
    ST_TY_TAG_UNION,
    ST_TY_FN,
    ST_TY_TYPEID,
    ST_TY_VALUE, // value argument of a parametrized type: inner = its type, count = value
    ST_TY_COUNT,
} ST_ty_kind_t;

typedef enum {
    ST_TY_STATE_NONE,
    ST_TY_STATE_COMPUTING,
    ST_TY_STATE_DONE,
} ST_ty_state_t;

typedef struct {
    ST_string_t name;
    ST_ty_t *ty;
    u32 offset;
    b8 is_using;
} ST_ty_field_t;

typedef struct {
    ST_ty_field_t *items;
    u32 count, capacity;
} ST_ty_fields_t;
typedef struct {
    ST_ty_t **items;
    u32 count, capacity;
} ST_tys_t;

struct ST_ty_t {
    ST_ty_kind_t kind;
    u32 align, size;
    u32 width;
    b8 is_signed;
    ST_ty_t *inner;
    u64 count;
    ST_decl_t *decl;
    ST_ty_fields_t fields;
    ST_tys_t params, rets;
    ST_tys_t variant_tys; // tag unions: payload type per variant (NULL for none), for debug info
    b8 is_variadic;
    b8 has_any_pack;
    b8 is_noreturn;
    ST_ty_state_t state;
    b8 is_trait_witness;
    b8 is_erased_witness;
    ST_decl_t *trait_decl;
    b8 is_standin;
    b8 standin_open;
    ST_tyexpr_t *standin_row;
};

typedef struct {
    ST_arena_t *arena;
    ST_ty_t *prim[ST_TY_COUNT];
    ST_ty_t *untyped_int;
    ST_ty_t *untyped_float;
    ST_ty_t *null_ptr;
    ST_ty_t *typeid_ty;
    ST_ty_t *code_loc_ty;
    ST_ht_t interned, decl_type;
} ST_ty_ctx_t;

void ST_ty_ctx_init(ST_ty_ctx_t *ctx, ST_arena_t *arena);

ST_ty_t *ST_ty_prim(ST_ty_ctx_t *ctx, ST_type_t t);
ST_ty_t *ST_ty_prim_named(ST_ty_ctx_t *ctx, ST_type_t t, ST_string_t name);
ST_ty_t *ST_ty_ptr(ST_ty_ctx_t *ctx, ST_ty_t *inner);
ST_ty_t *ST_ty_array(ST_ty_ctx_t *ctx, ST_ty_t *inner, u64 count);
ST_ty_t *ST_ty_dyn_array(ST_ty_ctx_t *ctx, ST_ty_t *inner);
ST_ty_t *ST_ty_slice(ST_ty_ctx_t *ctx, ST_ty_t *inner);
ST_ty_t *ST_ty_value(ST_ty_ctx_t *ctx, ST_ty_t *of, i64 value);
ST_ty_t *ST_ty_fn_new(ST_ty_ctx_t *ctx);
ST_ty_t *ST_ty_code_loc(ST_ty_ctx_t *ctx);
ST_ty_t *ST_ty_for_decls(ST_ty_ctx_t *ctx, ST_decl_t *d);

b8 ST_ty_equal(ST_ty_t *a, ST_ty_t *b);
b8 ST_ty_is_int(ST_ty_t *a);
b8 ST_ty_is_float(ST_ty_t *a);
b8 ST_ty_is_numeric(ST_ty_t *a);
b8 ST_ty_is_untyped(ST_ty_t *a);

const char *ST_ty_cstr(ST_arena_t *a, ST_ty_t *t);

const char *ST_ty_mangle(ST_arena_t *a, ST_ty_t *t);
ST_string_t ST_ty_mangle_instance_name(ST_arena_t *a, ST_string_t base, ST_tys_t *args);

#endif
