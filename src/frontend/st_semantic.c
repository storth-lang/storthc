#include <stdarg.h>

#include "st_semantic.h"
#include "st_ast.h"
#include "st_lexer.h"
#include "st_parser.h"
#include "comptime/st_comptime.h"
#include "comptime/st_comptime_compile.h"
#include "st_types.h"

static const char *ST_builtin_fns[] = {"typeof"};
static ST_tys_t ST_builtin_rets;

#define ST_MAX_FN_INSTANCE 1024

static void ST_diag_switch_file(ST_sema_t *se, ST_string_t file, ST_string_t *save_file,
                                ST_string_t *save_src) {
    *save_file = se->diag.file;
    *save_src = se->diag.src;
    if (!file.len)
        return;
    se->diag.file = file;
    if (se->srcs)
        se->diag.src = ST_srcmap_get(se->srcs, file);
}

static void ST_diag_restore_file(ST_sema_t *se, ST_string_t save_file, ST_string_t save_src) {
    se->diag.file = save_file;
    se->diag.src = save_src;
}

static void ST_diag_note_in_file(ST_sema_t *se, ST_string_t file, u32 line, u32 col,
                                 const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    ST_string_t save_file, save_src;
    ST_diag_switch_file(se, file, &save_file, &save_src);
    ST_diag_note(&se->diag, line, col, "%s", buf);
    ST_diag_restore_file(se, save_file, save_src);
}

static void ST_diag_error_in_file(ST_sema_t *se, ST_string_t file, u32 line, u32 col,
                                  const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    ST_string_t save_file, save_src;
    ST_diag_switch_file(se, file, &save_file, &save_src);
    ST_diag_error(&se->diag, line, col, "%s", buf);
    ST_diag_restore_file(se, save_file, save_src);
}

static ST_string_t ST_sym_file(ST_sym_t *sym) {
    return sym && sym->decl ? sym->decl->file : (ST_string_t){0};
}

static ST_ht_generic_t ST_name_key(ST_string_t name) {
    return (ST_ht_generic_t){.tag = name.data, .size = name.len};
}

static void ST_sym_insert(ST_sema_t *se, ST_ht_t *ht, ST_sym_t *sym) {
    ST_ht_generic_t *key = ST_arena_push(se->arena, sizeof(*key));
    key->tag = sym->name.data;
    key->size = sym->name.len;
    ST_ht_set(ht, key, (ST_ht_generic_t){.tag = sym, .size = sizeof(*sym)});
}

static ST_sym_t *ST_sym_find_in(ST_ht_t *ht, ST_string_t name) {
    return (ST_sym_t *)ST_ht_get(ht, ST_name_key(name)).tag;
}

static ST_sym_t *ST_sym_find(ST_sema_t *se, ST_string_t name) {
    for (ST_scope_t *s = se->scope; s; s = s->parent) {
        ST_sym_t *sym = ST_sym_find_in(&s->table, name);
        if (sym)
            return sym;
    }
    ST_sym_t *sym =  ST_sym_find_in(&se->globals, name);
    if (sym)
	return sym;

    return ST_sym_find_in(&se->types, name);
}

// @note: like ST_sym_find, but for an identifier the module pass produced from 'Mod.name'.
// Such a name was written with an explicit module qualifier, so locals, nested functions
// and trait-witness methods in scope must not capture it (e.g. 'Os.close(fd)' inside the
// witness method 'close').
static ST_sym_t *ST_sym_find_expr(ST_sema_t *se, ST_expr_t *e) {
    if (e->from_module) {
        ST_sym_t *sym = ST_sym_find_in(&se->globals, e->name);
        if (sym)
            return sym;
        sym = ST_sym_find_in(&se->types, e->name);
        if (sym)
            return sym;
    }
    return ST_sym_find(se, e->name);
}

static ST_sym_t *ST_sym_new(ST_sema_t *se, ST_sym_kind_t kind, ST_string_t name, ST_decl_t *decl,
                            ST_ty_t *t, u32 line, u32 col) {
    ST_sym_t *sym = ST_arena_push_zeroed(se->arena, sizeof(*sym));
    sym->kind = kind;
    sym->name = name;
    sym->decl = decl;
    sym->t = t;
    sym->line = line;
    sym->col = col;
    return sym;
}

typedef struct {
    ST_sym_t **items;
    u32 count, capacity;
} ST_syms_t;

static void ST_overload_register(ST_sema_t *se, ST_string_t name, ST_sym_t *sym) {
    ST_ht_generic_t key = ST_name_key(name);
    ST_syms_t *list = (ST_syms_t *)ST_ht_get(&se->overloads, key).tag;
    if (!list) {
        list = ST_arena_push_zeroed(se->arena, sizeof(*list));
        ST_ht_generic_t *hk = ST_arena_push(se->arena, sizeof(*hk));
        hk->tag = name.data;
        hk->size = name.len;
        ST_ht_set(&se->overloads, hk, (ST_ht_generic_t){.tag = list, .size = 0});
    }
    ST_da_append_arena(se->arena, list, sym);
}

static ST_syms_t *ST_overload_find(ST_sema_t *se, ST_string_t name) {
    return (ST_syms_t *)ST_ht_get(&se->overloads, ST_name_key(name)).tag;
}

// @note: the various prog->decls passes (ST_sema_types, ST_sema_check,
// ST_sema_default_types) each need 'the symbol for exactly this decl', not
// just 'a symbol with this name'
ST_sym_t *ST_sym_for_decl(ST_sema_t *se, ST_decl_t *d) {
    ST_unused(se);
    return (ST_sym_t *)d->sema_sym;
}

static void ST_scope_push(ST_sema_t *se) {
    ST_scope_t *s = ST_arena_push_zeroed(se->arena, sizeof(*s));
    ST_ht_init(se->arena, &s->table, 8);
    s->parent = se->scope;
    se->scope = s;
}

static void ST_scope_pop(ST_sema_t *se) {
    se->scope = se->scope->parent;
}

static const char *ST_sym_kind_str(ST_sym_kind_t kind) {
    switch (kind) {
        case ST_SYM_VAR:
        return "variable";
        case ST_SYM_FN:
        return "function";
        case ST_SYM_TYPE:
        return "type";
        case ST_SYM_CONST:
        return "constant";
        case ST_SYM_EXTERN_VAR:
        return "extern variable";
        case ST_SYM_GLOBAL:
        return "global variable";
        case ST_SYM_MODULE:
        return "module";
    }
    return "symbol";
}

static ST_string_t ST_decl_display_name(ST_decl_t *d) {
    return d->display_name.len ? d->display_name : d->name;
}

static ST_string_t ST_sym_display_name(ST_sym_t *sym) {
    return sym->template_name.len ? sym->template_name : sym->name;
}

static b8 ST_name_is_ignored(ST_string_t name) {
    return name.len && name.data[0] == '_';
}

static void ST_declare_local_ex(ST_sema_t *se, ST_string_t name, ST_ty_t *t, u32 line, u32 col,
                                b8 is_const, ST_expr_t *const_init) {
    b8 ignored = ST_name_is_ignored(name);
    if (!ignored) {
        ST_sym_t *prev = ST_sym_find_in(&se->scope->table, name);
        if (prev) {
            ST_diag_error(&se->diag, line, col,
                          "redeclaration of '" ST_sv_fmt "' in the same scope", ST_sv_args(name));
            ST_diag_note(&se->diag, prev->line, prev->col, "previous declaration is here");
            return;
        }
    }
    ST_sym_t *sym = ST_sym_new(se, ST_SYM_VAR, name, NULL, t, line, col);
    sym->is_const = is_const;
    sym->const_init = is_const ? const_init : NULL;
    ST_sym_insert(se, &se->scope->table, sym);
}

static void ST_declare_local(ST_sema_t *se, ST_string_t name, ST_ty_t *t, u32 line, u32 col) {
    ST_declare_local_ex(se, name, t, line, col, 0, NULL);
}

static const char *ST_tstr(ST_sema_t *se, ST_ty_t *t) {
    return ST_ty_cstr(se->arena, t);
}

static ST_ty_t *ST_prim_by_name(ST_sema_t *se, ST_string_t name) {
    ST_forrange(
                0, ST_TYPE_COUNT) if (ST_string_eq_cstr(name, ST_type_names[i])) return se->tys.prim[i];
    return NULL;
}

static b8 ST_ty_is_bool(ST_ty_t *t) {
    return t && t->kind == ST_TY_BOOL;
}
static b8 ST_ty_is_ptr(ST_ty_t *t) {
    return t && t->kind == ST_TY_PTR;
}
static b8 ST_ty_is_layout(ST_ty_t *t) {
    return t && (t->kind == ST_TY_STRUCT || t->kind == ST_TY_TAG_UNION);
}

static ST_ty_t *ST_ty_defaulted(ST_sema_t *se, ST_ty_t *t) {
    if (!t)
        return NULL;
    if (t->kind == ST_TY_UNTYPED_INT)
        return se->tys.prim[ST_ti32];
    if (t->kind == ST_TY_UNTYPED_FLOAT)
        return se->tys.prim[ST_tf32];
    return t;
}

static b8 ST_ty_is_any(ST_sema_t *se, ST_ty_t *t) {
    return t && t == se->tys.prim[ST_tany];
}

static void ST_box_any(ST_sema_t *se, ST_expr_t **slot, ST_ty_t *to);
static b8 ST_closure_coerces(ST_sema_t *se, ST_ty_t *from, ST_ty_t *to);
static ST_ty_t *ST_closure_erased_ty(ST_sema_t *se, ST_ty_t *sig, b8 is_ref, u32 line, u32 col);

static b8 ST_ty_coerces(ST_sema_t *se, ST_ty_t *from, ST_ty_t *to) {
    if (!from || !to)
        return 1;
    if (from == to)
        return 1;
    if (ST_ty_is_any(se, to))
        return 1;
    if (to->is_erased_witness && from->is_trait_witness && !from->is_erased_witness &&
        from->trait_decl == to->trait_decl && from->fields.count == to->fields.count)
        return 1;
    if (from->kind == ST_TY_UNTYPED_INT && to->kind == ST_TY_INT)
        return 1;
    if (from->kind == ST_TY_UNTYPED_INT && to->kind == ST_TY_ENUM)
        return 1;
    if (from->kind == ST_TY_UNTYPED_FLOAT && to->kind == ST_TY_FLOAT)
        return 1;
    if (from->kind == ST_TY_PTR && to->kind == ST_TY_PTR &&
        (from->inner->kind == ST_TY_VOID || to->inner->kind == ST_TY_VOID))
        return 1;
    if (from->kind == ST_TY_ARRAY && to->kind == ST_TY_DYN_ARRAY && from->inner == to->inner)
        return 1;
    if (from->kind == ST_TY_ARRAY && to->kind == ST_TY_SLICE && from->inner == to->inner)
        return 1;
    if (from->kind == ST_TY_DYN_ARRAY && to->kind == ST_TY_SLICE && from->inner == to->inner)
        return 1;
    if (ST_closure_coerces(se, from, to))
        return 1;
    if (from->kind == ST_TY_FN && to->kind == ST_TY_FN)
        return ST_ty_equal(from, to);
    if (from->kind == ST_TY_PTR && to->kind == ST_TY_PTR && from->inner->kind == ST_TY_FN &&
        to->inner->kind == ST_TY_FN)
        return ST_ty_equal(from->inner, to->inner);
    return 0;
}

// Call-argument-only coercion: '*[N]T' and '*[..]T' are accepted where '*[]T' is expected. The
// lowering of a call builds a temporary {ptr, len} slice header viewing the array and passes the
// address of that header, so this must not be used for contexts the lowering does not handle.
static b8 ST_ty_arg_coerces(ST_sema_t *se, ST_ty_t *from, ST_ty_t *to) {
    if (ST_ty_coerces(se, from, to))
        return 1;
    if (from && to && from->kind == ST_TY_PTR && to->kind == ST_TY_PTR && from->inner &&
        to->inner && to->inner->kind == ST_TY_SLICE &&
        (from->inner->kind == ST_TY_ARRAY || from->inner->kind == ST_TY_DYN_ARRAY) &&
        from->inner->inner == to->inner->inner)
        return 1;
    return 0;
}

static void ST_retype_untyped(ST_expr_t *e, ST_ty_t *to) {
    if (!e || !e->ty)
        return;
    if (e->ty->kind != ST_TY_UNTYPED_INT && e->ty->kind != ST_TY_UNTYPED_FLOAT)
        return;
    e->ty = to;
    if (e->kind == ST_EX_UNARY) {
        ST_retype_untyped(e->unary.operand, to);
    } else if (e->kind == ST_EX_BINARY) {
        ST_retype_untyped(e->bin.l, to);
        ST_retype_untyped(e->bin.r, to);
    }
}

static ST_ty_t *ST_ty_num_unify(ST_sema_t *se, ST_ty_t *a, ST_ty_t *b) {
    if (a->kind == ST_TY_ENUM && ST_ty_is_numeric(b))
        return b;
    if (b->kind == ST_TY_ENUM && ST_ty_is_numeric(a))
        return a;
    if (a->kind == ST_TY_ENUM && b->kind == ST_TY_ENUM)
        return a == b ? a : NULL;
    if (!ST_ty_is_numeric(a) || !ST_ty_is_numeric(b))
        return NULL;
    if (a == b)
        return a;
    if (a->kind == ST_TY_UNTYPED_INT)
        return b;
    if (b->kind == ST_TY_UNTYPED_INT)
        return a;
    if (a->kind == ST_TY_UNTYPED_FLOAT && b->kind == ST_TY_FLOAT)
        return b;
    if (b->kind == ST_TY_UNTYPED_FLOAT && a->kind == ST_TY_FLOAT)
        return a;
    ST_unused(se);
    return NULL;
}

static b8 ST_ty_is_int_like(ST_ty_t *t) {
    return ST_ty_is_int(t) || (t && t->kind == ST_TY_ENUM);
}

static ST_ty_t *ST_type_expr(ST_sema_t *se, ST_expr_t *e);
static ST_expr_t *ST_dot_field(ST_expr_t *e);
static b8 ST_variant_declares_payload(ST_variant_spec_t *v);
static b8 ST_global_init_is_const(ST_sema_t *se, ST_ty_t *ty, ST_expr_t *v);
static b8 ST_tyexpr_generics_bound(ST_tyexpr_t *te, ST_ht_t *bindings);
static b8 ST_ctor_normalize(ST_sema_t *se, ST_expr_t *e, b8 allow_bare, ST_ty_t *expect);
static b8 ST_lit_takes_expected(ST_sema_t *se, ST_expr_t *e, ST_ty_t *expect);
static b8 ST_is_infer_ctor(ST_expr_t *e);
static void ST_enum_expect_walk(ST_sema_t *se, ST_expr_t *e, ST_ty_t *expect);
static b8 ST_ct_eval_expr(ST_sema_t *se, ST_expr_t *e, ST_ct_val_t *out, b8 report_errors);
static ST_ct_vm_t *ST_ct_vm_acquire(ST_sema_t *se);
static void ST_ct_vm_release(ST_sema_t *se, ST_ct_vm_t *vm);
static b8 ST_variant_has_payload(ST_sema_t *se, ST_variant_spec_t *v);
static ST_tyexpr_t *ST_expr_to_tyexpr(ST_sema_t *se, ST_expr_t *e);
static ST_ty_t *ST_resolve_tyexpr(ST_sema_t *se, ST_tyexpr_t *te);
static void ST_complete_ty(ST_sema_t *se, ST_ty_t *t);
static void ST_ast_substitute_expr(ST_sema_t *se, ST_expr_t *e, ST_string_t target,
                                   ST_expr_t *replacement); // used by ST_type_expr's
// ST_EX_PACK_FOLD case, defined later in this file
static void ST_ast_substitute_stmt(ST_sema_t *se, ST_stmt_t *s, ST_string_t target,
                                   ST_expr_t *replacement); // used by ST_instantiate_fn_ex's
// 'where' clause witness substitution, defined later in this file
static void ST_build_fn_ty(ST_sema_t *se, ST_sym_t *sym, ST_fn_sig_t *sig);
static void ST_erase_witness(ST_sema_t *se, ST_expr_t **slot, ST_ty_t *to);

typedef struct {
    ST_expr_t **slot;
    ST_ty_t *ty;
} ST_pending_default_erase_t;

typedef struct {
    ST_pending_default_erase_t *items;
    u32 count, capacity;
} ST_pending_default_erases_t;

static ST_pending_default_erases_t ST_pending_default_erases;
static ST_ty_t *ST_type_struct_lit(ST_sema_t *se, ST_expr_t *e, ST_ty_t *expect);

b8 ST_const_eval(ST_sema_t *se, ST_expr_t *e, i64 *out);

static void ST_check_const_param(ST_sema_t *se, ST_param_t *param, ST_arg_t *arg) {
    if (!param->is_const || !arg || !arg->value)
        return;
    if (arg->value->kind == ST_EX_STR)
        return;
    i64 dummy;
    if (!ST_const_eval(se, arg->value, &dummy))
        ST_diag_error(&se->diag, arg->value->line, arg->value->col,
                      "argument '" ST_sv_fmt "' must be a compile-time constant (parameter is declared '"
                      ST_sv_fmt " :: T')",
                      ST_sv_args(param->name), ST_sv_args(param->name));
}

static b8 ST_const_eval_bin(ST_sema_t *se, ST_expr_t *e, i64 *out) {
    i64 l, r;
    if (!ST_const_eval(se, e->bin.l, &l))
        return 0;
    if (!ST_const_eval(se, e->bin.r, &r))
        return 0;
    ST_string_t op = e->bin.op;
    if (ST_string_eq_cstr(op, "+")) {
        *out = l + r;
        return 1;
    }
    if (ST_string_eq_cstr(op, "-")) {
        *out = l - r;
        return 1;
    }
    if (ST_string_eq_cstr(op, "*")) {
        *out = l * r;
        return 1;
    }
    if (ST_string_eq_cstr(op, "/")) {
        if (!r)
            return 0;
        *out = l / r;
        return 1;
    }
    if (ST_string_eq_cstr(op, "%")) {
        if (!r)
            return 0;
        *out = l % r;
        return 1;
    }
    if (ST_string_eq_cstr(op, "<<")) {
        *out = (i64)((u64)l << (u64)r);
        return 1;
    }
    if (ST_string_eq_cstr(op, ">>")) {
        *out = l >> r;
        return 1;
    }
    if (ST_string_eq_cstr(op, "&")) {
        *out = l & r;
        return 1;
    }
    if (ST_string_eq_cstr(op, "|")) {
        *out = l | r;
        return 1;
    }
    if (ST_string_eq_cstr(op, "^")) {
        *out = l ^ r;
        return 1;
    }
    return 0;
}

static u32 ST_const_depth = 0;

b8 ST_const_eval(ST_sema_t *se, ST_expr_t *e, i64 *out) {
    if (!e || ST_const_depth > 128)
        return 0;
    switch (e->kind) {
        case ST_EX_INT:
        case ST_EX_CHAR:
        case ST_EX_BOOL:
        *out = e->ival;
        return 1;
        case ST_EX_NULL:
        *out = 0;
        return 1;
        case ST_EX_IDENT: {
            ST_sym_t *sym = ST_sym_find(se, e->name);
            if (sym && sym->kind == ST_SYM_VAR && sym->is_const && sym->const_init) {
                ST_const_depth++;
                b8 ok = ST_const_eval(se, sym->const_init, out);
                ST_const_depth--;
                return ok;
            }
            if (!sym || sym->kind != ST_SYM_CONST || !sym->decl)
                return 0;
            ST_const_depth++;
            b8 ok = ST_const_eval(se, sym->decl->const_.value, out);
            ST_const_depth--;
            return ok;
        }
        case ST_EX_UNARY: {
            i64 v;
            if (!ST_const_eval(se, e->unary.operand, &v))
                return 0;
            if (ST_string_eq_cstr(e->unary.op, "-")) {
                *out = -v;
                return 1;
            }
            if (ST_string_eq_cstr(e->unary.op, "~")) {
                *out = ~v;
                return 1;
            }
            if (ST_string_eq_cstr(e->unary.op, "!")) {
                *out = !v;
                return 1;
            }
            return 0;
        }
        case ST_EX_BINARY:
        return ST_const_eval_bin(se, e, out);
        case ST_EX_CAST:
        return ST_const_eval(se, e->cast.operand, out);
        case ST_EX_SIZEOF: {
            ST_ty_t *t;
            if (e->tyop.te) {
                t = e->tyop.te->resolved ? e->tyop.te->resolved : ST_resolve_tyexpr(se, e->tyop.te);
            } else {
                t = e->tyop.operand ? e->tyop.operand->ty : NULL;
            }
            if (!t)
                return 0;
            ST_complete_ty(se, t);
            *out = e->tyop.is_align ? (i64)t->align : (i64)t->size;
            return 1;
        }
        case ST_EX_FIELD: {
            ST_expr_t *base = e->field.base;
            if (!base || base->kind != ST_EX_IDENT)
                return 0;
            ST_sym_t *sym = ST_sym_find(se, base->name);
            if (!sym || sym->kind != ST_SYM_TYPE || !sym->decl)
                return 0;
            if (sym->decl->kind == ST_DE_ENUM) {
                ST_variant_specs_t *vs = &sym->decl->enum_.variants;
                ST_forrange(0, vs->count) {
                    if (!ST_string_eq(vs->items[i].name, e->field.name))
                        continue;
                    if (!vs->items[i].has_computed)
                        return 0;
                    *out = vs->items[i].computed;
                    return 1;
                }
                return 0;
            }
            if (sym->decl->kind == ST_DE_TAG_UNION) {
                ST_variant_specs_t *vs = &sym->decl->tag_union.variants;
                ST_forrange(0, vs->count) {
                    if (!ST_string_eq(vs->items[i].name, e->field.name))
                        continue;
                    *out = (i64)i;
                    return 1;
                }
                return 0;
            }
            return 0;
        }
        case ST_EX_FLOAT:
        case ST_EX_STR:
        case ST_EX_CALL:
        case ST_EX_INDEX:
        case ST_EX_STRUCT_LIT:
        case ST_EX_ARRAY_NEW:
        case ST_EX_TYPEOF:
        case ST_EX_TYPEINFO:
        case ST_EX_KIND:
        case ST_EX_CSTR:
        case ST_EX_FIELDS:
        case ST_EX_COMP_ERROR:
        case ST_EX_ASM:
        case ST_EX_STR_FROM_RAW:
        case ST_EX_PACK_FOLD:
        case ST_EX_CODE_LOC:
        case ST_EX_TRAIT_IMPL:
        return 0;
        case ST_EX_COUNT:
        ST_assert(0);
        break;
    }
    return 0;
}

typedef struct {
    ST_decl_t *tmpl;
    ST_tys_t args;
} ST_inst_info_t;

static ST_inst_info_t *ST_inst_info_find(ST_sema_t *se, ST_ty_t *t) {
    ST_ht_generic_t k = {
        .tag = &t, .size = sizeof(t)
    };
    return (ST_inst_info_t *)ST_ht_get(&se->inst_info, k).tag;
}

static void ST_inst_info_put(ST_sema_t *se, ST_ty_t *t, ST_decl_t *tmpl, ST_tys_t args) {
    ST_inst_info_t *info = ST_arena_push_zeroed(se->arena, sizeof(*info));
    info->tmpl = tmpl;
    info->args = args;
    ST_ty_t **pt = ST_arena_push_zeroed(se->arena, sizeof(*pt));
    *pt = t;
    ST_ht_generic_t *hk = ST_arena_push_zeroed(se->arena, sizeof(*hk));
    hk->tag = pt;
    hk->size = sizeof(*pt);
    ST_ht_set(&se->inst_info, hk, (ST_ht_generic_t){.tag = info, .size = 0});
}

static ST_strings_t *ST_decl_generics(ST_decl_t *d) {
    if (d->kind == ST_DE_STRUCT)
        return &d->struct_.generics;
    if (d->kind == ST_DE_TAG_UNION)
        return &d->tag_union.generics;
    return NULL;
}

static ST_string_t ST_instance_display_name(ST_sema_t *se, ST_string_t name, ST_tys_t args) {
    char buf[512];
    int n = snprintf(buf, sizeof(buf), "%.*s(", (int)name.len, name.data);
    ST_forrange(0, args.count) {
        if (n < (int)sizeof(buf))
            n += snprintf(buf + n, sizeof(buf) - (size_t)n, "%s%s", i ? ", " : "",
                          ST_ty_cstr(se->arena, args.items[i]));
    }
    if (n < (int)sizeof(buf))
        n += snprintf(buf + n, sizeof(buf) - (size_t)n, ")");
    if (n > (int)sizeof(buf))
        n = (int)sizeof(buf);
    u8 *copy = ST_arena_push(se->arena, (u32)n);
    memcpy(copy, buf, (size_t)n);
    return (ST_string_t){.data = copy, .len = (u32)n};
}

static ST_ty_t *ST_instantiate_tag_union(ST_sema_t *se, ST_decl_t *tmpl, ST_tys_t args, u32 line,
                                         u32 col) {
    if (args.count != tmpl->tag_union.generics.count) {
        ST_diag_error(&se->diag, line, col, "'" ST_sv_fmt "' expects %u type argument(s), got %u",
                      ST_sv_args(tmpl->name), tmpl->tag_union.generics.count, args.count);
        return NULL;
    }
    ST_forrange(0, args.count) if (!args.items[i]) return NULL;
    ST_string_t mangled = ST_ty_mangle_instance_name(se->arena, tmpl->name, &args);
    ST_ht_generic_t key = {.tag = mangled.data, .size = mangled.len};
    ST_ht_generic_t existing = ST_ht_get(&se->instantiations, key);
    if (existing.tag)
        return (ST_ty_t *)existing.tag;

    ST_decl_t *id = ST_decl_new(se->arena, ST_DE_TAG_UNION, line, col);
    id->name = mangled;
    id->file = tmpl->file;
    id->is_pub = tmpl->is_pub;
    id->display_name = ST_instance_display_name(se, ST_decl_display_name(tmpl), args);

    ST_ty_t *t = ST_ty_for_decls(&se->tys, id);
    ST_ht_generic_t *hk = ST_arena_push(se->arena, sizeof(*hk));
    hk->tag = mangled.data;
    hk->size = mangled.len;
    ST_ht_set(&se->instantiations, hk, (ST_ht_generic_t){.tag = t, .size = 0});
    if (se->prog)
        ST_da_append_arena(se->arena, &se->prog->decls, id);

    ST_ht_t bindings;
    ST_ht_init(se->arena, &bindings, 8);
    ST_forrange(0, args.count) {
        ST_string_t *pname = tmpl->tag_union.generics.items + i;
        ST_ht_generic_t *bk = ST_arena_push(se->arena, sizeof(*bk));
        bk->tag = pname->data;
        bk->size = pname->len;
        ST_ht_set(&bindings, bk, (ST_ht_generic_t){.tag = args.items[i], .size = 0});
    }

    ST_inst_info_put(se, t, tmpl, args);
    ST_ht_t *save = se->generic_bindings;
    b8 save_s = se->stamp_tyexprs;
    se->generic_bindings = &bindings;
    se->stamp_tyexprs = 0;

    ST_forrange(0, tmpl->tag_union.variants.count) {
        ST_variant_spec_t v = tmpl->tag_union.variants.items[i];
        if (v.payload) {
            ST_ty_t *pt = ST_resolve_tyexpr(se, v.payload);
            ST_tyexpr_t *pin = ST_tyexpr_new(se->arena, ST_TE_NAME, v.payload->line, v.payload->col);
            pin->name = v.payload->name;
            pin->resolved = pt;
            pin->pinned = pt != NULL;
            v.payload = pin;
        }
        ST_da_append_arena(se->arena, &id->tag_union.variants, v);
    }

    ST_complete_ty(se, t);
    se->stamp_tyexprs = save_s;
    se->generic_bindings = save;
    return t;
}

static ST_ty_t *ST_instantiate_struct(ST_sema_t *se, ST_decl_t *tmpl, ST_tys_t args, u32 line,
                                      u32 col) {
    if (args.count != tmpl->struct_.generics.count) {
        ST_diag_error(&se->diag, line, col, "'" ST_sv_fmt "' expects %u type argument(s), got %u",
                      ST_sv_args(tmpl->name), tmpl->struct_.generics.count, args.count);
        return NULL;
    }
    ST_forrange(0, args.count) if (!args.items[i]) return NULL;
    ST_string_t mangled = ST_ty_mangle_instance_name(se->arena, tmpl->name, &args);
    ST_ht_generic_t key = {.tag = mangled.data, .size = mangled.len};
    ST_ht_generic_t existing = ST_ht_get(&se->instantiations, key);
    if (existing.tag)
        return (ST_ty_t *)existing.tag;

    ST_decl_t *id = ST_decl_new(se->arena, ST_DE_STRUCT, line, col);
    id->name = mangled;
    id->file = tmpl->file;
    id->is_pub = tmpl->is_pub;
    id->struct_.packing = tmpl->struct_.packing;
    id->struct_.is_union = tmpl->struct_.is_union;
    id->struct_.fields = tmpl->struct_.fields;
    id->display_name = ST_instance_display_name(se, ST_decl_display_name(tmpl), args);

    ST_ty_t *t = ST_ty_for_decls(&se->tys, id);
    ST_ht_generic_t *hk = ST_arena_push(se->arena, sizeof(*hk));
    hk->tag = mangled.data;
    hk->size = mangled.len;
    ST_ht_set(&se->instantiations, hk, (ST_ht_generic_t){.tag = t, .size = 0});
    if (se->prog)
        ST_da_append_arena(se->arena, &se->prog->decls, id);

    ST_ht_t bindings;
    ST_ht_init(se->arena, &bindings, 8);
    ST_forrange(0, args.count) {
        ST_string_t *pname = tmpl->struct_.generics.items + i;
        ST_ht_generic_t *bk = ST_arena_push(se->arena, sizeof(*bk));
        bk->tag = pname->data;
        bk->size = pname->len;
        ST_ht_set(&bindings, bk, (ST_ht_generic_t){.tag = args.items[i], .size = 0});
    }

    ST_inst_info_put(se, t, tmpl, args);
    ST_ht_t *save = se->generic_bindings;
    b8 save_s = se->stamp_tyexprs;

    se->generic_bindings = &bindings;
    se->stamp_tyexprs = 0;

    ST_complete_ty(se, t);
    se->stamp_tyexprs = save_s;

    se->generic_bindings = save;

    return t;
}

static ST_ty_t *ST_instantiate_generic(ST_sema_t *se, ST_decl_t *tmpl, ST_tys_t args, u32 line,
                                       u32 col) {
    if (tmpl->kind == ST_DE_TAG_UNION)
        return ST_instantiate_tag_union(se, tmpl, args, line, col);
    return ST_instantiate_struct(se, tmpl, args, line, col);
}

static void ST_mark_trait_self_ty(ST_tyexpr_t *te, ST_string_t alias, ST_string_t generic_name) {
    if (!te)
        return;
    if (te->kind == ST_TE_NAME) {
        if (!te->is_generic_param && ST_string_eq(te->name, alias)) {
            te->is_generic_param = 1;
            te->name = generic_name;
        }
        return;
    }
    ST_mark_trait_self_ty(te->inner, alias, generic_name);
    for (u32 i = 0; i < te->fn_params.count; i++)
        ST_mark_trait_self_ty(te->fn_params.items[i], alias, generic_name);
    for (u32 i = 0; i < te->fn_rets.count; i++)
        ST_mark_trait_self_ty(te->fn_rets.items[i], alias, generic_name);
    for (u32 i = 0; i < te->generic_args.count; i++)
        ST_mark_trait_self_ty(te->generic_args.items[i], alias, generic_name);
}

static void ST_normalize_trait_self_alias(ST_decl_t *trait) {
    if (!trait->trait_.self_alias.len || !trait->trait_.generics.count)
        return;
    ST_string_t alias = trait->trait_.self_alias;
    ST_string_t generic_name = trait->trait_.generics.items[0];
    for (u32 i = 0; i < trait->trait_.methods.count; i++) {
        ST_fn_sig_t *sig = &trait->trait_.methods.items[i].sig;
        for (u32 j = 0; j < sig->params.count; j++)
            ST_mark_trait_self_ty(sig->params.items[j].te, alias, generic_name);
        for (u32 j = 0; j < sig->rets.count; j++)
            ST_mark_trait_self_ty(sig->rets.items[j], alias, generic_name);
    }
}

static ST_ty_t *ST_instantiate_trait_witness(ST_sema_t *se, ST_decl_t *trait, ST_tys_t args,
                                             u32 line, u32 col) {
    if (args.count != trait->trait_.generics.count) {
        ST_diag_error(&se->diag, line, col,
                      "trait '" ST_sv_fmt "' expects %u type argument(s), got %u",
                      ST_sv_args(trait->name), trait->trait_.generics.count, args.count);
        return NULL;
    }
    for (u32 k = 0; k < args.count; k++)
        if (!args.items[k])
            return NULL;

    ST_normalize_trait_self_alias(trait);

    ST_string_t mangled = ST_ty_mangle_instance_name(se->arena, trait->name, &args);
    ST_ht_generic_t key = {.tag = mangled.data, .size = mangled.len};
    ST_ht_generic_t existing = ST_ht_get(&se->trait_witnesses, key);
    if (existing.tag)
        return (ST_ty_t *)existing.tag;

    ST_decl_t *id = ST_decl_new(se->arena, ST_DE_STRUCT, line, col);
    id->name = mangled;
    id->file = trait->file;
    id->is_pub = trait->is_pub;
    {
        char buf[512];
        int n = snprintf(buf, sizeof(buf), "%.*s(", (int)trait->name.len, trait->name.data);
        for (u32 k = 0; k < args.count; k++) {
            if (n < (int)sizeof(buf))
                n += snprintf(buf + n, sizeof(buf) - (size_t)n, "%s%s", k ? ", " : "",
                              ST_ty_cstr(se->arena, args.items[k]));
        }
        if (n < (int)sizeof(buf))
            n += snprintf(buf + n, sizeof(buf) - (size_t)n, ")");
        if (n > (int)sizeof(buf))
            n = (int)sizeof(buf);
        u8 *copy = ST_arena_push(se->arena, (u32)n);
        memcpy(copy, buf, (size_t)n);
        id->display_name = (ST_string_t){.data = copy, .len = (u32)n};
    }

    for (u32 k = 0; k < trait->trait_.methods.count; k++) {
        ST_trait_method_t *m = &trait->trait_.methods.items[k];
        ST_tyexpr_t *fnte = ST_tyexpr_new(se->arena, ST_TE_FN, m->line, m->col);
        if (m->sig.generics.count) {
            fnte = ST_tyexpr_new(se->arena, ST_TE_PTR, m->line, m->col);
            fnte->inner = ST_tyexpr_new(se->arena, ST_TE_NAME, m->line, m->col);
            fnte->inner->name = ST_cstr_to_str("void");
        }
        fnte->fn_is_variadic = m->sig.is_variadic;
        fnte->fn_has_any_pack = m->sig.has_any_pack;
        fnte->fn_is_noreturn = m->sig.is_noreturn;
        if (!m->sig.generics.count) {
            for (u32 p = 0; p < m->sig.params.count; p++) {
                ST_param_t *mp = &m->sig.params.items[p];
                ST_tyexpr_t *pte = mp->te;
                if (!pte && mp->def) {
                    ST_ty_t *dt = ST_ty_defaulted(se, ST_type_expr(se, mp->def));
                    if (dt) {
                        pte = ST_tyexpr_new(se->arena, ST_TE_NAME, mp->line, mp->col);
                        pte->name = mp->name;
                        pte->resolved = dt;
                        pte->pinned = 1;
                    }
                }
                ST_da_append_arena(se->arena, &fnte->fn_params, pte);
            }
            for (u32 r = 0; r < m->sig.rets.count; r++)
                ST_da_append_arena(se->arena, &fnte->fn_rets, m->sig.rets.items[r]);
        }

        u32 dup_idx = 0;
        for (u32 j = 0; j < k; j++)
            if (ST_string_eq(trait->trait_.methods.items[j].name, m->name))
                dup_idx++;

        ST_field_spec_t f = {0};
        if (dup_idx == 0) {
            f.name = m->name;
        } else {
            char buf[256];
            int n = snprintf(buf, sizeof(buf), "%.*s$ovl%u", (int)m->name.len, m->name.data,
                             dup_idx);
            u8 *nb = ST_arena_push(se->arena, (u32)n);
            memcpy(nb, buf, (u32)n);
            f.name = (ST_string_t){.data = nb, .len = (u32)n};
        }
        f.te = fnte;
        f.line = m->line;
        f.col = m->col;
        ST_da_append_arena(se->arena, &id->struct_.fields, f);
    }

    if (trait->trait_.self_ty) {
        ST_field_spec_t sf = {0};
        sf.name = ST_cstr_to_str("self");
        sf.te = trait->trait_.self_ty;
        sf.line = trait->trait_.self_ty->line;
        sf.col = trait->trait_.self_ty->col;
        ST_da_append_arena(se->arena, &id->struct_.fields, sf);
    }

    ST_ty_t *t = ST_ty_for_decls(&se->tys, id);
    t->is_trait_witness = 1;
    t->trait_decl = trait;
    ST_ht_generic_t *hk = ST_arena_push(se->arena, sizeof(*hk));
    hk->tag = mangled.data;
    hk->size = mangled.len;
    ST_ht_set(&se->trait_witnesses, hk, (ST_ht_generic_t){.tag = t, .size = 0});
    if (se->prog)
        ST_da_append_arena(se->arena, &se->prog->decls, id);

    ST_ht_t bindings;
    ST_ht_init(se->arena, &bindings, 8);
    for (u32 k = 0; k < args.count; k++) {
        ST_string_t *pname = trait->trait_.generics.items + k;
        ST_ht_generic_t *bk = ST_arena_push(se->arena, sizeof(*bk));
        bk->tag = pname->data;
        bk->size = pname->len;
        ST_ht_set(&bindings, bk, (ST_ht_generic_t){.tag = args.items[k], .size = 0});
    }

    ST_ht_t *save = se->generic_bindings;
    b8 save_s = se->stamp_tyexprs;
    se->generic_bindings = &bindings;
    se->stamp_tyexprs = 0;

    ST_complete_ty(se, t);

    se->stamp_tyexprs = save_s;
    se->generic_bindings = save;

    return t;
}

static i32 ST_trait_method_index(ST_decl_t *trait, ST_string_t name) {
    for (u32 i = 0; i < trait->trait_.methods.count; i++)
        if (ST_string_eq(trait->trait_.methods.items[i].name, name))
            return (i32)i;
    return -1;
}

static i32 ST_trait_method_index_for(ST_decl_t *trait, ST_ty_t *witness_ty, ST_string_t name,
                                     ST_ty_t *cand_ty) {
    i32 first = -1;
    for (u32 i = 0; i < trait->trait_.methods.count; i++) {
        if (!ST_string_eq(trait->trait_.methods.items[i].name, name))
            continue;
        if (first < 0)
            first = (i32)i;
        if (cand_ty && (u32)i < witness_ty->fields.count &&
            ST_ty_equal(cand_ty, witness_ty->fields.items[i].ty))
            return (i32)i;
    }
    return first;
}

// @note: resolves a 'where name : Trait(...)' witness for one call site.
// Checks the *caller's currently active scope* first (innermost block out
// to the enclosing function's params), so an ordinary local shadows a
// same-named global exactly like any other identifier would
static ST_sym_t *ST_find_witness(ST_sema_t *se, ST_string_t name, ST_ty_t *want_ty) {
    for (ST_scope_t *s = se->scope; s; s = s->parent) {
        ST_sym_t *sym = ST_sym_find_in(&s->table, name);
        if (sym && sym->t && ST_ty_equal(sym->t, want_ty))
            return sym;
    }
    ST_syms_t *ovl = ST_overload_find(se, name);
    if (ovl) {
        for (u32 i = 0; i < ovl->count; i++) {
            ST_sym_t *cand = ovl->items[i];
            if ((cand->kind == ST_SYM_GLOBAL || cand->kind == ST_SYM_CONST) && cand->t &&
                ST_ty_equal(cand->t, want_ty))
                return cand;
        }
    }
    ST_sym_t *single = ST_sym_find_in(&se->globals, name);
    if (single && (single->kind == ST_SYM_GLOBAL || single->kind == ST_SYM_CONST) &&
        single->t && ST_ty_equal(single->t, want_ty))
        return single;
    return NULL;
}

static void ST_bind_generic_name(ST_sema_t *se, ST_ht_t *bindings, ST_string_t name, ST_ty_t *ty) {
    ST_ht_generic_t *bk = ST_arena_push(se->arena, sizeof(*bk));
    bk->tag = name.data;
    bk->size = name.len;
    ST_ht_set(bindings, bk, (ST_ht_generic_t){.tag = ty, .size = 0});
}

static ST_ty_t *ST_erased_generic_method_ty(ST_sema_t *se, ST_decl_t *trait,
                                            ST_trait_method_t *m) {
    ST_ht_t bindings;
    ST_ht_init(se->arena, &bindings, 8);
    ST_ty_t *vt = se->tys.prim[ST_tvoid];
    ST_forrange(0, trait->trait_.generics.count)
        ST_bind_generic_name(se, &bindings, trait->trait_.generics.items[i], vt);
    ST_forrange(0, m->sig.generics.count)
        ST_bind_generic_name(se, &bindings, m->sig.generics.items[i], vt);

    ST_tyexpr_t *fnte = ST_tyexpr_new(se->arena, ST_TE_FN, m->line, m->col);
    fnte->fn_is_variadic = m->sig.is_variadic;
    fnte->fn_has_any_pack = m->sig.has_any_pack;
    fnte->fn_is_noreturn = m->sig.is_noreturn;
    ST_forrange(0, m->sig.params.count) {
        ST_param_t *mp = &m->sig.params.items[i];
        if (!mp->te)
            return NULL;
        ST_da_append_arena(se->arena, &fnte->fn_params, mp->te);
    }
    ST_forrange(0, m->sig.rets.count)
        ST_da_append_arena(se->arena, &fnte->fn_rets, m->sig.rets.items[i]);

    ST_ht_t *save = se->generic_bindings;
    b8 save_s = se->stamp_tyexprs;
    se->generic_bindings = &bindings;
    se->stamp_tyexprs = 0;
    ST_ty_t *ft = ST_resolve_tyexpr(se, fnte);
    se->stamp_tyexprs = save_s;
    se->generic_bindings = save;
    return ft;
}

static ST_ty_t *ST_erased_witness_ty(ST_sema_t *se, ST_decl_t *trait, u32 line, u32 col) {
    if (trait->trait_.generics.count != 1)
        return NULL;
    ST_tys_t args = {0};
    ST_da_append_arena(se->arena, &args, se->tys.prim[ST_tvoid]);
    ST_ty_t *t = ST_instantiate_trait_witness(se, trait, args, line, col);
    if (t && !t->is_erased_witness) {
        t->is_erased_witness = 1;
        ST_forrange(0, trait->trait_.methods.count) {
            ST_trait_method_t *m = &trait->trait_.methods.items[i];
            if (!m->sig.generics.count || i >= t->fields.count)
                continue;
            ST_ty_t *ft = ST_erased_generic_method_ty(se, trait, m);
            if (ft)
                t->fields.items[i].ty = ft;
        }
    }
    return t;
}

// @note: a global/const initializer that is just the name of another global/const whose own
// initializer is a constant struct literal (e.g. 'allocator : Allocator = libc;', where
// 'libc' is a trait witness). Returns that literal, following chains of such names.
ST_expr_t *ST_const_struct_lit_of(ST_sema_t *se, ST_expr_t *e) {
    for (int depth = 0; e && depth < 16; depth++) {
        if (e->kind == ST_EX_STRUCT_LIT || e->kind == ST_EX_TRAIT_IMPL)
            return e;
        if (e->kind != ST_EX_IDENT)
            return NULL;
        ST_sym_t *s = ST_sym_find_expr(se, e);
        if (!s || !s->decl)
            return NULL;
        if (s->decl->kind == ST_DE_CONST)
            e = s->decl->const_.value;
        else if (s->decl->kind == ST_DE_GLOBAL)
            e = s->decl->global_.init;
        else
            return NULL;
    }
    return NULL;
}

static ST_ty_t *ST_type_trait_impl(ST_sema_t *se, ST_expr_t *e) {
    ST_sym_t *tsym = ST_sym_find(se, e->trait_impl.trait_name);
    if (!tsym || tsym->kind != ST_SYM_TYPE || !tsym->decl || tsym->decl->kind != ST_DE_TRAIT) {
        ST_diag_error(&se->diag, e->line, e->col, "'" ST_sv_fmt "' is not a known trait",
                      ST_sv_args(e->trait_impl.trait_name));
        return NULL;
    }
    ST_decl_t *trait = tsym->decl;

    ST_tys_t args = {0};
    b8 args_ok = 1;
    for (u32 i = 0; i < e->trait_impl.trait_args.count; i++) {
        ST_ty_t *at = ST_resolve_tyexpr(se, e->trait_impl.trait_args.items[i]);
        if (!at)
            args_ok = 0;
        ST_da_append_arena(se->arena, &args, at);
    }
    if (!args_ok)
        return NULL;

    ST_ty_t *witness_ty = ST_instantiate_trait_witness(se, trait, args, e->line, e->col);
    if (!witness_ty)
        return NULL;

    u32 n_methods = trait->trait_.methods.count;
    b8 *supplied = ST_arena_push_zeroed(se->arena, n_methods ? n_methods : 1);
    ST_field_inits_t inits = {0};
    ST_strings_t generic_methods = {0};
    ST_strings_t generic_names = {0};

    for (u32 i = 0; i < e->trait_impl.body.count; i++) {
        ST_stmt_t *s = e->trait_impl.body.items[i];
        if (s->kind == ST_ST_NESTED_FN) {
            ST_decl_t *nd = s->nested_fn;
            ST_string_t bare = nd->display_name.len ? nd->display_name : nd->name;

            i32 gidx = -1;
            for (u32 gi = 0; gi < trait->trait_.methods.count; gi++) {
                ST_trait_method_t *gm = &trait->trait_.methods.items[gi];
                if (gm->sig.generics.count && ST_string_eq(gm->name, bare) &&
                    gm->sig.params.count == nd->fn.sig.params.count) {
                    gidx = (i32)gi;
                    break;
                }
            }
            if (gidx >= 0) {
                if (!nd->fn.sig.generics.count)
                    ST_diag_error(&se->diag, nd->line, nd->col,
                                  "'" ST_sv_fmt "' is generic in trait '" ST_sv_fmt
                                  "', so its implementation must be generic too",
                                  ST_sv_args(bare), ST_sv_args(trait->name));
                ST_da_append_arena(se->arena, &generic_methods, bare);
                ST_da_append_arena(se->arena, &generic_names, nd->name);
                supplied[gidx] = 1;
                continue;
            }

            ST_expr_t *ref = ST_expr_new(se->arena, ST_EX_IDENT, nd->line, nd->col);
            ref->name = nd->name;
            ST_sym_t *nd_sym = ST_sym_for_decl(se, nd);
            ST_ty_t *rt = nd_sym ? nd_sym->t : NULL;
            if (!rt && nd_sym && nd->kind == ST_DE_FN) {
                ST_build_fn_ty(se, nd_sym, &nd->fn.sig);
                rt = nd_sym->t;
            }
            if (rt)
                ref->ty = rt;
            else
                rt = ST_type_expr(se, ref);

            i32 idx = ST_trait_method_index_for(trait, witness_ty, bare, rt);
            if (idx < 0) {
                ST_diag_error(&se->diag, nd->line, nd->col,
                              "'" ST_sv_fmt "' is not a method of trait '" ST_sv_fmt "'",
                              ST_sv_args(bare), ST_sv_args(trait->name));
                continue;
            }
            ST_ty_t *field_ty =
                (u32)idx < witness_ty->fields.count ? witness_ty->fields.items[idx].ty : NULL;
            if (rt && field_ty && !ST_ty_coerces(se, rt, field_ty))
                ST_diag_error(&se->diag, nd->line, nd->col,
                              "'" ST_sv_fmt "' expects '%s', got '%s'",
                              ST_sv_args(bare), ST_tstr(se, field_ty), ST_tstr(se, rt));
            ST_string_t field_name =
                (u32)idx < witness_ty->fields.count ? witness_ty->fields.items[idx].name : bare;
            ST_field_init_t fi = {
                .name = field_name, .value = ref, .line = nd->line, .col = nd->col};
            ST_da_append_arena(se->arena, &inits, fi);
            supplied[idx] = 1;
            continue;
        }
        if (s->kind == ST_ST_ASSIGN && s->assign.lhs && s->assign.lhs->kind == ST_EX_IDENT &&
            ST_string_eq_cstr(s->assign.lhs->name, "self") &&
            ST_string_eq_cstr(s->assign.op, "=") && trait->trait_.self_ty) {
            ST_ty_t *self_ty = NULL;
            for (u32 fi = 0; fi < witness_ty->fields.count; fi++)
                if (ST_string_eq_cstr(witness_ty->fields.items[fi].name, "self")) {
                    self_ty = witness_ty->fields.items[fi].ty;
                    break;
                }
            ST_ty_t *vt = ST_type_expr(se, s->assign.rhs);
            if (vt && self_ty && !ST_ty_coerces(se, vt, self_ty))
                ST_diag_error(&se->diag, s->line, s->col, "'self' expects '%s', got '%s'",
                              ST_tstr(se, self_ty), ST_tstr(se, vt));
            ST_field_init_t sfi = {.name = ST_cstr_to_str("self"),
                                   .value = s->assign.rhs,
                                   .line = s->line,
                                   .col = s->col};
            ST_da_append_arena(se->arena, &inits, sfi);
            continue;
        }
        if (s->kind == ST_ST_ASSIGN && s->assign.lhs && s->assign.lhs->kind == ST_EX_FIELD &&
            ST_string_eq_cstr(s->assign.op, "=")) {
            ST_string_t field = s->assign.lhs->field.name;

            i32 idx = ST_trait_method_index(trait, field);
            if (idx < 0) {
                ST_diag_error(&se->diag, s->line, s->col,
                              "'" ST_sv_fmt "' is not a method of trait '" ST_sv_fmt "'",
                              ST_sv_args(field), ST_sv_args(trait->name));
                continue;
            }
            ST_ty_t *field_ty =
                (u32)idx < witness_ty->fields.count ? witness_ty->fields.items[idx].ty : NULL;
            ST_ty_t *vt = ST_type_expr(se, s->assign.rhs);
            if (vt && field_ty && !ST_ty_coerces(se, vt, field_ty))
                ST_diag_error(&se->diag, s->line, s->col,
                              "'" ST_sv_fmt "' expects '%s', got '%s'",
                              ST_sv_args(field), ST_tstr(se, field_ty), ST_tstr(se, vt));
            ST_string_t field_name =
                (u32)idx < witness_ty->fields.count ? witness_ty->fields.items[idx].name : field;
            ST_field_init_t fi = {
                .name = field_name, .value = s->assign.rhs, .line = s->line, .col = s->col};
            ST_da_append_arena(se->arena, &inits, fi);
            supplied[idx] = 1;
            continue;
        }
        ST_diag_error(&se->diag, s->line, s->col,
                      "a trait impl body may only contain method definitions ('fn name(...) "
                      "{ ... }') or '<name>.<method> = <existing fn>;' overrides");
    }

    for (u32 i = 0; i < n_methods; i++) {
        if (!supplied[i])
            ST_diag_error(&se->diag, e->line, e->col,
                          "'" ST_sv_fmt "(%s)' is missing an implementation for method '"
                          ST_sv_fmt "'",
                          ST_sv_args(trait->name),
                          ST_tstr(se, args.count ? args.items[0] : NULL),
                          ST_sv_args(trait->trait_.methods.items[i].name));
    }

    e->kind = ST_EX_STRUCT_LIT;
    e->struct_lit.type_name = witness_ty->decl ? witness_ty->decl->name : trait->name;
    e->struct_lit.generic_args = (ST_tyexprs_t){0};
    e->struct_lit.inits = inits;
    e->struct_lit.is_bracket_lit = 0;
    e->struct_lit.generic_impl_methods = generic_methods;
    e->struct_lit.generic_impl_names = generic_names;

    return witness_ty;
}

static ST_ty_t *ST_resolve_tyexpr_raw(ST_sema_t *se, ST_tyexpr_t *te) {
    if (!te)
        return NULL;
    if (te->pinned && te->resolved)
        return te->resolved;
    switch (te->kind) {
        case ST_TE_NAME: {
            if (!te->is_generic_param && ST_string_eq_cstr(te->name, "Self") && se->cur_fn_decl &&
                se->cur_fn_decl->kind == ST_DE_FN && se->cur_fn_decl->fn.is_method &&
                se->cur_fn_decl->fn.sig.params.count) {
                ST_tyexpr_t *self_te = se->cur_fn_decl->fn.sig.params.items[0].te;
                while (self_te && self_te->kind == ST_TE_PTR)
                    self_te = self_te->inner;
                if (self_te)
                    return ST_resolve_tyexpr(se, self_te);
            }
            if (!te->is_generic_param && ST_string_eq_cstr(te->name, "Self") && se->cur_fn_decl &&
                se->cur_fn_decl->kind == ST_DE_FN && se->cur_fn_decl->fn.self_te)
                return ST_resolve_tyexpr(se, se->cur_fn_decl->fn.self_te);
            if (te->is_generic_param) {
                if (se->generic_bindings) {
                    ST_ht_generic_t k = {.tag = te->name.data, .size = te->name.len};
                    ST_ht_generic_t found = ST_ht_get(se->generic_bindings, k);
                    if (found.tag)
                        return (ST_ty_t *)found.tag;
                    ST_diag_error(&se->diag, te->line, te->col,
                                  "generic parameter '$ " ST_sv_fmt
                                  "' used outside of instansiation",
                                  ST_sv_args(te->name));
                    return NULL;
                }
            }
            ST_ty_t *prim = ST_prim_by_name(se, te->name);
            if (prim)
                return prim;
            ST_sym_t *sym = ST_sym_find_in(&se->types, te->name);
            if (!sym && !te->module_alias.len && ST_string_eq_cstr(te->name, "Type") && se->type_info_ty)
                return ST_ty_ptr(&se->tys, se->type_info_ty);
            if (!sym) {
                ST_diag_error(&se->diag, te->line, te->col, "unknown type '" ST_sv_fmt "'",
                              ST_sv_args(te->name));
                return NULL;
            }
            if (sym->kind != ST_SYM_TYPE) {
                ST_diag_error(&se->diag, te->line, te->col, "'" ST_sv_fmt "' is a %s, not a type",
                              ST_sv_args(te->name), ST_sym_kind_str(sym->kind));
                ST_diag_note_in_file(se, ST_sym_file(sym), sym->line, sym->col,
                                     "'" ST_sv_fmt "' is declared here", ST_sv_args(te->name));
                return NULL;
            }
            if (sym->decl->kind == ST_DE_TYPE_ALIAS) {
                static u32 ST_alias_resolve_depth = 0;
                if (ST_alias_resolve_depth > 64) {
                    ST_diag_error(&se->diag, te->line, te->col,
                                  "type alias '" ST_sv_fmt "' is nested too deeply (possible "
                                  "alias cycle)",
                                  ST_sv_args(te->name));
                    return NULL;
                }
                ST_alias_resolve_depth++;
                ST_ty_t *at = ST_resolve_tyexpr(se, sym->decl->type_alias.te);
                ST_alias_resolve_depth--;
                return at;
            }
            if (sym->decl->kind == ST_DE_TRAIT) {
                ST_ty_t *erased = ST_erased_witness_ty(se, sym->decl, te->line, te->col);
                if (erased) {
                    te->resolved = erased;
                    return erased;
                }
            }
            ST_strings_t *sym_generics = ST_decl_generics(sym->decl);
            if (se->generic_bindings && sym_generics && sym_generics->count) {
                ST_tys_t args = {0};
                b8 all_bound = 1;
                ST_forrange(0, sym_generics->count) {
                    ST_string_t g = sym_generics->items[i];
                    ST_ht_generic_t k = {.tag = g.data, .size = g.len};
                    ST_ht_generic_t found = ST_ht_get(se->generic_bindings, k);
                    if (!found.tag) {
                        all_bound = 0;
                        break;
                    }
                    ST_da_append_arena(se->arena, &args, (ST_ty_t *)found.tag);
                }
                if (all_bound)
                    return ST_instantiate_generic(se, sym->decl, args, te->line, te->col);
            }
            return ST_ty_for_decls(&se->tys, sym->decl);
        }
        case ST_TE_PTR: {
            ST_ty_t *inner = ST_resolve_tyexpr(se, te->inner);
            if (!inner)
                return NULL;
            return ST_ty_ptr(&se->tys, inner);
        }
        case ST_TE_FN: {
            ST_ty_t *t = ST_ty_fn_new(&se->tys);
            t->is_variadic = te->fn_is_variadic;
            t->has_any_pack = te->fn_has_any_pack;
            t->is_noreturn = te->fn_is_noreturn;
            ST_forrange(0, te->fn_params.count) {
                ST_ty_t *pt = ST_resolve_tyexpr(se, te->fn_params.items[i]);
                ST_da_append_arena(se->arena, &t->params, pt);
            }
            ST_forrange(0, te->fn_rets.count) {
                ST_ty_t *rt = ST_resolve_tyexpr(se, te->fn_rets.items[i]);
                if (rt && rt->kind == ST_TY_VOID)
                    continue;
                ST_da_append_arena(se->arena, &t->rets, rt);
            }

            if (te->fn_is_closure) {
                ST_forrange(0, t->params.count) if (!t->params.items[i]) return NULL;
                ST_forrange(0, t->rets.count) if (!t->rets.items[i]) return NULL;
                ST_ty_t *ct = ST_closure_erased_ty(se, t, te->fn_closure_ref, te->line, te->col);
                if (ct && !se->generic_bindings && !se->in_standin)
                    te->resolved = ct;
                return ct;
            }
            return t;
        }
        case ST_TE_TYPEOF:
        return ST_type_expr(se, te->typeof_operand);
        case ST_TE_GENERIC_INST: {
            if (!te->is_generic_param && !te->module_alias.len &&
                ST_string_eq_cstr(te->name, "Self") && se->cur_fn_decl &&
                se->cur_fn_decl->kind == ST_DE_FN && se->cur_fn_decl->fn.self_te &&
                se->cur_fn_decl->fn.self_te->kind == ST_TE_NAME) {
                ST_tyexpr_t *wself = se->cur_fn_decl->fn.self_te;
                ST_tyexpr_t tmp = *te;
                tmp.name = wself->name;
                tmp.module_alias = wself->module_alias;
                tmp.is_generic_param = wself->is_generic_param;
                return ST_resolve_tyexpr_raw(se, &tmp);
            }
            if (te->is_generic_param) {
                ST_ty_t *ctor = NULL;
                if (se->generic_bindings) {
                    ST_ht_generic_t hk = {.tag = te->name.data, .size = te->name.len};
                    ctor = (ST_ty_t *)ST_ht_get(se->generic_bindings, hk).tag;
                }
                if (!ctor) {
                    ST_diag_error(&se->diag, te->line, te->col,
                                  "generic parameter '$" ST_sv_fmt
                                  "' used outside of instansiation",
                                  ST_sv_args(te->name));
                    return NULL;
                }
                ST_decl_t *cdecl = ctor->decl;
                ST_strings_t *cgen = cdecl ? ST_decl_generics(cdecl) : NULL;
                if (!cgen || !cgen->count) {
                    ST_diag_error(&se->diag, te->line, te->col,
                                  "'$" ST_sv_fmt "' is bound to '%s', which is not a generic type "
                                  "and cannot take arguments",
                                  ST_sv_args(te->name), ST_tstr(se, ctor));
                    return NULL;
                }
                ST_tys_t hargs = {0};
                b8 hok = 1;
                ST_forrange(0, te->generic_args.count) {
                    ST_ty_t *at = ST_resolve_tyexpr(se, te->generic_args.items[i]);
                    if (!at)
                        hok = 0;
                    ST_da_append_arena(se->arena, &hargs, at);
                }
                if (!hok)
                    return NULL;
                if (hargs.count != cgen->count) {
                    ST_diag_error(&se->diag, te->line, te->col,
                                  "'$" ST_sv_fmt "' is bound to '%s', which takes %u type "
                                  "argument%s, got %u",
                                  ST_sv_args(te->name), ST_tstr(se, ctor), cgen->count,
                                  cgen->count == 1 ? "" : "s", hargs.count);
                    return NULL;
                }
                return ST_instantiate_generic(se, cdecl, hargs, te->line, te->col);
            }
            ST_sym_t *tmpl = ST_sym_find_in(&se->templates, te->name);
            if (!tmpl) {
                ST_sym_t *gsym = ST_sym_find_in(&se->types, te->name);
                if (gsym && gsym->kind == ST_SYM_TYPE && gsym->decl &&
                    gsym->decl->kind == ST_DE_TRAIT) {
                    ST_tys_t targs = {0};
                    b8 tok = 1;
                    ST_forrange(0, te->generic_args.count) {
                        ST_ty_t *at = ST_resolve_tyexpr(se, te->generic_args.items[i]);
                        if (!at)
                            tok = 0;
                        ST_da_append_arena(se->arena, &targs, at);
                    }
                    if (!tok)
                        return NULL;
                    return ST_instantiate_trait_witness(se, gsym->decl, targs, te->line, te->col);
                }
                if (gsym) {
                    ST_diag_error(&se->diag, te->line, te->col,
                                  "'" ST_sv_fmt "' is not a generic type", ST_sv_args(te->name));
                } else
                    ST_diag_error(&se->diag, te->line, te->col, "unknown type '" ST_sv_fmt "' ",
                                  ST_sv_args(te->name));
                return NULL;
            }
            if (tmpl->decl->kind != ST_DE_STRUCT && tmpl->decl->kind != ST_DE_TAG_UNION) {
                ST_diag_error(&se->diag, te->line, te->col,
                              "generic %s instaniation is not supported yet",
                              ST_sym_kind_str(tmpl->kind));
                return NULL;
            }
            ST_tys_t args = {0};
            b8 ok = 1;
            ST_forrange(0, te->generic_args.count) {
                ST_ty_t *at = ST_resolve_tyexpr(se, te->generic_args.items[i]);
                if (!at)
                    ok = 0;
                ST_da_append_arena(se->arena, &args, at);
            }
            if (!ok)
                return NULL;
            return ST_instantiate_generic(se, tmpl->decl, args, te->line, te->col);
        }
        case ST_TE_ARRAY: {
            ST_ty_t *inner = ST_resolve_tyexpr(se, te->inner);
            if (!inner)
                return NULL;
            if (te->is_dynamic)
                return ST_ty_dyn_array(&se->tys, inner);
            if (!te->count_expr) {
                return ST_ty_slice(&se->tys, inner);
            }
            ST_complete_ty(se, inner);
            i64 n = 0;
            if (!ST_const_eval(se, te->count_expr, &n)) {
                ST_diag_error(&se->diag, te->line, te->col,
                              "array size must be a constant integer expression");
                return NULL;
            }
            if (n < 0) {
                ST_diag_error(&se->diag, te->line, te->col, "array size cannot be negative (%ld)",
                              n);
                return NULL;
            }
            return ST_ty_array(&se->tys, inner, (u64)n);
        }
    }
    return NULL;
}

static ST_ty_t *ST_resolve_tyexpr(ST_sema_t *se, ST_tyexpr_t *te) {
    ST_ty_t *t = ST_resolve_tyexpr_raw(se, te);
    if (te && t && (se->stamp_tyexprs ||
                    (te->kind == ST_TE_ARRAY && te->count_expr && !se->generic_bindings)))
        te->resolved = t;
    return t;
}

static ST_expr_t *ST_clone_expr(ST_arena_t *a, ST_expr_t *e);
static ST_stmt_t *ST_clone_stmt(ST_arena_t *a, ST_stmt_t *s);

static ST_tyexpr_t *ST_clone_tyexpr(ST_arena_t *a, ST_tyexpr_t *te) {
    if (!te)
        return NULL;
    ST_tyexpr_t *n = ST_tyexpr_new(a, te->kind, te->line, te->col);
    *n = *te;
    n->resolved = NULL;
    n->inner = ST_clone_tyexpr(a, te->inner);
    n->count_expr = ST_clone_expr(a, te->count_expr);
    n->typeof_operand = ST_clone_expr(a, te->typeof_operand);

    n->fn_params = (ST_tyexprs_t){0};
    ST_forrange(0, te->fn_params.count)
        ST_da_append_arena(a, &n->fn_params, ST_clone_tyexpr(a, te->fn_params.items[i]));

    n->fn_rets = (ST_tyexprs_t){0};
    ST_forrange(0, te->fn_rets.count)
        ST_da_append_arena(a, &n->fn_rets, ST_clone_tyexpr(a, te->fn_rets.items[i]));

    n->generic_args = (ST_tyexprs_t){0};
    ST_forrange(0, te->generic_args.count)
        ST_da_append_arena(a, &n->generic_args, ST_clone_tyexpr(a, te->generic_args.items[i]));

    n->generic_constraints = (ST_tyexprs_t){0};
    ST_forrange(0, te->generic_constraints.count)
        ST_da_append_arena(a, &n->generic_constraints,
                           ST_clone_tyexpr(a, te->generic_constraints.items[i]));

    n->row_fields = (ST_row_fields_t){0};
    ST_forrange(0, te->row_fields.count) {
        ST_row_field_t rf = te->row_fields.items[i];
        rf.te = rf.te ? ST_clone_tyexpr(a, rf.te) : NULL;
        ST_da_append_arena(a, &n->row_fields, rf);
    }

    return n;
}

static ST_ht_t *ST_clone_ren = NULL;

static ST_string_t ST_ren_name(ST_string_t n) {
    if (!ST_clone_ren || !n.len)
        return n;
    ST_ht_generic_t r = ST_ht_get(ST_clone_ren, ST_name_key(n));
    if (!r.tag)
        return n;
    return (ST_string_t){.data = (u8 *)r.tag, .len = r.size};
}

static ST_expr_t *ST_clone_expr(ST_arena_t *a, ST_expr_t *e) {
    if (!e)
        return NULL;
    ST_expr_t *n = ST_expr_new(a, e->kind, e->line, e->col);
    *n = *e;
    n->ty = NULL;
    if (e->kind == ST_EX_IDENT)
        n->name = ST_ren_name(e->name);
    switch(e->kind) {
        case ST_EX_INT:
        case ST_EX_FLOAT:
        case ST_EX_TRAIT_IMPL:
        case ST_EX_STR:
        case ST_EX_CHAR:
        case ST_EX_BOOL:
        case ST_EX_NULL:
        case ST_EX_IDENT:
        case ST_EX_ASM:
        case ST_EX_PACK_FOLD: // just two ST_string_t fields, already shallow-copied by '*n = *e;'
        case ST_EX_CODE_LOC:
        break;

        case ST_EX_STR_FROM_RAW:
        n->str_from_raw.ptr = ST_clone_expr(a, e->str_from_raw.ptr);
        n->str_from_raw.len = ST_clone_expr(a, e->str_from_raw.len);
        break;

        case ST_EX_UNARY:
        n->unary.operand = ST_clone_expr(a, e->unary.operand);
        break;

        case ST_EX_BINARY:
        n->bin.l = ST_clone_expr(a, e->bin.l);
        n->bin.r = ST_clone_expr(a, e->bin.r);
        break;

        case ST_EX_CALL:
        n->call.callee = ST_clone_expr(a, e->call.callee);
        n->call.args = (ST_args_t){0};
        ST_forrange(0, e->call.args.count) {
            ST_arg_t arg = e->call.args.items[i];
            arg.value = ST_clone_expr(a, arg.value);
            ST_da_append_arena(a, &n->call.args, arg);
        }
        break;

        case ST_EX_FIELD:
        n->field.base = ST_clone_expr(a, e->field.base);
        break;

        case ST_EX_INDEX:
        n->index.base = ST_clone_expr(a, e->index.base);
        n->index.index = ST_clone_expr(a, e->index.index);
        break;

        case ST_EX_CAST:
        n->cast.operand = ST_clone_expr(a, e->cast.operand);
        n->cast.to = ST_clone_tyexpr(a, e->cast.to);
        break;

        case ST_EX_STRUCT_LIT:
        n->struct_lit.generic_args = (ST_tyexprs_t){0};
        ST_forrange(0, e->struct_lit.generic_args.count)
            ST_da_append_arena(a, &n->struct_lit.generic_args,
                               ST_clone_tyexpr(a, e->struct_lit.generic_args.items[i]));

        n->struct_lit.inits = (ST_field_inits_t){0};
        ST_forrange(0, e->struct_lit.inits.count) {
            ST_field_init_t fi = e->struct_lit.inits.items[i];
            fi.value = ST_clone_expr(a, fi.value);
            ST_da_append_arena(a, &n->struct_lit.inits, fi);
        }
        break;
        case ST_EX_ARRAY_NEW:
        n->array_new.te = ST_clone_tyexpr(a, e->array_new.te);
        break;

        case ST_EX_SIZEOF:
        case ST_EX_TYPEOF:
        case ST_EX_TYPEINFO:
        case ST_EX_KIND:
        case ST_EX_CSTR:
        case ST_EX_FIELDS:
        n->tyop.te = ST_clone_tyexpr(a, e->tyop.te);
        n->tyop.operand = ST_clone_expr(a, e->tyop.operand);
        break;
        case ST_EX_COMP_ERROR:
        n->comp_error.args = (ST_exprs_t){0};
        ST_forrange(0, e->comp_error.args.count)
            ST_da_append_arena(a, &n->comp_error.args, ST_clone_expr(a, e->comp_error.args.items[i]));
        break;
        case ST_EX_COUNT:
        ST_assert(0);
        break;
    }

    return n;
}

static ST_expr_t *ST_clone_default_at_call_site(ST_sema_t *se, ST_expr_t *def, ST_expr_t *call) {
    ST_expr_t *n = ST_clone_expr(se->arena, def);
    if (n && n->kind == ST_EX_CODE_LOC) {
        n->line = call->line;
        n->col = call->col;
        n->sval = se->cur_fn_decl ? se->cur_fn_decl->file : n->sval;
    }
    return n;
}

static ST_stmts_t ST_clone_body(ST_arena_t *a, ST_stmts_t *body) {
    ST_stmts_t out = {0};
    ST_forrange(0, body->count)
        ST_da_append_arena(a, &out, ST_clone_stmt(a, body->items[i]));
    return out;
}

static ST_stmt_t *ST_clone_stmt(ST_arena_t *a, ST_stmt_t *s) {
    if (!s)
        return NULL;
    ST_stmt_t *n = ST_stmt_new(a, s->kind, s->line, s->col);
    *n = *s;
    switch (s->kind) {

        case ST_ST_EXPR:
        n->expr = ST_clone_expr(a, s->expr);
        break;

        case ST_ST_PACK_EXPAND:
        n->expr = ST_clone_expr(a, s->expr);
        break;

        case ST_ST_DECL:
        n->decl.name = ST_ren_name(s->decl.name);
        n->decl.te = ST_clone_tyexpr(a, s->decl.te);
        n->decl.init = ST_clone_expr(a, s->decl.init);
        n->decl.is_static = s->decl.is_static;
        break;

        case ST_ST_ASSIGN:
        n->assign.lhs = ST_clone_expr(a, s->assign.lhs);
        n->assign.op = s->assign.op;
        n->assign.rhs = ST_clone_expr(a, s->assign.rhs);
        break;

        case ST_ST_MULTI_BIND:
        n->multi.n_names = s->multi.n_names;
        n->multi.names =
            s->multi.n_names ? ST_arena_push(a, sizeof(*n->multi.names) * s->multi.n_names) : NULL;
        ST_forrange(0, s->multi.n_names) n->multi.names[i] = ST_ren_name(s->multi.names[i]);
        n->multi.declare = s->multi.declare;
        n->multi.values = (ST_exprs_t){0};
        ST_forrange(0, s->multi.values.count)
            ST_da_append_arena(a, &n->multi.values,
                               ST_clone_expr(a, s->multi.values.items[i]));
        break;

        case ST_ST_IF:
        n->if_.cond = ST_clone_expr(a, s->if_.cond);
        n->if_.then_body = ST_clone_body(a, &s->if_.then_body);
        n->if_.else_stmt = ST_clone_stmt(a, s->if_.else_stmt);
        break;

        case ST_ST_SWITCH:
        n->switch_.cond = ST_clone_expr(a, s->switch_.cond);
        n->switch_.cases = (ST_cases_t){0};
        ST_forrange(0, s->switch_.cases.count) {
            ST_case_t *c = &s->switch_.cases.items[i];
            ST_case_t nc = { .line = c->line, .col = c->col};
            for (u32 k = 0; k < c->values.count; k++)
                ST_da_append_arena(a, &nc.values,
                                   ST_clone_expr(a, c->values.items[k]));
            nc.body = ST_clone_body(a, &c->body);
            ST_da_append_arena(a, &n->switch_.cases, nc);
        }
        break;

        case ST_ST_WHILE:
        n->while_.cond = ST_clone_expr(a, s->while_.cond);
        n->while_.body = ST_clone_body(a, &s->while_.body);
        break;

        case ST_ST_FOR_RANGE:
        n->for_range.iter = ST_ren_name(s->for_range.iter);
        n->for_range.lo = ST_clone_expr(a, s->for_range.lo);
        n->for_range.hi = ST_clone_expr(a, s->for_range.hi);
        n->for_range.iter_te = ST_clone_tyexpr(a, s->for_range.iter_te);
        n->for_range.inclusive = s->for_range.inclusive;
        n->for_range.body = ST_clone_body(a, &s->for_range.body);
        break;

        case ST_ST_FOR_ARRAY:
        n->for_array.iter = ST_ren_name(s->for_array.iter);
        n->for_array.spec_iter = ST_ren_name(s->for_array.spec_iter);
        n->for_array.target = ST_clone_expr(a, s->for_array.target);
        n->for_array.body = ST_clone_body(a, &s->for_array.body);
        break;

        case ST_ST_RETURN:
        n->ret.values = (ST_exprs_t){0};
        ST_forrange(0, s->ret.values.count)
            ST_da_append_arena(a, &n->ret.values,
                               ST_clone_expr(a, s->ret.values.items[i]));
        break;

        case ST_ST_BLOCK:

        case ST_ST_EXPANSION:

        case ST_ST_SPLICE:
        n->block = ST_clone_body(a, &s->block);
        break;

        case ST_ST_COMPTIME_BLOCK:
        n->block = ST_clone_body(a, &s->block);
        break;

        case ST_ST_DEFER:
        n->defer_stmt = ST_clone_stmt(a, s->defer_stmt);
        break;

        case ST_ST_ASM:
        n->asm_.n_tokens = s->asm_.n_tokens;
        n->asm_.tokens =
            s->asm_.n_tokens ? ST_arena_push(a, sizeof(*n->asm_.tokens) * s->asm_.n_tokens) : NULL;
        ST_forrange(0, s->asm_.n_tokens) n->asm_.tokens[i] = s->asm_.tokens[i];
        break;

        case ST_ST_LABEL:
        case ST_ST_GODOWN:
        n->label = s->label;
        break;

        case ST_ST_BREAK:
        case ST_ST_CONTINUE:
        break;

        case ST_ST_NESTED_FN:
        n->nested_fn = s->nested_fn;
        break;

        case ST_ST_COUNT:
        ST_assert(0);
        break;

    }

    return n;
}

static ST_fn_sig_t ST_clone_fn_sig(ST_arena_t *a, ST_fn_sig_t *s) {
    ST_fn_sig_t out = {0};
    out.has_ret_ann = s->has_ret_ann;
    out.is_variadic = s->is_variadic;
    out.is_comptime = s->is_comptime;
    out.is_noreturn = s->is_noreturn;
    out.has_any_pack = s->has_any_pack;
    ST_forrange(0, s->params.count) {
        ST_param_t p = s->params.items[i];
        p.te = ST_clone_tyexpr(a, p.te);
        p.def = ST_clone_expr(a, p.def);
        ST_da_append_arena(a, &out.params, p);
    }

    ST_forrange(0, s->rets.count)
        ST_da_append_arena(a, &out.rets, ST_clone_tyexpr(a, s->rets.items[i]));
    return out;
}

static void ST_diagnostic_note_constraint(ST_sema_t *se, ST_tyexprs_t *constraints,
                                          u32 line, u32 col, ST_string_t pname) {
    char pos_buf[512] = {0};
    char neg_buf[512] = {0};

    u32 pos_n = 0, neg_n = 0;
    u32 pos_len = 0, neg_len = 0;

    ST_forrange(0, constraints->count) {
        ST_tyexpr_t *cte = constraints->items[i];
        ST_ty_t *ct = ST_resolve_tyexpr(se, cte);

        if (!ct)
            continue;

        const char *nm = ST_tstr(se, ct);
        if (cte->is_negeated_constraint) {
            int n = snprintf(neg_buf + neg_len, sizeof(neg_buf) - neg_len, "%s%s",
                             neg_n ? ", ": "", nm);
            if (n > 0) neg_len += (u32)n;
            neg_n++;
        } else {
            int n = snprintf(pos_buf + pos_len, sizeof(pos_buf) - pos_len, "%s%s",
                             pos_n ? ", ": "", nm);
            if (n > 0) pos_len += (u32)n;
            pos_n++;
        }
    }

    if (pos_n && neg_n)
        ST_diag_note(&se->diag, line, col,
                     "valid types for '$"ST_sv_fmt"':  %s (except %s)",
                     ST_sv_args(pname), pos_buf, neg_buf);
    else if (pos_n)
        ST_diag_note(&se->diag, line, col,
                     "valid types for '$"ST_sv_fmt"':  %s",
                     ST_sv_args(pname), pos_buf);
    else if (neg_n)
        ST_diag_note(&se->diag, line, col,
                     "valid types for '$"ST_sv_fmt"':  %s",
                     ST_sv_args(pname), neg_buf);

}

static b8 ST_unify_tyexpr(ST_sema_t *se, ST_tyexpr_t *pt, ST_ty_t *at, ST_ht_t *bindings,
                          u32 arg_line, u32 arg_col);

static b8 ST_tyexpr_mentions_generic(ST_tyexpr_t *te) {
    if (!te)
        return 0;
    if (te->kind == ST_TE_NAME && te->is_generic_param)
        return 1;
    if (ST_tyexpr_mentions_generic(te->inner))
        return 1;
    for (u32 k = 0; k < te->fn_params.count; k++)
        if (ST_tyexpr_mentions_generic(te->fn_params.items[k]))
            return 1;
    for (u32 k = 0; k < te->fn_rets.count; k++)
        if (ST_tyexpr_mentions_generic(te->fn_rets.items[k]))
            return 1;
    for (u32 k = 0; k < te->generic_args.count; k++)
        if (ST_tyexpr_mentions_generic(te->generic_args.items[k]))
            return 1;
    return 0;
}

static ST_tyexpr_t *ST_find_generic_use(ST_tyexpr_t *te, ST_string_t name) {
    if (!te)
        return NULL;
    if (te->kind == ST_TE_NAME && te->is_generic_param && ST_string_eq(te->name, name))
        return te;
    ST_tyexpr_t *r = ST_find_generic_use(te->inner, name);
    if (r)
        return r;
    for (u32 k = 0; k < te->fn_params.count; k++)
        if ((r = ST_find_generic_use(te->fn_params.items[k], name)))
            return r;
    for (u32 k = 0; k < te->fn_rets.count; k++)
        if ((r = ST_find_generic_use(te->fn_rets.items[k], name)))
            return r;
    for (u32 k = 0; k < te->generic_args.count; k++)
        if ((r = ST_find_generic_use(te->generic_args.items[k], name)))
            return r;
    return NULL;
}

static ST_ty_field_t *ST_struct_find_field(ST_ty_t *t, ST_string_t name) {
    ST_forrange(0, t->fields.count) if (ST_string_eq(t->fields.items[i].name, name))
        return &t->fields.items[i];
    return NULL;
}

static ST_row_field_t *ST_row_find_field(ST_tyexpr_t *row, ST_string_t name) {
    ST_forrange(0, row->row_fields.count) if (ST_string_eq(row->row_fields.items[i].name, name))
        return &row->row_fields.items[i];
    return NULL;
}

static ST_variant_spec_t *ST_union_find_variant(ST_ty_t *t, ST_string_t name) {
    ST_variant_specs_t *vs = &t->decl->tag_union.variants;
    ST_forrange(0, vs->count) if (ST_string_eq(vs->items[i].name, name))
        return &vs->items[i];
    return NULL;
}

static b8 ST_row_check_union(ST_sema_t *se, ST_tyexpr_t *pt, ST_ty_t *want, ST_ht_t *bindings,
                             u32 line, u32 col) {
    if (!want || want->kind != ST_TY_TAG_UNION || want->is_trait_witness || !want->decl) {
        ST_diag_error(&se->diag, line, col,
                      "'%s' is not a tag union, but '$" ST_sv_fmt "' requires one with variants",
                      ST_tstr(se, want), ST_sv_args(pt->name));
        ST_diag_note(&se->diag, pt->line, pt->col, "'$" ST_sv_fmt "' is declared here",
                     ST_sv_args(pt->name));
        return 0;
    }
    ST_complete_ty(se, want);
    b8 ok = 1;
    ST_forrange(0, pt->row_fields.count) {
        ST_row_field_t *rf = &pt->row_fields.items[i];
        ST_variant_spec_t *sv = ST_union_find_variant(want, rf->name);
        if (!sv) {
            ST_diag_error(&se->diag, line, col,
                          "'%s' is missing variant '" ST_sv_fmt "' required by '$" ST_sv_fmt "'",
                          ST_tstr(se, want), ST_sv_args(rf->name), ST_sv_args(pt->name));
            ok = 0;
            continue;
        }
        if ((rf->te != NULL) != (sv->payload != NULL)) {
            ST_diag_error(&se->diag, line, col,
                          "variant '" ST_sv_fmt "' of '%s' %s a payload, but the row of '$" ST_sv_fmt
                          "' says it %s",
                          ST_sv_args(rf->name), ST_tstr(se, want), sv->payload ? "has" : "has no",
                          ST_sv_args(pt->name), rf->te ? "has one" : "has none");
            ok = 0;
            continue;
        }
        if (!rf->te)
            continue;
        if (ST_tyexpr_mentions_generic(rf->te)) {
            ST_ty_t *vt0 = ST_resolve_tyexpr(se, sv->payload);
            if (vt0) {
                u32 before = se->diag.n_errors;
                if (!ST_unify_tyexpr(se, rf->te, vt0, bindings, line, col)) {
                    if (se->diag.n_errors == before)
                        ST_diag_error(&se->diag, line, col,
                                      "variant '" ST_sv_fmt "' of '%s' carries '%s', which conflicts "
                                      "with what '$" ST_sv_fmt "' needs for it",
                                      ST_sv_args(rf->name), ST_tstr(se, want), ST_tstr(se, vt0),
                                      ST_sv_args(pt->name));
                    ok = 0;
                }
            }
            continue;
        }
        ST_ty_t *rt = ST_resolve_tyexpr(se, rf->te);
        ST_ty_t *vt = ST_resolve_tyexpr(se, sv->payload);
        if (rt && vt && vt != rt && !ST_ty_equal(vt, rt)) {
            ST_diag_error(&se->diag, line, col,
                          "variant '" ST_sv_fmt "' of '%s' carries '%s', but '$" ST_sv_fmt
                          "' requires '%s'",
                          ST_sv_args(rf->name), ST_tstr(se, want), ST_tstr(se, vt),
                          ST_sv_args(pt->name), ST_tstr(se, rt));
            ok = 0;
        }
    }
    if (!pt->row_open && want->is_standin && want->standin_open && want->standin_row) {
        ST_diag_error(&se->diag, line, col,
                      "'$" ST_sv_fmt "' may have variants beyond its row, so it cannot satisfy the "
                      "closed row of '$" ST_sv_fmt "'; add '...' to the row of '$" ST_sv_fmt "'",
                      ST_sv_args(want->standin_row->name), ST_sv_args(pt->name),
                      ST_sv_args(pt->name));
        ok = 0;
    }
    if (!pt->row_open) {
        char extras[256];
        u32 elen = 0;
        u32 n_extra = 0;
        ST_variant_specs_t *vs = &want->decl->tag_union.variants;
        ST_forrange(0, vs->count) {
            ST_string_t vn = vs->items[i].name;
            if (ST_row_find_field(pt, vn))
                continue;
            if (elen < sizeof(extras))
                elen += (u32)snprintf(extras + elen, sizeof(extras) - elen, "%s'%.*s'",
                                      n_extra ? ", " : "", (int)vn.len, (const char *)vn.data);
            n_extra++;
        }
        if (n_extra) {
            ST_diag_error(&se->diag, line, col,
                          "'%s' has extra variant%s %s that '$" ST_sv_fmt
                          "' does not list; add '...' to the row to accept other variants",
                          ST_tstr(se, want), n_extra == 1 ? "" : "s", extras,
                          ST_sv_args(pt->name));
            ok = 0;
        }
    }
    if (!ok)
        ST_diag_note(&se->diag, pt->line, pt->col, "'$" ST_sv_fmt "' is declared here",
                     ST_sv_args(pt->name));
    return ok;
}

static b8 ST_row_check(ST_sema_t *se, ST_tyexpr_t *pt, ST_ty_t *want, ST_ht_t *bindings, u32 line,
                       u32 col) {
    if (pt->row_is_union)
        return ST_row_check_union(se, pt, want, bindings, line, col);
    if (!want || want->kind != ST_TY_STRUCT || want->is_trait_witness || !want->decl) {
        ST_diag_error(&se->diag, line, col,
                      "'%s' is not a struct, but '$" ST_sv_fmt "' requires a struct with fields",
                      ST_tstr(se, want), ST_sv_args(pt->name));
        ST_diag_note(&se->diag, pt->line, pt->col, "'$" ST_sv_fmt "' is declared here",
                     ST_sv_args(pt->name));
        return 0;
    }
    ST_complete_ty(se, want);
    b8 ok = 1;
    ST_forrange(0, pt->row_fields.count) {
        ST_row_field_t *rf = &pt->row_fields.items[i];
        ST_ty_field_t *sf = ST_struct_find_field(want, rf->name);
        if (!sf) {
            ST_diag_error(&se->diag, line, col,
                          "'%s' is missing field '" ST_sv_fmt "' required by '$" ST_sv_fmt "'",
                          ST_tstr(se, want), ST_sv_args(rf->name), ST_sv_args(pt->name));
            ok = 0;
            continue;
        }
        if (ST_tyexpr_mentions_generic(rf->te)) {
            u32 before = se->diag.n_errors;
            if (!ST_unify_tyexpr(se, rf->te, sf->ty, bindings, line, col)) {
                if (se->diag.n_errors == before)
                    ST_diag_error(&se->diag, line, col,
                                  "field '" ST_sv_fmt "' of '%s' has type '%s', which conflicts with "
                                  "what '$" ST_sv_fmt "' needs for it",
                                  ST_sv_args(rf->name), ST_tstr(se, want), ST_tstr(se, sf->ty),
                                  ST_sv_args(pt->name));
                ok = 0;
            }
            continue;
        }
        ST_ty_t *rt = ST_resolve_tyexpr(se, rf->te);
        if (rt && sf->ty != rt && !ST_ty_equal(sf->ty, rt)) {
            ST_diag_error(&se->diag, line, col,
                          "field '" ST_sv_fmt "' of '%s' has type '%s', but '$" ST_sv_fmt
                          "' requires '%s'",
                          ST_sv_args(rf->name), ST_tstr(se, want), ST_tstr(se, sf->ty),
                          ST_sv_args(pt->name), ST_tstr(se, rt));
            ok = 0;
        }
    }
    if (!pt->row_open && want->is_standin && want->standin_open && want->standin_row) {
        ST_diag_error(&se->diag, line, col,
                      "'$" ST_sv_fmt "' may have fields beyond its row, so it cannot satisfy the "
                      "closed row of '$" ST_sv_fmt "'; add '...' to the row of '$" ST_sv_fmt "'",
                      ST_sv_args(want->standin_row->name), ST_sv_args(pt->name),
                      ST_sv_args(pt->name));
        ok = 0;
    }
    if (!pt->row_open) {
        char extras[256];
        u32 elen = 0;
        u32 n_extra = 0;
        ST_forrange(0, want->fields.count) {
            ST_string_t fname = want->fields.items[i].name;
            if (ST_row_find_field(pt, fname))
                continue;
            if (elen < sizeof(extras))
                elen += (u32)snprintf(extras + elen, sizeof(extras) - elen, "%s'%.*s'",
                                      n_extra ? ", " : "", (int)fname.len, (const char *)fname.data);
            n_extra++;
        }
        if (n_extra) {
            ST_diag_error(&se->diag, line, col,
                          "'%s' has extra field%s %s that '$" ST_sv_fmt
                          "' does not list; add '...' to the row to accept other fields",
                          ST_tstr(se, want), n_extra == 1 ? "" : "s", extras,
                          ST_sv_args(pt->name));
            ok = 0;
        }
    }
    if (!ok)
        ST_diag_note(&se->diag, pt->line, pt->col, "'$" ST_sv_fmt "' is declared here",
                     ST_sv_args(pt->name));
    return ok;
}

static b8 ST_unify_tyexpr(ST_sema_t *se, ST_tyexpr_t *pt, ST_ty_t *at, ST_ht_t *bindings,
                          u32 arg_line, u32 arg_col) {
    if (!pt || !at)
        return 1;

    switch(pt->kind) {
        case ST_TE_NAME: {
            if (!pt->is_generic_param)
                return 1;
            ST_ty_t *want = ST_ty_defaulted(se, at);

            if (pt->generic_constraints.count) {
                b8 has_satisfied = 0, matched_satisfied = 0, excluded = 0;
                ST_forrange(0, pt->generic_constraints.count) {
                    ST_tyexpr_t *cte = pt->generic_constraints.items[i];
                    ST_ty_t *ct = ST_resolve_tyexpr(se, cte);

                    if (!ct)
                        continue;
                    b8 matches = ST_ty_equal(ct, want) || ST_ty_coerces(se, want, ct);
                    if (cte->is_negeated_constraint) {
                        if (matches)
                            excluded = 1;
                    } else {
                        has_satisfied = 1;
                        if (matches)
                            matched_satisfied = 1;

                    }
                }

                b8 satisfied = (!has_satisfied || matched_satisfied) && !excluded;

                if (!satisfied) {
                    ST_diag_error(&se->diag, arg_line, arg_col,
                                  "'%s' does not satisfy the constraint on generic parameter '$"
                                  ST_sv_fmt "'",
                                  ST_tstr(se, want), ST_sv_args(pt->name));

                    ST_diagnostic_note_constraint(se, &pt->generic_constraints,
                                                  pt->line, pt->col, pt->name);
                    return 0;
                }
            }

            if (pt->has_row && !ST_row_check(se, pt, want, bindings, arg_line, arg_col))
                return 0;

            ST_ht_generic_t k = { .tag = pt->name.data, .size = pt->name.len };
            ST_ht_generic_t found = ST_ht_get(bindings, k);
            ST_ty_t *bound = (ST_ty_t *)found.tag;
            if (bound) {
                if (bound == want || ST_ty_equal(bound, want))
                    return 1;
                ST_diag_error(&se->diag, arg_line, arg_col,
                              "generic parameter '$" ST_sv_fmt "' was already inferred as '%s' "
                              "from an earlier argument, but this one has type '%s'",
                              ST_sv_args(pt->name), ST_tstr(se, bound), ST_tstr(se, want));
                return 0;
            }

            ST_ht_generic_t *bk = ST_arena_push(se->arena, sizeof(*bk));
            bk->tag = pt->name.data;
            bk->size = pt->name.len;
            ST_ht_set(bindings, bk, (ST_ht_generic_t){.tag = want, .size = 0});
            return 1;
        }

        case ST_TE_PTR: {
            if (at->kind != ST_TY_PTR)
                return 1;
            return ST_unify_tyexpr(se, pt->inner, at->inner, bindings, arg_line, arg_col);
        }

        case ST_TE_ARRAY: {
            if (pt->is_dynamic)
                return at->kind == ST_TY_DYN_ARRAY
                ? ST_unify_tyexpr(se, pt->inner, at->inner, bindings, arg_line, arg_col)
                : 1;
            if (!pt->count_expr)
                return (at->kind == ST_TY_SLICE || at->kind == ST_TY_ARRAY)
                ? ST_unify_tyexpr(se, pt->inner, at->inner, bindings, arg_line, arg_col)
                : 1;
            return at->kind == ST_TY_ARRAY
                ? ST_unify_tyexpr(se, pt->inner, at->inner, bindings, arg_line, arg_col)
                : 1;
        }

        case ST_TE_FN: {
            if (at->kind == ST_TY_PTR && at->inner && at->inner->kind == ST_TY_FN)
                at = at->inner;
            if (at->kind != ST_TY_FN)
                return 1;
            ST_forrange(0, pt->fn_params.count) {
                if (i >= at->params.count)
                    break;
                if (!ST_unify_tyexpr(se, pt->fn_params.items[i], at->params.items[i], bindings,
                                     arg_line, arg_col))
                    return 0;
            }
            ST_forrange(0, pt->fn_rets.count) {
                if (i >= at->rets.count)
                    break;
                if (!ST_unify_tyexpr(se, pt->fn_rets.items[i], at->rets.items[i], bindings,
                                     arg_line, arg_col))
                    return 0;
            }
            return 1;
        }

        case ST_TE_GENERIC_INST: {
            if (at->kind != ST_TY_STRUCT && at->kind != ST_TY_TAG_UNION)
                return 1;
            ST_inst_info_t *info = ST_inst_info_find(se, at);
            if (!info)
                return 1;

            if (pt->is_generic_param) {
                ST_ty_t *ctor = ST_ty_for_decls(&se->tys, info->tmpl);
                ST_ht_generic_t ck = {.tag = pt->name.data, .size = pt->name.len};
                ST_ty_t *cbound = (ST_ty_t *)ST_ht_get(bindings, ck).tag;
                if (cbound) {
                    if (cbound != ctor && !ST_ty_equal(cbound, ctor)) {
                        ST_diag_error(&se->diag, arg_line, arg_col,
                                      "generic parameter '$" ST_sv_fmt "' was already inferred as "
                                      "'%s' from an earlier argument, but this one is '%s'",
                                      ST_sv_args(pt->name), ST_tstr(se, cbound),
                                      ST_tstr(se, ctor));
                        return 0;
                    }
                } else {
                    ST_ht_generic_t *cbk = ST_arena_push(se->arena, sizeof(*cbk));
                    cbk->tag = pt->name.data;
                    cbk->size = pt->name.len;
                    ST_ht_set(bindings, cbk, (ST_ht_generic_t){.tag = ctor, .size = 0});
                }
                if (pt->generic_args.count != info->args.count)
                    return 1;
                ST_forrange(0, pt->generic_args.count)
                    if (!ST_unify_tyexpr(se, pt->generic_args.items[i], info->args.items[i],
                                         bindings, arg_line, arg_col))
                    return 0;
                return 1;
            }

            ST_sym_t *tsym = ST_sym_find_in(&se->templates, pt->name);
            if (!tsym || tsym->decl != info->tmpl)
                return 1;

            if (pt->generic_args.count != info->args.count)
                return 1;

            ST_forrange(0, pt->generic_args.count)
                if (!ST_unify_tyexpr(se, pt->generic_args.items[i], info->args.items[i], bindings,
                                     arg_line, arg_col))
                return 0;
            return 1;
        }

        case ST_TE_TYPEOF:
        return 1;
    }

    return 1;
}

static ST_tyexpr_t *ST_pack_elem_te(ST_sema_t *se, ST_tyexpr_t *elem_te, u32 k) {
    if (elem_te->kind != ST_TE_NAME || !elem_te->is_generic_param)
        return NULL;
    ST_tyexpr_t *indexed = ST_tyexpr_new(se->arena, elem_te->kind, elem_te->line, elem_te->col);
    *indexed = *elem_te;
    char buf[64];
    int n = snprintf(buf, sizeof(buf), ST_sv_fmt "#%u", ST_sv_args(elem_te->name), k);
    u8 *nb = ST_arena_push(se->arena, (u32)n);
    memcpy(nb, buf, (u32)n);
    indexed->name = (ST_string_t){.data = nb, .len = (u32)n};
    return indexed;
}

static ST_string_t ST_pack_param_name(ST_sema_t *se, ST_string_t base, u32 k) {
    char buf[64];
    int n = snprintf(buf, sizeof(buf), ST_sv_fmt "#%u", ST_sv_args(base), k);
    u8 *nb = ST_arena_push(se->arena, (u32)n);
    memcpy(nb, buf, (u32)n);
    return (ST_string_t){.data = nb, .len = (u32)n};
}

static ST_tyexpr_t *ST_row_param_te(ST_tyexpr_t *te) {
    while (te && te->kind == ST_TE_PTR)
        te = te->inner;
    if (te && te->kind == ST_TE_NAME && te->is_generic_param && te->has_row)
        return te;
    return NULL;
}

static b8 ST_template_has_row(ST_decl_t *tmpl) {
    for (u32 k = 0; k < tmpl->fn.sig.params.count; k++)
        if (ST_row_param_te(tmpl->fn.sig.params.items[k].te))
            return 1;
    return 0;
}

static b8 ST_generic_is_row_bound(ST_decl_t *tmpl, ST_string_t g) {
    for (u32 k = 0; k < tmpl->fn.sig.params.count; k++) {
        ST_tyexpr_t *te = ST_row_param_te(tmpl->fn.sig.params.items[k].te);
        if (te && ST_string_eq(te->name, g))
            return 1;
    }
    return 0;
}

static ST_tyexpr_t *ST_row_generic_use(ST_decl_t *tmpl, ST_string_t g) {
    for (u32 k = 0; k < tmpl->fn.sig.params.count; k++) {
        ST_tyexpr_t *rt = ST_row_param_te(tmpl->fn.sig.params.items[k].te);
        if (!rt)
            continue;
        for (u32 m = 0; m < rt->row_fields.count; m++) {
            ST_tyexpr_t *use = ST_find_generic_use(rt->row_fields.items[m].te, g);
            if (use)
                return use;
        }
    }
    return NULL;
}

static b8 ST_generic_row_determined(ST_decl_t *tmpl, ST_string_t g) {
    if (!ST_row_generic_use(tmpl, g))
        return 0;
    for (u32 k = 0; k < tmpl->fn.sig.params.count; k++) {
        ST_tyexpr_t *te = tmpl->fn.sig.params.items[k].te;
        if (ST_row_param_te(te))
            continue;
        if (ST_find_generic_use(te, g))
            return 0;
    }
    return 1;
}

static b8 ST_row_template_pure(ST_decl_t *tmpl) {
    if (!ST_template_has_row(tmpl))
        return 0;
    for (u32 k = 0; k < tmpl->fn.sig.generics.count; k++) {
        ST_string_t g = tmpl->fn.sig.generics.items[k];
        if (!ST_generic_is_row_bound(tmpl, g) && !ST_generic_row_determined(tmpl, g))
            return 0;
    }
    return 1;
}

static ST_standin_fail_t *ST_standin_failure(ST_sema_t *se, ST_string_t name) {
    for (u32 k = 0; k < se->standin_fails.count; k++)
        if (ST_string_eq(se->standin_fails.items[k]->name, name))
            return se->standin_fails.items[k];
    return NULL;
}

static void ST_queue_standin(ST_sema_t *se, ST_decl_t *tmpl, ST_ht_t *bindings, b8 has_pack,
                             u32 n_pack_args, b8 has_bound_str, ST_string_t bound_str_param,
                             ST_string_t bound_str_value) {
    char key[1024];
    u32 len = (u32)snprintf(key, sizeof(key), ST_sv_fmt "|%u|", ST_sv_args(tmpl->name), tmpl->line);
    ST_tyexpr_t *pack_te = NULL;
    if (has_pack && tmpl->fn.sig.params.count)
        pack_te = tmpl->fn.sig.params.items[tmpl->fn.sig.params.count - 1].te;
    for (u32 k = 0; k < tmpl->fn.sig.generics.count; k++) {
        ST_string_t g = tmpl->fn.sig.generics.items[k];
        if (ST_generic_is_row_bound(tmpl, g))
            continue;
        b8 is_pack = pack_te && pack_te->kind == ST_TE_NAME && pack_te->is_generic_param &&
            ST_string_eq(pack_te->name, g);
        u32 n = is_pack ? n_pack_args : 1;
        for (u32 j = 0; j < n; j++) {
            char nm[96];
            int nl = is_pack ? snprintf(nm, sizeof(nm), ST_sv_fmt "#%u", ST_sv_args(g), j)
                             : snprintf(nm, sizeof(nm), ST_sv_fmt, ST_sv_args(g));
            ST_ht_generic_t hk = {.tag = nm, .size = (u32)nl};
            void *b = ST_ht_get(bindings, hk).tag;
            if (len < sizeof(key))
                len += (u32)snprintf(key + len, sizeof(key) - len, "%p;", b);
        }
    }
    if (has_bound_str) {
        u64 h = 1469598103934665603ULL;
        for (u32 k = 0; k < bound_str_value.len; k++) {
            h ^= (u64)bound_str_value.data[k];
            h *= 1099511628211ULL;
        }
        if (len < sizeof(key))
            len += (u32)snprintf(key + len, sizeof(key) - len, "s%llx", (unsigned long long)h);
    }
    if (len >= sizeof(key))
        len = (u32)sizeof(key) - 1;
    for (u32 k = 0; k < se->standin_done.count; k++) {
        ST_string_t prev = se->standin_done.items[k];
        if (prev.len == len && memcmp(prev.data, key, len) == 0)
            return;
    }
    u8 *kb = ST_arena_push(se->arena, len);
    memcpy(kb, key, len);
    ST_da_append_arena(se->arena, &se->standin_done, ((ST_string_t){.data = kb, .len = len}));
    ST_pending_standin_t pe = {.tmpl = tmpl,
                               .bindings = bindings,
                               .has_pack = has_pack,
                               .n_pack_args = n_pack_args,
                               .has_bound_str = has_bound_str,
                               .bound_str_param = bound_str_param,
                               .bound_str_value = bound_str_value};
    ST_da_append_arena(se->arena, &se->pending_standins, pe);
}

static ST_sym_t *ST_instantiate_fn_ex(ST_sema_t *se, ST_decl_t *tmpl, ST_ht_t *bindings,
                                      b8 has_pack, u32 n_pack_args, b8 has_bound_str,
                                      ST_string_t bound_str_param, ST_string_t bound_str_value,
                                      u32 line, u32 col) {
    i32 pack_idx = has_pack ? (i32)tmpl->fn.sig.params.count - 1 : -1;
    ST_tyexpr_t *pack_elem_te = pack_idx >= 0 ? tmpl->fn.sig.params.items[pack_idx].te : NULL;
    ST_strings_t where_params = se->pending_where_params;
    ST_strings_t where_syms = se->pending_where_syms;
    se->pending_where_params = (ST_strings_t){0};
    se->pending_where_syms = (ST_strings_t){0};

    ST_tys_t args = {0};
    ST_forrange(0, tmpl->fn.sig.generics.count) {
        ST_string_t g = tmpl->fn.sig.generics.items[i];
        b8 is_pack_generic = pack_elem_te && pack_elem_te->kind == ST_TE_NAME &&
            pack_elem_te->is_generic_param &&
            ST_string_eq(pack_elem_te->name, g);
        if (is_pack_generic) {
            for (u32 j = 0; j < n_pack_args; j++) {
                char buf[64];
                int n = snprintf(buf, sizeof(buf), ST_sv_fmt "#%u", ST_sv_args(g), j);
                ST_ht_generic_t k = {.tag = buf, .size = (u32)n};
                ST_ty_t *bound = (ST_ty_t *)ST_ht_get(bindings, k).tag;
                if (!bound) {
                    ST_diag_error(&se->diag, line, col,
                                  "could not infer pack element %u of '$" ST_sv_fmt
                                  "...' for call to '" ST_sv_fmt "'",
                                  j, ST_sv_args(g), ST_sv_args(tmpl->name));
                    return NULL;
                }
                ST_da_append_arena(se->arena, &args, bound);
            }
            continue;
        }
        ST_ht_generic_t k = { .tag = g.data, .size = g.len };
        ST_ty_t *bound = (ST_ty_t *)ST_ht_get(bindings, k).tag;
        if (!bound) {
            ST_diag_error(&se->diag, line, col,
                          "could not infer generic parameter '$"ST_sv_fmt
                          "' for call to '"ST_sv_fmt"'", ST_sv_args(g),
                          ST_sv_args(tmpl->name));
            ST_diag_note_in_file(se, tmpl->file, tmpl->line, tmpl->col,
                                 "'" ST_sv_fmt"' is declared here", ST_sv_args(tmpl->name));
            return NULL;
        }
        ST_da_append_arena(se->arena, &args, bound);
    }

    ST_string_t mangled = ST_ty_mangle_instance_name(se->arena, tmpl->name, &args);
    {
        // Two different templates sharing a name (arity-based overloads, see
        // ST_select_fn_template) can end up bound to identical generic type
        // arguments
        ST_syms_t *ovl = ST_overload_find(se, tmpl->name);
        if (ovl && ovl->count > 1) {
            char buf[64];
            int n = snprintf(buf, sizeof(buf), "$a%u",
                             tmpl->fn.sig.params.count - tmpl->fn.sig.wheres.count);
            // Overloads of the same arity (e.g. 'slice([]$T, ...)' and 'slice(*[]$T, ...)')
            // would still mangle identically; add the template's index in the overload
            // list so each gets its own instance instead of reusing the first one.
            u32 tmpl_idx = 0, same_arity = 0;
            for (u32 k = 0; k < ovl->count; k++) {
                ST_decl_t *od = ovl->items[k]->decl;
                if (!od || od->kind != ST_DE_FN || !od->fn.sig.generics.count)
                    continue;
                if (od->fn.sig.params.count - od->fn.sig.wheres.count ==
                    tmpl->fn.sig.params.count - tmpl->fn.sig.wheres.count)
                    same_arity++;
                if (od == tmpl)
                    tmpl_idx = k;
            }
            if (same_arity > 1)
                n += snprintf(buf + n, sizeof(buf) - (u32)n, "$o%u", tmpl_idx);
            u8 *combined = ST_arena_push(se->arena, mangled.len + (u32)n);
            memcpy(combined, mangled.data, mangled.len);
            memcpy(combined + mangled.len, buf, (u32)n);
            mangled = (ST_string_t){.data = combined, .len = mangled.len + (u32)n};
        }
    }
    if (has_pack && args.count == 0) {
        char buf[600];
        int n = snprintf(buf, sizeof(buf), ST_sv_fmt "$0pack", ST_sv_args(mangled));
        u8 *nb = ST_arena_push(se->arena, (u32)n);
        memcpy(nb, buf, (u32)n);
        mangled = (ST_string_t){.data = nb, .len = (u32)n};
    }
    if (has_bound_str) {
        u64 h = 1469598103934665603ULL;
        ST_forrange(0, bound_str_value.len) {
            h ^= (u64)bound_str_value.data[i];
            h *= 1099511628211ULL;
        }
        char buf[700];
        int n = snprintf(buf, sizeof(buf), ST_sv_fmt "$s%llx", ST_sv_args(mangled),
                         (unsigned long long)h);
        u8 *nb = ST_arena_push(se->arena, (u32)n);
        memcpy(nb, buf, (u32)n);
        mangled = (ST_string_t){.data = nb, .len = (u32)n};
    }
    if (where_syms.count) {
        u32 total = mangled.len;
        ST_forrange(0, where_syms.count)
            total += 2 + where_syms.items[i].len;
        u8 *nb = ST_arena_push(se->arena, total);
        memcpy(nb, mangled.data, mangled.len);
        u32 off = mangled.len;
        ST_forrange(0, where_syms.count) {
            nb[off++] = '$';
            nb[off++] = 'w';
            memcpy(nb + off, where_syms.items[i].data, where_syms.items[i].len);
            off += where_syms.items[i].len;
        }
        mangled = (ST_string_t){.data = nb, .len = off};
    }
    ST_ht_generic_t key = { .tag = mangled.data, .size = mangled.len };
    ST_sym_t *existing = ST_ht_get(&se->fn_instantiations, key).tag;
    if (existing)
        return existing;

    if (se->n_fn_instances >= ST_MAX_FN_INSTANCE) {
        ST_diag_error(&se->diag, line, col,
                      "too many generic function instantiations (limit %u); "
                      "likely runaway recursive instantiation of '"ST_sv_fmt"'",
                      ST_MAX_FN_INSTANCE, ST_sv_args(tmpl->name));
        return NULL;
    }
    se->n_fn_instances++;
    ST_decl_t *inst = ST_decl_new(se->arena, ST_DE_FN, tmpl->line, tmpl->col);
    inst->name = mangled;
    inst->file = tmpl->file;
    inst->is_pub = tmpl->is_pub;
    if (tmpl->fn.decl_block_id) {
        inst->display_name = ST_decl_display_name(tmpl);
        inst->fn.decl_block_id = tmpl->fn.decl_block_id;
    }
    inst->fn.sig = ST_clone_fn_sig(se->arena, &tmpl->fn.sig);
    inst->fn.sig.generics = (ST_strings_t){0};
    inst->fn.is_prototype = tmpl->fn.is_prototype;
    inst->fn.is_method = tmpl->fn.is_method;
    inst->fn.self_te = tmpl->fn.self_te;
    inst->fn.where_static_params = where_params;
    inst->fn.where_static_syms = where_syms;
    inst->fn.body = ST_clone_body(se->arena, &tmpl->fn.body);

    inst->fn.has_bound_str = has_bound_str;
    inst->fn.bound_str_param = bound_str_param;
    inst->fn.bound_str_value = bound_str_value;
    inst->fn.has_call_site = 1;
    inst->fn.call_file = se->diag.file;
    inst->fn.call_line = line;
    inst->fn.call_col = col;

    if (pack_idx >= 0) {
        ST_param_t pack_param = inst->fn.sig.params.items[pack_idx];
        inst->fn.sig.params.count = (u32)pack_idx;
        for (u32 j = 0; j < n_pack_args; j++) {
            ST_param_t p = {0};
            p.name = ST_pack_param_name(se, pack_param.name, j);
            p.line = pack_param.line;
            p.col = pack_param.col;
            p.te = ST_pack_elem_te(se, pack_param.te, j);
            ST_da_append_arena(se->arena, &inst->fn.sig.params, p);
        }
        inst->fn.had_pack = 1;
        inst->fn.pack_name = pack_param.name;
        inst->fn.pack_count = n_pack_args;
    }

    {
        ST_params_t kept = {0};
        ST_forrange(0, inst->fn.sig.params.count)
            if (!inst->fn.sig.params.items[i].is_type_param)
                ST_da_append_arena(se->arena, &kept, inst->fn.sig.params.items[i]);
        inst->fn.sig.params = kept;
    }

    ST_ht_t *pb = ST_arena_push_zeroed(se->arena, sizeof(*pb));
    *pb = *bindings;

    ST_sym_t *sym = ST_sym_new(se, ST_SYM_FN, mangled, inst, NULL, tmpl->line, tmpl->col);
    inst->sema_sym = sym;
    sym->generic_bindings = pb;
    sym->template_name = tmpl->name;

    ST_ht_generic_t *hk = ST_arena_push(se->arena, sizeof(*hk));
    hk->tag = mangled.data;
    hk->size = mangled.len;

    ST_ht_set(&se->fn_instantiations, hk, (ST_ht_generic_t){ .tag = sym, .size = 0});
    ST_sym_insert(se, &se->globals, sym);

    ST_ht_t *save_b = se->generic_bindings;
    b8 save_s = se->stamp_tyexprs;
    se->generic_bindings = pb;
    se->stamp_tyexprs = 1;

    ST_build_fn_ty(se, sym, &inst->fn.sig);
    se->stamp_tyexprs = save_s;
    se->generic_bindings = save_b;

    if (se->prog && !se->in_standin)
        ST_da_append_arena(se->arena, &se->prog->decls, inst);

    if (!se->in_standin && ST_template_has_row(tmpl) && !ST_row_template_pure(tmpl))
        ST_queue_standin(se, tmpl, pb, has_pack, n_pack_args, has_bound_str, bound_str_param,
                         bound_str_value);

    return sym;
}

static u32 ST_align_up(u32 x, u32 a) {
    if (a < 2)
        return x;
    return (x + a - 1) & ~(a - 1);
}

static void ST_complete_struct(ST_sema_t *se, ST_ty_t *t) {
    ST_decl_t *d = t->decl;
    b8 packed = d->struct_.packing == ST_PACK_PACKED;
    b8 is_union = d->struct_.is_union;
    u32 off = 0, align = 1, max_size = 0;

    ST_forrange(0, d->struct_.fields.count) {
        ST_field_spec_t *f = &d->struct_.fields.items[i];
        ST_ty_t *ft = NULL;
        if (f->te)
            ft = ST_resolve_tyexpr(se, f->te);
        else if (f->anon)
            ft = ST_ty_for_decls(&se->tys, f->anon);
        if (!ft)
            continue;

        ST_complete_ty(se, ft);
        u32 a = packed ? 1 : (ft->align ? ft->align : 1);

        if (is_union) {
            // C union layout: every field starts at offset 0, the size is that of
            // the largest field rounded up to the strictest alignment
            ST_ty_field_t field = {.name = f->name, .ty = ft, .offset = 0};
            ST_da_append_arena(se->arena, &t->fields, field);
            if (ft->size > max_size)
                max_size = ft->size;
            if (a > align)
                align = a;
            continue;
        }

        off = ST_align_up(off, a);

        ST_ty_field_t field = {.name = f->name, .ty = ft, .offset = off};
        ST_da_append_arena(se->arena, &t->fields, field);

        off += ft->size;
        if (a > align)
            align = a;
    }
    t->align = align;
    t->size = ST_align_up(is_union ? max_size : off, align);
}

static void ST_complete_tag_union(ST_sema_t *se, ST_ty_t *t) {
    ST_decl_t *d = t->decl;
    u32 max = 0;
    if (d->tag_union.generics.count) {
        t->align = 8;
        t->size = 8;
        return;
    }
    ST_forrange(0, d->tag_union.variants.count) {
        ST_variant_spec_t *v = &d->tag_union.variants.items[i];
        ST_ty_t *pt = v->payload ? ST_resolve_tyexpr(se, v->payload) : NULL;
        ST_da_append_arena(se->arena, &t->variant_tys, pt);
        if (!pt)
            continue;
        ST_complete_ty(se, pt);
        if (pt->size > max)
            max = pt->size;
    }
    t->align = 8;
    t->size = 8 + ST_align_up(max, 8);
}

static void ST_complete_ty(ST_sema_t *se, ST_ty_t *t) {
    if (!ST_ty_is_layout(t))
        return;
    if (t->state == ST_TY_STATE_DONE)
        return;
    if (t->state == ST_TY_STATE_COMPUTING) {
        ST_string_t save_file, save_src;
        ST_diag_switch_file(se, t->decl->file, &save_file, &save_src);
        ST_diag_error(&se->diag, t->decl->line, t->decl->col,
                      "recursive type '" ST_sv_fmt "' has infinite size",
                      ST_sv_args(ST_decl_display_name(t->decl)));
        ST_diag_note(&se->diag, t->decl->line, t->decl->col,
                     "break the cycle with a pointer, e.g. '*" ST_sv_fmt "'",
                     ST_sv_args(ST_decl_display_name(t->decl)));
        ST_diag_restore_file(se, save_file, save_src);
        t->state = ST_TY_STATE_DONE;
        return;
    }
    t->state = ST_TY_STATE_COMPUTING;
    if (t->kind == ST_TY_STRUCT)
        ST_complete_struct(se, t);
    else
        ST_complete_tag_union(se, t);
    if (t->state != ST_TY_STATE_DONE)
        t->state = ST_TY_STATE_DONE;
}

static ST_ty_t *ST_ty_of_const(ST_sema_t *se, ST_sym_t *sym) {
    if (sym->t)
        return sym->t;
    if (!sym->decl || sym->decl->kind != ST_DE_CONST)
        return NULL;
    if (ST_const_depth > 128) {
        ST_diag_error(&se->diag, sym->line, sym->col,
                      "constant '" ST_sv_fmt "' is defined in terms of itself",
                      ST_sv_args(sym->name));
        return NULL;
    }
    ST_const_depth++;
    ST_ty_t *vt = ST_type_expr(se, sym->decl->const_.value);
    if (sym->decl->const_.te) {
        ST_ty_t *at = ST_resolve_tyexpr(se, sym->decl->const_.te);
        if (at && vt && !ST_ty_coerces(se, vt, at))
            ST_diag_error(&se->diag, sym->decl->const_.value->line, sym->decl->const_.value->col,
                          "constant '" ST_sv_fmt "' is declared as '%s', but its value is '%s'",
                          ST_sv_args(sym->name), ST_tstr(se, at), ST_tstr(se, vt));
        sym->t = at ? at : vt;
    } else {
        sym->t = vt;
    }
    ST_const_depth--;
    return sym->t;
}

// ---------------------------------------------------------------------------------------
// Closures: lambdas (and nested fns) with a capture list, 'fn(..) |x, &y| { .. }'.
//
// The parser hoists every lambda to a top-level function and leaves an identifier naming
// it. That is all a lambda without a capture list needs. With one, the identifier is
// rewritten here, when the enclosing function is checked and the types of the captured
// variables are known:
//
//   * a struct 'NAME$env' is synthesized, one field per captured variable: the value for
//     'x', a pointer to the variable for '&y';
//   * the hoisted function gets that struct as a new first parameter. For a capture 'x' its
//     body starts with 'x := env.x;', a copy only it can see. For '&y' every use of 'y' in
//     the body becomes '*env.y', so the original is read and written;
//   * the lambda expression becomes the literal 'NAME$env { x = x, y = &y }';
//   * calling a value of such a struct type, 'f(3)', becomes 'NAME(f, 3)'.
//
// A closure is an ordinary struct value: it can be copied, stored in locals and passed to
// generic ('$T') parameters. It is *not* a function pointer, so it can't be passed where
// a 'fn(..)' type is expected. A '&y' capture points into the frame that wrote the
// lambda, so the closure must not outlive that function.
// ---------------------------------------------------------------------------------------
static void ST_build_fn_ty(ST_sema_t *se, ST_sym_t *sym, ST_fn_sig_t *sig);

typedef struct {
    ST_sema_t *se;
    ST_strings_t declared; // locals the body declares, in textual order so far
    ST_strings_t refs;     // '&y' captures: uses become '*env.y'
    ST_strings_t vals;     // 'x' captures: read only
    ST_tys_t val_tys;
    ST_string_t env;       // name of the hidden parameter
    u32 errors;
    u32 tmp;
} ST_lam_rw_t;

static b8 ST_lam_has(ST_strings_t *l, ST_string_t n) {
    ST_forrange(0, l->count) if (ST_string_eq(l->items[i], n)) return 1;
    return 0;
}

static void ST_lam_declare(ST_lam_rw_t *c, ST_string_t n) {
    if (n.len && !ST_lam_has(&c->declared, n))
        ST_da_append_arena(c->se->arena, &c->declared, n);
}

static void ST_lam_rw_expr(ST_lam_rw_t *c, ST_expr_t *e);
static void ST_lam_rw_stmt(ST_lam_rw_t *c, ST_stmt_t *s);

static void ST_lam_rw_stmts(ST_lam_rw_t *c, ST_stmts_t *b) {
    ST_forrange(0, b->count) ST_lam_rw_stmt(c, b->items[i]);
}

static void ST_lam_cap_error(ST_lam_rw_t *c, u32 line, u32 col, ST_string_t name) {
    ST_diag_error(&c->se->diag, line, col,
                  "'" ST_sv_fmt "' is captured by value here, so assigning to it changes only the "
                  "lambda's own copy",
                  ST_sv_args(name));
    ST_diag_note(&c->se->diag, line, col,
                 "capture it by reference to modify the original: '|&" ST_sv_fmt "|'",
                 ST_sv_args(name));
    c->errors++;
}

enum { ST_LAM_VALUE, ST_LAM_MEMORY, ST_LAM_UNKNOWN, ST_LAM_NONE };

static b8 ST_lam_field_ty(ST_sema_t *se, ST_ty_t *t, ST_string_t name, ST_ty_t **out) {
    if (!t || t->kind != ST_TY_STRUCT)
        return 0;
    ST_complete_ty(se, t);
    ST_forrange(0, t->fields.count) {
        if (ST_string_eq(t->fields.items[i].name, name)) {
            *out = t->fields.items[i].ty;
            return 1;
        }
    }
    return 0;
}

static u32 ST_lam_chain(ST_lam_rw_t *c, ST_expr_t *e, ST_ty_t **t, ST_expr_t **root) {
    switch (e->kind) {
        case ST_EX_IDENT:
        *root = e;
        if (ST_lam_has(&c->declared, e->name))
            return ST_LAM_NONE;
        ST_forrange(0, c->vals.count) {
            if (ST_string_eq(c->vals.items[i], e->name)) {
                *t = c->val_tys.items[i];
                return ST_LAM_VALUE;
            }
        }
        return ST_LAM_NONE;
        case ST_EX_FIELD: {
            u32 r = ST_lam_chain(c, e->field.base, t, root);
            if (r != ST_LAM_VALUE)
                return r;
            if (*t && (*t)->kind == ST_TY_PTR)
                return ST_LAM_MEMORY;
            return ST_lam_field_ty(c->se, *t, e->field.name, t) ? ST_LAM_VALUE : ST_LAM_UNKNOWN;
        }
        case ST_EX_INDEX: {
            u32 r = ST_lam_chain(c, e->index.base, t, root);
            if (r != ST_LAM_VALUE)
                return r;
            if (!*t)
                return ST_LAM_UNKNOWN;
            if ((*t)->kind == ST_TY_PTR || (*t)->kind == ST_TY_SLICE ||
                (*t)->kind == ST_TY_DYN_ARRAY)
                return ST_LAM_MEMORY;
            if ((*t)->kind == ST_TY_ARRAY) {
                *t = (*t)->inner;
                return ST_LAM_VALUE;
            }
            return ST_LAM_UNKNOWN;
        }
        case ST_EX_UNARY:
        return ST_LAM_MEMORY;
        default:
        return ST_LAM_NONE;
    }
}

static void ST_lam_check_assign(ST_lam_rw_t *c, ST_expr_t *lhs) {
    ST_ty_t *t = NULL;
    ST_expr_t *root = NULL;
    u32 r = ST_lam_chain(c, lhs, &t, &root);
    if (r == ST_LAM_VALUE || r == ST_LAM_UNKNOWN)
        ST_lam_cap_error(c, lhs->line, lhs->col, root->name);
}

static ST_stmt_t *ST_lam_assign_stmt(ST_lam_rw_t *c, ST_expr_t *lhs, ST_expr_t *rhs, u32 line,
                                     u32 col) {
    ST_stmt_t *a = ST_stmt_new(c->se->arena, ST_ST_ASSIGN, line, col);
    a->assign.lhs = lhs;
    a->assign.op = (ST_string_t){.data = (u8 *)"=", .len = 1};
    a->assign.rhs = rhs;
    return a;
}

static void ST_lam_split_multi(ST_lam_rw_t *c, ST_stmt_t *s) {
    u32 n = s->multi.n_names;
    b8 from_call = n > 1 && s->multi.values.count == 1 && s->multi.values.items[0]->kind == ST_EX_CALL;
    if (!from_call && s->multi.values.count != n) {
        ST_diag_error(&c->se->diag, s->line, s->col, "expected %u value%s, got %u", n,
                      n == 1 ? "" : "s", s->multi.values.count);
        c->errors++;
        return;
    }
    u32 line = s->line, col = s->col;
    ST_string_t *names = s->multi.names;
    ST_exprs_t values = s->multi.values;
    u32 id = ++c->tmp;

    ST_string_t *tmps = ST_arena_push(c->se->arena, sizeof(*tmps) * n);
    ST_forrange(0, n) {
        char buf[48];
        int len = snprintf(buf, sizeof buf, "lambda$m%u_%u", id, i);
        u8 *nb = ST_arena_push(c->se->arena, (u32)len);
        memcpy(nb, buf, (u32)len);
        tmps[i] = (ST_string_t){.data = nb, .len = (u32)len};
    }

    ST_stmts_t blk = {0};
    ST_stmt_t *bind = ST_stmt_new(c->se->arena, ST_ST_MULTI_BIND, line, col);
    bind->multi.names = tmps;
    bind->multi.n_names = n;
    bind->multi.values = values;
    bind->multi.declare = 1;
    ST_da_append_arena(c->se->arena, &blk, bind);

    ST_forrange(0, n) {
        ST_expr_t *lhs = ST_expr_new(c->se->arena, ST_EX_IDENT, line, col);
        lhs->name = names[i];
        ST_lam_rw_expr(c, lhs);
        ST_expr_t *rhs = ST_expr_new(c->se->arena, ST_EX_IDENT, line, col);
        rhs->name = tmps[i];
        ST_da_append_arena(c->se->arena, &blk, ST_lam_assign_stmt(c, lhs, rhs, line, col));
    }
    s->kind = ST_ST_BLOCK;
    s->block = blk;
}

static void ST_lam_rw_expr(ST_lam_rw_t *c, ST_expr_t *e) {
    if (!e)
        return;
    switch (e->kind) {
        case ST_EX_IDENT: {
            ST_sym_t *g = ST_sym_find_in(&c->se->globals, e->name);
            if (g && g->kind == ST_SYM_FN && g->decl && g->decl->kind == ST_DE_FN &&
                g->decl->fn.is_lambda) {
                // a lambda written inside this one: what it captures is read here, so
                // 'src' is in this body's terms and may need the same rewriting
                ST_forrange(0, g->decl->fn.caps.count) ST_lam_rw_expr(c, g->decl->fn.caps.items[i].src);
                return;
            }
            if (ST_lam_has(&c->refs, e->name) && !ST_lam_has(&c->declared, e->name)) {
                ST_expr_t *base = ST_expr_new(c->se->arena, ST_EX_IDENT, e->line, e->col);
                base->name = c->env;
                ST_expr_t *fld = ST_expr_new(c->se->arena, ST_EX_FIELD, e->line, e->col);
                fld->field.base = base;
                fld->field.name = e->name;
                u32 line = e->line, col = e->col;
                memset(e, 0, sizeof *e);
                e->kind = ST_EX_UNARY;
                e->line = line;
                e->col = col;
                e->unary.op = (ST_string_t){.data = (u8 *)"*", .len = 1};
                e->unary.operand = fld;
            }
            return;
        }
        case ST_EX_UNARY:
        ST_lam_rw_expr(c, e->unary.operand);
        return;
        case ST_EX_BINARY:
        ST_lam_rw_expr(c, e->bin.l);
        ST_lam_rw_expr(c, e->bin.r);
        return;
        case ST_EX_CALL:
        ST_lam_rw_expr(c, e->call.callee);
        ST_forrange(0, e->call.args.count) ST_lam_rw_expr(c, e->call.args.items[i].value);
        return;
        case ST_EX_FIELD:
        ST_lam_rw_expr(c, e->field.base);
        return;
        case ST_EX_INDEX:
        ST_lam_rw_expr(c, e->index.base);
        ST_lam_rw_expr(c, e->index.index);
        return;
        case ST_EX_CAST:
        ST_lam_rw_expr(c, e->cast.operand);
        return;
        case ST_EX_STRUCT_LIT:
        ST_forrange(0, e->struct_lit.inits.count) ST_lam_rw_expr(c, e->struct_lit.inits.items[i].value);
        return;
        case ST_EX_SIZEOF:
        case ST_EX_TYPEOF:
        case ST_EX_TYPEINFO:
        case ST_EX_KIND:
        case ST_EX_CSTR:
        case ST_EX_FIELDS:
        ST_lam_rw_expr(c, e->tyop.operand);
        return;
        case ST_EX_COMP_ERROR:
        ST_forrange(0, e->comp_error.args.count) ST_lam_rw_expr(c, e->comp_error.args.items[i]);
        return;
        case ST_EX_STR_FROM_RAW:
        ST_lam_rw_expr(c, e->str_from_raw.ptr);
        ST_lam_rw_expr(c, e->str_from_raw.len);
        return;
        default:
        return;
    }
}

static void ST_lam_rw_stmt(ST_lam_rw_t *c, ST_stmt_t *s) {
    if (!s)
        return;
    switch (s->kind) {
        case ST_ST_EXPR:
        case ST_ST_PACK_EXPAND:
        ST_lam_rw_expr(c, s->expr);
        return;
        case ST_ST_DECL:
        ST_lam_rw_expr(c, s->decl.init); // 'x := x + 1' reads the captured 'x'
        ST_lam_declare(c, s->decl.name);
        return;
        case ST_ST_ASSIGN:
        ST_lam_check_assign(c, s->assign.lhs);
        ST_lam_rw_expr(c, s->assign.lhs);
        ST_lam_rw_expr(c, s->assign.rhs);
        return;
        case ST_ST_MULTI_BIND:
        ST_forrange(0, s->multi.values.count) ST_lam_rw_expr(c, s->multi.values.items[i]);
        if (s->multi.declare) {
            ST_forrange(0, s->multi.n_names) ST_lam_declare(c, s->multi.names[i]);
        } else {
            b8 any_ref = 0;
            ST_forrange(0, s->multi.n_names) {
                ST_string_t n = s->multi.names[i];
                if (ST_lam_has(&c->declared, n))
                    continue;
                if (ST_lam_has(&c->vals, n))
                    ST_lam_cap_error(c, s->line, s->col, n);
                else if (ST_lam_has(&c->refs, n))
                    any_ref = 1;
            }
            if (any_ref)
                ST_lam_split_multi(c, s);
        }
        return;
        case ST_ST_IF:
        ST_lam_rw_expr(c, s->if_.cond);
        ST_lam_rw_stmts(c, &s->if_.then_body);
        ST_lam_rw_stmt(c, s->if_.else_stmt);
        return;
        case ST_ST_SWITCH:
        ST_lam_rw_expr(c, s->switch_.cond);
        ST_forrange(0, s->switch_.cases.count) {
            ST_case_t *cs = &s->switch_.cases.items[i];
            for (u32 k = 0; k < cs->values.count; k++)
                ST_lam_rw_expr(c, cs->values.items[k]);
            ST_lam_rw_stmts(c, &cs->body);
        }
        return;
        case ST_ST_WHILE:
        ST_lam_rw_expr(c, s->while_.cond);
        ST_lam_rw_stmts(c, &s->while_.body);
        return;
        case ST_ST_FOR_RANGE:
        ST_lam_rw_expr(c, s->for_range.lo);
        ST_lam_rw_expr(c, s->for_range.hi);
        ST_lam_declare(c, s->for_range.iter);
        ST_lam_rw_stmts(c, &s->for_range.body);
        return;
        case ST_ST_FOR_ARRAY:
        ST_lam_rw_expr(c, s->for_array.target);
        ST_lam_declare(c, s->for_array.iter);
        ST_lam_declare(c, s->for_array.spec_iter);
        ST_lam_rw_stmts(c, &s->for_array.body);
        return;
        case ST_ST_RETURN:
        ST_forrange(0, s->ret.values.count) ST_lam_rw_expr(c, s->ret.values.items[i]);
        return;
        case ST_ST_BLOCK:
        case ST_ST_EXPANSION:
        case ST_ST_SPLICE:
        case ST_ST_COMPTIME_BLOCK:
        ST_lam_rw_stmts(c, &s->block);
        return;
        case ST_ST_DEFER:
        ST_lam_rw_stmt(c, s->defer_stmt);
        return;
        default:
        return;
    }
}

static ST_string_t ST_lam_cstr(const char *c) {
    return (ST_string_t){.data = (u8 *)c, .len = (u32)strlen(c)};
}

static ST_string_t ST_lam_cstr_n(ST_sema_t *se, const char *c, int n) {
    u8 *nb = ST_arena_push(se->arena, (u32)n);
    memcpy(nb, c, (u32)n);
    return (ST_string_t){.data = nb, .len = (u32)n};
}

static ST_tyexpr_t *ST_lam_te_from_ty(ST_sema_t *se, ST_ty_t *t, u32 line, u32 col) {
    ST_tyexpr_t *te = NULL;
    switch (t->kind) {
        case ST_TY_PTR:
        te = ST_tyexpr_new(se->arena, ST_TE_PTR, line, col);
        te->inner = ST_lam_te_from_ty(se, t->inner, line, col);
        break;
        case ST_TY_ARRAY: {
            te = ST_tyexpr_new(se->arena, ST_TE_ARRAY, line, col);
            ST_expr_t *n = ST_expr_new(se->arena, ST_EX_INT, line, col);
            n->ival = (i64)t->count;
            n->ty = se->tys.untyped_int;
            te->count_expr = n;
            te->inner = ST_lam_te_from_ty(se, t->inner, line, col);
            break;
        }
        case ST_TY_SLICE:
        te = ST_tyexpr_new(se->arena, ST_TE_ARRAY, line, col);
        te->inner = ST_lam_te_from_ty(se, t->inner, line, col);
        break;
        case ST_TY_DYN_ARRAY:
        te = ST_tyexpr_new(se->arena, ST_TE_ARRAY, line, col);
        te->is_dynamic = 1;
        te->inner = ST_lam_te_from_ty(se, t->inner, line, col);
        break;
        case ST_TY_FN:
        te = ST_tyexpr_new(se->arena, ST_TE_FN, line, col);
        ST_forrange(0, t->params.count)
            ST_da_append_arena(se->arena, &te->fn_params,
                               ST_lam_te_from_ty(se, t->params.items[i], line, col));
        ST_forrange(0, t->rets.count)
            ST_da_append_arena(se->arena, &te->fn_rets,
                               ST_lam_te_from_ty(se, t->rets.items[i], line, col));
        te->fn_is_variadic = t->is_variadic;
        te->fn_has_any_pack = t->has_any_pack;
        te->fn_is_noreturn = t->is_noreturn;
        break;
        case ST_TY_STRUCT:
        case ST_TY_ENUM:
        case ST_TY_TAG_UNION:
        te = ST_tyexpr_new(se->arena, ST_TE_NAME, line, col);
        te->name = t->decl ? t->decl->name : ST_lam_cstr("capture");
        break;
        default:
        te = ST_tyexpr_new(se->arena, ST_TE_NAME, line, col);
        te->name = ST_lam_cstr(ST_ty_cstr(se->arena, t));
        break;
    }
    te->resolved = t;
    te->pinned = 1;
    return te;
}

static ST_tyexpr_t *ST_lam_pin_te(ST_sema_t *se, ST_ty_t *t, ST_string_t name, u32 line, u32 col) {
    ST_tyexpr_t *te = ST_tyexpr_new(se->arena, ST_TE_NAME, line, col);
    te->name = name;
    te->resolved = t;
    te->pinned = 1;
    return te;
}

// 'e' is an identifier naming the lambda 'lam', written in the enclosing function. If the
// lambda has a capture list, rewrites 'e' into the closure literal and returns 1. Returns 0
// for a plain lambda (a function pointer), and also, after reporting an error, when the
// closure can't be built; 'lambda_done' stays 0 then so the body isn't checked against a
// signature it was never given.
static ST_decl_t *ST_lambda_instance(ST_sema_t *se, ST_decl_t *lam) {
    ST_decl_t *d = ST_decl_new(se->arena, ST_DE_FN, lam->line, lam->col);
    char buf[512];
    int n = snprintf(buf, sizeof buf, ST_sv_fmt "$i%u", ST_sv_args(lam->name),
                     se->prog ? se->prog->decls.count : 0);
    d->name = ST_lam_cstr_n(se, buf, n);
    d->file = lam->file;
    d->display_name = lam->display_name;
    d->fn.is_lambda = 1;
    d->fn.decl_block_id = lam->fn.decl_block_id;
    d->fn.sig = ST_clone_fn_sig(se->arena, &lam->fn.sig);
    d->fn.body = ST_clone_body(se->arena, &lam->fn.body);
    ST_forrange(0, lam->fn.caps.count) {
        ST_capture_t cp = lam->fn.caps.items[i];
        cp.src = ST_clone_expr(se->arena, cp.src);
        if (cp.te)
            cp.te = ST_clone_tyexpr(se->arena, cp.te);
        ST_da_append_arena(se->arena, &d->fn.caps, cp);
    }
    ST_sym_t *sym = ST_sym_new(se, ST_SYM_FN, d->name, d, NULL, lam->line, lam->col);
    d->sema_sym = sym;
    sym->generic_bindings = se->generic_bindings;
    ST_sym_insert(se, &se->globals, sym);
    b8 save_stamp = se->stamp_tyexprs;
    se->stamp_tyexprs = 1;
    ST_build_fn_ty(se, sym, &d->fn.sig);
    se->stamp_tyexprs = save_stamp;
    if (se->prog)
        ST_da_append_arena(se->arena, &se->prog->decls, d);
    return d;
}

static b8 ST_lambda_analyze(ST_sema_t *se, ST_expr_t *e, ST_decl_t **plam) {
    ST_decl_t *lam = *plam;
    ST_captures_t *caps = &lam->fn.caps;
    if (!caps->count) {
        lam->fn.lambda_done = 1;
        return 0;
    }
    if (se->in_standin)
        return 0;
    if (lam->fn.sig.is_comptime) {
        ST_diag_error(&se->diag, e->line, e->col,
                      "a lambda with a capture list can't be used in a #comptime scope yet");
        ST_diag_note(&se->diag, e->line, e->col,
                     "a closure is a struct passed to its function by value, and the #comptime VM "
                     "can't pass struct arguments to functions yet; pass what it needs as parameters");
        return 0;
    }
    if (se->generic_bindings) {
        lam = ST_lambda_instance(se, lam);
        lam->fn.sig.generics.count = 0; // its generics were the enclosing fn's, now bound
        e->name = lam->name;
        *plam = lam;
        caps = &lam->fn.caps;
    }

    ST_lam_rw_t rw = {.se = se, .env = ST_lam_cstr("lambda$env")};
    ST_tys_t cap_tys = {0};
    ST_forrange(0, caps->count) {
        ST_capture_t *cp = &caps->items[i];
        ST_forrange(0, lam->fn.sig.params.count) {
            if (ST_string_eq(lam->fn.sig.params.items[i].name, cp->name)) {
                ST_diag_error(&se->diag, cp->line, cp->col,
                              "'" ST_sv_fmt "' is both a parameter and a capture of this lambda",
                              ST_sv_args(cp->name));
                return 0;
            }
        }
        if (cp->is_init) {
            // 'name: type = value': nothing to look up, the closure gets its own copy of the value
            ST_ty_t *vt = cp->te ? ST_resolve_tyexpr(se, cp->te) : ST_type_expr(se, cp->src);
            if (!vt)
                return 0; // its own error was already reported
            vt = ST_ty_defaulted(se, vt);
            ST_da_append_arena(se->arena, &cap_tys, vt);
            ST_da_append_arena(se->arena, &rw.vals, cp->name);
            ST_da_append_arena(se->arena, &rw.val_tys, vt);
            continue;
        }
        ST_sym_t *v = ST_sym_find(se, cp->name);
        if (!v || v->kind != ST_SYM_VAR) {
            ST_diag_error(&se->diag, cp->line, cp->col,
                          v ? "'" ST_sv_fmt "' can't be captured: it is not a variable of the enclosing function"
                            : "'" ST_sv_fmt "' is in the capture list but no such variable is in scope",
                          ST_sv_args(cp->name));
            return 0;
        }
        if (!v->t)
            return 0; // its own error was already reported
        ST_ty_t *vt = ST_ty_defaulted(se, v->t);
        ST_da_append_arena(se->arena, &cap_tys, cp->by_ref ? ST_ty_ptr(&se->tys, vt) : vt);
        if (cp->by_ref) {
            ST_da_append_arena(se->arena, &rw.refs, cp->name);
        } else {
            ST_da_append_arena(se->arena, &rw.vals, cp->name);
            ST_da_append_arena(se->arena, &rw.val_tys, vt);
        }
    }

    // the body: '&y' uses become '*env.y'; assignments to a by-value capture are errors
    ST_forrange(0, lam->fn.sig.params.count) ST_lam_declare(&rw, lam->fn.sig.params.items[i].name);
    ST_lam_rw_stmts(&rw, &lam->fn.body);
    if (rw.errors)
        return 0;
    lam->fn.lambda_done = 1;

    // the environment struct
    ST_decl_t *sd = ST_decl_new(se->arena, ST_DE_STRUCT, lam->line, lam->col);
    char buf[512];
    int n = snprintf(buf, sizeof buf, ST_sv_fmt "$env", ST_sv_args(lam->name));
    u8 *nb = ST_arena_push(se->arena, (u32)n);
    memcpy(nb, buf, (u32)n);
    sd->name = (ST_string_t){.data = nb, .len = (u32)n};
    sd->display_name = ST_lam_cstr("closure");
    sd->file = lam->file;
    sd->struct_.closure_fn = lam->name;
    ST_forrange(0, caps->count) if (caps->items[i].by_ref) sd->struct_.closure_ref = 1;
    ST_forrange(0, caps->count) {
        ST_field_spec_t f = {.name = caps->items[i].name, .line = caps->items[i].line,
                             .col = caps->items[i].col};
        f.te = ST_lam_te_from_ty(se, cap_tys.items[i], f.line, f.col);
        ST_da_append_arena(se->arena, &sd->struct_.fields, f);
    }
    ST_ty_t *env_ty = ST_ty_for_decls(&se->tys, sd);
    ST_sym_t *env_sym = ST_sym_new(se, ST_SYM_TYPE, sd->name, sd, env_ty, lam->line, lam->col);
    sd->sema_sym = env_sym;
    ST_sym_insert(se, &se->types, env_sym);
    if (se->prog)
        ST_da_append_arena(se->arena, &se->prog->decls, sd);
    ST_complete_ty(se, env_ty);

    // the hoisted function: 'env' first, then 'x := env.x;' for each by-value capture
    ST_param_t ep = {.name = rw.env, .line = lam->line, .col = lam->col};
    ep.te = ST_lam_pin_te(se, env_ty, sd->name, lam->line, lam->col);
    ST_da_append_arena(se->arena, &lam->fn.sig.params, ep);
    ST_params_t *ps = &lam->fn.sig.params;
    for (u32 k = ps->count - 1; k > 0; k--) {
        ST_param_t tmp = ps->items[k];
        ps->items[k] = ps->items[k - 1];
        ps->items[k - 1] = tmp;
    }

    ST_stmts_t *body = &lam->fn.body;
    u32 n_vals = rw.vals.count;
    u32 old_count = body->count;
    ST_forrange(0, n_vals) ST_da_append_arena(se->arena, body, NULL); // grow; filled in below
    for (u32 k = old_count; k > 0; k--)
        body->items[k - 1 + n_vals] = body->items[k - 1];
    ST_forrange(0, n_vals) {
        ST_expr_t *base = ST_expr_new(se->arena, ST_EX_IDENT, lam->line, lam->col);
        base->name = rw.env;
        ST_expr_t *fld = ST_expr_new(se->arena, ST_EX_FIELD, lam->line, lam->col);
        fld->field.base = base;
        fld->field.name = rw.vals.items[i];
        ST_stmt_t *d = ST_stmt_new(se->arena, ST_ST_DECL, lam->line, lam->col);
        d->decl.name = rw.vals.items[i];
        d->decl.init = fld;
        body->items[i] = d;
    }

    if (!lam->fn.sig.generics.count) {
        b8 save_stamp = se->stamp_tyexprs;
        if (se->generic_bindings)
            se->stamp_tyexprs = 1;
        ST_sym_t *fsym = ST_sym_for_decl(se, lam);
        if (fsym)
            ST_build_fn_ty(se, fsym, &lam->fn.sig);
        ST_sym_t *gsym = ST_sym_find_in(&se->globals, lam->name);
        if (gsym && gsym != fsym)
            ST_build_fn_ty(se, gsym, &lam->fn.sig);
        se->stamp_tyexprs = save_stamp;
    }

    // the lambda expression itself: 'NAME$env { x = x, y = &y }'
    ST_field_inits_t inits = {0};
    ST_forrange(0, caps->count) {
        ST_capture_t *cp = &caps->items[i];
        ST_expr_t *v = cp->src;
        if (cp->by_ref) {
            ST_expr_t *addr = ST_expr_new(se->arena, ST_EX_UNARY, cp->line, cp->col);
            addr->unary.op = (ST_string_t){.data = (u8 *)"&", .len = 1};
            addr->unary.operand = cp->src;
            v = addr;
        }
        ST_field_init_t fi = {.name = cp->name, .value = v, .line = cp->line, .col = cp->col};
        ST_da_append_arena(se->arena, &inits, fi);
    }
    memset(&e->struct_lit, 0, sizeof e->struct_lit);
    e->kind = ST_EX_STRUCT_LIT;
    e->ty = NULL;
    e->struct_lit.type_name = sd->name;
    e->struct_lit.inits = inits;
    return 1;
}

// 'f(3)' where 'f' is a closure (or the lambda is written right there: 'fn(x) {..}(3)')
// becomes 'NAME(f, 3)'. Returns 1 if the call was rewritten.
static b8 ST_try_closure_call(ST_sema_t *se, ST_expr_t *e) {
    ST_expr_t *callee = e->call.callee;
    if (!callee || callee->kind != ST_EX_IDENT)
        return 0;
    ST_sym_t *sym = ST_sym_find_expr(se, callee);
    if (!sym)
        return 0;
    ST_string_t fn_name = {0};
    if (sym->kind == ST_SYM_VAR && sym->t && sym->t->kind == ST_TY_STRUCT && sym->t->decl &&
        sym->t->decl->kind == ST_DE_STRUCT && sym->t->decl->struct_.closure_fn.len) {
        fn_name = sym->t->decl->struct_.closure_fn;
    } else if (sym->kind == ST_SYM_FN && sym->decl && sym->decl->kind == ST_DE_FN &&
               sym->decl->fn.is_lambda && !sym->decl->fn.lambda_done) {
        ST_decl_t *ld = sym->decl;
        if (!ST_lambda_analyze(se, callee, &ld))
            return 0;
        fn_name = ld->name;
    } else {
        return 0;
    }

    ST_expr_t *env_arg = ST_arena_push(se->arena, sizeof *env_arg);
    *env_arg = *callee;
    ST_expr_t *fn_id = ST_expr_new(se->arena, ST_EX_IDENT, callee->line, callee->col);
    fn_id->name = fn_name;

    ST_args_t *args = &e->call.args;
    ST_da_append_arena(se->arena, args, (ST_arg_t){0});
    for (u32 k = args->count - 1; k > 0; k--)
        args->items[k] = args->items[k - 1];
    args->items[0] = (ST_arg_t){.value = env_arg};
    e->call.callee = fn_id;
    return 1;
}

#define ST_CLOSURE_ENV_WORDS 8

static b8 ST_ty_is_erased_closure(ST_ty_t *t) {
    return t && t->kind == ST_TY_STRUCT && t->decl && t->decl->kind == ST_DE_STRUCT &&
           t->decl->struct_.closure_erased;
}

static b8 ST_ty_is_closure_env(ST_ty_t *t) {
    return t && t->kind == ST_TY_STRUCT && t->decl && t->decl->kind == ST_DE_STRUCT &&
           t->decl->struct_.closure_fn.len;
}

static ST_ty_t *ST_closure_call_ty(ST_ty_t *erased) {
    if (!ST_ty_is_erased_closure(erased))
        return NULL;
    ST_forrange(0, erased->fields.count) {
        if (ST_string_eq_cstr(erased->fields.items[i].name, "call"))
            return erased->fields.items[i].ty;
    }
    return NULL;
}

static b8 ST_closure_sig_eq(ST_ty_t *a, u32 skip_a, ST_ty_t *b, u32 skip_b) {
    if (!a || !b || a->params.count < skip_a || b->params.count < skip_b)
        return 0;
    if (a->params.count - skip_a != b->params.count - skip_b || a->rets.count != b->rets.count)
        return 0;
    ST_forrange(0, a->params.count - skip_a) {
        if (!ST_ty_equal(a->params.items[skip_a + i], b->params.items[skip_b + i]))
            return 0;
    }
    ST_forrange(0, a->rets.count) {
        if (!ST_ty_equal(a->rets.items[i], b->rets.items[i]))
            return 0;
    }
    return 1;
}

static b8 ST_closure_coerces(ST_sema_t *se, ST_ty_t *from, ST_ty_t *to) {
    if (!from || !ST_ty_is_erased_closure(to) || from == to)
        return 0;
    ST_ty_t *call = ST_closure_call_ty(to);
    if (ST_ty_is_closure_env(from)) {
        if (from->decl->struct_.closure_ref && !to->decl->struct_.closure_ref)
            return 0;
        ST_sym_t *fs = ST_sym_find_in(&se->globals, from->decl->struct_.closure_fn);
        return fs && fs->t && ST_closure_sig_eq(call, 1, fs->t, 1);
    }
    if (ST_ty_is_erased_closure(from)) {
        if (from->decl->struct_.closure_ref && !to->decl->struct_.closure_ref)
            return 0;
        return ST_closure_sig_eq(call, 1, ST_closure_call_ty(from), 1);
    }
    if (from->kind == ST_TY_FN)
        return ST_closure_sig_eq(call, 1, from, 0);
    return 0;
}

static ST_string_t ST_syn_str(ST_sema_t *se, const char *buf, int n) {
    u8 *nb = ST_arena_push(se->arena, (u32)n);
    memcpy(nb, buf, (u32)n);
    return (ST_string_t){.data = nb, .len = (u32)n};
}

static ST_expr_t *ST_syn_ident(ST_sema_t *se, ST_string_t n, u32 line, u32 col) {
    ST_expr_t *e = ST_expr_new(se->arena, ST_EX_IDENT, line, col);
    e->name = n;
    return e;
}

static ST_expr_t *ST_syn_field(ST_sema_t *se, ST_expr_t *base, const char *name, u32 line,
                               u32 col) {
    ST_expr_t *e = ST_expr_new(se->arena, ST_EX_FIELD, line, col);
    e->field.base = base;
    e->field.name = ST_lam_cstr(name);
    return e;
}

static ST_expr_t *ST_syn_unary(ST_sema_t *se, const char *op, ST_expr_t *operand, u32 line,
                               u32 col) {
    ST_expr_t *e = ST_expr_new(se->arena, ST_EX_UNARY, line, col);
    e->unary.op = ST_lam_cstr(op);
    e->unary.operand = operand;
    return e;
}

static ST_expr_t *ST_syn_cast(ST_sema_t *se, ST_expr_t *operand, ST_ty_t *to, u32 line, u32 col) {
    ST_expr_t *e = ST_expr_new(se->arena, ST_EX_CAST, line, col);
    e->cast.operand = operand;
    e->cast.to = ST_lam_pin_te(se, to, ST_lam_cstr("cast"), line, col);
    return e;
}

static ST_expr_t *ST_syn_call(ST_sema_t *se, ST_string_t fn, ST_expr_t **args, u32 n_args, u32 line,
                              u32 col) {
    ST_expr_t *e = ST_expr_new(se->arena, ST_EX_CALL, line, col);
    e->call.callee = ST_syn_ident(se, fn, line, col);
    ST_forrange(0, n_args) ST_da_append_arena(se->arena, &e->call.args, (ST_arg_t){.value = args[i]});
    return e;
}

static ST_stmt_t *ST_syn_assign(ST_sema_t *se, ST_expr_t *lhs, ST_expr_t *rhs, u32 line, u32 col) {
    ST_stmt_t *a = ST_stmt_new(se->arena, ST_ST_ASSIGN, line, col);
    a->assign.lhs = lhs;
    a->assign.op = ST_lam_cstr("=");
    a->assign.rhs = rhs;
    return a;
}

static ST_stmt_t *ST_syn_decl(ST_sema_t *se, ST_string_t name, ST_ty_t *t, ST_expr_t *init, u32 line,
                              u32 col) {
    ST_stmt_t *d = ST_stmt_new(se->arena, ST_ST_DECL, line, col);
    d->decl.name = name;
    if (t)
        d->decl.te = ST_lam_pin_te(se, t, ST_lam_cstr("closure"), line, col);
    d->decl.init = init;
    return d;
}

static ST_stmt_t *ST_syn_return(ST_sema_t *se, ST_expr_t **vals, u32 n, u32 line, u32 col) {
    ST_stmt_t *r = ST_stmt_new(se->arena, ST_ST_RETURN, line, col);
    ST_forrange(0, n) ST_da_append_arena(se->arena, &r->ret.values, vals[i]);
    return r;
}

static ST_param_t ST_syn_param(ST_sema_t *se, const char *name, ST_ty_t *t, u32 line, u32 col) {
    ST_param_t p = {.name = ST_lam_cstr(name), .line = line, .col = col};
    p.te = ST_lam_pin_te(se, t, ST_lam_cstr("closure"), line, col);
    return p;
}

static ST_param_t ST_syn_param_n(ST_sema_t *se, const char *prefix, u32 idx, ST_ty_t *t, u32 line,
                                 u32 col) {
    char buf[48];
    int n = snprintf(buf, sizeof buf, "%s%u", prefix, idx);
    ST_param_t p = {.name = ST_syn_str(se, buf, n), .line = line, .col = col};
    p.te = ST_lam_pin_te(se, t, ST_lam_cstr("closure"), line, col);
    return p;
}

static ST_sym_t *ST_syn_register_fn(ST_sema_t *se, ST_string_t name, ST_params_t params,
                                    ST_tys_t *rets, ST_stmts_t body, ST_string_t file, u32 line,
                                    u32 col) {
    ST_decl_t *d = ST_decl_new(se->arena, ST_DE_FN, line, col);
    d->name = name;
    d->file = file;
    d->fn.is_lambda = 0;
    d->fn.closure_glue = 1;
    d->fn.sig.params = params;
    ST_forrange(0, rets->count) {
        ST_da_append_arena(se->arena, &d->fn.sig.rets,
                           ST_lam_pin_te(se, rets->items[i], ST_lam_cstr("closure"), line, col));
    }
    d->fn.body = body;
    ST_sym_t *sym = ST_sym_new(se, ST_SYM_FN, name, d, NULL, line, col);
    d->sema_sym = sym;
    ST_sym_insert(se, &se->globals, sym);
    ST_build_fn_ty(se, sym, &d->fn.sig);
    if (se->prog)
        ST_da_append_arena(se->arena, &se->prog->decls, d);
    return sym;
}

static ST_ty_t *ST_closure_erased_ty(ST_sema_t *se, ST_ty_t *sig, b8 is_ref, u32 line, u32 col) {
    if (sig->rets.count > 1) {
        ST_diag_error(&se->diag, line, col,
                      "a closure type can return at most one value, function pointers can't "
                      "return several yet");
        return NULL;
    }
    const char *mangled = ST_ty_mangle(se->arena, sig);
    char buf[512];
    int n = snprintf(buf, sizeof buf, "closure$%s%s", is_ref ? "r$" : "", mangled);
    ST_string_t name = ST_syn_str(se, buf, n);
    ST_sym_t *existing = ST_sym_find_in(&se->types, name);
    if (existing && existing->t)
        return existing->t;

    const char *shown = ST_ty_cstr(se->arena, sig);
    if (strncmp(shown, "fn", 2) == 0)
        shown += 2;
    char dbuf[512];
    int dn = snprintf(dbuf, sizeof dbuf, "closure%s%s", is_ref ? "&" : "", shown);

    ST_decl_t *sd = ST_decl_new(se->arena, ST_DE_STRUCT, line, col);
    sd->name = name;
    sd->display_name = ST_syn_str(se, dbuf, dn);
    sd->file = se->diag.file;
    sd->struct_.closure_erased = 1;
    sd->struct_.closure_ref = is_ref;

    ST_ty_t *call = ST_ty_fn_new(&se->tys);
    ST_da_append_arena(se->arena, &call->params, ST_ty_ptr(&se->tys, se->tys.prim[ST_tvoid]));
    ST_forrange(0, sig->params.count) ST_da_append_arena(se->arena, &call->params, sig->params.items[i]);
    ST_forrange(0, sig->rets.count) ST_da_append_arena(se->arena, &call->rets, sig->rets.items[i]);

    ST_field_spec_t f_call = {.name = ST_lam_cstr("call"), .line = line, .col = col};
    f_call.te = ST_lam_pin_te(se, call, ST_lam_cstr("closure"), line, col);
    ST_da_append_arena(se->arena, &sd->struct_.fields, f_call);
    ST_field_spec_t f_env = {.name = ST_lam_cstr("env"), .line = line, .col = col};
    f_env.te = ST_lam_pin_te(
        se, ST_ty_array(&se->tys, se->tys.prim[ST_tu64], ST_CLOSURE_ENV_WORDS), ST_lam_cstr("closure"),
        line, col);
    ST_da_append_arena(se->arena, &sd->struct_.fields, f_env);

    ST_ty_t *ety = ST_ty_for_decls(&se->tys, sd);
    ST_sym_t *sym = ST_sym_new(se, ST_SYM_TYPE, name, sd, ety, line, col);
    sd->sema_sym = sym;
    ST_sym_insert(se, &se->types, sym);
    if (se->prog)
        ST_da_append_arena(se->arena, &se->prog->decls, sd);
    ST_complete_ty(se, ety);
    return ety;
}

static ST_ty_t *ST_closure_plain_fn_ty(ST_sema_t *se, ST_ty_t *call) {
    ST_ty_t *f = ST_ty_fn_new(&se->tys);
    ST_forrange(1, call->params.count) ST_da_append_arena(se->arena, &f->params, call->params.items[i]);
    ST_forrange(0, call->rets.count) ST_da_append_arena(se->arena, &f->rets, call->rets.items[i]);
    return f;
}

static ST_stmt_t *ST_closure_call_stmt(ST_sema_t *se, ST_expr_t *call, ST_tys_t *rets, u32 line,
                                       u32 col, ST_stmts_t *body) {
    if (rets->count == 0) {
        ST_stmt_t *s = ST_stmt_new(se->arena, ST_ST_EXPR, line, col);
        s->expr = call;
        ST_da_append_arena(se->arena, body, s);
        return s;
    }
    if (rets->count == 1) {
        ST_expr_t *vals[1] = {call};
        ST_stmt_t *s = ST_syn_return(se, vals, 1, line, col);
        ST_da_append_arena(se->arena, body, s);
        return s;
    }
    return NULL;
}

static ST_sym_t *ST_closure_converter(ST_sema_t *se, ST_ty_t *from, ST_ty_t *to, u32 line,
                                      u32 col) {
    ST_ty_t *call = ST_closure_call_ty(to);
    ST_string_t file = se->diag.file;
    ST_string_t from_name = ST_ty_is_closure_env(from) || ST_ty_is_erased_closure(from)
                                ? from->decl->name
                                : ST_lam_cstr("fn");
    char buf[1024];
    int n = snprintf(buf, sizeof buf, ST_sv_fmt "$from$" ST_sv_fmt, ST_sv_args(to->decl->name),
                     ST_sv_args(from_name));
    ST_string_t cname = ST_syn_str(se, buf, n);
    ST_sym_t *existing = ST_sym_find_in(&se->globals, cname);
    if (existing)
        return existing;

    ST_ty_t *rets_src = call;
    ST_tys_t rets = {0};
    ST_forrange(0, rets_src->rets.count) ST_da_append_arena(se->arena, &rets, rets_src->rets.items[i]);

    ST_expr_t *r_id = NULL;
    ST_params_t cparams = {0};
    ST_stmts_t cbody = {0};
    ST_string_t r_name = ST_lam_cstr("lambda$r");
    ST_string_t c_name = ST_lam_cstr("lambda$c");
    ST_da_append_arena(se->arena, &cparams, ST_syn_param(se, "lambda$c", from, line, col));
    ST_da_append_arena(se->arena, &cbody, ST_syn_decl(se, r_name, to, NULL, line, col));

    if (ST_ty_is_erased_closure(from)) {
        ST_da_append_arena(
            se->arena, &cbody,
            ST_syn_assign(se,
                          ST_syn_field(se, ST_syn_ident(se, r_name, line, col), "call", line, col),
                          ST_syn_field(se, ST_syn_ident(se, c_name, line, col), "call", line, col),
                          line, col));
        ST_da_append_arena(
            se->arena, &cbody,
            ST_syn_assign(se,
                          ST_syn_field(se, ST_syn_ident(se, r_name, line, col), "env", line, col),
                          ST_syn_field(se, ST_syn_ident(se, c_name, line, col), "env", line, col),
                          line, col));
    } else {
        b8 is_env = ST_ty_is_closure_env(from);
        ST_ty_t *payload = from;
        if (is_env) {
            if (from->size > ST_CLOSURE_ENV_WORDS * 8) {
                ST_diag_error(&se->diag, line, col,
                              "this closure captures %u bytes, but a 'closure(..)' holds at most %u",
                              from->size, (u32)(ST_CLOSURE_ENV_WORDS * 8));
                ST_diag_note(&se->diag, line, col,
                             "capture a pointer to the large variable by value instead of "
                             "copying it");
                return NULL;
            }
        }

        ST_string_t tname;
        {
            char tb[1024];
            int tn = snprintf(tb, sizeof tb, ST_sv_fmt "$call$" ST_sv_fmt, ST_sv_args(to->decl->name),
                              ST_sv_args(from_name));
            tname = ST_syn_str(se, tb, tn);
        }
        ST_params_t tparams = {0};
        ST_da_append_arena(se->arena, &tparams,
                           ST_syn_param(se, "lambda$e", ST_ty_ptr(&se->tys, se->tys.prim[ST_tvoid]),
                                        line, col));
        ST_forrange(1, call->params.count)
            ST_da_append_arena(se->arena, &tparams,
                               ST_syn_param_n(se, "lambda$a", i - 1, call->params.items[i], line, col));
        ST_stmts_t tbody = {0};
        ST_expr_t *payload_ptr = ST_syn_cast(se, ST_syn_ident(se, ST_lam_cstr("lambda$e"), line, col),
                                             ST_ty_ptr(&se->tys, payload), line, col);
        ST_expr_t **targs = ST_arena_push(se->arena, sizeof(*targs) * (call->params.count + 1));
        u32 n_targs = 0;
        ST_string_t callee;
        if (is_env) {
            ST_sym_t *fs = ST_sym_find_in(&se->globals, from->decl->struct_.closure_fn);
            callee = fs->name;
            targs[n_targs++] = ST_syn_unary(se, "*", payload_ptr, line, col);
        } else {
            ST_ty_t *plain = ST_closure_plain_fn_ty(se, call);
            payload = plain;
            payload_ptr = ST_syn_cast(se, ST_syn_ident(se, ST_lam_cstr("lambda$e"), line, col),
                                      ST_ty_ptr(&se->tys, plain), line, col);
            callee = ST_lam_cstr("lambda$f");
            ST_da_append_arena(se->arena, &tbody,
                               ST_syn_decl(se, callee, NULL,
                                           ST_syn_unary(se, "*", payload_ptr, line, col), line, col));
            from = plain;
        }
        ST_forrange(1, call->params.count) {
            char ab[48];
            int an = snprintf(ab, sizeof ab, "lambda$a%u", i - 1);
            targs[n_targs++] = ST_syn_ident(se, ST_syn_str(se, ab, an), line, col);
        }
        ST_expr_t *tcall = ST_syn_call(se, callee, targs, n_targs, line, col);
        ST_closure_call_stmt(se, tcall, &rets, line, col, &tbody);
        ST_syn_register_fn(se, tname, tparams, &rets, tbody, file, line, col);

        ST_da_append_arena(
            se->arena, &cbody,
            ST_syn_assign(
                se,
                ST_syn_unary(
                    se, "*",
                    ST_syn_cast(se,
                                ST_syn_unary(se, "&",
                                             ST_syn_field(se, ST_syn_ident(se, r_name, line, col),
                                                          "env", line, col),
                                             line, col),
                                ST_ty_ptr(&se->tys, payload), line, col),
                    line, col),
                ST_syn_ident(se, c_name, line, col), line, col));
        ST_da_append_arena(
            se->arena, &cbody,
            ST_syn_assign(se,
                          ST_syn_field(se, ST_syn_ident(se, r_name, line, col), "call", line, col),
                          ST_syn_ident(se, tname, line, col), line, col));
        if (!is_env)
            cparams.items[0] = ST_syn_param(se, "lambda$c", from, line, col);
    }
    r_id = ST_syn_ident(se, r_name, line, col);
    ST_expr_t *rv[1] = {r_id};
    ST_da_append_arena(se->arena, &cbody, ST_syn_return(se, rv, 1, line, col));
    ST_tys_t one = {0};
    ST_da_append_arena(se->arena, &one, to);
    return ST_syn_register_fn(se, cname, cparams, &one, cbody, file, line, col);
}

static void ST_erase_closure(ST_sema_t *se, ST_expr_t **slot, ST_ty_t *to) {
    if (!slot || !*slot || !ST_ty_is_erased_closure(to) || se->in_standin)
        return;
    ST_expr_t *v = *slot;
    ST_ty_t *from = v->ty;
    if (!from || !ST_closure_coerces(se, from, to))
        return;
    ST_sym_t *conv = ST_closure_converter(se, from, to, v->line, v->col);
    if (!conv)
        return;
    ST_expr_t *args[1] = {v};
    ST_expr_t *call = ST_syn_call(se, conv->name, args, 1, v->line, v->col);
    call->call.callee->ty = conv->t;
    call->ty = to;
    *slot = call;
}

static b8 ST_closure_mismatch_note(ST_sema_t *se, ST_ty_t *from, ST_ty_t *to, u32 line, u32 col) {
    if (!ST_ty_is_erased_closure(to) || !from)
        return 0;
    if ((ST_ty_is_closure_env(from) || ST_ty_is_erased_closure(from)) &&
        from->decl->struct_.closure_ref && !to->decl->struct_.closure_ref) {
        ST_diag_note(&se->diag, line, col,
                     "this closure captures by reference, so it points into the frame that wrote it; "
                     "only a 'closure&(..)' (a borrowing closure) can hold it");
        return 1;
    }
    return 0;
}

static ST_ty_t *ST_place_ty(ST_sema_t *se, ST_expr_t *e) {
    switch (e->kind) {
        case ST_EX_IDENT: {
            ST_sym_t *sym = ST_sym_find_expr(se, e);
            return sym && sym->kind == ST_SYM_VAR ? sym->t : NULL;
        }
        case ST_EX_FIELD: {
            ST_ty_t *bt = ST_place_ty(se, e->field.base);
            if (bt && bt->kind == ST_TY_PTR)
                bt = bt->inner;
            ST_ty_t *ft = NULL;
            return ST_lam_field_ty(se, bt, e->field.name, &ft) ? ft : NULL;
        }
        case ST_EX_INDEX: {
            ST_ty_t *bt = ST_place_ty(se, e->index.base);
            if (!bt)
                return NULL;
            if (bt->kind == ST_TY_ARRAY || bt->kind == ST_TY_SLICE || bt->kind == ST_TY_DYN_ARRAY ||
                bt->kind == ST_TY_PTR)
                return bt->inner;
            return NULL;
        }
        default:
        return NULL;
    }
}

static b8 ST_try_erased_call(ST_sema_t *se, ST_expr_t *e) {
    ST_expr_t *callee = e->call.callee;
    if (!callee || (callee->kind != ST_EX_IDENT && callee->kind != ST_EX_FIELD &&
                    callee->kind != ST_EX_INDEX))
        return 0;
    if (callee->kind == ST_EX_FIELD && callee->field.base->kind == ST_EX_CALL)
        return 0;
    ST_ty_t *ct = ST_place_ty(se, callee);
    if (!ST_ty_is_erased_closure(ct))
        return 0;
    ST_expr_t *c1 = ST_clone_expr(se->arena, callee);
    ST_expr_t *c2 = ST_clone_expr(se->arena, callee);
    ST_expr_t *env = ST_syn_unary(se, "&", ST_syn_field(se, c2, "env", callee->line, callee->col),
                                  callee->line, callee->col);
    ST_args_t *args = &e->call.args;
    ST_da_append_arena(se->arena, args, (ST_arg_t){0});
    for (u32 k = args->count - 1; k > 0; k--)
        args->items[k] = args->items[k - 1];
    args->items[0] = (ST_arg_t){.value = env};
    e->call.callee = ST_syn_field(se, c1, "call", callee->line, callee->col);
    return 1;
}

static b8 ST_ty_frame_bound_rec(ST_sema_t *se, ST_ty_t *t, u32 depth) {
    if (!t || depth > 8)
        return 0;
    if (t->kind == ST_TY_ARRAY)
        return ST_ty_frame_bound_rec(se, t->inner, depth + 1);
    if (t->kind != ST_TY_STRUCT || !t->decl || t->decl->kind != ST_DE_STRUCT)
        return 0;
    if (t->decl->struct_.closure_ref)
        return 1;
    ST_complete_ty(se, t);
    ST_forrange(0, t->fields.count) {
        if (ST_ty_frame_bound_rec(se, t->fields.items[i].ty, depth + 1))
            return 1;
    }
    return 0;
}

static b8 ST_ty_frame_bound(ST_sema_t *se, ST_ty_t *t) {
    if (se->cur_fn_decl && se->cur_fn_decl->kind == ST_DE_FN && se->cur_fn_decl->fn.closure_glue)
        return 0;
    return ST_ty_frame_bound_rec(se, t, 0);
}

static b8 ST_lhs_leaves_frame(ST_sema_t *se, ST_expr_t *e) {
    for (;;) {
        if (!e)
            return 0;
        switch (e->kind) {
            case ST_EX_FIELD:
            if (e->field.base->ty && e->field.base->ty->kind == ST_TY_PTR)
                return 1;
            e = e->field.base;
            break;
            case ST_EX_INDEX: {
                ST_ty_t *bt = e->index.base->ty;
                if (bt && (bt->kind == ST_TY_PTR || bt->kind == ST_TY_SLICE ||
                           bt->kind == ST_TY_DYN_ARRAY))
                    return 1;
                e = e->index.base;
                break;
            }
            case ST_EX_UNARY: {
                ST_expr_t *o = e->unary.operand;
                if (o && o->kind == ST_EX_FIELD && o->field.base->kind == ST_EX_IDENT &&
                    ST_string_eq_cstr(o->field.base->name, "lambda$env"))
                    return 0;
                return 1;
            }
            case ST_EX_IDENT: {
                ST_sym_t *sym = ST_sym_find(se, e->name);
                return sym && (sym->kind == ST_SYM_GLOBAL || sym->kind == ST_SYM_EXTERN_VAR);
            }
            default:
            return 0;
        }
    }
}

static void ST_closure_escape_error(ST_sema_t *se, u32 line, u32 col, ST_ty_t *t, const char *how) {
    ST_diag_error(&se->diag, line, col,
                  "a value of type '%s' can point into the stack frame that wrote the closure "
                  "(a by reference capture, '|&x|'), so it can't be %s",
                  ST_tstr(se, t), how);
    ST_diag_note(&se->diag, line, col,
                 "capture by value instead ('|x|'), or capture by value a pointer to memory that "
                 "outlives the function");
}

static ST_ty_t *ST_type_expr(ST_sema_t *se, ST_expr_t *e);

static ST_ty_t *ST_ident_as_type_value(ST_sema_t *se, ST_expr_t *e) {
    ST_tyexpr_t *te = ST_tyexpr_new(se->arena, ST_TE_NAME, e->line, e->col);
    te->name = e->name;
    te->is_generic_param = e->is_generic_param;
    e->kind = ST_EX_TYPEINFO;
    e->tyop.te = te;
    e->tyop.operand = NULL;
    e->tyop.is_align = 0;
    e->tyop.as_value = 1;
    return ST_type_expr(se, e);
}

static b8 ST_ident_is_bound_generic(ST_sema_t *se, ST_expr_t *e) {
    if (!se->generic_bindings)
        return 0;
    ST_ht_generic_t k = {.tag = e->name.data, .size = e->name.len};
    return ST_ht_get(se->generic_bindings, k).tag != NULL;
}

static b8 ST_ident_names_type(ST_sema_t *se, ST_expr_t *e) {
    if (ST_prim_by_name(se, e->name))
        return 1;
    ST_sym_t *tsym = ST_sym_find_in(&se->types, e->name);
    if (tsym && tsym->kind == ST_SYM_TYPE && tsym->decl && tsym->decl->kind != ST_DE_TRAIT)
        return 1;
    return ST_string_eq_cstr(e->name, "Type") && se->type_info_ty;
}

static b8 ST_ident_denotes_type(ST_sema_t *se, ST_expr_t *e) {
    ST_sym_t *sym = ST_sym_find_expr(se, e);
    if (sym)
        return sym->kind == ST_SYM_TYPE && sym->decl && sym->decl->kind != ST_DE_TRAIT;
    return ST_ident_names_type(se, e) || ST_ident_is_bound_generic(se, e);
}

static ST_ty_t *ST_type_ident(ST_sema_t *se, ST_expr_t *e) {
    if (e->is_generic_param && se->generic_bindings)
        return ST_ident_as_type_value(se, e);
    if (e->is_generic_param) {
        ST_diag_error(&se->diag, e->line, e->col,
                      "'$" ST_sv_fmt "' is a type; it can only be passed to a 'Type_Info' parameter",
                      ST_sv_args(e->name));
        return NULL;
    }
    ST_sym_t *sym = ST_sym_find_expr(se, e);
    if (!sym && ST_ident_is_bound_generic(se, e)) {
        e->is_generic_param = 1;
        return ST_ident_as_type_value(se, e);
    }
    if (!sym && ST_ident_names_type(se, e))
        return ST_ident_as_type_value(se, e);
    if (!sym) {
        ST_sym_t *tsym = ST_sym_find_in(&se->templates, e->name);
        if (tsym && tsym->decl && tsym->decl->kind == ST_DE_FN && tsym->decl->fn.is_lambda &&
            tsym->decl->fn.caps.count && !tsym->decl->fn.lambda_done) {
            ST_decl_t *ld = tsym->decl;
            if (ST_lambda_analyze(se, e, &ld))
                return ST_type_expr(se, e);
            return NULL;
        }
        ST_diag_error(&se->diag, e->line, e->col, "use of undeclared identifier '" ST_sv_fmt "'",
                      ST_sv_args(e->name));
        if (se->cur_fn_decl && se->cur_fn_decl->kind == ST_DE_FN && se->cur_fn_decl->fn.is_lambda)
            ST_diag_note(&se->diag, e->line, e->col,
                         "a lambda only sees what is in its capture list: if '" ST_sv_fmt "' is a "
                         "variable of the enclosing function, write 'fn(..) |" ST_sv_fmt "| { .. }' "
                         "to copy it, or '|&" ST_sv_fmt "|' to modify the original",
                         ST_sv_args(e->name), ST_sv_args(e->name), ST_sv_args(e->name));
        return NULL;
    }
    if (sym->kind == ST_SYM_FN && sym->decl && !ST_string_eq(e->name, sym->decl->name))
        e->name = sym->decl->name;
    if (sym->kind == ST_SYM_FN && sym->decl && sym->decl->kind == ST_DE_FN &&
        sym->decl->fn.is_lambda && !sym->decl->fn.lambda_done) {
        ST_decl_t *ld = sym->decl;
        if (ST_lambda_analyze(se, e, &ld))
            return ST_type_expr(se, e);
    }
    switch (sym->kind) {
        case ST_SYM_VAR:
        case ST_SYM_EXTERN_VAR:
        case ST_SYM_GLOBAL:
        case ST_SYM_FN:
        return sym->t;
        case ST_SYM_CONST:
        return ST_ty_of_const(se, sym);
        case ST_SYM_TYPE:
        if (sym->decl && sym->decl->kind != ST_DE_TRAIT)
            return ST_ident_as_type_value(se, e);
        ST_diag_error(&se->diag, e->line, e->col,
                      "'" ST_sv_fmt "' is a type, it cannot be used as a value",
                      ST_sv_args(e->name));
        ST_diag_note_in_file(se, ST_sym_file(sym), sym->line, sym->col,
                             "'" ST_sv_fmt "' is declared here", ST_sv_args(e->name));
        return NULL;
        case ST_SYM_MODULE:
        ST_diag_error(&se->diag, e->line, e->col,
                      "'" ST_sv_fmt "' is a module, access members with '" ST_sv_fmt ".member'",
                      ST_sv_args(e->name), ST_sv_args(e->name));
        return NULL;
    }
    return NULL;
}

static const char *ST_expr_kind_desc(ST_expr_t *e) {
    switch (e->kind) {
        case ST_EX_INT:
        case ST_EX_FLOAT:
        case ST_EX_STR:
        case ST_EX_CHAR:
        case ST_EX_BOOL:
        case ST_EX_NULL:
        return "a literal";
        case ST_EX_CALL:
        return "a call result";
        case ST_EX_BINARY:
        return "a binary expression";
        case ST_EX_UNARY:
        return "a unary expression";
        case ST_EX_CAST:
        return "a cast";
        case ST_EX_STRUCT_LIT:
        return "a struct literal";
        case ST_EX_ARRAY_NEW:
        return "an array literal";
        case ST_EX_SIZEOF:
        case ST_EX_TYPEOF:
        case ST_EX_TYPEINFO:
        case ST_EX_KIND:
        return "a compile-time type query";
        case ST_EX_PACK_FOLD:
        return "a pack-fold expression";
        default:
        return "a temporary value";
    }
}

static b8 ST_expr_is_addressable(ST_sema_t *se, ST_expr_t *e) {
    switch (e->kind) {
        case ST_EX_IDENT: {
            ST_sym_t *sym = ST_sym_find_expr(se, e);
            if (!sym)
                return 0;
            switch (sym->kind) {
                case ST_SYM_VAR:
                case ST_SYM_EXTERN_VAR:
                case ST_SYM_GLOBAL:
                case ST_SYM_FN:
                case ST_SYM_CONST:
                return 1;
                case ST_SYM_TYPE:
                case ST_SYM_MODULE:
                return 0;
            }
            return 0;
        }
        case ST_EX_UNARY:
        return ST_string_eq_cstr(e->unary.op, "*");
        case ST_EX_FIELD:
        if (e->field.base && e->field.base->kind == ST_EX_IDENT) {
            ST_sym_t *bs = ST_sym_find(se, e->field.base->name);
            if (bs && bs->kind == ST_SYM_TYPE)
                return 0;
        }
        return 1;
        case ST_EX_INDEX:
        return 1;
        default:
        return 0;
    }
}


// ---- operator overloading ---------------------------------------------------------------
// 'a + b' on a struct/union calls 'fn operator +(..)': a member of a's type, or a free function.
// (The parser names these op_add op_sub op_mul op_div op_mod op_and op_or op_xor op_shl op_shr
// op_eq op_ne op_lt op_le op_gt op_ge op_neg op_not op_bitnot op_index.) An operator you didn't
// write is derived when possible: '!=' from ==, and '<=', '>', '>=' from <. 'a[i]' calls
// 'operator []' (a pointer result is dereferenced, so it also works as an lvalue), and
// 'a += b' becomes 'a = a + b'.
static b8 ST_has_dot_leaf(ST_expr_t *e);
static b8 ST_op_is(ST_string_t op, const char *a, const char *b);

static b8 ST_is_user_agg(ST_ty_t *t) {
    return t && (t->kind == ST_TY_STRUCT || t->kind == ST_TY_TAG_UNION) && t->decl;
}

static ST_string_t ST_member_fn_name(ST_sema_t *se, ST_ty_t *st, ST_string_t mname) {
    if (!ST_is_user_agg(st))
        return (ST_string_t){0};
    ST_inst_info_t *info = ST_inst_info_find(se, st);
    ST_string_t tname = info ? info->tmpl->name : st->decl->name;
    u32 total = tname.len + 2 + mname.len;
    u8 *buf = ST_arena_push(se->arena, total);
    memcpy(buf, tname.data, tname.len);
    buf[tname.len] = '_';
    buf[tname.len + 1] = '_';
    memcpy(buf + tname.len + 2, mname.data, mname.len);
    ST_string_t mangled = {.data = buf, .len = total};
    if (ST_sym_find_in(&se->globals, mangled) || ST_sym_find_in(&se->templates, mangled))
        return mangled;
    return (ST_string_t){0};
}

// ovl: the mangled name the module pass resolved for this file; a root-file function keeps
// its bare name, so fall back to looking that up.
static ST_string_t ST_free_fn_name(ST_sema_t *se, ST_string_t ovl, const char *bare) {
    if (ovl.len)
        return ovl;
    ST_string_t b = ST_cstr_to_str((char *)bare);
    ST_syms_t *os = ST_overload_find(se, b);
    if (ST_sym_find_in(&se->globals, b) || ST_sym_find_in(&se->templates, b) || (os && os->count))
        return b;
    return (ST_string_t){0};
}

static ST_decl_t *ST_fn_decl_named(ST_sema_t *se, ST_string_t name) {
    ST_sym_t *g = ST_sym_find_in(&se->globals, name);
    if (g && g->decl && g->decl->kind == ST_DE_FN)
        return g->decl;
    ST_sym_t *t = ST_sym_find_in(&se->templates, name);
    if (t && t->decl && t->decl->kind == ST_DE_FN)
        return t->decl;
    ST_syms_t *os = ST_overload_find(se, name);
    if (os && os->count == 1 && os->items[0]->decl && os->items[0]->decl->kind == ST_DE_FN)
        return os->items[0]->decl;
    return NULL;
}

// First argument of an operator call: '&x' when the function's first parameter is a pointer.
static ST_expr_t *ST_op_recv(ST_sema_t *se, ST_string_t fname, ST_expr_t *base, ST_ty_t *bt) {
    ST_decl_t *md = ST_fn_decl_named(se, fname);
    if (md && md->fn.sig.params.count && bt && bt->kind != ST_TY_PTR) {
        ST_tyexpr_t *te = md->fn.sig.params.items[0].te;
        if (te && te->kind == ST_TE_PTR && ST_expr_is_addressable(se, base)) {
            ST_expr_t *r = ST_expr_new(se->arena, ST_EX_UNARY, base->line, base->col);
            r->unary.op = ST_cstr_to_str((char *)"&");
            r->unary.operand = base;
            return r;
        }
    }
    return base;
}

static ST_expr_t *ST_op_call(ST_sema_t *se, ST_string_t fname, ST_expr_t *a, ST_expr_t *b, u32 line,
                             u32 col) {
    ST_expr_t *callee = ST_expr_new(se->arena, ST_EX_IDENT, line, col);
    callee->name = fname;
    ST_expr_t *call = ST_expr_new(se->arena, ST_EX_CALL, line, col);
    call->call.callee = callee;
    ST_arg_t a0 = {.value = a};
    ST_da_append_arena(se->arena, &call->call.args, a0);
    if (b) {
        ST_arg_t a1 = {.value = b};
        ST_da_append_arena(se->arena, &call->call.args, a1);
    }
    return call;
}

static ST_expr_t *ST_op_not(ST_sema_t *se, ST_expr_t *x, u32 line, u32 col) {
    ST_expr_t *n = ST_expr_new(se->arena, ST_EX_UNARY, line, col);
    n->unary.op = ST_cstr_to_str((char *)"!");
    n->unary.operand = x;
    return n;
}

static b8 ST_try_binary_overload(ST_sema_t *se, ST_expr_t *e) {
    const char *opn = ST_op_fn_name(e->bin.op);
    if (!opn || ST_has_dot_leaf(e->bin.l) || ST_has_dot_leaf(e->bin.r))
        return 0;
    ST_ty_t *lt = ST_type_expr(se, e->bin.l);
    ST_ty_t *rt = ST_type_expr(se, e->bin.r);
    if (!lt || !rt || (!ST_is_user_agg(lt) && !ST_is_user_agg(rt)))
        return 0;
    ST_string_t op = e->bin.op;
    u32 line = e->line, col = e->col;
    ST_expr_t *l = e->bin.l, *r = e->bin.r;

    // 1. the operator itself: 'operator <=' for '<=', ...
    ST_string_t fname = ST_member_fn_name(se, lt, ST_cstr_to_str((char *)opn));
    if (!fname.len)
        fname = ST_free_fn_name(se, e->bin.ovl_fn, opn);
    ST_expr_t *call = NULL;
    if (fname.len) {
        call = ST_op_call(se, fname, ST_op_recv(se, fname, l, lt), r, line, col);
    } else {
        // 2. derived: '!=' is !(a == b); '>' is (b < a); '<=' is !(b < a); '>=' is !(a < b)
        const char *fb = ST_op_fn_fallback(op);
        if (!fb)
            return 0;
        b8 swap = ST_op_is(op, ">", "<=");
        ST_expr_t *x = swap ? r : l;
        ST_expr_t *y = swap ? l : r;
        ST_ty_t *xt = swap ? rt : lt;
        fname = ST_member_fn_name(se, xt, ST_cstr_to_str((char *)fb));
        if (!fname.len)
            fname = ST_free_fn_name(se, e->bin.ovl_fn2, fb);
        if (!fname.len)
            return 0;
        call = ST_op_call(se, fname, ST_op_recv(se, fname, x, xt), y, line, col);
        b8 negate = ST_op_is(op, "!=", "<=") || ST_op_text_is(op, op.len, ">=");
        if (negate)
            call = ST_op_not(se, call, line, col);
    }
    *e = *call;
    e->line = line;
    e->col = col;
    return 1;
}

static b8 ST_try_unary_overload(ST_sema_t *se, ST_expr_t *e, ST_ty_t *t) {
    const char *opn = NULL;
    if (e->unary.op.len == 1 && e->unary.op.data[0] == '-')
        opn = "op_neg";
    else if (e->unary.op.len == 1 && e->unary.op.data[0] == '!')
        opn = "op_not";
    else if (e->unary.op.len == 1 && e->unary.op.data[0] == '~')
        opn = "op_bitnot";
    if (!opn || !ST_is_user_agg(t))
        return 0;
    ST_string_t fname = ST_member_fn_name(se, t, ST_cstr_to_str((char *)opn));
    if (!fname.len)
        fname = ST_free_fn_name(se, e->unary.ovl_fn, opn);
    if (!fname.len)
        return 0;
    ST_expr_t *x = e->unary.operand;
    u32 line = e->line, col = e->col;
    ST_expr_t *call = ST_op_call(se, fname, ST_op_recv(se, fname, x, t), NULL, line, col);
    *e = *call;
    e->line = line;
    e->col = col;
    return 1;
}

static b8 ST_try_index_overload(ST_sema_t *se, ST_expr_t *e, ST_ty_t *bt) {
    if (!ST_is_user_agg(bt))
        return 0;
    ST_string_t fname = ST_member_fn_name(se, bt, ST_cstr_to_str((char *)"op_index"));
    if (!fname.len)
        fname = ST_free_fn_name(se, e->index.ovl_fn, "op_index");
    if (!fname.len)
        return 0;
    ST_decl_t *md = ST_fn_decl_named(se, fname);
    b8 deref = md && md->fn.sig.rets.count == 1 && md->fn.sig.rets.items[0] &&
               md->fn.sig.rets.items[0]->kind == ST_TE_PTR;
    u32 line = e->line, col = e->col;
    ST_expr_t *call = ST_op_call(se, fname, ST_op_recv(se, fname, e->index.base, bt), e->index.index,
                                 line, col);
    if (deref) {
        ST_expr_t *d = ST_expr_new(se->arena, ST_EX_UNARY, line, col);
        d->unary.op = ST_cstr_to_str((char *)"*");
        d->unary.operand = call;
        call = d;
    }
    *e = *call;
    e->line = line;
    e->col = col;
    return 1;
}

static ST_ty_t *ST_type_unary(ST_sema_t *se, ST_expr_t *e) {
    ST_ty_t *t = ST_type_expr(se, e->unary.operand);
    if (!t)
        return NULL;
    if (ST_try_unary_overload(se, e, t))
        return ST_type_expr(se, e);
    ST_string_t op = e->unary.op;

    if (ST_string_eq_cstr(op, "-")) {
        if (!ST_ty_is_numeric(t)) {
            ST_diag_error(&se->diag, e->line, e->col, "unary '-' needs a numeric operand, got '%s'",
                          ST_tstr(se, t));
            return NULL;
        }
        return t;
    }
    if (ST_string_eq_cstr(op, "!")) {
        if (!ST_ty_is_bool(t)) {
            ST_diag_error(&se->diag, e->line, e->col, "'!' needs a 'bool' operand, got '%s'",
                          ST_tstr(se, t));
            return NULL;
        }
        return t;
    }
    if (ST_string_eq_cstr(op, "~")) {
        if (!ST_ty_is_int_like(t)) {
            ST_diag_error(&se->diag, e->line, e->col, "'~' needs an integer operand, got '%s'",
                          ST_tstr(se, t));
            return NULL;
        }
        return t;
    }
    if (ST_string_eq_cstr(op, "*")) {
        if (!ST_ty_is_ptr(t) || t->inner->kind == ST_TY_VOID) {
            ST_diag_error(&se->diag, e->line, e->col, "cannot dereference a value of type '%s'",
                          ST_tstr(se, t));
            return NULL;
        }
        return t->inner;
    }
    if (ST_string_eq_cstr(op, "&")) {
        if (!e->unary.implicit_recv && !ST_expr_is_addressable(se, e->unary.operand)) {
            ST_expr_t *v = e->unary.operand;
            if (v->kind == ST_EX_FIELD) {
                ST_diag_error(&se->diag, e->line, e->col,
                              "cannot take the address of an enum variant: it is a "
                              "compile-time constant, not a variable");
                return NULL;
            }
            ST_diag_error(&se->diag, e->line, e->col,
                          "cannot take the address of %s: it has no storage location, so '&' has "
                          "nothing to point at",
                          ST_expr_kind_desc(v));
            return NULL;
        }
        return ST_ty_ptr(&se->tys, ST_ty_defaulted(se, t));
    }
    return t;
}

static b8 ST_op_is(ST_string_t op, const char *a, const char *b) {
    return ST_string_eq_cstr(op, a) || (b && ST_string_eq_cstr(op, b));
}

static b8 ST_has_dot_leaf(ST_expr_t *e) {
    if (!e)
        return 0;
    if (ST_dot_field(e))
        return 1;
    if (e->kind == ST_EX_BINARY &&
        (ST_op_is(e->bin.op, "|", "&") || ST_op_is(e->bin.op, "^", NULL)))
        return ST_has_dot_leaf(e->bin.l) || ST_has_dot_leaf(e->bin.r);
    if (e->kind == ST_EX_UNARY && ST_string_eq_cstr(e->unary.op, "~"))
        return ST_has_dot_leaf(e->unary.operand);
    return 0;
}

static b8 ST_is_kind_access(ST_expr_t *e) {
    return e && e->kind == ST_EX_FIELD && e->field.base && ST_string_eq_cstr(e->field.name, "kind");
}

static void ST_mark_tag_operand(ST_expr_t *e) {
    if (e && e->kind == ST_EX_FIELD && e->field.base && e->field.base->kind == ST_EX_IDENT)
        e->field.tag_only = 1;
}

static ST_ty_t *ST_type_binary(ST_sema_t *se, ST_expr_t *e) {
    ST_ty_t *l = NULL;
    ST_ty_t *r = NULL;
    if (ST_op_is(e->bin.op, "==", "!=")) {
        if (ST_is_kind_access(e->bin.l))
            ST_mark_tag_operand(e->bin.r);
        if (ST_is_kind_access(e->bin.r))
            ST_mark_tag_operand(e->bin.l);
    }
    if (ST_try_binary_overload(se, e))
        return ST_type_expr(se, e);
    b8 ldot = ST_op_is(e->bin.op, "==", "!=") && ST_has_dot_leaf(e->bin.l);
    b8 rdot = ST_op_is(e->bin.op, "==", "!=") && ST_has_dot_leaf(e->bin.r);
    if (ldot && !rdot) {
        r = ST_type_expr(se, e->bin.r);
        if (r && r->kind == ST_TY_ENUM)
            ST_enum_expect_walk(se, e->bin.l, r);
        l = ST_type_expr(se, e->bin.l);
    } else if (rdot && !ldot) {
        l = ST_type_expr(se, e->bin.l);
        if (l && l->kind == ST_TY_ENUM)
            ST_enum_expect_walk(se, e->bin.r, l);
        r = ST_type_expr(se, e->bin.r);
    } else {
        l = ST_type_expr(se, e->bin.l);
        r = ST_type_expr(se, e->bin.r);
    }
    if (!l || !r)
        return NULL;
    ST_string_t op = e->bin.op;
    ST_ty_t *bool_ty = se->tys.prim[ST_tbool];

    if (ST_op_is(op, "&&", "||")) {
        if (!ST_ty_is_bool(l) || !ST_ty_is_bool(r)) {
            ST_diag_error(&se->diag, e->line, e->col,
                          "'" ST_sv_fmt "' needs 'bool' operands, got '%s' and '%s'",
                          ST_sv_args(op), ST_tstr(se, l), ST_tstr(se, r));
            return NULL;
        }
        return bool_ty;
    }

    if (ST_op_is(op, "==", "!=")) {
        if (!ST_ty_coerces(se, l, r) && !ST_ty_coerces(se, r, l) && !ST_ty_num_unify(se, l, r)) {
            ST_diag_error(&se->diag, e->line, e->col, "cannot compare '%s' with '%s'",
                          ST_tstr(se, l), ST_tstr(se, r));
            return NULL;
        }
        return bool_ty;
    }

    if (ST_op_is(op, "<", "<=") || ST_op_is(op, ">", ">=")) {
        if (l->kind == ST_TY_CHAR && r->kind == ST_TY_CHAR)
            return bool_ty;
        if (!ST_ty_num_unify(se, l, r)) {
            ST_diag_error(&se->diag, e->line, e->col,
                          "cannot order '%s' and '%s' with '" ST_sv_fmt "'", ST_tstr(se, l),
                          ST_tstr(se, r), ST_sv_args(op));
            return NULL;
        }
        return bool_ty;
    }

    if (ST_op_is(op, "&", "|") || ST_op_is(op, "^", NULL) || ST_op_is(op, "<<", ">>")) {
        if (!ST_ty_is_int_like(l) || !ST_ty_is_int_like(r)) {
            ST_diag_error(&se->diag, e->line, e->col,
                          "'" ST_sv_fmt "' needs integer operands, got '%s' and '%s'",
                          ST_sv_args(op), ST_tstr(se, l), ST_tstr(se, r));
            return NULL;
        }
        if (ST_op_is(op, "<<", ">>"))
            return l->kind == ST_TY_UNTYPED_INT ? r : l;
        ST_ty_t *u = ST_ty_num_unify(se, l, r);
        if (!u) {
            ST_diag_error(&se->diag, e->line, e->col,
                          "mismatched integer types '%s' and '%s' for '" ST_sv_fmt "'",
                          ST_tstr(se, l), ST_tstr(se, r), ST_sv_args(op));
            return NULL;
        }
        return u;
    }

    if (ST_string_eq_cstr(op, "%") && (!ST_ty_is_int_like(l) || !ST_ty_is_int_like(r))) {
        ST_diag_error(&se->diag, e->line, e->col, "'%%' needs integer operands, got '%s' and '%s'",
                      ST_tstr(se, l), ST_tstr(se, r));
        return NULL;
    }

    if (ST_op_is(op, "+", "-")) {
        if (l->kind == ST_TY_PTR && ST_ty_is_int(r))
            return l;
        if (ST_string_eq_cstr(op, "+") && r->kind == ST_TY_PTR && ST_ty_is_int(l))
            return r;
        if (l->kind == ST_TY_PTR && r->kind == ST_TY_PTR) {
            if (ST_string_eq_cstr(op, "+")) {
                ST_diag_error(&se->diag, e->line, e->col, "cannot add two pointers");
                return NULL;
            }
            if (!ST_ty_equal(l, r)) {
                ST_diag_error(&se->diag, e->line, e->col,
                              "cannot subtract pointers of different types '%s' and '%s'",
                              ST_tstr(se, l), ST_tstr(se, r));
                return NULL;
            }
            return se->tys.prim[ST_ti64];
        }
    }

    ST_ty_t *u = ST_ty_num_unify(se, l, r);
    if (!u) {
        ST_diag_error(&se->diag, e->line, e->col,
                      "invalid operands to '" ST_sv_fmt "': '%s' and '%s'", ST_sv_args(op),
                      ST_tstr(se, l), ST_tstr(se, r));
        ST_ty_t *opq = l && l->is_standin && !l->standin_row ? l : r;
        if (opq && opq->is_standin && !opq->standin_row)
            ST_diag_note(&se->diag, e->line, e->col,
                         "'%s' has no known type here; constrain it as '%s(f32, f64)' to use "
                         "arithmetic",
                         ST_tstr(se, opq), ST_tstr(se, opq));
        return NULL;
    }
    return u;
}

static void ST_arg_extern_decay(ST_sema_t *se, ST_sym_t *sym, ST_ty_t *pt, ST_arg_t *arg) {
    if (!sym || !sym->decl || sym->decl->kind != ST_DE_EXTERN_FN)
        return;
    if (!arg->value->ty || arg->value->ty->kind != ST_TY_STRING)
        return;
    if (pt &&
        (pt->kind != ST_TY_PTR || (pt->inner->kind != ST_TY_CHAR && pt->inner->kind != ST_TY_VOID)))
        return;

    ST_expr_t *cs = ST_expr_new(se->arena, ST_EX_CSTR, arg->value->line, arg->value->col);
    cs->tyop.operand = arg->value;
    cs->ty = ST_ty_ptr(&se->tys, se->tys.prim[ST_tchar]);
    arg->value = cs;
}

static b8 ST_ty_is_type_value(ST_sema_t *se, ST_ty_t *t) {
    return t && se->type_info_ty && t->kind == ST_TY_PTR && t->inner == se->type_info_ty;
}

static b8 ST_tyexpr_is_type_value(ST_sema_t *se, ST_tyexpr_t *te) {
    if (!te || te->kind != ST_TE_NAME || te->is_generic_param || te->module_alias.len)
        return 0;
    if (!ST_string_eq_cstr(te->name, "Type"))
        return 0;
    return ST_sym_find_in(&se->types, te->name) == NULL;
}

static void ST_stringify_type_arg(ST_sema_t *se, ST_expr_t *av, ST_ty_t *ty) {
    const char *name = ST_ty_cstr(se->arena, ty);
    char buf[300];
    int n = snprintf(buf, sizeof(buf), "type %s", name);
    u8 *nb = ST_arena_push(se->arena, (u32)n);
    memcpy(nb, buf, (u32)n);
    av->kind = ST_EX_STR;
    av->sval = (ST_string_t){.data = nb, .len = (u32)n};
    av->ty = se->tys.prim[ST_tstring];
}

static u32 ST_arg_conv_cost(ST_sema_t *se, ST_ty_t *from, ST_ty_t *to) {
    if (!from || !to)
        return 1;
    if (from == to || ST_ty_equal(from, to))
        return 0;
    if (ST_ty_is_any(se, to))
        return 4;
    if ((from->kind == ST_TY_ARRAY || from->kind == ST_TY_DYN_ARRAY) && to->kind == ST_TY_SLICE)
        return 1;
    if (from->kind == ST_TY_ARRAY && to->kind == ST_TY_DYN_ARRAY)
        return 2;
    return 3;
}

// A bare numeric literal fits several overloads equally well; rank the candidates so the
// default type wins (i32, then i64 for integers; f64, then f32 for floats).
static u32 ST_arg_conv_cost_expr(ST_sema_t *se, ST_expr_t *arg, ST_ty_t *from, ST_ty_t *to) {
    u32 base = ST_arg_conv_cost(se, from, to);
    if (!arg || !to)
        return base;
    ST_expr_t *lit = arg;
    if (lit->kind == ST_EX_UNARY && lit->unary.op.len == 1 && lit->unary.op.data[0] == '-')
        lit = lit->unary.operand;
    if (lit->kind == ST_EX_INT && ST_ty_is_int(to)) {
        if (to == se->tys.prim[ST_ti32])
            return 0;
        if (to == se->tys.prim[ST_ti64])
            return 1;
        return 2;
    }
    if (lit->kind == ST_EX_FLOAT && ST_ty_is_float(to)) {
        if (to == se->tys.prim[ST_tf64])
            return 0;
        return 1;
    }
    return base;
}

static b8 ST_type_call_try_overload(ST_sema_t *se, ST_expr_t *e, ST_expr_t *callee,
                                    ST_sym_t **out_sym, ST_ty_t **out_fnty) {
    ST_syms_t *ovl = ST_overload_find(se, callee->name);
    if (!ovl || ovl->count < 2)
        return 0;
    {
        u32 n_nongeneric = 0;
        for (u32 k = 0; k < ovl->count; k++) {
            ST_sym_t *cand = ovl->items[k];
            if (cand->kind == ST_SYM_FN && cand->decl && cand->decl->kind == ST_DE_FN &&
                !cand->decl->fn.sig.generics.count)
                n_nongeneric++;
        }
        if (n_nongeneric < 2)
            return 0;
    }

    u32 n_args = e->call.args.count;
    ST_ty_t **arg_tys = ST_arena_push_zeroed(se->arena, sizeof(*arg_tys) * (n_args ? n_args : 1));
    for (u32 k = 0; k < n_args; k++)
        arg_tys[k] = ST_type_expr(se, e->call.args.items[k].value);

    ST_sym_t *best = NULL;
    u32 best_cost = 0;
    b8 ambiguous = 0;
    for (u32 k = 0; k < ovl->count; k++) {
        ST_sym_t *cand = ovl->items[k];
        if (cand->kind != ST_SYM_FN || !cand->decl || cand->decl->kind != ST_DE_FN)
            continue;
        if (cand->decl->fn.sig.generics.count)
            continue; // generic overloads are resolved via se->templates, not here
        if (!cand->t)
            continue;
        u32 n_params = cand->t->params.count;
        if (n_args != n_params && !cand->t->is_variadic && !cand->t->has_any_pack)
            continue;
        if (n_args < n_params && !cand->t->is_variadic && !cand->t->has_any_pack)
            continue;
        b8 ok = 1;
        u32 cost = 0;
        for (u32 p = 0; p < n_args && p < n_params; p++) {
            if (arg_tys[p] && cand->t->params.items[p] &&
                !ST_ty_arg_coerces(se, arg_tys[p], cand->t->params.items[p])) {
                ok = 0;
                break;
            }
            cost += ST_arg_conv_cost_expr(se, e->call.args.items[p].value, arg_tys[p],
                                          cand->t->params.items[p]);
        }
        if (!ok)
            continue;
        if (!best || cost < best_cost) {
            best = cand;
            best_cost = cost;
            ambiguous = 0;
        } else if (cost == best_cost) {
            ambiguous = 1;
        }
    }

    if (ambiguous) {
        ST_diag_error(&se->diag, callee->line, callee->col,
                      "call to '" ST_sv_fmt "' is ambiguous between multiple overloads",
                      ST_sv_args(callee->name));
        *out_sym = NULL;
        *out_fnty = NULL;
        return 1;
    }
    if (!best) {
        for (u32 k = 0; k < ovl->count; k++) {
            ST_sym_t *cand = ovl->items[k];
            if (cand->kind == ST_SYM_FN && cand->decl && cand->decl->kind == ST_DE_FN &&
                cand->decl->fn.sig.generics.count)
                return 0;
        }
        ST_diag_error(&se->diag, callee->line, callee->col,
                      "no overload of '" ST_sv_fmt "' matches these argument types",
                      ST_sv_args(callee->name));
        *out_sym = NULL;
        *out_fnty = NULL;
        return 1;
    }
    callee->name = best->decl->name;
    callee->ty = best->t;
    *out_sym = best;
    *out_fnty = best->t;
    return 1;
}

// @note: cheap structural check of a generic parameter's type expression against a concrete
// argument type: only looks at pointer/slice/array shape, never binds anything. Used to tell
// same-arity generic overloads apart (e.g. 'slice(array: []$T, ...)' vs 'slice(array: *[]$T, ...)')
static b8 ST_tyexpr_shape_fits(ST_tyexpr_t *pt, ST_ty_t *at) {
    if (!pt || !at)
        return 1;
    switch (pt->kind) {
        case ST_TE_PTR:
            if (at->kind != ST_TY_PTR)
                return 0;
            return ST_tyexpr_shape_fits(pt->inner, at->inner);
        case ST_TE_ARRAY:
            if (pt->is_dynamic)
                return at->kind == ST_TY_DYN_ARRAY && ST_tyexpr_shape_fits(pt->inner, at->inner);
            if (!pt->count_expr)
                return (at->kind == ST_TY_SLICE || at->kind == ST_TY_ARRAY) &&
                    ST_tyexpr_shape_fits(pt->inner, at->inner);
            return at->kind == ST_TY_ARRAY && ST_tyexpr_shape_fits(pt->inner, at->inner);
        default:
            return 1;
    }
}

// A trailing '$T...' pack may be empty, so it doesn't count towards the required arguments.
static u32 ST_fn_template_required(ST_fn_sig_t *sig) {
    u32 required = sig->params.count - sig->wheres.count;
    if (sig->has_generic_pack && required)
        required--;
    return required;
}

static b8 ST_fn_template_arity_ok(ST_decl_t *d, u32 n_args) {
    ST_fn_sig_t *sig = &d->fn.sig;
    u32 required = ST_fn_template_required(sig);
    b8 accepts_more = sig->has_any_pack || sig->has_generic_pack || sig->is_variadic;
    return n_args == required || (accepts_more && n_args >= required);
}

static b8 ST_has_generic_overload(ST_sema_t *se, ST_string_t name) {
    ST_syms_t *ovl = ST_overload_find(se, name);
    if (!ovl)
        return 0;
    for (u32 k = 0; k < ovl->count; k++) {
        ST_sym_t *c = ovl->items[k];
        if (c->kind == ST_SYM_FN && c->decl && c->decl->kind == ST_DE_FN &&
            c->decl->fn.sig.generics.count)
            return 1;
    }
    return 0;
}

// Does this non-generic function accept the call's arguments (arity incl. defaults, and the
// argument types where they can be known in isolation)?
static b8 ST_plain_fn_accepts(ST_sema_t *se, ST_sym_t *cand, ST_expr_t *call) {
    if (!cand->t || !cand->decl || cand->decl->kind != ST_DE_FN)
        return 0;
    ST_fn_sig_t *sig = &cand->decl->fn.sig;
    u32 n_args = call->call.args.count;
    u32 n_params = cand->t->params.count;
    b8 var = cand->t->is_variadic || cand->t->has_any_pack;
    u32 min_args = 0;
    for (u32 i = 0; i < sig->params.count; i++)
        if (!sig->params.items[i].def && !sig->params.items[i].is_pack)
            min_args++;
    if (n_args < min_args || (!var && n_args > n_params))
        return 0;
    for (u32 k = 0; k < n_args && k < n_params; k++) {
        ST_arg_t *arg = &call->call.args.items[k];
        if (arg->name.len || ST_dot_field(arg->value) || ST_is_infer_ctor(arg->value) ||
            (arg->value->kind == ST_EX_STRUCT_LIT && arg->value->struct_lit.is_bracket_lit))
            continue;
        if (arg->value->kind == ST_EX_IDENT) {
            ST_sym_t *tsym = ST_sym_find(se, arg->value->name);
            if (tsym && tsym->kind == ST_SYM_TYPE)
                continue;
        }
        ST_ty_t *at = ST_type_expr(se, arg->value);
        if (at && cand->t->params.items[k] && !ST_ty_arg_coerces(se, at, cand->t->params.items[k]))
            return 0;
    }
    return 1;
}

static ST_sym_t *ST_find_plain_overload(ST_sema_t *se, ST_string_t name, ST_expr_t *call) {
    ST_syms_t *ovl = ST_overload_find(se, name);
    if (!ovl)
        return NULL;
    for (u32 k = 0; k < ovl->count; k++) {
        ST_sym_t *c = ovl->items[k];
        if (c->kind == ST_SYM_FN && c->decl && c->decl->kind == ST_DE_FN &&
            !c->decl->fn.sig.generics.count && ST_plain_fn_accepts(se, c, call))
            return c;
    }
    return NULL;
}

static ST_decl_t *ST_select_fn_template(ST_sema_t *se, ST_string_t name, ST_expr_t *call) {
    u32 n_args = call->call.args.count;
    ST_syms_t *ovl = ST_overload_find(se, name);
    if (!ovl || !ovl->count) {
        ST_sym_t *tsym = ST_sym_find_in(&se->templates, name);
        return (tsym && tsym->decl && tsym->decl->kind == ST_DE_FN) ? tsym->decl : NULL;
    }
    ST_decl_t *fallback = NULL;
    ST_decl_t *first_arity = NULL;
    u32 n_arity = 0;
    ST_decl_t *arity_match[16];
    for (u32 i = 0; i < ovl->count; i++) {
        ST_sym_t *cand = ovl->items[i];
        if (cand->kind != ST_SYM_FN || !cand->decl || cand->decl->kind != ST_DE_FN ||
            !cand->decl->fn.sig.generics.count)
            continue;
        ST_fn_sig_t *sig = &cand->decl->fn.sig;
        if (!fallback)
            fallback = cand->decl;
        u32 required = ST_fn_template_required(sig);
        b8 accepts_more = sig->has_any_pack || sig->has_generic_pack || sig->is_variadic;
        if (n_args == required || (accepts_more && n_args >= required)) {
            if (!first_arity)
                first_arity = cand->decl;
            if (n_arity < 16)
                arity_match[n_arity++] = cand->decl;
        }
    }
    if (n_arity < 2)
        return first_arity ? first_arity : fallback;

    // Several generic overloads accept this many arguments: pick the first one whose
    // parameter shapes fit the actual argument types.
    ST_ty_t *arg_tys[16] = {0};
    u32 n_typed = n_args < 16 ? n_args : 16;
    for (u32 k = 0; k < n_typed; k++) {
        ST_arg_t *arg = &call->call.args.items[k];
        // literals that take their type from the parameter can't be typed in isolation
        if (arg->name.len || ST_dot_field(arg->value) || ST_is_infer_ctor(arg->value) ||
            (arg->value->kind == ST_EX_STRUCT_LIT && arg->value->struct_lit.is_bracket_lit))
            continue;
        if (arg->value->kind == ST_EX_IDENT) {
            ST_sym_t *tsym = ST_sym_find(se, arg->value->name);
            if (tsym && tsym->kind == ST_SYM_TYPE)
                continue;
        }
        arg_tys[k] = ST_type_expr(se, arg->value);
    }
    for (u32 c = 0; c < n_arity; c++) {
        ST_fn_sig_t *sig = &arity_match[c]->fn.sig;
        b8 fits = 1;
        for (u32 k = 0; k < n_typed && k < sig->params.count; k++) {
            if (call->call.args.items[k].name.len)
                continue;
            if (sig->has_generic_pack && k + 1 >= sig->params.count)
                break;
            if (!ST_tyexpr_shape_fits(sig->params.items[k].te, arg_tys[k])) {
                fits = 0;
                break;
            }
        }
        if (fits)
            return arity_match[c];
    }
    return first_arity;
}

// @note: resolves every 'name...' pack-spread argument in 'e->call.args' (parsed by
// ST_parse_call_args when a call argument is followed by '...') into real, separate
// arguments
// Copy of a side-effect free place expression (identifier / field chain), so that spreading
// 'xs' into 'xs[0], xs[1], ...' never evaluates anything twice.
static ST_expr_t *ST_clone_place(ST_sema_t *se, ST_expr_t *e) {
    if (e->kind == ST_EX_IDENT) {
        ST_expr_t *c = ST_expr_new(se->arena, ST_EX_IDENT, e->line, e->col);
        c->name = e->name;
        return c;
    }
    if (e->kind == ST_EX_FIELD && e->field.base) {
        ST_expr_t *base = ST_clone_place(se, e->field.base);
        if (!base)
            return NULL;
        ST_expr_t *c = ST_expr_new(se->arena, ST_EX_FIELD, e->line, e->col);
        c->field.base = base;
        c->field.name = e->field.name;
        return c;
    }
    return NULL;
}

// @note: resolves every pack-spread argument in 'e->call.args', written '...name' (the
// legacy postfix 'name...' is still accepted), and replaces it by one argument per element:
//   - the enclosing function's own '$T...' pack  -> its elements
//   - a '[a, b, c]' literal                      -> the literal's elements
//   - a fixed array '[N]T' place                 -> xs[0] .. xs[N-1]
//   - a slice local initialised from '[a, b, c]' -> xs[0] .. xs[N-1]
// The element count must be known at compile time, since each call site is compiled for
// exactly that many arguments.
static void ST_expand_pack_spread_args(ST_sema_t *se, ST_expr_t *e) {
    b8 any_spread = 0;
    for (u32 i = 0; i < e->call.args.count; i++)
        if (e->call.args.items[i].is_pack_spread) {
            any_spread = 1;
            break;
        }
    if (!any_spread)
        return;

    ST_args_t new_args = {0};
    for (u32 i = 0; i < e->call.args.count; i++) {
        ST_arg_t *arg = &e->call.args.items[i];
        if (!arg->is_pack_spread) {
            ST_da_append_arena(se->arena, &new_args, *arg);
            continue;
        }
        ST_expr_t *v = arg->value;

        if (v->kind == ST_EX_IDENT && se->has_pack && ST_string_eq(v->name, se->cur_pack_name)) {
            for (u32 k = 0; k < se->cur_pack_count; k++) {
                ST_expr_t *elem = ST_expr_new(se->arena, ST_EX_IDENT, v->line, v->col);
                elem->name = ST_pack_param_name(se, se->cur_pack_name, k);
                ST_arg_t new_arg = {.name = (ST_string_t){0}, .value = elem};
                ST_da_append_arena(se->arena, &new_args, new_arg);
            }
            continue;
        }

        if (v->kind != ST_EX_STRUCT_LIT) {
            ST_ty_t *av = ST_type_expr(se, v);
            if (av && av->kind == ST_TY_SLICE && ST_ty_is_any(se, av->inner)) {
                ST_arg_t pass = *arg;
                pass.is_pack_spread = 0;
                ST_da_append_arena(se->arena, &new_args, pass);
                continue;
            }
        }

        if (v->kind == ST_EX_STRUCT_LIT && v->struct_lit.is_bracket_lit) {
            for (u32 k = 0; k < v->struct_lit.inits.count; k++) {
                ST_arg_t new_arg = {.name = (ST_string_t){0},
                                    .value = v->struct_lit.inits.items[k].value};
                ST_da_append_arena(se->arena, &new_args, new_arg);
            }
            continue;
        }

        u32 n = 0;
        b8 known = 0;
        ST_ty_t *vt = ST_type_expr(se, v);
        if (vt && vt->kind == ST_TY_ARRAY) {
            n = (u32)vt->count;
            known = 1;
        } else if (vt && vt->kind == ST_TY_SLICE && v->kind == ST_EX_IDENT) {
            ST_sym_t *vs = ST_sym_find(se, v->name);
            if (vs && vs->kind == ST_SYM_VAR && vs->has_lit_len) {
                n = vs->lit_len;
                known = 1;
            }
        }
        if (!known) {
            if (!vt)
                continue; // already diagnosed
            ST_diag_error(&se->diag, v->line, v->col,
                          "cannot spread a value of type '%s' into a call: its length isn't "
                          "known at compile time. Spread a fixed array '[N]T', a '[a, b, c]' "
                          "literal, a local initialised from one, or this function's own "
                          "'$T...' pack",
                          ST_tstr(se, vt));
            continue;
        }
        if (!ST_clone_place(se, v)) {
            ST_diag_error(&se->diag, v->line, v->col,
                          "can only spread a plain variable or field access; store the value "
                          "in a local first");
            continue;
        }
        for (u32 k = 0; k < n; k++) {
            ST_expr_t *idx_lit = ST_expr_new(se->arena, ST_EX_INT, v->line, v->col);
            idx_lit->ival = (i64)k;
            ST_expr_t *ix = ST_expr_new(se->arena, ST_EX_INDEX, v->line, v->col);
            ix->index.base = ST_clone_place(se, v);
            ix->index.index = idx_lit;
            ST_arg_t new_arg = {.name = (ST_string_t){0}, .value = ix};
            ST_da_append_arena(se->arena, &new_args, new_arg);
        }
    }
    e->call.args = new_args;
}

static b8 ST_try_method_call(ST_sema_t *se, ST_expr_t *e) {
    ST_expr_t *callee = e->call.callee;
    ST_expr_t *base = callee->field.base;
    ST_string_t mname = callee->field.name;
    ST_ty_t *bt = ST_type_expr(se, base);
    if (!bt)
        return 0;
    ST_ty_t *st = bt->kind == ST_TY_PTR ? bt->inner : bt;
    if (!st || !st->decl || st->is_trait_witness)
        return 0;
    if (st->kind != ST_TY_STRUCT && st->kind != ST_TY_TAG_UNION)
        return 0;
    ST_complete_ty(se, st);
    if (st->kind == ST_TY_STRUCT) {
        ST_forrange(0, st->fields.count)
            if (ST_string_eq(st->fields.items[i].name, mname))
                return 0;
    } else {
        if (ST_string_eq_cstr(mname, "kind"))
            return 0;
        ST_forrange(0, st->decl->tag_union.variants.count)
            if (ST_string_eq(st->decl->tag_union.variants.items[i].name, mname))
                return 0;
    }

    ST_inst_info_t *info = ST_inst_info_find(se, st);
    ST_string_t tname = info ? info->tmpl->name : st->decl->name;
    u32 total = tname.len + 2 + mname.len;
    u8 *buf = ST_arena_push(se->arena, total);
    memcpy(buf, tname.data, tname.len);
    buf[tname.len] = '_';
    buf[tname.len + 1] = '_';
    memcpy(buf + tname.len + 2, mname.data, mname.len);
    ST_string_t mangled = {.data = buf, .len = total};

    ST_sym_t *fsym = ST_sym_find_in(&se->globals, mangled);
    ST_sym_t *tsym = ST_sym_find_in(&se->templates, mangled);
    ST_decl_t *md = fsym && fsym->decl ? fsym->decl : tsym ? tsym->decl : NULL;
    if (!md || md->kind != ST_DE_FN || !md->fn.sig.params.count ||
        !ST_string_eq_cstr(md->fn.sig.params.items[0].name, "self"))
        return 0;

    ST_tyexpr_t *recv_te = md->fn.sig.params.items[0].te;
    b8 want_ptr = recv_te && recv_te->kind == ST_TE_PTR;
    ST_expr_t *recv = base;
    if (want_ptr && bt->kind != ST_TY_PTR) {
        b8 call_temp = base->kind == ST_EX_CALL || base->kind == ST_EX_STRUCT_LIT;
        if (!call_temp && !ST_expr_is_addressable(se, base)) {
            ST_diag_error(&se->diag, base->line, base->col,
                          "method '" ST_sv_fmt "' takes 'self' by pointer, but the receiver is a "
                          "value with no address; store it in a variable first",
                          ST_sv_args(mname));
            return 0;
        }
        recv = ST_expr_new(se->arena, ST_EX_UNARY, base->line, base->col);
        recv->unary.op = ST_cstr_to_str("&");
        recv->unary.operand = base;
        recv->unary.implicit_recv = call_temp;
    } else if (!want_ptr && bt->kind == ST_TY_PTR) {
        recv = ST_expr_new(se->arena, ST_EX_UNARY, base->line, base->col);
        recv->unary.op = ST_cstr_to_str("*");
        recv->unary.operand = base;
    }

    callee->kind = ST_EX_IDENT;
    callee->name = mangled;
    ST_arg_t first = {.value = recv};
    ST_da_append_arena(se->arena, &e->call.args, first);
    for (u32 k = e->call.args.count - 1; k > 0; k--)
        e->call.args.items[k] = e->call.args.items[k - 1];
    e->call.args.items[0] = first;
    return 1;
}

// 'x.f(args)' where x has no member 'f' but a free function 'f' exists: call 'f(x, args)'.
// The receiver is adjusted like a method receiver: '&x' when the first parameter is a
// pointer and x is not, '*x' in the other direction.
static b8 ST_has_generic_overload(ST_sema_t *se, ST_string_t name);
static b8 ST_try_ufcs_call(ST_sema_t *se, ST_expr_t *e) {
    ST_expr_t *callee = e->call.callee;
    ST_expr_t *base = callee->field.base;
    ST_string_t mname = callee->field.name;
    ST_ty_t *bt = ST_type_expr(se, base);
    if (!bt)
        return 0;
    ST_ty_t *st = bt->kind == ST_TY_PTR ? bt->inner : bt;
    if (!st || st->is_trait_witness)
        return 0;
    if (st->kind == ST_TY_STRING &&
        (ST_string_eq_cstr(mname, "ptr") || ST_string_eq_cstr(mname, "len")))
        return 0;
    if (st->kind == ST_TY_TAG_UNION) {
        if (ST_string_eq_cstr(mname, "kind") || !st->decl)
            return 0;
        ST_forrange(0, st->decl->tag_union.variants.count)
            if (ST_string_eq(st->decl->tag_union.variants.items[i].name, mname))
                return 0;
    }
    if (st->kind == ST_TY_STRUCT || st->kind == ST_TY_DYN_ARRAY || st->kind == ST_TY_SLICE) {
        if (st->decl)
            ST_complete_ty(se, st);
        ST_forrange(0, st->fields.count)
            if (ST_string_eq(st->fields.items[i].name, mname))
                return 0;
    }

    // a real method of the receiver's type always wins over a free function
    if ((st->kind == ST_TY_STRUCT || st->kind == ST_TY_TAG_UNION) && st->decl) {
        ST_inst_info_t *info = ST_inst_info_find(se, st);
        ST_string_t tname = info ? info->tmpl->name : st->decl->name;
        u32 total = tname.len + 2 + mname.len;
        u8 *buf = ST_arena_push(se->arena, total);
        memcpy(buf, tname.data, tname.len);
        buf[tname.len] = '_';
        buf[tname.len + 1] = '_';
        memcpy(buf + tname.len + 2, mname.data, mname.len);
        ST_string_t mangled = {.data = buf, .len = total};
        if (ST_sym_find_in(&se->globals, mangled) || ST_sym_find_in(&se->templates, mangled))
            return 0;
    }

    if (callee->field.ufcs_name.len)
        mname = callee->field.ufcs_name; // the mangled name the module pass resolved
    ST_sym_t *fsym = ST_sym_find_in(&se->globals, mname);
    ST_sym_t *tsym = ST_sym_find_in(&se->templates, mname);
    ST_syms_t *ovl = ST_overload_find(se, mname);
    b8 is_fn = (fsym && fsym->kind == ST_SYM_FN) ||
               (tsym && tsym->decl && tsym->decl->kind == ST_DE_FN) || (ovl && ovl->count);
    if (!is_fn)
        return 0;

    ST_decl_t *md = fsym && fsym->decl ? fsym->decl : tsym ? tsym->decl : NULL;
    if (!md && ovl && ovl->count == 1 && ovl->items[0]->decl)
        md = ovl->items[0]->decl;
    ST_expr_t *recv = base;
    if (md && md->kind == ST_DE_FN && md->fn.sig.params.count) {
        ST_tyexpr_t *recv_te = md->fn.sig.params.items[0].te;
        b8 want_ptr = recv_te && recv_te->kind == ST_TE_PTR;
        b8 want_val = recv_te && !want_ptr && recv_te->kind != ST_TE_NAME;
        (void)want_val;
        if (want_ptr && bt->kind != ST_TY_PTR) {
            b8 call_temp = base->kind == ST_EX_CALL || base->kind == ST_EX_STRUCT_LIT;
            if (call_temp || ST_expr_is_addressable(se, base)) {
                recv = ST_expr_new(se->arena, ST_EX_UNARY, base->line, base->col);
                recv->unary.op = ST_cstr_to_str("&");
                recv->unary.operand = base;
                recv->unary.implicit_recv = call_temp;
            }
        } else if (recv_te && !want_ptr && bt->kind == ST_TY_PTR && recv_te->kind != ST_TE_NAME) {
            recv = ST_expr_new(se->arena, ST_EX_UNARY, base->line, base->col);
            recv->unary.op = ST_cstr_to_str("*");
            recv->unary.operand = base;
        }
    }

    callee->kind = ST_EX_IDENT;
    callee->name = mname;
    ST_arg_t first = {.value = recv};
    ST_da_append_arena(se->arena, &e->call.args, first);
    for (u32 k = e->call.args.count - 1; k > 0; k--)
        e->call.args.items[k] = e->call.args.items[k - 1];
    e->call.args.items[0] = first;
    return 1;
}

static ST_tyexpr_t *ST_expr_as_tyexpr(ST_sema_t *se, ST_expr_t *e) {
    switch (e->kind) {
        case ST_EX_IDENT: {
            ST_tyexpr_t *te = ST_tyexpr_new(se->arena, ST_TE_NAME, e->line, e->col);
            te->name = e->name;
            te->is_generic_param = e->is_generic_param;
            return te;
        }
        case ST_EX_UNARY: {
            if (!ST_string_eq_cstr(e->unary.op, "*"))
                break;
            ST_tyexpr_t *inner = ST_expr_as_tyexpr(se, e->unary.operand);
            if (!inner)
                return NULL;
            ST_tyexpr_t *te = ST_tyexpr_new(se->arena, ST_TE_PTR, e->line, e->col);
            te->inner = inner;
            return te;
        }
        case ST_EX_CALL: {
            if (!e->call.callee || e->call.callee->kind != ST_EX_IDENT)
                break;
            ST_tyexpr_t *te = ST_tyexpr_new(se->arena, ST_TE_GENERIC_INST, e->line, e->col);
            te->name = e->call.callee->name;
            for (u32 i = 0; i < e->call.args.count; i++) {
                ST_arg_t *a = &e->call.args.items[i];
                if (a->name.len || a->is_pack_spread)
                    return NULL;
                ST_tyexpr_t *sub = ST_expr_as_tyexpr(se, a->value);
                if (!sub)
                    return NULL;
                ST_da_append_arena(se->arena, &te->generic_args, sub);
            }
            return te;
        }
        default:
        break;
    }
    ST_diag_error(&se->diag, e->line, e->col,
                  "expected a type here: a trait instance is written 'trait(Type).method(...)'");
    return NULL;
}

static void ST_witness_scan(ST_sema_t *se, ST_ht_t *ht, ST_ty_t *want, b8 is_global_level,
                            ST_syms_t *out) {
    for (u32 i = 0; i < ht->capacity; i++) {
        ST_ht_generic_t *k = ht->slots[i].key;
        ST_ht_generic_t *v = ht->slots[i].value;
        if (!k || k == (ST_ht_generic_t *)1 || !v || !v->tag)
            continue;
        ST_sym_t *sym = v->tag;
        if (sym->kind != ST_SYM_VAR && sym->kind != ST_SYM_GLOBAL && sym->kind != ST_SYM_CONST)
            continue;
        if (!sym->t || !ST_ty_equal(sym->t, want))
            continue;
        if (memchr(sym->name.data, '$', sym->name.len))
            continue;
        if (is_global_level && sym->decl && !sym->decl->is_pub &&
            !ST_string_eq(sym->decl->file, se->diag.file))
            continue;
        b8 seen = 0;
        for (u32 j = 0; j < out->count; j++)
            if (out->items[j] == sym)
                seen = 1;
        if (!seen)
            ST_da_append_arena(se->arena, out, sym);
    }
}

static ST_sym_t *ST_find_witness_by_type(ST_sema_t *se, ST_ty_t *want, u32 line, u32 col) {
    ST_syms_t hits = {0};
    for (ST_scope_t *s = se->scope; s && !hits.count; s = s->parent)
        ST_witness_scan(se, &s->table, want, 0, &hits);
    if (!hits.count)
        ST_witness_scan(se, &se->globals, want, 1, &hits);
    if (!hits.count) {
        ST_diag_error(&se->diag, line, col,
                      "no implementation of '%s' is in scope; declare one with "
                      "'name := %s { ... };'",
                      ST_tstr(se, want), ST_tstr(se, want));
        return NULL;
    }
    if (hits.count > 1) {
        ST_diag_error(&se->diag, line, col,
                      "ambiguous implementation of '%s': '" ST_sv_fmt "' and '" ST_sv_fmt
                      "' are both in scope; call the method on one of them by name",
                      ST_tstr(se, want), ST_sv_args(hits.items[0]->name),
                      ST_sv_args(hits.items[1]->name));
        return NULL;
    }
    return hits.items[0];
}

static i32 ST_try_trait_instance_call(ST_sema_t *se, ST_expr_t *e) {
    ST_expr_t *callee = e->call.callee;
    ST_expr_t *inst = callee->field.base;
    if (!inst || inst->kind != ST_EX_CALL || !inst->call.callee ||
        inst->call.callee->kind != ST_EX_IDENT)
        return 0;
    ST_sym_t *tsym = ST_sym_find(se, inst->call.callee->name);
    if (!tsym || tsym->kind != ST_SYM_TYPE || !tsym->decl || tsym->decl->kind != ST_DE_TRAIT)
        return 0;
    ST_decl_t *trait = tsym->decl;

    if (inst->call.args.count != trait->trait_.generics.count) {
        ST_diag_error(&se->diag, inst->line, inst->col,
                      "trait '" ST_sv_fmt "' expects %u type argument(s), got %u",
                      ST_sv_args(trait->name), trait->trait_.generics.count,
                      inst->call.args.count);
        return -1;
    }
    ST_tys_t targs = {0};
    for (u32 i = 0; i < inst->call.args.count; i++) {
        ST_arg_t *a = &inst->call.args.items[i];
        ST_tyexpr_t *te = a->name.len || a->is_pack_spread ? NULL : ST_expr_as_tyexpr(se, a->value);
        if (!te) {
            if (a->name.len || a->is_pack_spread)
                ST_diag_error(&se->diag, a->value->line, a->value->col,
                              "a trait instance takes plain type arguments");
            return -1;
        }
        ST_ty_t *ty = ST_resolve_tyexpr(se, te);
        if (!ty)
            return -1;
        ST_da_append_arena(se->arena, &targs, ty);
    }
    ST_ty_t *want = ST_instantiate_trait_witness(se, trait, targs, inst->line, inst->col);
    if (!want)
        return -1;
    ST_sym_t *w = ST_find_witness_by_type(se, want, inst->line, inst->col);
    if (!w)
        return -1;
    if (ST_sym_find(se, w->name) != w) {
        ST_diag_error(&se->diag, inst->line, inst->col,
                      "the implementation of '%s' named '" ST_sv_fmt "' is shadowed here by "
                      "another binding of the same name",
                      ST_tstr(se, want), ST_sv_args(w->name));
        return -1;
    }
    inst->kind = ST_EX_IDENT;
    inst->name = w->name;
    inst->ty = NULL;
    return 1;
}

static i32 ST_try_witness_generic_call(ST_sema_t *se, ST_expr_t *e) {
    ST_expr_t *callee = e->call.callee;
    ST_expr_t *base = callee->field.base;
    if (!base || base->kind != ST_EX_IDENT)
        return 0;
    ST_ty_t *bt = ST_type_expr(se, base);
    if (!bt || !bt->is_trait_witness || !bt->trait_decl)
        return 0;
    ST_decl_t *trait = bt->trait_decl;
    ST_string_t mname = callee->field.name;

    ST_trait_method_t *tm = NULL;
    for (u32 i = 0; i < trait->trait_.methods.count; i++) {
        ST_trait_method_t *c = &trait->trait_.methods.items[i];
        if (c->sig.generics.count && ST_string_eq(c->name, mname) &&
            (c->sig.params.count == e->call.args.count ||
             c->sig.params.count == e->call.args.count + 1)) {
            tm = c;
            break;
        }
    }
    if (!tm)
        return 0;

    ST_sym_t *wsym = NULL;
    if (se->cur_fn_decl && se->cur_fn_decl->kind == ST_DE_FN)
        for (u32 i = 0; i < se->cur_fn_decl->fn.where_static_params.count; i++)
            if (ST_string_eq(se->cur_fn_decl->fn.where_static_params.items[i], base->name)) {
                wsym = ST_sym_find_in(&se->globals, se->cur_fn_decl->fn.where_static_syms.items[i]);
                break;
            }
    if (!wsym)
        wsym = ST_sym_find(se, base->name);
    ST_expr_t *init = NULL;
    if (wsym && wsym->decl) {
        if (wsym->decl->kind == ST_DE_CONST)
            init = wsym->decl->const_.value;
        else if (wsym->decl->kind == ST_DE_GLOBAL)
            init = wsym->decl->global_.init;
    }
    if (!init || init->kind != ST_EX_STRUCT_LIT) {
        ST_diag_error(&se->diag, callee->line, callee->col,
                      "'" ST_sv_fmt "' has its own generic parameters, so it can only be called "
                      "on a named witness known at compile time (a global declared as "
                      "'name := " ST_sv_fmt "(...) { ... };', or a 'where' witness)",
                      ST_sv_args(mname), ST_sv_args(trait->name));
        return -1;
    }

    ST_string_t impl_name = {0};
    for (u32 i = 0; i < init->struct_lit.generic_impl_methods.count; i++)
        if (ST_string_eq(init->struct_lit.generic_impl_methods.items[i], mname)) {
            impl_name = init->struct_lit.generic_impl_names.items[i];
            break;
        }
    if (!impl_name.len)
        return 0;

    b8 inject_self = 0;
    u32 self_idx = 0;
    for (u32 i = 0; i < bt->fields.count; i++)
        if (ST_string_eq_cstr(bt->fields.items[i].name, "self")) {
            inject_self = tm->sig.params.count == e->call.args.count + 1;
            self_idx = i;
            break;
        }

    callee->kind = ST_EX_IDENT;
    callee->name = impl_name;
    if (inject_self) {
        ST_expr_t *self_ref = ST_expr_new(se->arena, ST_EX_FIELD, base->line, base->col);
        self_ref->field.base = base;
        self_ref->field.name = ST_cstr_to_str("self");
        self_ref->ty = bt->fields.items[self_idx].ty;
        ST_arg_t first = {.value = self_ref};
        ST_da_append_arena(se->arena, &e->call.args, first);
        for (u32 k = e->call.args.count - 1; k > 0; k--)
            e->call.args.items[k] = e->call.args.items[k - 1];
        e->call.args.items[0] = first;
    }
    return 1;
}

static b8 ST_try_static_method_call(ST_sema_t *se, ST_expr_t *e) {
    ST_expr_t *callee = e->call.callee;
    ST_expr_t *base = callee->field.base;
    if (!base || base->kind != ST_EX_IDENT)
        return 0;
    ST_sym_t *tsym0 = ST_sym_find(se, base->name);
    if (!tsym0 || tsym0->kind != ST_SYM_TYPE || !tsym0->decl)
        return 0;
    ST_decl_t *td = tsym0->decl;
    if (td->kind != ST_DE_STRUCT && td->kind != ST_DE_TAG_UNION)
        return 0;
    ST_string_t mname = callee->field.name;
    ST_string_t tname = td->name;
    u32 total = tname.len + 2 + mname.len;
    u8 *buf = ST_arena_push(se->arena, total);
    memcpy(buf, tname.data, tname.len);
    buf[tname.len] = '_';
    buf[tname.len + 1] = '_';
    memcpy(buf + tname.len + 2, mname.data, mname.len);
    ST_string_t mangled = {.data = buf, .len = total};
    ST_sym_t *fsym = ST_sym_find_in(&se->globals, mangled);
    ST_sym_t *tsym = ST_sym_find_in(&se->templates, mangled);
    ST_decl_t *md = fsym && fsym->decl ? fsym->decl : tsym ? tsym->decl : NULL;
    if (!md || md->kind != ST_DE_FN)
        return 0;
    if (md->fn.sig.params.count &&
        ST_string_eq_cstr(md->fn.sig.params.items[0].name, "self")) {
        ST_diag_error(&se->diag, e->line, e->col,
                      "'" ST_sv_fmt "' takes 'self'; call it on a value of '" ST_sv_fmt "'",
                      ST_sv_args(mname), ST_sv_args(base->name));
        return 0;
    }
    callee->kind = ST_EX_IDENT;
    callee->name = mangled;
    return 1;
}

static ST_sym_t *ST_enum_name_helper(ST_sema_t *se, ST_ty_t *et, u32 line, u32 col) {
    ST_decl_t *ed = et->decl;
    char hn[512];
    int hl = snprintf(hn, sizeof(hn), "__enum_name__" ST_sv_fmt, ST_sv_args(ed->name));
    u8 *hb = ST_arena_push(se->arena, (u32)hl);
    memcpy(hb, hn, (u32)hl);
    ST_string_t hname = {.data = hb, .len = (u32)hl};
    ST_sym_t *existing = ST_sym_find_in(&se->globals, hname);
    if (existing)
        return existing;

    u32 cap = 256 + ed->name.len * 2 + hname.len;
    ST_forrange(0, ed->enum_.variants.count)
        cap += 64 + ed->enum_.variants.items[i].name.len * 2;
    char *buf = ST_arena_push(se->arena, cap);
    u32 n = (u32)snprintf(buf, cap, "fn " ST_sv_fmt "(v: " ST_sv_fmt ") -> string {\n    if v {\n",
                          ST_sv_args(hname), ST_sv_args(ed->name));
    ST_forrange(0, ed->enum_.variants.count) {
        ST_string_t vn = ed->enum_.variants.items[i].name;
        n += (u32)snprintf(buf + n, cap - n, "        case ." ST_sv_fmt " { return \"" ST_sv_fmt "\"; }\n",
                           ST_sv_args(vn), ST_sv_args(vn));
    }
    n += (u32)snprintf(buf + n, cap - n, "        default { return \"\"; }\n    }\n    return \"\";\n}\n");

    ST_string_t src = {.data = (u8 *)buf, .len = n};
    ST_string_t file = ST_cstr_to_str("<enum_name>");
    ST_tokens_t toks = ST_lex(se->arena, src, file);
    ST_program_t tmp = {0};
    if (!toks.ok || !ST_parse(se->arena, toks, src, file, se->srcs, &tmp) || !tmp.decls.count) {
        ST_diag_error(&se->diag, line, col, "internal: could not generate 'enum_name' helper");
        return NULL;
    }
    ST_decl_t *d = tmp.decls.items[0];
    d->file = ed->file;
    d->is_pub = ed->is_pub;
    ST_sym_t *sym = ST_sym_new(se, ST_SYM_FN, d->name, d, NULL, line, col);
    d->sema_sym = sym;
    ST_sym_insert(se, &se->globals, sym);
    ST_build_fn_ty(se, sym, &d->fn.sig);
    if (se->prog)
        ST_da_append_arena(se->arena, &se->prog->decls, d);
    return sym;
}

static void ST_try_enum_name_call(ST_sema_t *se, ST_expr_t *e) {
    ST_expr_t *callee = e->call.callee;
    if (!callee || callee->kind != ST_EX_IDENT || !ST_string_eq_cstr(callee->name, "enum_name"))
        return;
    if (ST_sym_find(se, callee->name))
        return;
    if (e->call.args.count != 1 || e->call.args.items[0].name.len) {
        ST_diag_error(&se->diag, e->line, e->col,
                      "'enum_name' takes exactly one enum value, e.g. 'enum_name(color)'");
        return;
    }
    ST_ty_t *at = ST_type_expr(se, e->call.args.items[0].value);
    if (!at)
        return;
    if (at->kind != ST_TY_ENUM || !at->decl) {
        ST_diag_error(&se->diag, e->call.args.items[0].value->line,
                      e->call.args.items[0].value->col,
                      "'enum_name' expects an enum value, got '%s'", ST_tstr(se, at));
        return;
    }
    ST_sym_t *h = ST_enum_name_helper(se, at, e->line, e->col);
    if (h)
        callee->name = h->name;
}

static ST_tys_t *ST_type_call(ST_sema_t *se, ST_expr_t *e) {
    {
        // 'x.f(args)' on a value with no member 'f': a free function 'f(x, args)'. A bare name
        // as the receiver must be a variable (otherwise it is a module or a type).
        ST_expr_t *uc = e->call.callee;
        if (uc && uc->kind == ST_EX_FIELD && uc->field.base) {
            ST_expr_t *ub = uc->field.base;
            b8 safe = 1;
            if (ub->kind == ST_EX_IDENT) {
                ST_sym_t *us = ST_sym_find_expr(se, ub);
                safe = us && us->kind != ST_SYM_MODULE && us->kind != ST_SYM_TYPE &&
                       us->kind != ST_SYM_FN;
            } else if (ub->kind == ST_EX_FIELD) {
                safe = 0; // could be a module-qualified name, leave it to the existing paths
            }
            if (safe)
                ST_try_ufcs_call(se, e);
        }
    }
    if (!ST_try_erased_call(se, e))
        ST_try_closure_call(se, e);
    ST_try_enum_name_call(se, e);
    ST_expand_pack_spread_args(se, e);
    ST_expr_t *callee = e->call.callee;
    if (callee && callee->kind == ST_EX_FIELD && callee->field.base &&
        ST_try_static_method_call(se, e))
        callee = e->call.callee;
    if (callee && callee->kind == ST_EX_FIELD && callee->field.base) {
        if (ST_try_trait_instance_call(se, e) < 0)
            return NULL;
        i32 wr = ST_try_witness_generic_call(se, e);
        if (wr < 0)
            return NULL;
        if (wr > 0 || ST_try_method_call(se, e))
            callee = e->call.callee;
    }
    ST_sym_t *sym = NULL;
    ST_ty_t *fnty = NULL;

    ST_decl_t *fn_tmpl = NULL;

    if (callee && callee->kind == ST_EX_IDENT &&
        ST_type_call_try_overload(se, e, callee, &sym, &fnty)) {
    } else if (callee && callee->kind == ST_EX_IDENT) {
        sym = ST_sym_find_expr(se, callee);
        if (sym && sym->kind == ST_SYM_FN && sym->decl &&
            !ST_string_eq(callee->name, sym->decl->name))
            callee->name = sym->decl->name;
        if (sym && sym->kind == ST_SYM_FN && !sym->t && sym->decl &&
            sym->decl->kind == ST_DE_FN && sym->decl->fn.sig.generics.count) {
            ST_decl_t *tdecl = ST_select_fn_template(se, callee->name, e);
            if (tdecl) {
                fn_tmpl = tdecl;
                sym = NULL;
            }
        }
        // A plain function and generic templates may share a name (e.g. the base case of a
        // recursive variadic: 'fn f() {..}' next to 'fn f(x: $T, rest: $U...) {..}').
        // Prefer the plain function when it accepts the call, otherwise the template.
        if (fn_tmpl && !ST_fn_template_arity_ok(fn_tmpl, e->call.args.count)) {
            ST_sym_t *plain = ST_find_plain_overload(se, callee->name, e);
            if (plain) {
                fn_tmpl = NULL;
                sym = plain;
            }
        } else if (!fn_tmpl && sym && sym->kind == ST_SYM_FN && sym->t && sym->decl &&
                   sym->decl->kind == ST_DE_FN && !sym->decl->fn.sig.generics.count &&
                   ST_has_generic_overload(se, callee->name) &&
                   !ST_plain_fn_accepts(se, sym, e)) {
            ST_sym_t *plain = ST_find_plain_overload(se, callee->name, e);
            if (plain) {
                sym = plain;
            } else {
                ST_decl_t *td = ST_select_fn_template(se, callee->name, e);
                if (td && ST_fn_template_arity_ok(td, e->call.args.count)) {
                    fn_tmpl = td;
                    sym = NULL;
                }
            }
        }
        if (!sym) {
            ST_decl_t *tdecl = fn_tmpl ? fn_tmpl : ST_select_fn_template(se, callee->name, e);
            if (tdecl)
                fn_tmpl = tdecl;
            else if (ST_sym_find_in(&se->templates, callee->name))
                ST_diag_error(&se->diag, callee->line, callee->col,
                              "'" ST_sv_fmt "' is a generic type, it cannot be called",
                              ST_sv_args(callee->name));
            else
                ST_diag_error(&se->diag, callee->line, callee->col,
                              "call to undeclared function '" ST_sv_fmt"'",
                              ST_sv_args(callee->name));

        } else if (sym->kind != ST_SYM_FN && sym->kind != ST_SYM_VAR) {
            ST_diag_error(&se->diag, callee->line, callee->col,
                          "'" ST_sv_fmt "' is a %s, it cannot be called", ST_sv_args(callee->name),
                          ST_sym_kind_str(sym->kind));
            ST_diag_note_in_file(se, ST_sym_file(sym), sym->line, sym->col,
                                 "'" ST_sv_fmt "' is declared here", ST_sv_args(callee->name));
            sym = NULL;
        } else {
            fnty = sym->t;
            callee->ty = sym->t;
            if (fnty && fnty->kind == ST_TY_PTR && fnty->inner && fnty->inner->kind == ST_TY_FN)
                fnty = fnty->inner;
            if (sym->kind == ST_SYM_VAR && fnty && fnty->kind != ST_TY_FN) {
                ST_diag_error(&se->diag, callee->line, callee->col,
                              "cannot call a value of type '%s'", ST_tstr(se, fnty));
                fnty = NULL;
                sym = NULL;
            }
        }
    } else if (callee) {
        if (callee->kind == ST_EX_FIELD && callee->field.base) {
            ST_ty_t *base_ty = ST_type_expr(se, callee->field.base);
            if (base_ty && base_ty->is_trait_witness) {
                ST_string_t base_name = callee->field.name;
                for (u32 fi = 0; fi < base_ty->fields.count; fi++) {
                    ST_string_t fname = base_ty->fields.items[fi].name;
                    b8 is_candidate =
                        (fname.len == base_name.len &&
                         memcmp(fname.data, base_name.data, base_name.len) == 0) ||
                        (fname.len > base_name.len + 4 &&
                         memcmp(fname.data, base_name.data, base_name.len) == 0 &&
                         memcmp(fname.data + base_name.len, "$ovl", 4) == 0);
                    if (!is_candidate)
                        continue;
                    ST_ty_t *cand_ty = base_ty->fields.items[fi].ty;
                    if (!cand_ty || cand_ty->kind != ST_TY_FN)
                        continue;
                    u32 pc = cand_ty->params.count;
                    if (pc != e->call.args.count && pc != e->call.args.count + 1)
                        continue;
                    u32 arg_off = (pc == e->call.args.count + 1) ? 1 : 0;
                    b8 matches = 1;
                    for (u32 ai = 0; ai < e->call.args.count; ai++) {
                        ST_ty_t *at = ST_type_expr(se, e->call.args.items[ai].value);
                        ST_ty_t *pt =
                            (ai + arg_off) < pc ? cand_ty->params.items[ai + arg_off] : NULL;
                        if (at && pt && !ST_ty_arg_coerces(se, at, pt)) {
                            matches = 0;
                            break;
                        }
                    }
                    if (matches) {
                        callee->field.name = fname;
                        break;
                    }
                }
            }
        }
        fnty = ST_type_expr(se, callee);
        if (fnty && fnty->kind == ST_TY_PTR && fnty->inner && fnty->inner->kind == ST_TY_FN)
            fnty = fnty->inner;

        if (fnty && fnty->kind == ST_TY_FN && callee->kind == ST_EX_FIELD &&
            (fnty->params.count > e->call.args.count || fnty->has_any_pack)) {
            ST_ty_t *base_ty = callee->field.base ? callee->field.base->ty : NULL;
            if (base_ty && base_ty->is_trait_witness) {
                i32 self_idx = -1;
                for (u32 fi = 0; fi < base_ty->fields.count; fi++)
                    if (ST_string_eq_cstr(base_ty->fields.items[fi].name, "self")) {
                        self_idx = (i32)fi;
                        break;
                    }

                // Recover the trait's own declared signature for this method (via the
                // witness's back-pointer) so we can see which trailing params, beyond
                // the injected 'self', still have default values to fall back on.
                ST_fn_sig_t *msig = NULL;
                if (base_ty->trait_decl) {
                    ST_string_t mname = callee->field.name;
                    for (u32 ci = 0; ci < mname.len; ci++) {
                        if (mname.data[ci] == '$') { // strip a 'name$ovlN' overload suffix
                            mname.len = ci;
                            break;
                        }
                    }
                    i32 midx = ST_trait_method_index(base_ty->trait_decl, mname);
                    if (midx >= 0)
                        msig = &base_ty->trait_decl->trait_.methods.items[midx].sig;
                }

                u32 supplied = e->call.args.count;
                b8 has_pack = fnty->has_any_pack && fnty->params.count > 0;
                u32 needed = fnty->params.count - (has_pack ? 1 : 0);
                b8 explicit_self = supplied > 0 &&
                                   e->call.args.items[0].value->kind == ST_EX_FIELD &&
                                   ST_string_eq_cstr(e->call.args.items[0].value->field.name, "self");
                b8 have_self = self_idx >= 0 && !explicit_self &&
                               (needed >= supplied + 1 || (has_pack && supplied + 1 >= needed));

                if (have_self) {
                    u32 still_missing = needed > supplied + 1 ? needed - (supplied + 1) : 0;
                    b8 all_have_defaults = 1;
                    if (still_missing > 0) {
                        if (!msig || msig->params.count != fnty->params.count)
                            all_have_defaults = 0;
                        else
                            for (u32 pi = supplied + 1; pi < needed; pi++)
                                if (!msig->params.items[pi].def) {
                                    all_have_defaults = 0;
                                    break;
                                }
                    }

                    if (all_have_defaults) {
                        ST_expr_t *self_ref =
                            ST_expr_new(se->arena, ST_EX_FIELD, callee->line, callee->col);
                        self_ref->field.base = callee->field.base;
                        self_ref->field.name = ST_cstr_to_str("self");
                        self_ref->ty = base_ty->fields.items[(u32)self_idx].ty;

                        ST_args_t new_args = {0};
                        ST_arg_t self_arg = {.name = (ST_string_t){0}, .value = self_ref};
                        ST_da_append_arena(se->arena, &new_args, self_arg);
                        ST_forrange(0, e->call.args.count)
                            ST_da_append_arena(se->arena, &new_args, e->call.args.items[i]);
                        for (u32 pi = supplied + 1; pi < needed; pi++) {
                            ST_expr_t *dv = ST_clone_default_at_call_site(
                                se, msig->params.items[pi].def, e);
                            ST_type_expr(se, dv);
                            ST_arg_t darg = {.name = (ST_string_t){0}, .value = dv};
                            ST_da_append_arena(se->arena, &new_args, darg);
                        }
                        e->call.args = new_args;
                    }
                }
            }
        }

        if (fnty && fnty->kind != ST_TY_FN) {
            ST_diag_error(&se->diag, callee->line, callee->col, "cannot call a value of type '%s'",
                          ST_tstr(se, fnty));
            fnty = NULL;
        }
    }

    ST_forrange(0, e->call.args.count) {
        ST_expr_t *av = e->call.args.items[i].value;
        if (fn_tmpl && i < fn_tmpl->fn.sig.params.count &&
            fn_tmpl->fn.sig.params.items[i].is_type_param)
            continue;
        if (av->kind == ST_EX_IDENT) {
            ST_sym_t *tsym = ST_sym_find(se, av->name);
            b8 wants_type = 0;
            if (fn_tmpl && i < fn_tmpl->fn.sig.params.count)
                wants_type = ST_tyexpr_is_type_value(se, fn_tmpl->fn.sig.params.items[i].te);
            else if (fnty && fnty->kind == ST_TY_FN && i < fnty->params.count)
                wants_type = ST_ty_is_type_value(se, fnty->params.items[i]);
            if (tsym && tsym->kind == ST_SYM_TYPE && !wants_type) {
                ST_stringify_type_arg(se, av, ST_ty_for_decls(&se->tys, tsym->decl));
                continue;
            }
        }
        ST_ty_t *pt = (fnty && i < fnty->params.count) ? fnty->params.items[i] : NULL;
        ST_ty_t *at;
        ST_enum_expect_walk(se, av, pt);
        if (pt && (ST_dot_field(av) || ST_is_infer_ctor(av)) && ST_lit_takes_expected(se, av, pt)) {
            at = ST_type_struct_lit(se, av, pt);
            av->ty = at;
        } else if (av->kind == ST_EX_STRUCT_LIT && av->struct_lit.is_bracket_lit) {
            at = ST_type_struct_lit(se, av, pt);
            av->ty = at;
        } else {
            at = ST_type_expr(se, av);
        }
        if (at && at->kind == ST_TY_TYPEID) {
            ST_ty_t *named = av->kind == ST_EX_TYPEOF && av->tyop.operand ? av->tyop.operand->ty
                : NULL;
            if (named)
                ST_stringify_type_arg(se, av, named);
        }
    }

    if (fn_tmpl) {
        ST_ht_t bindings;
        ST_ht_init(se->arena, &bindings, 8);
        ST_fn_sig_t *tsig = &fn_tmpl->fn.sig;

        i32 pack_idx = -1;
        if (tsig->has_generic_pack)
            pack_idx = (i32)tsig->params.count - 1;

        u32 fixed_fill_count = 0;
        {
            u32 n_unnamed = 0;
            ST_forrange(0, e->call.args.count) if (!e->call.args.items[i].name.len) n_unnamed++;

            if (pack_idx < 0)
                fixed_fill_count = n_unnamed;
            else {
                u32 arg_pos = 0;
                for (i32 pi = 0; pi < pack_idx; pi++) {
                    if (fixed_fill_count >= n_unnamed)
                        break;
                    ST_param_t *fp = &tsig->params.items[pi];
                    if (fp->def) {
                        ST_ty_t *dty = fp->def->ty ? fp->def->ty : ST_type_expr(se, fp->def);
                        u32 seen = 0;
                        ST_ty_t *at = NULL;
                        ST_forrange(0, e->call.args.count) {
                            if (e->call.args.items[i].name.len)
                                continue;
                            if (seen == arg_pos) {
                                at = e->call.args.items[i].value->ty;
                                break;
                            }
                            seen++;
                        }
                        if (at && dty && !ST_ty_coerces(se, at, dty))
                            break;
                    }
                    fixed_fill_count++;
                    arg_pos++;
                }
            }
        }

        b8 has_bound_str = 0;
        ST_string_t bound_str_param = {0}, bound_str_value = {0};

        u32 pos = 0;
        u32 n_pack_args = 0;
        b8 unify_ok = 1;
        ST_expr_t *fixed_vals[64] = {0};
        ST_exprs_t pack_vals = {0};
        ST_forrange(0, e->call.args.count) {
            ST_arg_t *arg = &e->call.args.items[i];
            u32 idx = tsig->params.count;
            if (arg->name.len) {
                for (u32 k = 0; k < tsig->params.count; k++)
                    if (ST_string_eq(tsig->params.items[k].name, arg->name)) {
                    idx = k;
                    break;
                }
                if (pack_idx >= 0 && (i32)idx >= pack_idx) {
                    ST_diag_error(&se->diag, arg->value->line, arg->value->col,
                                  "cannot pass a named argument into '" ST_sv_fmt "...' pack "
                                  "elements are always positional",
                                  ST_sv_args(tsig->params.items[pack_idx].name));
                    unify_ok = 0;
                    continue;
                }
            } else if (pack_idx >= 0 && pos >= fixed_fill_count) {
                idx = (u32)pack_idx + (pos - fixed_fill_count);
                pos++;
            } else
                idx = pos++;

            if (pack_idx >= 0 && (i32)idx >= pack_idx) {
                u32 k = idx - (u32)pack_idx;
                n_pack_args = k + 1;
                ST_da_append_arena(se->arena, &pack_vals, arg->value);
                ST_tyexpr_t *elem_te = tsig->params.items[pack_idx].te;
                ST_tyexpr_t *indexed = ST_pack_elem_te(se, elem_te, k);
                if (!indexed) {
                    ST_diag_error(&se->diag, arg->value->line, arg->value->col,
                                  "only a bare '$T...' pack element type is supported right now "
                                  "(not '*$T...' or similar)");
                    unify_ok = 0;
                    continue;
                }
                if (arg->value->ty)
                    if (!ST_unify_tyexpr(se, indexed, arg->value->ty, &bindings, arg->value->line,
                                         arg->value->col))
                    unify_ok = 0;
                continue;
            }

            if (idx < tsig->params.count && idx < 64)
                fixed_vals[idx] = arg->value;

            if (idx < tsig->params.count && tsig->params.items[idx].is_type_param) {
                ST_tyexpr_t *tte = ST_expr_to_tyexpr(se, arg->value);
                ST_ty_t *targ = tte ? ST_resolve_tyexpr(se, tte) : NULL;
                if (!targ) {
                    ST_diag_error(&se->diag, arg->value->line, arg->value->col,
                                  "argument '" ST_sv_fmt "' expects a type",
                                  ST_sv_args(tsig->params.items[idx].name));
                    unify_ok = 0;
                    continue;
                }
                ST_string_t tname = tsig->params.items[idx].name;
                ST_ht_generic_t *tbk = ST_arena_push(se->arena, sizeof(*tbk));
                tbk->tag = tname.data;
                tbk->size = tname.len;
                ST_ht_set(&bindings, tbk, (ST_ht_generic_t){.tag = targ, .size = 0});
                continue;
            }

            b8 literal_fits_bound = 0;
            if (idx < tsig->params.count && tsig->params.items[idx].te && arg->value->ty &&
                tsig->params.items[idx].te->is_generic_param &&
                (arg->value->ty == se->tys.untyped_int || arg->value->ty == se->tys.untyped_float)) {
                ST_string_t gname = tsig->params.items[idx].te->name;
                ST_ht_generic_t gk = {.tag = gname.data, .size = gname.len};
                ST_ty_t *gbound = (ST_ty_t *)ST_ht_get(&bindings, gk).tag;
                literal_fits_bound = gbound && ST_ty_coerces(se, arg->value->ty, gbound);
            }
            if (!literal_fits_bound && idx < tsig->params.count && tsig->params.items[idx].te &&
                arg->value->ty)
                if (!ST_unify_tyexpr(se, tsig->params.items[idx].te, arg->value->ty, &bindings,
                                     arg->value->line, arg->value->col))
                unify_ok = 0;

            if (unify_ok && !has_bound_str && idx < tsig->params.count &&
                tsig->params.items[idx].te && !tsig->params.items[idx].te->is_generic_param &&
                ST_tyexpr_generics_bound(tsig->params.items[idx].te, &bindings)) {
                ST_ht_t *save_gb = se->generic_bindings;
                ST_string_t save_file, save_src;
                ST_diag_switch_file(se, fn_tmpl->file, &save_file, &save_src);
                se->generic_bindings = &bindings;
                ST_ty_t *pty = ST_resolve_tyexpr(se, tsig->params.items[idx].te);
                se->generic_bindings = save_gb;
                ST_diag_restore_file(se, save_file, save_src);
                if (pty && pty->kind == ST_TY_STRING) {
                    ST_ct_val_t val;
                    if (ST_ct_eval_expr(se, arg->value, &val, 0) && val.kind == ST_CT_STRING) {
                        has_bound_str = 1;
                        bound_str_param = tsig->params.items[idx].name;
                        u8 *buf = ST_arena_push(se->arena, val.str.len);
                        memcpy(buf, val.str.data, val.str.len);
                        bound_str_value = (ST_string_t){.data = buf, .len = val.str.len};
                    }
                }
            }
        }
        if (unify_ok && pack_idx >= 0) {
            ST_args_t new_call_args = {0};
            for (i32 pi = 0; pi < pack_idx; pi++) {
                ST_expr_t *v = (pi < 64) ? fixed_vals[pi] : NULL;
                if (!v && tsig->params.items[pi].def) {
                    v = ST_clone_default_at_call_site(se, tsig->params.items[pi].def, e);
                    ST_type_expr(se, v);
                }
                if (!v)
                    continue;
                ST_arg_t na = {.name = (ST_string_t){0}, .value = v};
                ST_da_append_arena(se->arena, &new_call_args, na);
            }
            ST_forrange(0, pack_vals.count) {
                ST_arg_t na = {.name = (ST_string_t){0}, .value = pack_vals.items[i]};
                ST_da_append_arena(se->arena, &new_call_args, na);
            }
            e->call.args = new_call_args;
        }
        se->pending_where_params.count = 0;
        se->pending_where_syms.count = 0;
        if (unify_ok && tsig->wheres.count) {
            ST_ht_t *save_gb = se->generic_bindings;
            se->generic_bindings = &bindings;
            for (u32 wi = 0; wi < tsig->wheres.count; wi++) {
                ST_where_clause_t *w = &tsig->wheres.items[wi];
                ST_sym_t *tsym = ST_sym_find_in(&se->types, w->trait_name);
                if (!tsym || tsym->kind != ST_SYM_TYPE || !tsym->decl ||
                    tsym->decl->kind != ST_DE_TRAIT) {
                    ST_diag_error(&se->diag, w->line, w->col,
                                  "'" ST_sv_fmt "' is not a known trait",
                                  ST_sv_args(w->trait_name));
                    unify_ok = 0;
                    continue;
                }
                ST_decl_t *trait = tsym->decl;
                ST_tys_t wargs = {0};
                b8 wargs_ok = 1;
                for (u32 ai = 0; ai < w->trait_args.count; ai++) {
                    ST_ty_t *at = ST_resolve_tyexpr(se, w->trait_args.items[ai]);
                    if (!at)
                        wargs_ok = 0;
                    ST_da_append_arena(se->arena, &wargs, at);
                }
                if (!wargs_ok) {
                    unify_ok = 0;
                    continue;
                }
                ST_ty_t *want_ty =
                    ST_instantiate_trait_witness(se, trait, wargs, w->line, w->col);
                if (!want_ty) {
                    unify_ok = 0;
                    continue;
                }
                ST_sym_t *match = ST_find_witness(se, w->witness_name, want_ty);
                if (!match) {
                    ST_diag_error(&se->diag, e->line, e->col,
                                  "no implementation of '" ST_sv_fmt "(%s)' found for '"
                                  ST_sv_fmt "'",
                                  ST_sv_args(trait->name),
                                  ST_tstr(se, wargs.count ? wargs.items[0] : NULL),
                                  ST_sv_args(w->witness_name));
                    unify_ok = 0;
                    continue;
                }
                for (u32 gm = 0; gm < trait->trait_.methods.count; gm++)
                    if (trait->trait_.methods.items[gm].sig.generics.count) {
                        ST_da_append_arena(se->arena, &se->pending_where_params, w->witness_name);
                        ST_da_append_arena(se->arena, &se->pending_where_syms, match->name);
                        break;
                    }
                ST_string_t inject_name = match->name;
                if (match->kind == ST_SYM_CONST && match->t && match->t->is_trait_witness) {
                    char buf[300];
                    int n = snprintf(buf, sizeof(buf), ST_sv_fmt "$witness%u",
                                     ST_sv_args(match->name), ++se->n_witness_aliases);
                    u8 *nb = ST_arena_push(se->arena, (u32)n);
                    memcpy(nb, buf, (u32)n);
                    inject_name = (ST_string_t){.data = nb, .len = (u32)n};
                    ST_sym_t *alias = ST_sym_new(se, ST_SYM_CONST, inject_name, match->decl,
                                                 match->t, match->line, match->col);
                    ST_sym_insert(se, &se->globals, alias);
                }
                ST_expr_t *wval = ST_expr_new(se->arena, ST_EX_IDENT, e->line, e->col);
                wval->name = inject_name;
                wval->ty = match->t;
                ST_arg_t warg = {0};
                warg.value = wval;
                ST_da_append_arena(se->arena, &e->call.args, warg);
            }
            se->generic_bindings = save_gb;
        }
        if (!unify_ok)
            return NULL;

        {
            ST_args_t kept = {0};
            ST_forrange(0, e->call.args.count) {
                if (i < tsig->params.count && tsig->params.items[i].is_type_param)
                    continue;
                ST_da_append_arena(se->arena, &kept, e->call.args.items[i]);
            }
            e->call.args = kept;
        }

        sym = ST_instantiate_fn_ex(se, fn_tmpl, &bindings, pack_idx >= 0, n_pack_args,
                                   has_bound_str, bound_str_param, bound_str_value, e->line,
                                   e->col);
        if (!sym)
            return NULL;

        callee->name = sym->name;
        fnty = sym->t;
    }

    if (sym && sym->kind == ST_SYM_FN && !sym->decl)
        return &ST_builtin_rets;

    ST_fn_sig_t *sig = NULL;
    if (sym && sym->kind == ST_SYM_FN && sym->decl)
        sig = sym->decl->kind == ST_DE_FN ? &sym->decl->fn.sig : &sym->decl->extern_fn.sig;

    if (!fnty)
        return NULL;

    b8 has_named = 0;
    ST_forrange(0, e->call.args.count) if (e->call.args.items[i].name.len) has_named = 1;

    if (sig && has_named) {
        u32 pos = 0;
        ST_forrange(0, e->call.args.count) {
            ST_arg_t *arg = &e->call.args.items[i];
            u32 idx = sig->params.count;
            if (arg->name.len) {
                for (u32 k = 0; k < sig->params.count; k++)
                    if (ST_string_eq(sig->params.items[k].name, arg->name)) {
                    idx = k;
                    break;
                }
                if (idx == sig->params.count) {
                    ST_diag_error(&se->diag, arg->value->line, arg->value->col,
                                  "'" ST_sv_fmt "' has no parameter named '" ST_sv_fmt "'",
                                  ST_sv_args(ST_sym_display_name(sym)), ST_sv_args(arg->name));
                    continue;
                }
            } else
                idx = pos++;
            if (idx >= fnty->params.count)
                continue;
            ST_ty_t *pt = fnty->params.items[idx];
            ST_arg_extern_decay(se, sym, pt, arg);
            ST_ty_t *at = arg->value->ty;
            if (pt && at && !ST_ty_arg_coerces(se, at, pt))
                {
                    ST_diag_error(&se->diag, arg->value->line, arg->value->col,
                                  "argument '" ST_sv_fmt "' expects '%s', got '%s'",
                                  ST_sv_args(sig->params.items[idx].name), ST_tstr(se, pt),
                                  ST_tstr(se, at));
                    ST_closure_mismatch_note(se, at, pt, arg->value->line, arg->value->col);
                }
            else if (pt && at && (pt->kind == ST_TY_INT || pt->kind == ST_TY_FLOAT))
                ST_retype_untyped(arg->value, pt);
            else
                ST_box_any(se, &arg->value, pt);
            if (idx < sig->params.count)
                ST_check_const_param(se, &sig->params.items[idx], arg);
        }
        return &fnty->rets;
    }

    if (fnty->has_any_pack && fnty->params.count && e->call.args.count >= fnty->params.count - 1) {
        u32 fixed = fnty->params.count - 1;
        ST_ty_t *any_ty = se->tys.prim[ST_tany];
        ST_ty_t *slice_ty = ST_ty_slice(&se->tys, any_ty);
        u32 tail = e->call.args.count - fixed;
        ST_ty_t *only = tail == 1 ? e->call.args.items[fixed].value->ty : NULL;
        if (!(only && only->kind == ST_TY_SLICE && ST_ty_is_any(se, only->inner))) {
            ST_expr_t *lit = ST_expr_new(se->arena, ST_EX_STRUCT_LIT, e->line, e->col);
            lit->struct_lit.is_bracket_lit = 1;
            ST_forrange(fixed, e->call.args.count) {
                ST_arg_t *ta = &e->call.args.items[i];
                if (ta->value->ty && ta->value->ty->kind == ST_TY_UNTYPED_INT)
                    ST_retype_untyped(ta->value, se->tys.prim[ST_ti32]);
                else if (ta->value->ty && ta->value->ty->kind == ST_TY_UNTYPED_FLOAT)
                    ST_retype_untyped(ta->value, se->tys.prim[ST_tf64]);
                ST_box_any(se, &ta->value, any_ty);
                ST_field_init_t fi = {.value = ta->value, .line = ta->value->line,
                                      .col = ta->value->col};
                ST_da_append_arena(se->arena, &lit->struct_lit.inits, fi);
            }
            lit->ty = slice_ty;
            e->call.args.count = fixed;
            ST_arg_t packed = {.value = lit};
            ST_da_append_arena(se->arena, &e->call.args, packed);
        }
    }

    u32 n = e->call.args.count;
    u32 max_p = fnty->params.count;
    u32 min_args = max_p;
    ST_string_t call_name = sym                                      ? ST_sym_display_name(sym)
                           : (callee && callee->kind == ST_EX_FIELD) ? callee->field.name
                                                                     : ST_cstr_to_str("function");
    if (sig) {
        min_args = 0;
        ST_forrange(0, sig->params.count)
            if (!sig->params.items[i].def && !sig->params.items[i].is_pack) min_args++;
    }

    if (n < min_args || (!fnty->is_variadic && !fnty->has_any_pack && n > max_p)) {
        u32 line = sym ? sym->line : (callee ? callee->line : e->line);
        u32 col = sym ? sym->col : (callee ? callee->col : e->col);
        ST_string_t name = call_name;
        if (fnty->is_variadic || fnty->has_any_pack)
            ST_diag_error(&se->diag, e->line, e->col,
                          "'" ST_sv_fmt "' expects at least %u argument%s, got %u",
                          ST_sv_args(name), min_args, min_args == 1 ? "" : "s", n);
        else if (min_args == max_p)
            ST_diag_error(&se->diag, e->line, e->col,
                          "'" ST_sv_fmt "' expects %u argument%s, got %u", ST_sv_args(name), max_p,
                          max_p == 1 ? "" : "s", n);
        else
            ST_diag_error(&se->diag, e->line, e->col,
                          "'" ST_sv_fmt "' expects %u to %u arguments, got %u", ST_sv_args(name),
                          min_args, max_p, n);
        if (sym)
            ST_diag_note_in_file(se, ST_sym_file(sym), line, col, "'" ST_sv_fmt "' is declared here",
                                 ST_sv_args(name));
    }

    ST_forrange(0, n) {
        if (i >= max_p)
            break;
        ST_arg_t *arg = &e->call.args.items[i];
        ST_ty_t *pt = fnty->params.items[i];
        ST_arg_extern_decay(se, sym, pt, arg);
        ST_ty_t *at = arg->value->ty;
        if (pt && at && ST_ty_arg_coerces(se, at, pt))
            ST_box_any(se, &arg->value, pt);
        if (pt && at && !ST_ty_arg_coerces(se, at, pt)) {
            ST_diag_error(&se->diag, arg->value->line, arg->value->col,
                          "'" ST_sv_fmt "' argument %u expects '%s', got '%s'",
                          ST_sv_args(call_name), i + 1, ST_tstr(se, pt), ST_tstr(se, at));
            ST_closure_mismatch_note(se, at, pt, arg->value->line, arg->value->col);
            if (sym)
                ST_diag_note_in_file(se, ST_sym_file(sym), sym->line, sym->col,
                                     "'" ST_sv_fmt "' is declared here",
                                     ST_sv_args(ST_sym_display_name(sym)));
        } else if (pt && at && (pt->kind == ST_TY_INT || pt->kind == ST_TY_FLOAT))
            ST_retype_untyped(arg->value, pt);
        if (sig && i < sig->params.count)
            ST_check_const_param(se, &sig->params.items[i], arg);
    }
    if (fnty->is_variadic) {
        ST_forrange(max_p, n) {
            ST_arg_t *arg = &e->call.args.items[i];
            ST_arg_extern_decay(se, sym, NULL, arg);
            if (arg->value->ty && arg->value->ty->kind == ST_TY_UNTYPED_INT)
                ST_retype_untyped(arg->value, se->tys.prim[ST_ti32]);
            else if (arg->value->ty && arg->value->ty->kind == ST_TY_UNTYPED_FLOAT)
                ST_retype_untyped(arg->value, se->tys.prim[ST_tf64]);
        }
    }
    if (fnty->has_any_pack) {
        ST_forrange(max_p, n) {
            ST_arg_t *arg = &e->call.args.items[i];
            if (arg->value->ty && arg->value->ty->kind == ST_TY_UNTYPED_INT)
                arg->value->ty = se->tys.prim[ST_ti32];
            else if (arg->value->ty && arg->value->ty->kind == ST_TY_UNTYPED_FLOAT)
                arg->value->ty = se->tys.prim[ST_tf32];
        }
    }
    return &fnty->rets;
}

static ST_ty_t *ST_type_field(ST_sema_t *se, ST_expr_t *e) {
    ST_expr_t *base = e->field.base;

    if (base && base->kind == ST_EX_IDENT) {
        ST_sym_t *sym = ST_sym_find(se, base->name);
        if (sym && sym->kind == ST_SYM_TYPE && sym->decl) {
            ST_ty_t *t = ST_ty_for_decls(&se->tys, sym->decl);
            ST_variant_specs_t *vs = NULL;
            b8 is_union = sym->decl->kind == ST_DE_TAG_UNION;
            if (sym->decl->kind == ST_DE_ENUM)
                vs = &sym->decl->enum_.variants;
            else if (is_union)
                vs = &sym->decl->tag_union.variants;
            if (!vs) {
                ST_diag_error(&se->diag, e->line, e->col,
                              "'" ST_sv_fmt "' is a struct, use a struct literal "
                              "to build one",
                              ST_sv_args(base->name));
                return NULL;
            }
            ST_forrange(0, vs->count) if (ST_string_eq(vs->items[i].name, e->field.name)) {
                if (is_union && !e->field.tag_only &&
                    !ST_variant_declares_payload(&vs->items[i])) {
                    if (sym->decl->tag_union.generics.count) {
                        ST_diag_error(&se->diag, e->line, e->col,
                                      "cannot infer the generic arguments of '" ST_sv_fmt "." ST_sv_fmt
                                      "'; write them out, e.g. '" ST_sv_fmt "(i64)." ST_sv_fmt
                                      "', or give the destination a type",
                                      ST_sv_args(ST_decl_display_name(sym->decl)),
                                      ST_sv_args(e->field.name),
                                      ST_sv_args(ST_decl_display_name(sym->decl)),
                                      ST_sv_args(e->field.name));
                        return NULL;
                    }
                    if (ST_ctor_normalize(se, e, 1, NULL))
                        return ST_type_struct_lit(se, e, NULL);
                }
                return is_union ? se->tys.prim[ST_ti64] : t;
            }
            ST_diag_error(&se->diag, e->line, e->col,
                          "'" ST_sv_fmt "' has no variant '" ST_sv_fmt "'", ST_sv_args(base->name),
                          ST_sv_args(e->field.name));
            ST_diag_note_in_file(se, ST_sym_file(sym), sym->line, sym->col,
                                 "'" ST_sv_fmt "' is declared here", ST_sv_args(base->name));
            return NULL;
        }
    }

    ST_ty_t *t = ST_type_expr(se, base);
    if (!t)
        return NULL;
    if (t->kind == ST_TY_PTR)
        t = t->inner;

    if (t->kind == ST_TY_STRUCT) {
        ST_complete_ty(se, t);
        ST_forrange(0, t->fields.count) if (ST_string_eq(t->fields.items[i].name, e->field.name))
            return t->fields.items[i].ty;
        if (t->is_standin && t->standin_row) {
            ST_diag_error(&se->diag, e->line, e->col,
                          "field '" ST_sv_fmt "' is not declared in the row of '$" ST_sv_fmt
                          "'; add it to the row or access only the listed fields",
                          ST_sv_args(e->field.name), ST_sv_args(t->standin_row->name));
            ST_diag_note(&se->diag, t->standin_row->line, t->standin_row->col,
                         "'$" ST_sv_fmt "' is declared here", ST_sv_args(t->standin_row->name));
            return NULL;
        }
        if (t->is_standin) {
            ST_diag_error(&se->diag, e->line, e->col,
                          "'%s' is a generic type with no known fields, so '" ST_sv_fmt
                          "' cannot be accessed; list the field in a row, or constrain it as "
                          "'%s(A, B)'",
                          ST_tstr(se, t), ST_sv_args(e->field.name), ST_tstr(se, t));
            return NULL;
        }
        ST_diag_error(&se->diag, e->line, e->col, "'%s' has no field '" ST_sv_fmt "'",
                      ST_tstr(se, t), ST_sv_args(e->field.name));
        if (t->decl)
            ST_diag_note_in_file(se, t->decl->file, t->decl->line, t->decl->col,
                                 "'" ST_sv_fmt "' is declared here",
                                 ST_sv_args(ST_decl_display_name(t->decl)));
        return NULL;
    }

    if (t->kind == ST_TY_TAG_UNION) {
        ST_complete_ty(se, t);
        if (ST_string_eq_cstr(e->field.name, "kind"))
            return se->tys.prim[ST_ti64];
        ST_variant_specs_t *vs = &t->decl->tag_union.variants;
        ST_forrange(0, vs->count) if (ST_string_eq(vs->items[i].name, e->field.name)) {
            if (!ST_variant_has_payload(se, &vs->items[i])) {
                ST_diag_error(&se->diag, e->line, e->col,
                              "'" ST_sv_fmt "' has no payload; compare '.kind' against '"
                              ST_sv_fmt "." ST_sv_fmt "' instead",
                              ST_sv_args(e->field.name), ST_sv_args(ST_decl_display_name(t->decl)),
                              ST_sv_args(e->field.name));
                return NULL;
            }
            if (!e->field.implicit_payload) {
                ST_diag_error(&se->diag, e->line, e->col,
                              "read the payload of '" ST_sv_fmt "' with a pattern: 'case " ST_sv_fmt
                              "(name) { .. }'",
                              ST_sv_args(e->field.name), ST_sv_args(e->field.name));
                return NULL;
            }
            return ST_resolve_tyexpr(se, vs->items[i].payload);
        }
        ST_diag_error(&se->diag, e->line, e->col, "'%s' has no variant '" ST_sv_fmt "'",
                      ST_tstr(se, t), ST_sv_args(e->field.name));
        ST_diag_note_in_file(se, t->decl->file, t->decl->line, t->decl->col,
                             "'" ST_sv_fmt "' is declared here",
                             ST_sv_args(ST_decl_display_name(t->decl)));
        return NULL;
    }

    if (t->kind == ST_TY_DYN_ARRAY || t->kind == ST_TY_SLICE) {
        ST_forrange(0, t->fields.count) if (ST_string_eq(t->fields.items[i].name, e->field.name))
            return t->fields.items[i].ty;
    }

    if (t->kind == ST_TY_ARRAY || t->kind == ST_TY_STRING) {
        if (ST_string_eq_cstr(e->field.name, "len"))
            return se->tys.prim[ST_ti64];
        if (ST_string_eq_cstr(e->field.name, "ptr"))
            return ST_ty_ptr(&se->tys, t->kind == ST_TY_STRING ? se->tys.prim[ST_tchar] : t->inner);
    }

    ST_diag_error(&se->diag, e->line, e->col, "'%s' has no field '" ST_sv_fmt "'", ST_tstr(se, t),
                  ST_sv_args(e->field.name));
    return NULL;
}

static ST_ty_t *ST_type_slice_expr(ST_sema_t *se, ST_expr_t *e) {
    ST_expr_t *range = e->index.index;
    ST_expr_t *lo = range->bin.l;
    ST_expr_t *hi = range->bin.r;
    b8 open_hi = ST_expr_is_open_end(hi);

    ST_ty_t *bt = ST_type_expr(se, e->index.base);
    ST_ty_t *lt = ST_type_expr(se, lo);
    ST_ty_t *ht = open_hi ? NULL : ST_type_expr(se, hi);
    range->ty = se->tys.prim[ST_ti64];

    if (lt && !ST_ty_is_int(lt))
        ST_diag_error(&se->diag, lo->line, lo->col,
                      "slice bound must be an integer, got '%s'", ST_tstr(se, lt));
    if (ht && !ST_ty_is_int(ht))
        ST_diag_error(&se->diag, hi->line, hi->col,
                      "slice bound must be an integer, got '%s'", ST_tstr(se, ht));
    if (!bt)
        return NULL;

    i64 lo_c = 0, hi_c = 0;
    b8 lo_known = ST_const_eval(se, lo, &lo_c);
    b8 hi_known = !open_hi && ST_const_eval(se, hi, &hi_c);
    if (lo_known && lo_c < 0) {
        ST_diag_error(&se->diag, lo->line, lo->col, "slice lower bound '%lld' is negative",
                      (long long)lo_c);
        return NULL;
    }
    if (hi_known && hi_c < 0) {
        ST_diag_error(&se->diag, hi->line, hi->col, "slice upper bound '%lld' is negative",
                      (long long)hi_c);
        return NULL;
    }
    if (lo_known && hi_known && lo_c > hi_c) {
        ST_diag_error(&se->diag, e->line, e->col,
                      "slice lower bound '%lld' is greater than its upper bound '%lld'",
                      (long long)lo_c, (long long)hi_c);
        return NULL;
    }

    switch (bt->kind) {
        case ST_TY_ARRAY:
        if ((hi_known && (u64)hi_c > bt->count) || (lo_known && (u64)lo_c > bt->count)) {
            ST_diag_error(&se->diag, e->line, e->col,
                          "slice bound '%lld' is out of bound for array of length %llu",
                          (long long)(hi_known && (u64)hi_c > bt->count ? hi_c : lo_c),
                          (unsigned long long)bt->count);
            return NULL;
        }
        return ST_ty_slice(&se->tys, bt->inner);
        case ST_TY_SLICE:
        case ST_TY_DYN_ARRAY:
        return ST_ty_slice(&se->tys, bt->inner);
        case ST_TY_STRING:
        return bt;
        case ST_TY_PTR:
        if (bt->inner->kind == ST_TY_VOID)
            break;
        if (open_hi) {
            ST_diag_error(&se->diag, e->line, e->col,
                          "slicing a pointer needs an explicit upper bound, a pointer has no length");
            return NULL;
        }
        return ST_ty_slice(&se->tys, bt->inner);
        default:
        break;
    }
    ST_diag_error(&se->diag, e->line, e->col, "cannot slice a value of type '%s'",
                  ST_tstr(se, bt));
    return NULL;
}

static ST_ty_t *ST_type_index(ST_sema_t *se, ST_expr_t *e) {
    if (ST_expr_is_slice_range(e->index.index))
        return ST_type_slice_expr(se, e);
    ST_ty_t *bt = ST_type_expr(se, e->index.base);
    if (ST_try_index_overload(se, e, bt))
        return ST_type_expr(se, e);
    ST_ty_t *it = ST_type_expr(se, e->index.index);
    if (it && !ST_ty_is_int(it))
        ST_diag_error(&se->diag, e->index.index->line, e->index.index->col,
                      "array index must be an integer, got '%s'", ST_tstr(se, it));
    if (!bt)
        return NULL;
    if (bt->kind == ST_TY_ARRAY) {
        i64 idx = 0;
        if (ST_const_eval(se, e->index.index, &idx) && ((idx < 0) || (u64)idx >= bt->count)) {
            ST_diag_error(&se->diag, e->line, e->col,
                          "array index '%lld' is out of bound for array of length %llu",
                          (long long)idx, (unsigned long long)bt->count);
            return bt->inner;
        }
        return bt->inner;
    }
    if (bt->kind == ST_TY_STRING)
        return se->tys.prim[ST_tchar];
    if (bt->kind == ST_TY_DYN_ARRAY)
        return bt->inner;
    if (bt->kind == ST_TY_SLICE)
        return bt->inner;
    if (bt->kind == ST_TY_PTR && bt->inner->kind != ST_TY_VOID)
        return bt->inner;
    ST_diag_error(&se->diag, e->line, e->col, "cannot index a value of type '%s'", ST_tstr(se, bt));
    return NULL;
}

static ST_expr_t *ST_erased_generic_method_ref(ST_sema_t *se, ST_expr_t *v, ST_ty_t *from,
                                               ST_trait_method_t *m) {
    ST_sym_t *wsym = v->kind == ST_EX_IDENT ? ST_sym_find(se, v->name) : NULL;
    ST_expr_t *init = NULL;
    if (wsym && wsym->decl) {
        if (wsym->decl->kind == ST_DE_CONST)
            init = wsym->decl->const_.value;
        else if (wsym->decl->kind == ST_DE_GLOBAL)
            init = wsym->decl->global_.init;
    }
    ST_string_t impl_name = {0};
    if (init && init->kind == ST_EX_STRUCT_LIT)
        for (u32 i = 0; i < init->struct_lit.generic_impl_methods.count; i++)
            if (ST_string_eq(init->struct_lit.generic_impl_methods.items[i], m->name)) {
                impl_name = init->struct_lit.generic_impl_names.items[i];
                break;
            }
    ST_sym_t *tsym = impl_name.len ? ST_sym_find_in(&se->templates, impl_name) : NULL;
    if (!tsym || !tsym->decl) {
        ST_diag_error(&se->diag, v->line, v->col,
                      "'" ST_sv_fmt "' has its own generic parameters, so '%s' can only be "
                      "stored as a trait-typed value from a named witness known at compile time",
                      ST_sv_args(m->name), ST_tstr(se, from));
        return NULL;
    }
    ST_decl_t *tmpl = tsym->decl;
    ST_ht_t bindings;
    ST_ht_init(se->arena, &bindings, 8);
    ST_forrange(0, tmpl->fn.sig.generics.count)
        ST_bind_generic_name(se, &bindings, tmpl->fn.sig.generics.items[i],
                             se->tys.prim[ST_tvoid]);
    ST_sym_t *inst = ST_instantiate_fn_ex(se, tmpl, &bindings, 0, 0, 0, (ST_string_t){0},
                                          (ST_string_t){0}, v->line, v->col);
    if (!inst)
        return NULL;
    ST_expr_t *ref = ST_expr_new(se->arena, ST_EX_IDENT, v->line, v->col);
    ref->name = inst->name;
    ref->ty = inst->t;
    return ref;
}

static void ST_erase_witness(ST_sema_t *se, ST_expr_t **slot, ST_ty_t *to) {
    if (!slot || !*slot || !to || !to->is_erased_witness)
        return;
    ST_expr_t *v = *slot;
    ST_ty_t *from = v->ty;
    if (!from || from == to || !from->is_trait_witness || from->is_erased_witness ||
        from->trait_decl != to->trait_decl || from->fields.count != to->fields.count)
        return;
    ST_expr_t *lit = ST_expr_new(se->arena, ST_EX_STRUCT_LIT, v->line, v->col);
    lit->struct_lit.type_name = to->decl->name;
    ST_forrange(0, to->fields.count) {
        if ((u32)i < from->trait_decl->trait_.methods.count &&
            from->trait_decl->trait_.methods.items[i].sig.generics.count) {
            ST_expr_t *ref =
                ST_erased_generic_method_ref(se, v, from, &from->trait_decl->trait_.methods.items[i]);
            if (!ref)
                return;
            ST_expr_t *c = ST_expr_new(se->arena, ST_EX_CAST, v->line, v->col);
            ST_tyexpr_t *te = ST_tyexpr_new(se->arena, ST_TE_NAME, v->line, v->col);
            te->name = ST_cstr_to_str("void");
            te->resolved = to->fields.items[i].ty;
            te->pinned = 1;
            c->cast.operand = ref;
            c->cast.to = te;
            c->ty = to->fields.items[i].ty;
            ST_field_init_t gfi = {.name = to->fields.items[i].name,
                                   .value = c,
                                   .line = v->line,
                                   .col = v->col};
            ST_da_append_arena(se->arena, &lit->struct_lit.inits, gfi);
            continue;
        }
        ST_expr_t *src = ST_clone_place(se, v);
        if (!src) {
            ST_diag_error(&se->diag, v->line, v->col,
                          "cannot convert '%s' to '%s' here; store the value in a variable first",
                          ST_tstr(se, from), ST_tstr(se, to));
            return;
        }
        ST_expr_t *fld = ST_expr_new(se->arena, ST_EX_FIELD, v->line, v->col);
        fld->field.base = src;
        fld->field.name = from->fields.items[i].name;
        ST_type_expr(se, fld);
        ST_expr_t *val = fld;
        if (fld->ty != to->fields.items[i].ty) {
            ST_expr_t *c = ST_expr_new(se->arena, ST_EX_CAST, v->line, v->col);
            ST_tyexpr_t *te = ST_tyexpr_new(se->arena, ST_TE_NAME, v->line, v->col);
            te->name = ST_cstr_to_str("void");
            te->resolved = to->fields.items[i].ty;
            te->pinned = 1;
            c->cast.operand = fld;
            c->cast.to = te;
            c->ty = to->fields.items[i].ty;
            val = c;
        }
        ST_field_init_t fi = {.name = to->fields.items[i].name,
                              .value = val,
                              .line = v->line,
                              .col = v->col};
        ST_da_append_arena(se->arena, &lit->struct_lit.inits, fi);
    }
    lit->ty = to;
    *slot = lit;
}

static void ST_box_any(ST_sema_t *se, ST_expr_t **slot, ST_ty_t *to) {
    ST_erase_witness(se, slot, to);
    ST_erase_closure(se, slot, to);
    if (!slot || !*slot || !ST_ty_is_any(se, to))
        return;
    ST_expr_t *v = *slot;
    if (!v->ty || ST_ty_is_any(se, v->ty) || v->ty->kind == ST_TY_VOID)
        return;
    ST_expr_t *c = ST_expr_new(se->arena, ST_EX_CAST, v->line, v->col);
    ST_tyexpr_t *te = ST_tyexpr_new(se->arena, ST_TE_NAME, v->line, v->col);
    te->name = ST_cstr_to_str("any");
    te->resolved = to;
    te->pinned = 1;
    c->cast.operand = v;
    c->cast.to = te;
    c->ty = to;
    *slot = c;
}

static ST_ty_t *ST_type_cast(ST_sema_t *se, ST_expr_t *e) {
    ST_ty_t *from = NULL;
    ST_ty_t *to = ST_resolve_tyexpr(se, e->cast.to);
    ST_expr_t *op = e->cast.operand;

    if (to && to->kind == ST_TY_TAG_UNION &&
        ST_lit_takes_expected(se, e->cast.operand, to)) {
        if (op->kind != ST_EX_STRUCT_LIT || !op->struct_lit.synth_variant ||
            op->struct_lit.inits.count != 1) {
            // TASK(20261217-201405): Better error message
            ST_diag_error(&se->diag, e->line, e->col, "Only variants with some payload are allowed");
            return to;
        }

        from = ST_type_struct_lit(se, op, to);
        op->ty = from;
    }  else {
        from = ST_type_expr(se, e->cast.operand);
    }


    if (!from || !to)
        return to;
    if (ST_ty_coerces(se, from, to))
        return to;

    b8 from_num = ST_ty_is_numeric(from) || from->kind == ST_TY_CHAR || from->kind == ST_TY_ENUM ||
        from->kind == ST_TY_BOOL;
    b8 to_num = ST_ty_is_numeric(to) || to->kind == ST_TY_CHAR || to->kind == ST_TY_ENUM;
    if (from_num && to_num)
        return to;
    if (from->kind == ST_TY_PTR && to->kind == ST_TY_PTR)
        return to;
    if (from->kind == ST_TY_PTR && ST_ty_is_int(to))
        return to;
    if (ST_ty_is_int(from) && to->kind == ST_TY_PTR)
        return to;
    if ((from->kind == ST_TY_FN || from->kind == ST_TY_PTR) &&
        (to->kind == ST_TY_FN || to->kind == ST_TY_PTR))
      return to;

    if (ST_ty_is_any(se, from))
        return to;

    ST_diag_error(&se->diag, e->line, e->col, "cannot cast '%s' to '%s'", ST_tstr(se, from),
                  ST_tstr(se, to));
    return to;
}

static ST_ty_t *ST_infer_struct_lit(ST_sema_t *se, ST_expr_t *e, ST_decl_t *td) {
    ST_ht_t bindings;
    ST_ht_init(se->arena, &bindings, 8);

    ST_forrange(0, e->struct_lit.inits.count) {
        ST_field_init_t *fi = &e->struct_lit.inits.items[i];
        ST_ty_t *vt = ST_type_expr(se, fi->value);
        if (!vt)
            continue;
        ST_field_spec_t *fs = NULL;
        if (fi->name.len) {
            for (u32 k = 0; k < td->struct_.fields.count; ++k)
                if (ST_string_eq(td->struct_.fields.items[i].name, fi->name)) {
                fs = &td->struct_.fields.items[i];
                break;
            }
        } else if (i < td->struct_.fields.count)
            fs = &td->struct_.fields.items[i];
        if (fs && fs->te)
            ST_unify_tyexpr(se, fs->te, vt, &bindings, fi->value->line, fi->value->col);
    }

    ST_tys_t args = {0};
    ST_forrange(0, td->struct_.generics.count) {
        ST_string_t g = td->struct_.generics.items[i];
        ST_ht_generic_t k = {.tag = g.data, .size = g.len};
        ST_ty_t *bound = (ST_ty_t *)ST_ht_get(&bindings, k).tag;
        if (!bound) {
            ST_diag_error(&se->diag, e->line, e->col,
                          "could not infer generic parameter '$" ST_sv_fmt
                          "' for struct literal '" ST_sv_fmt "'; spell it out: " ST_sv_fmt
                          "(..){ .. }",
                          ST_sv_args(g), ST_sv_args(td->name), ST_sv_args(td->name));
            ST_diag_note_in_file(se, td->file, td->line, td->col,
                                 "'" ST_sv_fmt "' is declared here", ST_sv_args(td->name));
            return NULL;
        }
        ST_da_append_arena(se->arena, &args, bound);
    }
    return ST_instantiate_struct(se, td, args, e->line, e->col);
}

static b8 ST_variant_has_payload(ST_sema_t *se, ST_variant_spec_t *v) {
    if (!v->payload)
        return 0;
    ST_ty_t *pt = ST_resolve_tyexpr(se, v->payload);
    return pt && pt->kind != ST_TY_VOID;
}

static ST_decl_t *ST_union_type_decl(ST_sema_t *se, ST_expr_t *e, ST_string_t *tname) {
    if (!e || e->kind != ST_EX_IDENT)
        return NULL;
    if (ST_string_eq_cstr(e->name, "Self") && se->cur_fn_decl && se->cur_fn_decl->kind == ST_DE_FN &&
        (se->cur_fn_decl->fn.is_method || se->cur_fn_decl->fn.self_te)) {
        ST_tyexpr_t *te = ST_tyexpr_new(se->arena, ST_TE_NAME, e->line, e->col);
        te->name = e->name;
        ST_ty_t *st = ST_resolve_tyexpr(se, te);
        if (!st || st->kind != ST_TY_TAG_UNION)
            return NULL;
        ST_inst_info_t *info = ST_inst_info_find(se, st);
        ST_decl_t *ud = info ? info->tmpl : st->decl;
        *tname = ud->name;
        return ud;
    }
    ST_sym_t *sym = ST_sym_find(se, e->name);
    if (!sym || sym->kind != ST_SYM_TYPE || !sym->decl || sym->decl->kind != ST_DE_TAG_UNION)
        return NULL;
    *tname = e->name;
    return sym->decl;
}

static b8 ST_variant_declares_payload(ST_variant_spec_t *v) {
    if (!v->payload)
        return 0;
    return !(v->payload->kind == ST_TE_NAME && ST_string_eq_cstr(v->payload->name, "void"));
}

static ST_tyexpr_t *ST_expr_to_tyexpr(ST_sema_t *se, ST_expr_t *e) {
    if (e->kind == ST_EX_IDENT) {
        ST_tyexpr_t *te = ST_tyexpr_new(se->arena, ST_TE_NAME, e->line, e->col);
        te->name = e->name;
        te->is_generic_param = e->is_generic_param;
        return te;
    }
    if (e->kind == ST_EX_UNARY && ST_string_eq_cstr(e->unary.op, "*")) {
        ST_tyexpr_t *inner = ST_expr_to_tyexpr(se, e->unary.operand);
        if (!inner)
            return NULL;
        ST_tyexpr_t *te = ST_tyexpr_new(se->arena, ST_TE_PTR, e->line, e->col);
        te->inner = inner;
        return te;
    }
    if (e->kind == ST_EX_CALL && e->call.callee && e->call.callee->kind == ST_EX_IDENT) {
        ST_tyexpr_t *te = ST_tyexpr_new(se->arena, ST_TE_GENERIC_INST, e->line, e->col);
        te->name = e->call.callee->name;
        ST_forrange(0, e->call.args.count) {
            ST_tyexpr_t *arg = ST_expr_to_tyexpr(se, e->call.args.items[i].value);
            if (!arg)
                return NULL;
            ST_da_append_arena(se->arena, &te->generic_args, arg);
        }
        return te;
    }
    return NULL;
}

static b8 ST_explicit_union_base(ST_sema_t *se, ST_expr_t *base, ST_decl_t **ud, ST_string_t *tname,
                                 ST_tyexprs_t *gargs) {
    if (!base || base->kind != ST_EX_CALL || !base->call.callee ||
        base->call.callee->kind != ST_EX_IDENT)
        return 0;
    ST_decl_t *d = ST_union_type_decl(se, base->call.callee, tname);
    if (!d || d->tag_union.generics.count != base->call.args.count)
        return 0;
    ST_forrange(0, base->call.args.count) {
        ST_tyexpr_t *te = ST_expr_to_tyexpr(se, base->call.args.items[i].value);
        if (!te)
            return 0;
        ST_da_append_arena(se->arena, gargs, te);
    }
    *ud = d;
    return 1;
}

static ST_expr_t *ST_dot_field(ST_expr_t *e) {
    ST_expr_t *f = e->kind == ST_EX_CALL ? e->call.callee : e;
    if (!f || f->kind != ST_EX_FIELD || !f->field.base || f->field.base->kind != ST_EX_IDENT)
        return NULL;
    return ST_string_eq_cstr(f->field.base->name, ".") ? f : NULL;
}

static b8 ST_ctor_normalize(ST_sema_t *se, ST_expr_t *e, b8 allow_bare, ST_ty_t *expect) {
    ST_expr_t *dot = ST_dot_field(e);
    if (dot) {
        if (expect && expect->kind == ST_TY_ENUM && expect->decl) {
            dot->field.base->name = expect->decl->name;
            return 0;
        }
        if (!expect || expect->kind != ST_TY_TAG_UNION || !expect->decl)
            return 0;
        ST_inst_info_t *einfo = ST_inst_info_find(se, expect);
        dot->field.base->name = einfo ? einfo->tmpl->name : expect->decl->name;
        allow_bare = 1;
    }
    ST_expr_t *fld;
    b8 is_call = 0;
    if (e->kind == ST_EX_CALL) {
        if (!e->call.callee || e->call.callee->kind != ST_EX_FIELD)
            return 0;
        fld = e->call.callee;
        is_call = 1;
    } else if (e->kind == ST_EX_FIELD) {
        fld = e;
    } else {
        return 0;
    }
    ST_string_t tname = {0};
    ST_tyexprs_t gargs = {0};
    ST_decl_t *ud = NULL;
    b8 explicit_args = ST_explicit_union_base(se, fld->field.base, &ud, &tname, &gargs);
    if (!explicit_args) {
        if (!is_call && !allow_bare)
            return 0;
        ud = ST_union_type_decl(se, fld->field.base, &tname);
    }
    if (!ud)
        return 0;
    ST_variant_spec_t *variant = NULL;
    ST_forrange(0, ud->tag_union.variants.count)
        if (ST_string_eq(ud->tag_union.variants.items[i].name, fld->field.name))
            variant = &ud->tag_union.variants.items[i];
    if (!variant)
        return 0;
    b8 has_payload = ST_variant_declares_payload(variant);
    if (!is_call && has_payload)
        return 0;
    u32 nargs = is_call ? e->call.args.count : 0;
    if (nargs > (has_payload ? 1u : 0u))
        ST_diag_error(&se->diag, e->line, e->col,
                      "variant '" ST_sv_fmt "' of '" ST_sv_fmt "' %s, got %u",
                      ST_sv_args(variant->name), ST_sv_args(ST_decl_display_name(ud)),
                      has_payload ? "takes exactly one payload value" : "takes no payload", nargs);
    ST_string_t vname = fld->field.name;
    ST_expr_t *payload = has_payload && nargs ? e->call.args.items[0].value : NULL;
    ST_expr_t *vid = ST_expr_new(se->arena, ST_EX_IDENT, fld->line, fld->col);
    vid->name = vname;
    u32 line = e->line, col = e->col;
    e->kind = ST_EX_STRUCT_LIT;
    memset(&e->struct_lit, 0, sizeof(e->struct_lit));
    e->struct_lit.type_name = tname;
    e->struct_lit.generic_args = gargs;
    e->struct_lit.synth_variant = 1;
    ST_field_init_t first = {.value = vid, .line = line, .col = col};
    ST_da_append_arena(se->arena, &e->struct_lit.inits, first);
    if (payload) {
        ST_field_init_t second = {.value = payload, .line = payload->line, .col = payload->col};
        ST_da_append_arena(se->arena, &e->struct_lit.inits, second);
    }
    return 1;
}

static void ST_enum_expect_walk(ST_sema_t *se, ST_expr_t *e, ST_ty_t *expect) {
    if (!e || !expect || expect->kind != ST_TY_ENUM)
        return;
    if (ST_dot_field(e)) {
        ST_ctor_normalize(se, e, 0, expect);
        return;
    }
    if (e->kind == ST_EX_BINARY &&
        (ST_op_is(e->bin.op, "|", "&") || ST_op_is(e->bin.op, "^", NULL))) {
        ST_enum_expect_walk(se, e->bin.l, expect);
        ST_enum_expect_walk(se, e->bin.r, expect);
        return;
    }
    if (e->kind == ST_EX_UNARY && ST_string_eq_cstr(e->unary.op, "~"))
        ST_enum_expect_walk(se, e->unary.operand, expect);
}

// '_' in an explicit generic argument list, e.g. 'Option(_).None': infer this one.
static b8 ST_tyexpr_is_infer(ST_tyexpr_t *te) {
    return te && te->kind == ST_TE_NAME && !te->module_alias.len &&
           ST_string_eq_cstr(te->name, "_");
}

static b8 ST_has_infer_arg(ST_tyexprs_t *args) {
    ST_forrange(0, args->count) if (ST_tyexpr_is_infer(args->items[i])) return 1;
    return 0;
}

// 'Type(_).Variant' / 'Type(_).Variant(x)', before or after constructor rewriting.
static b8 ST_is_infer_ctor(ST_expr_t *e) {
    if (e->kind == ST_EX_STRUCT_LIT)
        return ST_has_infer_arg(&e->struct_lit.generic_args);
    ST_expr_t *f = e->kind == ST_EX_CALL ? e->call.callee : e;
    if (!f || f->kind != ST_EX_FIELD || !f->field.base || f->field.base->kind != ST_EX_CALL)
        return 0;
    ST_expr_t *base = f->field.base;
    ST_forrange(0, base->call.args.count) {
        ST_expr_t *a = base->call.args.items[i].value;
        if (a && a->kind == ST_EX_IDENT && ST_string_eq_cstr(a->name, "_"))
            return 1;
    }
    return 0;
}

static b8 ST_lit_takes_expected(ST_sema_t *se, ST_expr_t *e, ST_ty_t *expect) {
    ST_enum_expect_walk(se, e, expect);
    b8 expects_union = expect && expect->kind == ST_TY_TAG_UNION;
    ST_ctor_normalize(se, e, expects_union, expect);
    if (e->kind != ST_EX_STRUCT_LIT)
        return 0;
    if (!e->struct_lit.type_name.len)
        return 1;
    // fully spelled out arguments need no expected type; '_' ones can use it
    b8 spelled = e->struct_lit.generic_args.count &&
                 !ST_has_infer_arg(&e->struct_lit.generic_args);
    if (spelled || !expects_union)
        return 0;
    ST_sym_t *tmpl = ST_sym_find_in(&se->templates, e->struct_lit.type_name);
    return tmpl && tmpl->decl && tmpl->decl->kind == ST_DE_TAG_UNION;
}

static ST_ty_t *ST_type_union_lit(ST_sema_t *se, ST_expr_t *e, ST_ty_t *ut) {
    ST_complete_ty(se, ut);
    u32 n = e->struct_lit.inits.count;
    ST_string_t uname = ST_decl_display_name(ut->decl);
    if (!e->struct_lit.synth_variant) {
        ST_diag_error(&se->diag, e->line, e->col,
                      "'" ST_sv_fmt "' values are written 'Type.Variant(payload)' or "
                      "'.Variant(payload)', not as a brace literal",
                      ST_sv_args(uname));
        return NULL;
    }
    if (n == 0 || n > 2) {
        ST_diag_error(&se->diag, e->line, e->col,
                      "'" ST_sv_fmt "' literal needs a variant name and, if that variant "
                      "has a payload, its value: '" ST_sv_fmt "{ variant, value }'",
                      ST_sv_args(uname), ST_sv_args(uname));
        return NULL;
    }
    ST_field_init_t *tag_fi = &e->struct_lit.inits.items[0];
    if (tag_fi->name.len || tag_fi->value->kind != ST_EX_IDENT) {
        ST_diag_error(&se->diag, tag_fi->value->line, tag_fi->value->col,
                      "expected a variant name here, e.g. '" ST_sv_fmt "{ SomeVariant, .. }'",
                      ST_sv_args(uname));
        return NULL;
    }
    ST_string_t vname = tag_fi->value->name;
    ST_variant_spec_t *variant = NULL;
    ST_forrange(0, ut->decl->tag_union.variants.count)
        if (ST_string_eq(ut->decl->tag_union.variants.items[i].name, vname)) {
        variant = &ut->decl->tag_union.variants.items[i];
        break;
    }
    if (!variant) {
        ST_diag_error(&se->diag, tag_fi->value->line, tag_fi->value->col,
                      "'" ST_sv_fmt "' has no variant '" ST_sv_fmt "'", ST_sv_args(uname),
                      ST_sv_args(vname));
        ST_diag_note_in_file(se, ut->decl->file, ut->decl->line, ut->decl->col,
                             "'" ST_sv_fmt "' is declared here", ST_sv_args(uname));
        return NULL;
    }
    b8 has_payload = ST_variant_has_payload(se, variant);
    if (!has_payload && n == 2) {
        ST_diag_error(&se->diag, e->line, e->col, "'" ST_sv_fmt "' takes no payload",
                      ST_sv_args(vname));
        return NULL;
    }
    if (has_payload && n != 2) {
        ST_diag_error(&se->diag, e->line, e->col,
                      "'" ST_sv_fmt "' needs a payload value: '" ST_sv_fmt "." ST_sv_fmt "(value)'",
                      ST_sv_args(vname), ST_sv_args(uname), ST_sv_args(vname));
        return NULL;
    }
    if (n == 2) {
        ST_ty_t *pt = ST_resolve_tyexpr(se, variant->payload);
        ST_field_init_t *pfi = &e->struct_lit.inits.items[1];
        ST_ty_t *vt;
        if (pt && ST_lit_takes_expected(se, pfi->value, pt))
            vt = ST_type_struct_lit(se, pfi->value, pt);
        else
            vt = ST_type_expr(se, pfi->value);
        if (pt && vt && ST_ty_coerces(se, vt, pt))
            ST_box_any(se, &pfi->value, pt);
        if (pt && vt && !ST_ty_coerces(se, vt, pt))
            ST_diag_error(&se->diag, pfi->value->line, pfi->value->col,
                          "'" ST_sv_fmt "' expects a payload of '%s', got '%s'",
                          ST_sv_args(vname), ST_tstr(se, pt), ST_tstr(se, vt));
    }
    e->ty = ut;
    return ut;
}

static ST_ty_t *ST_infer_union_lit(ST_sema_t *se, ST_expr_t *e, ST_decl_t *td, ST_ty_t *expect) {
    ST_ht_t bindings;
    ST_ht_init(se->arena, &bindings, 8);

    // 'Type(A, _)': bind the arguments that were written, then fill the '_' ones from the
    // expected type when it is an instance of the same union.
    ST_tyexprs_t *gargs = &e->struct_lit.generic_args;
    if (gargs->count) {
        if (gargs->count != td->tag_union.generics.count) {
            ST_diag_error(&se->diag, e->line, e->col,
                          "'" ST_sv_fmt "' takes %u generic argument(s), got %u",
                          ST_sv_args(td->name), td->tag_union.generics.count, gargs->count);
            return NULL;
        }
        ST_inst_info_t *info =
            expect && expect->kind == ST_TY_TAG_UNION ? ST_inst_info_find(se, expect) : NULL;
        if (info && info->tmpl != td)
            info = NULL;
        ST_forrange(0, gargs->count) {
            ST_ty_t *at = NULL;
            if (!ST_tyexpr_is_infer(gargs->items[i])) {
                at = ST_resolve_tyexpr(se, gargs->items[i]);
                if (!at)
                    return NULL;
            } else if (info)
                at = info->args.items[i];
            if (!at)
                continue;
            ST_string_t g = td->tag_union.generics.items[i];
            ST_ht_generic_t *hk = ST_arena_push(se->arena, sizeof(*hk));
            hk->tag = g.data;
            hk->size = g.len;
            ST_ht_set(&bindings, hk, (ST_ht_generic_t){.tag = at, .size = 0});
        }
    }

    ST_tyexpr_t *payload_te = NULL;
    if (e->struct_lit.inits.count == 2 && e->struct_lit.inits.items[0].value->kind == ST_EX_IDENT) {
        ST_string_t vname = e->struct_lit.inits.items[0].value->name;
        ST_expr_t *pv = e->struct_lit.inits.items[1].value;
        b8 untyped_lit = pv->kind == ST_EX_STRUCT_LIT && !pv->struct_lit.type_name.len;
        ST_forrange(0, td->tag_union.variants.count) {
            ST_variant_spec_t *v = &td->tag_union.variants.items[i];
            if (!ST_string_eq(v->name, vname) || !v->payload)
                continue;
            payload_te = v->payload;
            // nothing left to learn from the payload: let it be typed against the variant
            if (untyped_lit || (gargs->count && ST_tyexpr_generics_bound(v->payload, &bindings)))
                break;
            ST_ty_t *vt = ST_type_expr(se, pv);
            if (vt)
                ST_unify_tyexpr(se, v->payload, vt, &bindings, pv->line, pv->col);
            break;
        }
    }

    ST_tys_t args = {0};
    ST_forrange(0, td->tag_union.generics.count) {
        ST_string_t g = td->tag_union.generics.items[i];
        ST_ht_generic_t k = {.tag = g.data, .size = g.len};
        ST_ty_t *bound = (ST_ty_t *)ST_ht_get(&bindings, k).tag;
        // A '_' that the chosen variant never uses (the T of 'Option(_).None') and that
        // no expected type pins down has no value to describe: make it 'void'.
        if (!bound && gargs->count && !(payload_te && ST_find_generic_use(payload_te, g)))
            bound = ST_ty_prim(&se->tys, ST_tvoid);
        if (!bound) {
            ST_diag_error(&se->diag, e->line, e->col,
                          "could not infer generic parameter '$" ST_sv_fmt
                          "' for %s literal '" ST_sv_fmt "'; spell it out: " ST_sv_fmt
                          "(..){ .. }",
                          ST_sv_args(g), ST_keyword_names[ST_kunion], ST_sv_args(td->name), ST_sv_args(td->name));
            ST_diag_note_in_file(se, td->file, td->line, td->col,
                                 "'" ST_sv_fmt "' is declared here", ST_sv_args(td->name));
            return NULL;
        }
        ST_da_append_arena(se->arena, &args, bound);
    }
    ST_ty_t *ut = ST_instantiate_tag_union(se, td, args, e->line, e->col);
    if (!ut)
        return NULL;
    return ST_type_union_lit(se, e, ut);
}

static ST_ty_t *ST_type_struct_lit(ST_sema_t *se, ST_expr_t *e, ST_ty_t *expect) {
    if (e->struct_lit.is_bracket_lit) {
        b8 expect_array = expect && expect->kind == ST_TY_ARRAY && expect->inner;
        ST_ty_t *ety =
            (expect && expect->kind == ST_TY_SLICE) || expect_array ? expect->inner : NULL;

        if (expect_array && e->struct_lit.inits.count != expect->count) {
            ST_diag_error(&se->diag, e->line, e->col,
                          "'[...]' has %u element(s) but '%s' needs exactly %u",
                          e->struct_lit.inits.count, ST_tstr(se, expect), (u32)expect->count);
            return NULL;
        }

        if (expect_array && e->struct_lit.inits.count == 0) {
            ST_complete_ty(se, ety);
            return expect;
        }

        if (e->struct_lit.inits.count == 0) {
            if (!ety) {
                ST_diag_error(&se->diag, e->line, e->col,
                              "cannot infer the element type of an empty '[]' - give it "
                              "an expected type, e.g. 'x : []i32 = [];'");
                return NULL;
            }
            ST_complete_ty(se, ety);
            return ST_ty_slice(&se->tys, ety);
        }

        ST_forrange(0, e->struct_lit.inits.count) {
            ST_field_init_t *fi = &e->struct_lit.inits.items[i];
            if (fi->name.len) {
                ST_diag_error(&se->diag, fi->line, fi->col,
                              "'[...]' does not take named initializers ('" ST_sv_fmt "')",
                              ST_sv_args(fi->name));
                ST_type_expr(se, fi->value);
                continue;
            }
            ST_ty_t *vt;
            if (ety && ST_lit_takes_expected(se, fi->value, ety)) {
                vt = ST_type_struct_lit(se, fi->value, ety);
                fi->value->ty = vt;
            } else {
                vt = ST_type_expr(se, fi->value);
            }
            if (!ety) {
                ety = vt ? ST_ty_defaulted(se, vt) : NULL;
                continue;
            }
            if (vt && ST_ty_coerces(se, vt, ety))
                ST_box_any(se, &fi->value, ety);
            if (vt && !ST_ty_coerces(se, vt, ety)) {
                ST_diag_error(&se->diag, fi->value->line, fi->value->col,
                              "'[...]' element expects '%s', got '%s'", ST_tstr(se, ety),
                              ST_tstr(se, vt));
                if (vt->kind == ST_TY_UNTYPED_INT && ST_ty_is_float(ety))
                    ST_diag_note(&se->diag, fi->value->line, fi->value->col,
                                 "whole-number float literals need an explicit '.0', "
                                 "e.g. '%lld.0'",
                                 (long long)fi->value->ival);
            } else if (vt && vt != ety) {
                if (fi->value->kind == ST_EX_INT && ST_ty_is_float(ety)) {
                    fi->value->kind = ST_EX_FLOAT;
                    fi->value->fval = (f64)fi->value->ival;
                }
                fi->value->ty = ety;
            }
        }
        if (!ety)
            return NULL;
        ST_complete_ty(se, ety);
        if (expect_array)
            return ST_ty_array(&se->tys, ety, e->struct_lit.inits.count);
        return ST_ty_slice(&se->tys, ety);
    }

    ST_ty_t *t = NULL;
    ST_sym_t *lit_tmpl = e->struct_lit.type_name.len
        ? ST_sym_find_in(&se->templates, e->struct_lit.type_name)
        : NULL;

    b8 is_struct_lit = lit_tmpl && lit_tmpl->decl && lit_tmpl->decl->kind == ST_DE_STRUCT;
    b8 is_union_lit = lit_tmpl && lit_tmpl->decl && lit_tmpl->decl->kind == ST_DE_TAG_UNION;

    if (is_union_lit && ST_has_infer_arg(&e->struct_lit.generic_args)) {
        return ST_infer_union_lit(se, e, lit_tmpl->decl, expect);
    } else if (e->struct_lit.type_name.len && e->struct_lit.generic_args.count) {
        if (!is_struct_lit && !is_union_lit)
            ST_diag_error(&se->diag, e->line, e->col, "'" ST_sv_fmt " ' is not a generic type",
                          ST_sv_args(e->struct_lit.type_name));
        else {
            ST_tys_t args = {0};
            b8 ok = 1;
            ST_forrange(0, e->struct_lit.generic_args.count) {
                ST_ty_t *at = ST_resolve_tyexpr(se, e->struct_lit.generic_args.items[i]);
                if (!at)
                    ok = 0;
                ST_da_append_arena(se->arena, &args, at);
            }
            if (ok && is_union_lit) {
                ST_ty_t *ut = ST_instantiate_tag_union(se, lit_tmpl->decl, args, e->line, e->col);
                return ut ? ST_type_union_lit(se, e, ut) : NULL;
            }
            if (ok)
                t = ST_instantiate_struct(se, lit_tmpl->decl, args, e->line, e->col);
        }

    } else if (is_struct_lit) {
        t = ST_infer_struct_lit(se, e, lit_tmpl->decl);
    } else if (is_union_lit) {
        ST_inst_info_t *expect_info =
            expect && expect->kind == ST_TY_TAG_UNION ? ST_inst_info_find(se, expect) : NULL;
        if (expect_info && expect_info->tmpl == lit_tmpl->decl)
            return ST_type_union_lit(se, e, expect);
        return ST_infer_union_lit(se, e, lit_tmpl->decl, expect);
    } else if (ST_string_eq_cstr(e->struct_lit.type_name, "Self") && se->cur_fn_decl &&
               se->cur_fn_decl->kind == ST_DE_FN &&
               (se->cur_fn_decl->fn.is_method || se->cur_fn_decl->fn.self_te)) {
        // 'Self { .. }' inside a method or a trait-witness method: build the implementing type
        ST_tyexpr_t *ste = ST_tyexpr_new(se->arena, ST_TE_NAME, e->line, e->col);
        ste->name = e->struct_lit.type_name;
        ST_ty_t *st = ST_resolve_tyexpr(se, ste);
        if (!st)
            return NULL;
        if (st->kind == ST_TY_TAG_UNION)
            return ST_type_union_lit(se, e, st);
        if (st->kind != ST_TY_STRUCT) {
            ST_diag_error(&se->diag, e->line, e->col, "'Self' is '%s', which is not a struct type",
                          ST_tstr(se, st));
            return NULL;
        }
        t = st;
    } else if (ST_string_eq_cstr(e->struct_lit.type_name, "string")) {
        ST_expr_t *ptr_e = NULL, *len_e = NULL;
        ST_forrange(0, e->struct_lit.inits.count) {
            ST_field_init_t *fi = &e->struct_lit.inits.items[i];
            if (ST_string_eq_cstr(fi->name, "ptr"))
                ptr_e = fi->value;
            else if (ST_string_eq_cstr(fi->name, "len"))
                len_e = fi->value;
            else
                ST_diag_error(&se->diag, fi->line, fi->col,
                              "'string { }' only takes 'ptr' and 'len', got '" ST_sv_fmt "'",
                              ST_sv_args(fi->name));
        }
        if (!ptr_e || !len_e) {
            ST_diag_error(&se->diag, e->line, e->col,
                          "'string { }' needs both 'ptr' and 'len', e.g. "
                          "'string { ptr = p, len = n }'");
            return NULL;
        }
        e->kind = ST_EX_STR_FROM_RAW;
        e->str_from_raw.ptr = ptr_e;
        e->str_from_raw.len = len_e;
        return ST_type_expr(se, e);
    } else if (e->struct_lit.type_name.len) {
        ST_sym_t *sym = ST_sym_find_in(&se->types, e->struct_lit.type_name);
        if (!sym)
            ST_diag_error(&se->diag, e->line, e->col,
                          "unknown type '" ST_sv_fmt "' in struct literal",
                          ST_sv_args(e->struct_lit.type_name));
        else if (sym->kind != ST_SYM_TYPE ||
                 (sym->decl->kind != ST_DE_STRUCT && sym->decl->kind != ST_DE_TAG_UNION)) {
            ST_diag_error(&se->diag, e->line, e->col, "'" ST_sv_fmt "' is not a struct type",
                          ST_sv_args(e->struct_lit.type_name));
            ST_diag_note_in_file(se, ST_sym_file(sym), sym->line, sym->col,
                                 "'" ST_sv_fmt "' is declared here",
                                 ST_sv_args(e->struct_lit.type_name));
        } else if (sym->decl->kind == ST_DE_TAG_UNION)
            return ST_type_union_lit(se, e, ST_ty_for_decls(&se->tys, sym->decl));
        else
            t = ST_ty_for_decls(&se->tys, sym->decl);
    } else if (expect && expect->kind == ST_TY_TAG_UNION) {
        if (expect->decl->tag_union.generics.count)
            return ST_infer_union_lit(se, e, expect->decl, expect);
        return ST_type_union_lit(se, e, expect);
    } else if (expect && expect->kind == ST_TY_STRUCT && expect->decl &&
               expect->decl->struct_.generics.count) {
        t = ST_infer_struct_lit(se, e, expect->decl);
    } else if (expect && (expect->kind == ST_TY_STRUCT || expect->kind == ST_TY_ARRAY ||
                          expect->kind == ST_TY_SLICE || expect->kind == ST_TY_DYN_ARRAY))
        t = expect;
    else
        ST_diag_error(&se->diag, e->line, e->col,
                      "cannot infer the struct literal's type here, "
                      "name it: 'Type{ .. }'");

    if (t)
        ST_complete_ty(se, t);
    if (t && t->kind == ST_TY_ARRAY) {
        ST_ty_t *ety = t->inner;
        if (e->struct_lit.inits.count > t->count) {
            ST_diag_error(&se->diag, e->line, e->col,
                          "too many initalizers for an array of %llu elements%s",
                          (unsigned long long)t->count, t->count == 1 ? "" : "s");
        }
        ST_forrange(0, e->struct_lit.inits.count) {
            ST_field_init_t *fi = &e->struct_lit.inits.items[i];
            if (fi->name.len) {
                ST_diag_error(&se->diag, e->line, e->col,
                              "array literal do not take named initalizers.", "'(" ST_sv_fmt "')",
                              ST_sv_args(fi->name));
                continue;
            }
            ST_ty_t *vt;
            if (ST_lit_takes_expected(se, fi->value, ety)) {
                vt = ST_type_struct_lit(se, fi->value, ety);
                fi->value->ty = vt;
            } else {
                vt = ST_type_expr(se, fi->value);
            }
            if (i >= t->count || !vt)
                continue;
            if (ST_ty_coerces(se, vt, ety))
                ST_box_any(se, &fi->value, ety);
            if (!ST_ty_coerces(se, vt, ety)) {
                ST_diag_error(&se->diag, fi->value->line, fi->value->col,
                              "array element expects '%s', got '%s'.", ST_tstr(se, ety),
                              ST_tstr(se, vt));
                if (vt && vt->kind == ST_TY_UNTYPED_INT && ST_ty_is_float(ety))
                    ST_diag_note(&se->diag, fi->value->line, fi->value->col,
                                 "whole-number float literals need an explicit '.0', "
                                 "e.g. '%lld.0'",
                                 (long long)fi->value->ival);
            } else if (vt != ety) {
                if (fi->value->kind == ST_EX_INT && ST_ty_is_float(ety)) {
                    fi->value->kind = ST_EX_FLOAT;
                    fi->value->fval = (f64)fi->value->ival;
                }
                fi->value->ty = ety;
            }
        }
        return t;
    }

    if (t && t->kind == ST_TY_STRUCT && t->decl && t->decl->kind == ST_DE_STRUCT &&
        t->decl->struct_.is_union && e->struct_lit.inits.count > 1) {
        ST_field_init_t *extra = &e->struct_lit.inits.items[1];
        ST_diag_error(&se->diag, extra->line, extra->col,
                      "'" ST_sv_fmt "' is a #union, a literal can initialize only one field",
                      ST_sv_args(ST_decl_display_name(t->decl)));
        ST_diag_note_in_file(se, t->decl->file, t->decl->line, t->decl->col,
                             "'" ST_sv_fmt "' is declared here",
                             ST_sv_args(ST_decl_display_name(t->decl)));
    }

    ST_forrange(0, e->struct_lit.inits.count) {
        ST_field_init_t *fi = &e->struct_lit.inits.items[i];

        ST_ty_t *ft = NULL;
        ST_string_t fname = fi->name;
        if (t && fi->name.len) {
            for (u32 k = 0; k < t->fields.count; k++)
                if (ST_string_eq(t->fields.items[k].name, fi->name)) {
                ft = t->fields.items[k].ty;
                break;
            }
            if (!ft) {
                if (t->decl) {
                    ST_diag_error(&se->diag, fi->line, fi->col,
                                  "struct '" ST_sv_fmt "' has no field '" ST_sv_fmt "'",
                                  ST_sv_args(ST_decl_display_name(t->decl)), ST_sv_args(fi->name));
                    ST_diag_note_in_file(se, t->decl->file, t->decl->line, t->decl->col,
                                         "'" ST_sv_fmt "' is declared here",
                                         ST_sv_args(ST_decl_display_name(t->decl)));
                } else {
                    ST_diag_error(&se->diag, fi->line, fi->col,
                                  "'%s' has no field '" ST_sv_fmt "'", ST_tstr(se, t),
                                  ST_sv_args(fi->name));
                }
                ST_type_expr(se, fi->value);
                continue;
            }
        } else if (t && !fi->name.len) {
            if (i >= t->fields.count) {
                if (t->decl) {
                    ST_diag_error(&se->diag, fi->line, fi->col,
                                  "too many initializers for struct '" ST_sv_fmt "', it has %u field%s",
                                  ST_sv_args(ST_decl_display_name(t->decl)), t->fields.count,
                                  t->fields.count == 1 ? "" : "s");
                    ST_diag_note_in_file(se, t->decl->file, t->decl->line, t->decl->col,
                                         "'" ST_sv_fmt "' is declared here",
                                         ST_sv_args(ST_decl_display_name(t->decl)));
                } else {
                    ST_diag_error(&se->diag, fi->line, fi->col,
                                  "too many initializers for '%s', it has %u field%s",
                                  ST_tstr(se, t), t->fields.count, t->fields.count == 1 ? "" : "s");
                }
                break;
            }
            ft = t->fields.items[i].ty;
            fname = t->fields.items[i].name;
        }

        ST_ty_t *vt;
        if (ft && ST_lit_takes_expected(se, fi->value, ft)) {
            vt = ST_type_struct_lit(se, fi->value, ft);
            fi->value->ty = vt;
        } else {
            vt = ST_type_expr(se, fi->value);
        }
        if (!t)
            continue;

        if (ft && vt && ST_ty_coerces(se, vt, ft))
            ST_box_any(se, &fi->value, ft);
        if (ft && vt && !ST_ty_coerces(se, vt, ft)) {
            ST_diag_error(&se->diag, fi->value->line, fi->value->col,
                          "field '" ST_sv_fmt "' expects '%s', got '%s'", ST_sv_args(fname),
                          ST_tstr(se, ft), ST_tstr(se, vt));
            if (vt->kind == ST_TY_UNTYPED_INT && ST_ty_is_float(ft))
                ST_diag_note(&se->diag, fi->value->line, fi->value->col,
                             "whole-number float literals need an explicit '.0', e.g. '%lld.0'",
                             (long long)fi->value->ival);
        } else if (ft && vt && vt != ft) {
            if (fi->value->kind == ST_EX_INT && ST_ty_is_float(ft)) {
                fi->value->kind = ST_EX_FLOAT;
                fi->value->fval = (f64)fi->value->ival;
            }
            fi->value->ty = ft;
        }
    }
    return t;
}

static ST_ct_vm_t *ST_ct_vm_acquire(ST_sema_t *se) {
    ST_ct_vm_t *vm;
    if (se->ct_vm && !se->ct_vm_busy) {
        vm = se->ct_vm;
        se->ct_vm_busy = 1;
    } else {
        vm = ST_arena_push(se->arena, sizeof(*vm));
        if (!se->ct_vm) {
            se->ct_vm = vm;
            se->ct_vm_busy = 1;
        }
    }
    ST_ct_vm_init(vm);
    return vm;
}

static void ST_ct_vm_release(ST_sema_t *se, ST_ct_vm_t *vm) {
    if (vm == se->ct_vm)
        se->ct_vm_busy = 0;
}

#define ST_MAX_EXPR_DEPTH 512

static ST_ty_t *ST_type_comp_error(ST_sema_t *se, ST_expr_t *e) {
    ST_exprs_t msg_args = e->comp_error.args;
    b8 at_caller = 0;
    if (msg_args.count >= 1 && msg_args.items[0]->kind == ST_EX_IDENT &&
        (ST_string_eq_cstr(msg_args.items[0]->name, "caller") ||
         ST_string_eq_cstr(msg_args.items[0]->name, "callee"))) {
        at_caller = ST_string_eq_cstr(msg_args.items[0]->name, "caller");
        msg_args.items++;
        msg_args.count--;
    }

    ST_expr_t trimmed = *e;
    trimmed.comp_error.args = msg_args;

    b8 have_call_site =
        at_caller && se->cur_fn_decl && se->cur_fn_decl->fn.has_call_site;
    u32 report_line = have_call_site ? se->cur_fn_decl->fn.call_line : e->line;
    u32 report_col = have_call_site ? se->cur_fn_decl->fn.call_col : e->col;
    ST_string_t save_file, save_src;
    if (have_call_site)
        ST_diag_switch_file(se, se->cur_fn_decl->fn.call_file, &save_file, &save_src);

    ST_ct_chunk_t chunk;
    ST_ct_chunk_init(se->arena, &chunk);
    ST_ct_compiler_t cc;
    ST_ct_compiler_init(&cc, se->arena, &chunk);
    ST_ct_compile_expr_return(&cc, &trimmed);
    if (cc.failed) {
        ST_diag_error(&se->diag, have_call_site ? report_line : cc.err_line,
                      have_call_site ? report_col : cc.err_col, "%s", cc.err_msg);
    } else {
        ST_ct_vm_t *vm = ST_ct_vm_acquire(se);
        ST_ct_val_t out;
        ST_ct_status_t st = ST_ct_run(vm, &chunk, &out);
        if (st == ST_CT_ERR_COMPTIME)
            ST_diag_error(&se->diag, have_call_site ? report_line : vm->err_line,
                          report_col, "%s", vm->err_msg);
        else if (st == ST_CT_ERR_RUNTIME)
            ST_diag_error(&se->diag, report_line, report_col,
                          "internal: comptime VM error: %s", vm->err_msg);
        ST_ct_vm_release(se, vm);
    }

    if (have_call_site)
        ST_diag_restore_file(se, save_file, save_src);

    se->hit_comp_error = 1;

    return se->tys.prim[ST_tvoid];
}

static ST_ty_t *ST_type_expr(ST_sema_t *se, ST_expr_t *e) {
    if (!e)
        return NULL;
    ST_expr_t *dot = ST_dot_field(e);
    if (dot) {
        ST_diag_error(&se->diag, dot->line, dot->col,
                      "cannot infer the type of '." ST_sv_fmt "' here; it needs a destination of a "
                      "known %s or enum type (a typed declaration, assignment, return "
                      "value or struct field)",
                      ST_sv_args(dot->field.name), ST_keyword_names[ST_kunion]);
        e->ty = NULL;
        return NULL;
    }
    if (e->kind == ST_EX_FIELD && e->field.base && e->field.base->kind == ST_EX_CALL &&
        ST_ctor_normalize(se, e, 0, NULL)) {
        ST_ty_t *lt = ST_type_struct_lit(se, e, NULL);
        e->ty = lt;
        return lt;
    }
    if (se->expr_depth >= ST_MAX_EXPR_DEPTH) {
        ST_diag_error(&se->diag, e->line, e->col, "expression nested too deeply");
        e->ty = NULL;
        return NULL;
    }
    se->expr_depth++;
    ST_ty_t *t = NULL;
    switch (e->kind) {
        case ST_EX_INT:
        t = se->tys.untyped_int;
        break;
        case ST_EX_FLOAT:
        t = se->tys.untyped_float;
        break;
        case ST_EX_STR:
        t = se->tys.prim[ST_tstring];
        break;
        case ST_EX_CHAR:
        t = se->tys.prim[ST_tchar];
        break;
        case ST_EX_BOOL:
        t = se->tys.prim[ST_tbool];
        break;
        case ST_EX_NULL:
        t = se->tys.null_ptr;
        break;
        case ST_EX_CODE_LOC:
        t = ST_ty_code_loc(&se->tys);
        break;
        case ST_EX_IDENT:
        t = ST_type_ident(se, e);
        break;
        case ST_EX_UNARY:
        t = ST_type_unary(se, e);
        break;
        case ST_EX_BINARY:
        t = ST_type_binary(se, e);
        break;
        case ST_EX_CALL: {
            if (ST_ctor_normalize(se, e, 0, NULL)) {
                t = ST_type_struct_lit(se, e, NULL);
                break;
            }
            ST_tys_t *rets = ST_type_call(se, e);
            if (!rets)
                break;
            if (rets->count == 0) {
                t = se->tys.prim[ST_tvoid];
                break;
            }
            if (rets->count > 1)
                ST_diag_error(&se->diag, e->line, e->col,
                              "call returns %u values, bind them all: 'a, b := f()'", rets->count);
            t = rets->items[0];
            break;
        }
        case ST_EX_FIELD:
        t = ST_type_field(se, e);
        break;
        case ST_EX_INDEX:
        t = ST_type_index(se, e);
        break;
        case ST_EX_CAST:
        t = ST_type_cast(se, e);
        break;
        case ST_EX_STRUCT_LIT:
        t = ST_type_struct_lit(se, e, NULL);
        break;
        case ST_EX_ARRAY_NEW:
        t = ST_resolve_tyexpr(se, e->array_new.te);
        break;
        case ST_EX_SIZEOF: {
            ST_sym_t *tsym = e->tyop.operand && e->tyop.operand->kind == ST_EX_IDENT
                ? ST_sym_find(se, e->tyop.operand->name)
                : NULL;
            if (e->tyop.te) {
                ST_ty_t *st = ST_resolve_tyexpr(se, e->tyop.te);
                if (st) {
                    ST_complete_ty(se, st);
                    e->tyop.te->resolved = st;
                }
            } else if (tsym && tsym->kind == ST_SYM_TYPE) {
                ST_ty_t *st = ST_ty_for_decls(&se->tys, tsym->decl);
                if (st) {
                    ST_complete_ty(se, st);
                    e->tyop.operand->ty = st;
                }
            } else if (e->tyop.operand->kind == ST_EX_UNARY &&
                       ST_string_eq_cstr(e->tyop.operand->unary.op, "*")) {
                ST_ty_t *pt = ST_type_expr(se, e->tyop.operand->unary.operand);
                if (pt && ST_ty_is_ptr(pt)) {
                    ST_ty_t *ot = pt->inner;
                    if (ot) {
                        ST_complete_ty(se, ot);
                        e->tyop.operand->ty = ot;
                    }
                }
            } else {
                ST_ty_t *ot = ST_type_expr(se, e->tyop.operand);
                if (ot)
                    ST_complete_ty(se, ot);
            }
            t = se->tys.untyped_int;
            break;
        }
        case ST_EX_TYPEOF:
        ST_type_expr(se, e->tyop.operand);
        t = se->tys.typeid_ty;
        break;

        case ST_EX_TYPEINFO: {
            ST_ty_t *ot;
                        if (!e->tyop.te && e->tyop.operand && e->tyop.operand->kind == ST_EX_IDENT &&
                ST_ident_denotes_type(se, e->tyop.operand)) {
                ST_tyexpr_t *te = ST_tyexpr_new(se->arena, ST_TE_NAME, e->tyop.operand->line,
                                                e->tyop.operand->col);
                te->name = e->tyop.operand->name;
                te->is_generic_param = e->tyop.operand->is_generic_param;
                if (!te->is_generic_param && ST_ident_is_bound_generic(se, e->tyop.operand))
                    te->is_generic_param = 1;
                e->tyop.te = te;
                e->tyop.operand = NULL;
            }
            // 'type_info(F)' for a user type name: the parser can't tell a type name
            // from a variable, so it leaves it as an identifier operand. Re-read it as a
            // type here once the symbol table can say which it is.
            if (!e->tyop.te && e->tyop.operand && e->tyop.operand->kind == ST_EX_IDENT) {
                ST_sym_t *tsym = ST_sym_find(se, e->tyop.operand->name);
                if (tsym && tsym->kind == ST_SYM_TYPE) {
                    ST_tyexpr_t *te = ST_tyexpr_new(se->arena, ST_TE_NAME, e->tyop.operand->line,
                                                    e->tyop.operand->col);
                    te->name = e->tyop.operand->name;
                    e->tyop.te = te;
                    e->tyop.operand = NULL;
                }
            }
            if (e->tyop.te) {
                ot = ST_resolve_tyexpr(se, e->tyop.te);
                e->tyop.te->resolved = ot;
            } else {
                ot = ST_type_expr(se, e->tyop.operand);
            }
            t = ST_ty_ptr(&se->tys, se->type_info_ty);
            break;
        }
        case ST_EX_KIND:
        ST_type_expr(se, e->tyop.operand);
        t = se->tys.prim[ST_tu64];
        break;
        case ST_EX_FIELDS:
        ST_type_expr(se, e->tyop.operand);
        ST_diag_error(&se->diag, e->line, e->col,
                      "'fields(...)' is only valid as the target of a comptime '#for'");
        t = se->tys.prim[ST_tvoid];
        break;
        case ST_EX_CSTR: {
            ST_ty_t *ot = ST_type_expr(se, e->tyop.operand);
            if (ot && ot->kind != ST_TY_STRING)
                ST_diag_error(&se->diag, e->line, e->col, "'cstr' needs a 'string', got '%s'",
                              ST_tstr(se, ot));
            t = ST_ty_ptr(&se->tys, se->tys.prim[ST_tchar]);
            break;
        }
        case ST_EX_STR_FROM_RAW: {
            ST_ty_t *pt = ST_type_expr(se, e->str_from_raw.ptr);
            ST_ty_t *lt = ST_type_expr(se, e->str_from_raw.len);
            if (pt && !(pt->kind == ST_TY_PTR && pt->inner && pt->inner->kind == ST_TY_CHAR))
                ST_diag_error(&se->diag, e->str_from_raw.ptr->line, e->str_from_raw.ptr->col,
                              "'str_from_raw' needs a '*char' pointer, got '%s'", ST_tstr(se, pt));
            if (lt && !ST_ty_is_int(lt))
                ST_diag_error(&se->diag, e->str_from_raw.len->line, e->str_from_raw.len->col,
                              "'str_from_raw' needs an integer length, got '%s'", ST_tstr(se, lt));
            t = se->tys.prim[ST_tstring];
            break;
        }
        case ST_EX_ASM:
        t = se->tys.untyped_int;
        break;
        case ST_EX_COMP_ERROR:
        t = ST_type_comp_error(se, e);
        break;
        case ST_EX_PACK_FOLD: {
            if (!se->has_pack || !ST_string_eq(e->pack_fold.pack_name, se->cur_pack_name)) {
                ST_diag_error(&se->diag, e->line, e->col,
                              "'(" ST_sv_fmt " " ST_sv_fmt " ...)' needs '" ST_sv_fmt "' to "
                              "be this function's '$T...' pack parameter",
                              ST_sv_args(e->pack_fold.pack_name), ST_sv_args(e->pack_fold.op),
                              ST_sv_args(e->pack_fold.pack_name));
                t = se->tys.prim[ST_tvoid];
                break;
            }
            u32 n = se->cur_pack_count;
            if (n == 0) {
                // C++ gives '&&'/'||' a built-in empty-fold identity (true/false);
                // every other operator needs an explicit initial value, which
                // this restricted (bare-pack-operand-only) form doesn't take yet.
                if (ST_string_eq_cstr(e->pack_fold.op, "&&")) {
                    e->kind = ST_EX_BOOL;
                    e->ival = 1;
                    t = ST_type_expr(se, e);
                    break;
                }
                if (ST_string_eq_cstr(e->pack_fold.op, "||")) {
                    e->kind = ST_EX_BOOL;
                    e->ival = 0;
                    t = ST_type_expr(se, e);
                    break;
                }
                ST_diag_error(&se->diag, e->line, e->col,
                              "fold of an empty pack needs an initial value here (only "
                              "'&&' and '||' have a built-in one)");
                t = se->tys.prim[ST_tvoid];
                break;
            }
            if (n > 64) {
                ST_diag_error(&se->diag, e->line, e->col,
                              "fold over more than 64 pack elements isn't supported yet");
                t = se->tys.prim[ST_tvoid];
                break;
            }

            // Build args[0..n), each already resolved to its own real,
            // concretely-typed per-argument parameter. The same trick
            // ST_check_pack_expand uses: construct 'args[<literal i>]' and let
            // ST_ast_substitute_expr's existing (target-independent) pack-index
            // rewrite turn it into the real identifier.
            ST_expr_t *resolved[64];
            ST_forrange(0, n) {
                ST_expr_t *idx = ST_expr_new(se->arena, ST_EX_INT, e->line, e->col);
                idx->ival = (i64)i;
                ST_expr_t *base = ST_expr_new(se->arena, ST_EX_IDENT, e->line, e->col);
                base->name = se->cur_pack_name;
                ST_expr_t *access = ST_expr_new(se->arena, ST_EX_INDEX, e->line, e->col);
                access->index.base = base;
                access->index.index = idx;
                ST_string_t no_target = {0};
                ST_ast_substitute_expr(se, access, no_target, NULL);
                resolved[i] = access;
            }

            // Right fold, matching C++'s '(pack op ...)': resolved[0] op
            // (resolved[1] op (... op resolved[n-1])).
            ST_expr_t *acc = resolved[n - 1];
            for (i64 k = (i64)n - 2; k >= 0; k--) {
                ST_expr_t *bin = ST_expr_new(se->arena, ST_EX_BINARY, e->line, e->col);
                bin->bin.op = e->pack_fold.op;
                bin->bin.l = resolved[k];
                bin->bin.r = acc;
                acc = bin;
            }

            u32 sl = e->line, sc = e->col;
            *e = *acc;
            e->line = sl;
            e->col = sc;
            t = ST_type_expr(se, e);
            break;
        }
        case ST_EX_TRAIT_IMPL:
        t = ST_type_trait_impl(se, e);
        break;
        case ST_EX_COUNT:
        ST_assert(0);
        break;
    }
    e->ty = t;
    se->expr_depth--;
    return t;
}

static void ST_check_stmt(ST_sema_t *se, ST_stmt_t *s);
static void ST_check_comptime_if(ST_sema_t *se, ST_stmt_t *s);
static void ST_check_comptime_switch(ST_sema_t *se, ST_stmt_t *s);
static void ST_check_comptime_block(ST_sema_t *se, ST_stmt_t *s);
static void ST_sema_run_comptime_blocks(ST_sema_t *se);

static void ST_declare_nested_fn_sym(ST_sema_t *se, ST_decl_t *nd) {
    ST_string_t bare = ST_decl_display_name(nd);
    if (ST_string_eq(bare, nd->name))
        return;
    if (ST_sym_find_in(&se->scope->table, bare))
        return;
    if (nd->kind == ST_DE_FN && nd->fn.sig.generics.count) {
        ST_sym_t *tysm = ST_sym_find_in(&se->templates, nd->name);
        if (!tysm)
            return;
        ST_sym_insert(se, &se->scope->table,
                      ST_sym_new(se, ST_SYM_FN, bare, nd, NULL, nd->line, nd->col));
    }

    ST_sym_t *gsym = ST_sym_find_in(&se->globals, nd->name);
    if (!gsym)
        return;
    ST_sym_insert(se, &se->scope->table,
                  ST_sym_new(se, ST_SYM_FN, bare, nd, gsym->t, nd->line, nd->col));
}

static void ST_prescan_nested_fns(ST_sema_t *se, ST_stmts_t *body) {
    ST_forrange(0, body->count) {
        ST_stmt_t *s = body->items[i];
        if (s && s->kind == ST_ST_NESTED_FN)
            ST_declare_nested_fn_sym(se, s->nested_fn);
    }
}

static void ST_check_body(ST_sema_t *se, ST_stmts_t *body) {
    ST_scope_push(se);
    ST_prescan_nested_fns(se, body);
    ST_forrange(0, body->count) {
        if (se->hit_comp_error)
            break;
        ST_check_stmt(se, body->items[i]);
    }
    ST_scope_pop(se);
}

static void ST_check_cond(ST_sema_t *se, ST_expr_t *cond, const char *what) {
    ST_ty_t *t = ST_type_expr(se, cond);
    if (t && !ST_ty_is_bool(t))
        ST_diag_error(&se->diag, cond->line, cond->col, "%s condition must be 'bool', got '%s'",
                      what, ST_tstr(se, t));
}

static void ST_check_decl_stmt(ST_sema_t *se, ST_stmt_t *s) {
    b8 infer_count = s->decl.te && s->decl.te->kind == ST_TE_ARRAY && !s->decl.te->is_dynamic &&
        !s->decl.te->count_expr;
    ST_ty_t *dt = NULL;
    if (s->decl.te && !infer_count)
        dt = ST_resolve_tyexpr(se, s->decl.te);
    b8 dt_is_generic_struct = dt && dt->decl &&
        ((dt->kind == ST_TY_STRUCT && dt->decl->struct_.generics.count > 0) ||
         (dt->kind == ST_TY_TAG_UNION && dt->decl->tag_union.generics.count > 0));
    b8 infers_from_lit = dt_is_generic_struct && s->decl.init &&
        s->decl.init->kind == ST_EX_STRUCT_LIT &&
        !s->decl.init->struct_lit.type_name.len;
    if (dt && !infers_from_lit)
        ST_complete_ty(se, dt);
    if (infer_count) {
        ST_ty_t *ety = ST_resolve_tyexpr(se, s->decl.te->inner);
        b8 has_lit = s->decl.init && s->decl.init->kind == ST_EX_STRUCT_LIT &&
            !s->decl.init->struct_lit.type_name.len &&
            !s->decl.init->struct_lit.is_bracket_lit;
        if (ety && has_lit) {
            ST_complete_ty(se, ety);
            dt = ST_ty_array(&se->tys, ety, s->decl.init->struct_lit.inits.count);
        } else if (ety) {
            ST_complete_ty(se, ety);
            dt = ST_ty_slice(&se->tys, ety);
        }
    }

    ST_ty_t *it = NULL;
    if (s->decl.init) {
        if (dt && ST_lit_takes_expected(se, s->decl.init, dt)) {
            it = ST_type_struct_lit(se, s->decl.init, dt);
            s->decl.init->ty = it;
            if (infers_from_lit && it)
                dt = it;
        } else
            it = ST_type_expr(se, s->decl.init);
    }

    if (dt && it && s->decl.init && ST_ty_coerces(se, it, dt))
        ST_box_any(se, &s->decl.init, dt);
    if (dt && it && !ST_ty_coerces(se, it, dt)) {
        ST_diag_error(&se->diag, s->line, s->col,
                      "cannot initialize '" ST_sv_fmt "' of type '%s' "
                      "with a value of type '%s'",
                      ST_sv_args(s->decl.name), ST_tstr(se, dt), ST_tstr(se, it));
        ST_closure_mismatch_note(se, it, dt, s->line, s->col);
        if (it->kind == ST_TY_UNTYPED_INT && ST_ty_is_float(dt) && s->decl.init)
            ST_diag_note(&se->diag, s->decl.init->line, s->decl.init->col,
                         "whole-number float literals need an explicit '.0', e.g. '%lld.0'",
                         (long long)s->decl.init->ival);
    }

    if (dt && dt->kind == ST_TY_INT && dt->width > 0 && dt->width < 64 && s->decl.init) {
        i64 val;
        if (ST_const_eval(se, s->decl.init, &val)) {
            i64 lo, hi;
            if (dt->is_signed) {
                i64 half = (i64)1 << (dt->width - 1);
                lo = -half;
                hi = half - 1;
            } else {
                lo = 0;
                hi = ((i64)1 << dt->width) - 1;
            }
            if (val < lo || val > hi)
                ST_diag_error(&se->diag, s->decl.init->line, s->decl.init->col,
                              "%lld doesn't fit in a '%s' (valid range is %lld to %lld) "
                              "use a wider type for '" ST_sv_fmt "'",
                              (long long)val, ST_tstr(se, dt), (long long)lo, (long long)hi,
                              ST_sv_args(s->decl.name));
        }
    }

    if (!dt && !s->decl.init)
        ST_diag_error(&se->diag, s->line, s->col, "'" ST_sv_fmt "' needs a type or an initializer",
                      ST_sv_args(s->decl.name));

    ST_ty_t *t = dt ? dt : ST_ty_defaulted(se, it);
    if (t && s->decl.is_static && ST_ty_frame_bound(se, t))
        ST_closure_escape_error(se, s->line, s->col, t, "kept in a 'static' variable");
    if (t && t->kind == ST_TY_VOID)
        ST_diag_error(&se->diag, s->line, s->col, "cannot declare '" ST_sv_fmt "' of type 'void'",
                      ST_sv_args(s->decl.name));

    if (s->decl.init && s->decl.init->kind == ST_EX_UNARY &&
        ST_string_eq_cstr(s->decl.init->unary.op, "&") &&
        s->decl.init->unary.operand->kind == ST_EX_IDENT && !s->decl.is_const) {
        ST_sym_t *csym = ST_sym_find(se, s->decl.init->unary.operand->name);
        if (csym && csym->kind == ST_SYM_CONST) {
            ST_diag_error(&se->diag, s->line, s->col,
                          "cannot take the address of constant '" ST_sv_fmt
                          "' into mutable '" ST_sv_fmt "'; declare '" ST_sv_fmt
                          "' as a constant instead ('" ST_sv_fmt "' :: &" ST_sv_fmt ")",
                          ST_sv_args(csym->name), ST_sv_args(s->decl.name),
                          ST_sv_args(s->decl.name), ST_sv_args(s->decl.name),
                          ST_sv_args(csym->name));
            ST_diag_note_in_file(se, ST_sym_file(csym), csym->line, csym->col,
                                 "'" ST_sv_fmt "' is declared here", ST_sv_args(csym->name));
        }
    }

    if (s->decl.is_comptime) {
        i64 dummy;
        if (!s->decl.init || !ST_const_eval(se, s->decl.init, &dummy))
            ST_diag_error(&se->diag, s->line, s->col,
                          "'" ST_sv_fmt "' is declared '#comptime' so it can be used inside a "
                          "nested '#comptime' scope, but its value isn't a compile-time "
                          "constant expression",
                          ST_sv_args(s->decl.name));
    }

    ST_declare_local_ex(se, s->decl.name, t, s->line, s->col, s->decl.is_const, s->decl.init);
    if (t && t->kind == ST_TY_SLICE && s->decl.init && s->decl.init->kind == ST_EX_STRUCT_LIT &&
        s->decl.init->struct_lit.is_bracket_lit) {
        ST_sym_t *lsym = ST_sym_find_in(&se->scope->table, s->decl.name);
        if (lsym && lsym->kind == ST_SYM_VAR) {
            lsym->has_lit_len = 1;
            lsym->lit_len = s->decl.init->struct_lit.inits.count;
        }
    }
}

static ST_expr_t *ST_lvalue_root_ident(ST_expr_t *e) {
    for (;;) {
        if (e->kind == ST_EX_IDENT)
            return e;
        if (e->kind == ST_EX_FIELD) {
            e = e->field.base;
            continue;
        }
        if (e->kind == ST_EX_INDEX) {
            e = e->index.base;
            continue;
        }
        return NULL;
    }
}

static void ST_check_assign(ST_sema_t *se, ST_stmt_t *s) {
    if (s->assign.op.len > 1 && s->assign.lhs && ST_op_fn_name(s->assign.op)) {
        // 'a += b' on a struct with op_add: a = op_add(a, b)
        ST_ty_t *lt = ST_type_expr(se, s->assign.lhs);
        if (ST_is_user_agg(lt)) {
            const char *opn = ST_op_fn_name(s->assign.op);
            ST_string_t fname = ST_member_fn_name(se, lt, ST_cstr_to_str((char *)opn));
            if (!fname.len)
                fname = ST_free_fn_name(se, s->assign.ovl_fn, opn);
            if (fname.len) {
                ST_expr_t *self_arg = ST_op_recv(se, fname, ST_clone_expr(se->arena, s->assign.lhs), lt);
                s->assign.rhs = ST_op_call(se, fname, self_arg, s->assign.rhs, s->line, s->col);
                s->assign.op = ST_cstr_to_str((char *)"=");
            }
        }
    }
    if (s->assign.lhs && s->assign.lhs->kind == ST_EX_INDEX &&
        ST_expr_is_slice_range(s->assign.lhs->index.index)) {
        ST_diag_error(&se->diag, s->line, s->col,
                      "cannot assign to a slice expression, it is a temporary view; assign to "
                      "its elements instead");
        return;
    }
    if (s->assign.lhs && s->assign.lhs->kind == ST_EX_IDENT) {
        // reassigning a slice invalidates its remembered literal length
        ST_sym_t *asym = ST_sym_find(se, s->assign.lhs->name);
        if (asym && asym->kind == ST_SYM_VAR)
            asym->has_lit_len = 0;
    }
    ST_ty_t *lt = ST_type_expr(se, s->assign.lhs);
    ST_ty_t *rt = {0};
    ST_expr_t *rv = s->assign.rhs;
    if (lt && ST_lit_takes_expected(se, rv, lt)) {
        rt = ST_type_struct_lit(se, rv, lt);
        rv->ty = rt;
    } else {
        rt = ST_type_expr(se, s->assign.rhs);
    }

    if (!lt || !rt)
        return;
    ST_expr_t *lhs = s->assign.lhs;
    {
        ST_expr_t *root = ST_lvalue_root_ident(lhs);
        if (root) {
            ST_sym_t *sym = ST_sym_find(se, root->name);
            if (sym && (sym->kind == ST_SYM_CONST || (sym->kind == ST_SYM_VAR && sym->is_const))) {
                ST_diag_error(&se->diag, s->line, s->col,
                              "cannot assign to '" ST_sv_fmt "': it is a constant ('::')",
                              ST_sv_args(root->name));
                ST_diag_note_in_file(se, ST_sym_file(sym), sym->line, sym->col,
                                     "'" ST_sv_fmt "' is declared here", ST_sv_args(root->name));
                return;
            }
        }
    }
    if (lhs->kind == ST_EX_FIELD && lhs->field.base->ty &&
        lhs->field.base->ty->kind == ST_TY_TAG_UNION &&
        ST_string_eq_cstr(lhs->field.name, "kind")) {
        ST_diag_error(&se->diag, s->line, s->col,
                      "cannot assign to '.kind' directly; construct a new '" ST_sv_fmt
                      "' value instead, e.g. '" ST_sv_fmt "{ SomeVariant, .. }' "
                      "this keeps the active variant and its payload from getting out "
                      "of sync",
                      ST_sv_args(ST_decl_display_name(lhs->field.base->ty->decl)),
                      ST_sv_args(ST_decl_display_name(lhs->field.base->ty->decl)));
        return;
    }
    ST_string_t op = s->assign.op;

    if (ST_string_eq_cstr(op, "=")) {
        if (ST_ty_frame_bound(se, rt) && ST_lhs_leaves_frame(se, lhs))
            ST_closure_escape_error(se, s->line, s->col, rt,
                                    "stored through a pointer, a slice or a global");
        if (!ST_ty_coerces(se, rt, lt))
        {
            ST_diag_error(&se->diag, s->line, s->col, "cannot assign '%s' to '%s'", ST_tstr(se, rt),
                          ST_tstr(se, lt));
            ST_closure_mismatch_note(se, rt, lt, s->line, s->col);
        }
        else
            ST_box_any(se, &s->assign.rhs, lt);
        return;
    }

    // 'p += n' and 'p -= n' move a pointer by n elements
    if (lt && lt->kind == ST_TY_PTR && ST_op_is(op, "+=", "-=")) {
        if (!rt || !ST_ty_is_int(rt))
            ST_diag_error(&se->diag, s->line, s->col,
                          "invalid operands to '" ST_sv_fmt "': '%s' and '%s' (a pointer can only "
                          "move by an integer)",
                          ST_sv_args(op), ST_tstr(se, lt), rt ? ST_tstr(se, rt) : "?");
        return;
    }

    b8 arith = ST_op_is(op, "+=", "-=") || ST_op_is(op, "*=", "/=");
    if (arith) {
        if (!ST_ty_num_unify(se, lt, rt))
            ST_diag_error(&se->diag, s->line, s->col,
                          "invalid operands to '" ST_sv_fmt "': '%s' and '%s'", ST_sv_args(op),
                          ST_tstr(se, lt), ST_tstr(se, rt));
        return;
    }
    if (!ST_ty_is_int_like(lt) || !ST_ty_is_int_like(rt))
        ST_diag_error(&se->diag, s->line, s->col,
                      "'" ST_sv_fmt "' needs integer operands, got '%s' and '%s'", ST_sv_args(op),
                      ST_tstr(se, lt), ST_tstr(se, rt));
}

static void ST_check_multi(ST_sema_t *se, ST_stmt_t *s) {
    b8 from_call = s->multi.n_names > 1 && s->multi.values.count == 1 &&
        s->multi.values.items[0]->kind == ST_EX_CALL;

    ST_ty_t *tys[16] = {0};
    u32 n_tys = 0;

    if (from_call) {
        ST_expr_t *call = s->multi.values.items[0];
        ST_tys_t *rets = ST_type_call(se, call);
        if (rets) {
            if (rets->count != s->multi.n_names)
                ST_diag_error(&se->diag, s->line, s->col,
                              "call returns %u value%s, but %u name%s bound", rets->count,
                              rets->count == 1 ? "" : "s", s->multi.n_names,
                              s->multi.n_names == 1 ? " is" : "s are");
            ST_forrange(0, rets->count) {
                if (n_tys >= ST_array_len(tys))
                    break;
                tys[n_tys++] = rets->items[i];
            }
            call->ty = rets->count ? rets->items[0] : se->tys.prim[ST_tvoid];
        }
    } else {
        if (s->multi.values.count != s->multi.n_names)
            ST_diag_error(&se->diag, s->line, s->col, "expected %u value%s, got %u",
                          s->multi.n_names, s->multi.n_names == 1 ? "" : "s",
                          s->multi.values.count);
        ST_forrange(0, s->multi.values.count) {
            ST_ty_t *t = ST_type_expr(se, s->multi.values.items[i]);
            if (n_tys < ST_array_len(tys))
                tys[n_tys++] = t;
        }
    }

    ST_forrange(0, s->multi.n_names) {
        ST_ty_t *t = i < n_tys ? tys[i] : NULL;
        if (s->multi.declare)
            ST_declare_local(se, s->multi.names[i], ST_ty_defaulted(se, t), s->line, s->col);
        else {
            ST_sym_t *sym = ST_sym_find(se, s->multi.names[i]);
            if (!sym)
                ST_diag_error(&se->diag, s->line, s->col,
                              "use of undeclared identifier '" ST_sv_fmt "'",
                              ST_sv_args(s->multi.names[i]));
            else if (sym->t && t && !ST_ty_coerces(se, t, sym->t))
                ST_diag_error(&se->diag, s->line, s->col,
                              "cannot assign '%s' to '" ST_sv_fmt "' of type '%s'", ST_tstr(se, t),
                              ST_sv_args(s->multi.names[i]), ST_tstr(se, sym->t));
        }
    }
}

static void ST_check_return(ST_sema_t *se, ST_stmt_t *s) {
    if (se->cur_fn_decl && se->cur_fn_decl->kind == ST_DE_FN &&
        se->cur_fn_decl->fn.sig.is_noreturn) {
        ST_diag_error(&se->diag, s->line, s->col,
                      "cannot 'return' from '" ST_sv_fmt "', which is declared '-> noreturn' "
                      "a function that never returns can't have a return statement",
                      ST_sv_args(se->cur_fn_decl->name));
        return;
    }
    u32 want = se->cur_rets ? se->cur_rets->count : 0;
    u32 got = s->ret.values.count;

    if (want == 0 && got == 1 && s->ret.values.items[0]->kind == ST_EX_CALL) {
        ST_expr_t *rv = s->ret.values.items[0];
        ST_ty_t *t = ST_type_expr(se, rv);
        if (!t || t == se->tys.prim[ST_tvoid])
            return;
        ST_diag_error(&se->diag, s->line, s->col, "this function does not return a value");
        return;
    }

    if (want != got) {
        if (want == 0)
            ST_diag_error(&se->diag, s->line, s->col, "this function does not return a value");
        else
            ST_diag_error(&se->diag, s->line, s->col, "this function returns %u value%s, got %u",
                          want, want == 1 ? "" : "s", got);
    }
    ST_forrange(0, got) {
        ST_expr_t *rv = s->ret.values.items[i];
        ST_ty_t *rt = (i < want && se->cur_rets) ? se->cur_rets->items[i] : NULL;
        ST_ty_t *t;
        if (rt && ST_lit_takes_expected(se, rv, rt)) {
            t = ST_type_struct_lit(se, rv, rt);
            rv->ty = t;
        } else
            t = ST_type_expr(se, rv);
        if (t && ST_ty_frame_bound(se, t))
            ST_closure_escape_error(se, rv->line, rv->col, t, "returned");
        if (i >= want || !se->cur_rets)
            continue;
        if (t && rt && ST_ty_coerces(se, t, rt))
            ST_box_any(se, &s->ret.values.items[i], rt);
        if (t && rt && !ST_ty_coerces(se, t, rt))
            ST_diag_error(&se->diag, s->ret.values.items[i]->line, s->ret.values.items[i]->col,
                          "return value %u expects '%s', got '%s'", i + 1, ST_tstr(se, rt),
                          ST_tstr(se, t));
        if (t && rt && !ST_ty_coerces(se, t, rt))
            ST_closure_mismatch_note(se, t, rt, s->ret.values.items[i]->line,
                                     s->ret.values.items[i]->col);
    }
}

static void ST_stamp_kind_operands(ST_sema_t *se, ST_expr_t *e) {
    if (!e)
        return;
    switch (e->kind) {
        case ST_EX_KIND:
        case ST_EX_FIELDS:
        ST_type_expr(se, e->tyop.operand);
        return;
        case ST_EX_UNARY:
        ST_stamp_kind_operands(se, e->unary.operand);
        return;
        case ST_EX_BINARY:
        ST_stamp_kind_operands(se, e->bin.l);
        ST_stamp_kind_operands(se, e->bin.r);
        return;
        case ST_EX_FIELD:
        ST_stamp_kind_operands(se, e->field.base);
        return;
        case ST_EX_INDEX:
        ST_stamp_kind_operands(se, e->index.base);
        ST_stamp_kind_operands(se, e->index.index);
        return;
        case ST_EX_COMP_ERROR:
        ST_forrange(0, e->comp_error.args.count)
            ST_stamp_kind_operands(se, e->comp_error.args.items[i]);
        return;
        default:
        return;
    }
}

// @note: 'report_errors' controls whether a failed evaluation surfaces a diagnostic.
// Genuine 'this MUST be a compile-time value' contexts (#if/#switch conditions, a
// comptime '#for' target) pass 1. Purely speculative probes.
static b8 ST_ct_eval_expr(ST_sema_t *se, ST_expr_t *e, ST_ct_val_t *out, b8 report_errors) {
    ST_stamp_kind_operands(se, e);
    ST_ct_chunk_t chunk;
    ST_ct_chunk_init(se->arena, &chunk);
    ST_ct_compiler_t cc;
    ST_ct_compiler_init(&cc, se->arena, &chunk);
    ST_ct_compile_expr_return(&cc, e);
    if (cc.failed) {
        if (report_errors)
            ST_diag_error(&se->diag, cc.err_line, cc.err_col, "%s", cc.err_msg);
        return 0;
    }
    ST_ct_vm_t *vm = ST_ct_vm_acquire(se);
    ST_ct_status_t st = ST_ct_run(vm, &chunk, out);
    if (st == ST_CT_ERR_COMPTIME) {
        if (report_errors)
            ST_diag_error(&se->diag, vm->err_line, e->col, "%s", vm->err_msg);
        ST_ct_vm_release(se, vm);
        return 0;
    }
    if (st == ST_CT_ERR_RUNTIME) {
        if (report_errors)
            ST_diag_error(&se->diag, e->line, e->col, "internal: comptime VM error: %s",
                          vm->err_msg);
        ST_ct_vm_release(se, vm);
        return 0;
    }
    ST_ct_vm_release(se, vm);
    return 1;
}

static void ST_rewrite_as_block(ST_stmt_t *s, ST_stmts_t body) {
    s->kind = ST_ST_BLOCK;
    s->block = body;
}

static void ST_append_unrolled_iter(ST_sema_t *se, ST_stmts_t *unrolled, ST_stmts_t copy,
                                    ST_stmt_t *s) {
    ST_stmt_t *blk = ST_stmt_new(se->arena, ST_ST_BLOCK, s->line, s->col);
    blk->block = copy;
    ST_da_append_arena(se->arena, unrolled, blk);
}

static void ST_check_comptime_if(ST_sema_t *se, ST_stmt_t *s) {
    ST_ct_val_t cond;
    if (!ST_ct_eval_expr(se, s->if_.cond, &cond, 1)) {
        ST_rewrite_as_block(s, (ST_stmts_t){0});
        return;
    }
    if (ST_ct_truthy(cond)) {
        ST_rewrite_as_block(s, s->if_.then_body);
    } else if (s->if_.else_stmt) {
        *s = *s->if_.else_stmt;
    } else {
        ST_rewrite_as_block(s, (ST_stmts_t){0});
    }
    ST_check_stmt(se, s);
}

static void ST_check_comptime_switch(ST_sema_t *se, ST_stmt_t *s) {
    ST_ct_val_t scrutinee;
    if (!ST_ct_eval_expr(se, s->switch_.cond, &scrutinee, 1)) {
        ST_rewrite_as_block(s, (ST_stmts_t){0});
        return;
    }
    ST_case_t *matched = NULL, *default_case = NULL;
    ST_forrange(0, s->switch_.cases.count) {
        ST_case_t *c = &s->switch_.cases.items[i];
        if (c->values.count == 0) {
            default_case = c;
            continue;
        }
        b8 hit = 0;
        for (u32 k = 0; k < c->values.count && !hit; k++) {
            ST_ct_val_t v;
            if (!ST_ct_eval_expr(se, c->values.items[k], &v, 1)) {
                ST_rewrite_as_block(s, (ST_stmts_t){0});
                return;
            }
            if (v.kind != scrutinee.kind) {
                continue;
            }
            switch (v.kind) {
                case ST_CT_INT: hit = v.i == scrutinee.i; break;
                case ST_CT_BOOL: hit = v.b == scrutinee.b; break;
                case ST_CT_STRING:
                hit = v.str.len == scrutinee.str.len &&
                    memcmp(v.str.data, scrutinee.str.data, v.str.len) == 0;
                break;
                default: hit = 0; break;
            }
        }
        if (hit) {
            matched = c;
            break;
        }
    }
    if (!matched)
        matched = default_case;
    if (matched)
        ST_rewrite_as_block(s, matched->body);
    else
        ST_rewrite_as_block(s, (ST_stmts_t){0});
    ST_check_stmt(se, s);
}

// A bare '#comptime { ... }' statement: type-checked once like any other
// body (so generics instantiate, casts resolve, etc.
static void ST_check_comptime_block(ST_sema_t *se, ST_stmt_t *s) {
    ST_check_body(se, &s->block);
    ST_da_append_arena(se->arena, &se->pending_comptime_blocks, s);
}

// Runs once, after ST_sema_check's per-decl pass has fully settled (called
// at the end of ST_sema_run): compiles and runs each '#comptime { }'
// statement queued by ST_check_comptime_block, in its own throwaway
// '#comptime' entry point, then rewrites it into an empty block
static void ST_sema_run_comptime_blocks(ST_sema_t *se) {
    ST_forrange(0, se->pending_comptime_blocks.count) {
        ST_stmt_t *s = se->pending_comptime_blocks.items[i];

        ST_decl_t *entry = ST_decl_new(se->arena, ST_DE_FN, s->line, s->col);
        entry->name = ST_cstr_to_str("__comptime_block");
        entry->fn.sig.is_comptime = 1;
        entry->fn.body = s->block;

        ST_rewrite_as_block(s, (ST_stmts_t){0});

        ST_ct_chunk_t chunk;
        ST_ct_chunk_init(se->arena, &chunk);
        u32 entry_ip = 0, cerr_line = s->line, cerr_col = s->col;
        ST_string_t cerr_file = se->diag.file;
        char cerr_msg[256] = {0};
        if (!ST_ct_compile_program(se->arena, &chunk, se->prog, se, se->diag.src, se->diag.file,
                                   entry, &entry_ip, &cerr_line, &cerr_col, &cerr_file, cerr_msg,
                                   sizeof(cerr_msg))) {
            ST_diag_error_in_file(se, cerr_file, cerr_line, cerr_col, "%s", cerr_msg);
            continue;
        }

        ST_ct_vm_t *vm = ST_ct_vm_acquire(se);
        ST_ct_val_t result = {0};
        ST_ct_status_t vst = ST_ct_run(vm, &chunk, &result);
        if (vst != ST_CT_OK) {
            ST_string_t vfile = ST_ct_chunk_file_at(&chunk, vm->err_ip);
            if (!vfile.len)
                vfile = se->diag.file;
            if (vst == ST_CT_ERR_COMPTIME)
                ST_diag_error_in_file(se, vfile, vm->err_line, s->col, "%s", vm->err_msg);
            else
                ST_diag_error_in_file(se, vfile, vm->err_line, s->col,
                                      "internal: comptime VM error: %s", vm->err_msg);
        }
        ST_ct_vm_release(se, vm);
    }
}

static void ST_ast_substitute_expr(ST_sema_t *se, ST_expr_t *e, ST_string_t target,
                                   ST_expr_t *replacement) {
    if (!e)
        return;
    switch (e->kind) {
        case ST_EX_IDENT:
        if (target.len && ST_string_eq(e->name, target)) {
            ST_ty_t *save_ty = e->ty;
            u32 save_line = e->line, save_col = e->col;
            *e = *replacement;
            e->ty = save_ty;
            e->line = save_line;
            e->col = save_col;
        }
        return;
        case ST_EX_INDEX: {
            ST_ast_substitute_expr(se, e->index.base, target, replacement);
            ST_ast_substitute_expr(se, e->index.index, target, replacement);
            if (se->has_pack && e->index.base->kind == ST_EX_IDENT &&
                ST_string_eq(e->index.base->name, se->cur_pack_name)) {
                i64 k;
                if (ST_const_eval(se, e->index.index, &k) && k >= 0 &&
                    (u32)k < se->cur_pack_count) {
                    ST_string_t nm = ST_pack_param_name(se, se->cur_pack_name, (u32)k);
                    e->kind = ST_EX_IDENT;
                    e->name = nm;
                }
            }
            return;
        }
        case ST_EX_FIELD:
        ST_ast_substitute_expr(se, e->field.base, target, replacement);
        if (se->has_pack && e->field.base->kind == ST_EX_IDENT &&
            ST_string_eq(e->field.base->name, se->cur_pack_name) &&
            ST_string_eq_cstr(e->field.name, "count")) {
            e->kind = ST_EX_INT;
            e->ival = (i64)se->cur_pack_count;
        }
        return;
        case ST_EX_UNARY:
        ST_ast_substitute_expr(se, e->unary.operand, target, replacement);
        return;
        case ST_EX_SIZEOF:
        case ST_EX_TYPEOF:
        case ST_EX_TYPEINFO:
        case ST_EX_KIND:
        case ST_EX_CSTR:
        case ST_EX_FIELDS:
        ST_ast_substitute_expr(se, e->tyop.operand, target, replacement);
        return;
        case ST_EX_BINARY:
        ST_ast_substitute_expr(se, e->bin.l, target, replacement);
        ST_ast_substitute_expr(se, e->bin.r, target, replacement);
        return;
        case ST_EX_CALL:
        ST_ast_substitute_expr(se, e->call.callee, target, replacement);
        ST_forrange(0, e->call.args.count)
            ST_ast_substitute_expr(se, e->call.args.items[i].value, target, replacement);
        return;
        case ST_EX_CAST:
        ST_ast_substitute_expr(se, e->cast.operand, target, replacement);
        return;
        case ST_EX_COMP_ERROR:
        ST_forrange(0, e->comp_error.args.count)
            ST_ast_substitute_expr(se, e->comp_error.args.items[i], target, replacement);
        return;
        default:
        return;
    }
}

static void ST_ast_substitute_stmt(ST_sema_t *se, ST_stmt_t *s, ST_string_t target,
                                   ST_expr_t *replacement) {
    if (!s)
        return;
    switch (s->kind) {
        case ST_ST_EXPR:
        ST_ast_substitute_expr(se, s->expr, target, replacement);
        return;
        case ST_ST_PACK_EXPAND:
        ST_ast_substitute_expr(se, s->expr, target, replacement);
        return;
        case ST_ST_DECL:
        ST_ast_substitute_expr(se, s->decl.init, target, replacement);
        return;
        case ST_ST_ASSIGN:
        ST_ast_substitute_expr(se, s->assign.lhs, target, replacement);
        ST_ast_substitute_expr(se, s->assign.rhs, target, replacement);
        return;
        case ST_ST_IF:
        ST_ast_substitute_expr(se, s->if_.cond, target, replacement);
        ST_forrange(0, s->if_.then_body.count)
            ST_ast_substitute_stmt(se, s->if_.then_body.items[i], target, replacement);
        ST_ast_substitute_stmt(se, s->if_.else_stmt, target, replacement);
        return;
        case ST_ST_SWITCH:
        ST_ast_substitute_expr(se, s->switch_.cond, target, replacement);
        ST_forrange(0, s->switch_.cases.count) {
            ST_case_t *c = &s->switch_.cases.items[i];
            for (u32 k = 0; k < c->values.count; k++)
                ST_ast_substitute_expr(se, c->values.items[k], target, replacement);
            for (u32 k = 0; k < c->body.count; k++)
                ST_ast_substitute_stmt(se, c->body.items[k], target, replacement);
        }
        return;
        case ST_ST_WHILE:
        ST_ast_substitute_expr(se, s->while_.cond, target, replacement);
        ST_forrange(0, s->while_.body.count)
            ST_ast_substitute_stmt(se, s->while_.body.items[i], target, replacement);
        return;
        case ST_ST_FOR_RANGE:
        ST_ast_substitute_expr(se, s->for_range.lo, target, replacement);
        ST_ast_substitute_expr(se, s->for_range.hi, target, replacement);
        ST_forrange(0, s->for_range.body.count)
            ST_ast_substitute_stmt(se, s->for_range.body.items[i], target, replacement);
        return;
        case ST_ST_FOR_ARRAY:
        ST_ast_substitute_expr(se, s->for_array.target, target, replacement);
        ST_forrange(0, s->for_array.body.count)
            ST_ast_substitute_stmt(se, s->for_array.body.items[i], target, replacement);
        return;
        case ST_ST_RETURN:
        ST_forrange(0, s->ret.values.count)
            ST_ast_substitute_expr(se, s->ret.values.items[i], target, replacement);
        return;
        case ST_ST_BLOCK:
        case ST_ST_EXPANSION:
        case ST_ST_SPLICE:
        ST_forrange(0, s->block.count)
            ST_ast_substitute_stmt(se, s->block.items[i], target, replacement);
        return;
        case ST_ST_COMPTIME_BLOCK:
        ST_forrange(0, s->block.count)
            ST_ast_substitute_stmt(se, s->block.items[i], target, replacement);
        return;
        case ST_ST_DEFER:
        ST_ast_substitute_stmt(se, s->defer_stmt, target, replacement);
        return;
        case ST_ST_MULTI_BIND:
        ST_forrange(0, s->multi.values.count)
            ST_ast_substitute_expr(se, s->multi.values.items[i], target, replacement);
        return;
        default:
        return;
    }
}

static void ST_pack_substitute_body(ST_sema_t *se, ST_stmts_t *body) {
    if (!se->has_pack)
        return;
    ST_string_t no_target = {0};
    ST_forrange(0, body->count) ST_ast_substitute_stmt(se, body->items[i], no_target, NULL);
}

static void ST_check_comptime_for_fields(ST_sema_t *se, ST_stmt_t *s) {
    ST_expr_t *operand = s->for_array.target->tyop.operand;
    ST_ty_t *t = ST_type_expr(se, operand);
    if (!t) {
        ST_rewrite_as_block(s, (ST_stmts_t){0});
        return;
    }
    if (t->kind == ST_TY_PTR)
        t = t->inner;
    if (t->kind == ST_TY_TAG_UNION) {
        ST_complete_ty(se, t);
        ST_variant_specs_t *vs = &t->decl->tag_union.variants;

        ST_stmt_t *sw = ST_stmt_new(se->arena, ST_ST_SWITCH, s->line, s->col);
        sw->switch_.cond = ST_clone_expr(se->arena, operand);
        sw->switch_.is_comptime = 0;

        ST_forrange(0, vs->count) {
            ST_case_t c = {.line = s->line, .col = s->col};
            ST_expr_t *vname = ST_expr_new(se->arena, ST_EX_IDENT, s->line, s->col);
            vname->name = vs->items[i].name;
            ST_da_append_arena(se->arena, &c.values, vname);

            if (ST_variant_has_payload(se, &vs->items[i])) {
                ST_expr_t *access = ST_expr_new(se->arena, ST_EX_FIELD, s->line, s->col);
                access->field.base = ST_clone_expr(se->arena, operand);
                access->field.name = vs->items[i].name;
                access->field.implicit_payload = 1;

                ST_expr_t idx_lit = {0};
                idx_lit.kind = ST_EX_INT;
                idx_lit.line = s->line;
                idx_lit.col = s->col;
                idx_lit.ival = 0;

                ST_stmts_t copy = ST_clone_body(se->arena, &s->for_array.body);
                ST_forrange(0, copy.count)
                    ST_ast_substitute_stmt(se, copy.items[i], s->for_array.iter, access);
                if (s->for_array.spec_iter.len)
                    ST_forrange(0, copy.count)
                    ST_ast_substitute_stmt(se, copy.items[i], s->for_array.spec_iter, &idx_lit);
                if (se->has_pack) {
                    ST_string_t no_target = {0};
                    ST_forrange(0, copy.count)
                        ST_ast_substitute_stmt(se, copy.items[i], no_target, NULL);
                }
                c.body = copy;
            }

            ST_da_append_arena(se->arena, &sw->switch_.cases, c);
        }

        ST_stmts_t wrapper = {0};
        ST_da_append_arena(se->arena, &wrapper, sw);
        ST_rewrite_as_block(s, wrapper);
        ST_check_stmt(se, s);
        return;
    }
    if (t->kind != ST_TY_STRUCT && t->kind != ST_TY_ARRAY) {
        ST_diag_error(&se->diag, s->for_array.target->line, s->for_array.target->col,
                      "'fields(...)' needs a struct, a fixed-size array, or a %s, got '%s'",
                      ST_keyword_names[ST_kunion], ST_tstr(se, t));
        ST_rewrite_as_block(s, (ST_stmts_t){0});
        return;
    }
    b8 is_struct = t->kind == ST_TY_STRUCT;
    if (is_struct)
        ST_complete_ty(se, t);
    u32 count = is_struct ? t->fields.count : (u32)t->count;

    ST_stmts_t unrolled = {0};
    ST_forrange(0, count) {
        ST_expr_t *access;
        if (is_struct) {
            access = ST_expr_new(se->arena, ST_EX_FIELD, s->line, s->col);
            access->field.base = ST_clone_expr(se->arena, operand);
            access->field.name = t->fields.items[i].name;
        } else {
            ST_expr_t *idx = ST_expr_new(se->arena, ST_EX_INT, s->line, s->col);
            idx->ival = (i64)i;
            access = ST_expr_new(se->arena, ST_EX_INDEX, s->line, s->col);
            access->index.base = ST_clone_expr(se->arena, operand);
            access->index.index = idx;
        }

        ST_expr_t idx_lit = {0};
        idx_lit.kind = ST_EX_INT;
        idx_lit.line = s->line;
        idx_lit.col = s->col;
        idx_lit.ival = (i64)i;

        ST_stmts_t copy = ST_clone_body(se->arena, &s->for_array.body);
        ST_forrange(0, copy.count)
            ST_ast_substitute_stmt(se, copy.items[i], s->for_array.iter, access);
        if (s->for_array.spec_iter.len)
            ST_forrange(0, copy.count)
            ST_ast_substitute_stmt(se, copy.items[i], s->for_array.spec_iter, &idx_lit);
        if (se->has_pack) {
            ST_string_t no_target = {0};
            ST_forrange(0, copy.count) ST_ast_substitute_stmt(se, copy.items[i], no_target, NULL);
        }
        ST_append_unrolled_iter(se, &unrolled, copy, s);
    }

    ST_rewrite_as_block(s, unrolled);
    ST_check_stmt(se, s);
}

static b8 ST_expr_contains_ident(ST_expr_t *e, ST_string_t name) {
    if (!e)
        return 0;
    switch (e->kind) {
        case ST_EX_IDENT:
        return name.len && ST_string_eq(e->name, name);
        case ST_EX_INDEX:
        return ST_expr_contains_ident(e->index.base, name) ||
            ST_expr_contains_ident(e->index.index, name);
        case ST_EX_FIELD:
        return ST_expr_contains_ident(e->field.base, name);
        case ST_EX_UNARY:
        return ST_expr_contains_ident(e->unary.operand, name);
        case ST_EX_SIZEOF:
        case ST_EX_TYPEOF:
        case ST_EX_TYPEINFO:
        case ST_EX_KIND:
        case ST_EX_CSTR:
        case ST_EX_FIELDS:
        return ST_expr_contains_ident(e->tyop.operand, name);
        case ST_EX_BINARY:
        return ST_expr_contains_ident(e->bin.l, name) ||
            ST_expr_contains_ident(e->bin.r, name);
        case ST_EX_CALL: {
            if (ST_expr_contains_ident(e->call.callee, name))
                return 1;
            ST_forrange(0, e->call.args.count)
                if (ST_expr_contains_ident(e->call.args.items[i].value, name))
                return 1;
            return 0;
        }
        case ST_EX_CAST:
        return ST_expr_contains_ident(e->cast.operand, name);
        case ST_EX_COMP_ERROR:
        ST_forrange(0, e->comp_error.args.count)
            if (ST_expr_contains_ident(e->comp_error.args.items[i], name))
            return 1;
        return 0;
        default:
        return 0;
    }
}

static void ST_check_pack_expand(ST_sema_t *se, ST_stmt_t *s) {
    if (!se->has_pack) {
        ST_diag_error(&se->diag, s->line, s->col,
                      "'...' pack expansion is only usable inside a function with a "
                      "'$T...' pack parameter");
        ST_rewrite_as_block(s, (ST_stmts_t){0});
        return;
    }
    if (!ST_expr_contains_ident(s->expr, se->cur_pack_name)) {
        ST_diag_error(&se->diag, s->line, s->col,
                      "this expression doesn't reference '" ST_sv_fmt "' anywhere, so "
                      "there's nothing for '...' to expand",
                      ST_sv_args(se->cur_pack_name));
        ST_rewrite_as_block(s, (ST_stmts_t){0});
        return;
    }

    ST_stmts_t unrolled = {0};
    ST_forrange(0, se->cur_pack_count) {
        ST_expr_t *idx_lit = ST_expr_new(se->arena, ST_EX_INT, s->line, s->col);
        idx_lit->ival = (i64)i;

        ST_expr_t *base = ST_expr_new(se->arena, ST_EX_IDENT, s->line, s->col);
        base->name = se->cur_pack_name;

        ST_expr_t *access = ST_expr_new(se->arena, ST_EX_INDEX, s->line, s->col);
        access->index.base = base;
        access->index.index = idx_lit;

        ST_stmt_t *copy = ST_stmt_new(se->arena, ST_ST_EXPR, s->line, s->col);
        copy->expr = ST_clone_expr(se->arena, s->expr);

        ST_ast_substitute_stmt(se, copy, se->cur_pack_name, access);
        ST_string_t no_target = {0};
        ST_ast_substitute_stmt(se, copy, no_target, NULL);

        ST_da_append_arena(se->arena, &unrolled, copy);
    }
    ST_rewrite_as_block(s, unrolled);
    ST_check_stmt(se, s);
}

static void ST_check_comptime_for_array(ST_sema_t *se, ST_stmt_t *s) {
    ST_ct_val_t str;
    if (!ST_ct_eval_expr(se, s->for_array.target, &str, 1) || str.kind != ST_CT_STRING) {
        ST_diag_error(&se->diag, s->line, s->col,
                      "'#for' over a value needs a compile-time-constant string here "
                      "(e.g. a string literal or a 'string ::' constant)");
        ST_rewrite_as_block(s, (ST_stmts_t){0});
        return;
    }

    ST_stmts_t unrolled = {0};
    u32 spec = 0;
    for (u32 pos = 0; pos < str.str.len; pos++) {
        u8 ch = (u8)str.str.data[pos];

        ST_expr_t ch_lit = {0};
        ch_lit.kind = ST_EX_INT;
        ch_lit.line = s->line;
        ch_lit.col = s->col;
        ch_lit.ival = (i64)ch;

        ST_expr_t spec_lit = {0};
        spec_lit.kind = ST_EX_INT;
        spec_lit.line = s->line;
        spec_lit.col = s->col;
        spec_lit.ival = (i64)spec;

        ST_stmts_t copy = ST_clone_body(se->arena, &s->for_array.body);
        ST_forrange(0, copy.count) ST_ast_substitute_stmt(se, copy.items[i], s->for_array.iter, &ch_lit);
        if (s->for_array.spec_iter.len)
            ST_forrange(0, copy.count)
            ST_ast_substitute_stmt(se, copy.items[i], s->for_array.spec_iter, &spec_lit);
        if (se->has_pack) {
            ST_string_t no_target = {0};
            ST_forrange(0, copy.count) ST_ast_substitute_stmt(se, copy.items[i], no_target, NULL);
        }
        ST_append_unrolled_iter(se, &unrolled, copy, s);

        if (ch == '%')
            spec++;
    }

    if (se->has_pack && spec != se->cur_pack_count) {
        b8 have_call_site = se->cur_fn_decl && se->cur_fn_decl->fn.has_call_site;
        u32 report_line = have_call_site ? se->cur_fn_decl->fn.call_line : s->for_array.target->line;
        u32 report_col = have_call_site ? se->cur_fn_decl->fn.call_col : s->for_array.target->col;
        ST_string_t save_file, save_src;
        if (have_call_site)
            ST_diag_switch_file(se, se->cur_fn_decl->fn.call_file, &save_file, &save_src);
        ST_diag_error(&se->diag, report_line, report_col,
                      "format string has %u '%%' but %u argument%s were passed", spec,
                      se->cur_pack_count, se->cur_pack_count == 1 ? "" : "s");
        if (have_call_site)
            ST_diag_restore_file(se, save_file, save_src);
        ST_rewrite_as_block(s, (ST_stmts_t){0});
        return;
    }

    ST_rewrite_as_block(s, unrolled);
    ST_check_stmt(se, s);
}

static void ST_check_comptime_for(ST_sema_t *se, ST_stmt_t *s) {
    i64 lo, hi;
    if (!ST_const_eval(se, s->for_range.lo, &lo) || !ST_const_eval(se, s->for_range.hi, &hi)) {
        ST_diag_error(&se->diag, s->line, s->col,
                      "'#for' bounds must be compile-time constants (e.g. a literal, or "
                      "'args.count' inside a '$T...' pack)");
        ST_rewrite_as_block(s, (ST_stmts_t){0});
        return;
    }
    if (s->for_range.inclusive)
        hi++;
    if (hi < lo)
        hi = lo;

    ST_stmts_t unrolled = {0};
    for (i64 k = lo; k < hi; k++) {
        ST_expr_t lit = {0};
        lit.kind = ST_EX_INT;
        lit.line = s->line;
        lit.col = s->col;
        lit.ival = k;
        ST_stmts_t copy = ST_clone_body(se->arena, &s->for_range.body);
        ST_forrange(0, copy.count)
            ST_ast_substitute_stmt(se, copy.items[i], s->for_range.iter, &lit);
        if (se->has_pack) {
            ST_string_t no_target = {0};
            ST_forrange(0, copy.count) ST_ast_substitute_stmt(se, copy.items[i], no_target, NULL);
        }
        ST_append_unrolled_iter(se, &unrolled, copy, s);
    }
    ST_rewrite_as_block(s, unrolled);
    ST_check_stmt(se, s);
}

static b8 ST_is_simple_place(ST_expr_t *e) {
    if (e->kind == ST_EX_IDENT)
        return 1;
    if (e->kind == ST_EX_UNARY && ST_string_eq_cstr(e->unary.op, "*"))
        return ST_is_simple_place(e->unary.operand);
    if (e->kind == ST_EX_FIELD)
        return ST_is_simple_place(e->field.base);
    return 0;
}

static b8 ST_prepare_union_switch(ST_sema_t *se, ST_stmt_t *s, ST_ty_t **ctp) {
    ST_ty_t *ct = *ctp;
    if (!ct)
        return 0;
    if (ct->kind == ST_TY_PTR && ct->inner && ct->inner->kind == ST_TY_TAG_UNION) {
        ST_expr_t *d = ST_expr_new(se->arena, ST_EX_UNARY, s->switch_.cond->line, s->switch_.cond->col);
        d->unary.op = ST_cstr_to_str("*");
        d->unary.operand = s->switch_.cond;
        s->switch_.cond = d;
        ct = ST_type_expr(se, d);
        *ctp = ct;
    }
    if (!ct || ct->kind != ST_TY_TAG_UNION)
        return 0;

    b8 has_bind = 0;
    ST_forrange(0, s->switch_.cases.count) {
        ST_case_t *c = &s->switch_.cases.items[i];
        if (c->values.count == 1 && c->values.items[0]->kind == ST_EX_CALL)
            has_bind = 1;
    }
    if (!has_bind)
        return 0;

    if (!ST_is_simple_place(s->switch_.cond)) {
        char buf[64];
        int n = snprintf(buf, sizeof(buf), "__sw_%u_%u", s->line, s->col);
        u8 *copy = ST_arena_push(se->arena, (u32)n);
        memcpy(copy, buf, (size_t)n);
        ST_string_t tmp = {.data = copy, .len = (u32)n};

        ST_stmt_t *decl = ST_stmt_new(se->arena, ST_ST_DECL, s->line, s->col);
        decl->decl.name = tmp;
        decl->decl.init = s->switch_.cond;
        ST_stmt_t *sw = ST_stmt_new(se->arena, ST_ST_SWITCH, s->line, s->col);
        sw->switch_ = s->switch_;
        sw->switch_.cond = ST_expr_new(se->arena, ST_EX_IDENT, s->line, s->col);
        sw->switch_.cond->name = tmp;
        ST_stmts_t blk = {0};
        ST_da_append_arena(se->arena, &blk, decl);
        ST_da_append_arena(se->arena, &blk, sw);
        ST_rewrite_as_block(s, blk);
        ST_check_stmt(se, s);
        return 1;
    }

    ST_complete_ty(se, ct);
    ST_forrange(0, s->switch_.cases.count) {
        ST_case_t *c = &s->switch_.cases.items[i];
        if (c->values.count != 1)
            continue;
        ST_expr_t *pv = c->values.items[0];
        ST_expr_t *bind_expr = NULL;
        if (pv->kind == ST_EX_CALL) {
            if (pv->call.args.count != 1 || pv->call.args.items[0].value->kind != ST_EX_IDENT) {
                ST_diag_error(&se->diag, pv->line, pv->col,
                              "a variant pattern binds its payload to one name, e.g. "
                              "'case Some(v)'");
                continue;
            }
            bind_expr = pv->call.args.items[0].value;
            pv = pv->call.callee;
        }
        if (pv->kind == ST_EX_FIELD) {
            ST_expr_t *id = ST_expr_new(se->arena, ST_EX_IDENT, pv->line, pv->col);
            id->name = pv->field.name;
            pv = id;
        }
        c->values.items[0] = pv;
        if (!bind_expr || ST_string_eq_cstr(bind_expr->name, "_") || pv->kind != ST_EX_IDENT)
            continue;
        ST_variant_spec_t *variant = NULL;
        ST_forrange(0, ct->decl->tag_union.variants.count)
            if (ST_string_eq(ct->decl->tag_union.variants.items[i].name, pv->name))
                variant = &ct->decl->tag_union.variants.items[i];
        if (!variant)
            continue;
        if (!ST_variant_has_payload(se, variant)) {
            ST_diag_error(&se->diag, bind_expr->line, bind_expr->col,
                          "variant '" ST_sv_fmt "' has no payload to bind",
                          ST_sv_args(variant->name));
            continue;
        }
        ST_expr_t *access = ST_expr_new(se->arena, ST_EX_FIELD, bind_expr->line, bind_expr->col);
        access->field.base = ST_clone_expr(se->arena, s->switch_.cond);
        access->field.name = variant->name;
        access->field.implicit_payload = 1;
        ST_stmt_t *bd = ST_stmt_new(se->arena, ST_ST_DECL, bind_expr->line, bind_expr->col);
        bd->decl.name = bind_expr->name;
        bd->decl.init = access;
        ST_da_append_arena(se->arena, &c->body, bd);
        for (u32 k = c->body.count - 1; k > 0; k--)
            c->body.items[k] = c->body.items[k - 1];
        c->body.items[0] = bd;
    }
    return 0;
}

static i32 ST_decl_body_param(ST_decl_t *d) {
    if (!d || d->kind != ST_DE_FN)
        return -1;
    ST_forrange(0, d->fn.sig.params.count) {
        ST_tyexpr_t *te = d->fn.sig.params.items[i].te;
        if (te && te->is_body)
            return (i32)i;
    }
    return -1;
}

static void ST_exp_collect(ST_arena_t *a, ST_stmts_t *body, ST_strings_t *out);

static void ST_exp_collect_stmt(ST_arena_t *a, ST_stmt_t *s, ST_strings_t *out) {
    if (!s)
        return;
    switch (s->kind) {
        case ST_ST_DECL:
        if (s->decl.name.len && !ST_string_eq_cstr(s->decl.name, "_")) {
            b8 dup = 0;
            ST_forrange(0, out->count) if (ST_string_eq(out->items[i], s->decl.name)) dup = 1;
            if (!dup)
                ST_da_append_arena(a, out, s->decl.name);
        }
        break;
        case ST_ST_MULTI_BIND:
        if (s->multi.declare) {
            ST_forrange(0, s->multi.n_names) {
                ST_string_t n = s->multi.names[i];
                b8 dup = !n.len || ST_string_eq_cstr(n, "_");
                for (u32 k = 0; k < out->count && !dup; k++)
                    if (ST_string_eq(out->items[k], n))
                        dup = 1;
                if (!dup)
                    ST_da_append_arena(a, out, n);
            }
        }
        break;
        case ST_ST_IF:
        ST_exp_collect(a, &s->if_.then_body, out);
        ST_exp_collect_stmt(a, s->if_.else_stmt, out);
        break;
        case ST_ST_SWITCH:
        ST_forrange(0, s->switch_.cases.count) {
            ST_case_t *c = &s->switch_.cases.items[i];
            for (u32 k = 0; k < c->values.count; k++) {
                ST_expr_t *v = c->values.items[k];
                if (v && v->kind == ST_EX_CALL) {
                    for (u32 j = 0; j < v->call.args.count; j++) {
                        ST_expr_t *av = v->call.args.items[j].value;
                        if (av && av->kind == ST_EX_IDENT && !ST_string_eq_cstr(av->name, "_")) {
                            b8 dup = 0;
                            for (u32 q = 0; q < out->count; q++)
                                if (ST_string_eq(out->items[q], av->name))
                                    dup = 1;
                            if (!dup)
                                ST_da_append_arena(a, out, av->name);
                        }
                    }
                }
            }
            ST_exp_collect(a, &c->body, out);
        }
        break;
        case ST_ST_WHILE:
        ST_exp_collect(a, &s->while_.body, out);
        break;
        case ST_ST_FOR_RANGE: {
            b8 dup = 0;
            ST_forrange(0, out->count) if (ST_string_eq(out->items[i], s->for_range.iter)) dup = 1;
            if (!dup)
                ST_da_append_arena(a, out, s->for_range.iter);
            ST_exp_collect(a, &s->for_range.body, out);
        } break;
        case ST_ST_FOR_ARRAY: {
            ST_string_t ns[2] = {s->for_array.iter, s->for_array.spec_iter};
            for (u32 k = 0; k < 2; k++) {
                if (!ns[k].len)
                    continue;
                b8 dup = 0;
                ST_forrange(0, out->count) if (ST_string_eq(out->items[i], ns[k])) dup = 1;
                if (!dup)
                    ST_da_append_arena(a, out, ns[k]);
            }
            ST_exp_collect(a, &s->for_array.body, out);
        } break;
        case ST_ST_BLOCK:
        case ST_ST_EXPANSION:
        case ST_ST_SPLICE:
        ST_exp_collect(a, &s->block, out);
        break;
        case ST_ST_DEFER:
        ST_exp_collect_stmt(a, s->defer_stmt, out);
        break;
        default:
        break;
    }
}

static void ST_exp_collect(ST_arena_t *a, ST_stmts_t *body, ST_strings_t *out) {
    ST_forrange(0, body->count) ST_exp_collect_stmt(a, body->items[i], out);
}

typedef struct {
    ST_sema_t *se;
    ST_stmt_t *for_s;
    ST_stmts_t user_body;
    ST_string_t body_name;
    ST_string_t names[2];
    u32 n_names;
    b8 ref_last;
    b8 failed;
    u32 n_splices;
} ST_exp_splice_t;

static void ST_exp_splice_stmts(ST_exp_splice_t *x, ST_stmts_t *body);

static void ST_exp_splice_stmt(ST_exp_splice_t *x, ST_stmt_t *s) {
    if (!s)
        return;
    ST_sema_t *se = x->se;
    switch (s->kind) {
        case ST_ST_EXPR: {
            ST_expr_t *e = s->expr;
            if (!e || e->kind != ST_EX_CALL || e->call.callee->kind != ST_EX_IDENT ||
                !ST_string_eq(e->call.callee->name, x->body_name))
                break;
            ST_stmts_t nb = {0};
            for (u32 k = 0; k < x->n_names; k++) {
                if (k >= e->call.args.count) {
                    ST_diag_error(&se->diag, x->for_s->line, x->for_s->col,
                                  "this 'for' names %u values, but the for_expansion only passes "
                                  "%u to body(..)",
                                  x->n_names, e->call.args.count);
                    x->failed = 1;
                    return;
                }
                if (ST_string_eq_cstr(x->names[k], "_"))
                    continue;
                ST_expr_t *init = e->call.args.items[k].value;
                if (x->ref_last && k == x->n_names - 1) {
                    ST_expr_t *u = ST_expr_new(se->arena, ST_EX_UNARY, init->line, init->col);
                    u->unary.op = ST_cstr_to_str("&");
                    u->unary.operand = init;
                    init = u;
                }
                ST_stmt_t *d = ST_stmt_new(se->arena, ST_ST_DECL, x->for_s->line, x->for_s->col);
                d->decl.name = x->names[k];
                d->decl.init = init;
                ST_da_append_arena(se->arena, &nb, d);
            }
            ST_stmts_t ub = ST_clone_body(se->arena, &x->user_body);
            ST_forrange(0, ub.count) ST_da_append_arena(se->arena, &nb, ub.items[i]);
            u32 line = s->line, col = s->col;
            s->kind = ST_ST_SPLICE;
            s->line = line;
            s->col = col;
            s->block = nb;
            x->n_splices++;
        } break;
        case ST_ST_IF:
        ST_exp_splice_stmts(x, &s->if_.then_body);
        ST_exp_splice_stmt(x, s->if_.else_stmt);
        break;
        case ST_ST_SWITCH:
        ST_forrange(0, s->switch_.cases.count) ST_exp_splice_stmts(x, &s->switch_.cases.items[i].body);
        break;
        case ST_ST_WHILE:
        ST_exp_splice_stmts(x, &s->while_.body);
        break;
        case ST_ST_FOR_RANGE:
        ST_exp_splice_stmts(x, &s->for_range.body);
        break;
        case ST_ST_FOR_ARRAY:
        ST_exp_splice_stmts(x, &s->for_array.body);
        break;
        case ST_ST_BLOCK:
        ST_exp_splice_stmts(x, &s->block);
        break;
        default:
        break;
    }
}

static void ST_exp_splice_stmts(ST_exp_splice_t *x, ST_stmts_t *body) {
    ST_forrange(0, body->count) ST_exp_splice_stmt(x, body->items[i]);
}

static b8 ST_try_expand_for(ST_sema_t *se, ST_stmt_t *s, ST_ty_t *tt) {
    ST_expr_t *target = s->for_array.target;
    ST_decl_t *tm = NULL;
    ST_ht_t bindings;
    b8 take_addr = 0;

    ST_forrange(0, se->expansions.count) {
        ST_decl_t *cand = se->expansions.items[i];
        if (ST_decl_body_param(cand) != 1 || cand->fn.sig.params.count != 2)
            continue;
        ST_tyexpr_t *pte = cand->fn.sig.params.items[0].te;
        if (!pte)
            continue;
        ST_ty_t *at = tt;
        b8 addr = 0;
        if (pte->kind == ST_TE_PTR && tt->kind != ST_TY_PTR) {
            ST_complete_ty(se, tt);
            at = ST_ty_ptr(&se->tys, tt);
            addr = 1;
        }
        ST_ht_t b;
        ST_ht_init(se->arena, &b, 8);
        ST_ht_t *save_b = se->generic_bindings;
        b8 save_stamp = se->stamp_tyexprs;
        ST_ty_t *pty = NULL;
        ST_tyexpr_t *pc = ST_clone_tyexpr(se->arena, pte);
        ST_unify_tyexpr(se, pc, at, &b, target->line, target->col);
        se->generic_bindings = &b;
        se->stamp_tyexprs = 0;
        pty = ST_resolve_tyexpr(se, pc);
        se->generic_bindings = save_b;
        se->stamp_tyexprs = save_stamp;
        if (!pty || !(pty == at || ST_ty_equal(pty, at)))
            continue;
        b8 all_bound = 1;
        ST_forrange(0, cand->fn.sig.generics.count) {
            ST_string_t g = cand->fn.sig.generics.items[i];
            if (ST_string_eq_cstr(g, "#body"))
                continue;
            ST_ht_generic_t k = {.tag = g.data, .size = g.len};
            if (!ST_ht_get(&b, k).tag)
                all_bound = 0;
        }
        if (!all_bound)
            continue;
        tm = cand;
        bindings = b;
        take_addr = addr;
        break;
    }
    if (!tm)
        return 0;

    u32 id = se->n_expansions++;
    ST_string_t subj = tm->fn.sig.params.items[0].name;
    ST_string_t body_name = tm->fn.sig.params.items[1].name;

    ST_strings_t names = {0};
    ST_da_append_arena(se->arena, &names, subj);
    ST_exp_collect(se->arena, &tm->fn.body, &names);

    ST_ht_t ren;
    ST_ht_init(se->arena, &ren, 16);
    ST_forrange(0, names.count) {
        ST_string_t n = names.items[i];
        char buf[256];
        int len = snprintf(buf, sizeof(buf), ST_sv_fmt "$fe%u", ST_sv_args(n), id);
        u8 *nb = ST_arena_push(se->arena, (u32)len);
        memcpy(nb, buf, (u32)len);
        ST_ht_generic_t *hk = ST_arena_push(se->arena, sizeof(*hk));
        hk->tag = n.data;
        hk->size = n.len;
        ST_ht_set(&ren, hk, (ST_ht_generic_t){.tag = nb, .size = (u32)len});
    }

    ST_clone_ren = &ren;
    ST_stmts_t exp_body = ST_clone_body(se->arena, &tm->fn.body);
    ST_string_t subj_new = ST_ren_name(subj);
    ST_clone_ren = NULL;

    ST_exp_splice_t x = {0};
    x.se = se;
    x.for_s = s;
    x.user_body = s->for_array.body;
    x.body_name = body_name;
    if (s->for_array.spec_iter.len) {
        x.names[0] = s->for_array.spec_iter;
        x.names[1] = s->for_array.iter;
        x.n_names = 2;
    } else {
        x.names[0] = s->for_array.iter;
        x.n_names = 1;
    }
    x.ref_last = s->for_array.ref_iter;
    ST_exp_splice_stmts(&x, &exp_body);
    if (x.failed)
        return 1;

    ST_expr_t *init = ST_clone_expr(se->arena, target);
    if (take_addr) {
        ST_expr_t *u = ST_expr_new(se->arena, ST_EX_UNARY, init->line, init->col);
        u->unary.op = ST_cstr_to_str("&");
        u->unary.operand = init;
        init = u;
    }
    ST_stmt_t *subj_decl = ST_stmt_new(se->arena, ST_ST_DECL, s->line, s->col);
    subj_decl->decl.name = subj_new;
    subj_decl->decl.init = init;

    ST_stmts_t all = {0};
    ST_da_append_arena(se->arena, &all, subj_decl);
    ST_forrange(0, exp_body.count) ST_da_append_arena(se->arena, &all, exp_body.items[i]);
    u32 line = s->line, col = s->col;
    s->kind = ST_ST_EXPANSION;
    s->line = line;
    s->col = col;
    s->block = all;

    ST_exp_ctx_t ctx = {
        .outer_bindings = se->generic_bindings,
        .outer_stamp = se->stamp_tyexprs,
        .user_file = se->diag.file,
        .parent = se->exp_ctx,
    };
    ST_ht_t *pb = ST_arena_push_zeroed(se->arena, sizeof(*pb));
    *pb = bindings;
    se->exp_ctx = &ctx;
    se->generic_bindings = pb;
    se->stamp_tyexprs = 1;
    ST_string_t save_file, save_src;
    ST_diag_switch_file(se, tm->file, &save_file, &save_src);
    ST_scope_push(se);
    ST_prescan_nested_fns(se, &s->block);
    ST_forrange(0, s->block.count) ST_check_stmt(se, s->block.items[i]);
    ST_scope_pop(se);
    ST_diag_restore_file(se, save_file, save_src);
    se->generic_bindings = ctx.outer_bindings;
    se->stamp_tyexprs = ctx.outer_stamp;
    se->exp_ctx = ctx.parent;
    return 1;
}

static void ST_check_splice(ST_sema_t *se, ST_stmt_t *s) {
    ST_exp_ctx_t *ctx = se->exp_ctx;
    ST_ht_t *save_b = se->generic_bindings;
    b8 save_stamp = se->stamp_tyexprs;
    ST_string_t save_file = {0}, save_src = {0};
    if (ctx) {
        se->generic_bindings = ctx->outer_bindings;
        se->stamp_tyexprs = ctx->outer_stamp;
        se->exp_ctx = ctx->parent;
        ST_diag_switch_file(se, ctx->user_file, &save_file, &save_src);
    }
    ST_scope_push(se);
    ST_prescan_nested_fns(se, &s->block);
    ST_forrange(0, s->block.count) ST_check_stmt(se, s->block.items[i]);
    ST_scope_pop(se);
    if (ctx) {
        ST_diag_restore_file(se, save_file, save_src);
        se->generic_bindings = save_b;
        se->stamp_tyexprs = save_stamp;
        se->exp_ctx = ctx;
    }
}

static void ST_check_stmt(ST_sema_t *se, ST_stmt_t *s) {
    if (!s)
        return;
    switch (s->kind) {
        case ST_ST_EXPR:
        if (s->expr && s->expr->kind == ST_EX_CALL)
            ST_type_call(se, s->expr);
        else
            ST_type_expr(se, s->expr);
        break;
        case ST_ST_PACK_EXPAND:
        ST_check_pack_expand(se, s);
        break;
        case ST_ST_DECL:
        ST_check_decl_stmt(se, s);
        break;
        case ST_ST_ASSIGN:
        ST_check_assign(se, s);
        break;
        case ST_ST_MULTI_BIND:
        ST_check_multi(se, s);
        break;
        case ST_ST_IF:
        if (s->if_.is_comptime) {
            ST_check_comptime_if(se, s);
            break;
        }
        ST_check_cond(se, s->if_.cond, "'if'");
        ST_check_body(se, &s->if_.then_body);
        ST_check_stmt(se, s->if_.else_stmt);
        break;
        case ST_ST_SWITCH: {
            if (s->switch_.is_comptime) {
                ST_check_comptime_switch(se, s);
                break;
            }
            ST_ty_t *ct = ST_type_expr(se, s->switch_.cond);
            if (ST_prepare_union_switch(se, s, &ct))
                break;
            if (ST_is_kind_access(s->switch_.cond)) {
                ST_forrange(0, s->switch_.cases.count) {
                    ST_case_t *c = &s->switch_.cases.items[i];
                    for (u32 k = 0; k < c->values.count; k++)
                        ST_mark_tag_operand(c->values.items[k]);
                }
            }
            if (ct && ct->kind == ST_TY_TAG_UNION) {
                ST_complete_ty(se, ct);
                u32 n_variants = ct->decl->tag_union.variants.count;
                b8 *covered = ST_arena_push(se->arena, n_variants ? n_variants : 1);
                memset(covered, 0, n_variants ? n_variants : 1);
                b8 has_default = 0;
                ST_forrange(0, s->switch_.cases.count) {
                    ST_case_t *c = &s->switch_.cases.items[i];
                    if (c->values.count == 0) {
                        has_default = 1;
                        ST_check_body(se, &c->body);
                        continue;
                    }
                    if (c->values.count != 1 || c->values.items[0]->kind != ST_EX_IDENT) {
                        ST_diag_error(&se->diag, c->line, c->col,
                                      "expected a single variant name here, e.g. 'case "
                                      "SomeVariant:'");
                        ST_check_body(se, &c->body);
                        continue;
                    }
                    ST_string_t vname = c->values.items[0]->name;
                    b8 found = 0;
                    ST_forrange(0, ct->decl->tag_union.variants.count)
                        if (ST_string_eq(ct->decl->tag_union.variants.items[i].name, vname)) {
                        found = 1;
                        covered[i] = 1;
                        break;
                    }
                    if (!found) {
                        ST_diag_error(&se->diag, c->values.items[0]->line,
                                      c->values.items[0]->col,
                                      "'" ST_sv_fmt "' has no variant '" ST_sv_fmt "'",
                                      ST_sv_args(ST_decl_display_name(ct->decl)),
                                      ST_sv_args(vname));
                        ST_diag_note_in_file(se, ct->decl->file, ct->decl->line, ct->decl->col,
                                             "'" ST_sv_fmt "' is declared here",
                                             ST_sv_args(ST_decl_display_name(ct->decl)));
                    }
                    c->values.items[0]->ty = se->tys.prim[ST_ti64];
                    ST_check_body(se, &c->body);
                }
                if (!has_default) {
                    char missing[256];
                    u32 mlen = 0;
                    u32 n_missing = 0;
                    ST_forrange(0, n_variants) {
                        if (covered[i])
                            continue;
                        ST_string_t vn = ct->decl->tag_union.variants.items[i].name;
                        if (mlen < sizeof(missing))
                            mlen += (u32)snprintf(missing + mlen, sizeof(missing) - mlen,
                                                  "%s'%.*s'", n_missing ? ", " : "", (int)vn.len,
                                                  (const char *)vn.data);
                        n_missing++;
                    }
                    if (!n_missing && ct->is_standin && ct->standin_open && ct->standin_row) {
                        ST_diag_error(&se->diag, s->line, s->col,
                                      "the row of '$" ST_sv_fmt "' is open, so it may have other "
                                      "variants; add a 'default' branch",
                                      ST_sv_args(ct->standin_row->name));
                        ST_diag_note(&se->diag, ct->standin_row->line, ct->standin_row->col,
                                     "'$" ST_sv_fmt "' is declared here",
                                     ST_sv_args(ct->standin_row->name));
                    } else if (n_missing) {
                        ST_diag_error(&se->diag, s->line, s->col,
                                      "switch on '" ST_sv_fmt "' is not exhaustive, missing "
                                      "variant%s %s; add the missing case%s or a 'default' branch",
                                      ST_sv_args(ST_decl_display_name(ct->decl)),
                                      n_missing == 1 ? "" : "s", missing,
                                      n_missing == 1 ? "" : "s");
                        ST_diag_note_in_file(se, ct->decl->file, ct->decl->line, ct->decl->col,
                                             "'" ST_sv_fmt "' is declared here",
                                             ST_sv_args(ST_decl_display_name(ct->decl)));
                    } else
                        s->switch_.exhaustive = 1;
                }
                break;
            }
            ST_sym_t *cond_sym = s->switch_.cond->kind == ST_EX_IDENT
                ? ST_sym_find(se, s->switch_.cond->name)
                : NULL;
            ST_tyexprs_t *constraints = cond_sym ? cond_sym->generic_constraints : NULL;

            ST_forrange(0, s->switch_.cases.count) {
                ST_case_t *c = &s->switch_.cases.items[i];
                for (u32 k = 0; k < c->values.count; k++) {
                    ST_enum_expect_walk(se, c->values.items[k], ct);
                    ST_ty_t *vt = ST_type_expr(se, c->values.items[k]);
                    if (!ct || !vt)
                        continue;
                    if (ST_ty_coerces(se, vt, ct) || ST_ty_coerces(se, ct, vt) ||
                        ST_ty_num_unify(se, ct, vt))
                        continue;
                    if (constraints) {
                        b8 matches_some_constraint = 0;
                        ST_forrange(0, constraints->count) {
                            ST_ty_t *cnt = ST_resolve_tyexpr(se, constraints->items[i]);
                            if (cnt && ST_ty_equal(cnt, vt)) {
                                matches_some_constraint = 1;
                                break;
                            }
                        }
                        if (matches_some_constraint)
                            continue;
                    }
                    ST_diag_error(&se->diag, c->values.items[k]->line, c->values.items[k]->col,
                                  "case of type '%s' cannot match a '%s' switch",
                                  ST_tstr(se, vt), ST_tstr(se, ct));
                }
                ST_check_body(se, &c->body);
            }
            break;
        }
        case ST_ST_WHILE:
        ST_check_cond(se, s->while_.cond, "'while'");
        ST_check_body(se, &s->while_.body);
        break;
        case ST_ST_FOR_RANGE: {
            if (s->for_range.is_comptime) {
                ST_check_comptime_for(se, s);
                break;
            }
            ST_ty_t *lo = ST_type_expr(se, s->for_range.lo);
            ST_ty_t *hi = ST_type_expr(se, s->for_range.hi);
            if (lo && !ST_ty_is_int(lo))
                ST_diag_error(&se->diag, s->for_range.lo->line, s->for_range.lo->col,
                              "range bound must be an integer, got '%s'", ST_tstr(se, lo));
            if (hi && !ST_ty_is_int(hi))
                ST_diag_error(&se->diag, s->for_range.hi->line, s->for_range.hi->col,
                              "range bound must be an integer, got '%s'", ST_tstr(se, hi));
            ST_ty_t *iter = lo && hi ? ST_ty_num_unify(se, lo, hi) : NULL;
            ST_ty_t *decl_ty = iter ? iter : lo;
            if (s->for_range.iter_te) {
                ST_ty_t *annotated = ST_resolve_tyexpr(se, s->for_range.iter_te);
                if (annotated && !ST_ty_is_int(annotated))
                    ST_diag_error(&se->diag, s->for_range.iter_te->line, s->for_range.iter_te->col,
                                  "range iterator must be an integer, got '%s'",
                                  ST_tstr(se, annotated));
                else if (annotated) {
                    if (lo && !ST_ty_coerces(se, lo, annotated))
                        ST_diag_error(&se->diag, s->for_range.iter_te->line,
                                      s->for_range.iter_te->col,
                                      "range start of type '%s' does not fit iterator type '%s'",
                                      ST_tstr(se, lo), ST_tstr(se, annotated));
                    if (hi && !ST_ty_coerces(se, hi, annotated))
                        ST_diag_error(&se->diag, s->for_range.iter_te->line,
                                      s->for_range.iter_te->col,
                                      "range end of type '%s' does not fit iterator type '%s'",
                                      ST_tstr(se, hi), ST_tstr(se, annotated));
                    decl_ty = annotated;
                }
            }
            ST_scope_push(se);
            ST_declare_local(se, s->for_range.iter, ST_ty_defaulted(se, decl_ty), s->line, s->col);
            ST_prescan_nested_fns(se, &s->for_range.body);
            ST_forrange(0, s->for_range.body.count) ST_check_stmt(se, s->for_range.body.items[i]);
            ST_scope_pop(se);
            break;
        }
        case ST_ST_FOR_ARRAY: {
            b8 targets_pack = se->has_pack && s->for_array.target->kind == ST_EX_IDENT &&
                ST_string_eq(s->for_array.target->name, se->cur_pack_name);
            b8 targets_fields = s->for_array.target->kind == ST_EX_FIELDS;
            if (targets_pack) {
                ST_diag_error(&se->diag, s->for_array.target->line, s->for_array.target->col,
                              "cannot iterate the pack '" ST_sv_fmt "' with 'for'; process it "
                              "recursively instead: take the first element and recurse on the "
                              "rest, e.g. 'fn f(first: $T, rest: $U...) { ...; f(...rest); }' "
                              "with a 'fn f() {}' base case",
                              ST_sv_args(s->for_array.target->name));
                break;
            }
            if ((targets_pack || targets_fields || s->for_array.is_comptime) &&
                s->for_array.ref_iter) {
                ST_diag_error(&se->diag, s->for_array.target->line, s->for_array.target->col,
                              "'for &name : ...' is not supported for compile-time iteration");
                break;
            }
            if (s->for_array.is_comptime || targets_fields) {
                if (targets_fields)
                    ST_check_comptime_for_fields(se, s);
                else
                    ST_check_comptime_for_array(se, s);
                break;
            }
            ST_ty_t *tt = ST_type_expr(se, s->for_array.target);
            ST_ty_t *iter = NULL;
            if (tt && tt->kind != ST_TY_ARRAY && tt->kind != ST_TY_DYN_ARRAY &&
                tt->kind != ST_TY_SLICE && tt->kind != ST_TY_STRING) {
                if (s->for_array.deref_iter) {
                    ST_diag_error(&se->diag, s->for_array.target->line, s->for_array.target->col,
                                  "'for *name : ...' is not supported with a for_expansion");
                    break;
                }
                if (ST_try_expand_for(se, s, tt))
                    break;
            }
            if (tt) {
                if (tt->kind == ST_TY_ARRAY || tt->kind == ST_TY_DYN_ARRAY ||
                    tt->kind == ST_TY_SLICE)
                    iter = tt->inner;
                else if (tt->kind == ST_TY_STRING)
                    iter = se->tys.prim[ST_tchar];
                else
                    ST_diag_error(&se->diag, s->for_array.target->line, s->for_array.target->col,
                                  "cannot iterate a value of type '%s'; define a matching "
                                  "'fn for_expansion(x: ..., body: #body)' to make it iterable",
                                  ST_tstr(se, tt));
                if (iter && s->for_array.ref_iter) {
                    if (tt->kind == ST_TY_STRING) {
                        ST_diag_error(&se->diag, s->for_array.target->line,
                                      s->for_array.target->col,
                                      "'for &name : ...' cannot iterate a string by reference");
                        iter = NULL;
                    } else {
                        ST_complete_ty(se, iter);
                        iter = ST_ty_ptr(&se->tys, iter);
                    }
                }
                if (iter && s->for_array.deref_iter) {
                    if (iter->kind != ST_TY_PTR) {
                        ST_diag_error(&se->diag, s->for_array.target->line,
                                      s->for_array.target->col,
                                      "'for *name : ...' needs a slice/array of pointers, "
                                      "not '%s'",
                                      ST_tstr(se, iter));
                        iter = NULL;
                    } else {
                        iter = iter->inner;
                    }
                }
            }
            ST_scope_push(se);
            ST_declare_local(se, s->for_array.iter, iter, s->line, s->col);
            if (s->for_array.spec_iter.len)
                ST_declare_local(se, s->for_array.spec_iter, se->tys.prim[ST_ti64], s->line, s->col);
            ST_prescan_nested_fns(se, &s->for_array.body);
            ST_forrange(0, s->for_array.body.count) ST_check_stmt(se, s->for_array.body.items[i]);
            ST_scope_pop(se);
            break;
        }
        case ST_ST_RETURN:
        ST_check_return(se, s);
        break;
        case ST_ST_BLOCK:
        case ST_ST_EXPANSION:
        ST_check_body(se, &s->block);
        break;
        case ST_ST_SPLICE:
        ST_check_splice(se, s);
        break;
        case ST_ST_DEFER:
        ST_check_stmt(se, s->defer_stmt);
        break;
        case ST_ST_BREAK:
        case ST_ST_CONTINUE:
        break;
        case ST_ST_LABEL:
        break;
        case ST_ST_GODOWN:
        if (!ST_sym_find_in(se->labels, s->label))
            ST_diag_error(&se->diag, s->line, s->col, "goto to unknown label '" ST_sv_fmt "'",
                          ST_sv_args(s->label));
        break;
        case ST_ST_ASM:
        break;
        case ST_ST_COMPTIME_BLOCK:
        ST_check_comptime_block(se, s);
        break;
        case ST_ST_NESTED_FN:
        ST_declare_nested_fn_sym(se, s->nested_fn);
        break;
        case ST_ST_COUNT:
        ST_assert(0);
        break;
    }
}

static void ST_collect_labels(ST_sema_t *se, ST_ht_t *labels, ST_stmts_t *body) {
    ST_forrange(0, body->count) {
        ST_stmt_t *s = body->items[i];
        if (!s)
            continue;
        switch (s->kind) {
            case ST_ST_LABEL: {
                ST_sym_t *prev = ST_sym_find_in(labels, s->label);
                if (prev) {
                    ST_diag_error(&se->diag, s->line, s->col, "duplicate label '" ST_sv_fmt "'",
                                  ST_sv_args(s->label));
                    ST_diag_note(&se->diag, prev->line, prev->col, "previous label is here");
                    break;
                }
                ST_sym_insert(se, labels,
                              ST_sym_new(se, ST_SYM_VAR, s->label, NULL, NULL, s->line, s->col));
                break;
            }
            case ST_ST_IF:
            ST_collect_labels(se, labels, &s->if_.then_body);
            if (s->if_.else_stmt) {
                ST_stmts_t one = {.items = &s->if_.else_stmt, .count = 1};
                ST_collect_labels(se, labels, &one);
            }
            break;
            case ST_ST_SWITCH:
            for (u32 k = 0; k < s->switch_.cases.count; k++)
                ST_collect_labels(se, labels, &s->switch_.cases.items[k].body);
            break;
            case ST_ST_WHILE:
            ST_collect_labels(se, labels, &s->while_.body);
            break;
            case ST_ST_FOR_RANGE:
            ST_collect_labels(se, labels, &s->for_range.body);
            break;
            case ST_ST_FOR_ARRAY:
            ST_collect_labels(se, labels, &s->for_array.body);
            break;
            case ST_ST_BLOCK:
            case ST_ST_EXPANSION:
            case ST_ST_SPLICE:
            ST_collect_labels(se, labels, &s->block);
            break;
            case ST_ST_DEFER: {
                ST_stmts_t one = {.items = &s->defer_stmt, .count = 1};
                ST_collect_labels(se, labels, &one);
                break;
            }
            case ST_ST_COMPTIME_BLOCK:
            case ST_ST_EXPR:
            case ST_ST_PACK_EXPAND:
            case ST_ST_DECL:
            case ST_ST_ASSIGN:
            case ST_ST_MULTI_BIND:
            case ST_ST_RETURN:
            case ST_ST_BREAK:
            case ST_ST_CONTINUE:
            case ST_ST_GODOWN:
            case ST_ST_ASM:
            case ST_ST_NESTED_FN:
            break;
            case ST_ST_COUNT:
            ST_assert(0);
            break;
        }
    }
}

static void ST_check_infinite_goto_loops(ST_sema_t *se, ST_stmts_t *body) {
    typedef struct {
        ST_string_t name;
        b8 branch_seen;
    } ST_label_track_t;
#define ST_MAX_TRACKED_LABELS 32
    ST_label_track_t tracked[ST_MAX_TRACKED_LABELS];
    u32 n_tracked = 0;

    ST_forrange(0, body->count) {
        ST_stmt_t *s = body->items[i];
        if (!s)
            continue;

        switch (s->kind) {
            case ST_ST_LABEL:
            if (n_tracked < ST_MAX_TRACKED_LABELS) {
                tracked[n_tracked].name = s->label;
                tracked[n_tracked].branch_seen = 0;
                n_tracked++;
            }
            break;

            case ST_ST_GODOWN:
            for (u32 k = 0; k < n_tracked; k++) {
                if (ST_string_eq(tracked[k].name, s->label) && !tracked[k].branch_seen)
                    ST_diag_error(&se->diag, s->line, s->col,
                                  "'goto " ST_sv_fmt "' loops back with no conditional "
                                  "branch anywhere in between - this can never exit, "
                                  "it's an infinite loop. Wrap it in an 'if'/'while' or "
                                  "add a 'break'/'return' path.",
                                  ST_sv_args(s->label));
            }
            break;

            case ST_ST_IF:
            case ST_ST_WHILE:
            case ST_ST_SWITCH:
            case ST_ST_FOR_RANGE:
            case ST_ST_FOR_ARRAY:
            case ST_ST_RETURN:
            case ST_ST_BREAK:
            case ST_ST_CONTINUE:
            for (u32 k = 0; k < n_tracked; k++)
                tracked[k].branch_seen = 1;
            break;

            default:
            break;
        }

        switch (s->kind) {
            case ST_ST_IF:
            ST_check_infinite_goto_loops(se, &s->if_.then_body);
            if (s->if_.else_stmt) {
                ST_stmts_t one = {.items = &s->if_.else_stmt, .count = 1};
                ST_check_infinite_goto_loops(se, &one);
            }
            break;
            case ST_ST_SWITCH:
            for (u32 k = 0; k < s->switch_.cases.count; k++)
                ST_check_infinite_goto_loops(se, &s->switch_.cases.items[k].body);
            break;
            case ST_ST_WHILE:
            ST_check_infinite_goto_loops(se, &s->while_.body);
            break;
            case ST_ST_FOR_RANGE:
            ST_check_infinite_goto_loops(se, &s->for_range.body);
            break;
            case ST_ST_FOR_ARRAY:
            ST_check_infinite_goto_loops(se, &s->for_array.body);
            break;
            case ST_ST_BLOCK:
            case ST_ST_EXPANSION:
            case ST_ST_SPLICE:
            ST_check_infinite_goto_loops(se, &s->block);
            break;
            case ST_ST_DEFER: {
                ST_stmts_t one = {.items = &s->defer_stmt, .count = 1};
                ST_check_infinite_goto_loops(se, &one);
                break;
            }
            default:
            break;
        }
    }
#undef ST_MAX_TRACKED_LABELS
}

static ST_sym_kind_t ST_decl_sym_kind(ST_decl_t *d) {
    switch (d->kind) {
        case ST_DE_STRUCT:
        case ST_DE_ENUM:
        case ST_DE_TAG_UNION:
        case ST_DE_TYPE_ALIAS:
        return ST_SYM_TYPE;
        case ST_DE_FN:
        case ST_DE_EXTERN_FN:
        return ST_SYM_FN;
        case ST_DE_CONST:
        return ST_SYM_CONST;
        case ST_DE_EXTERN_VAR:
        return ST_SYM_EXTERN_VAR;
        case ST_DE_GLOBAL:
        return ST_SYM_GLOBAL;
        case ST_DE_IMPORT:
        return ST_SYM_MODULE;
        case ST_DE_TRAIT:
        return ST_SYM_TYPE;
        case ST_DE_COUNT:
        ST_assert(0);
        break;
    }
    return ST_SYM_VAR;
}

static void ST_sema_collect(ST_sema_t *se, ST_program_t *prog) {
    ST_propagate_struct_generics(se->arena, &prog->decls);
    ST_forrange(0, prog->decls.count) {
        ST_decl_t *d = prog->decls.items[i];
        if (!d)
            continue;
        ST_string_t save_diag_file, save_diag_src;
        ST_diag_switch_file(se, d->file, &save_diag_file, &save_diag_src);
        ST_strings_t *decl_generics = ST_decl_generics(d);
        b8 is_generic_struct = decl_generics && decl_generics->count;
        b8 is_generic_fn = d->kind == ST_DE_FN && d->fn.sig.generics.count;

        if (is_generic_struct || is_generic_fn) {
            ST_sym_t *prev = ST_sym_find_in(&se->templates, d->name);
            // Generic structs still only ever get one slot (no struct
            // overloading). A generic 'fn' template only conflicts with a
            // *non-fn* template under the same name (e.g. a generic struct);
            // multiple generic 'fn' templates sharing a name are legitimate
            // arity-based overloads.
            if (prev && (is_generic_struct || prev->kind != ST_SYM_FN)) {
                ST_diag_error(&se->diag, d->line, d->col, "redefinition of '" ST_sv_fmt "'",
                              ST_sv_args(d->name));
                ST_diag_note_in_file(se, ST_sym_file(prev), prev->line, prev->col,
                                     "previous definition is here");
                ST_diag_restore_file(se, save_diag_file, save_diag_src);
                continue;
            }
            ST_sym_t *tsym = ST_sym_new(se, is_generic_fn ? ST_SYM_FN : ST_SYM_TYPE,
                                        d->name, d, NULL, d->line, d->col);
            // se->templates only ever keeps the *first* template registered
            // under a name (it's used as an existence/kind check elsewhere,
            // e.g. "is there a generic thing called X"); the full candidate
            // set for a generic fn name lives in se->overloads instead.
            if (!prev)
                ST_sym_insert(se, &se->templates, tsym);
            if (is_generic_fn) {
                ST_overload_register(se, d->name, tsym);
                if (ST_decl_body_param(d) >= 0)
                    ST_da_append_arena(se->arena, &se->expansions, d);
                ST_diag_restore_file(se, save_diag_file, save_diag_src);
                continue;
            }
        }
        ST_ht_t *tbl = ST_decl_sym_kind(d) == ST_SYM_TYPE ? &se->types : &se->globals;
        ST_sym_t *prev = ST_sym_find_in(tbl, d->name);
        if (prev) {
            b8 prev_proto =
                prev->decl && prev->decl->kind == ST_DE_FN && prev->decl->fn.is_prototype;
            b8 cur_proto = d->kind == ST_DE_FN && d->fn.is_prototype;
            b8 both_fn = prev->decl && prev->decl->kind == ST_DE_FN && d->kind == ST_DE_FN;
            if (both_fn && (prev_proto ^ cur_proto)) {
                if (prev_proto) {
                    prev->decl = d;
                    prev->line = d->line;
                    prev->col = d->col;
                }
                ST_diag_restore_file(se, save_diag_file, save_diag_src);
                continue;
            }
            if (prev->decl && prev->decl->kind == d->kind &&
                (d->kind == ST_DE_EXTERN_FN || d->kind == ST_DE_EXTERN_VAR)) {
                b8 same_shape = 1;
                if (d->kind == ST_DE_EXTERN_FN) {
                    ST_fn_sig_t *a = &prev->decl->extern_fn.sig, *b = &d->extern_fn.sig;
                    same_shape = a->params.count == b->params.count &&
                        a->rets.count == b->rets.count && a->is_variadic == b->is_variadic;
                }
                if (same_shape) {
                    ST_diag_restore_file(se, save_diag_file, save_diag_src);
                    continue;
                }
                ST_diag_error(&se->diag, d->line, d->col,
                              "redeclaration of extern '" ST_sv_fmt
                              "' doesn't match its previous declaration",
                              ST_sv_args(d->name));
                ST_diag_note_in_file(se, ST_sym_file(prev), prev->line, prev->col,
                                     "previous declaration is here");
                ST_diag_restore_file(se, save_diag_file, save_diag_src);
                continue;
            }
            b8 both_global = prev->decl && prev->decl->kind == ST_DE_GLOBAL &&
                            d->kind == ST_DE_GLOBAL;
            b8 both_plain_fn = both_fn && !prev_proto && !cur_proto &&
                               !prev->decl->fn.sig.generics.count && !d->fn.sig.generics.count;
            if (both_plain_fn || both_global) {
                // 'd->name' is also the literal symbol name the backend emits, so a
                // second (third, ...) decl sharing it needs a unique name of its own
                // or codegen would emit two definitions of the same symbol. The
                // *source* name (what callers/where-clauses actually write) stays
                // the overload-table key; only the decl's own emitted name changes.
                ST_string_t source_name = d->name;
                ST_syms_t *existing_list = ST_overload_find(se, source_name);
                u32 ovl_idx = existing_list ? existing_list->count : 1;
                char buf[300];
                int n = snprintf(buf, sizeof(buf), ST_sv_fmt "$ovl%u", ST_sv_args(source_name),
                                 ovl_idx);
                u8 *nb = ST_arena_push(se->arena, (u32)n);
                memcpy(nb, buf, (u32)n);
                d->name = (ST_string_t){.data = nb, .len = (u32)n};

                ST_sym_t *sym =
                    ST_sym_new(se, ST_decl_sym_kind(d), d->name, d, NULL, d->line, d->col);
                d->sema_sym = sym;
                ST_overload_register(se, source_name, sym);
                ST_diag_restore_file(se, save_diag_file, save_diag_src);
                continue;
            }
            ST_diag_error(&se->diag, d->line, d->col, "redefinition of '" ST_sv_fmt "'",
                          ST_sv_args(d->name));
            ST_diag_note_in_file(se, ST_sym_file(prev), prev->line, prev->col,
                                 "previous definition is here");
            ST_diag_restore_file(se, save_diag_file, save_diag_src);
            continue;
        }
        {
            ST_sym_t *sym =
                ST_sym_new(se, ST_decl_sym_kind(d), d->name, d, NULL, d->line, d->col);
            d->sema_sym = sym;
            ST_sym_insert(se, tbl, sym);
            ST_overload_register(se, d->name, sym);
        }
        ST_diag_restore_file(se, save_diag_file, save_diag_src);
    }
}

static void ST_check_dup_fields(ST_sema_t *se, ST_decl_t *d) {
    ST_forrange(0, d->struct_.fields.count) {
        ST_field_spec_t *f = &d->struct_.fields.items[i];
        for (u32 k = 0; k < i; k++)
            if (ST_string_eq(d->struct_.fields.items[k].name, f->name) && f->name.len) {
            ST_diag_error(&se->diag, f->line, f->col,
                          "duplicate field '" ST_sv_fmt "' in struct '" ST_sv_fmt "'",
                          ST_sv_args(f->name), ST_sv_args(d->name));
            ST_diag_note(&se->diag, d->struct_.fields.items[k].line,
                         d->struct_.fields.items[k].col, "previous field is here");
            break;
        }
    }
}

static void ST_build_fn_ty(ST_sema_t *se, ST_sym_t *sym, ST_fn_sig_t *sig) {
    ST_ty_t *t = ST_ty_fn_new(&se->tys);
    t->is_variadic = sig->is_variadic;
    t->has_any_pack = sig->has_any_pack;
    t->is_noreturn = sig->is_noreturn;
    ST_forrange(0, sig->params.count) {
        ST_param_t *p = &sig->params.items[i];
        ST_ty_t *pt = p->te ? ST_resolve_tyexpr(se, p->te) : NULL;
        if (!pt && p->def)
            pt = ST_ty_defaulted(se, ST_type_expr(se, p->def));
        else if (p->def) {
            ST_ty_t *dt = ST_type_expr(se, p->def);
            if (ST_ty_is_any(se, pt))
                ST_diag_error(&se->diag, p->line, p->col,
                              "a default value for the 'any' parameter '" ST_sv_fmt
                              "' isn't supported yet",
                              ST_sv_args(p->name));
            else if (pt && dt && !ST_ty_coerces(se, dt, pt))
                ST_diag_error(&se->diag, p->line, p->col,
                              "default for '" ST_sv_fmt "' expects '%s', got '%s'",
                              ST_sv_args(p->name), ST_tstr(se, pt), ST_tstr(se, dt));
            else if (pt && dt && pt->is_erased_witness) {
                ST_pending_default_erase_t pe = {.slot = &p->def, .ty = pt};
                ST_da_append_arena(se->arena, &ST_pending_default_erases, pe);
            }
        }
        ST_da_append_arena(se->arena, &t->params, pt);
    }
    ST_forrange(0, sig->rets.count) {
        ST_ty_t *rt = ST_resolve_tyexpr(se, sig->rets.items[i]);
        if (rt && rt->kind == ST_TY_VOID)
            continue;
        ST_da_append_arena(se->arena, &t->rets, rt);
    }
    sym->t = t;
}

static void ST_sema_enum_values(ST_sema_t *se, ST_decl_t *d) {
    ST_variant_specs_t *vs = &d->enum_.variants;
    if (d->enum_.is_flag) {
        i64 base = 1;
        if (vs->count && vs->items[0].value) {
            if (!ST_const_eval(se, vs->items[0].value, &base)) {
                ST_diag_error(&se->diag, vs->items[0].line, vs->items[0].col,
                              "value for enum_flag variant '" ST_sv_fmt
                              "' must be a compile-time constant",
                              ST_sv_args(vs->items[0].name));
                base = 1;
            }
        }
        ST_forrange(0, vs->count) {
            ST_variant_spec_t *v = &vs->items[i];
            if (i != 0 && v->value) {
                ST_diag_error(&se->diag, v->line, v->col,
                              "'" ST_sv_fmt "' cannot have an explicit value: only the "
                              "first variant of an enum_flag may be assigned",
                              ST_sv_args(v->name));
            }
            v->computed = i == 0 ? base : (base << i);
            v->has_computed = 1;
        }
        return;
    }
    i64 next = 0;
    ST_forrange(0, vs->count) {
        ST_variant_spec_t *v = &vs->items[i];
        if (v->value) {
            if (!ST_const_eval(se, v->value, &next)) {
                ST_diag_error(&se->diag, v->line, v->col,
                              "value for enum variant '" ST_sv_fmt
                              "' must be a compile-time constant",
                              ST_sv_args(v->name));
                next = i == 0 ? 0 : vs->items[i - 1].computed + 1;
            }
        }
        v->computed = next;
        v->has_computed = 1;
        next++;
        for (u32 k = 0; k < i; k++)
            if (vs->items[k].computed == v->computed) {
            ST_diag_error(&se->diag, v->line, v->col,
                          "enum variant '" ST_sv_fmt "' has the same value as '" ST_sv_fmt "'",
                          ST_sv_args(v->name), ST_sv_args(vs->items[k].name));
            break;
        }
    }
}

static void ST_sema_wrap_void_main(ST_sema_t *se, ST_program_t *prog) {
    ST_decl_t *user = NULL;
    ST_forrange(0, prog->decls.count) {
        ST_decl_t *d = prog->decls.items[i];
        if (d && d->kind == ST_DE_FN && !d->fn.sig.is_comptime &&
            !d->fn.is_prototype && ST_string_eq_cstr(d->name, "main")) {
                user = d;
                break;
            }
    }

    if (!user || user->fn.sig.rets.count != 0)
        return;

    ST_arena_t *a = se->arena;
    u32 line = user->line;
    u32 col = user->col;
    user->name = ST_cstr_to_str("storth_user_main");
    ST_decl_t *w = ST_decl_new(a, ST_DE_FN, line, col);
    w->name = ST_cstr_to_str("main");
    w->file = user->file;
    w->is_pub = 1;
    w->fn.sig.params = user->fn.sig.params;
    w->fn.sig.has_ret_ann = 1;
    ST_tyexpr_t *i32_te = ST_tyexpr_new(a, ST_TE_NAME, line, col);
    i32_te->name = ST_cstr_to_str("i32");
    ST_da_append_arena(a, &w->fn.sig.rets, i32_te);

    ST_expr_t *callee = ST_expr_new(a, ST_EX_IDENT, line, col);
    callee->name = user->name;
    ST_expr_t *call = ST_expr_new(a, ST_EX_CALL, line, col);
    call->call.callee = callee;
    ST_forrange(0, user->fn.sig.params.count) {
        ST_expr_t *arg_expr = ST_expr_new(a, ST_EX_IDENT, line, col);
        arg_expr->name = user->fn.sig.params.items[i].name;
        ST_arg_t arg = { .value = arg_expr };
        ST_da_append_arena(a, &call->call.args, arg);
    }
    ST_stmt_t *call_stmt = ST_stmt_new(a, ST_ST_EXPR, line, col);
    call_stmt->expr = call;

    ST_expr_t *zero = ST_expr_new(a, ST_EX_INT, line, col);
    zero->ival = 0;
    ST_stmt_t *ret = ST_stmt_new(a, ST_ST_RETURN, line, col);
    ST_da_append_arena(a, &ret->ret.values, zero);
    ST_da_append_arena(a, &w->fn.body, call_stmt);
    ST_da_append_arena(a, &w->fn.body, ret);
    ST_da_append_arena(a, &prog->decls, w);
}

static void ST_sema_types(ST_sema_t *se, ST_program_t *prog) {
    ST_forrange(0, prog->decls.count) {
        ST_decl_t *d = prog->decls.items[i];
        if (!d)
            continue;
        ST_sym_t *sym = ST_sym_for_decl(se, d);
        if (!sym)
            continue;
        ST_string_t save_diag_file, save_diag_src;
        ST_diag_switch_file(se, d->file, &save_diag_file, &save_diag_src);
        switch (d->kind) {
            case ST_DE_STRUCT:
            ST_check_dup_fields(se, d);
            sym->t = ST_ty_for_decls(&se->tys, d);
            break;
            case ST_DE_ENUM:
            case ST_DE_TAG_UNION:
            sym->t = ST_ty_for_decls(&se->tys, d);
            break;
            case ST_DE_CONST:
            case ST_DE_TYPE_ALIAS:
            case ST_DE_EXTERN_FN:
            case ST_DE_EXTERN_VAR:
            case ST_DE_GLOBAL:
            case ST_DE_FN:
            case ST_DE_IMPORT:
            case ST_DE_TRAIT:
            break;
            case ST_DE_COUNT:
            ST_assert(0);
            break;
        }
        ST_diag_restore_file(se, save_diag_file, save_diag_src);
    }

    for (u32 i = 0; i < prog->decls.count; i++) {
        ST_decl_t *d = prog->decls.items[i];
        if (!d)
            continue;
        ST_sym_t *sym = ST_sym_for_decl(se, d);
        if (!sym)
            continue;
        ST_string_t save_diag_file, save_diag_src;
        ST_diag_switch_file(se, d->file, &save_diag_file, &save_diag_src);
        switch (d->kind) {
            case ST_DE_STRUCT:
            if (d->struct_.generics.count)
                break;
            ST_complete_ty(se, sym->t);
            break;
            case ST_DE_TAG_UNION:
            if (d->tag_union.generics.count)
                break;
            ST_complete_ty(se, sym->t);
            break;
            case ST_DE_ENUM:
            ST_sema_enum_values(se, d);
            break;
            case ST_DE_CONST:
            ST_ty_of_const(se, sym);
            break;
            case ST_DE_EXTERN_VAR:
            sym->t = ST_resolve_tyexpr(se, d->extern_var.te);
            break;
            case ST_DE_EXTERN_FN:
            ST_build_fn_ty(se, sym, &d->extern_fn.sig);
            break;
            case ST_DE_FN:
            ST_build_fn_ty(se, sym, &d->fn.sig);
            break;
            case ST_DE_GLOBAL: {
                ST_ty_t *dt = d->global_.te ? ST_resolve_tyexpr(se, d->global_.te) : NULL;
                if (dt)
                    ST_complete_ty(se, dt);
                ST_ty_t *it = NULL;
                if (d->global_.init) {
                    if (dt && ST_lit_takes_expected(se, d->global_.init, dt)) {
                        it = ST_type_struct_lit(se, d->global_.init, dt);
                        d->global_.init->ty = it;
                    } else {
                        it = ST_type_expr(se, d->global_.init);
                    }
                }
                if (!dt && !it) {
                    ST_diag_error(&se->diag, d->line, d->col,
                                  "'" ST_sv_fmt "' needs a type or an initializer",
                                  ST_sv_args(d->name));
                    break;
                }
                sym->t = dt ? dt : ST_ty_defaulted(se, it);
                if (sym->t && sym->t->kind == ST_TY_VOID)
                    ST_diag_error(&se->diag, d->line, d->col,
                                  "cannot declare '" ST_sv_fmt "' of type 'void'",
                                  ST_sv_args(d->name));
                if (sym->t && d->global_.init && ST_ty_is_any(se, sym->t)) {
                    ST_diag_error(&se->diag, d->global_.init->line, d->global_.init->col,
                                  "a global of type 'any' can't have an initializer yet, "
                                  "declare it and assign inside a function");
                } else if (sym->t && d->global_.init) {
                    if (dt && it && !ST_ty_coerces(se, it, dt))
                        ST_diag_error(&se->diag, d->global_.init->line, d->global_.init->col,
                                      "global '" ST_sv_fmt "' expects '%s', got '%s'",
                                      ST_sv_args(d->name), ST_tstr(se, dt), ST_tstr(se, it));
                    else if (sym->t->kind == ST_TY_STRUCT && d->global_.init->kind == ST_EX_STRUCT_LIT) {
                    } else if (sym->t->kind == ST_TY_STRUCT && ST_const_struct_lit_of(se, d->global_.init)) {
                    } else if (!ST_global_init_is_const(se, sym->t, d->global_.init)) {
                        ST_diag_error(&se->diag, d->global_.init->line, d->global_.init->col,
                                      "initializer for global '" ST_sv_fmt "' must be a "
                                      "compile-time constant",
                                      ST_sv_args(d->name));
                    }
                }
                break;
            }
            case ST_DE_IMPORT:
            case ST_DE_TYPE_ALIAS:
            case ST_DE_TRAIT:
            break;
            case ST_DE_COUNT:
            ST_assert(0);
            break;
        }
        ST_diag_restore_file(se, save_diag_file, save_diag_src);
    }
}

// A nested fn can always call itself directly ('power' calling 'power'),
// regardless of which block it was written in.
static void ST_declare_self_recursive(ST_sema_t *se, ST_decl_t *d) {
    ST_string_t bare = ST_decl_display_name(d);
    if (ST_string_eq(bare, d->name))
        return;
    if (ST_sym_find_in(&se->scope->table, bare))
        return;
    ST_sym_t *gsym = ST_sym_find_in(&se->globals, d->name);
    if (!gsym)
        return;
    ST_sym_insert(se, &se->scope->table,
                  ST_sym_new(se, ST_SYM_FN, bare, d, gsym->t, d->line, d->col));
}

static void ST_declare_block_siblings(ST_sema_t *se, ST_decl_t *d) {
    if (!d->fn.decl_block_id)
        return;
    ST_forrange(0, se->prog->decls.count) {
        ST_decl_t *cand = se->prog->decls.items[i];
        if (!cand || cand->kind != ST_DE_FN || cand == d)
            continue;
        if (cand->fn.decl_block_id != d->fn.decl_block_id)
            continue;
        ST_declare_nested_fn_sym(se, cand);
    }
}

static b8 ST_tyexpr_generics_bound(ST_tyexpr_t *te, ST_ht_t *bindings) {
    if (!te)
        return 1;
    if (te->kind == ST_TE_NAME) {
        if (!te->is_generic_param)
            return 1;
        ST_ht_generic_t k = {.tag = te->name.data, .size = te->name.len};
        return ST_ht_get(bindings, k).tag != NULL;
    }
    if (te->kind == ST_TE_FN) {
        ST_forrange(0, te->fn_params.count)
            if (!ST_tyexpr_generics_bound(te->fn_params.items[i], bindings))
                return 0;
        ST_forrange(0, te->fn_rets.count)
            if (!ST_tyexpr_generics_bound(te->fn_rets.items[i], bindings))
                return 0;
        return 1;
    }
    if (te->kind == ST_TE_GENERIC_INST) {
        ST_forrange(0, te->generic_args.count)
            if (!ST_tyexpr_generics_bound(te->generic_args.items[i], bindings))
                return 0;
        return 1;
    }
    return ST_tyexpr_generics_bound(te->inner, bindings);
}

static b8 ST_global_init_is_const(ST_sema_t *se, ST_ty_t *ty, ST_expr_t *v) {
    if (!ty || !v)
        return 0;
    if (ST_ty_is_float(ty))
        return 1;
    if (ty->kind == ST_TY_STRING)
        return v->kind == ST_EX_STR;
    if (ty->kind == ST_TY_STRUCT)
        return v->kind == ST_EX_STRUCT_LIT;
    if (ty->kind == ST_TY_ARRAY || ty->kind == ST_TY_SLICE) {
        if (v->kind != ST_EX_STRUCT_LIT || v->struct_lit.type_name.len)
            return 0;
        ST_forrange(0, v->struct_lit.inits.count) {
            ST_field_init_t *fi = &v->struct_lit.inits.items[i];
            if (fi->name.len || !ST_global_init_is_const(se, ty->inner, fi->value))
                return 0;
        }
        return 1;
    }
    i64 iv;
    return ST_const_eval(se, v, &iv);
}

static void ST_check_fn_body(ST_sema_t *se, ST_sym_t *sym, ST_decl_t *d) {
    // A lambda with a capture list is only complete once ST_lambda_analyze has run, which
    // happens while its enclosing function is checked. If that never happened (the function
    // is a generic template, or the lambda was rejected) there is nothing valid to check.
    if (d->kind == ST_DE_FN && d->fn.is_lambda && d->fn.caps.count && !d->fn.lambda_done)
        return;
    ST_fn_sig_t *sig = &d->fn.sig;
    ST_ty_t *fnty = sym->t;

    ST_string_t save_diag_file, save_diag_src;
    ST_diag_switch_file(se, d->file, &save_diag_file, &save_diag_src);
    ST_standin_fail_t *inst_fail = NULL;
    if (!se->in_standin && sym->template_name.len)
        inst_fail = ST_standin_failure(se, sym->template_name);
    if (inst_fail) {
        se->diag.supp = inst_fail->locs;
        se->diag.n_supp = inst_fail->n_locs;
    }
    ST_decl_t *save_cur_fn_decl = se->cur_fn_decl;
    se->cur_fn_decl = d;
    b8 save_hit_comp_error = se->hit_comp_error;
    se->hit_comp_error = 0;

    ST_ht_t *save_bindings = se->generic_bindings;
    b8 save_stamp = se->stamp_tyexprs;
    if (sym->generic_bindings) {
        se->generic_bindings = sym->generic_bindings;
        se->stamp_tyexprs = 1;
    } else if (d->fn.is_method || d->fn.self_te) {
        se->stamp_tyexprs = 1;
    }

    ST_ht_t labels;
    ST_ht_init(se->arena, &labels, 8);
    se->labels = &labels;
    if (!d->fn.is_prototype) {
        ST_collect_labels(se, &labels, &d->fn.body);
        ST_check_infinite_goto_loops(se, &d->fn.body);
    }

    b8 save_has_pack = se->has_pack;
    ST_string_t save_pack_name = se->cur_pack_name;
    u32 save_pack_count = se->cur_pack_count;
    b8 save_has_bound_str = se->has_bound_str;
    ST_string_t save_bound_str_param = se->cur_bound_str_param;
    ST_string_t save_bound_str_value = se->cur_bound_str_value;

    se->has_bound_str = d->fn.has_bound_str;
    se->cur_bound_str_param = d->fn.bound_str_param;
    se->cur_bound_str_value = d->fn.bound_str_value;
    if (se->has_bound_str && !d->fn.is_prototype) {
        ST_expr_t lit = {0};
        lit.kind = ST_EX_STR;
        lit.sval = d->fn.bound_str_value;
        lit.line = d->line;
        lit.col = d->col;
        ST_forrange(0, d->fn.body.count)
            ST_ast_substitute_stmt(se, d->fn.body.items[i], d->fn.bound_str_param, &lit);
    }

    se->has_pack = d->fn.had_pack;
    se->cur_pack_name = d->fn.pack_name;
    se->cur_pack_count = d->fn.pack_count;
    if (se->has_pack && !d->fn.is_prototype)
        ST_pack_substitute_body(se, &d->fn.body);

    ST_scope_push(se);
    ST_declare_self_recursive(se, d);
    ST_declare_block_siblings(se, d);
    ST_prescan_nested_fns(se, &d->fn.body);
    ST_forrange(0, sig->params.count) {
        ST_param_t *p = &sig->params.items[i];
        ST_ty_t *pt = fnty && i < fnty->params.count ? fnty->params.items[i] : NULL;
        ST_declare_local(se, p->name, pt, p->line, p->col);
        if (p->te && p->te->is_generic_param && p->te->generic_constraints.count) {
            ST_sym_t *psym = ST_sym_find_in(&se->scope->table, p->name);
            if (psym)
                psym->generic_constraints = &p->te->generic_constraints;
        }
    }

    se->cur_rets = fnty ? &fnty->rets : NULL;
    if (!d->fn.is_prototype)
        ST_forrange(0, d->fn.body.count) {
        if (se->hit_comp_error)
            break;
        ST_check_stmt(se, d->fn.body.items[i]);
    }
    se->cur_rets = NULL;

    ST_scope_pop(se);
    se->labels = NULL;

    se->has_pack = save_has_pack;
    se->cur_pack_name = save_pack_name;
    se->cur_pack_count = save_pack_count;
    se->has_bound_str = save_has_bound_str;
    se->cur_bound_str_param = save_bound_str_param;
    se->cur_bound_str_value = save_bound_str_value;
    se->stamp_tyexprs = save_stamp;
    se->generic_bindings = save_bindings;
    se->cur_fn_decl = save_cur_fn_decl;
    se->hit_comp_error = save_hit_comp_error;
    if (inst_fail) {
        se->diag.supp = NULL;
        se->diag.n_supp = 0;
    }
    ST_diag_restore_file(se, save_diag_file, save_diag_src);
}

static ST_ty_t *ST_make_standin(ST_sema_t *se, ST_decl_t *tmpl, ST_tyexpr_t *g) {
    ST_decl_t *sd = ST_decl_new(se->arena, g->row_is_union ? ST_DE_TAG_UNION : ST_DE_STRUCT,
                                g->line, g->col);
    char buf[128];
    int n = snprintf(buf, sizeof(buf), "row$" ST_sv_fmt "$%u", ST_sv_args(g->name), se->n_standins++);
    u8 *nb = ST_arena_push(se->arena, (u32)n);
    memcpy(nb, buf, (u32)n);
    sd->name = (ST_string_t){.data = nb, .len = (u32)n};
    n = snprintf(buf, sizeof(buf), "$" ST_sv_fmt, ST_sv_args(g->name));
    nb = ST_arena_push(se->arena, (u32)n);
    memcpy(nb, buf, (u32)n);
    sd->display_name = (ST_string_t){.data = nb, .len = (u32)n};
    sd->file = tmpl->file;
    ST_forrange(0, g->row_fields.count) {
        ST_row_field_t *rf = &g->row_fields.items[i];
        if (g->row_is_union) {
            ST_variant_spec_t v = {.name = rf->name, .line = rf->line, .col = rf->col};
            v.payload = rf->te ? ST_clone_tyexpr(se->arena, rf->te) : NULL;
            ST_da_append_arena(se->arena, &sd->tag_union.variants, v);
            continue;
        }
        ST_field_spec_t f = {.name = rf->name, .line = rf->line, .col = rf->col};
        f.te = ST_clone_tyexpr(se->arena, rf->te);
        ST_da_append_arena(se->arena, &sd->struct_.fields, f);
    }
    ST_ty_t *t = ST_ty_for_decls(&se->tys, sd);
    t->is_standin = 1;
    t->standin_open = g->row_open;
    t->standin_row = g;
    return t;
}

static ST_ty_t *ST_make_opaque(ST_sema_t *se, ST_decl_t *tmpl, ST_string_t g) {
    ST_decl_t *sd = ST_decl_new(se->arena, ST_DE_STRUCT, tmpl->line, tmpl->col);
    char buf[128];
    int n = snprintf(buf, sizeof(buf), "opaque$" ST_sv_fmt "$%u", ST_sv_args(g), se->n_standins++);
    u8 *nb = ST_arena_push(se->arena, (u32)n);
    memcpy(nb, buf, (u32)n);
    sd->name = (ST_string_t){.data = nb, .len = (u32)n};
    n = snprintf(buf, sizeof(buf), "$" ST_sv_fmt, ST_sv_args(g));
    nb = ST_arena_push(se->arena, (u32)n);
    memcpy(nb, buf, (u32)n);
    sd->display_name = (ST_string_t){.data = nb, .len = (u32)n};
    sd->file = tmpl->file;
    ST_ty_t *t = ST_ty_for_decls(&se->tys, sd);
    t->is_standin = 1;
    t->standin_open = 1;
    t->standin_row = NULL;
    return t;
}

static ST_ht_t *ST_copy_bindings(ST_sema_t *se, ST_ht_t *src) {
    ST_ht_t *dst = ST_arena_push_zeroed(se->arena, sizeof(*dst));
    ST_ht_init(se->arena, dst, 16);
    for (u32 k = 0; k < src->capacity; k++) {
        ST_ht_generic_t *key = src->slots[k].key;
        ST_ht_generic_t *val = src->slots[k].value;
        if (!key || key == (ST_ht_generic_t *)1 || !val)
            continue;
        ST_ht_set(dst, key, *val);
    }
    return dst;
}

static ST_ht_t *ST_standin_bindings(ST_sema_t *se, ST_decl_t *tmpl, ST_ht_t *base) {
    ST_ht_t *b;
    if (base) {
        b = ST_copy_bindings(se, base);
    } else {
        b = ST_arena_push_zeroed(se->arena, sizeof(*b));
        ST_ht_init(se->arena, b, 16);
    }
    ST_ty_t *made[16];
    ST_string_t made_names[16];
    u32 n_made = 0;
    for (u32 k = 0; k < tmpl->fn.sig.params.count && n_made < 16; k++) {
        ST_tyexpr_t *g = ST_row_param_te(tmpl->fn.sig.params.items[k].te);
        if (!g)
            continue;
        b8 dup = 0;
        for (u32 m = 0; m < n_made; m++)
            if (ST_string_eq(made_names[m], g->name))
                dup = 1;
        if (dup)
            continue;
        ST_ty_t *t = ST_make_standin(se, tmpl, g);
        made[n_made] = t;
        made_names[n_made] = g->name;
        n_made++;
        ST_ht_generic_t *hk = ST_arena_push(se->arena, sizeof(*hk));
        hk->tag = g->name.data;
        hk->size = g->name.len;
        ST_ht_set(b, hk, (ST_ht_generic_t){.tag = t});
    }
    ST_ht_t *save_b = se->generic_bindings;
    se->generic_bindings = b;
    for (u32 m = 0; m < n_made; m++)
        ST_complete_ty(se, made[m]);
    se->generic_bindings = save_b;
    return b;
}

static void ST_run_standin(ST_sema_t *se, ST_decl_t *tmpl, ST_ht_t *bindings, b8 has_pack,
                           u32 n_pack_args, b8 has_bound_str, ST_string_t bound_str_param,
                           ST_string_t bound_str_value) {
    b8 save_flag = se->hit_comp_error;
    ST_diag_t *dg = &se->diag;
    ST_standin_fail_t *fail = ST_standin_failure(se, tmpl->name);
    dg->supp = fail ? fail->locs : NULL;
    dg->n_supp = fail ? fail->n_locs : 0;
    dg->recording = 1;
    dg->n_rec = 0;
    se->in_standin++;
    ST_sym_t *sym = ST_instantiate_fn_ex(se, tmpl, bindings, has_pack, n_pack_args, has_bound_str,
                                         bound_str_param, bound_str_value, tmpl->line, tmpl->col);
    if (sym && sym->decl) {
        sym->decl->fn.has_call_site = 0;
        ST_check_fn_body(se, sym, sym->decl);
    }
    se->in_standin--;
    se->hit_comp_error = save_flag;
    dg->recording = 0;
    dg->supp = NULL;
    dg->n_supp = 0;
    if (!dg->n_rec)
        return;
    if (!fail) {
        fail = ST_arena_push_zeroed(se->arena, sizeof(*fail));
        fail->name = tmpl->name;
        ST_da_append_arena(se->arena, &se->standin_fails, fail);
    }
    for (u32 k = 0; k < dg->n_rec && fail->n_locs < 16; k++)
        fail->locs[fail->n_locs++] = dg->rec[k];
}

static void ST_check_row_standin(ST_sema_t *se, ST_decl_t *tmpl) {
    if (!ST_row_template_pure(tmpl))
        return;
    enum { MAX_GEN = 4, MAX_ALTS = 8, MAX_RUNS = 16 };
    ST_string_t names[MAX_GEN];
    ST_ty_t *alts[MAX_GEN][MAX_ALTS];
    u32 n_alts[MAX_GEN];
    u32 n_gen = 0;
    for (u32 k = 0; k < tmpl->fn.sig.generics.count; k++) {
        ST_string_t g = tmpl->fn.sig.generics.items[k];
        if (ST_generic_is_row_bound(tmpl, g))
            continue;
        if (n_gen == MAX_GEN)
            return;
        names[n_gen] = g;
        n_alts[n_gen] = 0;
        ST_tyexpr_t *use = ST_row_generic_use(tmpl, g);
        if (use && use->generic_constraints.count) {
            b8 positive = 1;
            for (u32 c = 0; c < use->generic_constraints.count; c++)
                if (use->generic_constraints.items[c]->is_negeated_constraint)
                    positive = 0;
            for (u32 c = 0; positive && c < use->generic_constraints.count && n_alts[n_gen] < MAX_ALTS;
                 c++) {
                ST_ty_t *ct = ST_resolve_tyexpr(se, use->generic_constraints.items[c]);
                if (ct)
                    alts[n_gen][n_alts[n_gen]++] = ct;
            }
        }
        if (!n_alts[n_gen])
            alts[n_gen][n_alts[n_gen]++] = ST_make_opaque(se, tmpl, g);
        n_gen++;
    }
    u32 idx[MAX_GEN] = {0};
    for (u32 run = 0; run < MAX_RUNS; run++) {
        ST_ht_t *base = ST_arena_push_zeroed(se->arena, sizeof(*base));
        ST_ht_init(se->arena, base, 16);
        for (u32 k = 0; k < n_gen; k++) {
            ST_ht_generic_t *hk = ST_arena_push(se->arena, sizeof(*hk));
            hk->tag = names[k].data;
            hk->size = names[k].len;
            ST_ht_set(base, hk, (ST_ht_generic_t){.tag = alts[k][idx[k]]});
        }
        ST_ht_t *b = ST_standin_bindings(se, tmpl, base);
        ST_run_standin(se, tmpl, b, 0, 0, 0, (ST_string_t){0}, (ST_string_t){0});
        u32 pos = 0;
        while (pos < n_gen && ++idx[pos] == n_alts[pos])
            idx[pos++] = 0;
        if (pos == n_gen)
            break;
    }
}

static void ST_drain_standins(ST_sema_t *se) {
    while (se->n_pending_done < se->pending_standins.count) {
        ST_pending_standin_t pe = se->pending_standins.items[se->n_pending_done++];
        ST_ht_t *b = ST_standin_bindings(se, pe.tmpl, pe.bindings);
        ST_run_standin(se, pe.tmpl, b, pe.has_pack, pe.n_pack_args, pe.has_bound_str,
                       pe.bound_str_param, pe.bound_str_value);
    }
}

static void ST_sema_check(ST_sema_t *se, ST_program_t *prog) {
    ST_forrange(0, ST_pending_default_erases.count)
        ST_erase_witness(se, ST_pending_default_erases.items[i].slot,
                         ST_pending_default_erases.items[i].ty);
    ST_pending_default_erases.count = 0;
    ST_forrange(0, prog->decls.count) {
        ST_drain_standins(se);
        ST_decl_t *d = prog->decls.items[i];
        if (!d)
            continue;
        if (d->kind == ST_DE_FN && d->fn.sig.generics.count && !d->fn.is_prototype)
            ST_check_row_standin(se, d);
        ST_sym_t *sym = ST_sym_for_decl(se, d);
        if (!sym)
            continue;
        if (d->kind == ST_DE_FN)
            ST_check_fn_body(se, sym, d);
    }
    ST_drain_standins(se);
}

static void ST_default_expr(ST_sema_t *se, ST_expr_t *e);
static void ST_default_exprs(ST_sema_t *se, ST_exprs_t *es) {
    ST_forrange(0, es->count) ST_default_expr(se, es->items[i]);
}

static void ST_default_body(ST_sema_t *se, ST_stmts_t *body);
static void ST_default_stmt(ST_sema_t *se, ST_stmt_t *s) {
    if (!s)
        return;
    switch (s->kind) {
        case ST_ST_EXPR:
        ST_default_expr(se, s->expr);
        break;
        case ST_ST_PACK_EXPAND:
        ST_default_expr(se, s->expr);
        break;
        case ST_ST_DECL:
        ST_default_expr(se, s->decl.init);
        break;
        case ST_ST_ASSIGN:
        ST_default_expr(se, s->assign.lhs);
        ST_default_expr(se, s->assign.rhs);
        break;
        case ST_ST_MULTI_BIND:
        ST_default_exprs(se, &s->multi.values);
        break;
        case ST_ST_IF:
        ST_default_expr(se, s->if_.cond);
        ST_default_body(se, &s->if_.then_body);
        ST_default_stmt(se, s->if_.else_stmt);
        break;
        case ST_ST_SWITCH:
        ST_default_expr(se, s->switch_.cond);
        ST_forrange(0, s->switch_.cases.count) {
            ST_case_t *c = &s->switch_.cases.items[i];
            ST_default_exprs(se, &c->values);
            ST_default_body(se, &c->body);
        }
        break;
        case ST_ST_WHILE:
        ST_default_expr(se, s->while_.cond);
        ST_default_body(se, &s->while_.body);
        break;
        case ST_ST_FOR_RANGE:
        ST_default_expr(se, s->for_range.lo);
        ST_default_expr(se, s->for_range.hi);
        ST_default_body(se, &s->for_range.body);
        break;
        case ST_ST_FOR_ARRAY:
        ST_default_expr(se, s->for_array.target);
        ST_default_body(se, &s->for_array.body);
        break;
        case ST_ST_RETURN:
        ST_default_exprs(se, &s->ret.values);
        break;
        case ST_ST_BLOCK:
        case ST_ST_EXPANSION:
        case ST_ST_SPLICE:
        ST_default_body(se, &s->block);
        break;
        case ST_ST_COMPTIME_BLOCK:
        ST_default_body(se, &s->block);
        break;
        case ST_ST_DEFER:
        ST_default_stmt(se, s->defer_stmt);
        break;
        case ST_ST_BREAK:
        case ST_ST_CONTINUE:
        case ST_ST_LABEL:
        case ST_ST_GODOWN:
        case ST_ST_ASM:
        case ST_ST_NESTED_FN:
        break;
        case ST_ST_COUNT:
        ST_assert(0);
        break;
    }
}

static void ST_default_body(ST_sema_t *se, ST_stmts_t *body) {
    ST_forrange(0, body->count) ST_default_stmt(se, body->items[i]);
}

static void ST_default_expr(ST_sema_t *se, ST_expr_t *e) {
    if (!e)
        return;
    e->ty = ST_ty_defaulted(se, e->ty);
    switch (e->kind) {
        case ST_EX_INT:
        case ST_EX_FLOAT:
        case ST_EX_STR:
        case ST_EX_CHAR:
        case ST_EX_BOOL:
        case ST_EX_NULL:
        case ST_EX_IDENT:
        case ST_EX_ARRAY_NEW:
        case ST_EX_ASM:
        case ST_EX_CODE_LOC:
        break;
        case ST_EX_SIZEOF:
        if (!e->tyop.te)
            ST_default_expr(se, e->tyop.operand);
        break;
        case ST_EX_STR_FROM_RAW:
        ST_default_expr(se, e->str_from_raw.ptr);
        ST_default_expr(se, e->str_from_raw.len);
        break;
        case ST_EX_UNARY:
        ST_default_expr(se, e->unary.operand);
        break;
        case ST_EX_BINARY:
        ST_default_expr(se, e->bin.l);
        ST_default_expr(se, e->bin.r);
        break;
        case ST_EX_CALL:
        ST_default_expr(se, e->call.callee);
        ST_forrange(0, e->call.args.count) ST_default_expr(se, e->call.args.items[i].value);
        break;
        case ST_EX_FIELD:
        ST_default_expr(se, e->field.base);
        break;
        case ST_EX_INDEX:
        ST_default_expr(se, e->index.base);
        ST_default_expr(se, e->index.index);
        break;
        case ST_EX_CAST:
        ST_default_expr(se, e->cast.operand);
        break;
        case ST_EX_STRUCT_LIT:
        ST_forrange(0, e->struct_lit.inits.count)
            ST_default_expr(se, e->struct_lit.inits.items[i].value);
        break;
        case ST_EX_TYPEOF:
        case ST_EX_KIND:
        case ST_EX_CSTR:
        case ST_EX_FIELDS:
        ST_default_expr(se, e->tyop.operand);
        break;
        case ST_EX_TYPEINFO:
        if (!e->tyop.te)
            ST_default_expr(se, e->tyop.operand);
        break;
        case ST_EX_COMP_ERROR:
        ST_forrange(0, e->comp_error.args.count) ST_default_expr(se, e->comp_error.args.items[i]);
        break;
        case ST_EX_PACK_FOLD:
        break;
        case ST_EX_TRAIT_IMPL:
        for (u32 i = 0; i < e->trait_impl.body.count; i++)
            ST_default_stmt(se, e->trait_impl.body.items[i]);
        break;
        case ST_EX_COUNT:
        ST_assert(0);
        break;
    }
}

static void ST_sema_default_types(ST_sema_t *se, ST_program_t *prog) {
    ST_forrange(0, prog->decls.count) {
        ST_decl_t *d = prog->decls.items[i];
        if (!d)
            continue;
        if (d->kind == ST_DE_FN && (d->fn.sig.generics.count || ST_FN_UNFINISHED_LAMBDA(d)))
            continue;

        switch (d->kind) {
            case ST_DE_CONST:
            ST_default_expr(se, d->const_.value);
            break;
            case ST_DE_FN:
            ST_forrange(0, d->fn.sig.params.count)
                ST_default_expr(se, d->fn.sig.params.items[i].def);
            if (!d->fn.is_prototype)
                ST_default_body(se, &d->fn.body);
            break;
            case ST_DE_EXTERN_FN:
            ST_forrange(0, d->extern_fn.sig.params.count)
                ST_default_expr(se, d->extern_fn.sig.params.items[i].def);
            break;
            case ST_DE_STRUCT:
            case ST_DE_ENUM:
            case ST_DE_TAG_UNION:
            case ST_DE_EXTERN_VAR:
            case ST_DE_IMPORT:
            case ST_DE_TYPE_ALIAS:
            case ST_DE_TRAIT:
            case ST_DE_COUNT:
            break;
            case ST_DE_GLOBAL:
            if (d->global_.init)
                ST_default_expr(se, d->global_.init);
            break;
        }
    }
}

static ST_field_spec_t ST_type_info_field(ST_arena_t *a, const char *fname, const char *tyname) {
    ST_field_spec_t f = {0};
    f.name = ST_cstr_to_str((char *)fname);
    ST_tyexpr_t *te = ST_tyexpr_new(a, ST_TE_NAME, 0, 0);
    te->name = ST_cstr_to_str((char *)tyname);
    f.te = te;
    return f;
}

static ST_field_spec_t ST_type_info_wrapped_field(ST_arena_t *a, const char *fname,
                                                  const char *tyname, ST_tyexpr_kind_t wrap) {
    ST_field_spec_t f = ST_type_info_field(a, fname, tyname);
    ST_tyexpr_t *outer = ST_tyexpr_new(a, wrap, 0, 0);
    outer->inner = f.te;
    f.te = outer;
    return f;
}

// The runtime type record behind 'any' and 'type_info(T)'. The byte offsets below are
// mirrored by ST_TINFO_* / ST_MEMBER_* in middle/st_ir.h, which the static records emitted
// by the backends are written against, and by 'out_any' in modules/Error/log.st.
//
//   struct Member_Info {          // 40 bytes
//       name: string;             //  0  field / variant / enum value name
//       info: *Type_Info;         // 16  field or payload type, null when there is none
//       offset: i64;              // 24  field offset (a tag union payload starts at 8)
//       value: i64;               // 32  enum value / tag union tag
//   }
//   struct Type_Info {            // 64 bytes
//       kind: u8;                 //  0  ST_ty_kind_t
//       is_signed: u8;            //  1  integers and enums
//       is_flag: u8;              //  2  enum_flag
//       name: string;             //  8
//       size: u32;                // 24
//       align: u32;               // 28
//       elem: *Type_Info;         // 32  pointee / array / slice element
//       count: i64;               // 40  array length
//       members: []Member_Info;   // 48  struct fields, tag union variants, enum values
//   }
static void ST_sema_synth_type_info(ST_sema_t *se) {
    ST_decl_t *mi = ST_decl_new(se->arena, ST_DE_STRUCT, 0, 0);
    mi->name = ST_cstr_to_str("Member_Info");
    mi->is_pub = 1;
    ST_da_append_arena(se->arena, &mi->struct_.fields, ST_type_info_field(se->arena, "name", "string"));
    ST_da_append_arena(se->arena, &mi->struct_.fields,
                       ST_type_info_wrapped_field(se->arena, "info", "Type_Info", ST_TE_PTR));
    ST_da_append_arena(se->arena, &mi->struct_.fields, ST_type_info_field(se->arena, "offset", "i64"));
    ST_da_append_arena(se->arena, &mi->struct_.fields, ST_type_info_field(se->arena, "value", "i64"));

    ST_decl_t *d = ST_decl_new(se->arena, ST_DE_STRUCT, 0, 0);
    d->name = ST_cstr_to_str("Type_Info");
    d->is_pub = 1;
    ST_da_append_arena(se->arena, &d->struct_.fields, ST_type_info_field(se->arena, "kind", "u8"));
    ST_da_append_arena(se->arena, &d->struct_.fields, ST_type_info_field(se->arena, "is_signed", "u8"));
    ST_da_append_arena(se->arena, &d->struct_.fields, ST_type_info_field(se->arena, "is_flag", "u8"));
    ST_da_append_arena(se->arena, &d->struct_.fields, ST_type_info_field(se->arena, "name", "string"));
    ST_da_append_arena(se->arena, &d->struct_.fields, ST_type_info_field(se->arena, "size", "u32"));
    ST_da_append_arena(se->arena, &d->struct_.fields, ST_type_info_field(se->arena, "align", "u32"));
    ST_da_append_arena(se->arena, &d->struct_.fields,
                       ST_type_info_wrapped_field(se->arena, "elem", "Type_Info", ST_TE_PTR));
    ST_da_append_arena(se->arena, &d->struct_.fields, ST_type_info_field(se->arena, "count", "i64"));
    ST_da_append_arena(se->arena, &d->struct_.fields,
                       ST_type_info_wrapped_field(se->arena, "members", "Member_Info", ST_TE_ARRAY));

    // both names must be visible before either struct is laid out: they refer to each other
    ST_sym_insert(se, &se->types, ST_sym_new(se, ST_SYM_TYPE, mi->name, mi, NULL, 0, 0));
    ST_sym_insert(se, &se->types, ST_sym_new(se, ST_SYM_TYPE, d->name, d, NULL, 0, 0));
    se->type_info_ty = ST_ty_for_decls(&se->tys, d);
    se->member_info_ty = ST_ty_for_decls(&se->tys, mi);
    ST_complete_ty(se, se->type_info_ty);
    ST_complete_ty(se, se->member_info_ty);
}

static void ST_sema_synth_any(ST_sema_t *se) {
    ST_decl_t *d = ST_decl_new(se->arena, ST_DE_STRUCT, 0, 0);
    d->name = ST_cstr_to_str("any");
    d->is_pub = 1;

    ST_field_spec_t info = {0};
    info.name = ST_cstr_to_str("info");
    ST_tyexpr_t *ptr = ST_tyexpr_new(se->arena, ST_TE_PTR, 0, 0);
    ST_tyexpr_t *inner = ST_tyexpr_new(se->arena, ST_TE_NAME, 0, 0);
    inner->name = ST_cstr_to_str("Type_Info");
    ptr->inner = inner;
    info.te = ptr;
    ST_da_append_arena(se->arena, &d->struct_.fields, info);

    ST_field_spec_t data = {0};
    data.name = ST_cstr_to_str("data");
    ST_tyexpr_t *vptr = ST_tyexpr_new(se->arena, ST_TE_PTR, 0, 0);
    ST_tyexpr_t *vinner = ST_tyexpr_new(se->arena, ST_TE_NAME, 0, 0);
    vinner->name = ST_cstr_to_str("void");
    vptr->inner = vinner;
    data.te = vptr;
    ST_da_append_arena(se->arena, &d->struct_.fields, data);

    ST_ty_t *t = ST_ty_for_decls(&se->tys, d);
    ST_complete_ty(se, t);
    se->tys.prim[ST_tany] = t;
}

static void ST_sema_check_main(ST_sema_t *se, ST_program_t *prog) {
    ST_decl_t *main_decl = NULL;
    ST_forrange(0, prog->decls.count) {
        ST_decl_t *d = prog->decls.items[i];
        if (d && d->kind == ST_DE_FN && ST_string_eq_cstr(d->name, "main")) {
            main_decl = d;
            break;
        }
    }

    if (!main_decl) {
        ST_diag_error(&se->diag, 1, 1,
                      "program has no 'main' function; add this:\n\n"
                      "    fn main() {\n"
                      "    }\n");
        return;
    }

    if (main_decl->fn.sig.params.count > 1) {
        ST_diag_error(&se->diag, main_decl->line, main_decl->col,
                      "'main' must take no parameters, or a single '[]string' parameter");
        return;
    }

    if (main_decl->fn.sig.params.count == 1) {
        ST_param_t *p = &main_decl->fn.sig.params.items[0];
        ST_ty_t *pty = p->te ? ST_resolve_tyexpr(se, p->te) : NULL;
        if (!pty || pty->kind != ST_TY_SLICE || !pty->inner || pty->inner->kind != ST_TY_STRING) {
            ST_diag_error(&se->diag, main_decl->line, main_decl->col,
                          "'main' must take no parameters, or a single '[]string' parameter");
            return;
        }
    }

    if (main_decl->fn.sig.rets.count != 1) {
        ST_diag_error(&se->diag, main_decl->line, main_decl->col,
                      "'main' must return a single integer type");
        return;
    }

    ST_ty_t *ret_ty = ST_resolve_tyexpr(se, main_decl->fn.sig.rets.items[0]);
    if (!ret_ty || !ST_ty_is_int(ret_ty))
        ST_diag_error(&se->diag, main_decl->line, main_decl->col,
                      "'main' must return a single integer type");
}

b8 ST_sema_run_ex(ST_arena_t *arena, ST_program_t *prog, ST_string_t src, ST_string_t file,
                  ST_srcmap_t *srcs, ST_sema_t *out, const ST_sema_opts_t *opts) {
    ST_sema_t *se = out;
    *se = (ST_sema_t){0};
    se->no_entry = opts && opts->no_entry;
    se->arena = arena;
    se->srcs = srcs;
    se->diag.src = src;
    se->diag.file = file;
    se->diag.max_errors = ST_SEMA_MAX_ERRORS;
    ST_ht_init(arena, &se->globals, 64);
    ST_ht_init(arena, &se->types, 32);
    ST_ht_init(arena, &se->templates, 16);
    ST_ht_init(arena, &se->instantiations, 16);
    ST_ht_init(arena, &se->fn_instantiations, 16);
    ST_ht_init(arena, &se->inst_info, 16);
    ST_ht_init(arena, &se->trait_witnesses, 16);
    ST_ht_init(arena, &se->overloads, 64);
    se->prog = prog;
    ST_ty_ctx_init(&se->tys, arena);
    ST_forrange(0, ST_array_len(ST_builtin_fns)) {
        ST_string_t name = ST_cstr_to_str((char *)ST_builtin_fns[i]);
        ST_sym_insert(se, &se->globals, ST_sym_new(se, ST_SYM_FN, name, NULL, NULL, 0, 0));
    }
    ST_pending_default_erases = (ST_pending_default_erases_t){0};
    ST_sema_synth_type_info(se);
    ST_sema_synth_any(se);
    if (!se->no_entry)
        ST_sema_wrap_void_main(se, prog);
    ST_sema_collect(se, prog);
    ST_sema_types(se, prog);
    ST_sema_check(se, prog);
    ST_sema_default_types(se, prog);
    if (!se->no_entry)
        ST_sema_check_main(se, prog);

    if (se->diag.n_errors == 0)
        ST_sema_run_comptime_blocks(se);
    return se->diag.n_errors == 0;
}

b8 ST_sema_run(ST_arena_t *arena, ST_program_t *prog, ST_string_t src, ST_string_t file,
               ST_srcmap_t *srcs, ST_sema_t *out) {
    return ST_sema_run_ex(arena, prog, src, file, srcs, out, NULL);
}
