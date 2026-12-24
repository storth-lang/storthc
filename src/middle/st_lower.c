#include "st_lower.h"
#include "st_abi.h"

typedef struct ST_lower_loop_t ST_lower_loop_t;
typedef struct ST_lower_defers_t ST_lower_defers_t;
struct ST_lower_loop_t {
    ST_ir_block_t *br_target;
    ST_ir_block_t *con_target;
    u32 defer_count;
    ST_lower_loop_t *parent;
    u32 con_defer_count;
    b8 split_defer;
};

typedef struct ST_lower_exp_t ST_lower_exp_t;
struct ST_lower_exp_t {
    ST_ir_block_t *end;
    u32 defer_count;
    ST_lower_exp_t *parent;
};

struct ST_lower_defers_t {
    ST_stmt_t **items;
    u32 count, capacity;
};

typedef struct {
    ST_string_t name;
    void *old;
} ST_lower_shadow_t;

typedef struct {
    ST_lower_shadow_t *items;
    u32 count, capacity;
} ST_lower_shadow_trail_t;

typedef struct {
    ST_arena_t *arena;
    ST_ir_module_t *module;
    ST_sema_t *sema;
    ST_program_t *prog;
    ST_diag_t diag;
    const ST_abi_t *abi;

    ST_ir_fn_t *fn;
    ST_ir_block_t *cur;
    ST_ht_t scope;
    ST_lower_shadow_trail_t shadows;
    ST_ht_t labels;
    ST_ht_t addr_taken;
    ST_lower_loop_t *loop;
    ST_lower_exp_t *exp;
    ST_lower_defers_t defers;
    ST_ir_blocks_t label_blocks;

    ST_ty_t *ret_ty;
    ST_ty_t **ret_decl;
    u32 n_ret_decl;
    ST_stmts_t *cur_fn_body;

    ST_ht_t safe_array_roots;

    u32 lower_depth; // shared guard for ST_lower_expr / ST_lower_lvalue_addr recursion
} ST_lower_ctx_t;

typedef enum {
    ST_BIND_SSA,
    ST_BIND_ADDR,
} ST_bind_kind_t;

typedef struct {
    ST_bind_kind_t kind;
    void *key;
    ST_ir_inst_t *slot;
    ST_ty_t *ty;
} ST_lower_bind_t;

static ST_ir_inst_t *ST_lower_expr(ST_lower_ctx_t *c, ST_expr_t *e);
static ST_ir_inst_t *ST_lower_box_any(ST_lower_ctx_t *c, ST_expr_t *e);
static ST_ir_inst_t *ST_lower_unbox_any(ST_lower_ctx_t *c, ST_expr_t *e);
static ST_ir_inst_t *ST_lower_expr_impl(ST_lower_ctx_t *c, ST_expr_t *e);
static void ST_lower_stmt(ST_lower_ctx_t *c, ST_stmt_t *s);
static void ST_lower_stmt_impl(ST_lower_ctx_t *c, ST_stmt_t *s);
static ST_ir_inst_t *ST_lower_asm_tokens(ST_lower_ctx_t *c, ST_token_t *tokens, u32 n_tokens,
                                         ST_ty_t *ty, u32 line, u32 col);
static ST_ty_t *ST_lower_tyexpr(ST_lower_ctx_t *c, ST_tyexpr_t *te);
static ST_ir_inst_t *ST_lower_lvalue_addr(ST_lower_ctx_t *c, ST_expr_t *e);
static ST_ir_inst_t *ST_lower_lvalue_addr_impl(ST_lower_ctx_t *c, ST_expr_t *e);
static ST_ir_global_var_t *ST_lower_ensure_const_global(ST_lower_ctx_t *c, ST_sym_t *sym);
static void ST_lower_const_value(ST_lower_ctx_t *c, ST_ir_global_var_t *g, ST_ty_t *ty,
                                  ST_expr_t *v, u32 off);
static ST_ir_inst_t *ST_lower_call_raw(ST_lower_ctx_t *c, ST_expr_t *e);
static ST_ir_inst_t *ST_lower_call(ST_lower_ctx_t *c, ST_expr_t *e);
static ST_ir_inst_t *ST_lower_short_and(ST_lower_ctx_t *c, ST_expr_t *e);
static ST_ir_inst_t *ST_lower_short_or(ST_lower_ctx_t *c, ST_expr_t *e);
static void ST_lower_struct_zero(ST_lower_ctx_t *c, ST_ir_inst_t *base, i32 off, ST_ty_t *st,
                                 u32 line, u32 col);
static void ST_lower_array_zero(ST_lower_ctx_t *c, ST_ir_inst_t *base, i32 off, ST_ty_t *aty,
                                u32 line, u32 col);
static void ST_lower_struct_copy(ST_lower_ctx_t *c, ST_ir_inst_t *dst, i32 doff, ST_ir_inst_t *src,
                                 i32 soff, ST_ty_t *st, u32 line, u32 col);
static void ST_lower_struct_lit_into(ST_lower_ctx_t *c, ST_ir_inst_t *base, i32 off, ST_ty_t *st,
                                     ST_expr_t *e);
static void ST_lower_code_loc_into(ST_lower_ctx_t *c, ST_ir_inst_t *base, i32 off, ST_ty_t *st,
                                   ST_expr_t *e);
static void ST_lower_array_copy(ST_lower_ctx_t *c, ST_ir_inst_t *dst, i32 doff, ST_ir_inst_t *src,
                                i32 soff, ST_ty_t *sty, u32 line, u32 col);
static void ST_lower_array_lit_into(ST_lower_ctx_t *c, ST_ir_inst_t *base, i32 off, ST_ty_t *sty,
                                    ST_expr_t *lit);
static void ST_lower_value_into(ST_lower_ctx_t *c, ST_ir_inst_t *base, i32 off, ST_ty_t *ty,
                                ST_expr_t *v);
static void ST_lower_raw_zero(ST_lower_ctx_t *c, ST_ir_inst_t *base, i32 off, u32 size, u32 line,
                              u32 col);
static void ST_lower_raw_copy(ST_lower_ctx_t *c, ST_ir_inst_t *dst, i32 doff, ST_ir_inst_t *src,
                              i32 soff, u32 size, u32 line, u32 col);
static void ST_lower_bracket_lit_into(ST_lower_ctx_t *c, ST_ir_inst_t *slot, ST_ty_t *slice_ty,
                                      ST_expr_t *lit);
static ST_ir_inst_t *ST_lower_string_addr(ST_lower_ctx_t *c, ST_expr_t *e);
static void ST_lower_string_copy(ST_lower_ctx_t *c, ST_ir_inst_t *dest, ST_ir_inst_t *src, u32 line,
                                 u32 col);
static void ST_lower_scan_stmt(ST_lower_ctx_t *c, ST_stmt_t *s);
static ST_ir_inst_t *ST_lower_struct_addr(ST_lower_ctx_t *c, ST_expr_t *e, ST_ty_t *st);

static ST_ty_t *ST_lower_part_ty(ST_lower_ctx_t *c, ST_ty_t *st, u32 part);

// Aggregates that cross a call boundary as ABI parts (eightbytes), not as one scalar value.
static b8 ST_lower_ty_is_part_aggregate(ST_ty_t *t) {
    return t && (t->kind == ST_TY_STRUCT || t->kind == ST_TY_TAG_UNION || t->kind == ST_TY_SLICE ||
                 t->kind == ST_TY_DYN_ARRAY || t->kind == ST_TY_ARRAY);
}
static void ST_lower_append_ret_tys(ST_lower_ctx_t *c, ST_ty_t *fn_ty, ST_ty_t *rt);
static ST_ty_t *ST_lower_indirect_fn_ty(ST_lower_ctx_t *c, ST_ty_t *callee_ty);
static void ST_lower_push_string_arg(ST_lower_ctx_t *c, ST_ir_inst_t **out, u32 *count,
                                     ST_expr_t *e);

static ST_ir_block_t *ST_lower_label_block(ST_lower_ctx_t *c, ST_string_t name) {
    ST_ht_generic_t key = {.tag = name.data, .size = name.len};
    ST_ir_block_t *b = ST_ht_get(&c->labels, key).tag;
    if (b)
        return b;
    char *label_buf = ST_arena_push(c->arena, name.len + 1);
    memcpy(label_buf, name.data, name.len);
    label_buf[name.len] = 0;
    b = ST_ir_block_new(c->fn, label_buf);
    ST_ht_generic_t *hk = ST_arena_push(c->arena, sizeof(*hk));
    hk->tag = name.data;
    hk->size = name.len;
    ST_ht_set(&c->labels, hk, (ST_ht_generic_t){.tag = b, .size = 0});
    ST_da_append_arena(c->arena, &c->label_blocks, b);
    return b;
}

static void ST_lower_scope_bind(ST_lower_ctx_t *c, ST_string_t name, ST_lower_bind_t *bind) {
    ST_ht_generic_t prev =
        ST_ht_get(&c->scope, (ST_ht_generic_t){.tag = name.data, .size = name.len});
    if (prev.tag) {
        ST_lower_shadow_t sh = {.name = name, .old = prev.tag};
        ST_da_append_arena(c->arena, &c->shadows, sh);
    }
    ST_ht_generic_t *hk = ST_arena_push(c->arena, sizeof(*hk));
    hk->tag = name.data;
    hk->size = name.len;
    ST_ht_set(&c->scope, hk, (ST_ht_generic_t){.tag = bind, .size = 0});
}

static ST_lower_bind_t *ST_lower_scope_find(ST_lower_ctx_t *c, ST_string_t name) {
    ST_ht_generic_t val =
        ST_ht_get(&c->scope, (ST_ht_generic_t){.tag = name.data, .size = name.len});
    return (ST_lower_bind_t *)val.tag;
}

// Undo every shadowing declaration made since `mark`, newest first.
static void ST_lower_scope_restore(ST_lower_ctx_t *c, u32 mark) {
    while (c->shadows.count > mark) {
        ST_lower_shadow_t sh = c->shadows.items[--c->shadows.count];
        ST_ht_generic_t *hk = ST_arena_push(c->arena, sizeof(*hk));
        hk->tag = sh.name.data;
        hk->size = sh.name.len;
        ST_ht_set(&c->scope, hk, (ST_ht_generic_t){.tag = sh.old, .size = 0});
    }
}

static ST_lower_bind_t *ST_lower_bind_ssa(ST_lower_ctx_t *c, ST_string_t name, void *key,
                                          ST_ty_t *ty) {
    ST_lower_bind_t *b = ST_arena_push_zeroed(c->arena, sizeof(*b));
    b->kind = ST_BIND_SSA;
    b->key = key;
    b->ty = ty;
    ST_lower_scope_bind(c, name, b);
    return b;
}

static ST_lower_bind_t *ST_lower_bind_addr(ST_lower_ctx_t *c, ST_string_t name, ST_ir_inst_t *slot,
                                           ST_ty_t *ty) {
    ST_lower_bind_t *b = ST_arena_push_zeroed(c->arena, sizeof(*b));
    b->kind = ST_BIND_ADDR;
    b->slot = slot;
    b->ty = ty;
    ST_lower_scope_bind(c, name, b);
    return b;
}

static void ST_lower_mark_addr_taken(ST_lower_ctx_t *c, ST_string_t name) {
    ST_ht_generic_t *hk = ST_arena_push(c->arena, sizeof(*hk));
    hk->tag = name.data;
    hk->size = name.len;
    ST_ht_set(&c->addr_taken, hk, (ST_ht_generic_t){.tag = (void *)1, .size = 0});
}

static void ST_lower_run_defers(ST_lower_ctx_t *c, u32 defermark) {
    for (u32 i = c->defers.count; i > defermark; i--)
        ST_lower_stmt(c, c->defers.items[i - 1]);
    c->defers.count = defermark;
}

static void ST_lower_scan_expr(ST_lower_ctx_t *c, ST_expr_t *e) {
    if (!e)
        return;
    switch (e->kind) {
        case ST_EX_UNARY:
            if (ST_string_eq_cstr(e->unary.op, "&") && e->unary.operand &&
                e->unary.operand->kind == ST_EX_IDENT)
                ST_lower_mark_addr_taken(c, e->unary.operand->name);
            ST_lower_scan_expr(c, e->unary.operand);
            break;
        case ST_EX_BINARY:
            ST_lower_scan_expr(c, e->bin.l);
            ST_lower_scan_expr(c, e->bin.r);
            break;
        case ST_EX_CALL:
            ST_lower_scan_expr(c, e->call.callee);
            ST_forrange(0, e->call.args.count) ST_lower_scan_expr(c, e->call.args.items[i].value);
            break;
        case ST_EX_FIELD:
            ST_lower_scan_expr(c, e->field.base);
            break;
        case ST_EX_INDEX:
            ST_lower_scan_expr(c, e->index.base);
            ST_lower_scan_expr(c, e->index.index);
            break;
        case ST_EX_CAST:
            ST_lower_scan_expr(c, e->cast.operand);
            break;
        case ST_EX_STRUCT_LIT:
            ST_forrange(0, e->struct_lit.inits.count)
                ST_lower_scan_expr(c, e->struct_lit.inits.items[i].value);
            break;
        case ST_EX_TYPEOF:
        case ST_EX_TYPEINFO:
        case ST_EX_KIND:
        case ST_EX_CSTR:
            ST_lower_scan_expr(c, e->tyop.operand);
            break;
        case ST_EX_ASM:
            ST_forrange(0, e->asm_.n_tokens) {
                ST_token_t *t = &e->asm_.tokens[i];
                if (t->kind == ST_TIDENT)
                    ST_lower_mark_addr_taken(c, t->text);
            }
            break;
        default:
            break;
    }
}

static void ST_lower_scan_stmt(ST_lower_ctx_t *c, ST_stmt_t *s) {
    if (!s)
        return;
    switch (s->kind) {
        case ST_ST_DEFER:
            ST_lower_scan_stmt(c, s->defer_stmt);
            break;
        case ST_ST_EXPR:
            ST_lower_scan_expr(c, s->expr);
            break;
        case ST_ST_DECL:
            ST_lower_scan_expr(c, s->decl.init);
            break;
        case ST_ST_ASSIGN:
            ST_lower_scan_expr(c, s->assign.lhs);
            ST_lower_scan_expr(c, s->assign.rhs);
            break;
        case ST_ST_MULTI_BIND:
            ST_forrange(0, s->multi.values.count) ST_lower_scan_expr(c, s->multi.values.items[i]);
            break;
        case ST_ST_IF:
            ST_lower_scan_expr(c, s->if_.cond);
            ST_forrange(0, s->if_.then_body.count) ST_lower_scan_stmt(c, s->if_.then_body.items[i]);
            ST_lower_scan_stmt(c, s->if_.else_stmt);
            break;
        case ST_ST_SWITCH:
            ST_lower_scan_expr(c, s->switch_.cond);
            ST_forrange(0, s->switch_.cases.count) {
                ST_case_t *cs = &s->switch_.cases.items[i];
                for (u32 k = 0; k < cs->values.count; k++)
                    ST_lower_scan_expr(c, cs->values.items[k]);
                for (u32 k = 0; k < cs->body.count; k++)
                    ST_lower_scan_stmt(c, cs->body.items[k]);
            }
            break;
        case ST_ST_WHILE:
            ST_lower_scan_expr(c, s->while_.cond);
            ST_forrange(0, s->while_.body.count) ST_lower_scan_stmt(c, s->while_.body.items[i]);
            break;
        case ST_ST_FOR_RANGE:
            ST_lower_scan_expr(c, s->for_range.lo);
            ST_lower_scan_expr(c, s->for_range.hi);
            ST_forrange(0, s->for_range.body.count)
                ST_lower_scan_stmt(c, s->for_range.body.items[i]);
            break;
        case ST_ST_FOR_ARRAY:
            ST_lower_scan_expr(c, s->for_array.target);
            ST_forrange(0, s->for_array.body.count)
                ST_lower_scan_stmt(c, s->for_array.body.items[i]);
            break;
        case ST_ST_RETURN:
            ST_forrange(0, s->ret.values.count) ST_lower_scan_expr(c, s->ret.values.items[i]);
            break;
        case ST_ST_BLOCK:
        case ST_ST_EXPANSION:
        case ST_ST_SPLICE:
            ST_forrange(0, s->block.count) ST_lower_scan_stmt(c, s->block.items[i]);
            break;
        case ST_ST_ASM:
            ST_forrange(0, s->asm_.n_tokens) {
                ST_token_t *t = &s->asm_.tokens[i];
                if (t->kind == ST_TIDENT)
                    ST_lower_mark_addr_taken(c, t->text);
            }
            break;
        default:
            break;
    }
}

static void *ST_lower_prim_by_name(ST_ty_ctx_t *c, ST_string_t name) {
    ST_forrange(0, ST_TYPE_COUNT) {
        if (ST_string_eq_cstr(name, ST_type_names[i]))
            return ST_ty_prim(c, (ST_type_t)i);
    }
    return NULL;
}

static void *ST_lower_find_named_decl(ST_program_t *prog_name, ST_string_t name) {
    ST_forrange(0, prog_name->decls.count) {
        ST_decl_t *d = prog_name->decls.items[i];
        if ((d->kind == ST_DE_STRUCT || d->kind == ST_DE_ENUM || d->kind == ST_DE_TAG_UNION ||
            d->kind == ST_DE_TYPE_ALIAS) &&
            ST_string_eq(d->name, name))
            return d;
    }
    return NULL;
}

static ST_ty_t *ST_lower_tyexpr(ST_lower_ctx_t *c, ST_tyexpr_t *te) {
    if (!te)
        return NULL;

    if (te->resolved)
        return te->resolved;

    switch (te->kind) {
        case ST_TE_FN: {
            ST_ty_t *t = ST_ty_fn_new(&c->sema->tys);
            t->is_variadic = te->fn_is_variadic;
            ST_forrange(0, te->fn_params.count) {
                ST_ty_t *pt = ST_lower_tyexpr(c, te->fn_params.items[i]);
                ST_da_append_arena(c->arena, &t->params, pt);
            }
            ST_forrange(0, te->fn_rets.count) {
                ST_ty_t *rt = ST_lower_tyexpr(c, te->fn_rets.items[i]);
                if (rt && rt->kind == ST_TY_VOID)
                    continue;
                ST_da_append_arena(c->arena, &t->rets, rt);
            }

            return t;
        }
        case ST_TE_GENERIC_INST: {
            ST_tys_t args = {0};
            ST_forrange(0, te->generic_args.count) {
                ST_ty_t *at = ST_lower_tyexpr(c, te->generic_args.items[i]);
                ST_da_append_arena(c->arena, &args, at);
            }

            ST_string_t mangled = ST_ty_mangle_instance_name(c->arena, te->name, &args);
            ST_decl_t *d = ST_lower_find_named_decl(c->prog, mangled);
            if (d)
                return ST_ty_for_decls(&c->sema->tys, d);

            ST_diag_error(&c->diag, te->line, te->col,
                          "internal: no monomorphized decl for '" ST_sv_fmt "(...)'",
                          ST_sv_args(te->name));
            return ST_ty_prim(&c->sema->tys, ST_ti32);
        }
        case ST_TE_TYPEOF:
            return te->typeof_operand->ty;
        case ST_TE_NAME: {
            ST_ty_t *prim = ST_lower_prim_by_name(&c->sema->tys, te->name);
            if (prim)
                return prim;
            ST_decl_t *d = ST_lower_find_named_decl(c->prog, te->name);
            if (d && d->kind == ST_DE_TYPE_ALIAS) {
                static u32 ST_lower_alias_depth = 0;
                if (ST_lower_alias_depth > 64) {
                    ST_diag_error(&c->diag, te->line, te->col,
                                  "internal: type alias '" ST_sv_fmt "' is nested too deeply "
                                  "(possible alias cycle)",
                                  ST_sv_args(te->name));
                    return ST_ty_prim(&c->sema->tys, ST_ti32);
                }
                ST_lower_alias_depth++;
                ST_ty_t *at = ST_lower_tyexpr(c, d->type_alias.te);
                ST_lower_alias_depth--;
                return at;
            }
            if (d)
                return ST_ty_for_decls(&c->sema->tys, d);
            // compiler synthesized types have no decl in the program
            if (ST_string_eq_cstr(te->name, "Type_Info"))
                return c->sema->type_info_ty;
            if (ST_string_eq_cstr(te->name, "Member_Info"))
                return c->sema->member_info_ty;
            if (ST_string_eq_cstr(te->name, "Type"))
                return ST_ty_ptr(&c->sema->tys, c->sema->type_info_ty);
            ST_diag_error(&c->diag, te->line, te->col,
                          "internal: unknown type name '" ST_sv_fmt "'", ST_sv_args(te->name));
            return ST_ty_prim(&c->sema->tys, ST_ti32);
        }
        case ST_TE_PTR:
            return ST_ty_ptr(&c->sema->tys, ST_lower_tyexpr(c, te->inner));
        case ST_TE_ARRAY: {
	    ST_ty_t *inner = ST_lower_tyexpr(c, te->inner);
	    if (te->is_dynamic)
	        return ST_ty_dyn_array(&c->sema->tys, inner);
	    if (!te->count_expr)
	        return ST_ty_slice(&c->sema->tys, inner);
	    i64 n = 0;
	    if (!ST_const_eval(c->sema, te->count_expr, &n) || n < 0)
	    n = 0;
	    return ST_ty_array(&c->sema->tys, inner, (u64)n);
	}
    }
    return NULL;
}

static b8 ST_lower_ty_is_scalar(ST_ty_t *t) {
    if (!t)
        return 0;
    switch (t->kind) {
        case ST_TY_INT:
        case ST_TY_UNTYPED_INT:
        case ST_TY_FLOAT:
        case ST_TY_UNTYPED_FLOAT:
        case ST_TY_BOOL:
        case ST_TY_CHAR:
        case ST_TY_PTR:
        case ST_TY_ENUM:
        case ST_TY_FN:
        case ST_TY_TYPEID:
            return 1;
        default:
            return 0;
    }
}

static b8 ST_lower_field_find(ST_ty_t *st, ST_string_t name, ST_ty_t **fty, u32 *off) {
    ST_forrange(0, st->fields.count) {
        if (ST_string_eq(st->fields.items[i].name, name)) {
            *fty = st->fields.items[i].ty;
            *off = st->fields.items[i].offset;
            return 1;
        }
    }
    return 0;
}

static ST_ir_inst_t *ST_lower_field_ptr(ST_lower_ctx_t *c, ST_ir_inst_t *base, i32 off,
                                        ST_ty_t *fty, u32 line, u32 col) {
    ST_ty_t *pty = ST_ty_ptr(&c->sema->tys, fty);
    return ST_ir_addr(c->cur, pty, base, NULL, 0, off, line, col);
}

static b8 ST_lower_is_union_construct(ST_expr_t *e) {
    return e->kind == ST_EX_STRUCT_LIT && e->ty && e->ty->kind == ST_TY_TAG_UNION;
}

static void ST_lower_union_construct_into(ST_lower_ctx_t *c, ST_ir_inst_t *base, i32 off,
                                          ST_ty_t *ut, ST_expr_t *lit) {
    ST_string_t vname = lit->struct_lit.inits.items[0].value->name;
    ST_decl_t *ud = ut->decl;
    i64 idx = -1;
    ST_ty_t *payload_ty = NULL;
    ST_forrange(0, ud->tag_union.variants.count) {
        if (!ST_string_eq(ud->tag_union.variants.items[i].name, vname))
            continue;
        idx = (i64)i;
        if (ud->tag_union.variants.items[i].payload)
            payload_ty = ST_lower_tyexpr(c, ud->tag_union.variants.items[i].payload);
        break;
    }

    ST_ty_t *tagty = c->sema->tys.prim[ST_ti64];
    ST_ir_inst_t *tagp = ST_lower_field_ptr(c, base, off, tagty, lit->line, lit->col);
    ST_ir_store(c->cur, tagty, tagp, ST_ir_const_int(c->cur, tagty, idx), lit->line, lit->col);

    if (lit->struct_lit.inits.count == 2 && payload_ty)
        ST_lower_value_into(c, base, off + 8, payload_ty, lit->struct_lit.inits.items[1].value);
    else if (lit->struct_lit.inits.count == 2)
        ST_diag_error(&c->diag, lit->line, lit->col,
                      "internal: this %s payload type isn't lowered yet", ST_keyword_names[ST_kunion]);
    else if (ut->size > 8)
        ST_lower_raw_zero(c, base, off + 8, ut->size - 8, lit->line, lit->col);
}

// Sema may overwrite an identifier's type with the type it is being coerced to, so for a
// local the binding's type is the one that actually describes its storage.
static ST_ty_t *ST_lower_source_ty(ST_lower_ctx_t *c, ST_expr_t *v) {
    if (v->kind == ST_EX_IDENT) {
        ST_lower_bind_t *b = ST_lower_scope_find(c, v->name);
        if (b && b->ty)
            return b->ty;
    }
    return v->ty;
}

static void ST_lower_value_into(ST_lower_ctx_t *c, ST_ir_inst_t *base, i32 off, ST_ty_t *ty,
                                ST_expr_t *v) {
    u32 line = v->line, col = v->col;
    ST_ty_t *vty = ST_lower_source_ty(c, v);
    switch (ty->kind) {
        case ST_TY_STRUCT:
        ST_lower_struct_zero(c, base, off, ty, line, col);
        if (v->kind == ST_EX_STRUCT_LIT)
            ST_lower_struct_lit_into(c, base, off, ty, v);
        else {
            ST_ir_inst_t *src = ST_lower_lvalue_addr(c, v);
            if (src)
                ST_lower_struct_copy(c, base, off, src, 0, ty, line, col);
        }
        return;
        case ST_TY_TAG_UNION:
        if (ST_lower_is_union_construct(v))
            ST_lower_union_construct_into(c, base, off, ty, v);
        else {
            ST_ir_inst_t *src = ST_lower_lvalue_addr(c, v);
            if (src)
                ST_lower_raw_copy(c, base, off, src, 0, ty->size, line, col);
        }
        return;
        case ST_TY_ARRAY:
        if (v->kind == ST_EX_STRUCT_LIT)
            ST_lower_array_lit_into(c, base, off, ty, v);
        else {
            ST_ir_inst_t *src = ST_lower_lvalue_addr(c, v);
            if (src)
                ST_lower_array_copy(c, base, off, src, 0, ty, line, col);
        }
        return;
        case ST_TY_STRING: {
            ST_ir_inst_t *src = ST_lower_string_addr(c, v);
            ST_ir_inst_t *dp = ST_lower_field_ptr(c, base, off, ty, line, col);
            if (src)
                ST_lower_string_copy(c, dp, src, line, col);
            return;
        }
        case ST_TY_SLICE:
        case ST_TY_DYN_ARRAY:
        if (v->kind == ST_EX_STRUCT_LIT && v->struct_lit.is_bracket_lit && ty->kind == ST_TY_SLICE) {
            ST_ir_inst_t *dp = ST_lower_field_ptr(c, base, off, ty, line, col);
            ST_lower_bracket_lit_into(c, dp, ty, v);
        } else if (ty->kind == ST_TY_SLICE && vty && vty->kind == ST_TY_ARRAY &&
                   vty->inner == ty->inner) {
            // [N]T -> []T: build the {ptr, len} header from the array's address.
            ST_ir_inst_t *arr_addr = ST_lower_lvalue_addr(c, v);
            if (arr_addr) {
                ST_ty_t *ptr_ty = ST_ty_ptr(&c->sema->tys, ty->inner);
                ST_ir_inst_t *pf = ST_lower_field_ptr(c, base, off, ptr_ty, line, col);
                ST_ir_store(c->cur, ptr_ty, pf, arr_addr, line, col);

                ST_ty_t *len_ty = c->sema->tys.prim[ST_ti64];
                ST_ir_inst_t *lf = ST_lower_field_ptr(c, base, off + 8, len_ty, line, col);
                ST_ir_store(c->cur, len_ty, lf,
                            ST_ir_const_int(c->cur, len_ty, (i64)vty->count), line, col);
            }
        } else if (ty->kind == ST_TY_SLICE && vty && vty->kind == ST_TY_DYN_ARRAY &&
                   vty->inner == ty->inner) {
            // [..]T -> []T: a dyn-array is {items, count, capacity}, a slice is
            // {ptr, len}, so the first 16 bytes are already the slice header.
            ST_ir_inst_t *src = ST_lower_lvalue_addr(c, v);
            if (src)
                ST_lower_raw_copy(c, base, off, src, 0, ty->size, line, col);
        } else {
            ST_ir_inst_t *src = ST_lower_lvalue_addr(c, v);
            if (src)
                ST_lower_raw_copy(c, base, off, src, 0, ty->size, line, col);
        }
        return;
        default:
        break;
    }
    if (ST_lower_ty_is_scalar(ty)) {
        ST_ir_inst_t *pp = ST_lower_field_ptr(c, base, off, ty, line, col);
        ST_ir_inst_t *val = ST_lower_expr(c, v);
        ST_ir_store(c->cur, ty, pp, val, line, col);
        return;
    }
    ST_diag_error(&c->diag, line, col, "internal: this value type isn't lowered yet");
}

static ST_ir_inst_t *ST_lower_union_construct_addr(ST_lower_ctx_t *c, ST_expr_t *e) {
    ST_ir_inst_t *slot = ST_ir_alloca(c->fn, &c->sema->tys, e->ty, (ST_string_t){0}, e->line, e->col);
    ST_lower_union_construct_into(c, slot, 0, e->ty, e);
    return slot;
}

static ST_ir_inst_t *ST_lower_string_lit_addr(ST_lower_ctx_t *c, ST_expr_t *e) {
    u32 idx = ST_ir_module_intern_str(c->module, e->sval);
    ST_ty_t *pty = ST_ty_ptr(&c->sema->tys, c->sema->tys.prim[ST_tstring]);
    return ST_ir_const_str(c->cur, pty, idx);
}

static ST_ir_inst_t *ST_lower_str_from_raw_addr(ST_lower_ctx_t *c, ST_expr_t *e) {
    ST_ir_inst_t *slot =
        ST_ir_alloca(c->fn, &c->sema->tys, c->sema->tys.prim[ST_tstring], (ST_string_t){0}, e->line, e->col);

    ST_ty_t *pty = ST_ty_ptr(&c->sema->tys, c->sema->tys.prim[ST_tchar]);
    ST_ty_t *lty = c->sema->tys.prim[ST_ti64];

    ST_ir_inst_t *pv = ST_lower_expr(c, e->str_from_raw.ptr);
    ST_ir_inst_t *lv = ST_lower_expr(c, e->str_from_raw.len);
    if (lv && lv->ty && lv->ty != lty)
        lv = ST_ir_cast(c->cur, lty, lv, e->line, e->col);

    ST_ir_inst_t *pp = ST_lower_field_ptr(c, slot, 0, pty, e->line, e->col);
    ST_ir_store(c->cur, pty, pp, pv, e->line, e->col);

    ST_ir_inst_t *lp = ST_lower_field_ptr(c, slot, 8, lty, e->line, e->col);
    ST_ir_store(c->cur, lty, lp, lv, e->line, e->col);

    return slot;
}

static ST_ir_inst_t *ST_lower_string_addr(ST_lower_ctx_t *c, ST_expr_t *e) {
    if (e->kind == ST_EX_STR)
        return ST_lower_string_lit_addr(c, e);
    if (e->kind == ST_EX_STR_FROM_RAW)
        return ST_lower_str_from_raw_addr(c, e);
    if (e->kind == ST_EX_IDENT && !ST_lower_scope_find(c, e->name) &&
        !ST_ir_module_find_global(c->module, e->name)) {
        // A '::' string constant isn't stored anywhere; use its literal.
        ST_ht_generic_t key = {.tag = e->name.data, .size = e->name.len};
        ST_sym_t *sym = ST_ht_get(&c->sema->globals, key).tag;
        if (sym && sym->kind == ST_SYM_CONST && sym->decl && sym->decl->kind == ST_DE_CONST)
            return ST_lower_string_addr(c, sym->decl->const_.value);
    }
    return ST_lower_lvalue_addr(c, e);
}

static void ST_lower_string_copy(ST_lower_ctx_t *c, ST_ir_inst_t *dest, ST_ir_inst_t *src, u32 line,
                                 u32 col) {
    ST_ty_t *dty = ST_ty_ptr(&c->sema->tys, c->sema->tys.prim[ST_tchar]);
    ST_ty_t *lty = c->sema->tys.prim[ST_ti64];

    ST_ir_inst_t *p = ST_lower_field_ptr(c, src, 0, dty, line, col);
    ST_ir_inst_t *v = ST_ir_load(c->cur, dty, p, line, col);
    p = ST_lower_field_ptr(c, dest, 0, dty, line, col);
    ST_ir_store(c->cur, dty, p, v, line, col);

    p = ST_lower_field_ptr(c, src, 8, lty, line, col);
    v = ST_ir_load(c->cur, lty, p, line, col);
    p = ST_lower_field_ptr(c, dest, 8, lty, line, col);
    ST_ir_store(c->cur, lty, p, v, line, col);
}

#define ST_LOWER_ARRAY_UNROLL_THRESHOLD 8

static void ST_lower_array_elem_zero(ST_lower_ctx_t *c, ST_ir_inst_t *elem_base, ST_ty_t *ety,
                                     u32 line, u32 col) {
    if (ety->kind == ST_TY_STRUCT) {
        ST_lower_struct_zero(c, elem_base, 0, ety, line, col);
    } else if (ety->kind == ST_TY_STRING) {
        ST_ty_t *dty = ST_ty_ptr(&c->sema->tys, c->sema->tys.prim[ST_tchar]);
        ST_ty_t *lty = c->sema->tys.prim[ST_ti64];

        ST_ir_inst_t *fp = ST_lower_field_ptr(c, elem_base, 0, dty, line, col);
        ST_ir_store(c->cur, dty, fp, ST_ir_const_int(c->cur, dty, 0), line, col);
        fp = ST_lower_field_ptr(c, elem_base, 8, lty, line, col);
        ST_ir_store(c->cur, lty, fp, ST_ir_const_int(c->cur, lty, 0), line, col);
    } else if (ety->kind == ST_TY_ARRAY) {
        ST_lower_array_zero(c, elem_base, 0, ety, line, col);
    } else if (ety->kind == ST_TY_TAG_UNION || ety->kind == ST_TY_SLICE ||
               ety->kind == ST_TY_DYN_ARRAY) {
        ST_lower_raw_zero(c, elem_base, 0, ety->size, line, col);
    } else if (ST_lower_ty_is_scalar(ety)) {
        ST_ir_inst_t *fp = ST_lower_field_ptr(c, elem_base, 0, ety, line, col);
        ST_ir_inst_t *z = ST_ty_is_float(ety) ? ST_ir_const_float(c->cur, ety, 0.0)
                                              : ST_ir_const_int(c->cur, ety, 0);
        ST_ir_store(c->cur, ety, fp, z, line, col);
    } else {
        ST_diag_error(&c->diag, line, col, "internal: array element now lowered yet");
    }
}

static b8 ST_lower_zero_is_all_bytes(ST_ty_t *t) {
    if (t->kind == ST_TY_ARRAY)
        return ST_lower_zero_is_all_bytes(t->inner);
    return t->kind == ST_TY_STRING || t->kind == ST_TY_TAG_UNION || t->kind == ST_TY_SLICE ||
           t->kind == ST_TY_DYN_ARRAY || ST_lower_ty_is_scalar(t);
}

static void ST_lower_array_zero(ST_lower_ctx_t *c, ST_ir_inst_t *base, i32 off, ST_ty_t *aty,
                                u32 line, u32 col) {
    ST_ty_t *ety = aty->inner;
    u32 esz = ety->size;

    if (aty->count > ST_LOWER_ARRAY_UNROLL_THRESHOLD && ST_lower_zero_is_all_bytes(aty)) {
        ST_ir_inst_t *start =
            ST_lower_field_ptr(c, base, off, c->sema->tys.prim[ST_ti8], line, col);
        ST_ir_memset_zero(c->cur, start, aty->size, line, col);
        return;
    }

    if (aty->count <= ST_LOWER_ARRAY_UNROLL_THRESHOLD) {
        ST_forrange(0, aty->count) {
            i32 eoff = off + (i32)(i * esz);
            ST_ir_inst_t *elem_base = ST_lower_field_ptr(c, base, eoff, ety, line, col);
            ST_lower_array_elem_zero(c, elem_base, ety, line, col);
        }
        return;
    }

    ST_ty_t *ity = c->sema->tys.prim[ST_ti64];
    ST_ty_t *bty = c->sema->tys.prim[ST_tbool];
    ST_ty_t *ptr_ty = ST_ty_ptr(&c->sema->tys, ety);

    i64 loop_key_storage;
    void *key = &loop_key_storage;
    ST_ir_write_var(c->cur, key, ST_ir_const_int(c->cur, ity, 0));

    ST_ir_block_t *begin = ST_ir_block_new(c->fn, "arrzero_begin");
    ST_ir_block_t *body = ST_ir_block_new(c->fn, "arrzero_body");
    ST_ir_block_t *end = ST_ir_block_new(c->fn, "arrzero_end");

    ST_ir_term_br(c->cur, begin, line, col);
    c->cur = begin;

    ST_ir_inst_t *i_v = ST_ir_read_var(c->cur, key, ity);
    ST_ir_inst_t *count_v = ST_ir_const_int(c->cur, ity, (i64)aty->count);
    ST_ir_inst_t *cond = ST_ir_binop(c->cur, ST_IR_ICMP_SLT, bty, i_v, count_v, line, col);
    ST_ir_term_condbr(c->cur, cond, body, end, line, col);
    ST_ir_block_seal(body);
    c->cur = body;

    ST_ir_inst_t *i_v2 = ST_ir_read_var(c->cur, key, ity);
    ST_ir_inst_t *elem_base = ST_ir_addr(c->cur, ptr_ty, base, i_v2, esz, off, line, col);
    ST_lower_array_elem_zero(c, elem_base, ety, line, col);

    ST_ir_inst_t *next =
        ST_ir_binop(c->cur, ST_IR_ADD, ity, i_v2, ST_ir_const_int(c->cur, ity, 1), line, col);
    ST_ir_write_var(c->cur, key, next);
    ST_ir_term_br(c->cur, begin, line, col);

    ST_ir_block_seal(begin);
    ST_ir_block_seal(end);
    c->cur = end;
}

static void ST_lower_dyn_array_zero(ST_lower_ctx_t *c, ST_ir_inst_t *base, i32 off, ST_ty_t *aty,
                                    u32 line, u32 col) {
    ST_forrange(0, aty->fields.count) {
        ST_ty_field_t *f = &aty->fields.items[i];
        ST_ir_inst_t *fp = ST_lower_field_ptr(c, base, off + (i32)f->offset, f->ty, line, col);
        ST_ir_inst_t *z = ST_ty_is_float(f->ty) ? ST_ir_const_float(c->cur, f->ty, 0.0)
                                                : ST_ir_const_int(c->cur, f->ty, 0);
        ST_ir_store(c->cur, f->ty, fp, z, line, col);
    }
}

static void ST_lower_fields_copy(ST_lower_ctx_t *c, ST_ir_inst_t *dst, i32 doff, ST_ir_inst_t *src,
                                 i32 soff, ST_ty_t *sty, u32 line, u32 col) {
    ST_forrange(0, sty->fields.count) {
        ST_ty_field_t *f = &sty->fields.items[i];
        ST_ir_inst_t *sp = ST_lower_field_ptr(c, src, soff + (i32)f->offset, f->ty, line, col);
        ST_ir_inst_t *v = ST_ir_load(c->cur, f->ty, sp, line, col);
        ST_ir_inst_t *dp = ST_lower_field_ptr(c, dst, doff + (i32)f->offset, f->ty, line, col);
        ST_ir_store(c->cur, f->ty, dp, v, line, col);
    }
}

static void ST_lower_struct_zero(ST_lower_ctx_t *c, ST_ir_inst_t *base, i32 off, ST_ty_t *st,
                                 u32 line, u32 col) {
    ST_forrange(0, st->fields.count) {
        ST_ty_field_t *f = &st->fields.items[i];
        i32 foff = off + (i32)f->offset;
        if (f->ty->kind == ST_TY_STRUCT) {
            ST_lower_struct_zero(c, base, foff, f->ty, line, col);
        } else if (f->ty->kind == ST_TY_ARRAY) {
            ST_lower_array_zero(c, base, foff, f->ty, line, col);
        } else if (f->ty->kind == ST_TY_DYN_ARRAY || f->ty->kind == ST_TY_SLICE) {
            ST_lower_dyn_array_zero(c, base, foff, f->ty, line, col);
        } else if (f->ty->kind == ST_TY_TAG_UNION) {
            ST_lower_raw_zero(c, base, foff, f->ty->size, line, col);
        } else if (f->ty->kind == ST_TY_STRING) {
            ST_ty_t *dty = ST_ty_ptr(&c->sema->tys, c->sema->tys.prim[ST_tchar]);
            // The length is a full 64-bit field; zeroing only 32 bits left stack garbage in the
            // upper half, so a "zero" string could report an enormous length.
            ST_ty_t *lty = c->sema->tys.prim[ST_ti64];

            ST_ir_inst_t *fp = ST_lower_field_ptr(c, base, foff, dty, line, col);
            ST_ir_store(c->cur, dty, fp, ST_ir_const_int(c->cur, dty, 0), line, col);

            fp = ST_lower_field_ptr(c, base, foff + 8, lty, line, col);
            ST_ir_store(c->cur, lty, fp, ST_ir_const_int(c->cur, lty, 0), line, col);
        } else if (ST_lower_ty_is_scalar(f->ty)) {
            ST_ir_inst_t *fp = ST_lower_field_ptr(c, base, foff, f->ty, line, col);
            ST_ir_inst_t *z = ST_ty_is_float(f->ty) ? ST_ir_const_float(c->cur, f->ty, 0.0)
                                                    : ST_ir_const_int(c->cur, f->ty, 0);
            ST_ir_store(c->cur, f->ty, fp, z, line, col);
        }

        else {
            ST_diag_error(&c->diag, line, col,
                          "internal: field '" ST_sv_fmt "' has a type that isn't "
                          "lowered yet (arrays in structs come later)",
                          ST_sv_args(f->name));
        }
    }
}

static void ST_lower_raw_zero(ST_lower_ctx_t *c, ST_ir_inst_t *base, i32 off, u32 size, u32 line,
                              u32 col) {
    u32 at = 0;
    u32 widths[4] = {8, 4, 2, 1};
    ST_ty_t *tys[4] = {c->sema->tys.prim[ST_ti64], c->sema->tys.prim[ST_ti32],
                       c->sema->tys.prim[ST_ti16], c->sema->tys.prim[ST_ti8]};
    for (u32 w = 0; w < 4; w++) {
        while (at + widths[w] <= size) {
            ST_ir_inst_t *p = ST_lower_field_ptr(c, base, off + (i32)at, tys[w], line, col);
            ST_ir_store(c->cur, tys[w], p, ST_ir_const_int(c->cur, tys[w], 0), line, col);
            at += widths[w];
        }
    }
}

static void ST_lower_raw_copy(ST_lower_ctx_t *c, ST_ir_inst_t *dst, i32 doff, ST_ir_inst_t *src,
                              i32 soff, u32 size, u32 line, u32 col) {
    ST_ty_t *chunk_ty = c->sema->tys.prim[ST_ti64];
    u32 off = 0;
    while (off + 8 <= size) {
        ST_ir_inst_t *sp = ST_lower_field_ptr(c, src, soff + (i32)off, chunk_ty, line, col);
        ST_ir_inst_t *v = ST_ir_load(c->cur, chunk_ty, sp, line, col);
        ST_ir_inst_t *dp = ST_lower_field_ptr(c, dst, doff + (i32)off, chunk_ty, line, col);
        ST_ir_store(c->cur, chunk_ty, dp, v, line, col);
        off += 8;
    }
    u32 remaining = size - off;
    if (remaining >= 4) {
        ST_ty_t *t32 = c->sema->tys.prim[ST_ti32];
        ST_ir_inst_t *sp = ST_lower_field_ptr(c, src, soff + (i32)off, t32, line, col);
        ST_ir_inst_t *v = ST_ir_load(c->cur, t32, sp, line, col);
        ST_ir_inst_t *dp = ST_lower_field_ptr(c, dst, doff + (i32)off, t32, line, col);
        ST_ir_store(c->cur, t32, dp, v, line, col);
        off += 4;
        remaining -= 4;
    }
    if (remaining >= 2) {
        ST_ty_t *t16 = c->sema->tys.prim[ST_ti16];
        ST_ir_inst_t *sp = ST_lower_field_ptr(c, src, soff + (i32)off, t16, line, col);
        ST_ir_inst_t *v = ST_ir_load(c->cur, t16, sp, line, col);
        ST_ir_inst_t *dp = ST_lower_field_ptr(c, dst, doff + (i32)off, t16, line, col);
        ST_ir_store(c->cur, t16, dp, v, line, col);
        off += 2;
        remaining -= 2;
    }
    if (remaining >= 1) {
        ST_ty_t *t8 = c->sema->tys.prim[ST_ti8];
        ST_ir_inst_t *sp = ST_lower_field_ptr(c, src, soff + (i32)off, t8, line, col);
        ST_ir_inst_t *v = ST_ir_load(c->cur, t8, sp, line, col);
        ST_ir_inst_t *dp = ST_lower_field_ptr(c, dst, doff + (i32)off, t8, line, col);
        ST_ir_store(c->cur, t8, dp, v, line, col);
    }
}

static void ST_lower_struct_copy(ST_lower_ctx_t *c, ST_ir_inst_t *dst, i32 doff, ST_ir_inst_t *src,
                                 i32 soff, ST_ty_t *st, u32 line, u32 col) {
    ST_forrange(0, st->fields.count) {
        ST_ty_field_t *f = &st->fields.items[i];
        if (f->ty->kind == ST_TY_STRUCT) {
            ST_lower_struct_copy(c, dst, doff + (i32)f->offset, src, soff + (i32)f->offset, f->ty,
                                 line, col);
        } else if (f->ty->kind == ST_TY_ARRAY) {
            ST_lower_array_copy(c, dst, doff + (i32)f->offset, src, soff + (i32)f->offset, f->ty,
                                line, col);
        } else if (f->ty->kind == ST_TY_TAG_UNION || f->ty->kind == ST_TY_SLICE ||
                   f->ty->kind == ST_TY_DYN_ARRAY) {
            ST_lower_raw_copy(c, dst, doff + (i32)f->offset, src, soff + (i32)f->offset, f->ty->size,
                              line, col);
        } else if (f->ty->kind == ST_TY_STRING) {
            ST_ir_inst_t *sp = ST_lower_field_ptr(c, src, soff + (i32)f->offset, f->ty, line, col);
            ST_ir_inst_t *dp = ST_lower_field_ptr(c, dst, doff + (i32)f->offset, f->ty, line, col);
            ST_lower_string_copy(c, dp, sp, line, col);
        } else if (ST_lower_ty_is_scalar(f->ty)) {
            ST_ir_inst_t *sp = ST_lower_field_ptr(c, src, soff + (i32)f->offset, f->ty, line, col);
            ST_ir_inst_t *v = ST_ir_load(c->cur, f->ty, sp, line, col);
            ST_ir_inst_t *dp = ST_lower_field_ptr(c, dst, doff + (i32)f->offset, f->ty, line, col);
            ST_ir_store(c->cur, f->ty, dp, v, line, col);
        } else {
            ST_diag_error(&c->diag, line, col,
                          "internal: field '" ST_sv_fmt "' has a type that isn't "
                          "lowered yet",
                          ST_sv_args(f->name));
        }
    }
}

static ST_ty_t *ST_lower_union_payload_ty(ST_lower_ctx_t *c, ST_ty_t *ut, u32 idx) {
    if (idx < ut->variant_tys.count) {
        return ut->variant_tys.items[idx];
    }

    ST_variant_spec_t *v = &ut->decl->tag_union.variants.items[idx];
    return v->payload ? ST_lower_tyexpr(c, v->payload) : NULL;
}

static ST_ir_inst_t *ST_lower_agg_eq(ST_lower_ctx_t *c, ST_ir_inst_t *la, i32 lo, ST_ir_inst_t *ra,
                                     i32 ro, ST_ty_t *ty, ST_ty_t *boolty, u32 line, u32 col);

static ST_ir_inst_t *ST_lower_union_eq(ST_lower_ctx_t *c, ST_ir_inst_t *la, i32 lo, ST_ir_inst_t *ra,
                                       i32 ro, ST_ty_t *ut, ST_ty_t *boolty, u32 line, u32 col) {
    ST_ty_t *tagty = c->sema->tys.prim[ST_ti64];
    ST_ir_inst_t *ltag = ST_ir_load(c->cur, tagty, ST_lower_field_ptr(c, la, lo, tagty, line, col), line, col);
    ST_ir_inst_t *rtag = ST_ir_load(c->cur, tagty, ST_lower_field_ptr(c, ra, ro, tagty, line, col), line, col);
    ST_ir_inst_t *tag_eq = ST_ir_binop(c->cur, ST_IR_ICMP_EQ, boolty, ltag, rtag, line, col);

    u32 nvar = ut->decl ? ut->decl->tag_union.variants.count : 0;
    u32 last = 0;
    b8 any_payload = 0;

    ST_forrange(0, nvar) {
        if (ST_lower_union_payload_ty(c, ut, i)) {
            any_payload = 1;
            last = i;
        }
    }

    if (!any_payload) return tag_eq;

    void *key = ST_arena_push(c->arena, 1);
    ST_ir_block_t *disp_b = ST_ir_block_new(c->fn, "union_eq_dis");
    ST_ir_block_t *join_b = ST_ir_block_new(c->fn, "union_eq_end");

    ST_ir_write_var(c->cur, key, tag_eq);
    ST_ir_term_condbr(c->cur, tag_eq, disp_b, join_b, line, col);
    ST_ir_block_seal(disp_b);

    c->cur = disp_b;
    ST_ir_write_var(c->cur, key, ST_ir_const_int(c->cur, boolty, 1));
    ST_forrange(0, nvar) {
        ST_ty_t *pt = ST_lower_union_payload_ty(c, ut, i);
        if (!pt) continue;

        ST_ir_block_t *var_b = ST_ir_block_new(c->fn, "union_eq_var");
        ST_ir_block_t *next_b = i == last ? join_b : ST_ir_block_new(c->fn, "union_eq_next");
        ST_ir_inst_t *is_v = ST_ir_binop(c->cur, ST_IR_ICMP_EQ, boolty, ltag,
                                         ST_ir_const_int(c->cur, tagty, (i64)i), line, col);
        ST_ir_term_condbr(c->cur, is_v, var_b, next_b, line, col);
        ST_ir_block_seal(var_b);

        c->cur = var_b;
        ST_ir_inst_t *pe = ST_lower_agg_eq(c, la, lo + 8, ra, ro + 8, pt, boolty, line, col);
        ST_ir_write_var(c->cur, key, pe);
        if (!ST_ir_block_is_terminated(c->cur))
            ST_ir_term_br(c->cur, join_b, line, col);

        if (next_b != join_b) {
            ST_ir_block_seal(next_b);
            c->cur = next_b;
        }
    }

    ST_ir_block_seal(join_b);
    c->cur = join_b;
    return ST_ir_read_var(c->cur, key, boolty);
}

// Structural equality of two aggregates stored at (la + lo) and (ra + ro).
static ST_ir_inst_t *ST_lower_agg_eq(ST_lower_ctx_t *c, ST_ir_inst_t *la, i32 lo, ST_ir_inst_t *ra,
                                     i32 ro, ST_ty_t *ty, ST_ty_t *boolty, u32 line, u32 col) {
    ST_ir_inst_t *acc = ST_ir_const_int(c->cur, boolty, 1);
    if (ty->kind == ST_TY_STRUCT) {
        ST_forrange(0, ty->fields.count) {
            ST_ty_field_t *f = &ty->fields.items[i];
            ST_ir_inst_t *e = ST_lower_agg_eq(c, la, lo + (i32)f->offset, ra, ro + (i32)f->offset,
                                              f->ty, boolty, line, col);
            acc = ST_ir_binop(c->cur, ST_IR_AND, boolty, acc, e, line, col);
        }
        return acc;
    }
    if (ty->kind == ST_TY_ARRAY) {
        u32 esz = ty->inner->size;
        ST_forrange(0, ty->count) {
            ST_ir_inst_t *e = ST_lower_agg_eq(c, la, lo + (i32)(i * esz), ra, ro + (i32)(i * esz),
                                              ty->inner, boolty, line, col);
            acc = ST_ir_binop(c->cur, ST_IR_AND, boolty, acc, e, line, col);
        }
        return acc;
    }
    if (ty->kind == ST_TY_STRING) {
        ST_ir_inst_t *args[2];
        args[0] = ST_lower_field_ptr(c, la, lo, ty, line, col);
        args[1] = ST_lower_field_ptr(c, ra, ro, ty, line, col);
        return ST_ir_call(c->cur, boolty, ST_cstr_to_str("st_string_eq"), NULL, args, 2, line, col);
    }
    if (ST_lower_ty_is_scalar(ty)) {
        ST_ir_inst_t *lv = ST_ir_load(c->cur, ty, ST_lower_field_ptr(c, la, lo, ty, line, col), line, col);
        ST_ir_inst_t *rv = ST_ir_load(c->cur, ty, ST_lower_field_ptr(c, ra, ro, ty, line, col), line, col);
        return ST_ir_binop(c->cur, ST_ty_is_float(ty) ? ST_IR_FCMP_EQ : ST_IR_ICMP_EQ, boolty, lv, rv,
                           line, col);
    }
    if (ty->kind == ST_TY_TAG_UNION) {
        return ST_lower_union_eq(c, la, lo, ra, ro, ty, boolty, line, col);
    }

    ST_diag_error(&c->diag, line, col,
                  "internal: '==' on this field type (slice, dynamic array or %s) isn't lowered yet",
                  ST_keyword_names[ST_kunion]);
    return acc;
}

static ST_ir_inst_t *ST_lower_agg_operand_addr(ST_lower_ctx_t *c, ST_expr_t *e) {
    if (e->kind == ST_EX_STRUCT_LIT && e->ty && e->ty->kind == ST_TY_STRUCT)
        return ST_lower_struct_addr(c, e, e->ty);
    if (ST_lower_is_union_construct(e))
        return ST_lower_union_construct_addr(c, e);
    return ST_lower_lvalue_addr(c, e);
}

static void ST_lower_bracket_lit_into(ST_lower_ctx_t *c, ST_ir_inst_t *slot, ST_ty_t *slice_ty,
                                      ST_expr_t *lit) {
    u32 count = lit->struct_lit.inits.count;
    ST_ty_t *ety = slice_ty->inner;

    ST_ir_inst_t *arr_addr = NULL;
    if (count > 0) {
        ST_ty_t *arr_ty = ST_ty_array(&c->sema->tys, ety, count);
        arr_addr = ST_ir_alloca(c->fn, &c->sema->tys, arr_ty, (ST_string_t){0}, lit->line, lit->col);
        ST_lower_array_lit_into(c, arr_addr, 0, arr_ty, lit);
    }

    ST_ty_t *ptr_ty = ST_ty_ptr(&c->sema->tys, ety);
    ST_ir_inst_t *ptr_field = ST_lower_field_ptr(c, slot, 0, ptr_ty, lit->line, lit->col);
    ST_ir_store(c->cur, ptr_ty, ptr_field,
               arr_addr ? arr_addr : ST_ir_const_int(c->cur, ptr_ty, 0), lit->line, lit->col);

    ST_ty_t *len_ty = c->sema->tys.prim[ST_ti64];
    ST_ir_inst_t *len_field = ST_lower_field_ptr(c, slot, 8, len_ty, lit->line, lit->col);
    ST_ir_store(c->cur, len_ty, len_field, ST_ir_const_int(c->cur, len_ty, (i64)count), lit->line,
               lit->col);
}

static void ST_lower_struct_lit_into(ST_lower_ctx_t *c, ST_ir_inst_t *base, i32 off, ST_ty_t *st,
                                     ST_expr_t *lit) {
    ST_forrange(0, lit->struct_lit.inits.count) {
        ST_field_init_t *fi = &lit->struct_lit.inits.items[i];
        ST_ty_t *fty = NULL;
        u32 foff = 0;

        if (fi->name.len) {
            if (!ST_lower_field_find(st, fi->name, &fty, &foff))
                continue;
        } else {
            if (i >= st->fields.count)
                break;
            fty = st->fields.items[i].ty;
            foff = st->fields.items[i].offset;
        }

        if (fty->kind == ST_TY_STRUCT) {
            if (fi->value->kind == ST_EX_STRUCT_LIT)
                ST_lower_struct_lit_into(c, base, off + (i32)foff, fty, fi->value);
            else {
                ST_ir_inst_t *src = ST_lower_lvalue_addr(c, fi->value);
                if (src)
                    ST_lower_struct_copy(c, base, off + (i32)foff, src, 0, fty, fi->value->line,
                                         fi->value->col);
            }
        } else if (fty->kind == ST_TY_ARRAY) {
            if (fi->value->kind == ST_EX_STRUCT_LIT)
                ST_lower_array_lit_into(c, base, off + (i32)foff, fty, fi->value);
            else {
                ST_ir_inst_t *src = ST_lower_lvalue_addr(c, fi->value);
                if (src)
                    ST_lower_array_copy(c, base, off + (i32)foff, src, 0, fty, fi->value->line,
                                        fi->value->col);
            }
        } else if (fty->kind == ST_TY_TAG_UNION || fty->kind == ST_TY_SLICE ||
                   fty->kind == ST_TY_DYN_ARRAY) {
            ST_lower_value_into(c, base, off + (i32)foff, fty, fi->value);
        } else if (fty->kind == ST_TY_STRING) {
            ST_ir_inst_t *src = ST_lower_string_addr(c, fi->value);
            ST_ir_inst_t *dp =
                ST_lower_field_ptr(c, base, off + (i32)foff, fty, fi->value->line, fi->value->col);
            ST_lower_string_copy(c, dp, src, fi->value->line, fi->value->col);
        }

        else if (ST_lower_ty_is_scalar(fty)) {
            ST_ir_inst_t *v = ST_lower_expr(c, fi->value);
            ST_ir_inst_t *fp =
                ST_lower_field_ptr(c, base, off + (i32)foff, fty, fi->value->line, fi->value->col);
            ST_ir_store(c->cur, fty, fp, v, fi->value->line, fi->value->col);
        } else {
            ST_diag_error(&c->diag, fi->value->line, fi->value->col,
                          "internal: this field type isn't lowered yet");
        }
    }
}

static void ST_lower_code_loc_into(ST_lower_ctx_t *c, ST_ir_inst_t *base, i32 off, ST_ty_t *st,
                                   ST_expr_t *e) {
    ST_ty_t *fty;
    u32 foff;

    if (ST_lower_field_find(st, ST_cstr_to_str("filename"), &fty, &foff)) {
        ST_ty_t *sptr_ty = ST_ty_ptr(&c->sema->tys, c->sema->tys.prim[ST_tstring]);
        u32 str_idx = ST_ir_module_intern_str(c->module, e->sval);
        ST_ir_inst_t *str_addr = ST_ir_const_str(c->cur, sptr_ty, str_idx);
        ST_ir_inst_t *fp = ST_lower_field_ptr(c, base, off + (i32)foff, fty, e->line, e->col);
        ST_lower_string_copy(c, fp, str_addr, e->line, e->col);
    }
    if (ST_lower_field_find(st, ST_cstr_to_str("line"), &fty, &foff)) {
        ST_ir_inst_t *fp = ST_lower_field_ptr(c, base, off + (i32)foff, fty, e->line, e->col);
        ST_ir_store(c->cur, fty, fp, ST_ir_const_int(c->cur, fty, (i64)e->line), e->line, e->col);
    }
    if (ST_lower_field_find(st, ST_cstr_to_str("column"), &fty, &foff)) {
        ST_ir_inst_t *fp = ST_lower_field_ptr(c, base, off + (i32)foff, fty, e->line, e->col);
        ST_ir_store(c->cur, fty, fp, ST_ir_const_int(c->cur, fty, (i64)e->col), e->line, e->col);
    }
}

static ST_ir_inst_t *ST_lower_struct_addr(ST_lower_ctx_t *c, ST_expr_t *e, ST_ty_t *st) {
    if (ST_lower_is_union_construct(e))
        return ST_lower_union_construct_addr(c, e);
    if (e->kind == ST_EX_STRUCT_LIT) {
        ST_ir_inst_t *slot = ST_ir_alloca(c->fn, &c->sema->tys, st, (ST_string_t){0}, e->line, e->col);
        if (st->kind == ST_TY_ARRAY)
            ST_lower_array_lit_into(c, slot, 0, st, e);
        else if (e->struct_lit.is_bracket_lit)
            ST_lower_bracket_lit_into(c, slot, st, e);
        else {
            ST_lower_struct_zero(c, slot, 0, st, e->line, e->col);
            ST_lower_struct_lit_into(c, slot, 0, st, e);
        }
        return slot;
    }
    if (e->kind == ST_EX_CODE_LOC) {
        ST_ir_inst_t *slot = ST_ir_alloca(c->fn, &c->sema->tys, st, (ST_string_t){0}, e->line, e->col);
        ST_lower_code_loc_into(c, slot, 0, st, e);
        return slot;
    }
    return ST_lower_lvalue_addr(c, e);
}

static ST_ty_t *ST_lower_abi_part_ty(ST_lower_ctx_t *c, ST_abi_part_kind_t kind) {
    switch (kind) {
        case ST_ABI_PART_F32:
            return c->sema->tys.prim[ST_tf32];
        case ST_ABI_PART_F64:
            return c->sema->tys.prim[ST_tf64];
        case ST_ABI_PART_I64:
            break;
    }
    return c->sema->tys.prim[ST_ti64];
}

static b8 ST_lower_arg_by_pointer(ST_lower_ctx_t *c, ST_ty_t *ty) {
    return ST_abi_classify_arg(c->abi, ty, 0).pass == ST_ABI_PASS_POINTER;
}

static ST_ir_inst_t *ST_lower_load_part(ST_lower_ctx_t *c, ST_ir_inst_t *addr, ST_ty_t *agg,
                                        ST_ty_t *pty, u32 part, u32 line, u32 col) {
    u32 off = part * 8;
    u32 rem = agg->size > off ? agg->size - off : 0;
    if (rem >= 8) {
        ST_ir_inst_t *fp = ST_lower_field_ptr(c, addr, (i32)off, pty, line, col);
        return ST_ir_load(c->cur, pty, fp, line, col);
    }

    ST_ty_t *i64t = c->sema->tys.prim[ST_ti64];
    ST_ir_inst_t *tmp = ST_ir_alloca(c->fn, &c->sema->tys, i64t, (ST_string_t){0}, line, col);
    ST_ir_store(c->cur, i64t, tmp, ST_ir_const_int(c->cur, i64t, 0), line, col);

    ST_ty_t *chunk[3] = {c->sema->tys.prim[ST_tu32], c->sema->tys.prim[ST_tu16],
                         c->sema->tys.prim[ST_tu8]};
    u32 width[3] = {4, 2, 1};
    u32 done = 0;
    for (u32 w = 0; w < 3; w++) {
        while (rem - done >= width[w]) {
            ST_ir_inst_t *sp = ST_lower_field_ptr(c, addr, (i32)(off + done), chunk[w], line, col);
            ST_ir_inst_t *dp = ST_lower_field_ptr(c, tmp, (i32)done, chunk[w], line, col);
            ST_ir_store(c->cur, chunk[w], dp, ST_ir_load(c->cur, chunk[w], sp, line, col), line,
                        col);
            done += width[w];
        }
    }

    ST_ir_inst_t *tp = ST_lower_field_ptr(c, tmp, 0, pty, line, col);
    return ST_ir_load(c->cur, pty, tp, line, col);
}

static void ST_lower_push_struct_arg(ST_lower_ctx_t *c, ST_ir_inst_t **out, u32 *count,
                                     ST_expr_t *e, ST_ty_t *st, b8 is_extern_call) {
    if (st->kind == ST_TY_STRING) {
        ST_lower_push_string_arg(c, out, count, e);
        return;
    }

    ST_abi_arg_t cls = ST_abi_classify_arg(c->abi, st, is_extern_call);
    ST_ir_inst_t *addr = ST_lower_struct_addr(c, e, st);
    if (!addr)
        return;

    if (cls.pass == ST_ABI_PASS_MEMORY) {
        out[(*count)++] = ST_ir_mem_arg(c->cur, addr, st, e->line, e->col);
        return;
    }
    if (cls.pass == ST_ABI_PASS_POINTER) {
        out[(*count)++] = addr;
        return;
    }

    for (u32 k = 0; k < cls.n_parts && k < 2; k++) {
        ST_ty_t *pty = ST_lower_abi_part_ty(c, cls.kinds[k]);
        out[(*count)++] = ST_lower_load_part(c, addr, st, pty, k, e->line, e->col);
    }
}

static void ST_lower_push_string_arg(ST_lower_ctx_t *c, ST_ir_inst_t **out, u32 *count,
                                     ST_expr_t *e) {
    ST_ir_inst_t *addr = ST_lower_string_addr(c, e);
    if (!addr)
        return;

    ST_ty_t *ptr_ty = ST_ty_ptr(&c->sema->tys, c->sema->tys.prim[ST_tchar]);
    ST_ty_t *len_ty = c->sema->tys.prim[ST_ti64];

    ST_ir_inst_t *ptr_field = ST_lower_field_ptr(c, addr, 0, ptr_ty, e->line, e->col);
    out[(*count)++] = ST_ir_load(c->cur, ptr_ty, ptr_field, e->line, e->col);

    ST_ir_inst_t *len_field = ST_lower_field_ptr(c, addr, 8, len_ty, e->line, e->col);
    out[(*count)++] = ST_ir_load(c->cur, len_ty, len_field, e->line, e->col);
}

static ST_ir_inst_t *ST_lower_short_and(ST_lower_ctx_t *c, ST_expr_t *e) {
    ST_ir_inst_t *l = ST_lower_expr(c, e->bin.l);
    if (!l)
        return NULL;
    void *key = (void *)e;
    ST_ir_write_var(c->cur, key, ST_ir_const_int(c->cur, e->ty, 0));
    ST_ir_block_t *rhs_b = ST_ir_block_new(c->fn, "and_rhs");
    ST_ir_block_t *join_b = ST_ir_block_new(c->fn, "and_end");

    ST_ir_term_condbr(c->cur, l, rhs_b, join_b, e->line, e->col);
    ST_ir_block_seal(rhs_b);

    c->cur = rhs_b;
    ST_ir_inst_t *r = ST_lower_expr(c, e->bin.r);
    if (!r)
        r = ST_ir_const_int(c->cur, e->ty, 0);
    ST_ir_write_var(c->cur, key, r);
    if (!ST_ir_block_is_terminated(c->cur))
        ST_ir_term_br(c->cur, join_b, e->line, e->col);

    ST_ir_block_seal(join_b);
    c->cur = join_b;
    if (join_b->preds.count == 0) {
        ST_ir_term_unreachable(join_b, e->line, e->col);
        return ST_ir_const_int(c->cur, e->ty, 0);
    }
    return ST_ir_read_var(c->cur, key, e->ty);
}

static ST_ir_inst_t *ST_lower_short_or(ST_lower_ctx_t *c, ST_expr_t *e) {
    ST_ir_inst_t *l = ST_lower_expr(c, e->bin.l);
    if (!l)
        return NULL;
    void *key = (void *)e;
    ST_ir_write_var(c->cur, key, ST_ir_const_int(c->cur, e->ty, 1));
    ST_ir_block_t *rhs_b = ST_ir_block_new(c->fn, "or_rhs");
    ST_ir_block_t *join_b = ST_ir_block_new(c->fn, "or_end");

    ST_ir_term_condbr(c->cur, l, join_b, rhs_b, e->line, e->col);
    ST_ir_block_seal(rhs_b);

    c->cur = rhs_b;
    ST_ir_inst_t *r = ST_lower_expr(c, e->bin.r);
    if (!r)
        r = ST_ir_const_int(c->cur, e->ty, 0);
    ST_ir_write_var(c->cur, key, r);
    if (!ST_ir_block_is_terminated(c->cur))
        ST_ir_term_br(c->cur, join_b, e->line, e->col);

    ST_ir_block_seal(join_b);
    c->cur = join_b;
    if (join_b->preds.count == 0) {
        ST_ir_term_unreachable(join_b, e->line, e->col);
        return ST_ir_const_int(c->cur, e->ty, 0);
    }
    return ST_ir_read_var(c->cur, key, e->ty);
}

// @note: ST_lower_bounds_check emits a runtime 'if idx >= len: trap' guard at
// the current insertion point. A single unsigned comparison covers both
// directions at once
static void ST_lower_bounds_check_op(ST_lower_ctx_t *c, ST_ir_op_t fail_op, ST_ir_inst_t *idx,
                                     ST_ir_inst_t *len, u32 line, u32 col) {
    ST_ty_t *i64ty = c->sema->tys.prim[ST_ti64];
    ST_ty_t *boolty = c->sema->tys.prim[ST_tbool];

    ST_ir_inst_t *idx64 =
        (idx->ty && idx->ty->size == 8) ? idx : ST_ir_cast(c->cur, i64ty, idx, line, col);
    ST_ir_inst_t *len64 =
        (len->ty && len->ty->size == 8) ? len : ST_ir_cast(c->cur, i64ty, len, line, col);

    ST_ir_inst_t *oob = ST_ir_binop(c->cur, fail_op, boolty, idx64, len64, line, col);

    ST_ir_block_t *fail_b = ST_ir_block_new(c->fn, "bounds_fail");
    ST_ir_block_t *ok_b = ST_ir_block_new(c->fn, "bounds_ok");
    ST_ir_term_condbr(c->cur, oob, fail_b, ok_b, line, col);

    ST_ir_block_seal(fail_b);
    c->cur = fail_b;

    u32 str_idx = ST_ir_module_intern_str(c->module, c->diag.file);
    // const_str yields the address of the interned {ptr, len} record, not of the
    // characters, so load the data pointer out of the record (field at offset 0).
    ST_ty_t *ptr_ty = ST_ty_ptr(&c->sema->tys, c->sema->tys.prim[ST_tchar]);
    ST_ty_t *sptr_ty = ST_ty_ptr(&c->sema->tys, c->sema->tys.prim[ST_tstring]);
    ST_ir_inst_t *file_rec = ST_ir_const_str(c->cur, sptr_ty, str_idx);
    ST_ir_inst_t *file_fld = ST_lower_field_ptr(c, file_rec, 0, ptr_ty, line, col);
    ST_ir_inst_t *file_ptr = ST_ir_load(c->cur, ptr_ty, file_fld, line, col);
    ST_ir_inst_t *file_len = ST_ir_const_int(c->cur, i64ty, (i64)c->diag.file.len);
    ST_ir_inst_t *line_v = ST_ir_const_int(c->cur, i64ty, (i64)line);
    ST_ir_inst_t *col_v = ST_ir_const_int(c->cur, i64ty, (i64)col);

    ST_ir_inst_t *args[6] = {idx64, len64, file_ptr, file_len, line_v, col_v};
    ST_ir_call(c->cur, NULL, ST_cstr_to_str((char *)"__st_bounds_fail"), NULL, args, 6, line, col);
    ST_ir_term_unreachable(c->cur, line, col);

    ST_ir_block_seal(ok_b);
    c->cur = ok_b;
}

static void ST_lower_bounds_check(ST_lower_ctx_t *c, ST_ir_inst_t *idx, ST_ir_inst_t *len,
                                  u32 line, u32 col) {
    ST_lower_bounds_check_op(c, ST_IR_ICMP_UGE, idx, len, line, col);
}

static ST_ir_inst_t *ST_lower_to_i64(ST_lower_ctx_t *c, ST_ir_inst_t *v, u32 line, u32 col) {
    ST_ty_t *i64ty = c->sema->tys.prim[ST_ti64];
    if (v->ty && v->ty->size == 8)
        return v;
    return ST_ir_cast(c->cur, i64ty, v, line, col);
}

static ST_ir_inst_t *ST_lower_slice_expr_addr(ST_lower_ctx_t *c, ST_expr_t *e) {
    ST_expr_t *b = e->index.base;
    ST_expr_t *range = e->index.index;
    ST_expr_t *hi_e = range->bin.r;
    b8 open_hi = ST_expr_is_open_end(hi_e);
    ST_ty_t *bt = b->ty;
    ST_ty_t *i64ty = c->sema->tys.prim[ST_ti64];
    ST_ir_inst_t *base = NULL;
    ST_ir_inst_t *len = NULL;
    ST_ty_t *ety = NULL;

    if (!bt || !e->ty)
        return NULL;

    if (bt->kind == ST_TY_PTR) {
        ety = bt->inner;
        base = ST_lower_expr(c, b);
    } else if (bt->kind == ST_TY_ARRAY) {
        ety = bt->inner;
        base = ST_lower_lvalue_addr(c, b);
        len = ST_ir_const_int(c->cur, i64ty, (i64)bt->count);
    } else if (bt->kind == ST_TY_SLICE || bt->kind == ST_TY_DYN_ARRAY ||
               bt->kind == ST_TY_STRING) {
        ety = bt->kind == ST_TY_STRING ? c->sema->tys.prim[ST_tchar] : bt->inner;
        ST_ir_inst_t *hdr = ST_lower_lvalue_addr(c, b);
        if (!hdr)
            return NULL;
        ST_ty_t *ptr_ty = ST_ty_ptr(&c->sema->tys, ety);
        ST_ir_inst_t *pf = ST_lower_field_ptr(c, hdr, 0, ptr_ty, e->line, e->col);
        base = ST_ir_load(c->cur, ptr_ty, pf, e->line, e->col);
        ST_ir_inst_t *lf = ST_lower_field_ptr(c, hdr, 8, i64ty, e->line, e->col);
        len = ST_ir_load(c->cur, i64ty, lf, e->line, e->col);
    } else {
        ST_diag_error(&c->diag, e->line, e->col, "internal: cannot slice this type");
        return NULL;
    }
    if (!base)
        return NULL;

    ST_ir_inst_t *lo = ST_lower_expr(c, range->bin.l);
    ST_ir_inst_t *hi = open_hi ? len : ST_lower_expr(c, hi_e);
    if (!lo || !hi)
        return NULL;
    lo = ST_lower_to_i64(c, lo, e->line, e->col);
    hi = ST_lower_to_i64(c, hi, e->line, e->col);

    if (len && !open_hi)
        ST_lower_bounds_check_op(c, ST_IR_ICMP_UGT, hi, len, e->line, e->col);
    ST_lower_bounds_check_op(c, ST_IR_ICMP_UGT, lo, hi, e->line, e->col);

    ST_ty_t *ptr_ty = ST_ty_ptr(&c->sema->tys, ety);
    u32 scale = ety->size ? ety->size : 1;
    ST_ir_inst_t *start = ST_ir_addr(c->cur, ptr_ty, base, lo, scale, 0, e->line, e->col);
    ST_ir_inst_t *count = ST_ir_binop(c->cur, ST_IR_SUB, i64ty, hi, lo, e->line, e->col);

    ST_ir_inst_t *slot = ST_ir_alloca(c->fn, &c->sema->tys, e->ty, (ST_string_t){0}, e->line, e->col);
    ST_ir_inst_t *sp = ST_lower_field_ptr(c, slot, 0, ptr_ty, e->line, e->col);
    ST_ir_store(c->cur, ptr_ty, sp, start, e->line, e->col);
    ST_ir_inst_t *sl = ST_lower_field_ptr(c, slot, 8, i64ty, e->line, e->col);
    ST_ir_store(c->cur, i64ty, sl, count, e->line, e->col);
    return slot;
}

#define ST_MAX_LOWER_DEPTH 512

static ST_ir_inst_t *ST_lower_lvalue_addr(ST_lower_ctx_t *c, ST_expr_t *e) {
    if (c->lower_depth >= ST_MAX_LOWER_DEPTH) {
        ST_diag_error(&c->diag, e->line, e->col, "expression nested too deeply");
        return ST_ir_const_int(c->cur, c->sema->tys.null_ptr, 0);
    }
    c->lower_depth++;
    ST_ir_inst_t *r = ST_lower_lvalue_addr_impl(c, e);
    c->lower_depth--;
    return r;
}

static ST_ir_inst_t *ST_lower_lvalue_addr_impl(ST_lower_ctx_t *c, ST_expr_t *e) {
    switch (e->kind) {
        case ST_EX_CAST: {
            ST_ty_t *anyty = c->sema->tys.prim[ST_tany];
            ST_ty_t *ot = e->cast.operand->ty;
            if (e->ty == anyty && ot != anyty)
                return ST_lower_box_any(c, e);
            if (ot == anyty && e->ty != anyty && !ST_lower_ty_is_scalar(e->ty))
                return ST_lower_unbox_any(c, e);
            ST_diag_error(&c->diag, e->line, e->col,
                          "internal: cannot take the address of this expression form yet");
            return NULL;
        }
        case ST_EX_CODE_LOC: {
            ST_ir_inst_t *slot =
                ST_ir_alloca(c->fn, &c->sema->tys, e->ty, (ST_string_t){0}, e->line, e->col);
            ST_lower_code_loc_into(c, slot, 0, e->ty, e);
            return slot;
        }
        case ST_EX_IDENT: {
            ST_lower_bind_t *bind = ST_lower_scope_find(c, e->name);
            if (!bind) {
                ST_ir_global_var_t *g = ST_ir_module_find_global(c->module, e->name);
                if (g) {
                    ST_ty_t *ptr_ty = ST_ty_ptr(&c->sema->tys, g->ty);
                    return ST_ir_global_addr(c->cur, ptr_ty, e->name, e->line, e->col);
                }
                ST_ht_generic_t key = {.tag = e->name.data, .size = e->name.len};
                ST_sym_t *sym = ST_ht_get(&c->sema->globals, key).tag;
                if (sym && sym->kind == ST_SYM_CONST && sym->decl && sym->decl->kind == ST_DE_CONST) {
                    ST_expr_t *cv = sym->decl->const_.value;
                    if (sym->t && sym->t->kind == ST_TY_STRUCT && cv->kind == ST_EX_STRUCT_LIT) {
                        return ST_lower_struct_addr(c, cv, sym->t);
                    }
                    ST_lower_ensure_const_global(c, sym);
                    ST_ty_t *ptr_ty = ST_ty_ptr(&c->sema->tys, sym->t);
                    return ST_ir_global_addr(c->cur, ptr_ty, sym->name, e->line, e->col);
                }
                ST_diag_error(&c->diag, e->line, e->col,
                              "internal: '" ST_sv_fmt "' is not a known local",
                              ST_sv_args(e->name));
                return NULL;
            }
            if (bind->kind != ST_BIND_ADDR) {
                ST_diag_error(&c->diag, e->line, e->col,
                              "internal: '" ST_sv_fmt "' has no memory address "
                              "(it was kept in SSA form)",
                              ST_sv_args(e->name));
                return NULL;
            }
            return bind->slot;
        }

        case ST_EX_UNARY:
            if (ST_string_eq_cstr(e->unary.op, "*"))
                return ST_lower_expr(c, e->unary.operand);
            break;
        // A string literal is a read-only {ptr, len} object. Generic instantiation
        // can substitute a literal for a string parameter, so `key.len` becomes
        // `"lit".len`; field access then needs the literal's address.
        case ST_EX_STR:
            return ST_lower_string_lit_addr(c, e);

        case ST_EX_STR_FROM_RAW:
            return ST_lower_str_from_raw_addr(c, e);

        case ST_EX_CALL:
            if (e->ty && (e->ty->kind == ST_TY_STRUCT || e->ty->kind == ST_TY_TAG_UNION ||
                         e->ty->kind == ST_TY_STRING || e->ty->kind == ST_TY_DYN_ARRAY ||
                         e->ty->kind == ST_TY_SLICE || e->ty->kind == ST_TY_ARRAY))
                return ST_lower_call(c, e);
            break;

        case ST_EX_FIELD: {
            ST_expr_t *b = e->field.base;
            ST_ty_t *bt = b->ty;
            ST_ir_inst_t *base;

            if (bt && bt->kind == ST_TY_PTR) {
                base = ST_lower_expr(c, b);
                bt = bt->inner;
            } else
                base = ST_lower_lvalue_addr(c, b);

            if (!base || !bt)
                return NULL;
            if (bt->kind == ST_TY_STRING) {
                if (ST_string_eq_cstr(e->field.name, "ptr"))
                    return ST_lower_field_ptr(c, base, 0, ST_ty_ptr(&c->sema->tys, c->sema->tys.prim[ST_tchar]),
                                              e->line, e->col);
                if (ST_string_eq_cstr(e->field.name, "len"))
                    return ST_lower_field_ptr(c, base, 8, c->sema->tys.prim[ST_ti64], e->line,
                                              e->col);
            }

            if (bt->kind == ST_TY_DYN_ARRAY || bt->kind == ST_TY_SLICE) {
                ST_ty_t *fty = NULL;
                u32 foff = 0;
                if (!ST_lower_field_find(bt, e->field.name, &fty, &foff)) {
                    ST_diag_error(&c->diag, e->line, e->col, "internal: unknown field '" ST_sv_fmt "'",
                                  ST_sv_args(e->field.name));
                    return NULL;
                }
                return ST_lower_field_ptr(c, base, (i32)foff, fty, e->line, e->col);
            }

            if (bt->kind == ST_TY_TAG_UNION) {
                if (ST_string_eq_cstr(e->field.name, "kind"))
                    return ST_lower_field_ptr(c, base, 0, c->sema->tys.prim[ST_ti64], e->line,
                                              e->col);
                ST_variant_specs_t *vs = &bt->decl->tag_union.variants;
                ST_forrange(0, vs->count) if (ST_string_eq(vs->items[i].name, e->field.name)) {
                    ST_ty_t *pty = ST_lower_tyexpr(c, vs->items[i].payload);
                    return ST_lower_field_ptr(c, base, 8, pty, e->line, e->col);
                }
                ST_diag_error(&c->diag, e->line, e->col,
                              "internal: unknown %s variant '" ST_sv_fmt "'", ST_keyword_names[ST_kunion],
                              ST_sv_args(e->field.name));
                return NULL;
            }

            if (bt->kind != ST_TY_STRUCT) {
                ST_diag_error(&c->diag, e->line, e->col,
                              "internal: field access on this type isn't lowered yet ");
                return NULL;
            }
            ST_ty_t *fty = NULL;
            u32 foff = 0;
            if (!ST_lower_field_find(bt, e->field.name, &fty, &foff)) {
                ST_diag_error(&c->diag, e->line, e->col, "internal: unknown field '" ST_sv_fmt "'",
                              ST_sv_args(e->field.name));
                return NULL;
            }
            return ST_lower_field_ptr(c, base, (i32)foff, fty, e->line, e->col);
        }
        case ST_EX_INDEX: {
            if (ST_expr_is_slice_range(e->index.index))
                return ST_lower_slice_expr_addr(c, e);
            ST_expr_t *b = e->index.base;
            ST_ty_t *bt = b->ty;
            ST_ir_inst_t *base;
            ST_ty_t *ety;
            ST_ir_inst_t *len_bound = NULL; // non-NULL => emit a runtime bounds check
            if (bt && bt->kind == ST_TY_PTR) {
                base = ST_lower_expr(c, b);
                ety = bt->inner;
            } else if (bt && bt->kind == ST_TY_ARRAY) {
                base = ST_lower_lvalue_addr(c, b);
                ety = bt->inner;
                // A compile-time-constant index that's out of range is
                // already caught with a proper diagnostic back in
                // ST_type_index (semantic analysis)
                i64 const_idx;
                if (!ST_const_eval(c->sema, e->index.index, &const_idx))
                    len_bound = ST_ir_const_int(c->cur, c->sema->tys.prim[ST_ti64],
                                                (i64)bt->count);
            } else if (bt && bt->kind == ST_TY_SLICE) {
                ST_ir_inst_t *slice_addr = ST_lower_lvalue_addr(c, b);
                if (!slice_addr)
                    return NULL;
                ety = bt->inner;
                ST_ty_t *ptr_fty = NULL, *len_fty = NULL;
                u32 ptr_foff = 0, len_foff = 0;
                if (!ST_lower_field_find(bt, ST_cstr_to_str((char *)"ptr"), &ptr_fty, &ptr_foff) ||
                    !ST_lower_field_find(bt, ST_cstr_to_str((char *)"len"), &len_fty, &len_foff)) {
                    ST_diag_error(&c->diag, e->line, e->col,
                                  "internal: slice missing ptr/len fields");
                    return NULL;
                }
                ST_ir_inst_t *ptr_field =
                    ST_lower_field_ptr(c, slice_addr, (i32)ptr_foff, ptr_fty, e->line, e->col);
                base = ST_ir_load(c->cur, ptr_fty, ptr_field, e->line, e->col);
                ST_ir_inst_t *len_field =
                    ST_lower_field_ptr(c, slice_addr, (i32)len_foff, len_fty, e->line, e->col);
                len_bound = ST_ir_load(c->cur, len_fty, len_field, e->line, e->col);
            } else if (bt && bt->kind == ST_TY_STRING) {
                // 'string' isn't backed by a general struct-field table the
                // way SLICE/DYN_ARRAY are
                ST_ir_inst_t *str_addr = ST_lower_lvalue_addr(c, b);
                if (!str_addr)
                    return NULL;
                ety = c->sema->tys.prim[ST_tchar];
                ST_ty_t *ptr_ty = ST_ty_ptr(&c->sema->tys, ety);
                ST_ty_t *len_ty = c->sema->tys.prim[ST_ti64];
                ST_ir_inst_t *ptr_field =
                    ST_lower_field_ptr(c, str_addr, 0, ptr_ty, e->line, e->col);
                base = ST_ir_load(c->cur, ptr_ty, ptr_field, e->line, e->col);
                ST_ir_inst_t *len_field =
                    ST_lower_field_ptr(c, str_addr, 8, len_ty, e->line, e->col);
                len_bound = ST_ir_load(c->cur, len_ty, len_field, e->line, e->col);
            } else {
                ST_diag_error(&c->diag, e->line, e->col,
                              "internal: cannot take the address or non scalar type");
                return NULL;
            }

            if (!base)
                return NULL;
            ST_ir_inst_t *idx = ST_lower_expr(c, e->index.index);
            if (!idx)
                return NULL;

            if (len_bound)
                ST_lower_bounds_check(c, idx, len_bound, e->line, e->col);

            ST_ty_t *pty = ST_ty_ptr(&c->sema->tys, ety);
            u32 scale = ety->size ? ety->size : 1;
            return ST_ir_addr(c->cur, pty, base, idx, scale, 0, e->line, e->col);
        } break;
        default:
            break;
    }

    ST_diag_error(&c->diag, e->line, e->col,
                  "internal: cannot take the address of this expression form yet");
    return NULL;
}

static ST_ir_op_t ST_lower_binop(ST_diag_t *diag, ST_expr_t *e, b8 is_f, b8 uns) {
    ST_string_t op = e->bin.op;
    if (ST_string_eq_cstr(op, "+"))
        return is_f ? ST_IR_FADD : ST_IR_ADD;
    if (ST_string_eq_cstr(op, "-"))
        return is_f ? ST_IR_FSUB : ST_IR_SUB;
    if (ST_string_eq_cstr(op, "*"))
        return is_f ? ST_IR_FMUL : ST_IR_MUL;
    if (ST_string_eq_cstr(op, "/"))
        return is_f ? ST_IR_FDIV : (uns ? ST_IR_UDIV : ST_IR_SDIV);
    if (ST_string_eq_cstr(op, "%"))
        return uns ? ST_IR_UREM : ST_IR_SREM;
    if (ST_string_eq_cstr(op, "&"))
        return ST_IR_AND;
    if (ST_string_eq_cstr(op, "|"))
        return ST_IR_OR;
    if (ST_string_eq_cstr(op, "^"))
        return ST_IR_XOR;
    if (ST_string_eq_cstr(op, "<<"))
        return ST_IR_SHL;
    if (ST_string_eq_cstr(op, ">>"))
        return uns ? ST_IR_LSHR : ST_IR_ASHR;
    if (ST_string_eq_cstr(op, "=="))
        return is_f ? ST_IR_FCMP_EQ : ST_IR_ICMP_EQ;
    if (ST_string_eq_cstr(op, "!="))
        return is_f ? ST_IR_FCMP_NE : ST_IR_ICMP_NE;
    if (ST_string_eq_cstr(op, "<"))
        return is_f ? ST_IR_FCMP_LT : (uns ? ST_IR_ICMP_ULT : ST_IR_ICMP_SLT);
    if (ST_string_eq_cstr(op, "<="))
        return is_f ? ST_IR_FCMP_LE : (uns ? ST_IR_ICMP_ULE : ST_IR_ICMP_SLE);
    if (ST_string_eq_cstr(op, ">"))
        return is_f ? ST_IR_FCMP_GT : (uns ? ST_IR_ICMP_UGT : ST_IR_ICMP_SGT);
    if (ST_string_eq_cstr(op, ">="))
        return is_f ? ST_IR_FCMP_GE : (uns ? ST_IR_ICMP_UGE : ST_IR_ICMP_SGE);
    ST_diag_error(diag, e->line, e->col, "internal: unsupported binary operator '" ST_sv_fmt "'",
                  ST_sv_args(op));
    return ST_IR_ADD;
}

static ST_ir_op_t ST_lower_compound_op(ST_diag_t *diag, ST_string_t op, u32 line, u32 col,
                                       b8 is_f, b8 uns) {
    if (ST_string_eq_cstr(op, "+="))
        return is_f ? ST_IR_FADD : ST_IR_ADD;
    if (ST_string_eq_cstr(op, "-="))
        return is_f ? ST_IR_FSUB : ST_IR_SUB;
    if (ST_string_eq_cstr(op, "*="))
        return is_f ? ST_IR_FMUL : ST_IR_MUL;
    if (ST_string_eq_cstr(op, "/="))
        return is_f ? ST_IR_FDIV : (uns ? ST_IR_UDIV : ST_IR_SDIV);
    if (ST_string_eq_cstr(op, "%="))
        return uns ? ST_IR_UREM : ST_IR_SREM;
    if (ST_string_eq_cstr(op, "&="))
        return ST_IR_AND;
    if (ST_string_eq_cstr(op, "|="))
        return ST_IR_OR;
    if (ST_string_eq_cstr(op, "^="))
        return ST_IR_XOR;
    if (ST_string_eq_cstr(op, "<<="))
        return ST_IR_SHL;
    if (ST_string_eq_cstr(op, ">>="))
        return uns ? ST_IR_LSHR : ST_IR_ASHR;
    ST_diag_error(diag, line, col, "internal: unsupported compound-assign operator '" ST_sv_fmt "'",
                  ST_sv_args(op));
    return ST_IR_ADD;
}

static void ST_lower_const_struct_fields(ST_lower_ctx_t *c, ST_ir_global_var_t *g, ST_ty_t *sty,
                                         ST_expr_t *lit, u32 base_off) {
    ST_forrange(0, lit->struct_lit.inits.count) {
        ST_field_init_t *fi = &lit->struct_lit.inits.items[i];
        ST_ty_t *fty = NULL;
        u32 foff = 0;
        if (fi->name.len) {
            ST_forrange(0, sty->fields.count) if (ST_string_eq(sty->fields.items[i].name, fi->name)) {
                fty = sty->fields.items[i].ty;
                foff = sty->fields.items[i].offset;
                break;
            }
        } else if (i < sty->fields.count) {
            fty = sty->fields.items[i].ty;
            foff = sty->fields.items[i].offset;
        }
        if (!fty)
            continue;
        if (fi->value->kind == ST_EX_STRUCT_LIT && fty->kind == ST_TY_STRUCT) {
            ST_lower_const_struct_fields(c, g, fty, fi->value, base_off + foff);
            continue;
        }
        if (fty->kind == ST_TY_FN && fi->value->kind == ST_EX_IDENT) {
            ST_ir_global_add_field_fn_ref(c->arena, g, base_off + foff, fty->size,
                                          fi->value->name);
            continue;
        }
        // A pointer field initialized to '&some_global' (e.g. a trait witness's
        // synthesized 'self = &instance;') needs a relocation to that global's
        // address, not a folded int/float.
        if (fty->kind == ST_TY_PTR && fi->value->kind == ST_EX_UNARY &&
            ST_string_eq_cstr(fi->value->unary.op, "&") &&
            fi->value->unary.operand->kind == ST_EX_IDENT) {
            ST_ir_global_add_field_fn_ref(c->arena, g, base_off + foff, fty->size,
                                          fi->value->unary.operand->name);
            continue;
        }
        if (fty->kind == ST_TY_STRUCT && fi->value->kind == ST_EX_IDENT) {
            ST_ht_generic_t ikey = {.tag = fi->value->name.data, .size = fi->value->name.len};
            ST_sym_t *isym = ST_ht_get(&c->sema->globals, ikey).tag;
            ST_expr_t *icv = NULL;
            if (isym && isym->decl) {
                if (isym->decl->kind == ST_DE_CONST)
                    icv = isym->decl->const_.value;
                else if (isym->decl->kind == ST_DE_GLOBAL)
                    icv = isym->decl->global_.init;
            }
            if (icv && icv->kind == ST_EX_STRUCT_LIT) {
                ST_lower_const_struct_fields(c, g, fty, icv, base_off + foff);
                continue;
            }
            ST_diag_error(&c->diag, fi->value->line, fi->value->col,
                          "internal: field '" ST_sv_fmt "' references '" ST_sv_fmt
                          "' which isn't a constant struct literal",
                          ST_sv_args(fi->name), ST_sv_args(fi->value->name));
            continue;
        }
        if (fty->kind == ST_TY_STRING || fty->kind == ST_TY_ARRAY || fty->kind == ST_TY_SLICE) {
            ST_lower_const_value(c, g, fty, fi->value, base_off + foff);
            continue;
        }
        b8 is_float = ST_ty_is_float(fty);
        i64 iv = 0;
        f64 fv = 0.0;
        if (is_float) {
            fv = fi->value->kind == ST_EX_FLOAT ? fi->value->fval : 0.0;
        } else if (!ST_const_eval(c->sema, fi->value, &iv)) {
            ST_diag_error(&c->diag, fi->value->line, fi->value->col,
                          "internal: field '" ST_sv_fmt "' of this constant isn't a "
                          "compile-time integer/float constant",
                          ST_sv_args(fi->name));
            continue;
        }
        ST_ir_global_add_field_init(c->arena, g, base_off + foff, fty->size, is_float, iv, fv);
    }
}

static f64 ST_lower_const_float(ST_expr_t *v) {
    if (v->kind == ST_EX_FLOAT)
        return v->fval;
    if (v->kind == ST_EX_INT)
        return (f64)v->ival;
    if (v->kind == ST_EX_UNARY && ST_string_eq_cstr(v->unary.op, "-"))
        return -ST_lower_const_float(v->unary.operand);
    return 0.0;
}

static u32 ST_lower_hidden_global_seq;

typedef struct {
    ST_string_t name;
    ST_ty_t *ty;
    ST_expr_t *lit;
} ST_lower_pending_global_t;

typedef struct {
    ST_lower_pending_global_t *items;
    u32 count, capacity;
} ST_lower_pending_globals_t;

static ST_lower_pending_globals_t ST_lower_pending_globals;

static void ST_lower_flush_pending_globals(ST_lower_ctx_t *c) {
    while (ST_lower_pending_globals.count) {
        ST_lower_pending_global_t p =
            ST_lower_pending_globals.items[--ST_lower_pending_globals.count];
        ST_ir_module_add_global(c->module, p.name, p.ty, 0, 0, 0, 0, 0.0);
        ST_ir_global_var_t *backing = ST_ir_module_find_global(c->module, p.name);
        ST_lower_const_value(c, backing, p.ty, p.lit, 0);
    }
}

static void ST_lower_const_value(ST_lower_ctx_t *c, ST_ir_global_var_t *g, ST_ty_t *ty,
                                 ST_expr_t *v, u32 off) {
    if (ty->kind == ST_TY_STRING && v->kind == ST_EX_STR) {
        u32 idx = ST_ir_module_intern_str(c->module, v->sval);
        ST_ir_global_add_field_str_ref(c->arena, g, off, 8, idx);
        ST_ir_global_add_field_init(c->arena, g, off + 8, 8, 0, (i64)v->sval.len, 0.0);
        return;
    }
    if (ty->kind == ST_TY_STRUCT && v->kind == ST_EX_STRUCT_LIT) {
        ST_lower_const_struct_fields(c, g, ty, v, off);
        return;
    }
    if (ty->kind == ST_TY_ARRAY && v->kind == ST_EX_STRUCT_LIT) {
        u32 esz = ty->inner->size;
        ST_forrange(0, v->struct_lit.inits.count)
            ST_lower_const_value(c, g, ty->inner, v->struct_lit.inits.items[i].value,
                                 off + (u32)i * esz);
        return;
    }
    if (ty->kind == ST_TY_SLICE && v->kind == ST_EX_STRUCT_LIT) {
        u32 n = v->struct_lit.inits.count;
        if (n == 0) {
            ST_ir_global_add_field_init(c->arena, g, off, 8, 0, 0, 0.0);
            ST_ir_global_add_field_init(c->arena, g, off + 8, 8, 0, 0, 0.0);
            return;
        }
        char nm[64];
        int len = snprintf(nm, sizeof(nm), "__st_slice_data_%u", ST_lower_hidden_global_seq++);
        u8 *buf = ST_arena_push(c->arena, (u32)len);
        memcpy(buf, nm, (u32)len);
        ST_string_t gname = {.data = buf, .len = (u32)len};
        ST_ty_t *arr_ty = ST_ty_array(&c->sema->tys, ty->inner, n);
        ST_lower_pending_global_t pend = {.name = gname, .ty = arr_ty, .lit = v};
        ST_da_append_arena(c->arena, &ST_lower_pending_globals, pend);
        ST_ir_global_add_field_fn_ref(c->arena, g, off, 8, gname);
        ST_ir_global_add_field_init(c->arena, g, off + 8, 8, 0, (i64)n, 0.0);
        return;
    }
    if (ST_ty_is_float(ty)) {
        ST_ir_global_add_field_init(c->arena, g, off, ty->size, 1, 0, ST_lower_const_float(v));
        return;
    }
    i64 iv = 0;
    if (!ST_const_eval(c->sema, v, &iv)) {
        ST_diag_error(&c->diag, v->line, v->col,
                      "internal: global initializer isn't a compile-time constant");
        return;
    }
    ST_ir_global_add_field_init(c->arena, g, off, ty->size, 0, iv, 0.0);
}

static ST_ir_global_var_t *ST_lower_ensure_const_global(ST_lower_ctx_t *c, ST_sym_t *sym) {
    ST_ir_global_var_t *g = ST_ir_module_find_global(c->module, sym->name);
    if (g)
        return g;
    ST_ty_t *ty = sym->t;
    ST_expr_t *cv = sym->decl->const_.value;
    if (ty && ty->kind == ST_TY_STRUCT && cv->kind == ST_EX_STRUCT_LIT) {
        ST_ir_module_add_global(c->module, sym->name, ty, 0, 0, 0, 0, 0.0);
        g = ST_ir_module_find_global(c->module, sym->name);
        ST_lower_const_struct_fields(c, g, ty, cv, 0);
        return g;
    }
    b8 is_float = ty && ST_ty_is_float(ty);
    i64 iv = 0;
    f64 fv = 0.0;
    if (is_float) {
        fv = cv->kind == ST_EX_FLOAT ? cv->fval : 0.0;
    } else if (!ST_const_eval(c->sema, cv, &iv)) {
        ST_diag_error(&c->diag, cv->line, cv->col,
                      "internal: cannot materialize storage for constant '" ST_sv_fmt
                      "' (its value isn't a compile-time integer/float constant)",
                      ST_sv_args(sym->name));
    }
    ST_ir_module_add_global(c->module, sym->name, ty, 0, 1, is_float, iv, fv);
    return ST_ir_module_find_global(c->module, sym->name);
}

static ST_ir_inst_t *ST_lower_addr_of(ST_lower_ctx_t *c, ST_expr_t *e, ST_ty_t *ptr_ty) {
    ST_expr_t *v = e->unary.operand;

    if (v->kind == ST_EX_UNARY && ST_string_eq_cstr(v->unary.op, "*"))
        return ST_lower_expr(c, v->unary.operand);

    if (v->kind == ST_EX_IDENT) {
        ST_lower_bind_t *bind = ST_lower_scope_find(c, v->name);
        if (!bind) {
            ST_ir_fn_t *fn = ST_ir_module_find_fn(c->module, v->name);
            if (fn)
                return ST_ir_global_addr(c->cur, ptr_ty, v->name, e->line, e->col);
            ST_ir_global_var_t *g = ST_ir_module_find_global(c->module, v->name);
            if (g)
                return ST_ir_global_addr(c->cur, ptr_ty, v->name, e->line, e->col);
            ST_ht_generic_t key = {.tag = v->name.data, .size = v->name.len};
            ST_sym_t *sym = ST_ht_get(&c->sema->globals, key).tag;
            if (sym && sym->kind == ST_SYM_CONST && sym->decl && sym->decl->kind == ST_DE_CONST) {
                ST_expr_t *cv = sym->decl->const_.value;
                if (sym->t && sym->t->kind == ST_TY_STRUCT && cv->kind == ST_EX_STRUCT_LIT)
                    return ST_lower_struct_addr(c, cv, sym->t);
                ST_lower_ensure_const_global(c, sym);
                return ST_ir_global_addr(c->cur, ptr_ty, sym->name, e->line, e->col);
            }
            ST_diag_error(&c->diag, e->line, e->col,
                          "internal: cannot take the address of '" ST_sv_fmt "' "
                          "(not a known local)",
                          ST_sv_args(v->name));
            return ST_ir_const_int(c->cur, ptr_ty, 0);
        }
        if (bind->kind != ST_BIND_ADDR) {
            ST_diag_error(&c->diag, e->line, e->col,
                          "internal: '" ST_sv_fmt "' was not demoted to a stack slot "
                          "before its address was taken",
                          ST_sv_args(v->name));
            return ST_ir_const_int(c->cur, ptr_ty, 0);
        }
        return bind->slot;
    }

    if (v->kind == ST_EX_CALL && v->ty &&
        (v->ty->kind == ST_TY_STRUCT || v->ty->kind == ST_TY_TAG_UNION ||
         v->ty->kind == ST_TY_DYN_ARRAY || v->ty->kind == ST_TY_SLICE))
        return ST_lower_expr(c, v);

    if (v->kind == ST_EX_FIELD) {
        ST_ir_inst_t *a = ST_lower_lvalue_addr(c, v);
        return a ? a : ST_ir_const_int(c->cur, ptr_ty, 0);
    }

    if (v->kind == ST_EX_INDEX) {
        ST_ir_inst_t *a = ST_lower_lvalue_addr(c, v);
        return a ? a : ST_ir_const_int(c->cur, ptr_ty, 0);
    }

    ST_diag_error(&c->diag, e->line, e->col,
                  "internal: address-of this expression form isn't lowered yet");
    return ST_ir_const_int(c->cur, ptr_ty, 0);
}

static ST_fn_sig_t *ST_lower_find_sig(ST_lower_ctx_t *c, ST_string_t name) {
    ST_ht_generic_t key = {.tag = name.data, .size = name.len};
    ST_sym_t *sym = ST_ht_get(&c->sema->globals, key).tag;
    if (!sym || sym->kind != ST_SYM_FN || !sym->decl)
        return NULL;

    if (sym->decl->kind == ST_DE_FN) {
        return &sym->decl->fn.sig;
    }
    if (sym->decl->kind == ST_DE_EXTERN_FN)
        return &sym->decl->extern_fn.sig;
    return NULL;
}

static b8 ST_lower_sig_is_extern(ST_lower_ctx_t *c, ST_string_t name) {
    ST_ht_generic_t key = {.tag = name.data, .size = name.len};
    ST_sym_t *sym = ST_ht_get(&c->sema->globals, key).tag;
    return sym && sym->kind == ST_SYM_FN && sym->decl && sym->decl->kind == ST_DE_EXTERN_FN;
}

static b8 ST_lower_push_array_as_slice_arg(ST_lower_ctx_t *c, ST_ir_inst_t **out, u32 *count,
                                           ST_expr_t *re, ST_ty_t *pty) {
    if (!re->ty || !pty)
        return 0;
    if (pty->kind != ST_TY_SLICE || re->ty->inner != pty->inner)
        return 0;

    if (re->ty->kind == ST_TY_DYN_ARRAY) {
        // [..]T -> []T by value: a dyn-array is {items, count, capacity}, so its first two
        // eightbytes are exactly the slice {ptr, len} header. Pass those, not the 24-byte object.
        ST_ir_inst_t *dyn_addr = ST_lower_struct_addr(c, re, re->ty);
        if (!dyn_addr)
            return 0;
        u32 n_parts = ST_abi_part_count(pty);
        for (u32 k = 0; k < n_parts && k < 2; k++) {
            ST_ty_t *ebty = ST_lower_part_ty(c, pty, k);
            ST_ir_inst_t *fp = ST_lower_field_ptr(c, dyn_addr, (i32)(k * 8), ebty, re->line, re->col);
            out[(*count)++] = ST_ir_load(c->cur, ebty, fp, re->line, re->col);
        }
        return 1;
    }
    if (re->ty->kind != ST_TY_ARRAY)
        return 0;

    ST_ir_inst_t *arr_addr = ST_lower_lvalue_addr(c, re);
    if (!arr_addr)
        return 0;

    ST_ir_inst_t *slot = ST_ir_alloca(c->fn, &c->sema->tys, pty, (ST_string_t){0}, re->line, re->col);
    ST_ty_t *ptr_ty = ST_ty_ptr(&c->sema->tys, re->ty->inner);
    ST_ir_inst_t *ptr_field = ST_lower_field_ptr(c, slot, 0, ptr_ty, re->line, re->col);
    ST_ir_store(c->cur, ptr_ty, ptr_field, arr_addr, re->line, re->col);

    ST_ty_t *len_ty = c->sema->tys.prim[ST_ti64];
    ST_ir_inst_t *len_field = ST_lower_field_ptr(c, slot, 8, len_ty, re->line, re->col);
    ST_ir_store(c->cur, len_ty, len_field, ST_ir_const_int(c->cur, len_ty, (i64)re->ty->count),
               re->line, re->col);

    u32 n_eb = ST_abi_part_count(pty);
    for (u32 k = 0; k < n_eb && k < 2; k++) {
        ST_ty_t *ebty = ST_lower_part_ty(c, pty, k);
        ST_ir_inst_t *fp = ST_lower_field_ptr(c, slot, (i32)(k * 8), ebty, re->line, re->col);
        out[(*count)++] = ST_ir_load(c->cur, ebty, fp, re->line, re->col);
    }
    return 1;
}

// '*[N]T' / '*[..]T' passed where '*[]T' is expected: build a temporary {ptr, len} slice header
// viewing the array in the caller's frame and pass the address of that header. Mutating the
// elements through the slice affects the original array; reassigning the header does not.
static b8 ST_lower_push_ptr_view_arg(ST_lower_ctx_t *c, ST_ir_inst_t **out, u32 *count,
                                     ST_expr_t *re, ST_ty_t *pty) {
    if (!re || !re->ty || !pty)
        return 0;
    ST_ty_t *from = re->ty;
    if (from->kind != ST_TY_PTR || pty->kind != ST_TY_PTR || !from->inner || !pty->inner)
        return 0;
    ST_ty_t *arr = from->inner;
    ST_ty_t *sl = pty->inner;
    if (sl->kind != ST_TY_SLICE || (arr->kind != ST_TY_ARRAY && arr->kind != ST_TY_DYN_ARRAY) ||
        arr->inner != sl->inner)
        return 0;

    ST_ir_inst_t *base = ST_lower_expr(c, re);
    ST_ir_inst_t *slot = ST_ir_alloca(c->fn, &c->sema->tys, sl, (ST_string_t){0}, re->line, re->col);
    ST_ty_t *elem_ptr_ty = ST_ty_ptr(&c->sema->tys, sl->inner);
    ST_ty_t *len_ty = c->sema->tys.prim[ST_ti64];

    ST_ir_inst_t *data, *len;
    if (arr->kind == ST_TY_ARRAY) {
        data = base;
        len = ST_ir_const_int(c->cur, len_ty, (i64)arr->count);
    } else {
        // [..]T is {items, count, capacity}: its first two fields are the slice header.
        ST_ir_inst_t *dp = ST_lower_field_ptr(c, base, 0, elem_ptr_ty, re->line, re->col);
        data = ST_ir_load(c->cur, elem_ptr_ty, dp, re->line, re->col);
        ST_ir_inst_t *lp = ST_lower_field_ptr(c, base, 8, len_ty, re->line, re->col);
        len = ST_ir_load(c->cur, len_ty, lp, re->line, re->col);
    }
    ST_ir_inst_t *pf = ST_lower_field_ptr(c, slot, 0, elem_ptr_ty, re->line, re->col);
    ST_ir_store(c->cur, elem_ptr_ty, pf, data, re->line, re->col);
    ST_ir_inst_t *lf = ST_lower_field_ptr(c, slot, 8, len_ty, re->line, re->col);
    ST_ir_store(c->cur, len_ty, lf, len, re->line, re->col);
    out[(*count)++] = slot;
    return 1;
}

static u32 ST_lower_variadic_fixed_count(ST_fn_sig_t *sig, ST_expr_t *callee) {
    if (sig)
        return sig->is_variadic ? sig->params.count : ~0u;
    ST_ty_t *ft = callee ? callee->ty : NULL;
    if (ft && ft->kind == ST_TY_PTR && ft->inner && ft->inner->kind == ST_TY_FN)
        ft = ft->inner;
    if (ft && ft->kind == ST_TY_FN && ft->is_variadic)
        return ft->params.count;
    return ~0u;
}

static ST_ty_t *ST_lower_param_ty(ST_lower_ctx_t *c, ST_param_t *p) {
    if (p->te)
        return ST_lower_tyexpr(c, p->te);
    return p->def ? p->def->ty : NULL;
}

static ST_ir_inst_t *ST_lower_call_raw(ST_lower_ctx_t *c, ST_expr_t *e) {
    ST_fn_sig_t *sig = NULL;
    b8 direct =
        e->call.callee->kind == ST_EX_IDENT && !ST_lower_scope_find(c, e->call.callee->name);
    if (direct)
        sig = ST_lower_find_sig(c, e->call.callee->name);
    b8 is_extern_call = direct && ST_lower_sig_is_extern(c, e->call.callee->name);
    ST_ir_inst_t **args;
    u32 n_args;

    u32 max_args = 0;

    if (sig && !sig->is_variadic) {
        u32 n_params = sig->params.count;
        max_args = 0;
        ST_forrange(0, n_params) {
            ST_ty_t *pty = ST_lower_param_ty(c, &sig->params.items[i]);
            if (pty && (pty->kind == ST_TY_STRUCT || pty->kind == ST_TY_TAG_UNION ||
                       pty->kind == ST_TY_ARRAY || pty->kind == ST_TY_DYN_ARRAY ||
                       pty->kind == ST_TY_SLICE || pty->kind == ST_TY_STRING))
                max_args += 2; // <=16B: up to two eightbytes; >16B: one pointer
            else
                max_args += 1;
        }
        ST_expr_t **resolved =
            n_params ? ST_arena_push_zeroed(c->arena, sizeof(*resolved) * n_params) : NULL;

        b8 *filled = n_params ? ST_arena_push_zeroed(c->arena, sizeof(b8) * n_params) : NULL;

        u32 pos = 0;
        ST_forrange(0, e->call.args.count) {
            ST_arg_t *arg = &e->call.args.items[i];
            u32 idx = n_params;
            if (arg->name.len) {
                for (u32 k = 0; k < n_params; k++)
                    if (ST_string_eq(sig->params.items[k].name, arg->name)) {
                        idx = k;
                        break;
                    }
            } else
                idx = pos++;
            if (idx >= n_params)
                continue;
            resolved[idx] = arg->value;
            filled[idx] = 1;
        }

        ST_forrange(0, n_params) {
            if (filled[i])
                continue;
            ST_param_t *p = &sig->params.items[i];
            if (p->def && p->def->kind == ST_EX_CODE_LOC) {
                ST_expr_t *loc = ST_expr_new(c->arena, ST_EX_CODE_LOC, e->line, e->col);
                loc->sval = c->diag.file;
                loc->ty = ST_ty_code_loc(&c->sema->tys);
                resolved[i] = loc;
            } else if (p->def)
                resolved[i] = p->def;
            else
                ST_diag_error(&c->diag, e->line, e->col,
                              "internal: missing argument '" ST_sv_fmt "' has no"
                              "default value",
                              ST_sv_args(p->name));
        }

        args = max_args ? ST_arena_push_zeroed(c->arena, sizeof(*args) * max_args) : NULL;
        n_args = 0;

        ST_forrange(0, n_params) {
            ST_expr_t *re = resolved[i];
            if (!re) {
                args[n_args++] = ST_ir_const_int(c->cur, c->sema->tys.prim[ST_ti32], 0);
                continue;
            }
            ST_ty_t *pty = ST_lower_param_ty(c, &sig->params.items[i]);
            if (ST_lower_push_array_as_slice_arg(c, args, &n_args, re, pty))
                continue;
            if (ST_lower_push_ptr_view_arg(c, args, &n_args, re, pty))
                continue;
            if (re->ty && (re->ty->kind == ST_TY_STRUCT || re->ty->kind == ST_TY_STRING ||
                          re->ty->kind == ST_TY_TAG_UNION || re->ty->kind == ST_TY_ARRAY ||
                          re->ty->kind == ST_TY_DYN_ARRAY || re->ty->kind == ST_TY_SLICE))
                ST_lower_push_struct_arg(c, args, &n_args, re, re->ty, is_extern_call);
            else
                args[n_args++] = ST_lower_expr(c, re);
        }
    } else {
        u32 max_n_args = 0;
        ST_forrange(0, e->call.args.count) {
            ST_ty_t *aty = e->call.args.items[i].value->ty;
            if (aty && (aty->kind == ST_TY_STRUCT || aty->kind == ST_TY_TAG_UNION ||
                       aty->kind == ST_TY_ARRAY || aty->kind == ST_TY_DYN_ARRAY ||
                       aty->kind == ST_TY_SLICE || aty->kind == ST_TY_STRING))
                max_n_args += 2; // <=16B: up to two eightbytes; >16B: one pointer
            else
                max_n_args += 1;
        }
        args = max_n_args ? ST_arena_push(c->arena, sizeof(*args) * max_n_args) : NULL;
        u32 idx = 0;
        u32 n_fixed = ST_lower_variadic_fixed_count(sig, e->call.callee);

        ST_forrange(0, e->call.args.count) {
            ST_expr_t *ae = e->call.args.items[i].value;
            {
                ST_ty_t *pty = NULL;
                if (sig && i < sig->params.count)
                    pty = ST_lower_param_ty(c, &sig->params.items[i]);
                else {
                    ST_ty_t *ft = e->call.callee ? e->call.callee->ty : NULL;
                    if (ft && ft->kind == ST_TY_PTR && ft->inner && ft->inner->kind == ST_TY_FN)
                        ft = ft->inner;
                    if (ft && ft->kind == ST_TY_FN && i < ft->params.count)
                        pty = ft->params.items[i];
                }
                if (ST_lower_push_ptr_view_arg(c, args, &idx, ae, pty))
                    continue;
                if (ST_lower_push_array_as_slice_arg(c, args, &idx, ae, pty))
                    continue;
            }
            if (ae->ty && (ae->ty->kind == ST_TY_STRUCT || ae->ty->kind == ST_TY_STRING ||
                          ae->ty->kind == ST_TY_TAG_UNION || ae->ty->kind == ST_TY_ARRAY ||
                          ae->ty->kind == ST_TY_DYN_ARRAY || ae->ty->kind == ST_TY_SLICE)) {
                ST_lower_push_struct_arg(c, args, &idx, ae, ae->ty, is_extern_call);
            } else {
                ST_ir_inst_t *v = ST_lower_expr(c, ae);
                if (i >= n_fixed && ae->ty && ae->ty->kind == ST_TY_FLOAT && ae->ty->size == 4)
                    v = ST_ir_cast(c->cur, c->sema->tys.prim[ST_tf64], v, ae->line, ae->col);
                args[idx++] = v;
            }
        }
        n_args = idx;
    }

    if (direct) {
        ST_string_t name = e->call.callee->name;
        ST_ir_fn_t *target = ST_ir_module_find_fn(c->module, name);
        if (!target)
            ST_diag_error(&c->diag, e->line, e->col,
                          "internal: call to unknown function '" ST_sv_fmt "'", ST_sv_args(name));
        return ST_ir_call(c->cur, e->ty, name, target, args, n_args, e->line, e->col);
    }
    ST_ir_inst_t *ptr = ST_lower_expr(c, e->call.callee);
    return ST_ir_call_indirect(c->cur, e->ty, ST_lower_indirect_fn_ty(c, e->call.callee->ty), ptr,
                               args, n_args, e->line, e->col);
}

static ST_ir_inst_t *ST_lower_call(ST_lower_ctx_t *c, ST_expr_t *e) {
    ST_ir_inst_t *result = ST_lower_call_raw(c, e);

    if (ST_lower_ty_is_part_aggregate(e->ty) && e->ty->size > 0) {
        ST_ir_inst_t *slot = ST_ir_alloca(c->fn, &c->sema->tys, e->ty, (ST_string_t){0}, e->line, e->col);
        u32 n_eb = ST_abi_part_count(e->ty);
        ST_forrange(0, n_eb) {
            ST_ty_t *ebty = ST_lower_part_ty(c, e->ty, i);
            ST_ir_inst_t *v = i == 0 ? result : ST_ir_extract(c->cur, ebty, result, i, e->line, e->col);
            ST_ir_inst_t *fp = ST_lower_field_ptr(c, slot, (i32)(i * 8), ebty, e->line, e->col);
            ST_ir_store(c->cur, ebty, fp, v, e->line, e->col);
        }
        return slot;
    }

    if (e->ty && e->ty->kind == ST_TY_STRING) {
        ST_ir_inst_t *slot = ST_ir_alloca(c->fn, &c->sema->tys, e->ty, (ST_string_t){0}, e->line, e->col);
        ST_ty_t *ptr_ty = ST_ty_ptr(&c->sema->tys, c->sema->tys.prim[ST_tchar]);
        ST_ty_t *len_ty = c->sema->tys.prim[ST_ti64];
        ST_ir_inst_t *len_v = ST_ir_extract(c->cur, len_ty, result, 1, e->line, e->col);
        ST_ir_inst_t *pp = ST_lower_field_ptr(c, slot, 0, ptr_ty, e->line, e->col);
        ST_ir_store(c->cur, ptr_ty, pp, result, e->line, e->col);
        ST_ir_inst_t *lp = ST_lower_field_ptr(c, slot, 8, len_ty, e->line, e->col);
        ST_ir_store(c->cur, len_ty, lp, len_v, e->line, e->col);
        return slot;
    }

    return result;
}

// Builds (once per type) the static RTTI record of 't' and returns its index in the module's
// tinfos. The record is reserved before its members are visited, so a struct that points back
// at itself ('next: *Node') ends up referring to its own record instead of recursing forever.
static i32 ST_lower_tinfo_idx(ST_lower_ctx_t *c, ST_ty_t *t) {
    if (!t)
        return -1;
    if (t->kind == ST_TY_UNTYPED_INT)
        t = c->sema->tys.prim[ST_ti32];
    else if (t->kind == ST_TY_UNTYPED_FLOAT)
        t = c->sema->tys.prim[ST_tf32];

    i32 found = ST_ir_module_find_tinfo(c->module, t);
    if (found >= 0)
        return found;

    ST_ty_kind_t kind = t == c->sema->tys.prim[ST_tany] ? ST_TY_ANY : t->kind;

    ST_ir_tinfo_t rec = {0};
    rec.ty = t;
    rec.kind = (u8)kind;
    rec.size = t->size;
    rec.align = t->align;
    rec.elem_idx = -1;
    rec.name_idx = ST_ir_module_intern_str(
        c->module, ST_cstr_to_str((char *)ST_ty_cstr(c->arena, t)));
    if (kind == ST_TY_INT || kind == ST_TY_ENUM)
        rec.is_signed = t->is_signed ? 1 : 0;
    if (kind == ST_TY_ENUM && t->decl)
        rec.is_flag = t->decl->enum_.is_flag ? 1 : 0;
    if (kind == ST_TY_ARRAY)
        rec.count = (i64)t->count;

    i32 idx = (i32)ST_ir_module_add_tinfo(c->module, rec);

    ST_ir_members_t members = {0};
    i32 elem = -1;

    switch (kind) {
        case ST_TY_PTR:
        case ST_TY_ARRAY:
        case ST_TY_SLICE:
        case ST_TY_DYN_ARRAY:
            elem = ST_lower_tinfo_idx(c, t->inner);
            break;
        case ST_TY_STRUCT:
            ST_forrange(0, t->fields.count) {
                ST_ty_field_t *f = &t->fields.items[i];
                ST_ir_member_t m = {0};
                m.name_idx = ST_ir_module_intern_str(c->module, f->name);
                m.info_idx = ST_lower_tinfo_idx(c, f->ty);
                m.offset = (i64)f->offset;
                ST_da_append_arena(c->arena, &members, m);
            }
            break;
        case ST_TY_ENUM:
            if (t->decl) {
                ST_variant_specs_t *vs = &t->decl->enum_.variants;
                ST_forrange(0, vs->count) {
                    ST_ir_member_t m = {0};
                    m.name_idx = ST_ir_module_intern_str(c->module, vs->items[i].name);
                    m.info_idx = -1;
                    m.value = vs->items[i].computed;
                    ST_da_append_arena(c->arena, &members, m);
                }
            }
            break;
        case ST_TY_TAG_UNION:
            if (t->decl) {
                ST_variant_specs_t *vs = &t->decl->tag_union.variants;
                ST_forrange(0, vs->count) {
                    ST_ir_member_t m = {0};
                    m.name_idx = ST_ir_module_intern_str(c->module, vs->items[i].name);
                    m.info_idx = -1;
                    if (vs->items[i].payload) {
                        ST_ty_t *pt = ST_lower_tyexpr(c, vs->items[i].payload);
                        m.info_idx = ST_lower_tinfo_idx(c, pt);
                        m.offset = 8;
                    }
                    m.value = (i64)i;
                    ST_da_append_arena(c->arena, &members, m);
                }
            }
            break;
        default:
            break;
    }

    // @note: the DA may have been reallocated while the members were visited, so the record is
    // addressed by index only now.
    c->module->tinfos.items[idx].elem_idx = elem;
    c->module->tinfos.items[idx].members = members;
    return idx;
}

static b8 ST_lower_tinfo_layout_one(ST_ty_t *ty, const char **names, const u32 *offs, u32 n,
                                    u32 total) {
    if (ty->size != total)
        return 0;
    ST_forrange(0, ty->fields.count) {
        ST_ty_field_t *f = &ty->fields.items[i];
        for (u32 k = 0; k < n; k++)
            if (ST_string_eq_cstr(f->name, names[k]) && f->offset != offs[k])
                return 0;
    }
    return 1;
}

// The static records the backends write are laid out by hand (ST_TINFO_* / ST_MEMBER_*), so a
// change to the synthesized 'Type_Info' / 'Member_Info' must fail loudly here.
static b8 ST_lower_tinfo_layout_ok(ST_lower_ctx_t *c, u32 line, u32 col) {
    static const char *ti_names[] = {"kind", "is_signed", "is_flag", "name", "size",
                                     "align", "elem", "count", "members"};
    static const u32 ti_offs[] = {ST_TINFO_KIND, ST_TINFO_SIGNED, ST_TINFO_FLAG, ST_TINFO_NAME,
                                  ST_TINFO_SIZE, ST_TINFO_ALIGN, ST_TINFO_ELEM, ST_TINFO_COUNT,
                                  ST_TINFO_MEMBERS};
    static const char *mi_names[] = {"name", "info", "offset", "value"};
    static const u32 mi_offs[] = {ST_MEMBER_NAME, ST_MEMBER_INFO, ST_MEMBER_OFFSET,
                                  ST_MEMBER_VALUE};
    if (ST_lower_tinfo_layout_one(c->sema->type_info_ty, ti_names, ti_offs, 9, ST_TINFO_SIZEOF) &&
        ST_lower_tinfo_layout_one(c->sema->member_info_ty, mi_names, mi_offs, 4, ST_MEMBER_SIZEOF))
        return 1;
    ST_diag_error(&c->diag, line, col,
                  "internal: Type_Info / Member_Info layout changed, update ST_TINFO_* and "
                  "ST_MEMBER_* in st_ir.h and the static type records");
    return 0;
}

// True when 'v' names storage that outlives the expression (an element, a field, a
// dereference, a memory-backed local or a global), so an 'any' can point straight at it.
// Anything else (literals, call results, SSA-only locals, arithmetic) has no stable address.
static b8 ST_lower_box_has_stable_addr(ST_lower_ctx_t *c, ST_expr_t *v) {
    switch (v->kind) {
        case ST_EX_IDENT: {
            ST_lower_bind_t *bind = ST_lower_scope_find(c, v->name);
            if (bind)
                return bind->kind == ST_BIND_ADDR;
            return ST_ir_module_find_global(c->module, v->name) != NULL;
        }
        case ST_EX_UNARY:
            return ST_string_eq_cstr(v->unary.op, "*");
        case ST_EX_FIELD: {
            ST_ty_t *bt = v->field.base->ty;
            if (!bt)
                return 0;
            if (bt->kind == ST_TY_PTR)
                return 1;
            return ST_lower_box_has_stable_addr(c, v->field.base);
        }
        case ST_EX_INDEX: {
            if (ST_expr_is_slice_range(v->index.index))
                return 0;
            ST_ty_t *bt = v->index.base->ty;
            if (!bt)
                return 0;
            if (bt->kind == ST_TY_PTR || bt->kind == ST_TY_SLICE)
                return 1; // elements live in the pointed-to buffer
            if (bt->kind == ST_TY_ARRAY)
                return ST_lower_box_has_stable_addr(c, v->index.base);
            return 0;
        }
        default:
            return 0;
    }
}

static ST_ir_inst_t *ST_lower_box_any(ST_lower_ctx_t *c, ST_expr_t *e) {
    ST_expr_t *v = e->cast.operand;
    ST_ty_t *vt = v->ty;
    if (vt && vt->kind == ST_TY_UNTYPED_INT)
        vt = c->sema->tys.prim[ST_ti32];
    if (vt && vt->kind == ST_TY_UNTYPED_FLOAT)
        vt = c->sema->tys.prim[ST_tf32];
    if (!vt || vt->kind == ST_TY_VOID) {
        ST_diag_error(&c->diag, e->line, e->col, "cannot convert this value to 'any'");
        return ST_ir_const_int(c->cur, e->ty, 0);
    }

    ST_ty_t *anyty = c->sema->tys.prim[ST_tany];
    ST_ty_t *tity = c->sema->type_info_ty;
    ST_ty_t *tinfo_ptr = ST_ty_ptr(&c->sema->tys, tity);
    ST_ty_t *void_ptr = ST_ty_ptr(&c->sema->tys, c->sema->tys.prim[ST_tvoid]);

    if (!ST_lower_tinfo_layout_ok(c, e->line, e->col))
        return ST_ir_const_int(c->cur, e->ty, 0);

    // An lvalue is referenced in place. Copying it into a fresh alloca is wrong: allocas are
    // hoisted to the entry block, so every evaluation of this cast in a loop shares one slot
    // and every 'any' that escaped the iteration (e.g. via array_add) aliases the last value.
    // Only true rvalues (literals, call results, ...) still get a temporary.
    ST_ir_inst_t *vslot = NULL;
    if (v->ty == vt && ST_lower_box_has_stable_addr(c, v))
        vslot = ST_lower_lvalue_addr(c, v);
    if (!vslot) {
        vslot = ST_ir_alloca(c->fn, &c->sema->tys, vt, (ST_string_t){0}, e->line, e->col);
        ST_lower_value_into(c, vslot, 0, vt, v);
    }

    ST_ir_inst_t *aslot = ST_ir_alloca(c->fn, &c->sema->tys, anyty, (ST_string_t){0}, e->line, e->col);
    u32 tidx = (u32)ST_lower_tinfo_idx(c, vt);
    ST_ir_inst_t *ti = ST_ir_const_tinfo(c->cur, tinfo_ptr, tidx);

    ST_ir_inst_t *fp0 = ST_lower_field_ptr(c, aslot, 0, tinfo_ptr, e->line, e->col);
    ST_ir_store(c->cur, tinfo_ptr, fp0, ti, e->line, e->col);
    ST_ir_inst_t *fp1 = ST_lower_field_ptr(c, aslot, 8, void_ptr, e->line, e->col);
    ST_ir_store(c->cur, void_ptr, fp1, vslot, e->line, e->col);
    return aslot;
}

static ST_ir_inst_t *ST_lower_unbox_any(ST_lower_ctx_t *c, ST_expr_t *e) {
    ST_ty_t *anyty = c->sema->tys.prim[ST_tany];
    ST_ty_t *void_ptr = ST_ty_ptr(&c->sema->tys, c->sema->tys.prim[ST_tvoid]);
    ST_ir_inst_t *a = ST_lower_struct_addr(c, e->cast.operand, anyty);
    if (!a)
        return ST_ir_const_int(c->cur, e->ty, 0);
    ST_ir_inst_t *dpp = ST_lower_field_ptr(c, a, 8, void_ptr, e->line, e->col);
    ST_ir_inst_t *dp = ST_ir_load(c->cur, void_ptr, dpp, e->line, e->col);
    if (ST_lower_ty_is_scalar(e->ty))
        return ST_ir_load(c->cur, e->ty, dp, e->line, e->col);
    return dp;
}

static ST_ir_inst_t *ST_lower_expr(ST_lower_ctx_t *c, ST_expr_t *e) {
    if (c->lower_depth >= ST_MAX_LOWER_DEPTH) {
        ST_diag_error(&c->diag, e->line, e->col, "expression nested too deeply");
        return ST_ir_const_int(c->cur, e->ty, 0);
    }
    c->lower_depth++;
    ST_ir_inst_t *r = ST_lower_expr_impl(c, e);
    c->lower_depth--;
    return r;
}

static ST_ir_inst_t *ST_lower_expr_impl(ST_lower_ctx_t *c, ST_expr_t *e) {
    switch (e->kind) {
        case ST_EX_STRUCT_LIT:
            return ST_lower_struct_addr(c, e, e->ty);
        case ST_EX_INT:
            return ST_ir_const_int(c->cur, e->ty, e->ival);
        case ST_EX_BOOL:
        case ST_EX_CHAR:
        case ST_EX_NULL:
            return ST_ir_const_int(c->cur, e->ty, e->kind == ST_EX_NULL ? 0 : e->ival);
        case ST_EX_FLOAT:
            return ST_ir_const_float(c->cur, e->ty, e->fval);

        case ST_EX_ASM:
            return ST_lower_asm_tokens(c, e->asm_.tokens, e->asm_.n_tokens, e->ty, e->line, e->col);

        case ST_EX_IDENT: {
            ST_lower_bind_t *bind = ST_lower_scope_find(c, e->name);
            if (bind) {
                if (bind->kind == ST_BIND_SSA)
                    return ST_ir_read_var(c->cur, bind->key, e->ty);
                if (!ST_lower_ty_is_scalar(e->ty)) {
                    ST_diag_error(&c->diag, e->line, e->col,
                                  "internal: loading aggregate locals isn't lowered yet "
                                  "(lands with struct lowering)");
                    return ST_ir_const_int(c->cur, e->ty, 0);
                }
                return ST_ir_load(c->cur, e->ty, bind->slot, e->line, e->col);
            }
            ST_ir_global_var_t *g = ST_ir_module_find_global(c->module, e->name);
            if (g) {
                ST_ty_t *ptr_ty = ST_ty_ptr(&c->sema->tys, g->ty);
                ST_ir_inst_t *addr = ST_ir_global_addr(c->cur, ptr_ty, e->name, e->line, e->col);
                if (!ST_lower_ty_is_scalar(e->ty)) {
                    ST_diag_error(&c->diag, e->line, e->col,
                                  "internal: loading aggregate globals isn't lowered yet");
                    return ST_ir_const_int(c->cur, e->ty, 0);
                }
                return ST_ir_load(c->cur, e->ty, addr, e->line, e->col);
            }
            {
                // 'x :: expr;' / 'x : T : expr;' constants aren't stored
                // anywhere; using one as a value just lowers its defining
                // expression in place, coercing to the identifier's (possibly
                // annotated) type when that differs from the raw literal's.
                ST_ht_generic_t key = {.tag = e->name.data, .size = e->name.len};
                ST_sym_t *sym = ST_ht_get(&c->sema->globals, key).tag;
                if (sym && sym->kind == ST_SYM_CONST && sym->decl &&
                    sym->decl->kind == ST_DE_CONST) {
                    ST_expr_t *cv = sym->decl->const_.value;
                    ST_ir_inst_t *v = ST_lower_expr(c, cv);
                    if (e->ty && cv->ty && !ST_ty_equal(e->ty, cv->ty) &&
                        ST_lower_ty_is_scalar(e->ty))
                        return ST_ir_cast(c->cur, e->ty, v, e->line, e->col);
                    return v;
                }
            }
            {
                ST_ir_fn_t *fn = ST_ir_module_find_fn(c->module, e->name);
                if (fn)
                    return ST_ir_global_addr(c->cur, e->ty, e->name, e->line, e->col);
            }
            ST_diag_error(&c->diag, e->line, e->col,
                          "internal: '" ST_sv_fmt "' used as a value is not supported yet "
                          "(only local vars/params and direct calls are lowered so far)",
                          ST_sv_args(e->name));
            return ST_ir_const_int(c->cur, e->ty, 0);
        }

        case ST_EX_UNARY: {
            ST_string_t op = e->unary.op;

            if (ST_string_eq_cstr(op, "&"))
                return ST_lower_addr_of(c, e, e->ty);

            if (ST_string_eq_cstr(op, "*")) {
                ST_ir_inst_t *p = ST_lower_expr(c, e->unary.operand);
                if (!ST_lower_ty_is_scalar(e->ty)) {
                    ST_diag_error(&c->diag, e->line, e->col,
                                  "internal: dereferencing to an aggregate isn't lowered yet "
                                  "(lands with struct lowering)");
                    return ST_ir_const_int(c->cur, e->ty, 0);
                }
                return ST_ir_load(c->cur, e->ty, p, e->line, e->col);
            }

            ST_ir_inst_t *v = ST_lower_expr(c, e->unary.operand);
            if (ST_string_eq_cstr(op, "-"))
                return ST_ir_unop(c->cur, ST_ty_is_float(e->ty) ? ST_IR_FNEG : ST_IR_NEG, e->ty, v,
                                  e->line, e->col);
            if (ST_string_eq_cstr(op, "~"))
                return ST_ir_unop(c->cur, ST_IR_NOT, e->ty, v, e->line, e->col);
            if (ST_string_eq_cstr(op, "!") || ST_string_eq_cstr(op, "not")) {
                ST_ir_inst_t *zero = ST_ir_const_int(c->cur, e->unary.operand->ty, 0);
                return ST_ir_binop(c->cur, ST_IR_ICMP_EQ, e->ty, v, zero, e->line, e->col);
            }
            ST_diag_error(&c->diag, e->line, e->col,
                          "internal: unsupported unary operator '" ST_sv_fmt "'", ST_sv_args(op));
            return v;
        }

        case ST_EX_BINARY: {
            if (ST_string_eq_cstr(e->bin.op, "&&"))
                return ST_lower_short_and(c, e);
            if (ST_string_eq_cstr(e->bin.op, "||"))
                return ST_lower_short_or(c, e);

            if (e->bin.l->ty && e->bin.l->ty->kind == ST_TY_STRING) {
                ST_ir_inst_t *args[2];
                args[0] = ST_lower_string_addr(c, e->bin.l);
                args[1] = ST_lower_string_addr(c, e->bin.r);

                ST_ir_inst_t *eq = ST_ir_call(c->cur, e->ty, ST_cstr_to_str("st_string_eq"), NULL,
                                              args, 2, e->line, e->col);
                if (ST_string_eq_cstr(e->bin.op, "=="))
                    return eq;
                return ST_ir_binop(c->cur, ST_IR_ICMP_EQ, e->ty, eq,
                                   ST_ir_const_int(c->cur, e->ty, 0), e->line, e->col);
            }

            if (e->bin.l->ty && (e->bin.l->ty->kind == ST_TY_STRUCT || e->bin.l->ty->kind == ST_TY_ARRAY
                                 || e->bin.l->ty->kind == ST_TY_TAG_UNION) &&
                (ST_string_eq_cstr(e->bin.op, "==") || ST_string_eq_cstr(e->bin.op, "!="))) {
                ST_ir_inst_t *la = ST_lower_agg_operand_addr(c, e->bin.l);
                ST_ir_inst_t *ra = ST_lower_agg_operand_addr(c, e->bin.r);
                if (!la || !ra)
                    return ST_ir_const_int(c->cur, e->ty, 0);
                ST_ir_inst_t *eq =
                    ST_lower_agg_eq(c, la, 0, ra, 0, e->bin.l->ty, e->ty, e->line, e->col);
                if (ST_string_eq_cstr(e->bin.op, "=="))
                    return eq;
                return ST_ir_binop(c->cur, ST_IR_ICMP_EQ, e->ty, eq,
                                   ST_ir_const_int(c->cur, e->ty, 0), e->line, e->col);
            }

            if (ST_string_eq_cstr(e->bin.op, "+") || ST_string_eq_cstr(e->bin.op, "-")) {
                ST_ty_t *lt = e->bin.l->ty;
                ST_ty_t *rt = e->bin.r->ty;
                if (lt && lt->kind == ST_TY_PTR && rt && ST_ty_is_int(rt)) {
                    ST_ir_inst_t *base = ST_lower_expr(c, e->bin.l);
                    ST_ir_inst_t *idx = ST_lower_expr(c, e->bin.r);
                    if (ST_string_eq_cstr(e->bin.op, "-"))
                        idx = ST_ir_unop(c->cur, ST_IR_NEG, idx->ty, idx, e->line, e->col);
                    u32 scale = lt->inner->size ? lt->inner->size : 1;
                    return ST_ir_addr(c->cur, lt, base, idx, scale, 0, e->line, e->col);
                }
                if (rt && rt->kind == ST_TY_PTR && lt && ST_ty_is_int(lt) &&
                    ST_string_eq_cstr(e->bin.op, "+")) {
                    ST_ir_inst_t *base = ST_lower_expr(c, e->bin.r);
                    ST_ir_inst_t *idx = ST_lower_expr(c, e->bin.l);
                    u32 scale = rt->inner->size ? rt->inner->size : 1;
                    return ST_ir_addr(c->cur, rt, base, idx, scale, 0, e->line, e->col);
                }
                if (lt && lt->kind == ST_TY_PTR && rt && rt->kind == ST_TY_PTR) {
                    ST_ir_inst_t *lp = ST_lower_expr(c, e->bin.l);
                    ST_ir_inst_t *rp = ST_lower_expr(c, e->bin.r);
                    ST_ir_inst_t *diff = ST_ir_binop(c->cur, ST_IR_SUB, e->ty, lp, rp, e->line, e->col);
                    u32 scale = lt->inner->size ? lt->inner->size : 1;
                    if (scale > 1) {
                        ST_ir_inst_t *sc = ST_ir_const_int(c->cur, e->ty, (i64)scale);
                        return ST_ir_binop(c->cur, ST_IR_SDIV, e->ty, diff, sc, e->line, e->col);
                    }
                    return diff;
                }
            }

            ST_ir_inst_t *l = ST_lower_expr(c, e->bin.l);
            ST_ir_inst_t *r = ST_lower_expr(c, e->bin.r);

            b8 is_f = ST_ty_is_float(e->bin.l->ty) || ST_ty_is_float(e->bin.r->ty);
            b8 uns = e->bin.l->ty && !e->bin.l->ty->is_signed;
            ST_ir_op_t op = ST_lower_binop(&c->diag, e, is_f, uns);
            return ST_ir_binop(c->cur, op, e->ty, l, r, e->line, e->col);
        }

        case ST_EX_FIELD: {
            ST_expr_t *fb = e->field.base;
            {
                // Type.Variant (enum / enum_flag) folds to a constant; this
                // must be checked before any of the lvalue-address paths
                // below, which only know how to handle struct field access.
                i64 v;
                if (ST_const_eval(c->sema, e, &v))
                    return ST_ir_const_int(c->cur, e->ty, v);
            }
            ST_ty_t *ftb = fb->ty;
            if (ftb && ftb->kind == ST_TY_PTR)
                ftb = ftb->inner;
            if (ftb && ftb->kind == ST_TY_ARRAY) {
                if (ST_string_eq_cstr(e->field.name, "len"))
                    return ST_ir_const_int(c->cur, e->ty, (i64)ftb->count);
                if (ST_string_eq_cstr(e->field.name, "ptr")) {
                    b8 through_ptr = fb->ty && fb->ty->kind == ST_TY_PTR;
                    ST_ir_inst_t *base =
                        through_ptr ? ST_lower_expr(c, fb) : ST_lower_lvalue_addr(c, fb);
                    return base ? base : ST_ir_const_int(c->cur, e->ty, 0);
                }
            }
            ST_ir_inst_t *a = ST_lower_lvalue_addr(c, e);
            if (!a)
                return ST_ir_const_int(c->cur, e->ty, 0);
            if (!ST_lower_ty_is_scalar(e->ty)) {
                ST_diag_error(&c->diag, e->line, e->col,
                              "internal: using a whole struct field as a value is only "
                              "lowered in declarations and assignments so far");
                return ST_ir_const_int(c->cur, e->ty, 0);
            }
            return ST_ir_load(c->cur, e->ty, a, e->line, e->col);
        }

        case ST_EX_INDEX: {
            ST_ir_inst_t *a = ST_lower_lvalue_addr(c, e);
            if (!a)
                return ST_ir_const_int(c->cur, e->ty, 0);
            if (!ST_lower_ty_is_scalar(e->ty)) {
                ST_diag_error(&c->diag, e->line, e->col,
                              "internal: using a whole struct field as a value is only "
                              "lowered in declarations and assignments so far");
                return ST_ir_const_int(c->cur, e->ty, 0);
            }
            return ST_ir_load(c->cur, e->ty, a, e->line, e->col);
        }

        case ST_EX_STR:
            return ST_lower_string_lit_addr(c, e);

        case ST_EX_STR_FROM_RAW:
            return ST_lower_str_from_raw_addr(c, e);

        case ST_EX_CALL:
            if (ST_lower_is_union_construct(e))
                return ST_lower_union_construct_addr(c, e);
            return ST_lower_call(c, e);

        case ST_EX_CAST: {
            ST_ty_t *anyty = c->sema->tys.prim[ST_tany];
            ST_ty_t *ot = e->cast.operand->ty;
            if (e->ty == anyty && ot != anyty)
                return ST_lower_box_any(c, e);
            if (ot == anyty && e->ty != anyty)
                return ST_lower_unbox_any(c, e);
            return ST_ir_cast(c->cur, e->ty, ST_lower_expr(c, e->cast.operand), e->line, e->col);
        }

        case ST_EX_CSTR: {
            ST_ir_inst_t *a = ST_lower_string_addr(c, e->tyop.operand);
            if (!a)
                return ST_ir_const_int(c->cur, e->ty, 0);
            ST_ir_inst_t *p = ST_lower_field_ptr(c, a, 0, e->ty, e->line, e->col);
            return ST_ir_load(c->cur, e->ty, p, e->line, e->col);
        } break;

        case ST_EX_SIZEOF: {
            i64 v;
            if (ST_const_eval(c->sema, e, &v))
                return ST_ir_const_int(c->cur, e->ty, v);
            ST_diag_error(&c->diag, e->line, e->col,
                          "internal: 'sizeof'/'align_of' operand did not resolve to a type");
            return ST_ir_const_int(c->cur, e->ty, 0);
        }

        case ST_EX_TYPEINFO: {
            ST_ty_t *ot = e->tyop.te ? e->tyop.te->resolved : e->tyop.operand->ty;
            if (!ot) {
                ST_diag_error(&c->diag, e->line, e->col,
                              "internal: 'type_info' operand has no resolved type");
                return ST_ir_const_int(c->cur, e->ty, 0);
            }
            if (!ST_lower_tinfo_layout_ok(c, e->line, e->col))
                return ST_ir_const_int(c->cur, e->ty, 0);
            // the value is a copy of the same static record 'any' points at
            ST_ty_t *tity = c->sema->type_info_ty;
            ST_ty_t *tinfo_ptr = ST_ty_ptr(&c->sema->tys, tity);
            if (e->tyop.as_value)
                return ST_ir_const_tinfo(c->cur, tinfo_ptr, (u32)ST_lower_tinfo_idx(c, ot));
            ST_ir_inst_t *slot =
                ST_ir_alloca(c->fn, &c->sema->tys, tity, (ST_string_t){0}, e->line, e->col);
            ST_ir_inst_t *rec =
                ST_ir_const_tinfo(c->cur, tinfo_ptr, (u32)ST_lower_tinfo_idx(c, ot));
            ST_lower_raw_copy(c, slot, 0, rec, 0, tity->size, e->line, e->col);
            return slot;
        }

        default:
            ST_diag_error(&c->diag, e->line, e->col,
                          "internal: this expression form isn't lowered yet");
            return ST_ir_const_int(c->cur, e->ty, 0);
    }
}

static void ST_lower_body(ST_lower_ctx_t *c, ST_stmts_t *body) {
    ST_forrange(0, body->count) ST_lower_stmt(c, body->items[i]);
}

// 'p += n' / 'p -= n' on a pointer moves it by n elements, the same as 'p + n' / 'p - n'
static ST_ir_inst_t *ST_lower_compound_value(ST_lower_ctx_t *c, ST_stmt_t *s, ST_ty_t *ty,
                                             ST_ir_inst_t *cur, ST_ir_inst_t *rhs) {
    if (ty && ty->kind == ST_TY_PTR &&
        (ST_string_eq_cstr(s->assign.op, "+=") || ST_string_eq_cstr(s->assign.op, "-="))) {
        // widen to i64 first so a narrow or unsigned offset is not negated in its own width
        ST_ty_t *i64t = c->sema->tys.prim[ST_ti64];
        if (rhs->ty != i64t)
            rhs = ST_ir_cast(c->cur, i64t, rhs, s->line, s->col);
        if (ST_string_eq_cstr(s->assign.op, "-="))
            rhs = ST_ir_unop(c->cur, ST_IR_NEG, i64t, rhs, s->line, s->col);
        u32 scale = ty->inner && ty->inner->size ? ty->inner->size : 1;
        return ST_ir_addr(c->cur, ty, cur, rhs, scale, 0, s->line, s->col);
    }
    ST_ir_op_t op = ST_lower_compound_op(&c->diag, s->assign.op, s->line, s->col,
                                         ST_ty_is_float(ty), ty && !ty->is_signed);
    return ST_ir_binop(c->cur, op, ty, cur, rhs, s->line, s->col);
}

static void ST_lower_store_assign(ST_lower_ctx_t *c, ST_stmt_t *s, ST_ty_t *ty,
                                  ST_ir_inst_t *addr) {
    ST_ir_inst_t *rhs = ST_lower_expr(c, s->assign.rhs);
    if (!ST_string_eq_cstr(s->assign.op, "=")) {
        ST_ir_inst_t *cur = ST_ir_load(c->cur, ty, addr, s->line, s->col);
        rhs = ST_lower_compound_value(c, s, ty, cur, rhs);
    }
    ST_ir_store(c->cur, ty, addr, rhs, s->line, s->col);
}

static void ST_lower_multi_bind_one(ST_lower_ctx_t *c, ST_stmt_t *s, u32 i, ST_ir_inst_t *v,
                                    ST_ty_t *ty) {
    if (!v || !ty)
        return;

    b8 non_scalar = !ST_lower_ty_is_scalar(ty);

    if (s->multi.declare) {
        if (non_scalar) {
            ST_ir_inst_t *slot = ST_ir_alloca(c->fn, &c->sema->tys, ty, s->multi.names[i], s->line, s->col);
            if (ty->kind == ST_TY_STRING)
                ST_lower_string_copy(c, slot, v, s->line, s->col);
            else if (ty->kind == ST_TY_STRUCT || ty->kind == ST_TY_TAG_UNION)
                ST_lower_struct_copy(c, slot, 0, v, 0, ty, s->line, s->col);
            else
                ST_lower_raw_copy(c, slot, 0, v, 0, ty->size, s->line, s->col);
            ST_lower_bind_addr(c, s->multi.names[i], slot, ty);
        } else {
            ST_ir_inst_t *slot = ST_ir_alloca(c->fn, &c->sema->tys, ty, s->multi.names[i], s->line, s->col);
            ST_ir_store(c->cur, ty, slot, v, s->line, s->col);
            ST_lower_bind_addr(c, s->multi.names[i], slot, ty);
        }
        return;
    }

    ST_lower_bind_t *bind = ST_lower_scope_find(c, s->multi.names[i]);
    if (!bind) {
        ST_diag_error(&c->diag, s->line, s->col,
                      "internal: Unkown assignment target " ST_sv_fmt " is not a known local",
                      ST_sv_args(s->multi.names[i]));
        return;
    }

    if (non_scalar) {
        if (bind->kind != ST_BIND_ADDR) {
            ST_diag_error(&c->diag, s->line, s->col,
                          "internal: '" ST_sv_fmt "' has no memory address to copy a non-scalar "
                          "value into",
                          ST_sv_args(s->multi.names[i]));
            return;
        }
        if (ty->kind == ST_TY_STRING)
            ST_lower_string_copy(c, bind->slot, v, s->line, s->col);
        else if (ty->kind == ST_TY_STRUCT || ty->kind == ST_TY_TAG_UNION)
            ST_lower_struct_copy(c, bind->slot, 0, v, 0, ty, s->line, s->col);
        else
            ST_lower_raw_copy(c, bind->slot, 0, v, 0, ty->size, s->line, s->col);
        return;
    }

    if (bind->kind == ST_BIND_ADDR)
        ST_ir_store(c->cur, ty, bind->slot, v, s->line, s->col);
    else
        ST_ir_write_var(c->cur, bind->key, v);
}

static void ST_lower_array_elem_copy(ST_lower_ctx_t *c, ST_ir_inst_t *delem, ST_ir_inst_t *selem,
                                     ST_ty_t *ety, u32 line, u32 col) {
    if (ety->kind == ST_TY_STRUCT) {
        ST_lower_struct_copy(c, delem, 0, selem, 0, ety, line, col);
    } else if (ety->kind == ST_TY_STRING) {
        ST_ir_inst_t *sp = ST_lower_field_ptr(c, selem, 0, ety, line, col);
        ST_ir_inst_t *dp = ST_lower_field_ptr(c, delem, 0, ety, line, col);
        ST_lower_string_copy(c, dp, sp, line, col);
    } else if (ety->kind == ST_TY_ARRAY) {
        ST_ir_inst_t *sp = ST_lower_field_ptr(c, selem, 0, ety, line, col);
        ST_ir_inst_t *v = ST_ir_load(c->cur, ety, sp, line, col);
        ST_ir_inst_t *dp = ST_lower_field_ptr(c, delem, 0, ety, line, col);
        ST_ir_store(c->cur, ety, dp, v, line, col);
    } else if (ety->kind == ST_TY_TAG_UNION || ety->kind == ST_TY_SLICE ||
               ety->kind == ST_TY_DYN_ARRAY) {
        ST_lower_raw_copy(c, delem, 0, selem, 0, ety->size, line, col);
    } else if (ST_lower_ty_is_scalar(ety)) {
        ST_ir_inst_t *sp = ST_lower_field_ptr(c, selem, 0, ety, line, col);
        ST_ir_inst_t *v = ST_ir_load(c->cur, ety, sp, line, col);
        ST_ir_inst_t *dp = ST_lower_field_ptr(c, delem, 0, ety, line, col);
        ST_ir_store(c->cur, ety, dp, v, line, col);
    } else {
        ST_diag_error(&c->diag, line, col, "internal: array element type is not lowered yet.");
    }
}

static void ST_lower_array_copy(ST_lower_ctx_t *c, ST_ir_inst_t *dst, i32 doff, ST_ir_inst_t *src,
                                i32 soff, ST_ty_t *sty, u32 line, u32 col) {
    ST_ty_t *ety = sty->inner;
    u32 esz = ety->size;

    if (sty->count <= ST_LOWER_ARRAY_UNROLL_THRESHOLD) {
        ST_forrange(0, sty->count) {
            i32 eoff = (i32)(i * esz);
            ST_ir_inst_t *delem = ST_lower_field_ptr(c, dst, doff + eoff, ety, line, col);
            ST_ir_inst_t *selem = ST_lower_field_ptr(c, src, soff + eoff, ety, line, col);
            ST_lower_array_elem_copy(c, delem, selem, ety, line, col);
        }
        return;
    }

    ST_ty_t *ity = c->sema->tys.prim[ST_ti64];
    ST_ty_t *bty = c->sema->tys.prim[ST_tbool];
    ST_ty_t *ptr_ty = ST_ty_ptr(&c->sema->tys, ety);

    i64 loop_key_storage;
    void *key = &loop_key_storage;
    ST_ir_write_var(c->cur, key, ST_ir_const_int(c->cur, ity, 0));

    ST_ir_block_t *begin = ST_ir_block_new(c->fn, "arrcopy_begin");
    ST_ir_block_t *body = ST_ir_block_new(c->fn, "arrcopy_body");
    ST_ir_block_t *end = ST_ir_block_new(c->fn, "arrcopy_end");

    ST_ir_term_br(c->cur, begin, line, col);
    c->cur = begin;

    ST_ir_inst_t *i_v = ST_ir_read_var(c->cur, key, ity);
    ST_ir_inst_t *count_v = ST_ir_const_int(c->cur, ity, (i64)sty->count);
    ST_ir_inst_t *cond = ST_ir_binop(c->cur, ST_IR_ICMP_SLT, bty, i_v, count_v, line, col);
    ST_ir_term_condbr(c->cur, cond, body, end, line, col);
    ST_ir_block_seal(body);
    c->cur = body;

    ST_ir_inst_t *i_v2 = ST_ir_read_var(c->cur, key, ity);
    ST_ir_inst_t *delem = ST_ir_addr(c->cur, ptr_ty, dst, i_v2, esz, doff, line, col);
    ST_ir_inst_t *selem = ST_ir_addr(c->cur, ptr_ty, src, i_v2, esz, soff, line, col);
    ST_lower_array_elem_copy(c, delem, selem, ety, line, col);

    ST_ir_inst_t *next =
        ST_ir_binop(c->cur, ST_IR_ADD, ity, i_v2, ST_ir_const_int(c->cur, ity, 1), line, col);
    ST_ir_write_var(c->cur, key, next);
    ST_ir_term_br(c->cur, begin, line, col);

    ST_ir_block_seal(begin);
    ST_ir_block_seal(end);
    c->cur = end;
}

static void ST_lower_start_dead_block(ST_lower_ctx_t *c, u32 line, u32 col) {
    ST_ir_block_t *dead = ST_ir_block_new(c->fn, "dead");
    ST_ir_block_seal(dead);
    ST_ir_term_unreachable(dead, line, col);
    c->cur = dead;
}

static void ST_lower_array_lit_into(ST_lower_ctx_t *c, ST_ir_inst_t *base, i32 off, ST_ty_t *sty,
                                    ST_expr_t *lit) {
    if (sty->kind != ST_TY_ARRAY) {
        ST_diag_error(&c->diag, lit->line, lit->col,
                      "internal: positional literal construction isn't lowered "
                      "yet for this type");
        return;
    }
    ST_ty_t *ety = sty->inner;
    u32 esz = ety->size;
    ST_forrange(0, lit->struct_lit.inits.count) {
        if (i >= sty->count)
            break;
        ST_field_init_t *fi = &lit->struct_lit.inits.items[i];
        i32 eoff = off + (i32)(i * esz);
        if (ety->kind == ST_TY_STRUCT) {
            if (fi->value->kind == ST_EX_STRUCT_LIT)
                ST_lower_struct_lit_into(c, base, eoff, ety, fi->value);
            else {
                ST_ir_inst_t *src = ST_lower_lvalue_addr(c, fi->value);
                if (src)
                    ST_lower_struct_copy(c, base, eoff, src, 0, ety, fi->value->line,
                                         fi->value->col);
            }
        } else if (ety->kind == ST_TY_TAG_UNION) {
            ST_lower_value_into(c, base, eoff, ety, fi->value);
        } else if (ety->kind == ST_TY_STRING) {
            ST_ir_inst_t *src = ST_lower_string_addr(c, fi->value);
            ST_ir_inst_t *dp =
                ST_lower_field_ptr(c, base, eoff, ety, fi->value->line, fi->value->col);
            ST_lower_string_copy(c, dp, src, fi->value->line, fi->value->col);
        } else if (ety->kind == ST_TY_ARRAY) {
            if (fi->value->kind == ST_EX_STRUCT_LIT)
                ST_lower_array_lit_into(c, base, off, ety, fi->value);
            else {
                ST_ir_inst_t *src = ST_lower_lvalue_addr(c, fi->value);
                if (src)
                    ST_lower_array_copy(c, base, eoff, src, 0, ety, fi->value->line,
                                        fi->value->col);
            }
        } else if (ST_lower_ty_is_scalar(ety)) {
            ST_ir_inst_t *v = ST_lower_expr(c, fi->value);
            ST_ir_inst_t *fp =
                ST_lower_field_ptr(c, base, eoff, ety, fi->value->line, fi->value->col);
            ST_ir_store(c->cur, ety, fp, v, fi->value->line, fi->value->col);
        } else {
            ST_diag_error(&c->diag, fi->value->line, fi->value->col,
                          "internal: this array element type is not lowered yet.");
        }
    }
}

// @note: appends a decimal-encoded placeholder to sb: '\x01' for a bare
// variable reference (substituted with "[rbp-N]" at emission time) or
// '\x02' for an address-of reference (substituted with "rbp-N"), followed
// by the index into 'refs' and a '\x03' terminator.
static void ST_lower_asm_emit_placeholder(ST_sb_t *sb, b8 is_addr, u32 idx) {
    char buf[32];
    i32 n = snprintf(buf, sizeof(buf), "%c%u%c", is_addr ? 2 : 1, idx, 3);
    ST_forrange(0, (u32)n) ST_da_append(sb, buf[i]);
}

// @note: shared by the statement form (ST_lower_asm_stmt) and the
// expression form (ST_lower_expr's ST_EX_ASM case).
static ST_ir_inst_t *ST_lower_asm_tokens(ST_lower_ctx_t *c, ST_token_t *tokens, u32 n_tokens,
                                         ST_ty_t *ty, u32 line, u32 col) {
    ST_sb_t sb = {0};
    struct {
        ST_ir_inst_t **items;
        u32 count, capacity;
    } refs = {0};

    b8 have_line = 0;
    u32 last_line = 0;

    u32 i = 0;
    while (i < n_tokens) {
        ST_token_t *t = &tokens[i];

        b8 is_addr = 0;
        ST_lower_bind_t *bind = NULL;
        u32 advance = 1;

        if (t->kind == ST_TSYMBOL && ST_string_eq_cstr(t->text, "&") && i + 1 < n_tokens &&
            tokens[i + 1].kind == ST_TIDENT) {
            ST_lower_bind_t *b = ST_lower_scope_find(c, tokens[i + 1].text);
            if (b && b->kind == ST_BIND_ADDR) {
                is_addr = 1;
                bind = b;
                advance = 2;
            }
        }

        if (!bind && t->kind == ST_TIDENT) {
            ST_lower_bind_t *b = ST_lower_scope_find(c, t->text);
            if (b && b->kind == ST_BIND_ADDR)
                bind = b;
        }

        // preserve original line breaks (and re-indent) so the emitted asm
        // reads like the block the person actually wrote.
        if (!have_line || t->line != last_line) {
            if (have_line)
                ST_da_append(&sb, '\n');
            ST_append_to_builder(&sb, "    ");
            have_line = 1;
            last_line = t->line;
        } else {
            ST_da_append(&sb, ' ');
        }

        if (bind) {
            ST_lower_asm_emit_placeholder(&sb, is_addr, refs.count);
            ST_da_append_arena(c->arena, &refs, bind->slot);
            i += advance;
            continue;
        }

        for (u32 k = 0; k < t->text.len; k++)
            ST_da_append(&sb, t->text.data[k]);
        i += 1;
    }
    if (have_line)
        ST_da_append(&sb, '\n');

    ST_string_t tmpl = {0};
    tmpl.len = sb.count;
    if (sb.count) {
        tmpl.data = ST_arena_push(c->arena, sb.count);
        memcpy(tmpl.data, sb.items, sb.count);
    }
    if (sb.items)
        free(sb.items);

    return ST_ir_inline_asm(c->cur, tmpl, refs.items, refs.count, ty, line, col);
}

static void ST_lower_asm_stmt(ST_lower_ctx_t *c, ST_stmt_t *s) {
    ST_lower_asm_tokens(c, s->asm_.tokens, s->asm_.n_tokens, NULL, s->line, s->col);
}

static b8 ST_expr_root_is(ST_expr_t *e, ST_string_t name) {
    if (!e)
        return 0;
    switch (e->kind) {
        case ST_EX_IDENT:
            return ST_string_eq(e->name, name);
        case ST_EX_FIELD:
            return ST_expr_root_is(e->field.base, name);
        case ST_EX_INDEX:
            return ST_expr_root_is(e->index.base, name);
        default:
            return 0;
    }
}

// Conservative: returns 1 the moment it can't prove 'name' is left alone.
// Anything opaque (raw '#asm' text, pack/fold expansion) counts as unsafe
// rather than being traced through, since we can't see what it does.
static b8 ST_expr_unsafe_for_promote(ST_expr_t *e, ST_string_t name) {
    if (!e)
        return 0;
    switch (e->kind) {
        case ST_EX_UNARY:
            if (ST_string_eq_cstr(e->unary.op, "&") && ST_expr_root_is(e->unary.operand, name))
                return 1;
            return ST_expr_unsafe_for_promote(e->unary.operand, name);
        case ST_EX_BINARY:
            return ST_expr_unsafe_for_promote(e->bin.l, name) ||
                  ST_expr_unsafe_for_promote(e->bin.r, name);
        case ST_EX_CALL: {
            if (ST_expr_unsafe_for_promote(e->call.callee, name))
                return 1;
            for (u32 k = 0; k < e->call.args.count; k++)
                if (ST_expr_unsafe_for_promote(e->call.args.items[k].value, name))
                    return 1;
            return 0;
        }
        case ST_EX_FIELD:
            return ST_expr_unsafe_for_promote(e->field.base, name);
        case ST_EX_INDEX:
            return ST_expr_unsafe_for_promote(e->index.base, name) ||
                  ST_expr_unsafe_for_promote(e->index.index, name);
        case ST_EX_CAST:
            return ST_expr_unsafe_for_promote(e->cast.operand, name);
        case ST_EX_STRUCT_LIT:
            for (u32 k = 0; k < e->struct_lit.inits.count; k++)
                if (ST_expr_unsafe_for_promote(e->struct_lit.inits.items[k].value, name))
                    return 1;
            return 0;
        case ST_EX_STR_FROM_RAW:
            return ST_expr_unsafe_for_promote(e->str_from_raw.ptr, name) ||
                  ST_expr_unsafe_for_promote(e->str_from_raw.len, name);
        case ST_EX_ASM:
        case ST_EX_PACK_FOLD:
            return 1;
        default:
            return 0;
    }
}

static b8 ST_stmt_unsafe_for_promote(ST_stmt_t *s, ST_string_t name) {
    if (!s)
        return 0;
    switch (s->kind) {
        case ST_ST_EXPR:
            return ST_expr_unsafe_for_promote(s->expr, name);
        case ST_ST_DECL:
            return ST_expr_unsafe_for_promote(s->decl.init, name);
        case ST_ST_ASSIGN:
            if (ST_expr_root_is(s->assign.lhs, name))
                return 1;
            return ST_expr_unsafe_for_promote(s->assign.lhs, name) ||
                  ST_expr_unsafe_for_promote(s->assign.rhs, name);
        case ST_ST_MULTI_BIND: {
            if (!s->multi.declare)
                for (u32 k = 0; k < s->multi.n_names; k++)
                    if (ST_string_eq(s->multi.names[k], name))
                        return 1;
            for (u32 k = 0; k < s->multi.values.count; k++)
                if (ST_expr_unsafe_for_promote(s->multi.values.items[k], name))
                    return 1;
            return 0;
        }
        case ST_ST_IF:
            if (ST_expr_unsafe_for_promote(s->if_.cond, name))
                return 1;
            for (u32 k = 0; k < s->if_.then_body.count; k++)
                if (ST_stmt_unsafe_for_promote(s->if_.then_body.items[k], name))
                    return 1;
            return ST_stmt_unsafe_for_promote(s->if_.else_stmt, name);
        case ST_ST_SWITCH:
            if (ST_expr_unsafe_for_promote(s->switch_.cond, name))
                return 1;
            for (u32 k = 0; k < s->switch_.cases.count; k++) {
                ST_case_t *cs = &s->switch_.cases.items[k];
                for (u32 j = 0; j < cs->values.count; j++)
                    if (ST_expr_unsafe_for_promote(cs->values.items[j], name))
                        return 1;
                for (u32 j = 0; j < cs->body.count; j++)
                    if (ST_stmt_unsafe_for_promote(cs->body.items[j], name))
                        return 1;
            }
            return 0;
        case ST_ST_WHILE:
            if (ST_expr_unsafe_for_promote(s->while_.cond, name))
                return 1;
            for (u32 k = 0; k < s->while_.body.count; k++)
                if (ST_stmt_unsafe_for_promote(s->while_.body.items[k], name))
                    return 1;
            return 0;
        case ST_ST_FOR_RANGE:
            if (ST_expr_unsafe_for_promote(s->for_range.lo, name) ||
                ST_expr_unsafe_for_promote(s->for_range.hi, name))
                return 1;
            for (u32 k = 0; k < s->for_range.body.count; k++)
                if (ST_stmt_unsafe_for_promote(s->for_range.body.items[k], name))
                    return 1;
            return 0;
        case ST_ST_FOR_ARRAY:
            if (ST_expr_unsafe_for_promote(s->for_array.target, name))
                return 1;
            for (u32 k = 0; k < s->for_array.body.count; k++)
                if (ST_stmt_unsafe_for_promote(s->for_array.body.items[k], name))
                    return 1;
            return 0;
        case ST_ST_RETURN:
            for (u32 k = 0; k < s->ret.values.count; k++)
                if (ST_expr_unsafe_for_promote(s->ret.values.items[k], name))
                    return 1;
            return 0;
        case ST_ST_BLOCK:
        case ST_ST_EXPANSION:
        case ST_ST_SPLICE:
            for (u32 k = 0; k < s->block.count; k++)
                if (ST_stmt_unsafe_for_promote(s->block.items[k], name))
                    return 1;
            return 0;
        case ST_ST_DEFER:
            return ST_stmt_unsafe_for_promote(s->defer_stmt, name);
        case ST_ST_ASM:
        case ST_ST_PACK_EXPAND:
            return 1;
        default:
            return 0; // BREAK/CONTINUE/LABEL/GODOWN carry no expressions
    }
}

static b8 ST_local_array_is_const_promotable(ST_lower_ctx_t *c, ST_stmt_t *decl_stmt) {
    ST_ty_t *ty = decl_stmt->decl.te ? ST_lower_tyexpr(c, decl_stmt->decl.te) : NULL;
    ST_expr_t *init = decl_stmt->decl.init;
    if (!init || init->kind != ST_EX_STRUCT_LIT || !init->struct_lit.is_bracket_lit)
        return 0;
    ST_ty_t *ety = init->ty && init->ty->inner ? init->ty->inner : (ty ? ty->inner : NULL);
    if (!ety || !(ST_ty_is_int(ety) || ety->kind == ST_TY_CHAR || ety->kind == ST_TY_BOOL))
        return 0;
    for (u32 k = 0; k < init->struct_lit.inits.count; k++) {
        i64 dummy;
        if (!ST_const_eval(c->sema, init->struct_lit.inits.items[k].value, &dummy))
            return 0;
    }
    if (!c->cur_fn_body)
        return 0;
    for (u32 k = 0; k < c->cur_fn_body->count; k++)
        if (ST_stmt_unsafe_for_promote(c->cur_fn_body->items[k], decl_stmt->decl.name))
            return 0;
    return 1;
}

static ST_string_t ST_lower_const_arr_name(ST_lower_ctx_t *c, ST_stmt_t *s) {
    char tmp[192];
    int n = snprintf(tmp, sizeof(tmp), "__st_const_arr_" ST_sv_fmt "_L%uC%u",
                     ST_sv_args(c->fn->name), s->line, s->col);
    u8 *buf = ST_arena_push(c->arena, (u32)n);
    memcpy(buf, tmp, (u32)n);
    return (ST_string_t){.data = buf, .len = (u32)n};
}

static b8 ST_lower_arr_root_is_safe(ST_lower_ctx_t *c, ST_string_t name) {
    ST_ht_generic_t key = {.tag = name.data, .size = name.len};
    if (ST_ht_get(&c->safe_array_roots, key).tag)
        return 1;
    if (ST_ir_module_find_global(c->module, name))
        return 1;
    return ST_lower_scope_find(c, name) == NULL;
}

static b8 ST_lower_expr_is_noreturn_call(ST_lower_ctx_t *c, ST_expr_t *e) {
    if (!e || e->kind != ST_EX_CALL)
        return 0;
    ST_expr_t *callee = e->call.callee;
    if (callee->kind == ST_EX_IDENT && !ST_lower_scope_find(c, callee->name)) {
        ST_string_t name = callee->name;
        ST_ht_generic_t key = {.tag = name.data, .size = name.len};
        ST_sym_t *sym = ST_ht_get(&c->sema->globals, key).tag;
        if (!sym || !sym->decl)
            return 0;
        if (sym->decl->kind == ST_DE_FN)
            return sym->decl->fn.sig.is_noreturn;
        if (sym->decl->kind == ST_DE_EXTERN_FN)
            return sym->decl->extern_fn.sig.is_noreturn;
        return 0;
    }
    ST_ty_t *cty = callee->ty;
    if (cty && cty->kind == ST_TY_PTR)
        cty = cty->inner;
    return cty && cty->kind == ST_TY_FN && cty->is_noreturn;
}

// Compound statements open a lexical scope: a declaration inside them that shadows an
// outer name must not leak out once the statement is done (defers have already run).
static void ST_lower_stmt(ST_lower_ctx_t *c, ST_stmt_t *s) {
    u32 mark = c->shadows.count;
    ST_lower_stmt_impl(c, s);
    switch (s->kind) {
        case ST_ST_IF:
        case ST_ST_SWITCH:
        case ST_ST_WHILE:
        case ST_ST_FOR_RANGE:
        case ST_ST_FOR_ARRAY:
        case ST_ST_BLOCK:
        case ST_ST_EXPANSION:
        case ST_ST_SPLICE:
            ST_lower_scope_restore(c, mark);
            break;
        default:
            break;
    }
}

static void ST_lower_stmt_impl(ST_lower_ctx_t *c, ST_stmt_t *s) {
    if (s->kind != ST_ST_LABEL && ST_ir_block_is_terminated(c->cur))
        return;
    switch (s->kind) {
        case ST_ST_EXPR:
            ST_lower_expr(c, s->expr);
            if (ST_lower_expr_is_noreturn_call(c, s->expr)) {
                ST_lower_run_defers(c, 0);
                ST_ir_term_unreachable(c->cur, s->line, s->col);
                ST_lower_start_dead_block(c, s->line, s->col);
            }
            break;

        case ST_ST_DECL: {
            ST_ty_t *ty = s->decl.te     ? ST_lower_tyexpr(c, s->decl.te)
                          : s->decl.init ? s->decl.init->ty
                                         : NULL;
            if (!ty) {
                ST_diag_error(&c->diag, s->line, s->col,
                              "internal: declaration has no resolvable type");
                break;
            }

            b8 looks_like_infer_count_placeholder =
                s->decl.te && s->decl.te->kind == ST_TE_ARRAY && !s->decl.te->is_dynamic &&
                !s->decl.te->count_expr;
            if (looks_like_infer_count_placeholder && s->decl.init &&
                s->decl.init->kind == ST_EX_STRUCT_LIT && !s->decl.init->struct_lit.type_name.len &&
                !s->decl.init->struct_lit.is_bracket_lit) {
                u32 count = s->decl.init->struct_lit.inits.count;
                ty = ST_ty_array(&c->sema->tys, ty->inner, count);
            }

            if (ty->kind == ST_TY_STRUCT) {
                ST_ir_inst_t *slot = ST_ir_alloca(c->fn, &c->sema->tys, ty, s->decl.name, s->line, s->col);
                ST_lower_struct_zero(c, slot, 0, ty, s->line, s->col);
                if (s->decl.init) {
                    if (s->decl.init->kind == ST_EX_STRUCT_LIT)
                        ST_lower_struct_lit_into(c, slot, 0, ty, s->decl.init);
                    else {
                        ST_ir_inst_t *src = ST_lower_lvalue_addr(c, s->decl.init);
                        if (src)
                            ST_lower_struct_copy(c, slot, 0, src, 0, ty, s->line, s->col);
                    }
                }
                ST_lower_bind_addr(c, s->decl.name, slot, ty);
                break;
            }

            if (ty->kind == ST_TY_TAG_UNION) {
                ST_ir_inst_t *slot = ST_ir_alloca(c->fn, &c->sema->tys, ty, s->decl.name, s->line, s->col);
                // A union declared without a value is its first variant with a zeroed payload.
                if (!s->decl.init)
                    ST_lower_raw_zero(c, slot, 0, ty->size, s->line, s->col);
                if (s->decl.init) {
                    if (ST_lower_is_union_construct(s->decl.init))
                        ST_lower_union_construct_into(c, slot, 0, ty, s->decl.init);
                    else {
                        ST_ir_inst_t *src = ST_lower_lvalue_addr(c, s->decl.init);
                        if (src)
                            ST_lower_raw_copy(c, slot, 0, src, 0, ty->size, s->line, s->col);
                    }
                }
                ST_lower_bind_addr(c, s->decl.name, slot, ty);
                break;
            }

            if (ty->kind == ST_TY_STRING) {
                ST_ir_inst_t *slots = ST_ir_alloca(c->fn, &c->sema->tys, ty, s->decl.name, s->line, s->col);
                if (s->decl.init) {
                    ST_ir_inst_t *src = ST_lower_string_addr(c, s->decl.init);
                    if (src)
                        ST_lower_string_copy(c, slots, src, s->line, s->col);
                } else {
                    ST_ty_t *dty = ST_ty_ptr(&c->sema->tys, c->sema->tys.prim[ST_tchar]);
                    ST_ty_t *lty = c->sema->tys.prim[ST_ti64];
                    ST_ir_inst_t *p = ST_lower_field_ptr(c, slots, 0, dty, s->line, s->col);
                    ST_ir_store(c->cur, dty, p, ST_ir_const_int(c->cur, dty, 0), s->line, s->col);
                    p = ST_lower_field_ptr(c, slots, 8, lty, s->line, s->col);
                    ST_ir_store(c->cur, lty, p, ST_ir_const_int(c->cur, lty, 0), s->line, s->col);
                }
                ST_lower_bind_addr(c, s->decl.name, slots, ty);
                break;
            }
            if (ty->kind == ST_TY_ARRAY && ST_local_array_is_const_promotable(c, s)) {
                ST_string_t gname = ST_lower_const_arr_name(c, s);
                ST_ir_module_add_global(c->module, gname, ty, 0, 0, 0, 0, 0);
                ST_ir_global_var_t *g = ST_ir_module_find_global(c->module, gname);
                u32 elem_size = ty->inner->size;
                for (u32 k = 0; k < s->decl.init->struct_lit.inits.count; k++) {
                    i64 v = 0;
                    ST_const_eval(c->sema, s->decl.init->struct_lit.inits.items[k].value, &v);
                    ST_ir_global_add_field_init(c->arena, g, k * elem_size, elem_size, 0, v, 0);
                }
                ST_ty_t *ptr_ty = ST_ty_ptr(&c->sema->tys, ty);
                ST_ir_inst_t *addr = ST_ir_global_addr(c->cur, ptr_ty, gname, s->line, s->col);
                ST_lower_bind_addr(c, s->decl.name, addr, ty);
                ST_ht_generic_t *hk = ST_arena_push(c->arena, sizeof(*hk));
                hk->tag = s->decl.name.data;
                hk->size = s->decl.name.len;
                ST_ht_set(&c->safe_array_roots, hk, (ST_ht_generic_t){.tag = (void *)1, .size = 0});
                break;
            }
            if (ty->kind == ST_TY_ARRAY || ty->kind == ST_TY_DYN_ARRAY ||
                ty->kind == ST_TY_SLICE) {
                ST_ir_inst_t *slot = ST_ir_alloca(c->fn, &c->sema->tys, ty, s->decl.name, s->line, s->col);
                if (ty->kind == ST_TY_DYN_ARRAY || ty->kind == ST_TY_SLICE)
                    ST_lower_dyn_array_zero(c, slot, 0, ty, s->line, s->col);
                else
                    ST_lower_array_zero(c, slot, 0, ty, s->line, s->col);

                if (s->decl.init) {
                    if (ty->kind == ST_TY_SLICE || ty->kind == ST_TY_DYN_ARRAY) {
                        if (s->decl.init->kind == ST_EX_STRUCT_LIT &&
                            s->decl.init->struct_lit.is_bracket_lit)
                            ST_lower_bracket_lit_into(c, slot, ty, s->decl.init);
                        else if (s->decl.init->kind == ST_EX_STRUCT_LIT)
                            ST_lower_struct_lit_into(c, slot, 0, ty, s->decl.init);
                        else if (ty->kind == ST_TY_SLICE && s->decl.init->ty &&
                                s->decl.init->ty->kind == ST_TY_ARRAY &&
                                s->decl.init->ty->inner == ty->inner) {
                            ST_ir_inst_t *arr_addr = ST_lower_lvalue_addr(c, s->decl.init);
                            if (arr_addr) {
                                ST_ty_t *ptr_ty = ST_ty_ptr(&c->sema->tys, ty->inner);
                                ST_ir_inst_t *ptr_field =
                                    ST_lower_field_ptr(c, slot, 0, ptr_ty, s->line, s->col);
                                ST_ir_store(c->cur, ptr_ty, ptr_field, arr_addr, s->line, s->col);

                                ST_ty_t *len_ty = c->sema->tys.prim[ST_ti64];
                                ST_ir_inst_t *len_field =
                                    ST_lower_field_ptr(c, slot, 8, len_ty, s->line, s->col);
                                ST_ir_store(c->cur, len_ty, len_field,
                                           ST_ir_const_int(c->cur, len_ty,
                                                          (i64)s->decl.init->ty->count),
                                           s->line, s->col);
                            }
                        } else {
                            ST_ir_inst_t *src = ST_lower_lvalue_addr(c, s->decl.init);
                            if (src)
                                ST_lower_fields_copy(c, slot, 0, src, 0, ty, s->line, s->col);
                        }
                    } else if (s->decl.init->kind == ST_EX_STRUCT_LIT)
                        ST_lower_array_lit_into(c, slot, 0, ty, s->decl.init);
                    else {
                        ST_ir_inst_t *src = ST_lower_lvalue_addr(c, s->decl.init);
                        if (src)
                            ST_lower_array_copy(c, slot, 0, src, 0, ty, s->line, s->col);
                    }
                }
                ST_lower_bind_addr(c, s->decl.name, slot, ty);
                break;
            }

            if (!ST_lower_ty_is_scalar(ty)) {
                ST_diag_error(&c->diag, s->line, s->col,
                              "internal: this declaration type isn't lowered yet "
                              "(arrays come later)");
                break;
            }

            ST_ir_inst_t *init;
            if (s->decl.init)
                init = ST_lower_expr(c, s->decl.init);
            else if (ST_ty_is_float(ty))
                init = ST_ir_const_float(c->cur, ty, 0.0);
            else
                init = ST_ir_const_int(c->cur, ty, 0);

            if (init && init->ty && init->ty != ty) {
                b8 same_repr = init->ty->size == ty->size &&
                               ((ST_ty_is_int(init->ty) && ST_ty_is_int(ty)) ||
                                (ST_ty_is_float(init->ty) && ST_ty_is_float(ty)));
                if (same_repr)
                    init->ty = ty;
                else
                    init = ST_ir_cast(c->cur, ty, init, s->line, s->col);
            }

            {
                ST_ir_inst_t *slot = ST_ir_alloca(c->fn, &c->sema->tys, ty, s->decl.name, s->line, s->col);
                ST_ir_store(c->cur, ty, slot, init, s->line, s->col);
                ST_lower_bind_addr(c, s->decl.name, slot, ty);
            }
            break;
        }

        case ST_ST_ASSIGN: {
            ST_expr_t *lhs = s->assign.lhs;

            if (lhs->ty && lhs->ty->kind == ST_TY_STRUCT) {
                if (!ST_string_eq_cstr(s->assign.op, "=")) {
                    ST_diag_error(&c->diag, s->line, s->col,
                                  "internal: compound assignment on struct values "
                                  "isn't a thing");
                    break;
                }
                ST_ir_inst_t *dst = ST_lower_lvalue_addr(c, lhs);
                if (!dst)
                    break;
                if (s->assign.rhs->kind == ST_EX_STRUCT_LIT) {
                    ST_lower_struct_zero(c, dst, 0, lhs->ty, s->line, s->col);
                    ST_lower_struct_lit_into(c, dst, 0, lhs->ty, s->assign.rhs);
                } else {
                    ST_ir_inst_t *src = ST_lower_lvalue_addr(c, s->assign.rhs);
                    if (src)
                        ST_lower_struct_copy(c, dst, 0, src, 0, lhs->ty, s->line, s->col);
                }
                break;
            }
            if (lhs->ty && lhs->ty->kind == ST_TY_TAG_UNION) {
                if (!ST_string_eq_cstr(s->assign.op, "=")) {
                    ST_diag_error(&c->diag, s->line, s->col,
                                  "internal: compound assignment on %s values "
                                  "isn't a thing", ST_keyword_names[ST_kunion]);
                    break;
                }
                ST_ir_inst_t *dst = ST_lower_lvalue_addr(c, lhs);
                if (!dst)
                    break;
                if (ST_lower_is_union_construct(s->assign.rhs))
                    ST_lower_union_construct_into(c, dst, 0, lhs->ty, s->assign.rhs);
                else {
                    ST_ir_inst_t *src = ST_lower_lvalue_addr(c, s->assign.rhs);
                    if (src)
                        ST_lower_raw_copy(c, dst, 0, src, 0, lhs->ty->size, s->line, s->col);
                }
                break;
            }
            if (lhs->ty && lhs->ty->kind == ST_TY_STRING) {
                if (!ST_string_eq_cstr(s->assign.op, "=")) {
                    ST_diag_error(&c->diag, s->line, s->col,
                                  "internal: compound assignment on strings is not a thing");
                    break;
                }
                ST_ir_inst_t *dst = ST_lower_lvalue_addr(c, lhs);
                ST_ir_inst_t *src = dst ? ST_lower_string_addr(c, s->assign.rhs) : NULL;
                if (dst && src)
                    ST_lower_string_copy(c, dst, src, s->line, s->col);
                break;
            }

            if (lhs->ty && (lhs->ty->kind == ST_TY_SLICE || lhs->ty->kind == ST_TY_ARRAY) &&
                ST_string_eq_cstr(s->assign.op, "=")) {
                ST_ir_inst_t *dst = ST_lower_lvalue_addr(c, lhs);
                if (dst)
                    ST_lower_value_into(c, dst, 0, lhs->ty, s->assign.rhs);
                break;
            }

            if (lhs->kind == ST_EX_FIELD || lhs->kind == ST_EX_INDEX) {
                ST_ir_inst_t *addr = ST_lower_lvalue_addr(c, lhs);
                if (addr)
                    ST_lower_store_assign(c, s, lhs->ty, addr);
                break;
            }

            if (lhs->kind == ST_EX_UNARY && ST_string_eq_cstr(lhs->unary.op, "*")) {
                if (!ST_lower_ty_is_scalar(lhs->ty)) {
                    ST_diag_error(&c->diag, s->line, s->col,
                                  "internal: storing aggregates through pointers "
                                  "isn't lowered yet "
                                  "(lands with struct lowering)");
                    break;
                }
                ST_ir_inst_t *addr = ST_lower_expr(c, lhs->unary.operand);
                ST_lower_store_assign(c, s, lhs->ty, addr);
                break;
            }

            if (lhs->kind != ST_EX_IDENT) {
                ST_diag_error(&c->diag, s->line, s->col,
                              "internal: only assignment to locals and '*ptr' targets is "
                              "lowered right now (field/index targets land with structs)");
                break;
            }

            ST_lower_bind_t *bind = ST_lower_scope_find(c, lhs->name);
            if (!bind) {
                ST_ir_global_var_t *g = ST_ir_module_find_global(c->module, lhs->name);
                if (g) {
                    ST_ty_t *ptr_ty = ST_ty_ptr(&c->sema->tys, g->ty);
                    ST_ir_inst_t *addr =
                        ST_ir_global_addr(c->cur, ptr_ty, lhs->name, s->line, s->col);
                    ST_lower_store_assign(c, s, lhs->ty ? lhs->ty : g->ty, addr);
                    break;
                }
                ST_diag_error(&c->diag, s->line, s->col,
                              "internal: assignment target '" ST_sv_fmt "' is not a known local",
                              ST_sv_args(lhs->name));
                break;
            }

            if (bind->kind == ST_BIND_ADDR) {
                ST_lower_store_assign(c, s, lhs->ty ? lhs->ty : bind->ty, bind->slot);
                break;
            }

            ST_ir_inst_t *rhs = ST_lower_expr(c, s->assign.rhs);
            if (!ST_string_eq_cstr(s->assign.op, "=")) {
                ST_ir_inst_t *cur = ST_ir_read_var(c->cur, bind->key, lhs->ty);
                rhs = ST_lower_compound_value(c, s, lhs->ty, cur, rhs);
            }
            ST_ir_write_var(c->cur, bind->key, rhs);
            break;
        }

        case ST_ST_RETURN: {
            b8 arr_to_slice_ret = s->ret.values.count == 1 && s->ret.values.items[0]->ty &&
                                  s->ret.values.items[0]->ty->kind == ST_TY_ARRAY && c->ret_ty &&
                                  c->ret_ty->kind == ST_TY_SLICE;
            b8 agg_ret = !arr_to_slice_ret && s->ret.values.count == 1 &&
                        s->ret.values.items[0]->ty &&
                        ST_lower_ty_is_part_aggregate(s->ret.values.items[0]->ty);
            b8 str_ret = s->ret.values.count == 1 && s->ret.values.items[0]->ty &&
                        s->ret.values.items[0]->ty->kind == ST_TY_STRING;

            ST_ir_inst_t **vals;
            u32 n_vals;

            if (arr_to_slice_ret) {
                ST_expr_t *re = s->ret.values.items[0];
                b8 safe = re->kind == ST_EX_IDENT && ST_lower_arr_root_is_safe(c, re->name);
                if (!safe) {
                    ST_diag_error(&c->diag, re->line, re->col,
                                  "cannot return a slice into this array: its storage is this "
                                  "function's stack and mutated/dynamic content can't be moved "
                                  "to a static address automatically -- return a dynamic array "
                                  "('[..]T', heap-owned) and copy into it instead, or write "
                                  "into a caller-supplied buffer parameter");
                    vals = ST_arena_push(c->arena, sizeof(*vals) * 2);
                    n_vals = 2;
                    ST_ty_t *ptr_ty0 = ST_ty_ptr(&c->sema->tys, c->ret_ty->inner);
                    vals[0] = ST_ir_const_int(c->cur, ptr_ty0, 0);
                    vals[1] = ST_ir_const_int(c->cur, c->sema->tys.prim[ST_ti64], 0);
                } else {
                    vals = ST_arena_push(c->arena, sizeof(*vals) * 2);
                    n_vals = 0;
                    if (!ST_lower_push_array_as_slice_arg(c, vals, &n_vals, re, c->ret_ty))
                        n_vals = 0;
                }
            } else if (agg_ret) {
                ST_ty_t *st = s->ret.values.items[0]->ty;
                ST_ir_inst_t *addr = ST_lower_struct_addr(c, s->ret.values.items[0], st);
                u32 n_eb = ST_abi_part_count(st);
                // '[..]T' returned from a function declared '-> []T': only the {items, count}
                // header is returned, so use the slice's part count. Counting the 24-byte
                // dyn-array parts here makes the callee and caller disagree on the ABI.
                if (st->kind == ST_TY_DYN_ARRAY && c->ret_ty && c->ret_ty->kind == ST_TY_SLICE)
                    n_eb = ST_abi_part_count(c->ret_ty);
                vals = n_eb ? ST_arena_push(c->arena, sizeof(*vals) * n_eb) : NULL;
                n_vals = n_eb;
                ST_forrange(0, n_eb) {
                    ST_ty_t *ebty = ST_lower_part_ty(c, st, i);
                    if (!addr) {
                        vals[i] = ST_ir_const_int(c->cur, ebty, 0);
                        continue;
                    }
                    vals[i] = ST_lower_load_part(c, addr, st, ebty, i, s->line, s->col);
                }
            } else if (str_ret) {
                ST_ir_inst_t *addr = ST_lower_string_addr(c, s->ret.values.items[0]);
                ST_ty_t *ptr_ty = ST_ty_ptr(&c->sema->tys, c->sema->tys.prim[ST_tchar]);
                ST_ty_t *len_ty = c->sema->tys.prim[ST_ti64];
                vals = ST_arena_push(c->arena, sizeof(*vals) * 2);
                n_vals = 2;
                if (!addr) {
                    vals[0] = ST_ir_const_int(c->cur, ptr_ty, 0);
                    vals[1] = ST_ir_const_int(c->cur, len_ty, 0);
                } else {
                    ST_ir_inst_t *pp = ST_lower_field_ptr(c, addr, 0, ptr_ty, s->line, s->col);
                    vals[0] = ST_ir_load(c->cur, ptr_ty, pp, s->line, s->col);
                    ST_ir_inst_t *lp = ST_lower_field_ptr(c, addr, 8, len_ty, s->line, s->col);
                    vals[1] = ST_ir_load(c->cur, len_ty, lp, s->line, s->col);
                }
            } else {
                u32 total_eb = 0;
                ST_forrange(0, s->ret.values.count) {
                    ST_ty_t *vty = s->ret.values.items[i]->ty;
                    total_eb += vty ? ST_abi_part_count(vty) : 1;
                }
                vals = total_eb ? ST_arena_push(c->arena, sizeof(*vals) * total_eb) : NULL;
                u32 vi = 0;
                ST_forrange(0, s->ret.values.count) {
                    ST_expr_t *rv = s->ret.values.items[i];
                    ST_ty_t *vty = rv->ty;
                    if (ST_lower_ty_is_part_aggregate(vty)) {
                        ST_ir_inst_t *addr = ST_lower_struct_addr(c, rv, vty);
                        u32 n_eb = ST_abi_part_count(vty);
                        ST_ty_t *decl_ty = i < c->n_ret_decl ? c->ret_decl[i] : NULL;
                        if (vty->kind == ST_TY_DYN_ARRAY && decl_ty && decl_ty->kind == ST_TY_SLICE)
                            n_eb = ST_abi_part_count(decl_ty);
                        ST_forrange(0, n_eb) {
                            ST_ty_t *ebty = ST_lower_part_ty(c, vty, i);
                            if (!addr) {
                                vals[vi++] = ST_ir_const_int(c->cur, ebty, 0);
                                continue;
                            }
                            vals[vi++] = ST_lower_load_part(c, addr, vty, ebty, i, s->line, s->col);
                        }
                    } else if (vty && vty->kind == ST_TY_STRING) {
                        ST_ir_inst_t *addr = ST_lower_string_addr(c, rv);
                        ST_ty_t *ptr_ty = ST_ty_ptr(&c->sema->tys, c->sema->tys.prim[ST_tchar]);
                        ST_ty_t *len_ty = c->sema->tys.prim[ST_ti64];
                        if (!addr) {
                            vals[vi++] = ST_ir_const_int(c->cur, ptr_ty, 0);
                            vals[vi++] = ST_ir_const_int(c->cur, len_ty, 0);
                        } else {
                            ST_ir_inst_t *pp = ST_lower_field_ptr(c, addr, 0, ptr_ty, s->line, s->col);
                            vals[vi++] = ST_ir_load(c->cur, ptr_ty, pp, s->line, s->col);
                            ST_ir_inst_t *lp = ST_lower_field_ptr(c, addr, 8, len_ty, s->line, s->col);
                            vals[vi++] = ST_ir_load(c->cur, len_ty, lp, s->line, s->col);
                        }
                    } else if (vty && vty->kind == ST_TY_VOID) {
                        ST_lower_expr(c, rv);
                    } else {
                        vals[vi++] = ST_lower_expr(c, rv);
                    }
                }
                n_vals = vi;
            }

            ST_lower_run_defers(c, 0);
            ST_ir_term_ret(c->cur, vals, n_vals, s->line, s->col);
            ST_lower_start_dead_block(c, s->line, s->col);
            break;
        }

        case ST_ST_IF: {
            ST_ir_inst_t *cond = ST_lower_expr(c, s->if_.cond);
            if (!cond)
                break;

            ST_ir_block_t *then_b = ST_ir_block_new(c->fn, "if_then");
            ST_ir_block_t *else_b = s->if_.else_stmt ? ST_ir_block_new(c->fn, "if_else") : NULL;

            ST_ir_block_t *join = ST_ir_block_new(c->fn, "if_end");
            ST_ir_term_condbr(c->cur, cond, then_b, else_b ? else_b : join, s->line, s->col);

            u32 mark = c->defers.count;
            ST_ir_block_seal(then_b);
            c->cur = then_b;
            ST_lower_body(c, &s->if_.then_body);
            if (!ST_ir_block_is_terminated(c->cur)) {
                ST_lower_run_defers(c, mark);
                ST_ir_term_br(c->cur, join, s->line, s->col);
            }

            c->defers.count = mark;
            if (else_b) {
                ST_ir_block_seal(else_b);
                c->cur = else_b;
                ST_lower_stmt(c, s->if_.else_stmt);
                if (!ST_ir_block_is_terminated(c->cur)) {
                    ST_lower_run_defers(c, mark);
                    ST_ir_term_br(c->cur, join, s->line, s->col);
                }
                c->defers.count = mark;
            }
            ST_ir_block_seal(join);
            c->cur = join;
            if (join->preds.count == 0)
                ST_ir_term_unreachable(join, s->line, s->col);
        } break;

        case ST_ST_WHILE: {
            ST_ir_block_t *while_begin = ST_ir_block_new(c->fn, "while_begin");
            ST_ir_block_t *while_body = ST_ir_block_new(c->fn, "while_body");
            ST_ir_block_t *while_end = ST_ir_block_new(c->fn, "while_end");

            ST_ir_term_br(c->cur, while_begin, s->line, s->col);
            c->cur = while_begin;

            ST_ir_inst_t *cond = ST_lower_expr(c, s->while_.cond);
            if (!cond) {
                ST_ir_block_seal(while_begin);
                ST_ir_block_seal(while_end);
                c->cur = while_end;
                break;
            }
            ST_ir_term_condbr(c->cur, cond, while_body, while_end, s->line, s->col);
            ST_ir_block_seal(while_body);
            c->cur = while_body;

            u32 mark = c->defers.count;
            ST_lower_loop_t loop = {while_end, while_begin, mark, c->loop};

            c->loop = &loop;
            ST_lower_body(c, &s->while_.body);
            c->loop = loop.parent;

            if (!ST_ir_block_is_terminated(c->cur)) {
                ST_lower_run_defers(c, mark);
                ST_ir_term_br(c->cur, while_begin, s->line, s->col);
            }

            c->defers.count = mark;
            ST_ir_block_seal(while_begin);
            ST_ir_block_seal(while_end);
            c->cur = while_end;
        } break;

        case ST_ST_BREAK: {
            if (!c->loop) {
                ST_diag_error(&c->diag, s->line, s->col, "'break': used outside of a loop");
                break;
            }
            ST_lower_run_defers(c, c->loop->defer_count);
            ST_ir_term_br(c->cur, c->loop->br_target, s->line, s->col);
            ST_lower_start_dead_block(c, s->line, s->col);
        } break;

        case ST_ST_CONTINUE: {
            if (!c->loop) {
                ST_diag_error(&c->diag, s->line, s->col, "'continue': used outside of a loop");
                break;
            }
            ST_lower_run_defers(c, c->loop->split_defer ? c->loop->con_defer_count
                                                        : c->loop->defer_count);
            ST_ir_term_br(c->cur, c->loop->con_target, s->line, s->col);
            ST_lower_start_dead_block(c, s->line, s->col);
        } break;

        case ST_ST_EXPANSION: {
            ST_ir_block_t *exp_end = ST_ir_block_new(c->fn, "exp_end");
            u32 mark = c->defers.count;
            ST_lower_exp_t ex = {exp_end, mark, c->exp};
            c->exp = &ex;
            ST_forrange(0, s->block.count) ST_lower_stmt(c, s->block.items[i]);
            c->exp = ex.parent;
            if (!ST_ir_block_is_terminated(c->cur)) {
                ST_lower_run_defers(c, mark);
                ST_ir_term_br(c->cur, exp_end, s->line, s->col);
            }
            c->defers.count = mark;
            ST_ir_block_seal(exp_end);
            c->cur = exp_end;
            if (exp_end->preds.count == 0)
                ST_ir_term_unreachable(exp_end, s->line, s->col);
        } break;

        case ST_ST_SPLICE: {
            ST_lower_exp_t *ex = c->exp;
            if (!ex) {
                ST_diag_error(&c->diag, s->line, s->col, "internal: body(..) outside of a for_expansion");
                break;
            }
            ST_ir_block_t *splice_end = ST_ir_block_new(c->fn, "splice_end");
            u32 mark = c->defers.count;
            ST_lower_loop_t loop = {ex->end, splice_end, ex->defer_count, c->loop, mark, 1};
            c->loop = &loop;
            c->exp = ex->parent;
            ST_forrange(0, s->block.count) ST_lower_stmt(c, s->block.items[i]);
            c->exp = ex;
            c->loop = loop.parent;
            if (!ST_ir_block_is_terminated(c->cur)) {
                ST_lower_run_defers(c, mark);
                ST_ir_term_br(c->cur, splice_end, s->line, s->col);
            }
            c->defers.count = mark;
            ST_ir_block_seal(splice_end);
            c->cur = splice_end;
        } break;

        case ST_ST_BLOCK:
            ST_forrange(0, s->block.count) ST_lower_stmt(c, s->block.items[i]);
            break;

        case ST_ST_MULTI_BIND: {
            b8 call_from = (s->multi.n_names > 1 && s->multi.values.count == 1 &&
                            s->multi.values.items[0]->kind == ST_EX_CALL);
            if (call_from) {
                ST_expr_t *callee = s->multi.values.items[0];
                ST_ir_inst_t *call_val = ST_lower_call_raw(c, callee);
                ST_tys_t *ret_tys = NULL;
                if (callee->call.callee->kind == ST_EX_IDENT) {
                    ST_ir_fn_t *target = ST_ir_module_find_fn(c->module, callee->call.callee->name);
                    if (target)
                        ret_tys = &target->ty->rets;
                } else if (callee->call.callee->ty && callee->call.callee->ty->kind == ST_TY_FN) {
                    ret_tys = &callee->call.callee->ty->rets;
                }
                if (!ret_tys || ret_tys->count != s->multi.n_names)
                    break;

                // Eightbyte offset into the call's whole return, not the
                // logical return-value index
                u32 eb_offset = 0;
                ST_forrange(0, s->multi.n_names) {
                    ST_ty_t *rt = ret_tys->items[i];
                    u32 n_eb = ST_abi_part_count(rt);
                    ST_ir_inst_t *val;

                    if (ST_lower_ty_is_scalar(rt)) {
                        val = eb_offset == 0
                                  ? call_val
                                  : ST_ir_extract(c->cur, rt, call_val, eb_offset, s->line, s->col);
                    } else {
                        // Same reconstruction ST_lower_expr already does
                        // for a single string/struct/tag_union return.
                        ST_ir_inst_t *slot = ST_ir_alloca(c->fn, &c->sema->tys, rt, (ST_string_t){0}, s->line, s->col);
                        ST_forrange(0, n_eb) {
                            ST_ty_t *ebty = ST_lower_part_ty(c, rt, i);
                            u32 abs_eb = eb_offset + i;
                            ST_ir_inst_t *v = abs_eb == 0 ? call_val
                                                          : ST_ir_extract(c->cur, ebty, call_val,
                                                                          abs_eb, s->line, s->col);
                            ST_ir_inst_t *fp =
                                ST_lower_field_ptr(c, slot, (i32)(i * 8), ebty, s->line, s->col);
                            ST_ir_store(c->cur, ebty, fp, v, s->line, s->col);
                        }
                        val = slot;
                    }

                    ST_lower_multi_bind_one(c, s, i, val, rt);
                    eb_offset += n_eb;
                }
            }

            if (s->multi.values.count != s->multi.n_names)
                break;
#define ST_IR_TEMP_SIZE 256
            ST_ir_inst_t *vals[ST_IR_TEMP_SIZE] = {0};
            ST_ty_t *tys[ST_IR_TEMP_SIZE] = {0};
            u32 n = s->multi.n_names;
            if (n > ST_array_len(vals)) {
                ST_diag_error(&c->diag, s->line, s->col,
                              "internal: more than %u in a multi bind is not lowered yet",
                              ST_array_len(vals));
                break;
            }

            ST_forrange(0, n) {
                ST_expr_t *v = s->multi.values.items[i];
                tys[i] = v->ty;
                vals[i] = ST_lower_expr(c, v);
            }

            ST_forrange(0, n) {
                ST_lower_multi_bind_one(c, s, i, vals[i], tys[i]);
            }
        } break;

        case ST_ST_DEFER: {
            ST_da_append_arena(c->arena, &c->defers, s->defer_stmt);
        } break;

        case ST_ST_FOR_RANGE: {
            ST_ir_inst_t *lo_v = ST_lower_expr(c, s->for_range.lo);
            ST_ir_inst_t *hi_v = ST_lower_expr(c, s->for_range.hi);
            if (!lo_v || !hi_v)
                break;

            ST_ty_t *lo_ty = s->for_range.lo->ty;
            ST_ty_t *hi_ty = s->for_range.hi->ty;
            ST_ty_t *ity = lo_ty;
            if (hi_ty && (!ity || hi_ty->width > ity->width))
                ity = hi_ty;
            if (!ity)
                ity = c->sema->tys.prim[ST_ti64];

            if (s->for_range.iter_te)
                ity = ST_lower_tyexpr(c, s->for_range.iter_te);

            if (lo_v->ty != ity)
                lo_v = ST_ir_cast(c->cur, ity, lo_v, s->line, s->col);
            if (hi_v->ty != ity)
                hi_v = ST_ir_cast(c->cur, ity, hi_v, s->line, s->col);

            ST_ty_t *bty = c->sema->tys.prim[ST_tbool];
            ST_ir_inst_t *reversed =
                ST_ir_binop(c->cur, ity->is_signed ? ST_IR_ICMP_SLT : ST_IR_ICMP_ULT, bty, hi_v,
                            lo_v, s->line, s->col);

            ST_ir_inst_t *start_v = lo_v;
            if (!s->for_range.inclusive) {
                ST_ir_inst_t *reversed_ext = ST_ir_cast(c->cur, ity, reversed, s->line, s->col);
                start_v = ST_ir_binop(c->cur, ST_IR_SUB, ity, lo_v, reversed_ext, s->line, s->col);
            }

            b8 taken = 1;
            ST_ir_inst_t *slot = NULL;
            if (taken) {
                slot = ST_ir_alloca(c->fn, &c->sema->tys, ity, s->for_range.iter, s->line, s->col);
                ST_ir_store(c->cur, ity, slot, start_v, s->line, s->col);
                ST_lower_bind_addr(c, s->for_range.iter, slot, ity);
            } else {
                ST_ir_write_var(c->cur, s, start_v);
                ST_lower_bind_ssa(c, s->for_range.iter, s, ity);
            }

            ST_ir_block_t *for_begin = ST_ir_block_new(c->fn, "for_begin");
            ST_ir_block_t *for_body = ST_ir_block_new(c->fn, "for_body");
            ST_ir_block_t *for_step = ST_ir_block_new(c->fn, "for_step");
            ST_ir_block_t *for_end = ST_ir_block_new(c->fn, "for_end");

            ST_ir_term_br(c->cur, for_begin, s->line, s->col);
            c->cur = for_begin;
            ST_ir_inst_t *cur = taken ? ST_ir_load(c->cur, ity, slot, s->line, s->col)
                                      : ST_ir_read_var(c->cur, s, ity);

            ST_ir_op_t asc_op = s->for_range.inclusive
                                    ? (ity->is_signed ? ST_IR_ICMP_SLE : ST_IR_ICMP_ULE)
                                    : (ity->is_signed ? ST_IR_ICMP_SLT : ST_IR_ICMP_ULT);
            ST_ir_op_t desc_op = ity->is_signed ? ST_IR_ICMP_SGE : ST_IR_ICMP_UGE;
            // cond = reverse && cur desc_op
            ST_ir_inst_t *asc_cond = ST_ir_binop(c->cur, asc_op, bty, cur, hi_v, s->line, s->col);
            ST_ir_inst_t *desc_cond = ST_ir_binop(c->cur, desc_op, bty, cur, hi_v, s->line, s->col);
            ST_ir_inst_t *zero_b = ST_ir_const_int(c->cur, bty, 0);
            ST_ir_inst_t *not_rev =
                ST_ir_binop(c->cur, ST_IR_ICMP_EQ, bty, reversed, zero_b, s->line, s->col);
            ST_ir_inst_t *take_desc =
                ST_ir_binop(c->cur, ST_IR_AND, bty, reversed, desc_cond, s->line, s->col);
            ST_ir_inst_t *take_asc =
                ST_ir_binop(c->cur, ST_IR_AND, bty, not_rev, asc_cond, s->line, s->col);
            ST_ir_inst_t *cond =
                ST_ir_binop(c->cur, ST_IR_OR, bty, take_desc, take_asc, s->line, s->col);

            ST_ir_term_condbr(c->cur, cond, for_body, for_end, s->line, s->col);
            ST_ir_block_seal(for_body);
            c->cur = for_body;

            u32 defer_mark = c->defers.count;
            ST_lower_loop_t loop = {for_end, for_step, defer_mark, c->loop};
            c->loop = &loop;
            ST_lower_body(c, &s->for_range.body);
            c->loop = loop.parent;

            if (!ST_ir_block_is_terminated(c->cur)) {
                ST_lower_run_defers(c, defer_mark);
                ST_ir_term_br(c->cur, for_step, s->line, s->col);
            }
            c->defers.count = defer_mark;
            ST_ir_block_seal(for_step);
            c->cur = for_step;

            ST_ir_inst_t *cur2 = taken ? ST_ir_load(c->cur, ity, slot, s->line, s->col)
                                       : ST_ir_read_var(c->cur, s, ity);

            ST_ir_inst_t *rev_ext = ST_ir_cast(c->cur, ity, reversed, s->line, s->col);
            ST_ir_inst_t *step = ST_ir_binop(c->cur, ST_IR_MUL, ity, rev_ext,
                                             ST_ir_const_int(c->cur, ity, -2), s->line, s->col);

            step = ST_ir_binop(c->cur, ST_IR_ADD, ity, step, ST_ir_const_int(c->cur, ity, 1),
                               s->line, s->col);

            ST_ir_inst_t *next = ST_ir_binop(c->cur, ST_IR_ADD, ity, cur2, step, s->line, s->col);
            if (taken)
                ST_ir_store(c->cur, ity, slot, next, s->line, s->col);
            else
                ST_ir_write_var(c->cur, s, next);

            ST_ir_term_br(c->cur, for_begin, s->line, s->col);
            ST_ir_block_seal(for_begin);
            ST_ir_block_seal(for_end);
            c->cur = for_end;
        } break;

        case ST_ST_FOR_ARRAY: {
            ST_expr_t *target = s->for_array.target;
            ST_ty_t *tt = target->ty;
            if (!tt)
                break;

            ST_ty_t *ity = c->sema->tys.prim[ST_ti64];
            ST_ty_t *elem_ty = NULL;
            ST_ir_inst_t *data_ptr = NULL;
            ST_ir_inst_t *len_v = NULL;
            if (tt->kind == ST_TY_ARRAY) {
                elem_ty = tt->inner;
                data_ptr = ST_lower_lvalue_addr(c, target);
                len_v = ST_ir_const_int(c->cur, ity, (i64)tt->count);
            } else if (tt->kind == ST_TY_DYN_ARRAY || tt->kind == ST_TY_SLICE ||
                      tt->kind == ST_TY_STRING) {
                elem_ty = tt->kind == ST_TY_STRING ? c->sema->tys.prim[ST_tchar] : tt->inner;
                ST_ir_inst_t *base = tt->kind == ST_TY_STRING ? ST_lower_string_addr(c, target)
                                                               : ST_lower_lvalue_addr(c, target);
                if (!base)
                    break;
                ST_ty_t *dptr_ty = ST_ty_ptr(&c->sema->tys, elem_ty);
                ST_ir_inst_t *pfield = ST_lower_field_ptr(c, base, 0, dptr_ty, s->line, s->col);
                data_ptr = ST_ir_load(c->cur, dptr_ty, pfield, s->line, s->col);
                ST_ir_inst_t *lfield = ST_lower_field_ptr(c, base, 8, ity, s->line, s->col);
                len_v = ST_ir_load(c->cur, ity, lfield, s->line, s->col);
            } else {
                ST_diag_error(&c->diag, s->line, s->col,
                              "internal: cannot iterate a value of this type yet.");
                break;
            }
            if (!data_ptr || !elem_ty)
                break;
            ST_ir_write_var(c->cur, s, ST_ir_const_int(c->cur, ity, 0));
            ST_ir_block_t *for_begin = ST_ir_block_new(c->fn, "forarr_begin");
            ST_ir_block_t *for_body = ST_ir_block_new(c->fn, "forarr_body");
            ST_ir_block_t *for_step = ST_ir_block_new(c->fn, "forarr_step");
            ST_ir_block_t *for_end = ST_ir_block_new(c->fn, "forarr_end");

            ST_ir_term_br(c->cur, for_begin, s->line, s->col);
            c->cur = for_begin;

            ST_ir_inst_t *idx = ST_ir_read_var(c->cur, s, ity);
            ST_ir_inst_t *cond = ST_ir_binop(c->cur, ST_IR_ICMP_SLT, c->sema->tys.prim[ST_tbool],
                                             idx, len_v, s->line, s->col);
            ST_ir_term_condbr(c->cur, cond, for_body, for_end, s->line, s->col);
            ST_ir_block_seal(for_body);
            c->cur = for_body;

            if (s->for_array.spec_iter.len) {
                ST_ir_inst_t *islot = ST_ir_alloca(c->fn, &c->sema->tys, ity, s->for_array.spec_iter, s->line, s->col);
                ST_ir_store(c->cur, ity, islot, idx, s->line, s->col);
                ST_lower_bind_addr(c, s->for_array.spec_iter, islot, ity);
            }

            ST_ty_t *eptr_ty = ST_ty_ptr(&c->sema->tys, elem_ty);
            u32 scale = elem_ty->size ? elem_ty->size : 1;
            ST_ir_inst_t *elem_ptr =
                ST_ir_addr(c->cur, eptr_ty, data_ptr, idx, scale, 0, s->line, s->col);

            if (s->for_array.ref_iter) {
                ST_ir_inst_t *rslot = ST_ir_alloca(c->fn, &c->sema->tys, eptr_ty,
                                                   s->for_array.iter, s->line, s->col);
                ST_ir_store(c->cur, eptr_ty, rslot, elem_ptr, s->line, s->col);
                ST_lower_bind_addr(c, s->for_array.iter, rslot, eptr_ty);
            } else if (s->for_array.deref_iter) {
                if (elem_ty->kind != ST_TY_PTR) {
                    ST_diag_error(&c->diag, s->line, s->col,
                                  "internal: 'for *name : ...' needs a slice/array of "
                                  "pointers");
                    break;
                }
                ST_ir_inst_t *pv = ST_ir_load(c->cur, elem_ty, elem_ptr, s->line, s->col);
                ST_ty_t *deref_ty = elem_ty->inner;
                if (ST_lower_ty_is_scalar(deref_ty)) {
                    ST_ir_inst_t *dv = ST_ir_load(c->cur, deref_ty, pv, s->line, s->col);
                    ST_ir_inst_t *slot = ST_ir_alloca(c->fn, &c->sema->tys, deref_ty,
                                                      s->for_array.iter, s->line, s->col);
                    ST_ir_store(c->cur, deref_ty, slot, dv, s->line, s->col);
                    ST_lower_bind_addr(c, s->for_array.iter, slot, deref_ty);
                } else {
                    ST_lower_bind_addr(c, s->for_array.iter, pv, deref_ty);
                }
            } else if (ST_lower_ty_is_scalar(elem_ty)) {
                ST_ir_inst_t *ev = ST_ir_load(c->cur, elem_ty, elem_ptr, s->line, s->col);
                ST_ir_inst_t *slot =
                    ST_ir_alloca(c->fn, &c->sema->tys, elem_ty, s->for_array.iter, s->line, s->col);
                ST_ir_store(c->cur, elem_ty, slot, ev, s->line, s->col);
                ST_lower_bind_addr(c, s->for_array.iter, slot, elem_ty);
            } else {
                ST_lower_bind_addr(c, s->for_array.iter, elem_ptr, elem_ty);
            }

            u32 defer_mark = c->defers.count;
            ST_lower_loop_t loop = {for_end, for_step, defer_mark, c->loop};
            c->loop = &loop;
            ST_lower_body(c, &s->for_array.body);
            c->loop = loop.parent;

            if (!ST_ir_block_is_terminated(c->cur)) {
                ST_lower_run_defers(c, defer_mark);
                ST_ir_term_br(c->cur, for_step, s->line, s->col);
            }
            c->defers.count = defer_mark;
            ST_ir_block_seal(for_step);
            c->cur = for_step;

            ST_ir_inst_t *idx2 = ST_ir_read_var(c->cur, s, ity);
            ST_ir_inst_t *next = ST_ir_binop(c->cur, ST_IR_ADD, ity, idx2,
                                             ST_ir_const_int(c->cur, ity, 1), s->line, s->col);
            ST_ir_write_var(c->cur, s, next);
            ST_ir_term_br(c->cur, for_begin, s->line, s->col);

            ST_ir_block_seal(for_begin);
            ST_ir_block_seal(for_end);
            c->cur = for_end;
        } break;

        case ST_ST_LABEL: {
            ST_ir_block_t *blk = ST_lower_label_block(c, s->label);
            if (!ST_ir_block_is_terminated(c->cur))
                ST_ir_term_br(c->cur, blk, s->line, s->col);
            c->cur = blk;
        } break;

        case ST_ST_GODOWN: {
            ST_ir_block_t *blk = ST_lower_label_block(c, s->label);
            ST_lower_run_defers(c, 0);
            ST_ir_term_br(c->cur, blk, s->line, s->col);
            ST_lower_start_dead_block(c, s->line, s->col);
        } break;

        case ST_ST_SWITCH: {
            ST_ty_t *cond_ty = s->switch_.cond->ty;
            b8 is_union = cond_ty && cond_ty->kind == ST_TY_TAG_UNION;
            b8 is_string = !is_union && cond_ty && cond_ty->kind == ST_TY_STRING;

            ST_ir_inst_t *cond_v;
            if (is_union) {
                ST_ir_inst_t *addr = ST_lower_lvalue_addr(c, s->switch_.cond);
                if (!addr)
                    break;
                ST_ir_inst_t *kindp =
                    ST_lower_field_ptr(c, addr, 0, c->sema->tys.prim[ST_ti64], s->line, s->col);
                cond_v = ST_ir_load(c->cur, c->sema->tys.prim[ST_ti64], kindp, s->line, s->col);
            } else if (is_string) {
                cond_v = ST_lower_string_addr(c, s->switch_.cond);
            } else {
                cond_v = ST_lower_expr(c, s->switch_.cond);
            }
            if (!cond_v)
                break;
            if (!is_union && !is_string && !ST_lower_ty_is_scalar(cond_ty)) {
                ST_diag_error(&c->diag, s->line, s->col,
                              "internal: switching on this type is not lowered yet");
                break;
            }

            b8 is_f = !is_union && !is_string && ST_ty_is_float(cond_ty);
            ST_ty_t *bty = c->sema->tys.prim[ST_tbool];
            ST_case_t *default_case = NULL;
            ST_forrange(0, s->switch_.cases.count) {
                if (s->switch_.cases.items[i].values.count == 0)
                    default_case = &s->switch_.cases.items[i];
            }

            ST_ir_block_t *join = ST_ir_block_new(c->fn, "switch_end");
            u32 mark = c->defers.count;

            ST_forrange(0, s->switch_.cases.count) {
                ST_case_t *cs = &s->switch_.cases.items[i];
                if (cs->values.count == 0)
                    continue;

                ST_ir_inst_t *eq;
                if (is_union) {
                    ST_string_t vname = cs->values.items[0]->name;
                    i64 idx = -1;
                    ST_forrange(0, cond_ty->decl->tag_union.variants.count)
                        if (ST_string_eq(cond_ty->decl->tag_union.variants.items[i].name, vname)) {
                            idx = (i64)i;
                            break;
                        }
                    ST_ir_inst_t *case_v = ST_ir_const_int(c->cur, c->sema->tys.prim[ST_ti64], idx);
                    eq = ST_ir_binop(c->cur, ST_IR_ICMP_EQ, bty, cond_v, case_v, cs->line, cs->col);
                } else if (is_string) {
                    ST_ir_inst_t *case_v = ST_lower_string_addr(c, cs->values.items[0]);
                    ST_ir_inst_t *args[2] = {cond_v, case_v};
                    eq = ST_ir_call(c->cur, bty, ST_cstr_to_str("st_string_eq"), NULL, args, 2,
                                    cs->line, cs->col);
                } else {
                    ST_ir_inst_t *case_v = ST_lower_expr(c, cs->values.items[0]);
                    ST_ir_op_t eq_op = is_f ? ST_IR_FCMP_EQ : ST_IR_ICMP_EQ;
                    eq = ST_ir_binop(c->cur, eq_op, bty, cond_v, case_v, cs->line, cs->col);
                }

                ST_ir_block_t *body_b = ST_ir_block_new(c->fn, "case_body");
                ST_ir_block_t *next_b = ST_ir_block_new(c->fn, "case_test");
                ST_ir_term_condbr(c->cur, eq, body_b, next_b, cs->line, cs->col);

                ST_ir_block_seal(body_b);
                c->cur = body_b;
                ST_lower_body(c, &cs->body);
                if (!ST_ir_block_is_terminated(c->cur)) {
                    ST_lower_run_defers(c, mark);
                    ST_ir_term_br(c->cur, join, cs->line, cs->col);
                }
                c->defers.count = mark;
                ST_ir_block_seal(next_b);
                c->cur = next_b;
            }

            if (default_case) {
                ST_lower_body(c, &default_case->body);
                if (!ST_ir_block_is_terminated(c->cur)) {
                    ST_lower_run_defers(c, mark);
                    ST_ir_term_br(c->cur, join, s->line, s->col);
                }
                c->defers.count = mark;
            } else if (!ST_ir_block_is_terminated(c->cur)) {
                if (is_union && s->switch_.exhaustive)
                    ST_ir_term_unreachable(c->cur, s->line, s->col);
                else
                    ST_ir_term_br(c->cur, join, s->line, s->col);
            }

            ST_ir_block_seal(join);
            c->cur = join;
            if (join->preds.count == 0)
                ST_ir_term_unreachable(join, s->line, s->col);
        } break;

        case ST_ST_ASM:
            ST_lower_asm_stmt(c, s);
            break;

        case ST_ST_NESTED_FN:
            break;

        default:
            ST_diag_error(&c->diag, s->line, s->col,
                          "internal: control flow (switch) isn't lowered yet");
            break;
    }
}

static ST_ir_fn_t *ST_lower_register_fn(ST_lower_ctx_t *c, ST_string_t name, ST_fn_sig_t *sig,
                                        b8 is_pub, b8 is_extern) {
    ST_ty_t *fn_ty = ST_ty_fn_new(&c->sema->tys);
    ST_forrange(0, sig->params.count) {
        ST_param_t *p = &sig->params.items[i];
        ST_ty_t *pt = p->te ? ST_lower_tyexpr(c, p->te) : NULL;
        if (!pt && p->def)
            pt = p->def->ty;
        ST_da_append_arena(c->arena, &fn_ty->params, pt);
    }

    if (!is_extern && sig->rets.count == 1) {
        ST_lower_append_ret_tys(c, fn_ty, ST_lower_tyexpr(c, sig->rets.items[0]));
    } else {
        ST_forrange(0, sig->rets.count)
            ST_da_append_arena(c->arena, &fn_ty->rets, ST_lower_tyexpr(c, sig->rets.items[i]));
    }

    fn_ty->is_variadic = sig->is_variadic;

    ST_ir_fn_t *fn = ST_ir_fn_new(c->module, name, fn_ty);
    fn->is_pub = is_pub;
    fn->is_extern = is_extern;
    fn->is_variadic = sig->is_variadic;
    return fn;
}

static ST_ty_t *ST_lower_part_ty(ST_lower_ctx_t *c, ST_ty_t *st, u32 part) {
    return ST_lower_abi_part_ty(c, ST_abi_part_kind(st, part));
}

static void ST_lower_append_ret_tys(ST_lower_ctx_t *c, ST_ty_t *fn_ty, ST_ty_t *rt) {
    if (rt && (ST_lower_ty_is_part_aggregate(rt) || rt->kind == ST_TY_STRING) && rt->size > 0) {
        u32 n_parts = ST_abi_part_count(rt);
        ST_forrange(0, n_parts)
            ST_da_append_arena(c->arena, &fn_ty->rets, ST_lower_part_ty(c, rt, i));
    } else
        ST_da_append_arena(c->arena, &fn_ty->rets, rt);
}

static ST_ty_t *ST_lower_indirect_fn_ty(ST_lower_ctx_t *c, ST_ty_t *callee_ty) {
    if (callee_ty && callee_ty->kind == ST_TY_PTR && callee_ty->inner &&
        callee_ty->inner->kind == ST_TY_FN)
        callee_ty = callee_ty->inner;
    if (!callee_ty || callee_ty->kind != ST_TY_FN)
        return callee_ty;

    ST_ty_t *out = ST_ty_fn_new(&c->sema->tys);
    ST_forrange(0, callee_ty->params.count)
        ST_da_append_arena(c->arena, &out->params, callee_ty->params.items[i]);
    if (callee_ty->rets.count == 1) {
        ST_lower_append_ret_tys(c, out, callee_ty->rets.items[0]);
    } else {
        ST_forrange(0, callee_ty->rets.count)
            ST_da_append_arena(c->arena, &out->rets, callee_ty->rets.items[i]);
    }
    out->is_variadic = callee_ty->is_variadic;
    return out;
}

static void ST_lower_string_zero(ST_lower_ctx_t *c, ST_ir_inst_t *slot, u32 line, u32 col) {
    ST_ty_t *dty = ST_ty_ptr(&c->sema->tys, c->sema->tys.prim[ST_tchar]);
    ST_ty_t *lty = c->sema->tys.prim[ST_ti64];

    ST_ir_inst_t *p = ST_lower_field_ptr(c, slot, 0, dty, line, col);
    ST_ir_store(c->cur, dty, p, ST_ir_const_int(c->cur, dty, 0), line, col);

    p = ST_lower_field_ptr(c, slot, 8, lty, line, col);
    ST_ir_store(c->cur, lty, p, ST_ir_const_int(c->cur, lty, 0), line, col);
}

static void ST_lower_fn_body_inner(ST_lower_ctx_t *c, ST_decl_t *d) {
    if (d->fn.is_prototype)
        return;

    ST_ir_fn_t *fn = ST_ir_module_find_fn(c->module, d->name);
    fn->decl_line = d->line;
    fn->file = d->file;
    ST_ty_t *fn_ty = fn->ty;

    // Without an entry point 'main' is just another function name.
    if (!c->sema->no_entry && ST_string_eq_cstr(d->name, "main") &&
        (fn_ty->rets.count != 1 || !ST_ty_is_int(fn_ty->rets.items[0]))) {
        ST_diag_error(&c->diag, d->line, d->col, "'main' must return a single integer type");
    }

    c->fn = fn;
    c->ret_ty = d->fn.sig.rets.count == 1 ? ST_lower_tyexpr(c, d->fn.sig.rets.items[0]) : NULL;
    c->n_ret_decl = d->fn.sig.rets.count;
    c->ret_decl = c->n_ret_decl ? ST_arena_push(c->arena, sizeof(*c->ret_decl) * c->n_ret_decl) : NULL;
    ST_forrange(0, c->n_ret_decl) c->ret_decl[i] = ST_lower_tyexpr(c, d->fn.sig.rets.items[i]);
    c->cur_fn_body = &d->fn.body;
    c->defers = (ST_lower_defers_t){0};
    ST_ht_init(c->arena, &c->scope, 16);
    c->shadows.count = 0;
    ST_ht_init(c->arena, &c->addr_taken, 16);
    ST_ht_init(c->arena, &c->labels, 8);
    ST_ht_init(c->arena, &c->safe_array_roots, 8);
    c->label_blocks = (ST_ir_blocks_t){0};

    ST_forrange(0, d->fn.body.count) ST_lower_scan_stmt(c, d->fn.body.items[i]);

    ST_ir_block_t *entry = ST_ir_block_new(fn, "entry");
    fn->entry = entry;
    c->cur = entry;
    u32 param_index = 0;

    u32 total_slots = 0;
    ST_forrange(0, d->fn.sig.params.count) {
        ST_ty_t *pty = fn_ty->params.items[i];
        if (pty && pty->kind == ST_TY_STRING)
            total_slots += 2;
        else if (pty && (pty->kind == ST_TY_STRUCT || pty->kind == ST_TY_TAG_UNION ||
                        pty->kind == ST_TY_ARRAY || pty->kind == ST_TY_DYN_ARRAY ||
                        pty->kind == ST_TY_SLICE)) {
            if (ST_lower_arg_by_pointer(c, pty))
                total_slots += 1; // passed as a pointer to the caller's copy
            else if (pty->size <= 8)
                total_slots += 1;
            else
                total_slots += ST_abi_part_count(pty);
        } else
            total_slots += 1;
    }
    ST_ir_inst_t **raw =
        total_slots ? ST_arena_push_zeroed(c->arena, (u64)total_slots * sizeof(*raw)) : NULL;
    u32 raw_n = 0;

    ST_forrange(0, d->fn.sig.params.count) {
        ST_param_t *p = &d->fn.sig.params.items[i];
        ST_ty_t *pty = fn_ty->params.items[i];
        if (pty && pty->kind == ST_TY_STRING) {
            raw[raw_n++] = ST_ir_param(entry, c->sema->tys.prim[ST_tchar], param_index, p->name);
            raw[raw_n++] = ST_ir_param(entry, c->sema->tys.prim[ST_ti64], param_index + 1, p->name);
            param_index += 2;
        } else if (pty && (pty->kind == ST_TY_STRUCT || pty->kind == ST_TY_TAG_UNION ||
                          pty->kind == ST_TY_ARRAY || pty->kind == ST_TY_DYN_ARRAY ||
                          pty->kind == ST_TY_SLICE)) {
            if (ST_lower_arg_by_pointer(c, pty)) {
                // @note: aggregates over 16 bytes cross a non-extern call as ONE pointer
                // to the caller's storage.
                ST_ty_t *pptr = ST_ty_ptr(&c->sema->tys, pty);
                raw[raw_n++] = ST_ir_param(entry, pptr, param_index, p->name);
                param_index++;
            } else if (pty->size <= 8) {
                ST_ty_t *ebty = ST_lower_part_ty(c, pty, 0);
                raw[raw_n++] = ST_ir_param(entry, ebty, param_index, p->name);
                param_index++;
            } else {
                u32 n_eb = ST_abi_part_count(pty);
                for (u32 k = 0; k < n_eb; k++) {
                    ST_ty_t *ebty = ST_lower_part_ty(c, pty, k);
                    raw[raw_n++] = ST_ir_param(entry, ebty, param_index, p->name);
                    param_index++;
                }
            }
        } else if (pty && !ST_lower_ty_is_scalar(pty)) {
            ST_diag_error(&c->diag, d->line, d->col,
                          "internal: passing '" ST_sv_fmt "' by value not lowered yet.",
                          ST_sv_args(p->name));
            raw[raw_n++] = NULL;
        } else {
            raw[raw_n++] = ST_ir_param(entry, pty, param_index, p->name);
            param_index++;
        }
    }

    raw_n = 0;
    ST_forrange(0, d->fn.sig.params.count) {
        ST_param_t *p = &d->fn.sig.params.items[i];
        ST_ty_t *pty = fn_ty->params.items[i];
        if (pty && pty->kind == ST_TY_STRING) {
            ST_ir_inst_t *ptr_param = raw[raw_n++];
            ST_ir_inst_t *len_param = raw[raw_n++];

            ST_ir_inst_t *slot = ST_ir_alloca(fn, &c->sema->tys, pty, p->name, d->line, d->col);
            ST_lower_string_zero(c, slot, d->line, d->col);

            ST_ty_t *ptr_ty = ST_ty_ptr(&c->sema->tys, c->sema->tys.prim[ST_tchar]);
            ST_ir_inst_t *ptr_field = ST_lower_field_ptr(c, slot, 0, ptr_ty, d->line, d->col);
            ST_ir_store(entry, ptr_ty, ptr_field, ptr_param, d->line, d->col);

            ST_ir_inst_t *len_field =
                ST_lower_field_ptr(c, slot, 8, c->sema->tys.prim[ST_ti64], d->line, d->col);
            ST_ir_store(entry, c->sema->tys.prim[ST_ti64], len_field, len_param, d->line, d->col);

            ST_lower_bind_addr(c, p->name, slot, pty);
            continue;
        }
        if (pty && ST_lower_arg_by_pointer(c, pty) &&
            (pty->kind == ST_TY_STRUCT || pty->kind == ST_TY_TAG_UNION ||
             pty->kind == ST_TY_ARRAY || pty->kind == ST_TY_DYN_ARRAY)) {
            ST_ir_inst_t *src = raw[raw_n++];
            ST_ir_inst_t *slot = ST_ir_alloca(fn, &c->sema->tys, pty, p->name, d->line, d->col);
            ST_lower_raw_copy(c, slot, 0, src, 0, pty->size, d->line, d->col);
            ST_lower_bind_addr(c, p->name, slot, pty);
            continue;
        }
        if (pty && (pty->kind == ST_TY_ARRAY || pty->kind == ST_TY_DYN_ARRAY ||
                   pty->kind == ST_TY_SLICE)) {
            ST_ir_inst_t *slot = ST_ir_alloca(fn, &c->sema->tys, pty, p->name, d->line, d->col);
            if (pty->size <= 8) {
                ST_ty_t *ebty = ST_lower_part_ty(c, pty, 0);
                ST_ir_inst_t *pv = raw[raw_n++];
                ST_ir_inst_t *fp = ST_lower_field_ptr(c, slot, 0, ebty, d->line, d->col);
                ST_ir_store(entry, ebty, fp, pv, d->line, d->col);
            } else {
                u32 n_eb = ST_abi_part_count(pty);
                for (u32 k = 0; k < n_eb; k++) {
                    ST_ty_t *ebty = ST_lower_part_ty(c, pty, k);
                    ST_ir_inst_t *pv = raw[raw_n++];
                    ST_ir_inst_t *fp =
                        ST_lower_field_ptr(c, slot, (i32)(k * 8), ebty, d->line, d->col);
                    ST_ir_store(entry, ebty, fp, pv, d->line, d->col);
                }
            }
            ST_lower_bind_addr(c, p->name, slot, pty);
            continue;
        }
        if (pty && pty->kind == ST_TY_STRUCT) {
            ST_ir_inst_t *slot = ST_ir_alloca(fn, &c->sema->tys, pty, p->name, d->line, d->col);
            if (pty->size <= 8) {
                ST_ty_t *ebty = ST_lower_part_ty(c, pty, 0);
                ST_ir_inst_t *pv = raw[raw_n++];
                ST_ir_inst_t *fp = ST_lower_field_ptr(c, slot, 0, ebty, d->line, d->col);
                ST_ir_store(entry, ebty, fp, pv, d->line, d->col);
            } else {
                u32 n_eb = ST_abi_part_count(pty);
                for (u32 k = 0; k < n_eb; k++) {
                    ST_ty_t *ebty = ST_lower_part_ty(c, pty, k);
                    ST_ir_inst_t *pv = raw[raw_n++];
                    ST_ir_inst_t *fp =
                        ST_lower_field_ptr(c, slot, (i32)(k * 8), ebty, d->line, d->col);
                    ST_ir_store(entry, ebty, fp, pv, d->line, d->col);
                }
            }
            ST_lower_bind_addr(c, p->name, slot, pty);
            continue;
        }
        if (pty && pty->kind == ST_TY_TAG_UNION) {
            ST_ir_inst_t *slot = ST_ir_alloca(fn, &c->sema->tys, pty, p->name, d->line, d->col);
            if (pty->size <= 8) {
                ST_ty_t *ebty = ST_lower_part_ty(c, pty, 0);
                ST_ir_inst_t *pv = raw[raw_n++];
                ST_ir_inst_t *fp = ST_lower_field_ptr(c, slot, 0, ebty, d->line, d->col);
                ST_ir_store(entry, ebty, fp, pv, d->line, d->col);
            } else {
                u32 n_eb = ST_abi_part_count(pty);
                for (u32 k = 0; k < n_eb; k++) {
                    ST_ty_t *ebty = ST_lower_part_ty(c, pty, k);
                    ST_ir_inst_t *pv = raw[raw_n++];
                    ST_ir_inst_t *fp =
                        ST_lower_field_ptr(c, slot, (i32)(k * 8), ebty, d->line, d->col);
                    ST_ir_store(entry, ebty, fp, pv, d->line, d->col);
                }
            }
            ST_lower_bind_addr(c, p->name, slot, pty);
            continue;
        }
        if (pty && !ST_lower_ty_is_scalar(pty)) {
            raw_n++; // matches the NULL placeholder pushed in pass 1
            continue;
        }
        ST_ir_inst_t *pv = raw[raw_n++];

        {
            ST_ir_inst_t *slot = ST_ir_alloca(fn, &c->sema->tys, pty, p->name, d->line, d->col);
            ST_ir_store(entry, pty, slot, pv, d->line, d->col);
            ST_lower_bind_addr(c, p->name, slot, pty);
        }
    }

    ST_ir_block_seal(entry);

    ST_forrange(0, d->fn.body.count) ST_lower_stmt(c, d->fn.body.items[i]);

    ST_forrange(0, c->label_blocks.count) ST_ir_block_seal(c->label_blocks.items[i]);

    b8 returns_void = fn_ty->rets.count == 0 || (fn_ty->rets.count == 1 && fn_ty->rets.items[0] &&
                                                 fn_ty->rets.items[0]->kind == ST_TY_VOID);

    if (!ST_ir_block_is_terminated(c->cur)) {
        if (d->fn.sig.is_noreturn) {
            ST_diag_error(&c->diag, d->line, d->col,
                          "function '" ST_sv_fmt "' is declared '-> noreturn' but can fall "
                          "through without diverging",
                          ST_sv_args(d->name));
        } else if (returns_void) {
            ST_lower_run_defers(c, 0);
            ST_ir_term_ret(c->cur, NULL, 0, d->line, d->col);
        } else
            ST_diag_error(&c->diag, d->line, d->col,
                          "function '" ST_sv_fmt "' does not return a value on all paths",
                          ST_sv_args(d->name));
    }
}

// Lower one function body with diagnostics (and runtime source locations) attributed to the file
// the function was declared in, so errors inside imported modules show the module's path, line,
// column and source snippet instead of the importing file's.
static void ST_lower_fn_body(ST_lower_ctx_t *c, ST_decl_t *d) {
    ST_string_t save_file = c->diag.file;
    ST_string_t save_src = c->diag.src;
    if (d->file.len) {
        c->diag.file = d->file;
        if (c->sema && c->sema->srcs) {
            ST_string_t s = ST_srcmap_get(c->sema->srcs, d->file);
            if (s.len)
                c->diag.src = s;
        }
    }
    ST_lower_fn_body_inner(c, d);
    c->diag.file = save_file;
    c->diag.src = save_src;
}

b8 ST_lower_program(ST_arena_t *arena, ST_program_t *prog, ST_sema_t *sema, ST_string_t src,
                    ST_string_t file, ST_ir_module_t *out) {
    ST_ir_module_init(arena, file, out);

    ST_lower_ctx_t c = {0};
    c.abi = ST_abi_target();
    c.arena = arena;
    c.module = out;
    c.sema = sema;
    c.prog = prog;
    c.diag.src = src;
    c.diag.file = file;
    c.diag.max_errors = ST_SEMA_MAX_ERRORS;
    ST_forrange(0, prog->decls.count) {
        ST_decl_t *d = prog->decls.items[i];
        if (d->kind == ST_DE_FN && (d->fn.sig.generics.count || d->fn.sig.is_comptime ||
                                    ST_FN_UNFINISHED_LAMBDA(d)))
            continue;
        if (d->kind == ST_DE_FN)
            ST_lower_register_fn(&c, d->name, &d->fn.sig, d->is_pub, d->fn.is_prototype);
        else if (d->kind == ST_DE_EXTERN_FN)
            ST_lower_register_fn(&c, d->name, &d->extern_fn.sig, d->is_pub, 1);
        else if (d->kind == ST_DE_EXTERN_VAR) {
            ST_sym_t *sym = ST_sym_for_decl(sema, d);
            ST_ty_t *ty = sym ? sym->t : NULL;
            if (!ty)
                continue;
            ST_ir_module_add_extern_global(out, d->name, ty);
        } else if (d->kind == ST_DE_GLOBAL) {
            ST_expr_t *slit = NULL;
            ST_sym_t *sym = ST_sym_for_decl(sema, d);
            ST_ty_t *ty = sym ? sym->t : NULL;
            if (!ty)
                continue;
            if (ty->kind == ST_TY_STRUCT && d->global_.init)
                slit = ST_const_struct_lit_of(sema, d->global_.init);
            if (slit && slit->kind == ST_EX_STRUCT_LIT) {
                ST_ir_module_add_global(out, d->name, ty, d->is_pub, 0, 0, 0, 0.0);
                ST_ir_global_var_t *g = ST_ir_module_find_global(out, d->name);
                ST_lower_const_struct_fields(&c, g, ty, slit, 0);
                ST_lower_flush_pending_globals(&c);
                continue;
            }
            if (d->global_.init && d->global_.init->kind != ST_EX_IDENT &&
                (ty->kind == ST_TY_STRING || ty->kind == ST_TY_ARRAY ||
                 ty->kind == ST_TY_SLICE)) {
                ST_ir_module_add_global(out, d->name, ty, d->is_pub, 0, 0, 0, 0.0);
                ST_ir_global_var_t *g = ST_ir_module_find_global(out, d->name);
                ST_lower_const_value(&c, g, ty, d->global_.init, 0);
                ST_lower_flush_pending_globals(&c);
                continue;
            }
            b8 has_init = d->global_.init != NULL;
            b8 is_float = has_init && ST_ty_is_float(ty);
            i64 iv = 0;
            f64 fv = 0.0;
            if (has_init) {
                if (is_float)
                    fv = d->global_.init->kind == ST_EX_FLOAT ? d->global_.init->fval : 0.0;
                else
                    ST_const_eval(sema, d->global_.init, &iv);
            }
            ST_ir_module_add_global(out, d->name, ty, d->is_pub, has_init, is_float, iv, fv);
        }
    }

    ST_forrange(0, prog->decls.count) {
        ST_decl_t *d = prog->decls.items[i];
        if (d->kind == ST_DE_FN && (d->fn.sig.generics.count || d->fn.sig.is_comptime ||
                                    ST_FN_UNFINISHED_LAMBDA(d)))
            continue;
        if (d->kind == ST_DE_FN)
            ST_lower_fn_body(&c, d);
    }

    return c.diag.n_errors == 0;
}
