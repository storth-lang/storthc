#ifndef ST_SEMANTIC_H
#define ST_SEMANTIC_H

#include "../utils/st_diagnostic.h"
#include "../utils/st_ht.h"
#include "../utils/st_srcmap.h"
#include "./st_ast.h"
#include "./st_types.h"
#include "./comptime/st_comptime.h"

#define ST_SEMA_MAX_ERRORS 20

typedef enum {
    ST_SYM_VAR,
    ST_SYM_FN,
    ST_SYM_TYPE,
    ST_SYM_CONST,
    ST_SYM_EXTERN_VAR,
    ST_SYM_GLOBAL,
    ST_SYM_MODULE,
    ST_SYM_USING,
} ST_sym_kind_t;

typedef struct {
    ST_sym_kind_t kind;
    ST_string_t name;
    ST_decl_t *decl;
    ST_ty_t *t;
    u32 line, col;
    ST_ht_t *generic_bindings;
    ST_string_t template_name;
    b8 is_const; // for ST_SYM_VAR: declared with '::'
    b8 has_lit_len;  // for ST_SYM_VAR: a slice initialised from a '[a, b, c]' literal
    u32 lit_len;     // ...and that literal's element count, usable by '...xs' spreads
    ST_tyexprs_t *generic_constraints;
    ST_expr_t *const_init; // local '::' constant's initializer, for const eval
    void *using_base;
} ST_sym_t;

typedef struct {
    ST_decl_t *tmpl;
    ST_ht_t *bindings;
    b8 has_pack;
    u32 n_pack_args;
    b8 has_bound_str;
    ST_string_t bound_str_param;
    ST_string_t bound_str_value;
} ST_pending_standin_t;

typedef struct {
    ST_pending_standin_t *items;
    u32 count, capacity;
} ST_pending_standins_t;

typedef struct {
    ST_string_t name;
    ST_diag_loc_t locs[16];
    u32 n_locs;
} ST_standin_fail_t;

typedef struct {
    ST_standin_fail_t **items;
    u32 count, capacity;
} ST_standin_fails_t;

typedef struct ST_scope_t ST_scope_t;

typedef struct ST_exp_ctx_t ST_exp_ctx_t;
struct ST_exp_ctx_t {
    ST_ht_t *outer_bindings;
    b8 outer_stamp;
    ST_string_t user_file;
    ST_exp_ctx_t *parent;
};

struct ST_scope_t {
    ST_ht_t table;
    ST_scope_t *parent;
};

typedef struct {
    ST_arena_t *arena;
    ST_diag_t diag;
    ST_srcmap_t *srcs;
    ST_ht_t globals;
    ST_ht_t types;
    ST_scope_t *scope;
    ST_ht_t *labels;
    ST_ty_ctx_t tys;
    ST_tys_t *cur_rets;
    ST_decl_t *cur_fn_decl;
    u32 in_standin;
    u32 n_standins;
    ST_pending_standins_t pending_standins;
    u32 n_pending_done;
    ST_strings_t standin_done;
    ST_standin_fails_t standin_fails;
    ST_ty_t *type_info_ty;
    ST_ty_t *member_info_ty;
    ST_program_t *prog;
    ST_ht_t templates;
    ST_ht_t instantiations;
    ST_ht_t fn_instantiations;
    ST_ht_t inst_info;
    ST_ht_t overloads;
    ST_ht_t trait_witnesses;
    ST_ht_t *generic_bindings;

    ST_decls_t expansions;
    u32 n_expansions;
    ST_exp_ctx_t *exp_ctx;

    b8 stamp_tyexprs;
    u32 n_fn_instances;
    ST_strings_t pending_where_params;
    ST_strings_t pending_where_syms;
    u32 n_witness_aliases; // see ST_type_call's 'where' handling

    b8 has_pack;
    ST_string_t cur_pack_name;
    u32 cur_pack_count;

    b8 has_bound_str;
    ST_string_t cur_bound_str_param;
    ST_string_t cur_bound_str_value;

    b8 hit_comp_error;

    // Set from ST_sema_opts_t: the program is a library, 'main' is not special.
    b8 no_entry;

    u32 expr_depth;
    ST_stmts_t pending_comptime_blocks;

    ST_ct_vm_t *ct_vm;
    b8 ct_vm_busy;
} ST_sema_t;

typedef struct {
    // @note: Do not require an entry point. 'main' is neither demanded, wrapped
    // (void main -> i32 main) nor checked, so a program may have no 'main' at all
    // (wasm modules, object files used as libraries). A 'main' that does exist is
    // then just an ordinary function.
    b8 no_entry;
} ST_sema_opts_t;

b8 ST_sema_run_ex(ST_arena_t *arena, ST_program_t *prog, ST_string_t src, ST_string_t file,
                  ST_srcmap_t *srcs, ST_sema_t *out, const ST_sema_opts_t *opts);
// Same as ST_sema_run_ex with default options (an entry point is required).
b8 ST_sema_run(ST_arena_t *arena, ST_program_t *prog, ST_string_t src, ST_string_t file,
               ST_srcmap_t *srcs, ST_sema_t *out);

// @note: ST_const_eval evaluates 'e' as a compile-time integer constant
// (int/char/bool literals, named '::' constants, enum/enum_flag variants,
// unary/binary integer ops, and sizeof/alignof). Returns 0 if 'e' cannot be
// folded to a constant at compile time.
b8 ST_const_eval(ST_sema_t *se, ST_expr_t *e, i64 *out);
ST_expr_t *ST_const_struct_lit_of(ST_sema_t *se, ST_expr_t *e);

// @note: looks up the symbol for exactly this decl, not just any symbol sharing
// its name
ST_sym_t *ST_sym_for_decl(ST_sema_t *se, ST_decl_t *d);

#endif
