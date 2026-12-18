#ifndef ST_AST_H
#define ST_AST_H

#include "../utils/st_arena.h"
#include "../utils/st_helper.h"
#include "../utils/st_string.h"
#include "st_lexer.h"

typedef struct ST_ty_t ST_ty_t;

typedef struct ST_tyexpr_t ST_tyexpr_t;
typedef struct ST_expr_t ST_expr_t;
typedef struct ST_stmt_t ST_stmt_t;
typedef struct ST_decl_t ST_decl_t;

typedef struct {
    ST_expr_t **items;
    u32 count, capacity;
} ST_exprs_t;
typedef struct {
    ST_tyexpr_t **items;
    u32 count, capacity;
} ST_tyexprs_t;
typedef struct {
    ST_stmt_t **items;
    u32 count, capacity;
} ST_stmts_t;
typedef struct {
    ST_decl_t **items;
    u32 count, capacity;
} ST_decls_t;

typedef enum {
    ST_TE_NAME,
    ST_TE_PTR,
    ST_TE_ARRAY,
    ST_TE_FN,
    ST_TE_TYPEOF,
    ST_TE_GENERIC_INST,
} ST_tyexpr_kind_t;

typedef struct {
    ST_string_t name;
    ST_tyexpr_t *te;
    u32 line, col;
} ST_row_field_t;

typedef struct {
    ST_row_field_t *items;
    u32 count, capacity;
} ST_row_fields_t;

struct ST_tyexpr_t {
    ST_tyexpr_kind_t kind;
    u32 line, col;
    ST_string_t name;
    ST_string_t module_alias;
    ST_tyexpr_t *inner;
    ST_expr_t *count_expr;
    b8 is_dynamic;
    ST_tyexprs_t fn_params;
    ST_tyexprs_t fn_rets;
    b8 fn_is_variadic;
    b8 fn_has_any_pack;
    b8 fn_is_noreturn;
    b8 fn_is_closure;
    b8 fn_closure_ref;
    b8 is_generic_param;
    b8 is_body;
    b8 is_negeated_constraint;
    ST_tyexprs_t generic_constraints; // '$T(A | B)'
    ST_row_fields_t row_fields;
    b8 has_row;
    b8 row_open;
    b8 row_is_union;
    ST_tyexprs_t generic_args;
    ST_expr_t *typeof_operand;
    ST_ty_t *resolved;
    b8 pinned;
};

typedef enum {
    ST_EX_INT,
    ST_EX_FLOAT,
    ST_EX_STR,
    ST_EX_CHAR,
    ST_EX_BOOL,
    ST_EX_NULL,
    ST_EX_IDENT,
    ST_EX_UNARY,
    ST_EX_BINARY,
    ST_EX_CALL,
    ST_EX_FIELD,
    ST_EX_INDEX,
    ST_EX_CAST,
    ST_EX_STRUCT_LIT,
    ST_EX_ARRAY_NEW,
    ST_EX_SIZEOF,
    ST_EX_TYPEOF,
    ST_EX_TYPEINFO,
    ST_EX_KIND,
    ST_EX_CSTR,
    ST_EX_FIELDS,
    ST_EX_COMP_ERROR,
    ST_EX_ASM,
    ST_EX_STR_FROM_RAW,
    ST_EX_PACK_FOLD,
    ST_EX_TRAIT_IMPL,
    ST_EX_CODE_LOC,
    ST_EX_COUNT,
} ST_expr_kind_t;

typedef struct {
    ST_string_t name;
    ST_expr_t *value;
    u32 line, col;
} ST_field_init_t;

typedef struct {
    ST_field_init_t *items;
    u32 count, capacity;
} ST_field_inits_t;

typedef struct {
    ST_string_t name;
    ST_expr_t *value;
    b8 is_pack_spread;
} ST_arg_t;

typedef struct {
    ST_arg_t *items;
    u32 count, capacity;
} ST_args_t;

struct ST_expr_t {
    ST_expr_kind_t kind;
    ST_ty_t *ty;
    u32 line, col;
    // set by the module pass when 'Mod.name' was rewritten to the bare/mangled 'name':
    // it must resolve to the module-level symbol, never to a local or witness method
    // that happens to share the name
    b8 from_module;
    b8 is_generic_param;
    union {
        i64 ival;
        f64 fval;
        ST_string_t sval;
        ST_string_t name;
        struct {
            ST_string_t op;
            ST_expr_t *operand;
            ST_string_t ovl_fn; // mangled 'op_neg' function visible here, if any
            b8 implicit_recv;
        } unary;
        struct {
            ST_string_t op;
            ST_expr_t *l, *r;
            ST_string_t ovl_fn;  // mangled 'op_add'/'op_eq'/... function visible here, if any
            ST_string_t ovl_fn2; // same for the derived fallback (op_eq/op_lt)
        } bin;
        struct {
            ST_expr_t *callee;
            ST_args_t args;
        } call;
        struct {
            ST_expr_t *base;
            ST_string_t name;
            ST_string_t ufcs_name; // mangled name of a free function called 'name', if one is visible
            b8 implicit_payload;
            b8 tag_only;
        } field;
        struct {
            ST_expr_t *base;
            ST_expr_t *index;
            ST_string_t ovl_fn; // mangled 'op_index' function visible here, if any
        } index;
        struct {
            ST_expr_t *operand;
            ST_tyexpr_t *to;
        } cast;
        struct {
            ST_string_t type_name;
            ST_tyexprs_t generic_args;
            ST_field_inits_t inits;
            b8 is_bracket_lit;
            b8 synth_variant;
            ST_strings_t generic_impl_methods;
            ST_strings_t generic_impl_names;
        } struct_lit;
        struct {
            ST_tyexpr_t *te;
        } array_new;
        struct {
            ST_tyexpr_t *te;
            ST_expr_t *operand;
            b8 is_align;
            b8 as_value;
        } tyop;
        struct {
            ST_exprs_t args; // '#comp_error(a, b, c)'
        } comp_error;
        struct {
            ST_token_t *tokens;
            u32 n_tokens;
        } asm_; // '#asm { .. }' used as an expression, e.g. 'return #asm { .. };'
        struct {
            ST_expr_t *ptr;
            ST_expr_t *len;
        } str_from_raw; // 'str_from_raw(ptr, len)'
        struct {
            ST_string_t pack_name;
            ST_string_t op;
        } pack_fold; // '(args OP ...)'
        struct {
            ST_string_t trait_name;
            ST_tyexprs_t trait_args;
            ST_stmts_t body;
        } trait_impl;
    };
};

typedef enum {
    ST_ST_EXPR,
    ST_ST_DECL,
    ST_ST_ASSIGN,
    ST_ST_MULTI_BIND,
    ST_ST_IF,
    ST_ST_SWITCH,
    ST_ST_WHILE,
    ST_ST_FOR_RANGE,
    ST_ST_FOR_ARRAY,
    ST_ST_RETURN,
    ST_ST_BLOCK,
    ST_ST_EXPANSION,
    ST_ST_SPLICE,
    ST_ST_DEFER,
    ST_ST_BREAK,
    ST_ST_CONTINUE,
    ST_ST_LABEL,
    ST_ST_GODOWN,
    ST_ST_ASM,
    ST_ST_COMPTIME_BLOCK,
    ST_ST_PACK_EXPAND,
    ST_ST_NESTED_FN,
    ST_ST_COUNT,
} ST_stmt_kind_t;

typedef struct {
    ST_exprs_t values;
    ST_stmts_t body;
    u32 line, col;
} ST_case_t;

typedef struct {
    ST_case_t *items;
    u32 count, capacity;
} ST_cases_t;

struct ST_stmt_t {
    ST_stmt_kind_t kind;
    u32 line, col;
    union {
        ST_expr_t *expr;
        struct {
            ST_string_t name;
            ST_tyexpr_t *te;
            ST_expr_t *init;
            b8 is_static;
            b8 is_const;
            b8 is_comptime; // 'name :: #comptime expr;'
        } decl;
        struct {
            ST_expr_t *lhs;
            ST_string_t op;
            ST_expr_t *rhs;
            ST_string_t ovl_fn; // for 'a += b': the mangled 'op_add' function, if any
        } assign;
        struct {
            ST_string_t *names;
            u32 n_names;
            ST_exprs_t values;
            b8 declare;
        } multi;
        struct {
            ST_expr_t *cond;
            ST_stmts_t then_body;
            ST_stmt_t *else_stmt;
            b8 is_comptime; // leading token was '#if', not 'if'
        } if_;
        struct {
            ST_expr_t *cond;
            ST_cases_t cases;
            b8 is_comptime; // same '#if { case ... }' form, comptime-pruned
            b8 exhaustive;
        } switch_;
        struct {
            ST_expr_t *cond;
            ST_stmts_t body;
        } while_;
        struct {
            ST_string_t iter;
            ST_expr_t *lo, *hi;
            ST_tyexpr_t *iter_te;
            b8 inclusive;
            b8 is_comptime; // '#for'
            ST_stmts_t body;
        } for_range;
        struct {
            ST_string_t iter;
            ST_string_t spec_iter; // optional second binding, len==0 if unused (see '#for' parsing)
            ST_expr_t *target;
            b8 is_comptime; // '#for ch[, spec]: string_expr'
            b8 deref_iter;
            b8 ref_iter;
            ST_stmts_t body;
        } for_array;
        struct {
            ST_exprs_t values;
        } ret;
        struct {
            ST_token_t *tokens;
            u32 n_tokens;
        } asm_;
        ST_stmts_t block;
        ST_stmt_t *defer_stmt;
        ST_decl_t *nested_fn; // payload for ST_ST_NESTED_FN
        ST_string_t label;
    };
};

typedef enum {
    ST_DE_STRUCT,
    ST_DE_ENUM,
    ST_DE_TAG_UNION,
    ST_DE_CONST,
    ST_DE_TYPE_ALIAS,
    ST_DE_EXTERN_FN,
    ST_DE_EXTERN_VAR,
    ST_DE_GLOBAL,
    ST_DE_FN,
    ST_DE_IMPORT,
    ST_DE_TRAIT,
    ST_DE_COUNT,
} ST_decl_kind_t;

typedef enum {
    ST_PACK_DEFAULT,
    ST_PACK_C,
    ST_PACK_PACKED,
} ST_packing_t;

typedef struct {
    ST_string_t name;
    ST_tyexpr_t *te;
    ST_decl_t *anon;
    u32 line, col;
} ST_field_spec_t;

typedef struct {
    ST_field_spec_t *items;
    u32 count, capacity;
} ST_field_specs_t;

typedef struct {
    ST_string_t name;
    ST_expr_t *value; // explicit '= expr' initializer, if any (parsed, unevaluated)
    ST_tyexpr_t *payload;
    u32 line, col;
    i64 computed;    // resolved constant value, filled in by semantic analysis
    b8 has_computed; // whether 'computed' has been filled in yet
} ST_variant_spec_t;

typedef struct {
    ST_variant_spec_t *items;
    u32 count, capacity;
} ST_variant_specs_t;

typedef struct {
    ST_string_t name;
    ST_tyexpr_t *te;
    ST_expr_t *def;
    u32 line, col;
    b8 is_pack;  // 'name: any...'
    b8 is_const; // 'name :: T' caller's argument must be a compile-time constant
    b8 is_type_param;
} ST_param_t;

typedef struct {
    ST_param_t *items;
    u32 count, capacity;
} ST_params_t;

typedef struct {
    ST_string_t witness_name;
    ST_string_t trait_name;
    ST_tyexprs_t trait_args;
    u32 line, col;
} ST_where_clause_t;

typedef struct {
    ST_where_clause_t *items;
    u32 count, capacity;
} ST_where_clauses_t;

typedef struct {
    ST_params_t params;
    ST_tyexprs_t rets;
    b8 has_ret_ann;
    b8 is_variadic;   // raw C-ABI '...' (extern only)
    b8 has_any_pack;  // trailing 'name: any...' (non-extern; collected into an array)
    b8 has_generic_pack; // trailing 'name: $T...' (comptime; one synthetic param per call-site arg)
    b8 is_comptime;   // trailing '#comptime'
    b8 is_noreturn;
    ST_strings_t generics;
    ST_where_clauses_t wheres;
} ST_fn_sig_t;

typedef struct {
    ST_string_t name;
    ST_fn_sig_t sig;
    u32 line, col;
} ST_trait_method_t;

typedef struct {
    ST_trait_method_t *items;
    u32 count, capacity;
} ST_trait_methods_t;

// One entry of a capture list: 'fn(..) |x, &y| { .. }'. 'x' is copied into the closure when it is
// written, '&y' is captured by reference so the body can modify the original.
typedef struct {
    ST_string_t name;
    b8 by_ref;
    u32 line, col;
    ST_expr_t *src; // the identifier naming the captured variable, in the enclosing scope, or for an
                    // 'name: type = value' capture (is_init) the value expression
    b8 is_init;         // 'name: type = value': a value written in the list, not an existing variable
    ST_tyexpr_t *te;    // its declared type, NULL to take the type of the value
} ST_capture_t;

typedef struct {
    ST_capture_t *items;
    u32 count, capacity;
} ST_captures_t;

struct ST_decl_t {
    ST_decl_kind_t kind;
    ST_string_t name;
    ST_string_t display_name;
    ST_string_t file;
    b8 is_pub;
    u32 line, col;
    void *sema_sym;
    union {
        struct {
            ST_packing_t packing;
            b8 is_union; // 'struct Foo #union { .. }': C union layout, all fields at offset 0
            ST_field_specs_t fields;
            ST_strings_t generics;
            ST_string_t closure_fn; // set on the environment struct synthesized for a capturing
                                    // lambda: the name of the hoisted fn it is the first arg of
            b8 closure_ref;
            b8 closure_erased;
        } struct_;
        struct {
            b8 is_flag;
            ST_tyexpr_t *ty;
            ST_variant_specs_t variants;
        } enum_;
        struct {
            ST_variant_specs_t variants;
            ST_strings_t generics;
        } tag_union;
        struct {
            ST_tyexpr_t *te; // optional explicit type: 'NAME : type : expr;' (NULL if 'NAME :: expr;')
            ST_expr_t *value;
            b8 is_comptime; // 'NAME :: #comptime expr;'
        } const_;
        struct {
            ST_tyexpr_t *te; // 'using NAME = <type expr>;'
        } type_alias;
        struct {
            ST_fn_sig_t sig;
        } extern_fn;
        struct {
            ST_tyexpr_t *te;
        } extern_var;
        struct {
            ST_tyexpr_t *te;
            ST_expr_t *init;
        } global_;
        struct {
            ST_fn_sig_t sig;
            ST_stmts_t body;
            b8 is_prototype;
            b8 had_pack;         // true if this decl came from a '$T...' pack instantiation
            ST_string_t pack_name; // the pack param's original declared name, e.g. 'args'
            u32 pack_count;       // how many real args landed in the pack at this call site
            b8 has_bound_str;      // a plain 'string' param whose value was compile-time-known
            ST_string_t bound_str_param; // that param's declared name, e.g. 'fmt'
            ST_string_t bound_str_value; // the literal value bound at this call site
            b8 has_call_site;
            b8 is_method;
            b8 is_lambda; // anonymous 'fn(..) { .. }' expression, hoisted to a top-level fn by the parser
            b8 closure_glue;
            b8 lambda_done; // semantic analysis already turned this capturing lambda into a closure
            ST_captures_t caps; // capture list of a lambda or nested fn: 'fn(..) |x, &y| { .. }'
            ST_tyexpr_t *self_te;
            ST_strings_t where_static_params;
            ST_strings_t where_static_syms;
            ST_string_t call_file;
            u32 call_line, call_col;
            u32 decl_block_id; // >0 for a nested 'fn' declared inside another function's
            // body: the id of the exact block (ST_parser_t.next_block_id)
            // it was written in. Used to scope its visibility and to
            // find its same-block siblings (ST_declare_block_siblings).
            // 0 for an ordinary top-level function.
        } fn;
        struct {
            ST_string_t module_name; // directory name under modules/
            ST_string_t alias;       // namespace bound to (defaults to module_name)
        } import_;
        struct {
            ST_strings_t generics;
            ST_string_t self_alias;
            ST_trait_methods_t methods;
            ST_tyexpr_t *self_ty;
        } trait_;
    };
};

typedef struct {
    ST_decls_t decls;
    ST_string_t file;
} ST_program_t;

static inline b8 ST_expr_is_slice_range(ST_expr_t *ix) {
    return ix && ix->kind == ST_EX_BINARY && ST_string_eq_cstr(ix->bin.op, "..");
}

static inline b8 ST_expr_is_open_end(ST_expr_t *hi) {
    return hi && hi->kind == ST_EX_IDENT && ST_string_eq_cstr(hi->name, "..");
}

ST_expr_t *ST_expr_new(ST_arena_t *a, ST_expr_kind_t kind, u32 line, u32 col);
ST_stmt_t *ST_stmt_new(ST_arena_t *a, ST_stmt_kind_t kind, u32 line, u32 col);
ST_decl_t *ST_decl_new(ST_arena_t *a, ST_decl_kind_t kind, u32 line, u32 col);
ST_tyexpr_t *ST_tyexpr_new(ST_arena_t *a, ST_tyexpr_kind_t kind, u32 line, u32 col);

void ST_propagate_struct_generics(ST_arena_t *arena, ST_decls_t *decls);

void ST_dump_program(FILE *out, ST_program_t *prog);
void ST_dump_decl(FILE *out, ST_decl_t *d, u32 depth);
void ST_dump_stmt(FILE *out, ST_stmt_t *s, u32 depth);
void ST_dump_expr(FILE *out, ST_expr_t *e, u32 depth);
void ST_dump_tyexpr(FILE *out, ST_tyexpr_t *te);

#define ST_FN_UNFINISHED_LAMBDA(d) \
    ((d)->kind == ST_DE_FN && (d)->fn.caps.count && !(d)->fn.lambda_done)


// ---- operator overloading names ----
// 'fn operator +(a: V, b: V) -> V' is an ordinary function called "op_add" (a member of an
// impl block becomes 'V__op_add' as any method does).
static inline b8 ST_op_text_is(ST_string_t op, u32 n, const char *s) {
    u32 k = 0;
    while (s[k])
        k++;
    if (n != k)
        return 0;
    for (u32 i = 0; i < n; i++)
        if (op.data[i] != (u8)s[i])
            return 0;
    return 1;
}

// Name for an operator token, `n_params` counting a member's 'self'. NULL when it isn't overloadable.
static inline const char *ST_operator_name(ST_string_t op, u32 n_params) {
    u32 n = op.len;
    if (ST_op_text_is(op, n, "-") && n_params == 1) return "op_neg";
    if (ST_op_text_is(op, n, "+")) return "op_add";
    if (ST_op_text_is(op, n, "-")) return "op_sub";
    if (ST_op_text_is(op, n, "*")) return "op_mul";
    if (ST_op_text_is(op, n, "/")) return "op_div";
    if (ST_op_text_is(op, n, "%")) return "op_mod";
    if (ST_op_text_is(op, n, "&")) return "op_and";
    if (ST_op_text_is(op, n, "|")) return "op_or";
    if (ST_op_text_is(op, n, "^")) return "op_xor";
    if (ST_op_text_is(op, n, "<<")) return "op_shl";
    if (ST_op_text_is(op, n, ">>")) return "op_shr";
    if (ST_op_text_is(op, n, "==")) return "op_eq";
    if (ST_op_text_is(op, n, "!=")) return "op_ne";
    if (ST_op_text_is(op, n, "<")) return "op_lt";
    if (ST_op_text_is(op, n, "<=")) return "op_le";
    if (ST_op_text_is(op, n, ">")) return "op_gt";
    if (ST_op_text_is(op, n, ">=")) return "op_ge";
    if (ST_op_text_is(op, n, "!")) return "op_not";
    if (ST_op_text_is(op, n, "~")) return "op_bitnot";
    if (ST_op_text_is(op, n, "[]")) return "op_index";
    return NULL;
}

// Binary operator (or compound assignment, '+=' -> '+') -> its function name.
static inline const char *ST_op_fn_name(ST_string_t op) {
    u32 n = op.len;
    b8 cmp = n == 2 && op.data[1] == '=' &&
             (op.data[0] == '=' || op.data[0] == '!' || op.data[0] == '<' || op.data[0] == '>');
    if (!cmp && n >= 2 && op.data[n - 1] == '=')
        n--;
    ST_string_t stripped = {.data = op.data, .len = n};
    if (n == 1 && (op.data[0] == '!' || op.data[0] == '~'))
        return NULL;
    return ST_operator_name(stripped, 2);
}

// When `op_ne/op_le/op_gt/op_ge` isn't defined: derive it from op_eq / op_lt.
static inline const char *ST_op_fn_fallback(ST_string_t op) {
    if (ST_op_text_is(op, op.len, "!=")) return "op_eq";
    if (ST_op_text_is(op, op.len, "<=") || ST_op_text_is(op, op.len, ">") ||
        ST_op_text_is(op, op.len, ">="))
        return "op_lt";
    return NULL;
}

#endif
