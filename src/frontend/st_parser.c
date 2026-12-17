#include <stdarg.h>
#include <string.h>

#include "st_parser.h"

static ST_token_t *ST_tok_at(ST_parser_t *p, u32 i) {
    return i < p->n_tokens ? &p->tokens[i] : NULL;
}

static ST_token_t *ST_peek(ST_parser_t *p) {
    return ST_tok_at(p, p->pos);
}
static ST_token_t *ST_peek2(ST_parser_t *p) {
    return ST_tok_at(p, p->pos + 1);
}

static b8 ST_tok_is_symbol(ST_token_t *t, const char *s) {
    return t && t->kind == ST_TSYMBOL && ST_string_eq_cstr(t->text, s);
}

static b8 ST_tok_is_keyword(ST_token_t *t, const char *s) {
    return t && t->kind == ST_TKEYWORD && ST_string_eq_cstr(t->text, s);
}

static b8 ST_tok_is_kw(ST_token_t *t, ST_keyword_t kw) {
    return ST_tok_is_keyword(t, ST_keyword_names[kw]);
}

static b8 ST_tok_is_ident(ST_token_t *t) {
    return t && t->kind == ST_TIDENT;
}

static b8 ST_is_fold_op(ST_string_t s); // defined below ST_prec, used earlier by ST_parse_primary

static b8 ST_at_symbol(ST_parser_t *p, const char *s) {
    return ST_tok_is_symbol(ST_peek(p), s);
}

static b8 ST_at_kw(ST_parser_t *p, ST_keyword_t kw) {
    return ST_tok_is_kw(ST_peek(p), kw);
}

static b8 ST_at_then(ST_parser_t *p) {
    ST_token_t *t = ST_peek(p);
    return t && t->kind == ST_TIDENT && ST_string_eq_cstr(t->text, "then");
}

static b8 ST_tok_is_compound_assign(ST_token_t *t) {
    static const char *ops[] = {"+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<=", ">>="};
    if (!t || t->kind != ST_TSYMBOL)
        return 0;
    ST_forrange(0, ST_array_len(ops)) if (ST_string_eq_cstr(t->text, ops[i])) return 1;
    return 0;
}

static u32 ST_cur_line(ST_parser_t *p) {
    ST_token_t *t = ST_peek(p);
    if (t)
        return t->line;
    return p->n_tokens ? p->tokens[p->n_tokens - 1].line : 1;
}

static u32 ST_cur_col(ST_parser_t *p) {
    ST_token_t *t = ST_peek(p);
    if (t)
        return t->col;
    return p->n_tokens ? p->tokens[p->n_tokens - 1].col : 1;
}

static ST_string_t ST_src_line(ST_string_t src, u32 line) {
    u32 cur = 1, start = 0;
    ST_forrange(0, src.len) {
        if (cur == line) {
            start = i;
            u32 end = i;
            while (end < src.len && src.data[end] != '\n')
                end++;
            return (ST_string_t){.data = src.data + start, .len = end - start};
        }
        if (src.data[i] == '\n')
            cur++;
    }
    return (ST_string_t){0};
}

static void ST_snippet_src(ST_string_t src, u32 line, u32 col) {
    for (u32 l = line > 2 ? line - 2 : 1; l <= line; l++) {
        ST_string_t text = ST_src_line(src, l);
        if (l == line) {
            fprintf(stderr, ST_COLOR_BOLD_RED "%4u |" ST_COLOR_RESET " ", l);
            fprintf(stderr, ST_COLOR_BOLD_RED ST_sv_fmt ST_COLOR_RESET "\n", ST_sv_args(text));
            fprintf(stderr, ST_COLOR_BOLD ST_COLOR_BLUE "     |" ST_COLOR_RESET " ");
            ST_forrange(0, col > 0 ? col - 1 : 0) fputc(' ', stderr);
            fprintf(stderr, ST_COLOR_CYAN "^" ST_COLOR_RESET "\n");
        } else {
            fprintf(stderr, ST_COLOR_DIM ST_COLOR_BLUE "%4u |" ST_COLOR_RESET " ", l);
            fprintf(stderr, ST_COLOR_WHITE ST_sv_fmt ST_COLOR_RESET "\n", ST_sv_args(text));
        }
    }
}

static void ST_perr_full(ST_parser_t *p, ST_string_t file, ST_string_t src, u32 line, u32 col,
                         const char *fmt, va_list ap) {
    p->n_errors++;
    if (p->suppress_errors)
        return; // speculative attempt; caller will backtrack, don't print
    if (p->n_errors > ST_PARSE_MAX_ERRORS)
        return;
    if (p->n_errors == ST_PARSE_MAX_ERRORS) {
        fprintf(stderr, ST_COLOR_BOLD "too many errors, stopping\n" ST_COLOR_RESET);
        return;
    }
    fprintf(stderr,
            ST_COLOR_BOLD ST_sv_fmt ":%u:%u: " ST_COLOR_BOLD_RED
                                    "error: " ST_COLOR_RESET ST_COLOR_BOLD,
            ST_sv_args(file), line, col);
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, ST_COLOR_RESET "\n");
    ST_snippet_src(src, line, col);
}

static void ST_perr_tok_at(ST_parser_t *p, ST_string_t file, u32 line, u32 col, const char *fmt,
                           ...) {
    ST_string_t src = p->srcs ? ST_srcmap_get(p->srcs, file) : (ST_string_t){0};
    if (!src.data)
        src = p->src;
    va_list ap;
    va_start(ap, fmt);
    ST_perr_full(p, file, src, line, col, fmt, ap);
    va_end(ap);
}

static void ST_perr(ST_parser_t *p, u32 line, u32 col, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    ST_perr_full(p, p->file, p->src, line, col, fmt, ap);
    va_end(ap);
}

static void ST_perr_tok(ST_parser_t *p, ST_token_t *t, const char *fmt, ...) {
    ST_string_t src = p->srcs ? ST_srcmap_get(p->srcs, t->file) : (ST_string_t){0};
    if (!src.data)
        src = p->src;
    va_list ap;
    va_start(ap, fmt);
    ST_perr_full(p, t->file, src, t->line, t->col, fmt, ap);
    va_end(ap);
}

static void ST_perr_here(ST_parser_t *p, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char buf[512];
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    ST_token_t *t = ST_peek(p);
    if (t)
        ST_perr_tok(p, t, "%s", buf);
    else
        ST_perr(p, ST_cur_line(p), ST_cur_col(p), "%s", buf);
}

// @note: a non-fatal, advisory diagnostic -- unlike ST_perr_tok, this never
// increments p->n_errors (so it can never fail the build on its own) and
// is silently skipped during speculative/backtracking parses, same as
// errors are. Used for deprecation notices etc. where the code is still
// valid and should keep compiling. Prints the same source-line-plus-caret
// snippet ST_perr_tok does, so the warning shows the actual expression
// being flagged, not just a bare line:col.
static void ST_pwarn_tok(ST_parser_t *p, ST_token_t *t, const char *fmt, ...) {
    if (p->suppress_errors)
        return;
    ST_string_t src = p->srcs ? ST_srcmap_get(p->srcs, t->file) : (ST_string_t){0};
    if (!src.data)
        src = p->src;
    fprintf(stderr,
            ST_COLOR_BOLD ST_sv_fmt ":%u:%u: " ST_COLOR_YELLOW
                                    "warning: " ST_COLOR_RESET ST_COLOR_BOLD,
            ST_sv_args(t->file), t->line, t->col);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, ST_COLOR_RESET "\n");
    ST_snippet_src(src, t->line, t->col);
}

static void ST_sync_stmt(ST_parser_t *p) {
    i32 depth = 0;
    while (p->pos < p->n_tokens) {
        ST_token_t *t = ST_peek(p);
        if (depth == 0 && ST_tok_is_symbol(t, ";")) {
            p->pos++;
            return;
        }
        if (ST_tok_is_symbol(t, "{"))
            depth++;
        else if (ST_tok_is_symbol(t, "}")) {
            if (depth == 0)
                return;
            depth--;
        }
        p->pos++;
    }
}

static void ST_sync_decl(ST_parser_t *p) {
    i32 depth = 0;
    while (p->pos < p->n_tokens) {
        ST_token_t *t = ST_peek(p);
        if (depth == 0 && (ST_tok_is_kw(t, ST_kfn) || ST_tok_is_kw(t, ST_kstruct) ||
                           ST_tok_is_kw(t, ST_kenum) || ST_tok_is_kw(t, ST_kenum_flag) ||
                           ST_tok_is_kw(t, ST_kunion) || ST_tok_is_kw(t, ST_kextern) ||
                           ST_tok_is_kw(t, ST_kconst) || ST_tok_is_kw(t, ST_kpub)))
            return;
        if (ST_tok_is_symbol(t, "{"))
            depth++;
        else if (ST_tok_is_symbol(t, "}") && depth > 0)
            depth--;
        p->pos++;
    }
}

static b8 ST_expect_sym(ST_parser_t *p, const char *s) {
    if (ST_at_symbol(p, s)) {
        p->pos++;
        return 1;
    }
    ST_token_t *t = ST_peek(p);
    if (t)
        ST_perr_tok(p, t, "expected '%s', got '" ST_sv_fmt "'", s, ST_sv_args(t->text));
    else
        ST_perr(p, ST_cur_line(p), ST_cur_col(p), "expected '%s', got end of file", s);
    return 0;
}

static b8 ST_expect_semi(ST_parser_t *p) {
    if (ST_at_symbol(p, ";")) {
        p->pos++;
        return 1;
    }
    ST_token_t *prev = p->pos > 0 ? ST_tok_at(p, p->pos - 1) : NULL;
    if (prev)
        ST_perr_tok_at(p, prev->file, prev->line, prev->col + prev->text.len,
                       "expected ';' after statement");
    else
        ST_perr(p, ST_cur_line(p), ST_cur_col(p), "expected ';' after statement");
    return 0;
}

static b8 ST_parse_row(ST_parser_t *p, ST_tyexpr_t *g);

static ST_string_t ST_expect_ident(ST_parser_t *p, const char *what) {
    ST_token_t *t = ST_peek(p);
    if (ST_tok_is_ident(t)) {
        p->pos++;
        return t->text;
    }
    ST_perr_here(p, "expected %s", what);
    return (ST_string_t){0};
}

static ST_expr_t *ST_parse_expr(ST_parser_t *p);
static ST_stmt_t *ST_parse_stmt(ST_parser_t *p);
static b8 ST_parse_asm_tokens(ST_parser_t *p, ST_token_t **out_toks, u32 *out_n);
static b8 ST_parse_body(ST_parser_t *p, ST_stmts_t *out);
static ST_decl_t *ST_parse_fn_decl(ST_parser_t *p, b8 is_pub);
static b8 ST_parse_scope_directive(ST_parser_t *p);
static ST_decl_t *ST_parse_method_decl(ST_parser_t *p, b8 is_pub);
static b8 ST_parse_generic_list(ST_parser_t *p, ST_strings_t *out);
static b8 ST_parse_fn_sig(ST_parser_t *p, ST_fn_sig_t *sig, b8 is_extern);

static void ST_te_own_closure(ST_tyexpr_t *te) {
    if (!te || te->kind != ST_TE_FN || te->fn_is_closure)
        return;
    if (te->fn_is_variadic || te->fn_is_noreturn || te->fn_rets.count > 1)
        return;
    te->fn_is_closure = 1;
    te->fn_closure_ref = 0;
}
static void ST_collect_generic_te(ST_parser_t *p, ST_tyexpr_t *te, ST_strings_t *out);
static void ST_witness_rewrite_self(ST_arena_t *a, ST_tyexpr_t *te, ST_tyexpr_t *self_te);

static ST_tyexpr_t *ST_parse_type(ST_parser_t *p) {
    ST_token_t *t = ST_peek(p);
    if (!t) {
        ST_perr_here(p, "expected a type, got end of file");
        return NULL;
    }
    if (ST_tok_is_kw(t, ST_ktype_of)) {
        p->pos++;
        if (!ST_expect_sym(p, "("))
            return NULL;
        ST_tyexpr_t *te = ST_tyexpr_new(p->arena, ST_TE_TYPEOF, t->line, t->col);
        te->typeof_operand = ST_parse_expr(p);
        if (!te->typeof_operand)
            return NULL;

        if (!ST_expect_sym(p, ")"))
            return NULL;
        return te;
    }
    if (ST_tok_is_symbol(t, "*")) {
        p->pos++;
        ST_tyexpr_t *te = ST_tyexpr_new(p->arena, ST_TE_PTR, t->line, t->col);
        te->inner = ST_parse_type(p);
        return te->inner ? te : NULL;
    }
    if (ST_tok_is_symbol(t, "[")) {
        p->pos++;
        ST_tyexpr_t *te = ST_tyexpr_new(p->arena, ST_TE_ARRAY, t->line, t->col);
        if (ST_at_symbol(p, "..")) {
            p->pos++;
            te->is_dynamic = 1;
        } else if (!ST_at_symbol(p, "]")) {
            te->count_expr = ST_parse_expr(p);
            if (!te->count_expr)
                return NULL;
        }
        if (!ST_expect_sym(p, "]"))
            return NULL;
        te->inner = ST_parse_type(p);
        return te->inner ? te : NULL;
    }
    if (ST_tok_is_kw(t, ST_kfn)) {
        p->pos++;
        ST_tyexpr_t *te = ST_tyexpr_new(p->arena, ST_TE_FN, t->line, t->col);
        if (!ST_expect_sym(p, "("))
            return NULL;
        while (!ST_at_symbol(p, ")") && p->pos < p->n_tokens) {
            if (ST_at_symbol(p, ",")) {
                p->pos++;
                continue;
            }
            if (ST_at_symbol(p, "..") || ST_at_symbol(p, "...")) {
                p->pos++;
                if (ST_at_symbol(p, "."))
                    p->pos++;
                te->fn_is_variadic = 1;
                continue;
            }
            if (!ST_expect_ident(p, "a parameter name").len)
                return NULL;
            if (!ST_expect_sym(p, ":"))
                return NULL;
            ST_tyexpr_t *pte = ST_parse_type(p);
            if (!pte)
                return NULL;
            ST_da_append_arena(p->arena, &te->fn_params, pte);
        }
        if (!ST_expect_sym(p, ")"))
            return NULL;
        if (ST_at_symbol(p, "->")) {
            p->pos++;
            if (ST_at_symbol(p, "(")) {
                p->pos++;
                while (!ST_at_symbol(p, ")") && p->pos < p->n_tokens) {
                    if (ST_at_symbol(p, ",")) {
                        p->pos++;
                        continue;
                    }
                    ST_tyexpr_t *rte = ST_parse_type(p);
                    if (!rte)
                        return NULL;
                    ST_da_append_arena(p->arena, &te->fn_rets, rte);
                }
                if (!ST_expect_sym(p, ")"))
                    return NULL;
            } else {
                ST_tyexpr_t *rte = ST_parse_type(p);
                if (!rte)
                    return NULL;
                ST_da_append_arena(p->arena, &te->fn_rets, rte);
            }
            b8 any_noreturn = 0;
            ST_forrange(0, te->fn_rets.count)
                if (te->fn_rets.items[i]->kind == ST_TE_NAME &&
                    ST_string_eq_cstr(te->fn_rets.items[i]->name, "noreturn"))
                    any_noreturn = 1;
            if (any_noreturn) {
                if (te->fn_rets.count != 1) {
                    ST_perr_here(p, "'noreturn' can't be combined with other return types");
                    return NULL;
                }
                te->fn_is_noreturn = 1;
                te->fn_rets.count = 0;
            }
        }
        return te;
    }
    if (ST_tok_is_symbol(t, "#body")) {
        p->pos++;
        ST_tyexpr_t *te = ST_tyexpr_new(p->arena, ST_TE_NAME, t->line, t->col);
        te->name = ST_cstr_to_str("#body");
        te->is_generic_param = 1;
        te->is_body = 1;
        return te;
    }
    if (ST_tok_is_symbol(t, "$")) {
        p->pos++;
        ST_string_t pname = ST_expect_ident(p, "a generic parameter name after '$'");
        if (!pname.len)
            return NULL;

        ST_tyexpr_t *te = ST_tyexpr_new(p->arena, ST_TE_NAME, t->line, t->col);
        te->name = pname;
        te->is_generic_param = 1;
        if (ST_at_symbol(p, "(") && ST_tok_is_symbol(ST_tok_at(p, p->pos + 1), "$")) {
            p->pos++;
            te->kind = ST_TE_GENERIC_INST;
            while (!ST_at_symbol(p, ")") && p->pos < p->n_tokens) {
                if (ST_at_symbol(p, ",")) {
                    p->pos++;
                    continue;
                }
                ST_tyexpr_t *harg = ST_parse_type(p);
                if (!harg)
                    return NULL;
                ST_da_append_arena(p->arena, &te->generic_args, harg);
            }
            if (!ST_expect_sym(p, ")"))
                return NULL;
            return te;
        }
        if (ST_at_symbol(p, "(")) {
            p->pos++; // consume '('
            for (;;) {
		b8 negated = 0;
		if (ST_at_symbol(p, "!")) {
		    p->pos++;
		    negated = 1;
		}

                ST_tyexpr_t *ct = ST_parse_type(p);
                if (!ct)
                    return NULL;
		ct->is_negeated_constraint = negated;
                ST_da_append_arena(p->arena, &te->generic_constraints, ct);
                if (ST_at_symbol(p, ",")) {
                    p->pos++;
                    continue;
                }
                break;
            }
            if (!ST_expect_sym(p, ")"))
                return NULL;
        }
        return te;
    }
    if (t->kind == ST_TTYPE || ST_tok_is_ident(t)) {
        p->pos++;
        if (ST_tok_is_ident(t) && ST_at_symbol(p, ".") && ST_tok_is_ident(ST_peek2(p))) {
            ST_string_t alias = t->text;
            p->pos++; // consume '.'
            ST_token_t *nt = ST_peek(p);
            p->pos++; // consume the qualified name
            if (ST_at_symbol(p, "(")) {
                ST_tyexpr_t *te = ST_tyexpr_new(p->arena, ST_TE_GENERIC_INST, nt->line, nt->col);
                te->name = nt->text;
                te->module_alias = alias;
                p->pos++;
                while (!ST_at_symbol(p, ")") && p->pos < p->n_tokens) {
                    if (ST_at_symbol(p, ",")) {
                        p->pos++;
                        continue;
                    }
                    ST_tyexpr_t *arg = ST_parse_type(p);
                    if (!arg)
                        return NULL;
                    ST_da_append_arena(p->arena, &te->generic_args, arg);
                }
                if (!ST_expect_sym(p, ")"))
                    return NULL;
                if (te->generic_args.count == 0) {
                    ST_perr_tok(p, nt, "'" ST_sv_fmt " ()' needs at least one type argument",
                                ST_sv_args(nt->text));
                    return NULL;
                }
                return te;
            }
            ST_tyexpr_t *te = ST_tyexpr_new(p->arena, ST_TE_NAME, t->line, t->col);
            te->name = nt->text;
            te->module_alias = alias;
            return te;
        }
        if (ST_at_symbol(p, "(")) {
            ST_tyexpr_t *te = ST_tyexpr_new(p->arena, ST_TE_GENERIC_INST, t->line, t->col);
            te->name = t->text;
            p->pos++;

            while (!ST_at_symbol(p, ")") && p->pos < p->n_tokens) {
                if (ST_at_symbol(p, ",")) {
                    p->pos++;
                    continue;
                }
                ST_tyexpr_t *arg = ST_parse_type(p);
                if (!arg)
                    return NULL;
                ST_da_append_arena(p->arena, &te->generic_args, arg);
            }
            if (!ST_expect_sym(p, ")"))
                return NULL;

            if (te->generic_args.count == 0) {
                ST_perr_tok(p, t, "'" ST_sv_fmt " ()' needs at least one type argument",
                            ST_sv_args(t->text));
                return NULL;
            }
            return te;
        }

        ST_tyexpr_t *te = ST_tyexpr_new(p->arena, ST_TE_NAME, t->line, t->col);
        te->name = t->text;
        for (u32 tpi = 0; tpi < p->type_params.count; tpi++)
            if (ST_string_eq(p->type_params.items[tpi], t->text))
                te->is_generic_param = 1;
        return te;
    }
    ST_perr_tok(p, t, "expected a type, got '" ST_sv_fmt "'", ST_sv_args(t->text));
    return NULL;
}

static ST_tyexpr_t *ST_try_type(ST_parser_t *p) {
    u32 save_pos = p->pos, save_err = p->n_errors;
    ST_token_t *t = ST_peek(p);
    if (!t)
        return NULL;
    if (t->kind != ST_TTYPE && !ST_tok_is_ident(t) && !ST_tok_is_symbol(t, "*") &&
        !ST_tok_is_symbol(t, "[") && !ST_tok_is_symbol(t, "$") && !ST_tok_is_kw(t, ST_kfn))
        return NULL;
    p->suppress_errors++;
    ST_tyexpr_t *te = ST_parse_type(p);
    p->suppress_errors--;
    if (!te || p->n_errors != save_err) {
        p->pos = save_pos;
        p->n_errors = save_err;
        return NULL;
    }
    return te;
}

static ST_expr_t *ST_parse_struct_lit(ST_parser_t *p, ST_string_t type_name,
                                      ST_tyexprs_t generic_args, u32 line, u32 col) {
    ST_expr_t *e = ST_expr_new(p->arena, ST_EX_STRUCT_LIT, line, col);
    e->struct_lit.type_name = type_name;
    e->struct_lit.generic_args = generic_args;
    while (!ST_at_symbol(p, "}") && p->pos < p->n_tokens) {
        if (ST_at_symbol(p, ",")) {
            p->pos++;
            continue;
        }
        ST_token_t *ft = ST_peek(p);
        ST_field_init_t fi = {.line = ft->line, .col = ft->col};
        if (ST_tok_is_ident(ft) && (ST_tok_is_symbol(ST_peek2(p), ":") ||
                                    (ST_tok_is_symbol(ST_peek2(p), "=") &&
                                     !ST_tok_is_symbol(ST_tok_at(p, p->pos + 2), "=")))) {
            fi.name = ft->text;
            p->pos += 2;
        }
        fi.value = ST_parse_expr(p);
        if (!fi.value)
            return NULL;
        ST_da_append_arena(p->arena, &e->struct_lit.inits, fi);
    }
    if (!ST_expect_sym(p, "}"))
        return NULL;
    return e;
}

static b8 ST_parse_call_args(ST_parser_t *p, ST_args_t *out) {
    while (!ST_at_symbol(p, ")") && p->pos < p->n_tokens) {
        if (ST_at_symbol(p, ",")) {
            p->pos++;
            continue;
        }
        ST_arg_t arg = {0};
        ST_token_t *t = ST_peek(p);
        if (ST_tok_is_ident(t) && ST_tok_is_symbol(ST_peek2(p), "=") &&
            !ST_tok_is_symbol(ST_tok_at(p, p->pos + 2), "=")) {
            arg.name = t->text;
            p->pos += 2;
        }
        if (ST_at_symbol(p, "...")) { // prefix form: f(...xs)
            p->pos++;
            arg.is_pack_spread = 1;
        }
        arg.value = ST_parse_expr(p);
        if (!arg.value)
            return 0;
        if (ST_at_symbol(p, "...")) { // postfix form: f(xs...)
            p->pos++;
            arg.is_pack_spread = 1;
        }
        ST_da_append_arena(p->arena, out, arg);
    }
    return ST_expect_sym(p, ")");
}

static ST_string_t ST_mangle_trait_impl_name(ST_arena_t *a, ST_string_t trait_name,
                                             ST_tyexprs_t *args, u32 impl_id) {
    ST_string_t suffix = (args->count && args->items[0]->kind == ST_TE_NAME)
                             ? args->items[0]->name
                             : ST_cstr_to_str("anon");
    char idbuf[16];
    u32 idlen = (u32)snprintf(idbuf, sizeof(idbuf), "%u", impl_id);
    u32 total = trait_name.len + 1 + suffix.len + 1 + idlen;
    u8 *buf = ST_arena_push(a, total);
    u32 off = 0;
    memcpy(buf + off, trait_name.data, trait_name.len);
    off += trait_name.len;
    buf[off++] = '$';
    memcpy(buf + off, suffix.data, suffix.len);
    off += suffix.len;
    buf[off++] = '$';
    memcpy(buf + off, idbuf, idlen);
    off += idlen;
    return (ST_string_t){.data = buf, .len = off};
}

// '$' can't appear in a user identifier, so this can never collide with a name the user wrote.
static ST_string_t ST_mangle_lambda_name(ST_arena_t *a, ST_string_t parent, u32 id) {
    char num[16];
    int nlen = snprintf(num, sizeof num, "%u", id);
    static const char mid[] = "lambda$";
    u32 mlen = (u32)(sizeof mid - 1);
    u32 plen = parent.len ? parent.len + 1 : 0; // 'parent$'
    u32 total = plen + mlen + (u32)nlen;
    u8 *buf = ST_arena_push(a, total);
    u32 at = 0;
    if (parent.len) {
        memcpy(buf, parent.data, parent.len);
        buf[parent.len] = '$';
        at = plen;
    }
    memcpy(buf + at, mid, mlen);
    memcpy(buf + at + mlen, num, (u32)nlen);
    return (ST_string_t){.data = buf, .len = total};
}

static ST_expr_t *ST_parse_lambda(ST_parser_t *p);

static ST_expr_t *ST_parse_primary(ST_parser_t *p) {
    ST_token_t *t = ST_peek(p);
    if (!t) {
        ST_perr_here(p, "unexpected end of file in expression");
        return NULL;
    }

    switch (t->kind) {
        case ST_TINT: {
            p->pos++;
            ST_expr_t *e = ST_expr_new(p->arena, ST_EX_INT, t->line, t->col);
            e->ival = t->val.i;
            return e;
        }
        case ST_TFLOAT: {
            p->pos++;
            ST_expr_t *e = ST_expr_new(p->arena, ST_EX_FLOAT, t->line, t->col);
            e->fval = t->val.f;
            return e;
        }
        case ST_TSTRING: {
            p->pos++;
            ST_expr_t *e = ST_expr_new(p->arena, ST_EX_STR, t->line, t->col);
            e->sval = t->str;
            return e;
        }
        case ST_TCHAR: {
            p->pos++;
            ST_expr_t *e = ST_expr_new(p->arena, ST_EX_CHAR, t->line, t->col);
            e->ival = (i64)t->val.c;
            return e;
        }
        case ST_TIDENT:
        case ST_TTYPE:
        case ST_TKEYWORD:
        case ST_TSYMBOL:
        case ST_TDOCCOMENT:
        case ST_TCOUNT:
            break;
    }

    if (ST_tok_is_kw(t, ST_kfn) && ST_tok_is_symbol(ST_peek2(p), "("))
        return ST_parse_lambda(p);
    if (ST_tok_is_kw(t, ST_ktrue) || ST_tok_is_kw(t, ST_kfalse)) {
        p->pos++;
        ST_expr_t *e = ST_expr_new(p->arena, ST_EX_BOOL, t->line, t->col);
        e->ival = ST_string_eq_cstr(t->text, "true");
        return e;
    }
    if (ST_tok_is_kw(t, ST_knull)) {
        p->pos++;
        return ST_expr_new(p->arena, ST_EX_NULL, t->line, t->col);
    }

    if (ST_tok_is_kw(t, ST_ksizeof) ||
        (ST_tok_is_ident(t) && ST_string_eq_cstr(t->text, "align_of") &&
         ST_tok_is_symbol(ST_peek2(p), "("))) {
        b8 is_align = ST_tok_is_ident(t);
        p->pos++;
        if (!ST_expect_sym(p, "("))
            return NULL;
        ST_expr_t *e = ST_expr_new(p->arena, ST_EX_SIZEOF, t->line, t->col);
        e->tyop.is_align = is_align;
        u32 save = p->pos;
        ST_tyexpr_t *te = ST_try_type(p);
        if (te && ST_at_symbol(p, ")") && te->kind != ST_TE_NAME)
            e->tyop.te = te;
        else if (te && ST_at_symbol(p, ")") && te->kind == ST_TE_NAME &&
                 (ST_tok_at(p, save)->kind == ST_TTYPE || te->is_generic_param))
            e->tyop.te = te;
        else {
            p->pos = save;
            e->tyop.operand = ST_parse_expr(p);
            if (!e->tyop.operand)
                return NULL;
        }
        if (!ST_expect_sym(p, ")"))
            return NULL;
        return e;
    }

    if (ST_tok_is_kw(t, ST_ktype_of)) {
        p->pos++;
        if (!ST_expect_sym(p, "("))
            return NULL;
        ST_expr_t *e = ST_expr_new(p->arena, ST_EX_TYPEOF, t->line, t->col);
        e->tyop.operand = ST_parse_expr(p);
        if (!e->tyop.operand)
            return NULL;
        if (!ST_expect_sym(p, ")"))
            return NULL;
        return e;
    }

    if (ST_tok_is_kw(t, ST_ktype_info)) {
        p->pos++;
        if (!ST_expect_sym(p, "("))
            return NULL;
        ST_expr_t *e = ST_expr_new(p->arena, ST_EX_TYPEINFO, t->line, t->col);
        u32 save = p->pos;
        ST_tyexpr_t *te = ST_try_type(p);
        if (te && ST_at_symbol(p, ")") && te->kind != ST_TE_NAME)
            e->tyop.te = te;
        else if (te && ST_at_symbol(p, ")") && te->kind == ST_TE_NAME &&
                 (ST_tok_at(p, save)->kind == ST_TTYPE || te->is_generic_param))
            e->tyop.te = te;
        else {
            p->pos = save;
            e->tyop.operand = ST_parse_expr(p);
            if (!e->tyop.operand)
                return NULL;
        }
        if (!ST_expect_sym(p, ")"))
            return NULL;
        return e;
    }

    if (ST_tok_is_symbol(t, "#asm")) {
        p->pos++;
        ST_expr_t *e = ST_expr_new(p->arena, ST_EX_ASM, t->line, t->col);
        if (!ST_parse_asm_tokens(p, &e->asm_.tokens, &e->asm_.n_tokens))
            return NULL;
        return e;
    }

    if (ST_tok_is_symbol(t, "#caller_location")) {
        p->pos++;
        ST_expr_t *e = ST_expr_new(p->arena, ST_EX_CODE_LOC, t->line, t->col);
        e->sval = p->file;
        return e;
    }

    if (ST_tok_is_symbol(t, "#comp_error")) {
        p->pos++;
        if (!ST_expect_sym(p, "("))
            return NULL;
        ST_expr_t *e = ST_expr_new(p->arena, ST_EX_COMP_ERROR, t->line, t->col);
        if (!ST_at_symbol(p, ")")) {
            for (;;) {
                ST_expr_t *arg = ST_parse_expr(p);
                if (!arg)
                    return NULL;
                ST_da_append_arena(p->arena, &e->comp_error.args, arg);
                if (ST_at_symbol(p, ",")) {
                    p->pos++;
                    continue;
                }
                break;
            }
        }
        if (!ST_expect_sym(p, ")"))
            return NULL;
        return e;
    }

    if (ST_tok_is_ident(t) && ST_string_eq_cstr(t->text, "str_from_raw") &&
        ST_tok_is_symbol(ST_peek2(p), "(")) {
        p->pos += 2;
        ST_expr_t *e = ST_expr_new(p->arena, ST_EX_STR_FROM_RAW, t->line, t->col);
        e->str_from_raw.ptr = ST_parse_expr(p);
        if (!e->str_from_raw.ptr)
            return NULL;
        if (!ST_expect_sym(p, ","))
            return NULL;
        e->str_from_raw.len = ST_parse_expr(p);
        if (!e->str_from_raw.len)
            return NULL;
        if (!ST_expect_sym(p, ")"))
            return NULL;
        return e;
    }

    if ((ST_tok_is_ident(t) && ST_tok_is_symbol(ST_peek2(p), "(") &&
         (ST_string_eq_cstr(t->text, "kind") || ST_string_eq_cstr(t->text, "cstr") ||
          ST_string_eq_cstr(t->text, "fields"))) ||
        (ST_tok_is_symbol(t, "#fields") && ST_tok_is_symbol(ST_peek2(p), "("))) {
        ST_expr_kind_t kind = ST_string_eq_cstr(t->text, "kind")   ? ST_EX_KIND
                              : ST_string_eq_cstr(t->text, "cstr") ? ST_EX_CSTR
                                                                    : ST_EX_FIELDS;
        p->pos += 2;
        ST_expr_t *e = ST_expr_new(p->arena, kind, t->line, t->col);
        e->tyop.operand = ST_parse_expr(p);
        if (!e->tyop.operand)
            return NULL;
        if (!ST_expect_sym(p, ")"))
            return NULL;
        return e;
    }

    if (ST_tok_is_symbol(t, "[")) {
        ST_tyexpr_t *te = ST_try_type(p);
        if (te && te->kind == ST_TE_ARRAY) {
            ST_expr_t *e = ST_expr_new(p->arena, ST_EX_ARRAY_NEW, t->line, t->col);
            e->array_new.te = te;
            return e;
        }

        p->pos++;
        ST_expr_t *e = ST_expr_new(p->arena, ST_EX_STRUCT_LIT, t->line, t->col);
        e->struct_lit.is_bracket_lit = 1;
        if (!ST_at_symbol(p, "]")) {
            while (1) {
                ST_expr_t *v = ST_parse_expr(p);
                if (!v)
                    return NULL;
                ST_field_init_t fi = {.value = v, .line = v->line, .col = v->col};
                ST_da_append_arena(p->arena, &e->struct_lit.inits, fi);
                if (ST_at_symbol(p, ",")) {
                    p->pos++;
                    continue;
                }
                break;
            }
        }
        if (!ST_expect_sym(p, "]"))
            return NULL;
        return e;
    }

    if (ST_tok_is_ident(t) || t->kind == ST_TTYPE) {
        p->pos++;
        if (ST_at_symbol(p, "{") && !p->no_struct_lit) {
            p->pos++;
            return ST_parse_struct_lit(p, t->text, (ST_tyexprs_t){0}, t->line, t->col);
        }

        if (ST_at_symbol(p, "(") && !p->no_struct_lit) {
            u32 save_pos = p->pos, save_err = p->n_errors;
            p->pos++;
            ST_tyexprs_t gargs = {0};
            b8 ok = 1;
            p->suppress_errors++;
            while (ok && !ST_at_symbol(p, ")") && p->pos < p->n_tokens) {
                if (ST_at_symbol(p, ",")) {
                    p->pos++;
                    continue;
                }
                ST_tyexpr_t *arg = ST_try_type(p);
                if (!arg) {
                    ok = 0;
                    break;
                }
                ST_da_append_arena(p->arena, &gargs, arg);
            }
            p->suppress_errors--;
            if (ok && gargs.count && ST_at_symbol(p, ")") && ST_tok_is_symbol(ST_peek2(p), "{")) {
                u32 save_pos2 = p->pos, save_err2 = p->n_errors, save_nested = p->nested_fns.count;
                p->pos++; // )
                p->pos++; // {
                p->suppress_errors++;
                ST_expr_t *lit = ST_parse_struct_lit(p, t->text, gargs, t->line, t->col);
                p->suppress_errors--;
                if (lit)
                    return lit;
                p->pos = save_pos2;
                p->n_errors = save_err2;
                p->nested_fns.count = save_nested;
                p->pos += 2; // ) {
                ST_expr_t *ti = ST_expr_new(p->arena, ST_EX_TRAIT_IMPL, t->line, t->col);
                ti->trait_impl.trait_name = t->text;
                ti->trait_impl.trait_args = gargs;
                ST_string_t synth = ST_mangle_trait_impl_name(p->arena, t->text, &gargs, ++p->next_trait_impl_id);
                ST_da_append_arena(p->arena, &p->fn_name_stack, synth);
                p->trait_impl_depth++;
                b8 body_ok = ST_parse_body(p, &ti->trait_impl.body);
                p->trait_impl_depth--;
                p->fn_name_stack.count--;
                if (!body_ok)
                    return NULL;
                if (gargs.count) {
                    ST_forrange(0, ti->trait_impl.body.count) {
                        ST_stmt_t *bs = ti->trait_impl.body.items[i];
                        if (bs->kind != ST_ST_NESTED_FN || !bs->nested_fn ||
                            bs->nested_fn->kind != ST_DE_FN)
                            continue;
                        ST_decl_t *nd = bs->nested_fn;
                        nd->fn.self_te = gargs.items[0];
                        ST_forrange(0, nd->fn.sig.params.count)
                            ST_witness_rewrite_self(p->arena, nd->fn.sig.params.items[i].te,
                                                    gargs.items[0]);
                        ST_forrange(0, nd->fn.sig.rets.count)
                            ST_witness_rewrite_self(p->arena, nd->fn.sig.rets.items[i],
                                                    gargs.items[0]);
                    }
                }
                if (!ST_expect_sym(p, "}"))
                    return NULL;
                return ti;
            }
            p->pos = save_pos;
            p->n_errors = save_err;
        }
        ST_expr_t *e = ST_expr_new(p->arena, ST_EX_IDENT, t->line, t->col);
        e->name = t->text;
        return e;
    }

    if (ST_tok_is_symbol(t, ".")) {
        ST_token_t *next = ST_tok_at(p, p->pos + 1);
        if (ST_tok_is_symbol(next, "{")) {
            p->pos += 2;
            return ST_parse_struct_lit(p, (ST_string_t){0}, (ST_tyexprs_t){0}, t->line, t->col);
        }
        if (ST_tok_is_ident(next)) {
            p->pos += 2;
            ST_expr_t *base = ST_expr_new(p->arena, ST_EX_IDENT, t->line, t->col);
            base->name = ST_cstr_to_str(".");
            ST_expr_t *f = ST_expr_new(p->arena, ST_EX_FIELD, t->line, t->col);
            f->field.base = base;
            f->field.name = next->text;
            return f;
        }
    }

    if (ST_tok_is_symbol(t, "{")) {
        p->pos++;
        return ST_parse_struct_lit(p, (ST_string_t){0}, (ST_tyexprs_t){0}, t->line, t->col);
    }

    if (ST_tok_is_symbol(t, "(")) {
        ST_token_t *t1 = ST_tok_at(p, p->pos + 1);
        ST_token_t *t2 = ST_tok_at(p, p->pos + 2);
        ST_token_t *t3 = ST_tok_at(p, p->pos + 3);
        ST_token_t *t4 = ST_tok_at(p, p->pos + 4);
        if (t1 && t1->kind == ST_TIDENT && t2 && t2->kind == ST_TSYMBOL &&
            ST_is_fold_op(t2->text) && t3 && ST_tok_is_symbol(t3, "...") && t4 &&
            ST_tok_is_symbol(t4, ")")) {
            ST_expr_t *e = ST_expr_new(p->arena, ST_EX_PACK_FOLD, t->line, t->col);
            e->pack_fold.pack_name = t1->text;
            e->pack_fold.op = t2->text;
            p->pos += 5; // consume '(' IDENT OP '...' ')'
            return e;
        }

        p->pos++;
        u32 save = p->no_struct_lit;
        u32 save_bitor = p->no_bitor;
        p->no_struct_lit = 0;
        p->no_bitor = 0;
        ST_expr_t *e = ST_parse_expr(p);
        p->no_struct_lit = save;
        p->no_bitor = save_bitor;
        if (!e)
            return NULL;
        if (!ST_expect_sym(p, ")"))
            return NULL;
        return e;
    }

    if (ST_tok_is_symbol(t, "$") && ST_tok_is_ident(ST_tok_at(p, p->pos + 1))) {
        ST_token_t *nt = ST_tok_at(p, p->pos + 1);
        p->pos += 2;
        ST_expr_t *e = ST_expr_new(p->arena, ST_EX_IDENT, t->line, t->col);
        e->name = nt->text;
        e->is_generic_param = 1;
        return e;
    }

    ST_perr_tok(p, t, "unexpected '" ST_sv_fmt "'; expected an expression", ST_sv_args(t->text));
    return NULL;
}

static ST_expr_t *ST_parse_postfix(ST_parser_t *p) {
    ST_expr_t *e = ST_parse_primary(p);
    if (!e)
        return NULL;
    for (;;) {
        ST_token_t *t = ST_peek(p);
        if (ST_tok_is_symbol(t, ".")) {
            p->pos++;
            ST_string_t name = ST_expect_ident(p, "a field name after '.'");
            if (!name.len)
                return NULL;
            ST_expr_t *f = ST_expr_new(p->arena, ST_EX_FIELD, t->line, t->col);
            f->field.base = e;
            f->field.name = name;
            e = f;
        } else if (ST_tok_is_symbol(t, "(")) {
            p->pos++;
            ST_expr_t *c = ST_expr_new(p->arena, ST_EX_CALL, e->line, e->col);
            c->call.callee = e;
            u32 save = p->no_struct_lit;
            u32 save_bitor = p->no_bitor;
            p->no_struct_lit = 0;
            p->no_bitor = 0;
            b8 ok = ST_parse_call_args(p, &c->call.args);
            p->no_struct_lit = save;
            p->no_bitor = save_bitor;
            if (!ok)
                return NULL;
            e = c;
        } else if (ST_tok_is_symbol(t, "[")) {
            p->pos++;
            ST_expr_t *ix = ST_expr_new(p->arena, ST_EX_INDEX, t->line, t->col);
            ix->index.base = e;
            u32 save = p->no_struct_lit;
            u32 save_bitor = p->no_bitor;
            p->no_struct_lit = 0;
            p->no_bitor = 0;
            ST_expr_t *lo = NULL;
            if (!ST_at_symbol(p, ".."))
                lo = ST_parse_expr(p);
            if (!lo && !ST_at_symbol(p, "..")) {
                p->no_struct_lit = save;
                return NULL;
            }
            if (ST_at_symbol(p, "..")) {
                ST_token_t *dots = ST_peek(p);
                p->pos++;
                if (!lo) {
                    lo = ST_expr_new(p->arena, ST_EX_INT, dots->line, dots->col);
                    lo->ival = 0;
                }
                ST_expr_t *hi = NULL;
                if (ST_at_symbol(p, "]")) {
                    hi = ST_expr_new(p->arena, ST_EX_IDENT, dots->line, dots->col);
                    hi->name = ST_cstr_to_str("..");
                } else {
                    hi = ST_parse_expr(p);
                    if (!hi) {
                        p->no_struct_lit = save;
                        return NULL;
                    }
                }
                ST_expr_t *range = ST_expr_new(p->arena, ST_EX_BINARY, dots->line, dots->col);
                range->bin.op = ST_cstr_to_str("..");
                range->bin.l = lo;
                range->bin.r = hi;
                lo = range;
            }
            ix->index.index = lo;
            p->no_struct_lit = save;
            p->no_bitor = save_bitor;
            if (!ST_expect_sym(p, "]"))
                return NULL;
            e = ix;
        } else
            break;
    }
    return e;
}

static ST_expr_t *ST_parse_unary(ST_parser_t *p) {
    ST_token_t *t = ST_peek(p);
    const char *op = NULL;
    if (ST_tok_is_symbol(t, "-"))
        op = "-";
    else if (ST_tok_is_symbol(t, "!") || ST_tok_is_kw(t, ST_knot))
        op = "!";
    else if (ST_tok_is_symbol(t, "~"))
        op = "~";
    else if (ST_tok_is_symbol(t, "*"))
        op = "*";
    else if (ST_tok_is_symbol(t, "&"))
        op = "&";
    if (op) {
        p->pos++;
        ST_expr_t *e = ST_expr_new(p->arena, ST_EX_UNARY, t->line, t->col);
        e->unary.op = ST_cstr_to_str((char *)op);
        e->unary.operand = ST_parse_unary(p);
        return e->unary.operand ? e : NULL;
    }
    return ST_parse_postfix(p);
}

typedef struct {
    const char *ops[7];
} ST_prec_level_t;

static const ST_prec_level_t ST_prec[] = {
    {{"||", "or"}}, {{"&&", "and"}}, {{"==", "!="}}, {{"<=", ">=", "<", ">"}}, {{"|"}}, {{"^"}},
    {{"&"}},        {{"<<", ">>"}},  {{"+", "-"}},   {{"*", "/", "%"}},
};

#define ST_N_PREC ST_array_len(ST_prec)

static b8 ST_is_fold_op(ST_string_t s) {
    for (u32 lvl = 0; lvl < ST_N_PREC; lvl++) {
        for (u32 k = 0; ST_prec[lvl].ops[k]; k++) {
            const char *op = ST_prec[lvl].ops[k];
            if (op[0] >= 'a' && op[0] <= 'z')
                continue;
            if (ST_string_eq_cstr(s, op))
                return 1;
        }
    }
    return 0;
}

static const char *ST_match_binop(ST_parser_t *p, u32 level) {
    ST_token_t *t = ST_peek(p);
    if (!t)
        return NULL;
    for (u32 k = 0; ST_prec[level].ops[k]; k++) {
        const char *op = ST_prec[level].ops[k];
        b8 is_word = (op[0] >= 'a' && op[0] <= 'z');
        if (p->no_bitor && !is_word && op[0] == '|' && !op[1])
            continue; // the closing '|' of a capture list, not bitwise or
        if (is_word ? ST_tok_is_keyword(t, op) : ST_tok_is_symbol(t, op))
            return op[0] == 'o' && op[1] == 'r' ? "||" : is_word && op[0] == 'a' ? "&&" : op;
    }
    return NULL;
}

// @note: slices raw source text between two token boundaries -- token
// .text spans point directly into the (arena-owned) source buffer, so a
// span from 'from's start to 'to_excl's start is just pointer
// subtraction; 'to_excl' NULL means "to end of source". Trims trailing
// whitespace, since the end boundary lands at the start of whatever
// comes right after (a space, a newline, etc.), not at the span's last
// real character. Used to show the actual expression/type text in the
// '#as' deprecation warning instead of a generic placeholder.
static ST_string_t ST_span_between(ST_token_t *from, ST_token_t *to_excl, ST_string_t src) {
    if (!from || !from->text.data)
        return (ST_string_t){0};
    u8 *start = from->text.data;
    u8 *end = (to_excl && to_excl->text.data) ? to_excl->text.data : (src.data + src.len);
    if (end < start)
        return (ST_string_t){0};
    u32 len = (u32)(end - start);
    while (len > 0 && ST_iswhitespace((char)start[len - 1]))
        len--;
    return (ST_string_t){.data = start, .len = len};
}

// @note: 'cast(Type) expr' is prefix -- checked first, before ever calling
// ST_parse_unary, since 'cast' is a keyword ST_parse_primary doesn't
// otherwise handle. The postfix '#as' loop still runs afterward so the
// two forms compose, e.g. 'cast(u32) x #as u64'. '#as' itself is
// deprecated: every use warns (non-fatally) to prefer 'cast(Type) expr'.
static ST_expr_t *ST_parse_cast_expr(ST_parser_t *p) {
    ST_token_t *e_start = ST_peek(p);
    ST_expr_t *e;
    if (ST_at_kw(p, ST_kcast)) {
        ST_token_t *t = ST_peek(p);
        p->pos++;
        if (!ST_expect_sym(p, "("))
            return NULL;

        ST_tyexpr_t *to = ST_parse_type(p);
        if (!to)
            return NULL;

        if (!ST_expect_sym(p, ")"))
            return NULL;

        ST_expr_t *op = ST_parse_cast_expr(p);
        if (!op)
            return NULL;

        ST_expr_t *c = ST_expr_new(p->arena, ST_EX_CAST, t->line, t->col);
        c->cast.operand = op;
        c->cast.to = to;
        e = c;
    } else {
        e = ST_parse_unary(p);
        if (!e)
            return NULL;
    }

    while (ST_at_symbol(p, "#as")) {
        ST_token_t *t = ST_peek(p);
        ST_string_t warn_src = p->srcs ? ST_srcmap_get(p->srcs, t->file) : (ST_string_t){0};
        if (!warn_src.data)
            warn_src = p->src;
        ST_string_t operand_src = ST_span_between(e_start, t, warn_src);
        p->pos++;
        u32 type_start_pos = p->pos;
        ST_tyexpr_t *to = ST_parse_type(p);
        if (!to)
            return NULL;
        ST_string_t type_src =
            ST_span_between(ST_tok_at(p, type_start_pos), ST_peek(p), warn_src);
        if (operand_src.len && type_src.len)
            ST_pwarn_tok(p, t,
                        "'#as' is deprecated, use 'cast(" ST_sv_fmt ") " ST_sv_fmt "' instead",
                        ST_sv_args(type_src), ST_sv_args(operand_src));
        else
            ST_pwarn_tok(p, t, "'#as' is deprecated, use 'cast(Type) expr' instead");
        ST_expr_t *c = ST_expr_new(p->arena, ST_EX_CAST, t->line, t->col);
        c->cast.operand = e;
        c->cast.to = to;
        e = c;
    }

    return e;
}

static ST_expr_t *ST_parse_binary(ST_parser_t *p, u32 level) {
    if (level >= ST_N_PREC)
        return ST_parse_cast_expr(p);
    ST_expr_t *l = ST_parse_binary(p, level + 1);
    if (!l)
        return NULL;
    for (;;) {
        ST_token_t *t = ST_peek(p);
        const char *op = ST_match_binop(p, level);
        if (!op)
            break;
        p->pos++;
        ST_expr_t *r = ST_parse_binary(p, level + 1);
        if (!r)
            return NULL;
        ST_expr_t *b = ST_expr_new(p->arena, ST_EX_BINARY, t->line, t->col);
        b->bin.op = ST_cstr_to_str((char *)op);
        b->bin.l = l;
        b->bin.r = r;
        l = b;
    }
    return l;
}

#define ST_MAX_PARSE_DEPTH 512

static ST_expr_t *ST_parse_expr(ST_parser_t *p) {
    if (p->expr_depth >= ST_MAX_PARSE_DEPTH) {
        ST_token_t *t = ST_peek(p);
        ST_perr(p, t->line, t->col, "expression nested too deeply");
        return NULL;
    }
    p->expr_depth++;
    ST_expr_t *e = ST_parse_binary(p, 0);
    p->expr_depth--;
    return e;
}

static ST_expr_t *ST_parse_cond(ST_parser_t *p) {
    p->no_struct_lit++;
    ST_expr_t *e = ST_parse_expr(p);
    p->no_struct_lit--;
    return e;
}

static b8 ST_is_lvalue(ST_expr_t *e) {
    switch (e->kind) {
        case ST_EX_IDENT:
        case ST_EX_TRAIT_IMPL:
        case ST_EX_CODE_LOC:
        case ST_EX_FIELD:
        case ST_EX_INDEX:
            return 1;
        case ST_EX_UNARY:
            return ST_string_eq_cstr(e->unary.op, "*");
        case ST_EX_INT:
        case ST_EX_FLOAT:
        case ST_EX_STR:
        case ST_EX_CHAR:
        case ST_EX_BOOL:
        case ST_EX_NULL:
        case ST_EX_BINARY:
        case ST_EX_CALL:
        case ST_EX_CAST:
        case ST_EX_STRUCT_LIT:
        case ST_EX_ARRAY_NEW:
        case ST_EX_SIZEOF:
        case ST_EX_TYPEOF:
        case ST_EX_TYPEINFO:
        case ST_EX_KIND:
        case ST_EX_CSTR:
        case ST_EX_FIELDS:
        case ST_EX_COMP_ERROR:
        case ST_EX_ASM:
        case ST_EX_STR_FROM_RAW:
        case ST_EX_PACK_FOLD:
        case ST_EX_COUNT:
            return 0;
    }
    return 0;
}

static ST_stmt_t *ST_parse_if(ST_parser_t *p, b8 force_comptime);

static ST_stmt_t *ST_parse_if_else(ST_parser_t *p, ST_stmt_t *s, b8 is_comptime) {
    if (ST_at_kw(p, ST_kelse) || ST_at_symbol(p, "#else")) {
        ST_token_t *et = ST_peek(p);
        b8 else_is_comptime = ST_tok_is_symbol(et, "#else");
        if (is_comptime && !else_is_comptime) {
            ST_perr_tok(p, et,
                        "'#if' needs '#else', not plain 'else' "
                        "otherwise this arm looks comptime-pruned but isn't");
            return NULL;
        }
        if (!is_comptime && else_is_comptime) {
            ST_perr_tok(p, et, "'#else' needs a matching '#if', not plain 'if'");
            return NULL;
        }
        p->pos++;
        if (ST_at_kw(p, ST_kif)) {
            s->if_.else_stmt = ST_parse_if(p, is_comptime);
            if (!s->if_.else_stmt)
                return NULL;
        } else if (ST_at_then(p)) {
            p->pos++;
            ST_stmt_t *one = ST_parse_stmt(p);
            if (!one)
                return NULL;
            ST_stmt_t *blk = ST_stmt_new(p->arena, ST_ST_BLOCK, et->line, et->col);
            ST_da_append_arena(p->arena, &blk->block, one);
            s->if_.else_stmt = blk;
        } else {
            ST_stmt_t *blk = ST_stmt_new(p->arena, ST_ST_BLOCK, et->line, et->col);
            if (!ST_expect_sym(p, "{"))
                return NULL;
            if (!ST_parse_body(p, &blk->block))
                return NULL;
            if (!ST_expect_sym(p, "}"))
                return NULL;
            s->if_.else_stmt = blk;
        }
    }
    return s;
}

static ST_stmt_t *ST_parse_if(ST_parser_t *p, b8 force_comptime) {
    ST_token_t *t = ST_peek(p);
    b8 is_comptime = force_comptime || ST_tok_is_symbol(t, "#if");
    p->pos++;
    ST_expr_t *cond = ST_parse_cond(p);
    if (!cond)
        return NULL;

    if (ST_at_then(p)) {
        p->pos++;
        ST_stmt_t *one = ST_parse_stmt(p);
        if (!one)
            return NULL;
        ST_stmt_t *s = ST_stmt_new(p->arena, ST_ST_IF, t->line, t->col);
        s->if_.cond = cond;
        s->if_.is_comptime = is_comptime;
        ST_da_append_arena(p->arena, &s->if_.then_body, one);
        return ST_parse_if_else(p, s, is_comptime);
    }

    if (!ST_expect_sym(p, "{"))
        return NULL;

    u32 scan = p->pos;
    while (scan < p->n_tokens && ST_tok_is_symbol(&p->tokens[scan], ";"))
        scan++;
    ST_token_t *first = ST_tok_at(p, scan);
    if (ST_tok_is_kw(first, ST_kcase) || ST_tok_is_kw(first, ST_kdefault) ||
        ST_tok_is_symbol(first, "#case") || ST_tok_is_symbol(first, "#default")) {
        ST_stmt_t *s = ST_stmt_new(p->arena, ST_ST_SWITCH, t->line, t->col);
        s->switch_.cond = cond;
        s->switch_.is_comptime = is_comptime;
        while (!ST_at_symbol(p, "}") && p->pos < p->n_tokens) {
            if (ST_at_symbol(p, ";")) {
                p->pos++;
                continue;
            }
            ST_token_t *ct = ST_peek(p);
            b8 is_case = ST_tok_is_kw(ct, ST_kcase) || ST_tok_is_symbol(ct, "#case");
            b8 is_default = ST_tok_is_kw(ct, ST_kdefault) || ST_tok_is_symbol(ct, "#default");
            if (!is_case && !is_default) {
                ST_perr_tok(p, ct, "expected 'case' or 'default' inside a switch body");
                ST_sync_stmt(p);
                continue;
            }
            p->pos++;
            ST_case_t c = {.line = ct->line, .col = ct->col};
            if (is_case) {
                p->no_struct_lit++;
                ST_expr_t *v = ST_parse_expr(p);
                p->no_struct_lit--;
                if (!v)
                    return NULL;
                ST_da_append_arena(p->arena, &c.values, v);
            }
            if (ST_at_symbol(p, ":") || ST_at_then(p)) {
                p->pos++;
                ST_stmt_t *one = ST_parse_stmt(p);
                if (!one)
                    return NULL;
                ST_da_append_arena(p->arena, &c.body, one);
            } else {
                if (!ST_expect_sym(p, "{"))
                    return NULL;
                if (!ST_parse_body(p, &c.body))
                    return NULL;
                if (!ST_expect_sym(p, "}"))
                    return NULL;
            }
            ST_da_append_arena(p->arena, &s->switch_.cases, c);
        }
        if (!ST_expect_sym(p, "}"))
            return NULL;
        return s;
    }

    ST_stmt_t *s = ST_stmt_new(p->arena, ST_ST_IF, t->line, t->col);
    s->if_.cond = cond;
    s->if_.is_comptime = is_comptime;
    if (!ST_parse_body(p, &s->if_.then_body))
        return NULL;
    if (!ST_expect_sym(p, "}"))
        return NULL;
    return ST_parse_if_else(p, s, is_comptime);
}

static ST_stmt_t *ST_parse_for(ST_parser_t *p) {
    ST_token_t *t = ST_peek(p);
    b8 is_comptime = ST_tok_is_symbol(t, "#for");
    p->pos++;
    b8 deref_iter = 0;
    b8 ref_iter = 0;
    if (ST_at_symbol(p, "*")) {
        deref_iter = 1;
        p->pos++;
    } else if (ST_at_symbol(p, "&")) {
        ref_iter = 1;
        p->pos++;
    }
    ST_string_t iter = ST_expect_ident(p, "an iterator name after 'for'");
    if (!iter.len)
        return NULL;

    ST_string_t spec_iter = {0};
    if (ST_at_symbol(p, ",")) {
        p->pos++;
        if (ST_at_symbol(p, "&")) {
            ref_iter = 1;
            p->pos++;
        }
        spec_iter = ST_expect_ident(p, "a second iterator name after ','");
        if (!spec_iter.len)
            return NULL;
        ST_string_t tmp = iter;
        iter = spec_iter;
        spec_iter = tmp;
    }

    if (!ST_expect_sym(p, ":"))
        return NULL;

    p->no_struct_lit++;
    ST_expr_t *first = ST_parse_expr(p);
    p->no_struct_lit--;
    if (!first)
        return NULL;

    if (ST_at_symbol(p, "..") || ST_at_symbol(p, "..=")) {
        if (spec_iter.len) {
            ST_perr_here(p,
                         "a second iterator name ('" ST_sv_fmt "') only makes sense when "
                         "iterating a string, not a range",
                         ST_sv_args(spec_iter));
            return NULL;
        }
        if (deref_iter) {
            ST_perr_here(p, "'*' before the iterator name only makes sense when iterating a "
                            "slice/array of pointers, not a range");
            return NULL;
        }
        if (ref_iter) {
            ST_perr_here(p, "'&' before the iterator name only makes sense when iterating a "
                            "slice/array, not a range");
            return NULL;
        }
        b8 inclusive = ST_at_symbol(p, "..=");
        p->pos++;
        ST_stmt_t *s = ST_stmt_new(p->arena, ST_ST_FOR_RANGE, t->line, t->col);
        s->for_range.iter = iter;
        s->for_range.lo = first;
        s->for_range.inclusive = inclusive;
        s->for_range.is_comptime = is_comptime;
        p->no_struct_lit++;
        s->for_range.hi = ST_parse_expr(p);
        p->no_struct_lit--;
        if (!s->for_range.hi)
            return NULL;
        if (!ST_expect_sym(p, "{"))
            return NULL;
        if (!ST_parse_body(p, &s->for_range.body))
            return NULL;
        if (!ST_expect_sym(p, "}"))
            return NULL;
        return s;
    }

    ST_stmt_t *s = ST_stmt_new(p->arena, ST_ST_FOR_ARRAY, t->line, t->col);
    s->for_array.iter = iter;
    s->for_array.spec_iter = spec_iter;
    s->for_array.target = first;
    s->for_array.is_comptime = is_comptime;
    s->for_array.deref_iter = deref_iter;
    s->for_array.ref_iter = ref_iter;
    if (!ST_expect_sym(p, "{"))
        return NULL;
    if (!ST_parse_body(p, &s->for_array.body))
        return NULL;
    if (!ST_expect_sym(p, "}"))
        return NULL;
    return s;
}

static ST_stmt_t *ST_parse_decl_stmt(ST_parser_t *p, ST_token_t *name_tok) {
    // NOTE(segfault):  name := / name :: / name : T [= e]
    ST_stmt_t *s = ST_stmt_new(p->arena, ST_ST_DECL, name_tok->line, name_tok->col);
    s->decl.name = name_tok->text;
    p->pos++;

    if (ST_at_symbol(p, ":=") || ST_at_symbol(p, "::")) {
        s->decl.is_const = ST_at_symbol(p, "::");
        p->pos++;
        if (s->decl.is_const && ST_at_symbol(p, "#comptime")) {
            p->pos++;
            s->decl.is_comptime = 1;
        }
        s->decl.init = ST_parse_expr(p);
        if (!s->decl.init)
            return NULL;
        if (ST_at_kw(p, ST_kstatic)) {
            p->pos++;
            s->decl.is_static = 1;
        }
        if (!ST_expect_semi(p))
            return NULL;
        return s;
    }

    // NOTE(segfault): name : T ...
    p->pos++;
    s->decl.te = ST_parse_type(p);
    if (!s->decl.te)
        return NULL;
    if (!p->in_comptime_scope)
        ST_te_own_closure(s->decl.te);
    if (ST_at_symbol(p, ":")) {
        // 'x : T : expr;'
        p->pos++;
        s->decl.is_const = 1;
        if (ST_at_symbol(p, "#comptime")) {
            p->pos++;
            s->decl.is_comptime = 1;
        }
        s->decl.init = ST_parse_expr(p);
        if (!s->decl.init)
            return NULL;
        if (!ST_expect_semi(p))
            return NULL;
        return s;
    }
    if (ST_at_symbol(p, ":=")) {
        ST_perr_here(p, "variable '" ST_sv_fmt "' has an explict type; use = instead of :=",
                     ST_sv_args(s->decl.name));
        return NULL;
    }
    if (ST_at_symbol(p, "=") && !ST_tok_is_symbol(ST_peek2(p), "=")) {
        p->pos++;
        s->decl.init = ST_parse_expr(p);
        if (!s->decl.init)
            return NULL;
    }
    if (!ST_expect_semi(p))
        return NULL;
    return s;
}

static ST_stmt_t *ST_parse_multi(ST_parser_t *p) {
    ST_token_t *t = ST_peek(p);
    ST_stmt_t *s = ST_stmt_new(p->arena, ST_ST_MULTI_BIND, t->line, t->col);
    struct {
        ST_string_t *items;
        u32 count, capacity;
    } names = {0};
    for (;;) {
        ST_string_t n = ST_expect_ident(p, "a name");
        if (!n.len)
            return NULL;
        ST_da_append_arena(p->arena, &names, n);
        if (ST_at_symbol(p, ",")) {
            p->pos++;
            continue;
        }
        break;
    }
    s->multi.n_names = names.count;
    s->multi.names = names.items;

    if (ST_at_symbol(p, ":=") || ST_at_symbol(p, "::"))
        s->multi.declare = 1;
    else if (!ST_at_symbol(p, "=")) {
        ST_perr_here(p, "expected ':=' or '=' after name list");
        return NULL;
    }
    p->pos++;

    for (;;) {
        ST_expr_t *e = ST_parse_expr(p);
        if (!e)
            return NULL;
        ST_da_append_arena(p->arena, &s->multi.values, e);
        if (ST_at_symbol(p, ",")) {
            p->pos++;
            continue;
        }
        break;
    }
    if (!ST_expect_semi(p))
        return NULL;
    return s;
}

// @note: collects the raw token stream inside a '#asm { .. }' block
// (balanced on '{'/'}'), used by both the statement form (ST_parse_asm_stmt)
// and the expression form (ST_parse_primary's '#asm' branch). Leaves the
// parser positioned just past the closing '}'. Returns 0 on error.
static b8 ST_parse_asm_tokens(ST_parser_t *p, ST_token_t **out_toks, u32 *out_n) {
    if (!ST_expect_sym(p, "{"))
        return 0;

    struct {
        ST_token_t *items;
        u32 count, capacity;
    } toks = {0};

    i32 depth = 0;
    for (;;) {
        ST_token_t *cur = ST_peek(p);
        if (!cur) {
            ST_perr_here(p, "unterminated '#asm' block, expected '}'");
            return 0;
        }
        if (ST_tok_is_symbol(cur, "{"))
            depth++;
        else if (ST_tok_is_symbol(cur, "}")) {
            if (depth == 0)
                break;
            depth--;
        }
        ST_da_append_arena(p->arena, &toks, *cur);
        p->pos++;
    }
    if (!ST_expect_sym(p, "}"))
        return 0;

    *out_toks = toks.items;
    *out_n = toks.count;
    return 1;
}

static ST_stmt_t *ST_parse_asm_stmt(ST_parser_t *p) {
    ST_token_t *t = ST_peek(p);
    p->pos++;

    ST_stmt_t *s = ST_stmt_new(p->arena, ST_ST_ASM, t->line, t->col);
    if (!ST_parse_asm_tokens(p, &s->asm_.tokens, &s->asm_.n_tokens))
        return NULL;
    return s;
}

static ST_stmt_t *ST_parse_stmt(ST_parser_t *p) {
    ST_token_t *t = ST_peek(p);
    if (!t)
        return NULL;

    if (ST_tok_is_symbol(t, ";")) {
        p->pos++;
        return ST_parse_stmt(p);
    }

    if (ST_tok_is_symbol(t, "#asm"))
        return ST_parse_asm_stmt(p);

    if (ST_tok_is_symbol(t, "#comptime")) {
        p->pos++;
        ST_stmt_t *s = ST_stmt_new(p->arena, ST_ST_COMPTIME_BLOCK, t->line, t->col);
        if (!ST_expect_sym(p, "{"))
            return NULL;
        b8 save_in_comptime = p->in_comptime_scope;
        p->in_comptime_scope = 1;
        b8 body_ok = ST_parse_body(p, &s->block);
        p->in_comptime_scope = save_in_comptime;
        if (!body_ok)
            return NULL;
        if (!ST_expect_sym(p, "}"))
            return NULL;
        return s;
    }

    if (t->kind == ST_TSYMBOL && t->text.len > 1 && t->text.data[0] == '#' &&
        !ST_string_eq_cstr(t->text, "#as") && !ST_string_eq_cstr(t->text, "#if") &&
        !ST_string_eq_cstr(t->text, "#comp_error") && !ST_string_eq_cstr(t->text, "#for")) {
        ST_perr_tok(p, t, "'" ST_sv_fmt "' is not supported in storthc yet", ST_sv_args(t->text));
        return NULL;
    }

    if (ST_tok_is_kw(t, ST_kreturn)) {
        p->pos++;
        ST_stmt_t *s = ST_stmt_new(p->arena, ST_ST_RETURN, t->line, t->col);
        if (!ST_at_symbol(p, ";")) {
            for (;;) {
                ST_expr_t *e = ST_parse_expr(p);
                if (!e)
                    return NULL;
                ST_da_append_arena(p->arena, &s->ret.values, e);
                if (ST_at_symbol(p, ",")) {
                    p->pos++;
                    continue;
                }
                break;
            }
        }
        if (!ST_expect_semi(p))
            return NULL;
        return s;
    }

    if (ST_tok_is_kw(t, ST_kif) || ST_tok_is_symbol(t, "#if"))
        return ST_parse_if(p, 0);
    if (ST_tok_is_kw(t, ST_kfor) || ST_tok_is_symbol(t, "#for"))
        return ST_parse_for(p);

    if (ST_tok_is_kw(t, ST_kwhile)) {
        p->pos++;
        ST_token_t *maybe_ident = ST_peek(p);
        b8 has_assign =
            maybe_ident && maybe_ident->kind == ST_TIDENT && ST_tok_is_symbol(ST_peek2(p), ":=");

        b8 has_typed =
            maybe_ident && maybe_ident->kind == ST_TIDENT && ST_tok_is_symbol(ST_peek2(p), ":");

        if (has_assign || has_typed) {
            ST_string_t iter = maybe_ident->text;
            p->pos += 2;

            ST_tyexpr_t *iter_te = NULL;
            if (has_typed) {
                iter_te = ST_parse_type(p);
                if (!iter_te)
                    return NULL;
                if (!ST_expect_sym(p, "="))
                    return NULL;
            }

            p->no_struct_lit++;
            ST_expr_t *lo = ST_parse_expr(p);
            p->no_struct_lit--;
            if (!lo)
                return NULL;

            if (!ST_at_symbol(p, "..") && !ST_at_symbol(p, "..=")) {
                ST_perr_here(p, "expected '..' or '..=' after range start in 'while' iterator "
                                "binding");
                return NULL;
            }
            b8 inclusive = ST_at_symbol(p, "..=");
            p->pos++;
            ST_stmt_t *s = ST_stmt_new(p->arena, ST_ST_FOR_RANGE, t->line, t->col);
            s->for_range.iter = iter;
            s->for_range.iter_te = iter_te;
            s->for_range.lo = lo;
            s->for_range.inclusive = inclusive;

            p->no_struct_lit++;
            s->for_range.hi = ST_parse_expr(p);
            p->no_struct_lit--;
            if (!s->for_range.hi)
                return NULL;
            if (!ST_expect_sym(p, "{"))
                return NULL;
            if (!ST_parse_body(p, &s->for_range.body))
                return NULL;
            if (!ST_expect_sym(p, "}"))
                return NULL;
            return s;
        }

        p->no_struct_lit++;
        ST_expr_t *first = ST_parse_expr(p);
        p->no_struct_lit--;
        if (!first)
            return NULL;
        if (ST_at_symbol(p, "..") || ST_at_symbol(p, "..=")) {
            b8 inclusive = ST_at_symbol(p, "..=");
            p->pos++;
            ST_stmt_t *s = ST_stmt_new(p->arena, ST_ST_FOR_RANGE, t->line, t->col);
            static const ST_string_t ST_anon_range_iter = {(u8 *)"while_range", 12};
            s->for_range.iter = ST_anon_range_iter;
            s->for_range.lo = first;
            s->for_range.inclusive = inclusive;
            p->no_struct_lit++;
            s->for_range.hi = ST_parse_expr(p);
            p->no_struct_lit--;
            if (!s->for_range.hi)
                return NULL;
            if (!ST_expect_sym(p, "{"))
                return NULL;
            if (!ST_parse_body(p, &s->for_range.body))
                return NULL;
            if (!ST_expect_sym(p, "}"))
                return NULL;
            return s;
        }
        ST_stmt_t *s = ST_stmt_new(p->arena, ST_ST_WHILE, t->line, t->col);
        s->while_.cond = first;
        if (!s->while_.cond)
            return NULL;
        if (!ST_expect_sym(p, "{"))
            return NULL;
        if (!ST_parse_body(p, &s->while_.body))
            return NULL;
        if (!ST_expect_sym(p, "}"))
            return NULL;
        return s;
    }

    if (ST_tok_is_kw(t, ST_kdefer)) {
        p->pos++;
        ST_stmt_t *s = ST_stmt_new(p->arena, ST_ST_DEFER, t->line, t->col);
        if (ST_at_symbol(p, "{")) {
            ST_stmt_t *blk = ST_stmt_new(p->arena, ST_ST_BLOCK, t->line, t->col);
            p->pos++;
            if (!ST_parse_body(p, &blk->block))
                return NULL;
            if (!ST_expect_sym(p, "}"))
                return NULL;
            s->defer_stmt = blk;
        } else {
            s->defer_stmt = ST_parse_stmt(p);
            if (!s->defer_stmt)
                return NULL;
        }
        return s;
    }

    if (ST_tok_is_kw(t, ST_kbreak) || ST_tok_is_kw(t, ST_kcontinue)) {
        b8 is_break = ST_tok_is_kw(t, ST_kbreak);
        p->pos++;
        ST_stmt_t *s =
            ST_stmt_new(p->arena, is_break ? ST_ST_BREAK : ST_ST_CONTINUE, t->line, t->col);
        if (!ST_expect_semi(p))
            return NULL;
        return s;
    }

    if (ST_tok_is_kw(t, ST_klabel) || ST_tok_is_kw(t, ST_kgoto)) {
        b8 is_label = ST_tok_is_kw(t, ST_klabel);
        p->pos++;
        ST_stmt_t *s =
            ST_stmt_new(p->arena, is_label ? ST_ST_LABEL : ST_ST_GODOWN, t->line, t->col);
        s->label = ST_expect_ident(p, is_label ? "a label name" : "a label to jump to");
        if (!s->label.len)
            return NULL;
        if (is_label && ST_at_symbol(p, ":"))
            p->pos++;
        if (!ST_expect_semi(p))
            return NULL;
        return s;
    }

    if (ST_tok_is_symbol(t, "{")) {
        p->pos++;
        ST_stmt_t *s = ST_stmt_new(p->arena, ST_ST_BLOCK, t->line, t->col);
        if (!ST_parse_body(p, &s->block))
            return NULL;
        if (!ST_expect_sym(p, "}"))
            return NULL;
        return s;
    }

    if (ST_tok_is_ident(t)) {
        ST_token_t *t2 = ST_peek2(p);
        if (ST_tok_is_symbol(t2, ":=") || ST_tok_is_symbol(t2, "::") ||
            (ST_tok_is_symbol(t2, ":") && !ST_tok_is_symbol(ST_tok_at(p, p->pos + 2), "=")))
            return ST_parse_decl_stmt(p, t);

        if (ST_tok_is_symbol(t2, ",")) {
            u32 scan = p->pos;
            b8 is_multi = 0;
            while (scan < p->n_tokens) {
                if (!ST_tok_is_ident(ST_tok_at(p, scan)))
                    break;
                scan++;
                ST_token_t *sep = ST_tok_at(p, scan);
                if (ST_tok_is_symbol(sep, ",")) {
                    scan++;
                    continue;
                }
                if (ST_tok_is_symbol(sep, ":=") || ST_tok_is_symbol(sep, "::") ||
                    (ST_tok_is_symbol(sep, "=") && !ST_tok_is_symbol(ST_tok_at(p, scan + 1), "=")))
                    is_multi = 1;
                break;
            }
            if (is_multi)
                return ST_parse_multi(p);
        }
    }

    ST_expr_t *e = ST_parse_expr(p);
    if (!e)
        return NULL;

    ST_token_t *op = ST_peek(p);
    b8 plain = ST_tok_is_symbol(op, "=") && !ST_tok_is_symbol(ST_peek2(p), "=");
    if (plain || ST_tok_is_compound_assign(op)) {
        if (!ST_is_lvalue(e)) {
            ST_perr(p, e->line, e->col,
                    "left side of assignment is not assignable\n"
                    "assignable: a variable, a field chain, an index, or a "
                    "'*ptr' dereference");
            return NULL;
        }
        p->pos++;
        ST_stmt_t *s = ST_stmt_new(p->arena, ST_ST_ASSIGN, op->line, op->col);
        s->assign.lhs = e;
        s->assign.op = op->text;
        s->assign.rhs = ST_parse_expr(p);
        if (!s->assign.rhs)
            return NULL;
        if (!ST_expect_semi(p))
            return NULL;
        return s;
    }

    if (ST_tok_is_symbol(op, "++") || ST_tok_is_symbol(op, "--")) {
        if (!ST_is_lvalue(e)) {
            ST_perr_tok(p, op,
                        "left side of '" ST_sv_fmt "' is not assignable\n"
                        "assignable: a variable, a field chain, an index, or a "
                        "'*ptr' dereference",
                        ST_sv_args(op->text));
            return NULL;
        }
        b8 inc = ST_tok_is_symbol(op, "++");
        p->pos++;
        ST_stmt_t *s = ST_stmt_new(p->arena, ST_ST_ASSIGN, op->line, op->col);
        s->assign.lhs = e;
        s->assign.op = ST_cstr_to_str((char *)(inc ? "+=" : "-="));
        ST_expr_t *one = ST_expr_new(p->arena, ST_EX_INT, op->line, op->col);
        one->ival = 1;
        s->assign.rhs = one;
        if (!ST_expect_semi(p))
            return NULL;
        return s;
    }

    if (ST_at_symbol(p, "...")) {
        p->pos++;
        ST_stmt_t *s = ST_stmt_new(p->arena, ST_ST_PACK_EXPAND, e->line, e->col);
        s->expr = e;
        if (!ST_expect_semi(p))
            return NULL;
        return s;
    }

    ST_stmt_t *s = ST_stmt_new(p->arena, ST_ST_EXPR, e->line, e->col);
    s->expr = e;
    if (!ST_expect_semi(p))
        return NULL;
    return s;
}

static b8 ST_parse_body_inner(ST_parser_t *p, ST_stmts_t *out, u32 block_id);

static b8 ST_parse_body(ST_parser_t *p, ST_stmts_t *out) {
    u32 block_id = ++p->next_block_id;
    u32 save_block = p->cur_block_id;
    p->cur_block_id = block_id;
    b8 ok = ST_parse_body_inner(p, out, block_id);
    p->cur_block_id = save_block;
    return ok;
}

static b8 ST_parse_body_inner(ST_parser_t *p, ST_stmts_t *out, u32 block_id) {
    while (p->pos < p->n_tokens && !ST_at_symbol(p, "}")) {
        if (p->n_errors >= ST_PARSE_MAX_ERRORS)
             return 0;
        if (ST_tok_is_kw(ST_peek(p), ST_kfn) && !ST_tok_is_symbol(ST_peek2(p), "(")) {
	    ST_token_t *start_tok = ST_peek(p);
	    u32 hoist_at = p->nested_fns.count; // anything hoisted while parsing 'nd' goes after it
	    u32 lambdas_before = p->next_lambda_id;
	    ST_decl_t *nd = ST_parse_fn_decl(p, 0);
	    if (!nd) {
		ST_sync_stmt(p);
		continue;
	    }

	    nd->file = start_tok && start_tok->file.len ? start_tok->file : p->file;
	    nd->fn.decl_block_id = block_id;
	    if (nd->fn.caps.count)
	        p->next_lambda_id++; // behaves like a lambda: see the reordering below
	    if (p->in_comptime_scope)
	        nd->fn.sig.is_comptime = 1; // only ever callable from a #comptime scope
	                                   // (see ST_lower_program's existing skip for it)
	    // Insert 'nd' ahead of the lambdas written inside its body: a lambda that captures
	    // is rewritten while its enclosing function is checked, so that must come first.
	    ST_da_append_arena(p->arena, &p->nested_fns, nd);
	    if (p->next_lambda_id != lambdas_before)
	    for (u32 k = p->nested_fns.count - 1; k > hoist_at; k--) {
	        ST_decl_t *tmp = p->nested_fns.items[k];
	        p->nested_fns.items[k] = p->nested_fns.items[k - 1];
	        p->nested_fns.items[k - 1] = tmp;
	    }

	    if (nd->fn.caps.count) {
	        // 'fn f(..) |x| { .. }' is sugar for 'f := fn(..) |x| { .. };': 'f' is a local
	        // holding the closure, not a function other code can name.
	        nd->fn.is_lambda = 1;
	        nd->fn.decl_block_id = block_id;
	        ST_stmt_t *bind = ST_stmt_new(p->arena, ST_ST_DECL, start_tok->line, start_tok->col);
	        bind->decl.name = nd->display_name.len ? nd->display_name : nd->name;
	        bind->decl.init = ST_expr_new(p->arena, ST_EX_IDENT, start_tok->line, start_tok->col);
	        bind->decl.init->name = nd->name;
	        nd->display_name = (ST_string_t){0};
	        ST_da_append_arena(p->arena, out, bind);
	        continue;
	    }

	    // Leave a marker exactly where 'fn' was written so semantic analysis
	    // can scope its visibility to this block instead of the whole
	    // enclosing function (see ST_ST_NESTED_FN in ST_check_stmt).
	    ST_stmt_t *marker =
	        ST_stmt_new(p->arena, ST_ST_NESTED_FN, start_tok->line, start_tok->col);
	    marker->nested_fn = nd;
	    ST_da_append_arena(p->arena, out, marker);
	    continue;
	}

        ST_stmt_t *s = ST_parse_stmt(p);
        if (!s) {
            ST_sync_stmt(p);
            continue;
        }
        ST_da_append_arena(p->arena, out, s);
    }
    return 1;
}

static ST_string_t ST_mangle_nested_fn(ST_arena_t *a, ST_string_t parent, ST_string_t name) {
    u32 total = parent.len + 1 + name.len;
    u8 *buf = ST_arena_push(a, total);
    memcpy(buf, parent.data, parent.len);
    buf[parent.len] = '$';
    memcpy(buf + parent.len + 1, name.data, name.len);
    return (ST_string_t){.data = buf, .len = total};
}

// '|x, &y|': variables of the enclosing function a lambda or nested fn uses. '&y' captures by
// reference, so the body can modify the original.
static b8 ST_parse_capture_list(ST_parser_t *p, ST_captures_t *out) {
    ST_token_t *open = ST_peek(p);
    p->pos++; // '|'
    while (!ST_at_symbol(p, "|")) {
        if (p->pos >= p->n_tokens) {
            ST_perr(p, open->line, open->col, "the capture list is never closed with '|'");
            return 0;
        }
        ST_capture_t c = {0};
        if (ST_at_symbol(p, "&")) {
            c.by_ref = 1;
            p->pos++;
        }
        ST_token_t *nt = ST_peek(p);
        c.line = nt ? nt->line : open->line;
        c.col = nt ? nt->col : open->col;
        c.name = ST_expect_ident(p, "a variable name in the capture list");
        if (!c.name.len)
            return 0;
        // 'name: type = value', 'name := value' or 'name = value': a capture that is not an existing
        // variable but a value written right here, copied into the closure like a by-value capture.
        b8 has_ty = ST_at_symbol(p, ":");
        if (has_ty || ST_at_symbol(p, ":=") || ST_at_symbol(p, "=")) {
            if (c.by_ref) {
                ST_perr(p, c.line, c.col,
                        "'&" ST_sv_fmt "' can't be given a value\n"
                        "a by reference capture points at an existing variable; drop the '&' "
                        "to capture a value written here",
                        ST_sv_args(c.name));
                return 0;
            }
            p->pos++;
            c.is_init = 1;
            if (has_ty) {
                c.te = ST_parse_type(p);
                if (!c.te)
                    return 0;
                if (!ST_expect_sym(p, "="))
                    return 0;
            }
            u32 save_bitor = p->no_bitor;
            p->no_bitor = 1;
            c.src = ST_parse_expr(p);
            p->no_bitor = save_bitor;
            if (!c.src)
                return 0;
            ST_forrange(0, out->count) {
                if (ST_string_eq(out->items[i].name, c.name)) {
                    ST_perr(p, c.line, c.col, "'" ST_sv_fmt "' is already in the capture list",
                            ST_sv_args(c.name));
                    return 0;
                }
            }
            ST_da_append_arena(p->arena, out, c);
            if (ST_at_symbol(p, ","))
                p->pos++;
            else if (!ST_at_symbol(p, "|")) {
                ST_perr_here(p, "expected ',' or '|' in the capture list");
                return 0;
            }
            continue;
        }
        ST_forrange(0, out->count) {
            if (ST_string_eq(out->items[i].name, c.name)) {
                ST_perr(p, c.line, c.col, "'" ST_sv_fmt "' is already in the capture list",
                        ST_sv_args(c.name));
                return 0;
            }
        }
        c.src = ST_expr_new(p->arena, ST_EX_IDENT, c.line, c.col);
        c.src->name = c.name;
        ST_da_append_arena(p->arena, out, c);
        if (ST_at_symbol(p, ","))
            p->pos++;
        else if (!ST_at_symbol(p, "|")) {
            ST_perr_here(p, "expected ',' or '|' in the capture list");
            return 0;
        }
    }
    p->pos++; // closing '|'
    if (!out->count) {
        ST_perr(p, open->line, open->col,
                "empty capture list\nlist the variables to capture, e.g. '|x, &y|', or drop the '| |'");
        return 0;
    }
    return 1;
}

// Anonymous function: hoisted to a top-level fn; the expression becomes a reference to it.
// A lambda with a capture list, 'fn(..) |x, &y| { .. }', is turned into a closure later by
// semantic analysis (see ST_lambda_analyze), the first pass that knows the types of the
// captured variables.
static ST_expr_t *ST_parse_lambda(ST_parser_t *p) {
    ST_token_t *ft = ST_peek(p);
    p->pos++; // 'fn'

    ST_decl_t *d = ST_decl_new(p->arena, ST_DE_FN, ft->line, ft->col);
    ST_string_t parent = p->fn_name_stack.count
                             ? p->fn_name_stack.items[p->fn_name_stack.count - 1]
                             : (ST_string_t){0};
    d->name = ST_mangle_lambda_name(p->arena, parent, ++p->next_lambda_id);
    d->file = ft->file.len ? ft->file : p->file;
    d->fn.is_lambda = 1;
    // Same block as the code that wrote it, so sibling nested fns of that block are
    // callable by bare name from inside the lambda.
    d->fn.decl_block_id = p->cur_block_id;

    u32 type_params_save = p->type_params.count;
    if (!ST_parse_fn_sig(p, &d->fn.sig, 0)) {
        p->type_params.count = type_params_save;
        return NULL;
    }
    ST_forrange(0, d->fn.sig.params.count) {
        ST_param_t *pm = &d->fn.sig.params.items[i];
        ST_collect_generic_te(p, pm->te, &d->fn.sig.generics);
        if (pm->def) {
            ST_perr(p, pm->line, pm->col,
                    "lambda parameter '" ST_sv_fmt "' can't have a default value\n"
                    "a lambda is called through a function pointer, which has no defaults",
                    ST_sv_args(pm->name));
            p->type_params.count = type_params_save;
            return NULL;
        }
    }
    ST_forrange(0, d->fn.sig.rets.count)
        ST_collect_generic_te(p, d->fn.sig.rets.items[i], &d->fn.sig.generics);
    // A lambda may use the generic parameters of the function it is written in ($T of the
    // enclosing fn is a concrete type by the time the body is instantiated); only generics
    // introduced by the lambda itself are rejected. The list stays on the lambda so it is
    // treated as a template until the enclosing function is instantiated.
    u32 own_generics = 0;
    ST_forrange(0, d->fn.sig.generics.count) {
        b8 outer = 0;
        for (u32 g = 0; g < p->outer_generics.count; g++)
            if (ST_string_eq(p->outer_generics.items[g], d->fn.sig.generics.items[i]))
                outer = 1;
        if (!outer)
            own_generics++;
    }
    if (own_generics) {
        ST_perr(p, ft->line, ft->col,
                "a lambda can't be generic\n"
                "give its parameters and return type concrete types");
        p->type_params.count = type_params_save;
        return NULL;
    }
    if (ST_at_symbol(p, "|") && !ST_parse_capture_list(p, &d->fn.caps)) {
        p->type_params.count = type_params_save;
        return NULL;
    }
    if (!ST_expect_sym(p, "{")) {
        p->type_params.count = type_params_save;
        return NULL;
    }
    if (p->in_comptime_scope)
        d->fn.sig.is_comptime = 1;

    // Hoist before parsing the body (pre-order), so a lambda written inside this one is
    // checked after it and can capture this lambda's own captured variables.
    ST_da_append_arena(p->arena, &p->nested_fns, d);

    u32 save_no_struct_lit = p->no_struct_lit;
    u32 save_no_bitor = p->no_bitor;
    p->no_struct_lit = 0;
    p->no_bitor = 0;
    ST_da_append_arena(p->arena, &p->fn_name_stack, d->name);
    b8 body_ok = ST_parse_body(p, &d->fn.body);
    p->fn_name_stack.count--;
    p->no_struct_lit = save_no_struct_lit;
    p->no_bitor = save_no_bitor;
    p->type_params.count = type_params_save;
    if (!body_ok)
        return NULL;
    if (!ST_expect_sym(p, "}"))
        return NULL;

    ST_expr_t *e = ST_expr_new(p->arena, ST_EX_IDENT, ft->line, ft->col);
    e->name = d->name;
    return e;
}

static ST_decl_t *ST_parse_method_decl(ST_parser_t *p, b8 is_pub) {
    ST_token_t *t = ST_peek(p);
    p->pos++;
    ST_token_t *nt = ST_peek(p);
    ST_decl_t *d = ST_decl_new(p->arena, ST_DE_FN, nt ? nt->line : t->line, nt ? nt->col : t->col);
    d->is_pub = is_pub;
    d->name = ST_expect_ident(p, "a function name");
    if (!ST_expect_sym(p, "{"))
        return NULL;
    return d;
}

static void ST_register_type_param(ST_parser_t *p, ST_fn_sig_t *sig) {
    if (!sig->params.count)
        return;
    ST_param_t *pm = &sig->params.items[sig->params.count - 1];
    if (!pm->te || pm->te->kind != ST_TE_NAME || pm->te->is_generic_param ||
        pm->te->module_alias.len || !ST_string_eq_cstr(pm->te->name, "Type_Info"))
        return;
    pm->is_type_param = 1;
    ST_da_append_arena(p->arena, &p->type_params, pm->name);
    b8 have = 0;
    for (u32 g = 0; g < sig->generics.count; g++)
        if (ST_string_eq(sig->generics.items[g], pm->name))
            have = 1;
    if (!have)
        ST_da_append_arena(p->arena, &sig->generics, pm->name);
}

// A parameter written 'f: fn(x: i32) -> i32' accepts a closure too: it is read as the borrowing closure type
// 'closure&(x: i32) -> i32', which already takes a plain function, a lambda and any closure (captures by value
// or by reference), and is called the same way. Left alone, because the closure type can't express them or
// because the signature has to stay a thin function pointer:
//  - generic signatures and '#comptime' functions (a trait method, witness or '$T' callback keeps its exact type),
//    except a method of a plain 'impl Type { .. }' block whose callback only uses the type's own generics
//  - methods inside a trait implementation, which must match the trait's declaration
//  - variadic, noreturn and multi-value 'fn' types, and '::' constant parameters
static void ST_fn_params_accept_closures(ST_parser_t *p, ST_decl_t *d, ST_strings_t *impl_generics) {
    if (p->trait_impl_depth || p->in_comptime_scope || d->fn.sig.is_comptime)
        return;
    ST_forrange(0, d->fn.sig.params.count) {
        ST_param_t *pm = &d->fn.sig.params.items[i];
        ST_tyexpr_t *te = pm->te;
        if (!te || te->kind != ST_TE_FN || te->fn_is_closure || pm->is_const || pm->is_pack)
            continue;
        if (te->fn_is_variadic || te->fn_is_noreturn || te->fn_rets.count > 1)
            continue;
        ST_strings_t found = {0};
        ST_collect_generic_te(p, te, &found);
        // A method in a plain 'impl Type { .. }' block may use the type's own generics ('f: fn(x: $T) -> $T'):
        // they are fixed by the receiver, so the callback can still take a closure. Any other generic stays exact.
        b8 only_impl_generics = impl_generics != NULL;
        ST_forrange(0, found.count) {
            b8 ok = 0;
            if (impl_generics)
                for (u32 g = 0; g < impl_generics->count; g++)
                    if (ST_string_eq(found.items[i], impl_generics->items[g]))
                        ok = 1;
            if (!ok)
                only_impl_generics = 0;
        }
        if (found.count && !only_impl_generics)
            continue;
        te->fn_is_closure = 1;
        te->fn_closure_ref = 1;
    }
}

static void ST_fn_rets_own_closures(ST_parser_t *p, ST_decl_t *d) {
    if (p->trait_impl_depth || p->in_comptime_scope || d->fn.sig.is_comptime)
        return;
    ST_forrange(0, d->fn.sig.rets.count) ST_te_own_closure(d->fn.sig.rets.items[i]);
}

static ST_decl_t *ST_parse_fn_decl(ST_parser_t *p, b8 is_pub) {
    ST_token_t *t = ST_peek(p);
    p->pos++;
    ST_token_t *nt = ST_peek(p);
    ST_decl_t *d = ST_decl_new(p->arena, ST_DE_FN, nt ? nt->line : t->line, nt ? nt->col : t->col);
    d->is_pub = is_pub;
    b8 is_operator = 0;
    ST_string_t operator_text = {0};
    {
        // 'fn operator +(a: V, b: V) -> V' / 'fn operator !(self: V) -> bool' / 'fn operator [](..)'
        ST_token_t *ot = ST_peek(p);
        ST_token_t *sym = ST_peek2(p);
        if (ot && sym && ST_tok_is_ident(ot) && ST_string_eq_cstr(ot->text, "operator") &&
            !ST_tok_is_symbol(sym, "(")) {
            static const char *ops[] = {"+", "-", "*", "/", "%", "&", "|", "^", "<<", ">>", "==", "!=",
                                        "<", "<=", ">", ">=", "!", "~", "["};
            for (u32 k = 0; k < sizeof(ops) / sizeof(ops[0]); k++) {
                if (!ST_tok_is_symbol(sym, ops[k]))
                    continue;
                p->pos += 2;
                operator_text = ST_cstr_to_str((char *)ops[k]);
                if (ST_string_eq_cstr(operator_text, "[")) {
                    if (!ST_expect_sym(p, "]"))
                        return NULL;
                    operator_text = ST_cstr_to_str((char *)"[]");
                }
                is_operator = 1;
                d->name = ST_cstr_to_str((char *)"operator");
                break;
            }
            if (!is_operator) {
                ST_perr(p, sym->line, sym->col, "'%.*s' is not an operator that can be overloaded",
                        (int)sym->text.len, sym->text.data);
                return NULL;
            }
        }
    }
    if (!is_operator)
        d->name = ST_expect_ident(p, "a function name");
    if (!ST_parse_generic_list(p, &d->fn.sig.generics))
        return NULL;
    if (!d->name.len)
        return NULL;
    if (p->fn_name_stack.count) {
        ST_string_t parent = p->fn_name_stack.items[p->fn_name_stack.count - 1];
        d->display_name = d->name;
        d->name = ST_mangle_nested_fn(p->arena, parent, d->display_name);
    }
    u32 type_params_save = p->type_params.count;
    if (!ST_parse_fn_sig(p, &d->fn.sig, 0)) {
        p->type_params.count = type_params_save;
        return NULL;
    }
    if (is_operator) {
        const char *nm = ST_operator_name(operator_text, d->fn.sig.params.count);
        if (!nm) {
            ST_perr(p, d->line, d->col, "this operator can't be overloaded");
            return NULL;
        }
        d->name = ST_cstr_to_str((char *)nm);
    }
    ST_forrange(0, d->fn.sig.params.count)
        ST_collect_generic_te(p, d->fn.sig.params.items[i].te, &d->fn.sig.generics);
    ST_forrange(0, d->fn.sig.rets.count)
        ST_collect_generic_te(p, d->fn.sig.rets.items[i], &d->fn.sig.generics);
    ST_fn_params_accept_closures(p, d, NULL);
    ST_fn_rets_own_closures(p, d);
    if (ST_at_symbol(p, ";")) {
        p->pos++;
        d->fn.is_prototype = 1;
        p->type_params.count = type_params_save;
        return d;
    }
    if (ST_at_symbol(p, "|")) {
        ST_token_t *bar = ST_peek(p);
        if (!ST_parse_capture_list(p, &d->fn.caps)) {
            p->type_params.count = type_params_save;
            return NULL;
        }
        if (!p->fn_name_stack.count) {
            ST_perr(p, bar->line, bar->col,
                    "only a function written inside another function can have a capture list");
            p->type_params.count = type_params_save;
            return NULL;
        }
    }
    if (!ST_expect_sym(p, "{"))
        return NULL;
    ST_da_append_arena(p->arena, &p->fn_name_stack, d->name);
    u32 outer_save = p->outer_generics.count;
    ST_forrange(0, d->fn.sig.generics.count)
        ST_da_append_arena(p->arena, &p->outer_generics, d->fn.sig.generics.items[i]);
    b8 body_ok = ST_parse_body(p, &d->fn.body);
    p->outer_generics.count = outer_save;
    p->fn_name_stack.count--;
    p->type_params.count = type_params_save;
    if (!body_ok)
        return NULL;
    if (!ST_expect_sym(p, "}"))
        return NULL;
    return d;
}

static ST_decl_t *ST_parse_struct_decl(ST_parser_t *p, ST_string_t name, u32 line, u32 col);

static b8 ST_parse_generic_list(ST_parser_t *p, ST_strings_t *out) {
    if (!(ST_at_symbol(p, "(") && ST_tok_is_symbol(ST_tok_at(p, p->pos + 1), "$")))
        return 1;
    p->pos++;
    while (!ST_at_symbol(p, ")") && p->pos < p->n_tokens) {
        if (ST_at_symbol(p, ",")) {
            p->pos++;
            continue;
        }
        if (!ST_expect_sym(p, "$"))
            return 0;
        ST_string_t gname = ST_expect_ident(p, "a generic paramter after '$'");
        if (!gname.len)
            return 0;
        ST_da_append_arena(p->arena, out, gname);
    }
    return ST_expect_sym(p, ")");
}

static b8 ST_parse_struct_fields(ST_parser_t *p, ST_field_specs_t *out, b8 own_fn) {
    while (!ST_at_symbol(p, "}") && p->pos < p->n_tokens) {
        if (ST_at_symbol(p, ";")) {
            p->pos++;
            continue;
        }
        ST_token_t *ft = ST_peek(p);
        ST_field_spec_t f = {.line = ft->line, .col = ft->col};
        f.name = ST_expect_ident(p, "a field name");
        if (!f.name.len)
            return 0;
        if (!ST_expect_sym(p, ":"))
            return 0;
        if (ST_at_kw(p, ST_kstruct)) {
            ST_token_t *st = ST_peek(p);
            p->pos++;
            f.anon = ST_parse_struct_decl(p, (ST_string_t){0}, st->line, st->col);
            if (!f.anon)
                return 0;
        } else {
            f.te = ST_parse_type(p);
            if (!f.te)
                return 0;
            if (own_fn)
                ST_te_own_closure(f.te);
            if (!ST_expect_semi(p))
                return 0;
        }
        ST_da_append_arena(p->arena, out, f);
    }
    return 1;
}

static void ST_collect_generic_te(ST_parser_t *p, ST_tyexpr_t *te, ST_strings_t *out) {
    if (!te)
        return;
    if (te->kind == ST_TE_NAME) {
        if (!te->is_generic_param)
            return;
        b8 present = 0;
        ST_forrange(0, out->count) if (ST_string_eq(out->items[i], te->name)) present = 1;
        if (!present)
            ST_da_append_arena(p->arena, out, te->name);
        ST_forrange(0, te->row_fields.count)
            ST_collect_generic_te(p, te->row_fields.items[i].te, out);
        return;
    }
    if (te->kind == ST_TE_GENERIC_INST && te->is_generic_param) {
        b8 present = 0;
        ST_forrange(0, out->count) if (ST_string_eq(out->items[i], te->name)) present = 1;
        if (!present)
            ST_da_append_arena(p->arena, out, te->name);
    }
    ST_collect_generic_te(p, te->inner, out);
    ST_forrange(0,te->fn_params.count) ST_collect_generic_te(p, te->fn_params.items[i], out);
    ST_forrange(0,te->fn_rets.count) ST_collect_generic_te(p, te->fn_rets.items[i], out);
    ST_forrange(0,te->generic_args.count)
        ST_collect_generic_te(p, te->generic_args.items[i], out);
}

static void ST_collect_generic_fields(ST_parser_t *p, ST_field_specs_t *fields,
                                      ST_strings_t *out) {
    ST_forrange(0, fields->count) {
        ST_field_spec_t *f = &fields->items[i];
        ST_collect_generic_te(p, f->te, out);
        if (f->anon && f->anon->kind == ST_DE_STRUCT)
            ST_collect_generic_fields(p, &f->anon->struct_.fields, out);
    }
}

static ST_decl_t *ST_parse_struct_decl(ST_parser_t *p, ST_string_t name, u32 line, u32 col) {
    ST_decl_t *d = ST_decl_new(p->arena, ST_DE_STRUCT, line, col);
    d->name = name;
    if (!ST_parse_generic_list(p, &d->struct_.generics))
        return NULL;
    for (;;) {
        if (ST_at_symbol(p, "#pad")) {
            d->struct_.packing = ST_PACK_C;
            p->pos++;
        } else if (ST_at_symbol(p, "#pack")) {
            d->struct_.packing = ST_PACK_PACKED;
            p->pos++;
        } else if (ST_at_symbol(p, "#union")) {
            d->struct_.is_union = 1;
            p->pos++;
        } else {
            break;
        }
    }
    if (!ST_expect_sym(p, "{"))
        return NULL;
    b8 own_fn = d->struct_.packing == ST_PACK_DEFAULT && !d->struct_.is_union &&
                !p->in_comptime_scope && !p->trait_impl_depth;
    if (!ST_parse_struct_fields(p, &d->struct_.fields, own_fn))
        return NULL;
    if (!ST_expect_sym(p, "}"))
        return NULL;
    ST_collect_generic_fields(p, &d->struct_.fields, &d->struct_.generics);
    return d;
}

static ST_decl_t *ST_parse_enum_decl(ST_parser_t *p, b8 is_flag, u32 line, u32 col) {
    ST_decl_t *d = ST_decl_new(p->arena, ST_DE_ENUM, line, col);
    d->enum_.is_flag = is_flag;
    d->name = ST_expect_ident(p, "an enum name");
    if (!d->name.len)
        return NULL;
    if (ST_at_symbol(p, ":") && !ST_tok_is_symbol(ST_peek2(p), "{")) {
        p->pos++;
        d->enum_.ty = ST_parse_type(p);
        if (!d->enum_.ty)
            return NULL;
    }
    if (!ST_expect_sym(p, "{"))
        return NULL;
    while (!ST_at_symbol(p, "}") && p->pos < p->n_tokens) {
        if (ST_at_symbol(p, ",") || ST_at_symbol(p, ";")) {
            p->pos++;
            continue;
        }
        ST_token_t *vt = ST_peek(p);
        ST_variant_spec_t v = {.line = vt->line, .col = vt->col};
        v.name = ST_expect_ident(p, "a variant name");
        if (!v.name.len)
            return NULL;
        if (ST_at_symbol(p, "=")) {
            ST_perr_here(p,
                        "enum variants use ':=' for an explicit value, not '=' "
                        "(e.g. '" ST_sv_fmt " := value;')",
                        ST_sv_args(v.name));
            return NULL;
        }
        if (ST_at_symbol(p, ":=")) {
            p->pos++;
            v.value = ST_parse_expr(p);
            if (!v.value)
                return NULL;
        }
        ST_da_append_arena(p->arena, &d->enum_.variants, v);
    }
    if (!ST_expect_sym(p, "}"))
        return NULL;
    return d;
}

static ST_decl_t *ST_parse_tag_union_decl(ST_parser_t *p, u32 line, u32 col) {
    ST_decl_t *d = ST_decl_new(p->arena, ST_DE_TAG_UNION, line, col);
    char what[48];
    snprintf(what, sizeof(what), "a %s name", ST_keyword_names[ST_kunion]);
    d->name = ST_expect_ident(p, what);
    if (!d->name.len)
        return NULL;
    if (!ST_parse_generic_list(p, &d->tag_union.generics))
        return NULL;
    if (!ST_expect_sym(p, "{"))
        return NULL;
    while (!ST_at_symbol(p, "}") && p->pos < p->n_tokens) {
        if (ST_at_symbol(p, ",") || ST_at_symbol(p, ";")) {
            p->pos++;
            continue;
        }
        ST_token_t *vt = ST_peek(p);
        ST_variant_spec_t v = {.line = vt->line, .col = vt->col};
        v.name = ST_expect_ident(p, "a variant name");
        if (!v.name.len)
            return NULL;
        if (ST_at_symbol(p, ":")) {
            ST_perr_here(p, "write a variant payload as 'Variant(Type)', not 'Variant: Type'");
            return NULL;
        } else if (ST_at_symbol(p, "(")) {
            p->pos++;
            v.payload = ST_parse_type(p);
            if (!v.payload || !ST_expect_sym(p, ")"))
                return NULL;
        }
        ST_da_append_arena(p->arena, &d->tag_union.variants, v);
    }
    if (!ST_expect_sym(p, "}"))
        return NULL;
    ST_forrange(0, d->tag_union.variants.count)
        ST_collect_generic_te(p, d->tag_union.variants.items[i].payload, &d->tag_union.generics);
    return d;
}

static b8 ST_parse_impl_block(ST_parser_t *p) {
    ST_token_t *head = ST_peek(p);
    ST_string_t type_name = ST_expect_ident(p, "a type name after 'impl'");
    if (!type_name.len)
        return 0;
    ST_strings_t generics = {0};
    if (!ST_parse_generic_list(p, &generics))
        return 0;
    if (!ST_expect_sym(p, "{"))
        return 0;
    while (!ST_at_symbol(p, "}") && p->pos < p->n_tokens) {
        if (ST_parse_scope_directive(p))
            continue;
        if (ST_at_kw(p, ST_kpub)) {
            ST_perr_here(p, "'pub' was removed: methods are public by default write '#scope_file' before the private ones");
            return 0;
        }
        b8 is_pub = !p->scope_file;
        if (!ST_at_kw(p, ST_kfn)) {
            ST_perr_here(p, "expected 'fn' inside an impl block");
            return 0;
        }
        ST_decl_t *d = ST_parse_fn_decl(p, is_pub);
        if (!d)
            return 0;
        ST_impl_method_t m = {.fn = d,
                              .type_name = type_name,
                              .generics = generics,
                              .explicit_generics = generics.count > 0,
                              .head = head};
        ST_da_append_arena(p->arena, &p->impl_methods, m);
    }
    return ST_expect_sym(p, "}");
}

static b8 ST_parse_scope_directive(ST_parser_t *p) {
    ST_token_t *t = ST_peek(p);
    if (!t || t->kind != ST_TSYMBOL)
        return 0;
    if (ST_string_eq_cstr(t->text, "#scope_file")) {
        p->scope_file = 1;
    } else if (ST_string_eq_cstr(t->text, "#scope_export")) {
        p->scope_file = 0;
    } else if (ST_string_eq_cstr(t->text, "#scope_push")) {
        if (p->scope_depth < 16)
            p->scope_stack[p->scope_depth] = p->scope_file;
        p->scope_depth++;
        p->scope_file = 0;
    } else if (ST_string_eq_cstr(t->text, "#scope_pop")) {
        if (p->scope_depth > 0) {
            p->scope_depth--;
            if (p->scope_depth < 16)
                p->scope_file = p->scope_stack[p->scope_depth];
        }
    } else {
        return 0;
    }

    p->pos++;
    if (ST_at_symbol(p, ";"))
        p->pos++;
    return 1;
}

static void ST_impl_rewrite_te(ST_parser_t *p, ST_tyexpr_t *te, ST_string_t type_name,
                               ST_strings_t *generics) {
    if (!te)
        return;
    if (te->kind == ST_TE_NAME && !te->is_generic_param && !te->module_alias.len &&
        (ST_string_eq(te->name, type_name) || ST_string_eq_cstr(te->name, "Self"))) {
        te->name = type_name;
        if (!generics->count)
            return;
        te->kind = ST_TE_GENERIC_INST;
        te->generic_args = (ST_tyexprs_t){0};
        ST_forrange(0, generics->count) {
            ST_tyexpr_t *a = ST_tyexpr_new(p->arena, ST_TE_NAME, te->line, te->col);
            a->name = generics->items[i];
            a->is_generic_param = 1;
            ST_da_append_arena(p->arena, &te->generic_args, a);
        }
        return;
    }
    ST_impl_rewrite_te(p, te->inner, type_name, generics);
    ST_forrange(0, te->fn_params.count)
        ST_impl_rewrite_te(p, te->fn_params.items[i], type_name, generics);
    ST_forrange(0, te->fn_rets.count)
        ST_impl_rewrite_te(p, te->fn_rets.items[i], type_name, generics);
    ST_forrange(0, te->generic_args.count)
        ST_impl_rewrite_te(p, te->generic_args.items[i], type_name, generics);
}

static ST_string_t ST_mangle_method_name(ST_arena_t *a, ST_string_t type_name, ST_string_t method) {
    u32 total = type_name.len + 2 + method.len;
    u8 *buf = ST_arena_push(a, total);
    memcpy(buf, type_name.data, type_name.len);
    buf[type_name.len] = '_';
    buf[type_name.len + 1] = '_';
    memcpy(buf + type_name.len + 2, method.data, method.len);
    return (ST_string_t){.data = buf, .len = total};
}

static void ST_impl_finish(ST_parser_t *p, ST_program_t *out, ST_string_t file) {
    for (u32 mi = 0; mi < p->impl_methods.count; mi++) {
        ST_impl_method_t *m = &p->impl_methods.items[mi];
        ST_decl_t *d = m->fn;
        ST_strings_t generics = m->generics;
        ST_decl_t *target = NULL;
        for (u32 k = 0; k < out->decls.count && !target; k++) {
            ST_decl_t *td = out->decls.items[k];
            if ((td->kind == ST_DE_STRUCT || td->kind == ST_DE_TAG_UNION) &&
                ST_string_eq(td->name, m->type_name))
                target = td;
        }
        if (!target) {
            ST_perr_tok(p, m->head,
                        "impl target '" ST_sv_fmt "' must be a struct or %s declared in "
                        "this file",
                        ST_sv_args(m->type_name), ST_keyword_names[ST_kunion]);
            continue;
        }
        ST_strings_t decl_generics = target->kind == ST_DE_STRUCT ? target->struct_.generics
                                                                    : target->tag_union.generics;
        if (!m->explicit_generics)
            generics = decl_generics;
        else if (generics.count != decl_generics.count) {
            ST_perr_tok(p, m->head,
                        "'" ST_sv_fmt "' has %u generic parameter(s), but this impl names %u",
                        ST_sv_args(m->type_name), decl_generics.count, generics.count);
            continue;
        }
        b8 is_static = !d->fn.sig.params.count ||
                       !ST_string_eq_cstr(d->fn.sig.params.items[0].name, "self");
        ST_forrange(0, d->fn.sig.params.count)
            ST_impl_rewrite_te(p, d->fn.sig.params.items[i].te, m->type_name, &generics);
        ST_forrange(0, d->fn.sig.rets.count)
            ST_impl_rewrite_te(p, d->fn.sig.rets.items[i], m->type_name, &generics);
        ST_forrange(0, generics.count) {
            b8 present = 0;
            for (u32 g = 0; g < d->fn.sig.generics.count; g++)
                if (ST_string_eq(d->fn.sig.generics.items[g], generics.items[i]))
                    present = 1;
            if (!present)
                ST_da_append_arena(p->arena, &d->fn.sig.generics, generics.items[i]);
        }
        ST_fn_params_accept_closures(p, d, &generics);
        ST_fn_rets_own_closures(p, d);
        d->display_name = d->name;
        if (is_static) {
            ST_tyexpr_t *self_te = ST_tyexpr_new(p->arena, ST_TE_NAME, d->line, d->col);
            self_te->name = ST_cstr_to_str("Self");
            ST_impl_rewrite_te(p, self_te, m->type_name, &generics);
            d->fn.self_te = self_te;
        } else {
            d->fn.is_method = 1;
        }
        d->name = ST_mangle_method_name(p->arena, m->type_name, d->name);
        d->file = m->head && m->head->file.len ? m->head->file : file;
        ST_da_append_arena(p->arena, &out->decls, d);
    }
}

static void ST_trait_rewrite_self(ST_tyexpr_t *te, ST_string_t generic_name) {
    if (!te)
        return;
    if (te->kind == ST_TE_GENERIC_INST && !te->is_generic_param && !te->module_alias.len &&
        ST_string_eq_cstr(te->name, "Self")) {
        te->is_generic_param = 1;
        te->name = generic_name;
    }
    if (te->kind == ST_TE_NAME) {
        if (!te->is_generic_param && !te->module_alias.len &&
            ST_string_eq_cstr(te->name, "Self")) {
            te->is_generic_param = 1;
            te->name = generic_name;
        }
        return;
    }
    ST_trait_rewrite_self(te->inner, generic_name);
    ST_forrange(0, te->fn_params.count)
        ST_trait_rewrite_self(te->fn_params.items[i], generic_name);
    ST_forrange(0, te->fn_rets.count)
        ST_trait_rewrite_self(te->fn_rets.items[i], generic_name);
    ST_forrange(0, te->generic_args.count)
        ST_trait_rewrite_self(te->generic_args.items[i], generic_name);
}

static void ST_witness_rewrite_self(ST_arena_t *a, ST_tyexpr_t *te, ST_tyexpr_t *self_te) {
    if (!te)
        return;
    if (te->kind == ST_TE_GENERIC_INST && !te->is_generic_param && !te->module_alias.len &&
        ST_string_eq_cstr(te->name, "Self") && self_te->kind == ST_TE_NAME) {
        te->name = self_te->name;
        te->module_alias = self_te->module_alias;
        te->is_generic_param = self_te->is_generic_param;
    }
    if (te->kind == ST_TE_NAME) {
        if (!te->is_generic_param && !te->module_alias.len &&
            ST_string_eq_cstr(te->name, "Self")) {
            u32 line = te->line, col = te->col;
            *te = *self_te;
            te->line = line;
            te->col = col;
        }
        return;
    }
    ST_witness_rewrite_self(a, te->inner, self_te);
    ST_forrange(0, te->fn_params.count)
        ST_witness_rewrite_self(a, te->fn_params.items[i], self_te);
    ST_forrange(0, te->fn_rets.count)
        ST_witness_rewrite_self(a, te->fn_rets.items[i], self_te);
    ST_forrange(0, te->generic_args.count)
        ST_witness_rewrite_self(a, te->generic_args.items[i], self_te);
}

static ST_decl_t *ST_parse_trait_decl(ST_parser_t *p, u32 line, u32 col) {
    ST_decl_t *d = ST_decl_new(p->arena, ST_DE_TRAIT, line, col);
    d->name = ST_expect_ident(p, "a trait name");
    if (!d->name.len)
        return NULL;
    if (!ST_parse_generic_list(p, &d->trait_.generics))
        return NULL;
    if (!ST_expect_sym(p, "{"))
        return NULL;
    while (!ST_at_symbol(p, "}") && p->pos < p->n_tokens) {
        if (ST_at_symbol(p, ";")) {
            p->pos++;
            continue;
        }
        ST_token_t *mt = ST_peek(p);
        if (ST_tok_is_ident(mt) && ST_string_eq_cstr(mt->text, "self") &&
            ST_tok_is_symbol(ST_peek2(p), "=")) {
            if (d->trait_.self_ty) {
                ST_perr_here(p, "trait '" ST_sv_fmt "' already has a 'self' field",
                             ST_sv_args(d->name));
                return NULL;
            }
            p->pos += 2;
            ST_tyexpr_t *te = ST_try_type(p);
            if (!te) {
                ST_perr_here(p, "expected a type after 'self ='");
                return NULL;
            }
            d->trait_.self_ty = te;
            if (!ST_expect_semi(p))
                return NULL;
            continue;
        }
        if (ST_tok_is_ident(mt) && ST_tok_is_symbol(ST_peek2(p), ":=")) {
            if (d->trait_.self_alias.len) {
                ST_perr_here(p, "trait '" ST_sv_fmt "' already has a self alias '" ST_sv_fmt "'",
                             ST_sv_args(d->name), ST_sv_args(d->trait_.self_alias));
                return NULL;
            }
            d->trait_.self_alias = mt->text;
            p->pos += 2;
            if (!ST_expect_sym(p, "$"))
                return NULL;
            ST_string_t gname = ST_expect_ident(p, "a generic parameter after '$'");
            if (!gname.len)
                return NULL;
            b8 known = 0;
            ST_forrange(0, d->trait_.generics.count)
                if (ST_string_eq(d->trait_.generics.items[i], gname))
                    known = 1;
            if (!known) {
                ST_perr_here(p, "'$" ST_sv_fmt "' is not one of trait '" ST_sv_fmt "'s generic parameters",
                             ST_sv_args(gname), ST_sv_args(d->name));
                return NULL;
            }
            if (!ST_expect_semi(p))
                return NULL;
            continue;
        }
        if (!ST_tok_is_kw(mt, ST_kfn)) {
            ST_perr_here(p,
                        "expected a method signature ('fn name(...) -> ret;') inside trait '" ST_sv_fmt "'",
                        ST_sv_args(d->name));
            return NULL;
        }
        p->pos++;
        ST_trait_method_t m = {.line = mt->line, .col = mt->col};
        m.name = ST_expect_ident(p, "a method name");
        if (!m.name.len)
            return NULL;
        u32 type_params_save = p->type_params.count;
        b8 sig_ok = ST_parse_fn_sig(p, &m.sig, 0);
        p->type_params.count = type_params_save;
        if (!sig_ok)
            return NULL;
        if (!m.sig.has_ret_ann) {
            ST_perr(p, m.line, m.col,
                    "trait method '" ST_sv_fmt "' needs a return annotation (`-> void` if none)",
                    ST_sv_args(m.name));
            return NULL;
        }
        if (!ST_expect_semi(p))
            return NULL;
        if (d->trait_.generics.count) {
            ST_string_t self_generic = d->trait_.generics.items[0];
            ST_forrange(0, m.sig.params.count)
                ST_trait_rewrite_self(m.sig.params.items[i].te, self_generic);
            ST_forrange(0, m.sig.rets.count)
                ST_trait_rewrite_self(m.sig.rets.items[i], self_generic);
        }
        ST_strings_t found = {0};
        ST_forrange(0, m.sig.params.count)
            ST_collect_generic_te(p, m.sig.params.items[i].te, &found);
        ST_forrange(0, m.sig.rets.count)
            ST_collect_generic_te(p, m.sig.rets.items[i], &found);
        ST_forrange(0, found.count) {
            b8 is_trait_generic = 0;
            for (u32 g = 0; g < d->trait_.generics.count; g++)
                if (ST_string_eq(d->trait_.generics.items[g], found.items[i]))
                    is_trait_generic = 1;
            for (u32 g = 0; g < m.sig.generics.count; g++)
                if (ST_string_eq(m.sig.generics.items[g], found.items[i]))
                    is_trait_generic = 1;
            if (!is_trait_generic)
                ST_da_append_arena(p->arena, &m.sig.generics, found.items[i]);
        }
        ST_da_append_arena(p->arena, &d->trait_.methods, m);
    }
    if (!ST_expect_sym(p, "}"))
        return NULL;
    return d;
}


static b8 ST_parse_row(ST_parser_t *p, ST_tyexpr_t *g) {
    p->pos++;
    g->has_row = 1;
    for (;;) {
        if (ST_at_symbol(p, "}"))
            break;
        if (ST_at_symbol(p, "...")) {
            p->pos++;
            g->row_open = 1;
            break;
        }
        ST_token_t *ft = ST_peek(p);
        ST_row_field_t rf = {.line = ft ? ft->line : 0, .col = ft ? ft->col : 0};
        rf.name = ST_expect_ident(p, "a field name");
        if (!rf.name.len)
            return 0;
        ST_forrange(0, g->row_fields.count) if (ST_string_eq(g->row_fields.items[i].name, rf.name)) {
            ST_perr_here(p, "field '" ST_sv_fmt "' is listed twice in the row", ST_sv_args(rf.name));
            return 0;
        }
        b8 is_variant = !ST_at_symbol(p, ":");
        if (g->row_fields.count && is_variant != g->row_is_union) {
            ST_perr_here(p, "a row lists either fields ('name: Type') or variants ('Name(Type)'), "
                            "not both");
            return 0;
        }
        g->row_is_union = is_variant;
        if (is_variant) {
            if (ST_at_symbol(p, "(")) {
                p->pos++;
                rf.te = ST_parse_type(p);
                if (!rf.te || !ST_expect_sym(p, ")"))
                    return 0;
            }
        } else {
            p->pos++;
            rf.te = ST_parse_type(p);
            if (!rf.te)
                return 0;
        }
        ST_da_append_arena(p->arena, &g->row_fields, rf);
        if (ST_at_symbol(p, ",")) {
            p->pos++;
            continue;
        }
        break;
    }
    if (!ST_expect_sym(p, "}"))
        return 0;
    if (!g->row_fields.count && !g->row_open) {
        ST_perr_here(p, "an empty row matches nothing; write '{ ... }' to accept any struct");
        return 0;
    }
    return 1;
}

static b8 ST_parse_fn_sig(ST_parser_t *p, ST_fn_sig_t *sig, b8 is_extern) {
    if (!ST_expect_sym(p, "("))
        return 0;
    b8 seen_default = 0;
    while (!ST_at_symbol(p, ")") && p->pos < p->n_tokens) {
        if (ST_at_symbol(p, ",")) {
            p->pos++;
            continue;
        }
        if (ST_at_symbol(p, "..") || ST_at_symbol(p, "...")) {
            p->pos++;
            if (ST_at_symbol(p, "."))
                p->pos++;
            if (!is_extern) {
                ST_perr_here(p, "variadic parameters are only allowed on extern functions");
                return 0;
            }
            sig->is_variadic = 1;
            continue;
        }
        if (ST_at_kw(p, ST_kusing)) {
            ST_perr_here(p, "'using' parameters are not supported in storthc yet");
            return 0;
        }
        ST_token_t *pt = ST_peek(p);
        ST_param_t param = {.line = pt ? pt->line : 0, .col = pt ? pt->col : 0};
        param.name = ST_expect_ident(p, "a parameter name");
        if (!param.name.len)
            return 0;
        if (ST_at_symbol(p, "::")) {
            p->pos++;
            param.is_const = 1;
            param.te = ST_parse_type(p);
            if (!param.te)
                return 0;
        } else if (ST_at_symbol(p, ":")) {
            p->pos++;
            if (ST_at_symbol(p, "..") || ST_at_symbol(p, "...")) {
                ST_tyexpr_t *vt = ST_tyexpr_new(p->arena, ST_TE_NAME, param.line, param.col);
                vt->name = ST_cstr_to_str("any");
                param.te = vt;
            } else {
                param.te = ST_parse_type(p);
            }
            if (!param.te)
                return 0;
        }

        if (param.te && ST_at_symbol(p, "{")) {
            ST_tyexpr_t *g = param.te;
            while (g && g->kind == ST_TE_PTR)
                g = g->inner;
            if (!g || g->kind != ST_TE_NAME || !g->is_generic_param) {
                ST_perr_here(p, "a field row '{ ... }' can only follow a generic parameter such "
                                "as '$T'");
                return 0;
            }
            if (!ST_parse_row(p, g))
                return 0;
        }

        if (param.te) {
            if (ST_at_symbol(p, ":=")) {
                ST_perr_here(
                    p, "parameter '" ST_sv_fmt "' has an explicit type; use '=' instead of ':='",
                    ST_sv_args(param.name));
                return 0;
            }

            if (ST_at_symbol(p, "..") || ST_at_symbol(p, "...")) {
                p->pos++;
                if (ST_at_symbol(p, "."))
                    p->pos++;
                if (is_extern) {
                    ST_perr_here(p,
                                 "'" ST_sv_fmt ": T...' isn't the extern C variadic -- extern "
                                 "functions use a bare trailing '...' with no name/type",
                                 ST_sv_args(param.name));
                    return 0;
                }
                b8 is_any = param.te->kind == ST_TE_NAME && ST_string_eq_cstr(param.te->name, "any");
                b8 is_generic = param.te->is_generic_param;
                if (!is_any && !is_generic) {
                    ST_perr_here(p,
                                 "'" ST_sv_fmt "...' needs 'any' (a runtime RTTI pack) or a "
                                 "generic '$T' (a compile-time pack), not a concrete type",
                                 ST_sv_args(param.name));
                    return 0;
                }
                param.is_pack = 1;
                if (is_any) {
                    ST_tyexpr_t *slice = ST_tyexpr_new(p->arena, ST_TE_ARRAY, param.line, param.col);
                    slice->inner = param.te;
                    param.te = slice;
                    sig->has_any_pack = 1;
                } else {
                    sig->has_generic_pack = 1;
                }
                ST_da_append_arena(p->arena, &sig->params, param);
                if (!ST_at_symbol(p, ")")) {
                    ST_perr_here(p, "'" ST_sv_fmt "...' must be the last parameter",
                                 ST_sv_args(param.name));
                    return 0;
                }
                break;
            }

            if (ST_at_symbol(p, "=")) {
                p->pos++;
                param.def = ST_parse_expr(p);
                if (!param.def)
                    return 0;
            }
        } else {
            if (ST_at_symbol(p, ":=")) {
                p->pos++;
                param.def = ST_parse_expr(p);
                if (!param.def)
                    return 0;
            } else if (ST_at_symbol(p, "=")) {
                ST_perr_here(
                    p, "parameter '" ST_sv_fmt "' has no explicit type; use ':=' or specify a type",
                    ST_sv_args(param.name));
                return 0;
            }
        }

        if (!param.te && !param.def) {
            ST_perr(p, param.line, param.col,
                    "parameter '" ST_sv_fmt "' needs a type (`name: T`) or a "
                    "default (`name := value`)",
                    ST_sv_args(param.name));
            return 0;
        }

        if (param.def)
            seen_default = 1;
        else if (seen_default) {
            ST_perr(p, param.line, param.col,
                    "parameter '" ST_sv_fmt "' has no default, but comes after a parameter "
                    "that does",
                    ST_sv_args(param.name));
            return 0;
        }

        ST_token_t *nx = ST_peek(p);
        if (nx && !ST_tok_is_symbol(nx, ",") && !ST_tok_is_symbol(nx, ")")) {
            ST_perr(p, nx->line, nx->col,
                    "unexpected '" ST_sv_fmt "' after parameter '" ST_sv_fmt "'\n"
                    "parameters are `name: Type`, defaults use ':=' (e.g. `b: "
                    "i64 := 10`)",
                    ST_sv_args(nx->text), ST_sv_args(param.name));
            return 0;
        }
        ST_da_append_arena(p->arena, &sig->params, param);
        ST_register_type_param(p, sig);
    }
    if (!ST_expect_sym(p, ")"))
        return 0;

    if (ST_at_symbol(p, "->")) {
        p->pos++;
        sig->has_ret_ann = 1;
        if (ST_at_symbol(p, "(")) {
            p->pos++;
            while (!ST_at_symbol(p, ")") && p->pos < p->n_tokens) {
                if (ST_at_symbol(p, ",")) {
                    p->pos++;
                    continue;
                }
                ST_tyexpr_t *te = ST_parse_type(p);
                if (!te)
                    return 0;
                ST_da_append_arena(p->arena, &sig->rets, te);
            }
            if (!ST_expect_sym(p, ")"))
                return 0;
        } else {
            ST_tyexpr_t *te = ST_parse_type(p);
            if (!te)
                return 0;
            ST_da_append_arena(p->arena, &sig->rets, te);
        }
        // 'noreturn' isn't a real type -- it's a pure control-flow annotation, so it
        // never flows through ST_resolve_tyexpr. Pull it back out of 'rets' here and
        // fold it into a plain flag instead (same 0-return-value shape as void).
        b8 any_noreturn = 0;
        ST_forrange(0, sig->rets.count)
            if (sig->rets.items[i]->kind == ST_TE_NAME &&
                ST_string_eq_cstr(sig->rets.items[i]->name, "noreturn"))
                any_noreturn = 1;
        if (any_noreturn) {
            if (sig->rets.count != 1) {
                ST_perr_here(p, "'noreturn' can't be combined with other return types");
                return 0;
            }
            sig->is_noreturn = 1;
            sig->rets.count = 0;
        }
    }
    if (ST_at_symbol(p, "#comptime")) {
        if (is_extern) {
            ST_perr_here(p, "'#comptime' cannot be used on an 'extern fn' (it has no body to interpret)");
            return 0;
        }
        p->pos++;
        sig->is_comptime = 1;
    }
    return 1;
}

static ST_decl_t *ST_parse_top_decl(ST_parser_t *p) {
    ST_token_t *t = ST_peek(p);
    if (!t)
        return NULL;
    if (ST_tok_is_kw(t, ST_kpub)) {
        ST_perr_tok(p, t, "'pub' was removed: declaration by public by default, write"
            "'#scope_file' to make everything below it private to the file and '#scope_export' to go back");
        p->pos++;
        return NULL;
    }
    b8 is_pub = !p->scope_file;

    ST_where_clauses_t wheres = {0};
    while (ST_tok_is_ident(t) && ST_string_eq_cstr(t->text, "where")) {
        p->pos++;
        ST_where_clause_t w = {.line = t->line, .col = t->col};
        w.witness_name = ST_expect_ident(p, "a witness name after 'where'");
        if (!w.witness_name.len)
            return NULL;
        if (!ST_expect_sym(p, ":"))
            return NULL;
        w.trait_name = ST_expect_ident(p, "a trait name after ':'");
        if (!w.trait_name.len)
            return NULL;
        if (!ST_expect_sym(p, "("))
            return NULL;
        while (!ST_at_symbol(p, ")") && p->pos < p->n_tokens) {
            if (ST_at_symbol(p, ",")) {
                p->pos++;
                continue;
            }
            ST_tyexpr_t *arg = ST_parse_type(p);
            if (!arg)
                return NULL;
            ST_da_append_arena(p->arena, &w.trait_args, arg);
        }
        if (!ST_expect_sym(p, ")"))
            return NULL;
        ST_da_append_arena(p->arena, &wheres, w);
        t = ST_peek(p);
        if (!t) {
            ST_perr_here(p, "expected 'fn' after a 'where' clause");
            return NULL;
        }
    }
    if (wheres.count) {
        if (!ST_tok_is_kw(t, ST_kfn)) {
            ST_perr_here(p, "'where' clauses are only allowed directly before a function declaration");
            return NULL;
        }
        ST_decl_t *d = ST_parse_fn_decl(p, is_pub);
        if (d) {
            d->fn.sig.wheres = wheres;
            // Each 'where name : Trait($T)' becomes sugar for a real trailing
            // parameter 'name: Trait($T)':
            ST_forrange(0, wheres.count) {
                ST_where_clause_t *w = &wheres.items[i];
                ST_param_t wp = {0};
                wp.name = w->witness_name;
                wp.line = w->line;
                wp.col = w->col;
                ST_tyexpr_t *wte = ST_tyexpr_new(p->arena, ST_TE_GENERIC_INST, w->line, w->col);
                wte->name = w->trait_name;
                wte->generic_args = w->trait_args;
                wp.te = wte;
                ST_da_append_arena(p->arena, &d->fn.sig.params, wp);
            }
        }
        return d;
    }

    if (ST_tok_is_kw(t, ST_kstruct)) {
        p->pos++;
        ST_string_t name = ST_expect_ident(p, "a struct name");
        if (!name.len)
            return NULL;
        ST_decl_t *d = ST_parse_struct_decl(p, name, t->line, t->col);
        if (d)
            d->is_pub = is_pub;
        return d;
    }
    if (ST_tok_is_kw(t, ST_kenum) || ST_tok_is_kw(t, ST_kenum_flag)) {
        b8 is_flag = ST_tok_is_kw(t, ST_kenum_flag);
        p->pos++;
        ST_decl_t *d = ST_parse_enum_decl(p, is_flag, t->line, t->col);
        if (d)
            d->is_pub = is_pub;
        return d;
    }
    if (ST_tok_is_kw(t, ST_kunion)) {
        p->pos++;
        ST_decl_t *d = ST_parse_tag_union_decl(p, t->line, t->col);
        if (d)
            d->is_pub = is_pub;
        return d;
    }
    if (ST_tok_is_ident(t) && ST_string_eq_cstr(t->text, "impl") && ST_tok_is_ident(ST_peek2(p))) {
        p->pos++;
        if (!ST_parse_impl_block(p))
            return NULL;
        p->impl_consumed = 1;
        return NULL;
    }
    if (ST_tok_is_kw(t, ST_kusing) && ST_tok_is_ident(ST_peek2(p))) {
        p->pos++;
        ST_string_t name = ST_expect_ident(p, "a type alias name after 'using'");
        if (!name.len)
            return NULL;
        ST_decl_t *d = ST_decl_new(p->arena, ST_DE_TYPE_ALIAS, t->line, t->col);
        d->is_pub = is_pub;
        d->name = name;
        d->type_alias.te = ST_parse_type(p);
        if (!d->type_alias.te)
            return NULL;
        if (!ST_expect_semi(p))
            return NULL;
        return d;
    }

    if ((ST_tok_is_keyword(t, "trait") || (ST_tok_is_ident(t) && ST_string_eq_cstr(t->text, "trait"))) &&
        ST_tok_is_ident(ST_peek2(p))) {
        p->pos++;
        ST_decl_t *d = ST_parse_trait_decl(p, t->line, t->col);
        if (d)
            d->is_pub = is_pub;
        return d;
    }

    if (ST_tok_is_kw(t, ST_kconst)) {
        p->pos++;
        t = ST_peek(p);
        ST_decl_t *d = ST_decl_new(p->arena, ST_DE_CONST, t ? t->line : 0, t ? t->col : 0);
        d->is_pub = is_pub;
        d->name = ST_expect_ident(p, "a constant name");
        if (!d->name.len)
            return NULL;
        if (!ST_expect_sym(p, "::"))
            return NULL;
        if (ST_at_symbol(p, "#comptime")) {
            p->pos++;
            d->const_.is_comptime = 1;
        }
        d->const_.value = ST_parse_expr(p);
        if (!d->const_.value)
            return NULL;
        if (!ST_expect_semi(p))
            return NULL;
        return d;
    }

    if (ST_tok_is_ident(t) && ST_tok_is_symbol(ST_peek2(p), "::")) {
        ST_decl_t *d = ST_decl_new(p->arena, ST_DE_CONST, t->line, t->col);
        d->is_pub = is_pub;
        d->name = t->text;
        p->pos += 2;
        if (ST_at_symbol(p, "#comptime")) {
            p->pos++;
            d->const_.is_comptime = 1;
        }
        d->const_.value = ST_parse_expr(p);
        if (!d->const_.value)
            return NULL;
        if (!ST_expect_semi(p))
            return NULL;
        return d;
    }
    if (ST_tok_is_ident(t) && ST_tok_is_symbol(ST_peek2(p), ":=")) {
        ST_decl_t *d = ST_decl_new(p->arena, ST_DE_GLOBAL, t->line, t->col);
        d->is_pub = is_pub;
        d->name = t->text;
        p->pos += 2;
        d->global_.init = ST_parse_expr(p);
        if (!d->global_.init)
            return NULL;
        if (!ST_expect_semi(p))
            return NULL;
        return d;
    }
    if (ST_tok_is_ident(t) && ST_tok_is_symbol(ST_peek2(p), ":")) {
        ST_token_t *nt = t;
        p->pos += 2;
        ST_tyexpr_t *te = ST_parse_type(p);
        if (!te)
            return NULL;
        if (ST_at_symbol(p, ":")) {
            // 'x : T : expr;'
            p->pos++;
            ST_decl_t *d = ST_decl_new(p->arena, ST_DE_CONST, nt->line, nt->col);
            d->is_pub = is_pub;
            d->name = nt->text;
            d->const_.te = te;
            if (ST_at_symbol(p, "#comptime")) {
                p->pos++;
                d->const_.is_comptime = 1;
            }
            d->const_.value = ST_parse_expr(p);
            if (!d->const_.value)
                return NULL;
            if (!ST_expect_semi(p))
                return NULL;
            return d;
        }
        // 'x : T = expr;' or 'x : T;'
        ST_decl_t *d = ST_decl_new(p->arena, ST_DE_GLOBAL, nt->line, nt->col);
        d->is_pub = is_pub;
        d->name = nt->text;
        d->global_.te = te;
        if (ST_at_symbol(p, "=") && !ST_tok_is_symbol(ST_peek2(p), "=")) {
            p->pos++;
            d->global_.init = ST_parse_expr(p);
            if (!d->global_.init)
                return NULL;
        }
        if (!ST_expect_semi(p))
            return NULL;
        return d;
    }
    if (ST_tok_is_kw(t, ST_kextern)) {
        p->pos++;
        if (ST_at_kw(p, ST_kfn)) {
            p->pos++;
            ST_token_t *nt = ST_peek(p);
            ST_decl_t *d = ST_decl_new(p->arena, ST_DE_EXTERN_FN, nt ? nt->line : t->line,
                                       nt ? nt->col : t->col);
            d->is_pub = is_pub;
            d->name = ST_expect_ident(p, "an extern function name");
            if (!d->name.len)
                return NULL;
            if (!ST_parse_fn_sig(p, &d->extern_fn.sig, 1))
                return NULL;
            if (!d->extern_fn.sig.has_ret_ann) {
                ST_perr(p, d->line, d->col,
                        "extern fn '" ST_sv_fmt "' needs a return annotation "
                        "(`-> void` if none)",
                        ST_sv_args(d->name));
                return NULL;
            }
            if (!ST_expect_semi(p))
                return NULL;
            return d;
        }
        ST_token_t *nt = ST_peek(p);
        ST_decl_t *d =
            ST_decl_new(p->arena, ST_DE_EXTERN_VAR, nt ? nt->line : t->line, nt ? nt->col : t->col);
        d->is_pub = is_pub;
        d->name = ST_expect_ident(p, "an extern variable name");
        if (!d->name.len)
            return NULL;
        if (!ST_expect_sym(p, ":"))
            return NULL;
        d->extern_var.te = ST_parse_type(p);
        if (!d->extern_var.te)
            return NULL;
        if (!ST_expect_semi(p))
            return NULL;
        return d;
    }
    if (ST_tok_is_kw(t, ST_kfn))
        return ST_parse_fn_decl(p, is_pub);

    if (ST_tok_is_keyword(t, "impl"))
        return ST_parse_method_decl(p, is_pub);

    if (ST_tok_is_symbol(t, "#import")) {
        p->pos++;
        ST_token_t *st = ST_peek(p);
        if (!st || st->kind != ST_TSTRING) {
            ST_perr_here(p, "expected a module path string after '#import', e.g. "
                            "'#import \"io\";'");
            return NULL;
        }
        p->pos++;
        ST_decl_t *d = ST_decl_new(p->arena, ST_DE_IMPORT, t->line, t->col);
        d->import_.module_name = st->str;
        d->name = st->str;
        d->import_.alias = st->str;
        if (ST_tok_is_keyword(ST_peek(p), "as") ||
            (ST_tok_is_ident(ST_peek(p)) && ST_string_eq_cstr(ST_peek(p)->text, "as")) ||
            ST_tok_is_kw(ST_peek(p), ST_kusing) ||
            (ST_tok_is_ident(ST_peek(p)) && ST_string_eq_cstr(ST_peek(p)->text, "using"))) {
            p->pos++;
            d->import_.alias = ST_expect_ident(p, "an alias after 'as'/'using'");
            if (!d->import_.alias.len)
                return NULL;
            d->name = d->import_.alias;
        }
        if (!ST_expect_semi(p))
            return NULL;
        return d;
    }

    if (t->kind == ST_TSYMBOL && t->text.len > 1 && t->text.data[0] == '#') {
        ST_perr_tok(p, t, "'" ST_sv_fmt "' is not supported in storthc yet", ST_sv_args(t->text));
        return NULL;
    }

    ST_perr_tok(p, t,
                "expected a top-level declaration (fn, struct, enum, %s, "
                "const, extern), got '" ST_sv_fmt "'",
                ST_keyword_names[ST_kunion], ST_sv_args(t->text));
    return NULL;
}

b8 ST_parse(ST_arena_t *arena, ST_tokens_t tokens, ST_string_t src, ST_string_t file,
            ST_srcmap_t *srcs, ST_program_t *out) {
    ST_parser_t parser = {0};
    ST_parser_t *p = &parser;
    p->arena = arena;
    p->src = src;
    p->file = file;
    p->srcs = srcs;

    p->tokens = ST_arena_push_zeroed(arena, sizeof(ST_token_t) * (tokens.count ? tokens.count : 1));
    ST_forrange(0, tokens.count) if (tokens.items[i].kind != ST_TDOCCOMENT)
        p->tokens[p->n_tokens++] = tokens.items[i];

    out->file = file;
    while (p->pos < p->n_tokens) {
        if (p->n_errors >= ST_PARSE_MAX_ERRORS)
            break;
        if (ST_parse_scope_directive(p))
            continue;
        ST_token_t *start_tok = ST_peek(p);
        ST_decl_t *d = ST_parse_top_decl(p);
        if (!d && p->impl_consumed) {
            p->impl_consumed = 0;
            continue;
        }
        if (!d) {
            p->pos++;
            ST_sync_decl(p);
            continue;
        }
        d->file = start_tok && start_tok->file.len ? start_tok->file : file;
        ST_da_append_arena(arena, &out->decls, d);
    }
    ST_forrange(0, p->nested_fns.count)
        ST_da_append_arena(arena, &out->decls, p->nested_fns.items[i]);
    ST_propagate_struct_generics(p->arena, &out->decls);
    ST_impl_finish(p, out, file);
    return p->n_errors == 0;
}