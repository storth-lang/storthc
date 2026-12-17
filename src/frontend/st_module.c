#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "st_module.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <unistd.h>
#endif

#include "../utils/platform/st_platform.h"
#include "../utils/st_string.h"

#include "st_lexer.h"
#include "st_load.h"
#include "st_parser.h"

#ifndef ST_MODULES_DIR
#define ST_MODULES_DIR "/usr/local/storthc/modules"
#endif

static char *ST_mod_cstr(ST_arena_t *a, ST_string_t s) {
    char *buf = ST_arena_push(a, s.len + 1);
    memcpy(buf, s.data, s.len);
    buf[s.len] = 0;
    return buf;
}

static ST_string_t ST_mod_dirname(ST_string_t path) {
    u32 i = path.len;
    while (i > 0 && path.data[i - 1] != '/' && path.data[i - 1] != '\\')
        i--;
    if (i == 0)
        return ST_cstr_to_str(".");
    return (ST_string_t){.data = path.data, .len = i - 1};
}

static ST_string_t ST_mod_join(ST_arena_t *a, const char *dir, ST_string_t rel) {
    if (rel.len && ST_path_is_absolute((const char *)rel.data)) {
        u8 *buf = ST_arena_push(a, rel.len + 1);
        memcpy(buf, rel.data, rel.len);
        buf[rel.len] = 0;
        return (ST_string_t){.data = buf, .len = rel.len};
    }
    u32 dlen = (u32)strlen(dir);
    u32 total = dlen + 1 + rel.len;
    u8 *buf = ST_arena_push(a, total + 1);
    memcpy(buf, dir, dlen);
    buf[dlen] = '/';
    memcpy(buf + dlen + 1, rel.data, rel.len);
    buf[total] = 0;
    return (ST_string_t){.data = buf, .len = total};
}

static ST_string_t ST_mod_module_file(ST_arena_t *a, const char *dir, ST_string_t name) {
    u32 dlen = (u32)strlen(dir);
    u32 total = dlen + 1 + name.len + 10;
    u8 *buf = ST_arena_push(a, total + 1);
    u32 n = 0;
    memcpy(buf, dir, dlen);
    n += dlen;
    buf[n++] = '/';
    memcpy(buf + n, name.data, name.len);
    n += name.len;
    memcpy(buf + n, "/module.st", 10);
    n += 10;
    buf[n] = 0;
    return (ST_string_t){.data = buf, .len = n};
}

static b8 ST_mod_resolve(ST_arena_t *arena, ST_string_t importer_dir, ST_string_t name,
                         ST_strings_t *import_dirs, ST_string_t sibling_root,
                         ST_string_t *out_path) {
    ST_string_t rel = {0};
    {
        u32 total = 8 + name.len + 10; // "modules/" + name + "/module.st"
        u8 *buf = ST_arena_push(arena, total + 1);
        u32 n = 0;
        memcpy(buf + n, "modules/", 8);
        n += 8;
        memcpy(buf + n, name.data, name.len);
        n += name.len;
        memcpy(buf + n, "/module.st", 10);
        n += 10;
        buf[n] = 0;
        rel = (ST_string_t){.data = buf, .len = n};
    }

    if (import_dirs) {
        ST_forrange(0, import_dirs->count) {
            ST_string_t abs_dir = ST_abs_path(arena, ST_mod_cstr(arena, import_dirs->items[i]));
            ST_string_t candidate = ST_mod_join(arena, ST_mod_cstr(arena, abs_dir), rel);
            if (ST_access_file(ST_mod_cstr(arena, candidate)) == 0) {
                *out_path = ST_abs_path(arena, ST_mod_cstr(arena, candidate));
                return 1;
            }
        }
    }

    if (sibling_root.len) {
        ST_string_t sib = ST_mod_module_file(arena, ST_mod_cstr(arena, sibling_root), name);
        if (ST_access_file(ST_mod_cstr(arena, sib)) == 0) {
            *out_path = ST_abs_path(arena, ST_mod_cstr(arena, sib));
            return 1;
        }
    }

    ST_string_t candidate = ST_mod_join(arena, ST_mod_cstr(arena, importer_dir), rel);
    if (ST_access_file(ST_mod_cstr(arena, candidate)) == 0) {
        *out_path = ST_abs_path(arena, ST_mod_cstr(arena, candidate));
        return 1;
    }

    #ifndef _WIN32
    const char *env = getenv("STORTHC_MODULE_PATH");
    if (env && *env) {
        candidate = ST_mod_module_file(arena, env, name);
        if (ST_access_file(ST_mod_cstr(arena, candidate)) == 0) {
            *out_path = ST_abs_path(arena, ST_mod_cstr(arena, candidate));
            return 1;
        }
    }

    // TASK(20261212-041122): Find the equivalent for readlin in windows
    char exe[4096];
    ssize_t en = readlink("/proc/self/exe", exe, sizeof(exe) - 16);
    if (en > 0) {
        exe[en] = 0;
        char *slash = strrchr(exe, '/');
        if (slash) {
            strcpy(slash, "/../modules");
            candidate = ST_mod_module_file(arena, exe, name);
            if (ST_access_file(ST_mod_cstr(arena, candidate)) == 0) {
                *out_path = ST_abs_path(arena, ST_mod_cstr(arena, candidate));
                return 1;
            }
        }
    }

    candidate = ST_mod_module_file(arena, ST_MODULES_DIR, name);
    #endif

    if (ST_access_file(ST_mod_cstr(arena, candidate)) == 0) {
        *out_path = ST_abs_path(arena, ST_mod_cstr(arena, candidate));
        return 1;
    }


    return 0;
}

typedef struct {
    ST_string_t canon_path;
    ST_string_t prefix;
    b8 in_progress;
    b8 ok; // false if this module failed to load/process
    ST_ht_t all_decls; // bare name -> ST_string_t* mangled name (every decl)
    ST_ht_t exports;   // bare name -> ST_string_t* mangled name (pub only)
    ST_ht_t transitive; // what this module itself imports; importers see it too
} ST_module_entry_t;

typedef struct {
    ST_arena_t *arena;
    ST_diag_t *diag;
    ST_srcmap_t *srcs;
    ST_ht_t modules; // canonical path -> ST_module_entry_t*
    ST_string_t project_root; // directory containing the root file's 'modules/'
    ST_strings_t *import_dirs; // '-import_dir' values, highest-priority search dirs
} ST_module_ctx_t;

static ST_ht_generic_t ST_mod_key(ST_string_t s) {
    return (ST_ht_generic_t){.tag = s.data, .size = s.len};
}

static void ST_mod_map_put(ST_arena_t *a, ST_ht_t *ht, ST_string_t key, ST_string_t value) {
    ST_string_t *v = ST_arena_push(a, sizeof(*v));
    *v = value;
    ST_ht_generic_t *hk = ST_arena_push(a, sizeof(*hk));
    hk->tag = key.data;
    hk->size = key.len;
    ST_ht_set(ht, hk, (ST_ht_generic_t){.tag = v, .size = 0});
}

static ST_string_t ST_mangle(ST_arena_t *a, ST_string_t prefix, ST_string_t name) {
    u32 total = prefix.len + 2 + name.len;
    u8 *buf = ST_arena_push(a, total);
    memcpy(buf, prefix.data, prefix.len);
    buf[prefix.len] = '_';
    buf[prefix.len + 1] = '_';
    memcpy(buf + prefix.len + 2, name.data, name.len);
    return (ST_string_t){.data = buf, .len = total};
}

#define ST_MOD_AMBIGUOUS ((ST_string_t *)1)

static void ST_mod_merge_table(ST_arena_t *arena, ST_ht_t *auto_exposed, ST_ht_t *src) {
    ST_forrange(0, src->capacity) {
        ST_ht_generic_t *k = src->slots[i].key;
        if (!k || k == (ST_ht_generic_t *)1)
            continue; // empty slot or tombstone
        ST_string_t bare = {.data = k->tag, .len = k->size};
        ST_string_t *mangled = (ST_string_t *)src->slots[i].value->tag;
        if (mangled == ST_MOD_AMBIGUOUS)
            continue; // ambiguity inside a dependency is its own business

        ST_ht_generic_t existing = ST_ht_get(auto_exposed, ST_mod_key(bare));
        if (existing.tag == (void *)ST_MOD_AMBIGUOUS)
            continue; // already known-ambiguous, stays that way
        if (existing.tag && existing.tag != (void *)mangled &&
            !ST_string_eq(*(ST_string_t *)existing.tag, *mangled)) {
            ST_ht_generic_t *hk = ST_arena_push(arena, sizeof(*hk));
            hk->tag = bare.data;
            hk->size = bare.len;
            ST_ht_set(auto_exposed, hk, (ST_ht_generic_t){.tag = ST_MOD_AMBIGUOUS, .size = 0});
            continue;
        }
        if (existing.tag)
            continue; // same module re-seen (e.g. diamond import), no-op
        ST_ht_generic_t *hk = ST_arena_push(arena, sizeof(*hk));
        hk->tag = bare.data;
        hk->size = bare.len;
        ST_ht_set(auto_exposed, hk, (ST_ht_generic_t){.tag = mangled, .size = 0});
    }
}

static void ST_mod_merge_exports(ST_arena_t *arena, ST_ht_t *auto_exposed, ST_module_entry_t *dep) {
    ST_mod_merge_table(arena, auto_exposed, &dep->exports);
}

// Names reachable through `dep` (its pub declarations and what it imports in turn). A file can
// call these and use them as types without importing them itself, but a bare variable name is
// never rewritten to one, so locals like 'sum' or 'count' are safe.
static void ST_mod_merge_reachable(ST_arena_t *arena, ST_ht_t *trans, ST_module_entry_t *dep) {
    ST_mod_merge_table(arena, trans, &dep->exports);
    if (dep->transitive.capacity)
        ST_mod_merge_table(arena, trans, &dep->transitive);
}

typedef struct {
    ST_module_ctx_t *ctx;
    ST_ht_t *self_renames;   // bare name -> ST_string_t* (this file's own decls)
    ST_ht_t *import_aliases; // alias -> ST_module_entry_t*
    ST_ht_t *auto_exposed;   // bare name -> ST_string_t* mangled, or ST_MOD_AMBIGUOUS
    ST_ht_t *trans_exposed;  // same, for names reachable only through dependencies
} ST_module_rw_t;


static ST_string_t ST_modrw_trans(ST_module_rw_t *rw, ST_string_t bare) {
    if (!rw->trans_exposed)
        return (ST_string_t){0};
    ST_ht_generic_t a = ST_ht_get(rw->trans_exposed, ST_mod_key(bare));
    if (a.tag && a.tag != (void *)ST_MOD_AMBIGUOUS)
        return *(ST_string_t *)a.tag;
    return (ST_string_t){0};
}

// Mangled name of the function `bare` as seen from this file, or an empty string.
static ST_string_t ST_modrw_fn_named(ST_module_rw_t *rw, const char *bare) {
    ST_string_t key = ST_cstr_to_str((char *)bare);
    ST_ht_generic_t r = ST_ht_get(rw->self_renames, ST_mod_key(key));
    if (r.tag)
        return *(ST_string_t *)r.tag;
    if (rw->auto_exposed) {
        ST_ht_generic_t a = ST_ht_get(rw->auto_exposed, ST_mod_key(key));
        if (a.tag && a.tag != (void *)ST_MOD_AMBIGUOUS)
            return *(ST_string_t *)a.tag;
    }
    return ST_modrw_trans(rw, key);
}

static ST_string_t ST_modrw_fn_named_str(ST_module_rw_t *rw, ST_string_t bare) {
    ST_ht_generic_t r = ST_ht_get(rw->self_renames, ST_mod_key(bare));
    if (r.tag)
        return *(ST_string_t *)r.tag;
    if (rw->auto_exposed) {
        ST_ht_generic_t a = ST_ht_get(rw->auto_exposed, ST_mod_key(bare));
        if (a.tag && a.tag != (void *)ST_MOD_AMBIGUOUS)
            return *(ST_string_t *)a.tag;
    }
    return ST_modrw_trans(rw, bare);
}

static void ST_modrw_expr(ST_module_rw_t *rw, ST_expr_t *e);
static void ST_modrw_stmt(ST_module_rw_t *rw, ST_stmt_t *s);

static void ST_modrw_tyexpr(ST_module_rw_t *rw, ST_tyexpr_t *te) {
    if (!te)
        return;
    if (te->kind == ST_TE_NAME || te->kind == ST_TE_GENERIC_INST) {
        if (te->module_alias.len) {
            ST_ht_generic_t mr = ST_ht_get(rw->import_aliases, ST_mod_key(te->module_alias));
            if (!mr.tag) {
                ST_diag_error(rw->ctx->diag, te->line, te->col,
                              "unknown module '" ST_sv_fmt "'", ST_sv_args(te->module_alias));
                te->module_alias = (ST_string_t){0};
            } else {
                ST_module_entry_t *dep = mr.tag;
                ST_ht_generic_t exp = ST_ht_get(&dep->exports, ST_mod_key(te->name));
                if (!exp.tag) {
                    ST_ht_generic_t any = ST_ht_get(&dep->all_decls, ST_mod_key(te->name));
                    if (any.tag)
                        ST_diag_error(rw->ctx->diag, te->line, te->col,
                                      "'" ST_sv_fmt "' is private in module '" ST_sv_fmt
                                      "' (missing 'pub')",
                                      ST_sv_args(te->name), ST_sv_args(te->module_alias));
                    else
                        ST_diag_error(rw->ctx->diag, te->line, te->col,
                                      "module '" ST_sv_fmt "' has no member '" ST_sv_fmt "'",
                                      ST_sv_args(te->module_alias), ST_sv_args(te->name));
                } else {
                    te->name = *(ST_string_t *)exp.tag;
                }
                te->module_alias = (ST_string_t){0};
            }
        } else {
            ST_ht_generic_t r = ST_ht_get(rw->self_renames, ST_mod_key(te->name));
            if (r.tag) {
                te->name = *(ST_string_t *)r.tag;
            } else if (rw->auto_exposed) {
                ST_ht_generic_t a = ST_ht_get(rw->auto_exposed, ST_mod_key(te->name));
                if (a.tag && a.tag != (void *)ST_MOD_AMBIGUOUS)
                    te->name = *(ST_string_t *)a.tag;
                else if (!a.tag) {
                    ST_string_t t = ST_modrw_trans(rw, te->name);
                    if (t.len)
                        te->name = t;
                }
            }
        }
    }
    ST_modrw_tyexpr(rw, te->inner);
    ST_modrw_expr(rw, te->count_expr);
    ST_modrw_expr(rw, te->typeof_operand);
    ST_forrange(0, te->fn_params.count) ST_modrw_tyexpr(rw, te->fn_params.items[i]);
    ST_forrange(0, te->fn_rets.count) ST_modrw_tyexpr(rw, te->fn_rets.items[i]);
    ST_forrange(0, te->generic_args.count) ST_modrw_tyexpr(rw, te->generic_args.items[i]);
    ST_forrange(0, te->generic_constraints.count)
        ST_modrw_tyexpr(rw, te->generic_constraints.items[i]);
    ST_forrange(0, te->row_fields.count) {
        if (te->row_fields.items[i].te)
            ST_modrw_tyexpr(rw, te->row_fields.items[i].te);
    }
}

static void ST_modrw_body(ST_module_rw_t *rw, ST_stmts_t *body) {
    ST_forrange(0, body->count) ST_modrw_stmt(rw, body->items[i]);
}

static void ST_modrw_expr(ST_module_rw_t *rw, ST_expr_t *e) {
    if (!e)
        return;
    switch (e->kind) {
        case ST_EX_INT:
        case ST_EX_CODE_LOC:
        case ST_EX_PACK_FOLD:
        case ST_EX_FLOAT:
        case ST_EX_STR:
        case ST_EX_CHAR:
        case ST_EX_BOOL:
        case ST_EX_NULL:
            break;

        case ST_EX_IDENT: {
            ST_ht_generic_t r = ST_ht_get(rw->self_renames, ST_mod_key(e->name));
            if (r.tag) {
                e->name = *(ST_string_t *)r.tag;
                break;
            }
            if (rw->auto_exposed) {
                ST_ht_generic_t a = ST_ht_get(rw->auto_exposed, ST_mod_key(e->name));
                if (a.tag && a.tag != (void *)ST_MOD_AMBIGUOUS)
                    e->name = *(ST_string_t *)a.tag;
            }
            break;
        }

        case ST_EX_UNARY:
            ST_modrw_expr(rw, e->unary.operand);
            if (e->unary.op.len == 1 && e->unary.op.data[0] == '-')
                e->unary.ovl_fn = ST_modrw_fn_named(rw, "op_neg");
            else if (e->unary.op.len == 1 && e->unary.op.data[0] == '!')
                e->unary.ovl_fn = ST_modrw_fn_named(rw, "op_not");
            else if (e->unary.op.len == 1 && e->unary.op.data[0] == '~')
                e->unary.ovl_fn = ST_modrw_fn_named(rw, "op_bitnot");
            break;

        case ST_EX_BINARY: {
            ST_modrw_expr(rw, e->bin.l);
            ST_modrw_expr(rw, e->bin.r);
            const char *opn = ST_op_fn_name(e->bin.op);
            if (opn)
                e->bin.ovl_fn = ST_modrw_fn_named(rw, opn);
            const char *fbn = ST_op_fn_fallback(e->bin.op);
            if (fbn)
                e->bin.ovl_fn2 = ST_modrw_fn_named(rw, fbn);
            break;
        }

        case ST_EX_CALL:
            ST_modrw_expr(rw, e->call.callee);
            if (e->call.callee->kind == ST_EX_IDENT && !e->call.callee->from_module) {
                ST_string_t t = ST_modrw_trans(rw, e->call.callee->name);
                if (t.len)
                    e->call.callee->name = t;
            }
            if (e->call.callee->kind == ST_EX_FIELD)
                e->call.callee->field.ufcs_name = ST_modrw_fn_named_str(rw, e->call.callee->field.name);
            ST_forrange(0, e->call.args.count) ST_modrw_expr(rw, e->call.args.items[i].value);
            break;

        case ST_EX_FIELD: {
            ST_expr_t *base = e->field.base;
            if (base->kind == ST_EX_IDENT) {
                ST_ht_generic_t mr = ST_ht_get(rw->import_aliases, ST_mod_key(base->name));
                if (mr.tag) {
                    ST_module_entry_t *dep = mr.tag;
                    ST_ht_generic_t exp = ST_ht_get(&dep->exports, ST_mod_key(e->field.name));
                    if (!exp.tag) {
                        ST_ht_generic_t any = ST_ht_get(&dep->all_decls, ST_mod_key(e->field.name));
                        if (any.tag)
                            ST_diag_error(rw->ctx->diag, e->line, e->col,
                                          "'" ST_sv_fmt "' is private in module '" ST_sv_fmt
                                          "' (missing 'pub')",
                                          ST_sv_args(e->field.name), ST_sv_args(base->name));
                        else
                            ST_diag_error(rw->ctx->diag, e->line, e->col,
                                          "module '" ST_sv_fmt "' has no member '" ST_sv_fmt "'",
                                          ST_sv_args(base->name), ST_sv_args(e->field.name));
                        break;
                    }
                    e->kind = ST_EX_IDENT;
                    e->name = *(ST_string_t *)exp.tag;
                    e->from_module = 1;
                    break;
                }
            }
            ST_modrw_expr(rw, e->field.base);
            break;
        }

        case ST_EX_INDEX:
            ST_modrw_expr(rw, e->index.base);
            ST_modrw_expr(rw, e->index.index);
            e->index.ovl_fn = ST_modrw_fn_named(rw, "op_index");
            break;

        case ST_EX_CAST:
            ST_modrw_expr(rw, e->cast.operand);
            ST_modrw_tyexpr(rw, e->cast.to);
            break;

        case ST_EX_STRUCT_LIT: {
            if (e->struct_lit.type_name.len) {
                ST_ht_generic_t r =
                    ST_ht_get(rw->self_renames, ST_mod_key(e->struct_lit.type_name));
                if (r.tag)
                    e->struct_lit.type_name = *(ST_string_t *)r.tag;
                else if (rw->auto_exposed) {
                    ST_ht_generic_t a =
                        ST_ht_get(rw->auto_exposed, ST_mod_key(e->struct_lit.type_name));
                    if (a.tag && a.tag != (void *)ST_MOD_AMBIGUOUS)
                        e->struct_lit.type_name = *(ST_string_t *)a.tag;
                    else if (!a.tag) {
                        ST_string_t t = ST_modrw_trans(rw, e->struct_lit.type_name);
                        if (t.len)
                            e->struct_lit.type_name = t;
                    }
                }
            }
            ST_forrange(0, e->struct_lit.generic_args.count)
                ST_modrw_tyexpr(rw, e->struct_lit.generic_args.items[i]);
            ST_forrange(0, e->struct_lit.inits.count)
                ST_modrw_expr(rw, e->struct_lit.inits.items[i].value);
            break;
        }

        case ST_EX_ARRAY_NEW:
            ST_modrw_tyexpr(rw, e->array_new.te);
            break;

        case ST_EX_SIZEOF:
        case ST_EX_TYPEOF:
        case ST_EX_TYPEINFO:
        case ST_EX_KIND:
        case ST_EX_CSTR:
        case ST_EX_FIELDS:
            ST_modrw_tyexpr(rw, e->tyop.te);
            ST_modrw_expr(rw, e->tyop.operand);
            break;

        case ST_EX_COMP_ERROR:
            ST_forrange(0, e->comp_error.args.count) ST_modrw_expr(rw, e->comp_error.args.items[i]);
            break;

        case ST_EX_ASM:
            ST_forrange(0, e->asm_.n_tokens) {
                ST_token_t *tok = &e->asm_.tokens[i];
                if (tok->kind != ST_TIDENT)
                    continue;
                ST_ht_generic_t r = ST_ht_get(rw->self_renames, ST_mod_key(tok->text));
                if (r.tag) {
                    tok->text = *(ST_string_t *)r.tag;
                    continue;
                }
                if (rw->auto_exposed) {
                    ST_ht_generic_t a = ST_ht_get(rw->auto_exposed, ST_mod_key(tok->text));
                    if (a.tag && a.tag != (void *)ST_MOD_AMBIGUOUS)
                        tok->text = *(ST_string_t *)a.tag;
                }
            }
            break;

        case ST_EX_STR_FROM_RAW:
            ST_modrw_expr(rw, e->str_from_raw.ptr);
            ST_modrw_expr(rw, e->str_from_raw.len);
            break;

        case ST_EX_TRAIT_IMPL: {
            ST_ht_generic_t r = ST_ht_get(rw->self_renames, ST_mod_key(e->trait_impl.trait_name));
            if (r.tag) {
                e->trait_impl.trait_name = *(ST_string_t *)r.tag;
            } else if (rw->auto_exposed) {
                ST_ht_generic_t a = ST_ht_get(rw->auto_exposed, ST_mod_key(e->trait_impl.trait_name));
                if (a.tag && a.tag != (void *)ST_MOD_AMBIGUOUS)
                    e->trait_impl.trait_name = *(ST_string_t *)a.tag;
            }
            ST_forrange(0, e->trait_impl.trait_args.count)
                ST_modrw_tyexpr(rw, e->trait_impl.trait_args.items[i]);
            ST_modrw_body(rw, &e->trait_impl.body);
            break;
        }

        case ST_EX_COUNT:
            break;
    }
}

static void ST_modrw_stmt(ST_module_rw_t *rw, ST_stmt_t *s) {
    if (!s)
        return;
    switch (s->kind) {
        case ST_ST_PACK_EXPAND:
            break;
        case ST_ST_EXPR:
            ST_modrw_expr(rw, s->expr);
            break;
        case ST_ST_DECL:
            ST_modrw_tyexpr(rw, s->decl.te);
            ST_modrw_expr(rw, s->decl.init);
            break;
        case ST_ST_ASSIGN: {
            ST_modrw_expr(rw, s->assign.lhs);
            ST_modrw_expr(rw, s->assign.rhs);
            const char *opn = s->assign.op.len > 1 ? ST_op_fn_name(s->assign.op) : NULL;
            if (opn)
                s->assign.ovl_fn = ST_modrw_fn_named(rw, opn);
            break;
        }
        case ST_ST_MULTI_BIND:
            ST_forrange(0, s->multi.values.count) ST_modrw_expr(rw, s->multi.values.items[i]);
            break;
        case ST_ST_IF:
            ST_modrw_expr(rw, s->if_.cond);
            ST_modrw_body(rw, &s->if_.then_body);
            ST_modrw_stmt(rw, s->if_.else_stmt);
            break;
        case ST_ST_SWITCH:
            ST_modrw_expr(rw, s->switch_.cond);
            ST_forrange(0, s->switch_.cases.count) {
                ST_case_t *c = &s->switch_.cases.items[i];
                for (u32 k = 0; k < c->values.count; k++) {
                    ST_expr_t *cv = c->values.items[k];
                    // 'case Variant(binding)' is a union pattern: the callee names a variant of
                    // the switched union and the arguments are fresh bindings. None of them refer
                    // to module-level symbols, so renaming would turn a variant called 'Object'
                    // into the mangled type name (e.g. 'Json__Object') and break the match.
                    if (cv && cv->kind == ST_EX_CALL && cv->call.callee &&
                        cv->call.callee->kind == ST_EX_IDENT)
                        continue;
                    ST_modrw_expr(rw, cv);
                }
                ST_modrw_body(rw, &c->body);
            }
            break;
        case ST_ST_WHILE:
            ST_modrw_expr(rw, s->while_.cond);
            ST_modrw_body(rw, &s->while_.body);
            break;
        case ST_ST_FOR_RANGE:
            ST_modrw_expr(rw, s->for_range.lo);
            ST_modrw_expr(rw, s->for_range.hi);
            ST_modrw_tyexpr(rw, s->for_range.iter_te);
            ST_modrw_body(rw, &s->for_range.body);
            break;
        case ST_ST_FOR_ARRAY:
            ST_modrw_expr(rw, s->for_array.target);
            ST_modrw_body(rw, &s->for_array.body);
            break;
        case ST_ST_RETURN:
            ST_forrange(0, s->ret.values.count) ST_modrw_expr(rw, s->ret.values.items[i]);
            break;
        case ST_ST_BLOCK:
        case ST_ST_EXPANSION:
        case ST_ST_SPLICE:
            ST_modrw_body(rw, &s->block);
            break;
        case ST_ST_COMPTIME_BLOCK:
            ST_modrw_body(rw, &s->block);
            break;
        case ST_ST_DEFER:
            ST_modrw_stmt(rw, s->defer_stmt);
            break;
        case ST_ST_BREAK:
        case ST_ST_CONTINUE:
        case ST_ST_LABEL:
        case ST_ST_GODOWN:
        case ST_ST_NESTED_FN:
            break;
        case ST_ST_ASM:
            ST_forrange(0, s->asm_.n_tokens) {
                ST_token_t *tok = &s->asm_.tokens[i];
                if (tok->kind != ST_TIDENT)
                    continue;
                ST_ht_generic_t r = ST_ht_get(rw->self_renames, ST_mod_key(tok->text));
                if (r.tag) {
                    tok->text = *(ST_string_t *)r.tag;
                    continue;
                }
                if (rw->auto_exposed) {
                    ST_ht_generic_t a = ST_ht_get(rw->auto_exposed, ST_mod_key(tok->text));
                    if (a.tag && a.tag != (void *)ST_MOD_AMBIGUOUS)
                        tok->text = *(ST_string_t *)a.tag;
                }
            }
            break;
        case ST_ST_COUNT:
            break;
    }
}

static void ST_modrw_decl(ST_module_rw_t *rw, ST_decl_t *d) {
    switch (d->kind) {
        case ST_DE_STRUCT:
            ST_forrange(0, d->struct_.fields.count) {
                ST_field_spec_t *f = &d->struct_.fields.items[i];
                ST_modrw_tyexpr(rw, f->te);
                if (f->anon)
                    ST_modrw_decl(rw, f->anon);
            }
            break;
        case ST_DE_ENUM:
            ST_modrw_tyexpr(rw, d->enum_.ty);
            ST_forrange(0, d->enum_.variants.count) ST_modrw_expr(rw, d->enum_.variants.items[i].value);
            break;
        case ST_DE_TAG_UNION:
            ST_forrange(0, d->tag_union.variants.count)
                ST_modrw_tyexpr(rw, d->tag_union.variants.items[i].payload);
            break;
        case ST_DE_CONST:
            ST_modrw_tyexpr(rw, d->const_.te);
            ST_modrw_expr(rw, d->const_.value);
            break;
        case ST_DE_EXTERN_FN:
            ST_forrange(0, d->extern_fn.sig.params.count) {
                ST_modrw_tyexpr(rw, d->extern_fn.sig.params.items[i].te);
                ST_modrw_expr(rw, d->extern_fn.sig.params.items[i].def);
            }
            ST_forrange(0, d->extern_fn.sig.rets.count) ST_modrw_tyexpr(rw, d->extern_fn.sig.rets.items[i]);
            break;
        case ST_DE_EXTERN_VAR:
            ST_modrw_tyexpr(rw, d->extern_var.te);
            break;
        case ST_DE_TYPE_ALIAS:
            ST_modrw_tyexpr(rw, d->type_alias.te);
            break;
        case ST_DE_GLOBAL:
            ST_modrw_tyexpr(rw, d->global_.te);
            ST_modrw_expr(rw, d->global_.init);
            break;
        case ST_DE_FN:
            ST_forrange(0, d->fn.sig.params.count) {
                ST_modrw_tyexpr(rw, d->fn.sig.params.items[i].te);
                ST_modrw_expr(rw, d->fn.sig.params.items[i].def);
            }
            ST_forrange(0, d->fn.sig.rets.count) ST_modrw_tyexpr(rw, d->fn.sig.rets.items[i]);
            if (!d->fn.is_prototype)
                ST_modrw_body(rw, &d->fn.body);
            break;
        case ST_DE_IMPORT:
        case ST_DE_COUNT:
            break;
        case ST_DE_TRAIT:
            ST_modrw_tyexpr(rw, d->trait_.self_ty);
            ST_forrange(0, d->trait_.methods.count) {
                ST_trait_method_t *m = &d->trait_.methods.items[i];
                ST_forrange(0, m->sig.params.count) {
                    ST_modrw_tyexpr(rw, m->sig.params.items[i].te);
                    ST_modrw_expr(rw, m->sig.params.items[i].def);
                }
                ST_forrange(0, m->sig.rets.count) ST_modrw_tyexpr(rw, m->sig.rets.items[i]);
                ST_forrange(0, m->sig.wheres.count) {
                    ST_where_clause_t *w = &m->sig.wheres.items[i];
                    ST_ht_generic_t r = ST_ht_get(rw->self_renames, ST_mod_key(w->trait_name));
                    if (r.tag) {
                        w->trait_name = *(ST_string_t *)r.tag;
                    } else if (rw->auto_exposed) {
                        ST_ht_generic_t a = ST_ht_get(rw->auto_exposed, ST_mod_key(w->trait_name));
                        if (a.tag && a.tag != (void *)ST_MOD_AMBIGUOUS)
                            w->trait_name = *(ST_string_t *)a.tag;
                    }
                    ST_forrange(0, w->trait_args.count) ST_modrw_tyexpr(rw, w->trait_args.items[i]);
                }
            }
            break;
    }
}

static b8 ST_module_load_file(ST_module_ctx_t *ctx, ST_string_t path, ST_program_t *out) {
    ctx->diag->file = path;
    ST_tokens_t toks;
    if (!ST_load_file(ctx->arena, path, ctx->srcs, &toks)) {
        ST_diag_error(ctx->diag, 0, 0, "could not load module file '" ST_sv_fmt "'",
                      ST_sv_args(path));
        return 0;
    }
    ST_string_t src;
    if (!ST_read_entire_file(ctx->arena, &src, ST_mod_cstr(ctx->arena, path))) {
        ST_diag_error(ctx->diag, 0, 0, "could not read module file '" ST_sv_fmt "'",
                      ST_sv_args(path));
        return 0;
    }

    u32 save_n = ctx->diag->n_errors;
    ctx->diag->src = src;
    ctx->diag->file = path;
    b8 ok = ST_parse(ctx->arena, toks, src, path, ctx->srcs, out);
    return ok && ctx->diag->n_errors == save_n;
}

static b8 ST_module_process_file(ST_module_ctx_t *ctx, ST_string_t path, ST_string_t prefix,
                                 b8 is_root, ST_decls_t *merged, ST_module_entry_t **out_entry) {
    ST_ht_generic_t existing = ST_ht_get(&ctx->modules, ST_mod_key(path));
    if (existing.tag) {
        ST_module_entry_t *e = existing.tag;
        if (e->in_progress) {
            ST_diag_error(ctx->diag, 0, 0,
                          "circular import: '" ST_sv_fmt "' imports itself (directly or "
                          "transitively)",
                          ST_sv_args(path));
            return 0;
        }
        if (out_entry)
            *out_entry = e;
        return e->ok;
    }

    ST_module_entry_t *entry = ST_arena_push_zeroed(ctx->arena, sizeof(*entry));
    entry->canon_path = path;
    entry->prefix = prefix;
    entry->in_progress = 1;
    ST_ht_init(ctx->arena, &entry->all_decls, 8);
    ST_ht_init(ctx->arena, &entry->exports, 8);
    {
        ST_ht_generic_t *hk = ST_arena_push(ctx->arena, sizeof(*hk));
        hk->tag = path.data;
        hk->size = path.len;
        ST_ht_set(&ctx->modules, hk, (ST_ht_generic_t){.tag = entry, .size = 0});
    }
    if (out_entry)
        *out_entry = entry;

    ST_program_t prog = {0};
    if (!ST_module_load_file(ctx, path, &prog)) {
        entry->in_progress = 0;
        entry->ok = 0;
        return 0;
    }
    ST_ht_t self_renames;
    ST_ht_init(ctx->arena, &self_renames, 16);
    ST_ht_t import_aliases;
    ST_ht_init(ctx->arena, &import_aliases, 8);
    ST_ht_t auto_exposed;
    ST_ht_init(ctx->arena, &auto_exposed, 16);
    ST_ht_t trans_exposed;
    ST_ht_init(ctx->arena, &trans_exposed, 16);

    ST_string_t sibling_root = ST_mod_dirname(ST_mod_dirname(path));

    b8 ok = 1;
    ST_forrange(0, prog.decls.count) {
        ST_decl_t *d = prog.decls.items[i];
        if (!d)
            continue;
        if (d->kind == ST_DE_IMPORT) {
            ST_string_t dep_path;
            ctx->diag->file = path;
            ctx->diag->src = ST_srcmap_get(ctx->srcs, path);
            if (!ST_mod_resolve(ctx->arena, ctx->project_root, d->import_.module_name,
                                ctx->import_dirs, sibling_root, &dep_path)) {
                ST_diag_error(ctx->diag, d->line, d->col,
                              "cannot find module '" ST_sv_fmt "' (looked in "
                              "-import_dir dirs, "
                              "'<file dir>/modules/" ST_sv_fmt "/module.st', "
                              "$STORTHC_MODULE_PATH, and "
                              ST_MODULES_DIR "/" ST_sv_fmt "/module.st)",
                              ST_sv_args(d->import_.module_name), ST_sv_args(d->import_.module_name),
                              ST_sv_args(d->import_.module_name));
                ok = 0;
                continue;
            }
            ST_module_entry_t *dep = NULL;
            b8 dep_ok = ST_module_process_file(ctx, dep_path, d->import_.module_name, 0, merged,
                                               &dep);
            if (!dep_ok || !dep) {
                ok = 0;
                continue;
            }
            ST_ht_generic_t *hk = ST_arena_push(ctx->arena, sizeof(*hk));
            hk->tag = d->import_.alias.data;
            hk->size = d->import_.alias.len;
            ST_ht_set(&import_aliases, hk, (ST_ht_generic_t){.tag = dep, .size = 0});
            ST_mod_merge_exports(ctx->arena, &auto_exposed, dep);
            ST_mod_merge_reachable(ctx->arena, &trans_exposed, dep);
            continue;
        }
        if (!is_root) {
            b8 is_extern = d->kind == ST_DE_EXTERN_FN || d->kind == ST_DE_EXTERN_VAR;
            ST_string_t mangled = is_extern ? d->name : ST_mangle(ctx->arena, prefix, d->name);
            ST_mod_map_put(ctx->arena, &self_renames, d->name, mangled);
            ST_mod_map_put(ctx->arena, &entry->all_decls, d->name, mangled);
            if (d->is_pub)
                ST_mod_map_put(ctx->arena, &entry->exports, d->name, mangled);
        }
    }

    ST_module_rw_t rw = {.ctx = ctx, .self_renames = &self_renames, .import_aliases = &import_aliases, .auto_exposed = &auto_exposed, .trans_exposed = &trans_exposed};
    ctx->diag->src = ST_srcmap_get(ctx->srcs, path);
    ctx->diag->file = path;
    ST_forrange(0, prog.decls.count) {
        ST_decl_t *d = prog.decls.items[i];
        if (!d || d->kind == ST_DE_IMPORT)
            continue;
        ST_modrw_decl(&rw, d);
        if (!is_root) {
            ST_ht_generic_t r = ST_ht_get(&self_renames, ST_mod_key(d->name));
            if (r.tag) {
                b8 is_type = d->kind == ST_DE_STRUCT || d->kind == ST_DE_TAG_UNION ||
                             d->kind == ST_DE_ENUM;
                if (is_type && !d->display_name.len)
                    d->display_name = d->name;
                d->name = *(ST_string_t *)r.tag;
            }
        }
        ST_da_append_arena(ctx->arena, merged, d);
    }

    entry->transitive = trans_exposed;
    entry->in_progress = 0;
    entry->ok = ok && ctx->diag->n_errors == 0;
    return entry->ok;
}

b8 ST_modules_process(ST_arena_t *arena, ST_program_t *root_prog, ST_string_t root_file,
                      ST_srcmap_t *srcs, ST_diag_t *diag, ST_strings_t *import_dirs) {
    b8 has_import = 0;
    ST_forrange(0, root_prog->decls.count) if (root_prog->decls.items[i] &&
                                               root_prog->decls.items[i]->kind == ST_DE_IMPORT) {
        has_import = 1;
        break;
    }
    if (!has_import)
        return 1;

    ST_string_t root_dir = ST_mod_dirname(root_file);
    ST_module_ctx_t ctx = {.arena = arena, .diag = diag, .srcs = srcs, .project_root = root_dir,
                           .import_dirs = import_dirs};
    ST_ht_init(arena, &ctx.modules, 8);

    ST_decls_t merged = {0};
    ST_ht_t self_renames, import_aliases, auto_exposed;
    ST_ht_init(arena, &self_renames, 1);
    ST_ht_init(arena, &import_aliases, 8);
    ST_ht_init(arena, &auto_exposed, 16);
    ST_ht_t trans_exposed;
    ST_ht_init(arena, &trans_exposed, 16);

    b8 ok = 1;
    ST_forrange(0, root_prog->decls.count) {
        ST_decl_t *d = root_prog->decls.items[i];
        if (!d || d->kind != ST_DE_IMPORT)
            continue;
        ST_string_t dep_path;
        diag->file = root_file;
        diag->src = ST_srcmap_get(srcs, root_file);
        if (!ST_mod_resolve(arena, ctx.project_root, d->import_.module_name, ctx.import_dirs,
                            (ST_string_t){0}, &dep_path)) {
            ST_diag_error(diag, d->line, d->col,
                          "cannot find module '" ST_sv_fmt "' (looked in "
                          "-import_dir dirs, "
                          "'<file dir>/modules/" ST_sv_fmt "/module.st', "
                          "$STORTHC_MODULE_PATH, and "
                          ST_MODULES_DIR "/" ST_sv_fmt "/module.st)",
                          ST_sv_args(d->import_.module_name), ST_sv_args(d->import_.module_name),
                          ST_sv_args(d->import_.module_name));
            ok = 0;
            continue;
        }
        ST_module_entry_t *dep = NULL;
        b8 dep_ok = ST_module_process_file(&ctx, dep_path, d->import_.module_name, 0, &merged, &dep);
        if (!dep_ok || !dep) {
            ok = 0;
            continue;
        }
        ST_ht_generic_t *hk = ST_arena_push(arena, sizeof(*hk));
        hk->tag = d->import_.alias.data;
        hk->size = d->import_.alias.len;
        ST_ht_set(&import_aliases, hk, (ST_ht_generic_t){.tag = dep, .size = 0});
        ST_mod_merge_exports(arena, &auto_exposed, dep);
        ST_mod_merge_reachable(arena, &trans_exposed, dep);
    }

    // the root file's own declarations shadow imported names of the same spelling
    ST_forrange(0, root_prog->decls.count) {
        ST_decl_t *rd = root_prog->decls.items[i];
        if (rd && rd->kind != ST_DE_IMPORT && rd->name.len)
            ST_mod_map_put(arena, &self_renames, rd->name, rd->name);
    }

    ST_module_rw_t rw = {.ctx = &ctx, .self_renames = &self_renames, .import_aliases = &import_aliases, .auto_exposed = &auto_exposed, .trans_exposed = &trans_exposed};
    diag->src = ST_srcmap_get(srcs, root_file);
    diag->file = root_file;
    ST_forrange(0, root_prog->decls.count) {
        ST_decl_t *d = root_prog->decls.items[i];
        if (!d || d->kind == ST_DE_IMPORT)
            continue;
        ST_modrw_decl(&rw, d);
        ST_da_append_arena(arena, &merged, d);
    }

    root_prog->decls = merged;
    return ok && diag->n_errors == 0;
}

// TASK(20261217-201404): Remove pub error message from modules if we did write it.
