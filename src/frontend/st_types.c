#include "st_types.h"

static ST_ty_t *ST_ty_alloc(ST_ty_ctx_t *ctx, ST_ty_kind_t kind, u32 width, u32 align) {
    ST_ty_t *t = ST_arena_push_zeroed(ctx->arena, sizeof(*t));
    t->kind = kind;
    t->size = width;
    t->width = width;
    t->align = align;
    return t;
}

static ST_ty_t *ST_ty_int(ST_ty_ctx_t *ctx, u32 width, b8 is_signed) {
    u32 size = width / 8;
    ST_ty_t *t = ST_ty_alloc(ctx, ST_TY_INT, size, size);
    t->width = width;
    t->is_signed = is_signed;
    return t;
}

static ST_ty_t *ST_ty_float(ST_ty_ctx_t *ctx, u32 width) {
    u32 size = width / 8;
    ST_ty_t *t = ST_ty_alloc(ctx, ST_TY_FLOAT, size, size);
    t->width = width;
    return t;
}

void ST_ty_ctx_init(ST_ty_ctx_t *ctx, ST_arena_t *arena) {
    ctx->arena = arena;
    ST_ht_init(arena, &ctx->interned, 64);
    ST_ht_init(arena, &ctx->decl_type, 64);

    ctx->prim[ST_ti8] = ST_ty_int(ctx, 8, 1);
    ctx->prim[ST_ti16] = ST_ty_int(ctx, 16, 1);
    ctx->prim[ST_ti32] = ST_ty_int(ctx, 32, 1);
    ctx->prim[ST_ti64] = ST_ty_int(ctx, 64, 1);
    ctx->prim[ST_tu8] = ST_ty_int(ctx, 8, 0);
    ctx->prim[ST_tu16] = ST_ty_int(ctx, 16, 0);
    ctx->prim[ST_tu32] = ST_ty_int(ctx, 32, 0);
    ctx->prim[ST_tu64] = ST_ty_int(ctx, 64, 0);
    ctx->prim[ST_tf32] = ST_ty_float(ctx, 32);
    ctx->prim[ST_tf64] = ST_ty_float(ctx, 64);
    ctx->prim[ST_tf128] = ST_ty_float(ctx, 128);
    ctx->prim[ST_tchar] = ST_ty_alloc(ctx, ST_TY_CHAR, 1, 1);
    ctx->prim[ST_tvoid] = ST_ty_alloc(ctx, ST_TY_VOID, 0, 1);
    ctx->prim[ST_tany] = ST_ty_alloc(ctx, ST_TY_ANY, 16, 8);
    ctx->prim[ST_tbool] = ST_ty_alloc(ctx, ST_TY_BOOL, 1, 1);
    ctx->prim[ST_tstring] = ST_ty_alloc(ctx, ST_TY_STRING, 16, 8);
    ctx->prim[ST_tsrc_loc] = NULL;
    ST_ty_t *text = ctx->prim[ST_tstring];
    ST_ty_field_t text_ptr = {ST_cstr_to_str("ptr"), ST_ty_ptr(ctx, ctx->prim[ST_tchar]), 0};
    ST_ty_field_t text_len = {ST_cstr_to_str("len"), ctx->prim[ST_ti64], 8};
    ST_da_append_arena(ctx->arena, &text->fields, text_ptr);
    ST_da_append_arena(ctx->arena, &text->fields, text_len);

    ctx->untyped_int = ST_ty_alloc(ctx, ST_TY_UNTYPED_INT, 8, 8);
    ctx->untyped_int->width = 64;
    ctx->untyped_int->is_signed = 1;
    ctx->untyped_float = ST_ty_alloc(ctx, ST_TY_UNTYPED_FLOAT, 8, 8);
    ctx->untyped_float->width = 64;
    ctx->null_ptr = ST_ty_alloc(ctx, ST_TY_PTR, 8, 8);
    ctx->null_ptr->inner = ctx->prim[ST_tvoid];
    ctx->typeid_ty = ST_ty_alloc(ctx, ST_TY_TYPEID, 8, 8);
    ctx->prim[ST_tsrc_loc] = ST_ty_code_loc(ctx);
}

ST_ty_t *ST_ty_prim(ST_ty_ctx_t *ctx, ST_type_t t) {
    return ctx->prim[t];
}

ST_ty_t *ST_ty_prim_named(ST_ty_ctx_t *ctx, ST_type_t t, ST_string_t name) {
    ST_forrange(0, ST_TYPE_COUNT) {
        if (ST_string_eq_cstr(name, ST_type_names[i]))
            return ctx->prim[t];
    }
    return NULL;
}

typedef struct {
    u64 kind;
    u64 inner;
    u64 count;
} ST_intern_key_t;

static ST_ty_t *ST_ty_intern(ST_ty_ctx_t *ctx, ST_ty_kind_t kind, ST_ty_t *inner, u64 count,
                             u32 width, u32 align) {
    ST_intern_key_t key = {
        (u64)kind,
        (u64)(uintptr_t)inner,
        count,
    };

    ST_ht_generic_t k = {
        .tag = &key,
        .size = sizeof(key),
    };
    ST_ty_t *found = (ST_ty_t *)ST_ht_get(&ctx->interned, k).tag;
    if (found)
        return found;

    ST_ty_t *t = ST_ty_alloc(ctx, kind, width, align);
    t->inner = inner;
    t->count = count;

    ST_intern_key_t *pk = ST_arena_push(ctx->arena, sizeof(*pk));
    *pk = key;

    ST_ht_generic_t *hk = ST_arena_push(ctx->arena, sizeof(*hk));
    hk->tag = pk;
    hk->size = sizeof(*pk);
    ST_ht_set(&ctx->interned, hk, (ST_ht_generic_t){.tag = t, .size = 0});

    return t;
}

ST_ty_t *ST_ty_ptr(ST_ty_ctx_t *ctx, ST_ty_t *inner) {
    return ST_ty_intern(ctx, ST_TY_PTR, inner, 0, 8, 8);
}

ST_ty_t *ST_ty_array(ST_ty_ctx_t *ctx, ST_ty_t *inner, u64 count) {
    u32 align = inner->align ? inner->align : 1;
    return ST_ty_intern(ctx, ST_TY_ARRAY, inner, count, (u32)(inner->size * count), align);
}

ST_ty_t *ST_ty_dyn_array(ST_ty_ctx_t *ctx, ST_ty_t *inner) {
    ST_ty_t *t = ST_ty_intern(ctx, ST_TY_DYN_ARRAY, inner, 0, 24, 8);
    if (!t->fields.count) {
        ST_ty_field_t items = {ST_cstr_to_str("items"), ST_ty_ptr(ctx, inner), 0};
        ST_ty_field_t count = {ST_cstr_to_str("count"), ctx->prim[ST_ti64], 8};
        ST_ty_field_t capacity = {ST_cstr_to_str("capacity"), ctx->prim[ST_ti64], 16};
        ST_da_append_arena(ctx->arena, &t->fields, items);
        ST_da_append_arena(ctx->arena, &t->fields, count);
        ST_da_append_arena(ctx->arena, &t->fields, capacity);
    }
    return t;
}

ST_ty_t *ST_ty_slice(ST_ty_ctx_t *ctx, ST_ty_t *inner) {
    ST_ty_t *t = ST_ty_intern(ctx, ST_TY_SLICE, inner, 0, 16, 8);
    if (!t->fields.count) {
        ST_ty_field_t ptr = {ST_cstr_to_str("ptr"), ST_ty_ptr(ctx, inner), 0};
        ST_ty_field_t len = {ST_cstr_to_str("len"), ctx->prim[ST_ti64], 8};
        ST_da_append_arena(ctx->arena, &t->fields, ptr);
        ST_da_append_arena(ctx->arena, &t->fields, len);
    }
    return t;
}

ST_ty_t *ST_ty_value(ST_ty_ctx_t *ctx, ST_ty_t *of, i64 value) {
    return ST_ty_intern(ctx, ST_TY_VALUE, of, (u64)value, 0, 1);
}

ST_ty_t *ST_ty_fn_new(ST_ty_ctx_t *ctx) {
    return ST_ty_alloc(ctx, ST_TY_FN, 8, 8);
}

ST_ty_t *ST_ty_code_loc(ST_ty_ctx_t *ctx) {
    if (ctx->code_loc_ty)
        return ctx->code_loc_ty;
    ST_ty_t *t = ST_ty_alloc(ctx, ST_TY_STRUCT, 24, 8);
    ST_ty_field_t filename = {ST_cstr_to_str("filename"), ctx->prim[ST_tstring], 0};
    ST_ty_field_t line = {ST_cstr_to_str("line"), ctx->prim[ST_ti32], 16};
    ST_ty_field_t col = {ST_cstr_to_str("column"), ctx->prim[ST_ti32], 20};
    ST_da_append_arena(ctx->arena, &t->fields, filename);
    ST_da_append_arena(ctx->arena, &t->fields, line);
    ST_da_append_arena(ctx->arena, &t->fields, col);
    t->state = ST_TY_STATE_DONE;
    ctx->code_loc_ty = t;
    return t;
}

ST_ty_t *ST_ty_for_decls(ST_ty_ctx_t *ctx, ST_decl_t *d) {
    ST_ht_generic_t k = {
        .tag = &d,
        .size = sizeof(d),
    };
    ST_ty_t *found = (ST_ty_t *)ST_ht_get(&ctx->decl_type, k).tag;
    if (found)
        return found;
    ST_ty_kind_t kind = ST_TY_STRUCT;
    if (d->kind == ST_DE_ENUM)
        kind = ST_TY_ENUM;
    else if (d->kind == ST_DE_TAG_UNION)
        kind = ST_TY_TAG_UNION;

    ST_ty_t *t = ST_ty_alloc(ctx, kind, 0, 1);
    t->decl = d;
    if (kind == ST_TY_ENUM) {
        // Backing integer type: `enum Foo : u8 { ... }`, default u32.
        ST_ty_t *backing = ctx->prim[ST_tu32];
        if (d->enum_.ty && d->enum_.ty->kind == ST_TE_NAME) {
            ST_forrange(0, ST_tu64 + 1) {
                ST_ty_t *cand = ctx->prim[i];
                if (cand && cand->kind == ST_TY_INT &&
                    ST_string_eq_cstr(d->enum_.ty->name, ST_type_names[i])) {
                    backing = cand;
                    break;
                }
            }
        }
        t->size = backing->size;
        t->align = backing->align;
        t->width = backing->width;
        t->is_signed = backing->is_signed;
        t->state = ST_TY_STATE_DONE;
    }
    ST_decl_t **pd = ST_arena_push_zeroed(ctx->arena, sizeof(*pd));
    *pd = d;
    ST_ht_generic_t *hk = ST_arena_push(ctx->arena, sizeof(*hk));
    hk->tag = pd;
    hk->size = sizeof(*pd);
    ST_ht_set(&ctx->decl_type, hk, (ST_ht_generic_t){.tag = t, .size = 0});
    return t;
}

b8 ST_ty_equal(ST_ty_t *a, ST_ty_t *b) {
    if (a == b)
        return 1;
    if (!a || !b)
        return 0;
    if (a->kind != b->kind)
        return 0;

    if (a->kind == ST_TY_FN) {
        if (a->params.count != b->params.count)
            return 0;
        if (a->rets.count != b->rets.count)
            return 0;
        if (a->is_variadic != b->is_variadic)
            return 0;
        ST_forrange(
            0, a->params.count) if (!ST_ty_equal(a->params.items[i], b->params.items[i])) return 0;
        ST_forrange(0,
                    a->rets.count) if (!ST_ty_equal(a->rets.items[i], b->rets.items[i])) return 0;
        return 1;
    }
    return 0;
}

b8 ST_ty_is_int(ST_ty_t *t) {
    return t && (t->kind == ST_TY_INT || t->kind == ST_TY_UNTYPED_INT);
}

b8 ST_ty_is_float(ST_ty_t *t) {
    return t && (t->kind == ST_TY_FLOAT || t->kind == ST_TY_UNTYPED_FLOAT);
}

b8 ST_ty_is_numeric(ST_ty_t *t) {
    return ST_ty_is_int(t) || ST_ty_is_float(t);
}

b8 ST_ty_is_untyped(ST_ty_t *t) {
    return t && (t->kind == ST_TY_UNTYPED_INT || t->kind == ST_TY_UNTYPED_FLOAT);
}

static void ST_ty_dump(ST_sb_t *sb, ST_ty_t *t) {
    if (t && t->kind == ST_TY_VALUE) {
        char b[32];
        int n = snprintf(b, sizeof(b), "%lld", (long long)t->count);
        for (int i = 0; i < n; i++)
            ST_da_append(sb, b[i]);
        return;
    }
    if (!t) {
        ST_append_to_builder(sb, "<unknown>");
        return;
    }

    char buf[256];
    switch (t->kind) {
        case ST_TY_VOID:
            ST_append_to_builder(sb, "void");
            break;
        case ST_TY_BOOL:
            ST_append_to_builder(sb, "bool");
            break;
        case ST_TY_CHAR:
            ST_append_to_builder(sb, "char");
            break;
        case ST_TY_STRING:
            ST_append_to_builder(sb, "string");
            break;
        case ST_TY_ANY:
            ST_append_to_builder(sb, "any");
            break;
        case ST_TY_INT:
            snprintf(buf, sizeof(buf), "%c%u", t->is_signed ? 'i' : 'u', t->width);
            ST_append_to_builder(sb, buf);
            break;
        case ST_TY_FLOAT:
            snprintf(buf, sizeof(buf), "f%u", t->width);
            ST_append_to_builder(sb, buf);
            break;
        case ST_TY_UNTYPED_INT:
            ST_append_to_builder(sb, "untyped int");
            break;
        case ST_TY_UNTYPED_FLOAT:
            ST_append_to_builder(sb, "untyped float");
            break;
        case ST_TY_PTR:
            ST_append_to_builder(sb, "*");
            ST_ty_dump(sb, t->inner);
            break;
        case ST_TY_ARRAY:
            snprintf(buf, sizeof(buf), "[%llu]", (unsigned long long)t->count);
            ST_append_to_builder(sb, buf);
            ST_ty_dump(sb, t->inner);
            break;
        case ST_TY_DYN_ARRAY:
            ST_append_to_builder(sb, "[..]");
            ST_ty_dump(sb, t->inner);
            break;
        case ST_TY_SLICE:
            ST_append_to_builder(sb, "[]");
            ST_ty_dump(sb, t->inner);
            break;
        case ST_TY_STRUCT:
        case ST_TY_ENUM:
        case ST_TY_TAG_UNION: {
            ST_string_t nm = t->decl && t->decl->display_name.len ? t->decl->display_name
                             : t->decl                            ? t->decl->name
                                                                   : (ST_string_t){0};
            if (nm.len) {
                for (u32 k = 0; k < nm.len; k++) {
                    ST_da_append(sb, nm.data[k]);
                }
            } else
                ST_append_to_builder(sb, "<anon>");
            break;
        }
        case ST_TY_FN:
            ST_append_to_builder(sb, "fn(");
            ST_forrange(0, t->params.count) {
                if (i)
                    ST_append_to_builder(sb, ", ");
                ST_ty_dump(sb, t->params.items[i]);
            }

            if (t->is_variadic)
                ST_append_to_builder(sb, t->params.count ? ", .." : ".. ");
            ST_append_to_builder(sb, ")");
            if (t->rets.count) {
                ST_append_to_builder(sb, "->");
                ST_forrange(0, t->rets.count) {
                    if (i)
                        ST_append_to_builder(sb, ", ");
                    ST_ty_dump(sb, t->rets.items[i]);
                }
            }
            break;
        case ST_TY_VALUE:
            break;
        case ST_TY_TYPEID:
            ST_append_to_builder(sb, "type");
            break;
        case ST_TY_COUNT:
            ST_assert(0);
            break;
    }
}

const char *ST_ty_cstr(ST_arena_t *a, ST_ty_t *t) {
    ST_sb_t sb = {0};
    ST_ty_dump(&sb, t);
    char *o = ST_arena_push(a, sb.count + 1);
    if (sb.count)
        memcpy(o, sb.items, sb.count);
    o[sb.count] = 0;
    free(sb.items);
    return o;
}

static void ST_ty_mangle_sb(ST_sb_t *sb, ST_ty_t *t) {
    if (t && t->kind == ST_TY_VALUE) {
        ST_ty_mangle_sb(sb, t->inner);
        char b[32];
        int n = snprintf(b, sizeof(b), "_%llx", (unsigned long long)t->count);
        for (int i = 0; i < n; i++)
            ST_da_append(sb, b[i]);
        return;
    }
    if (!t) {
        ST_append_to_builder(sb, "unc status :(");
        return;
    }

    char buf[256];
    switch (t->kind) {
        case ST_TY_VOID:
            ST_append_to_builder(sb, "void");
            break;

        case ST_TY_BOOL:
            ST_append_to_builder(sb, "bool");
            break;

        case ST_TY_CHAR:
            ST_append_to_builder(sb, "char");
            break;

        case ST_TY_STRING:
            ST_append_to_builder(sb, "string");
            break;

        case ST_TY_ANY:
            ST_append_to_builder(sb, "any");
            break;

        case ST_TY_INT:
            snprintf(buf, sizeof(buf), "%c%u", t->is_signed ? 'i' : 'u', t->width);
            ST_append_to_builder(sb, buf);
            break;

        case ST_TY_FLOAT:
            snprintf(buf, sizeof(buf), "f%u", t->width);
            ST_append_to_builder(sb, buf);
            break;

        case ST_TY_UNTYPED_INT:
            ST_append_to_builder(sb, "i32");
            break;

        case ST_TY_UNTYPED_FLOAT:
            ST_append_to_builder(sb, "f32");
            break;

        case ST_TY_PTR:
            ST_append_to_builder(sb, "p");
            ST_ty_mangle_sb(sb, t->inner);
            break;

        case ST_TY_ARRAY:
            snprintf(buf, sizeof(buf), "a%llu_", (unsigned long long)t->count);
            ST_append_to_builder(sb, buf);
            ST_ty_mangle_sb(sb, t->inner);
            break;

        case ST_TY_DYN_ARRAY:
            ST_append_to_builder(sb, "da_");
            ST_ty_mangle_sb(sb, t->inner);
            break;

        case ST_TY_SLICE:
            ST_append_to_builder(sb, "sl_");
            ST_ty_mangle_sb(sb, t->inner);
            break;

        case ST_TY_STRUCT:
        case ST_TY_TAG_UNION:
        case ST_TY_ENUM:
            if (t->decl && t->decl->name.len)
                for (u32 k = 0; k < t->decl->name.len; k++)
                    ST_da_append(sb, t->decl->name.data[k]);
            else
                ST_append_to_builder(sb, "anon");
            break;

        case ST_TY_FN:
            ST_append_to_builder(sb, "fn");
            ST_forrange(0, t->params.count) {
                ST_append_to_builder(sb, "_");
                ST_ty_mangle_sb(sb, t->params.items[i]);
            }
            if (t->rets.count) {
                ST_append_to_builder(sb, "_r");
                ST_forrange(0, t->rets.count) {
                    ST_append_to_builder(sb, "_");
                    ST_ty_mangle_sb(sb, t->rets.items[i]);
                }
            }
            break;
        case ST_TY_VALUE:
            break;
        case ST_TY_TYPEID:
            ST_append_to_builder(sb, "typeid");
            break;
        case ST_TY_COUNT:
            ST_assert(0);
            break;
    }
}

const char *ST_ty_mangle(ST_arena_t *a, ST_ty_t *t) {
    ST_sb_t sb = {0};
    ST_ty_mangle_sb(&sb, t);
    char *o = ST_arena_push(a, sb.count + 1);
    if (sb.count)
        memcpy(o, sb.items, sb.count);
    o[sb.count] = 0;
    free(sb.items);
    return o;
}

ST_string_t ST_ty_mangle_instance_name(ST_arena_t *a, ST_string_t base, ST_tys_t *args) {
    ST_sb_t sb = {0};
    ST_forrange(0, base.len) ST_da_append(&sb, base.data[i]);

    ST_forrange(0, args->count) {
        ST_da_append(&sb, '$');
        const char *m = ST_ty_mangle(a, args->items[i]);
        for (const char *c = m; *c; c++)
            ST_da_append(&sb, *c);
    }

    u8 *buf = ST_arena_push(a, sb.count);
    if (sb.count)
        memcpy(buf, sb.items, sb.count);
    free(sb.items);
    return (ST_string_t){.data = buf, .len = sb.count};
}
