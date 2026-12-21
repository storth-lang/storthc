#include "st_wasm.h"
#include "../middle/st_abi.h"
#include <math.h>
#include <stdarg.h>
#include <string.h>

const char *ST_wasm_op_name(u8 op) {
    switch (op) {
#define X(ident, byte, text)                                                                       \
    case byte:                                                                                     \
        return text;
        ST_WASM_OPCODES(X)
#undef X
        default:
            return NULL;
    }
}

const char *ST_wasm_fc_op_name(u32 sub) {
    switch (sub) {
#define X(ident, byte, text)                                                                       \
    case byte:                                                                                     \
        return text;
        ST_WASM_FC_OPCODES(X)
#undef X
        default:
            return NULL;
    }
}

// TODO: Use arena allocator for better performance
void ST_wasm_buf_free(ST_wasm_buf_t *b) {
    free(b->items);
    b->items = NULL;
    b->count = b->capacity = 0;
}

void ST_wasm_buf_u8(ST_wasm_buf_t *b, u8 v) {
    ST_da_append(b, v);
}

void ST_wasm_buf_bytes(ST_wasm_buf_t *b, const void *data, u32 n) {
    const u8 *p = data;
    for (u32 i = 0; i < n; i++)
        ST_da_append(b, p[i]);
}

void ST_wasm_buf_append(ST_wasm_buf_t *b, const ST_wasm_buf_t *other) {
    ST_wasm_buf_bytes(b, other->items, other->count);
}

void ST_wasm_buf_u64(ST_wasm_buf_t *b, u64 v) {
    do {
        u8 byte = (u8)(v & 0x7F);
        v >>= 7;
        if (v)
            byte |= 0x80;
        ST_wasm_buf_u8(b, byte);
    } while (v);
}

void ST_wasm_buf_u32(ST_wasm_buf_t *b, u32 v) {
    ST_wasm_buf_u64(b, v);
}

void ST_wasm_buf_s64(ST_wasm_buf_t *b, i64 v) {
    for (;;) {
        u8 byte = (u8)(v & 0x7F);
        v >>= 7; // arithmetic shift on every target we care about
        b8 done = (v == 0 && !(byte & 0x40)) || (v == -1 && (byte & 0x40));
        if (!done)
            byte |= 0x80;
        ST_wasm_buf_u8(b, byte);
        if (done)
            break;
    }
}

void ST_wasm_buf_s32(ST_wasm_buf_t *b, i32 v) {
    ST_wasm_buf_s64(b, v);
}

void ST_wasm_buf_f32(ST_wasm_buf_t *b, f32 v) {
    u32 bits;
    memcpy(&bits, &v, sizeof(bits));
    for (u32 i = 0; i < 4; i++)
        ST_wasm_buf_u8(b, (u8)(bits >> (8 * i)));
}

void ST_wasm_buf_f64(ST_wasm_buf_t *b, f64 v) {
    u64 bits;
    memcpy(&bits, &v, sizeof(bits));
    for (u32 i = 0; i < 8; i++)
        ST_wasm_buf_u8(b, (u8)(bits >> (8 * i)));
}

void ST_wasm_buf_name(ST_wasm_buf_t *b, const char *s, u32 len) {
    ST_wasm_buf_u32(b, len);
    ST_wasm_buf_bytes(b, s, len);
}

void ST_wasm_op(ST_wasm_buf_t *b, ST_wasm_op_t op) {
    ST_wasm_buf_u8(b, (u8)op);
}

void ST_wasm_op_idx(ST_wasm_buf_t *b, ST_wasm_op_t op, u32 idx) {
    ST_wasm_buf_u8(b, (u8)op);
    ST_wasm_buf_u32(b, idx);
}

void ST_wasm_op_fc(ST_wasm_buf_t *b, ST_wasm_fc_op_t sub) {
    ST_wasm_buf_u8(b, ST_WASM_PREFIX_FC);
    ST_wasm_buf_u32(b, (u32)sub);
}

void ST_wasm_op_i32(ST_wasm_buf_t *b, i32 v) {
    ST_wasm_buf_u8(b, ST_WASM_OP_I32_CONST);
    ST_wasm_buf_s32(b, v);
}

void ST_wasm_op_i64(ST_wasm_buf_t *b, i64 v) {
    ST_wasm_buf_u8(b, ST_WASM_OP_I64_CONST);
    ST_wasm_buf_s64(b, v);
}

void ST_wasm_op_f32(ST_wasm_buf_t *b, f32 v) {
    ST_wasm_buf_u8(b, ST_WASM_OP_F32_CONST);
    ST_wasm_buf_f32(b, v);
}

void ST_wasm_op_f64(ST_wasm_buf_t *b, f64 v) {
    ST_wasm_buf_u8(b, ST_WASM_OP_F64_CONST);
    ST_wasm_buf_f64(b, v);
}

void ST_wasm_op_mem(ST_wasm_buf_t *b, ST_wasm_op_t op, u32 align_log2, u32 offset) {
    ST_wasm_buf_u8(b, (u8)op);
    ST_wasm_buf_u32(b, align_log2);
    ST_wasm_buf_u32(b, offset);
}

void ST_wasm_op_block(ST_wasm_buf_t *b, ST_wasm_op_t op, u8 blocktype) {
    ST_wasm_buf_u8(b, (u8)op);
    ST_wasm_buf_u8(b, blocktype);
}

void ST_wasm_op_call_indirect(ST_wasm_buf_t *b, u32 type_idx, u32 table_idx) {
    ST_wasm_buf_u8(b, ST_WASM_OP_CALL_INDIRECT);
    ST_wasm_buf_u32(b, type_idx);
    ST_wasm_buf_u32(b, table_idx);
}

void ST_wasm_op_br_table(ST_wasm_buf_t *b, const u32 *labels, u32 n, u32 dflt) {
    ST_wasm_buf_u8(b, ST_WASM_OP_BR_TABLE);
    ST_wasm_buf_u32(b, n);
    for (u32 i = 0; i < n; i++)
        ST_wasm_buf_u32(b, labels[i]);
    ST_wasm_buf_u32(b, dflt);
}

static char *st_wasm_strdup(const char *s) {
    size_t n = strlen(s);
    char *p = malloc(n + 1);
    memcpy(p, s, n + 1);
    return p;
}

#define ST_WASM_GROW(arr, count)                                                                   \
    do {                                                                                           \
        (arr) = realloc((arr), sizeof(*(arr)) * ((size_t)(count) + 1));                            \
    } while (0)

void ST_wasm_module_init(ST_wasm_module_t *m) {
    memset(m, 0, sizeof(*m));
}

void ST_wasm_module_free(ST_wasm_module_t *m) {
    for (u32 i = 0; i < m->n_types; i++) {
        free(m->types[i].params);
        free(m->types[i].results);
    }
    free(m->types);
    for (u32 i = 0; i < m->n_imports; i++) {
        free(m->imports[i].module);
        free(m->imports[i].name);
    }
    free(m->imports);
    for (u32 i = 0; i < m->n_funcs; i++) {
        ST_wasm_buf_free(&m->funcs[i].body);
        free(m->funcs[i].name);
    }
    free(m->funcs);
    for (u32 i = 0; i < m->n_exports; i++)
        free(m->exports[i].name);
    free(m->exports);
    free(m->globals);
    for (u32 i = 0; i < m->n_datas; i++)
        ST_wasm_buf_free(&m->datas[i].bytes);
    free(m->datas);
    for (u32 i = 0; i < m->n_elems; i++)
        free(m->elems[i].funcs);
    free(m->elems);
    memset(m, 0, sizeof(*m));
}

u32 ST_wasm_add_type(ST_wasm_module_t *m, const u8 *params, u32 n_params, const u8 *results,
                     u32 n_results) {
    for (u32 i = 0; i < m->n_types; i++) {
        ST_wasm_functype_t *t = &m->types[i];
        if (t->n_params == n_params && t->n_results == n_results &&
            (n_params == 0 || memcmp(t->params, params, n_params) == 0) &&
            (n_results == 0 || memcmp(t->results, results, n_results) == 0))
            return i;
    }
    ST_WASM_GROW(m->types, m->n_types);
    ST_wasm_functype_t *t = &m->types[m->n_types];
    t->n_params = n_params;
    t->n_results = n_results;
    t->params = malloc(n_params ? n_params : 1);
    t->results = malloc(n_results ? n_results : 1);
    if (n_params)
        memcpy(t->params, params, n_params);
    if (n_results)
        memcpy(t->results, results, n_results);
    return m->n_types++;
}

u32 ST_wasm_add_import_func(ST_wasm_module_t *m, const char *module, const char *name,
                            u32 type_idx) {
    ST_assert(m->n_funcs == 0 && "function imports must come before defined functions");
    ST_WASM_GROW(m->imports, m->n_imports);
    ST_wasm_import_t *im = &m->imports[m->n_imports];
    im->module = st_wasm_strdup(module);
    im->name = st_wasm_strdup(name);
    im->type_idx = type_idx;
    return m->n_imports++;
}

u32 ST_wasm_add_func(ST_wasm_module_t *m, u32 type_idx, const u8 *locals, u32 n_locals,
                     const ST_wasm_buf_t *code, const char *debug_name) {
    ST_WASM_GROW(m->funcs, m->n_funcs);
    ST_wasm_func_t *f = &m->funcs[m->n_funcs];
    memset(f, 0, sizeof(*f));
    f->type_idx = type_idx;
    f->name = debug_name ? st_wasm_strdup(debug_name) : NULL;

    // locals: vec(count, valtype), run length encoded
    u32 runs = 0;
    for (u32 i = 0; i < n_locals; i++)
        if (i == 0 || locals[i] != locals[i - 1])
            runs++;
    ST_wasm_buf_u32(&f->body, runs);
    for (u32 i = 0; i < n_locals;) {
        u32 j = i;
        while (j < n_locals && locals[j] == locals[i])
            j++;
        ST_wasm_buf_u32(&f->body, j - i);
        ST_wasm_buf_u8(&f->body, locals[i]);
        i = j;
    }
    ST_wasm_buf_append(&f->body, code);
    return m->n_imports + m->n_funcs++;
}

u32 ST_wasm_add_global(ST_wasm_module_t *m, u8 valtype, b8 is_mutable, i64 init) {
    ST_WASM_GROW(m->globals, m->n_globals);
    m->globals[m->n_globals] = (ST_wasm_global_t){valtype, is_mutable, init};
    return m->n_globals++;
}

void ST_wasm_add_export(ST_wasm_module_t *m, const char *name, ST_wasm_extkind_t kind, u32 idx) {
    ST_WASM_GROW(m->exports, m->n_exports);
    m->exports[m->n_exports++] = (ST_wasm_export_t){st_wasm_strdup(name), (u8)kind, idx};
}

void ST_wasm_set_memory(ST_wasm_module_t *m, u32 min_pages, u32 max_pages) {
    m->has_memory = 1;
    m->mem_min = min_pages;
    m->mem_max = max_pages;
}

void ST_wasm_set_table(ST_wasm_module_t *m, u32 min_entries) {
    m->has_table = 1;
    m->table_min = min_entries;
}

void ST_wasm_add_elem(ST_wasm_module_t *m, u32 table_offset, const u32 *funcs, u32 count) {
    ST_WASM_GROW(m->elems, m->n_elems);
    ST_wasm_elem_t *e = &m->elems[m->n_elems++];
    e->offset = table_offset;
    e->count = count;
    e->funcs = malloc(sizeof(u32) * (count ? count : 1));
    if (count)
        memcpy(e->funcs, funcs, sizeof(u32) * count);
}

void ST_wasm_add_data(ST_wasm_module_t *m, u32 offset, const void *bytes, u32 len) {
    ST_WASM_GROW(m->datas, m->n_datas);
    ST_wasm_data_t *d = &m->datas[m->n_datas++];
    memset(d, 0, sizeof(*d));
    d->offset = offset;
    ST_wasm_buf_bytes(&d->bytes, bytes, len);
}

void ST_wasm_set_start(ST_wasm_module_t *m, u32 func_idx) {
    m->has_start = 1;
    m->start_func = func_idx;
}

// Appends 'id | size | payload' and frees the payload.
static void st_wasm_section(ST_wasm_buf_t *out, ST_wasm_section_t id, ST_wasm_buf_t *payload) {
    ST_wasm_buf_u8(out, (u8)id);
    ST_wasm_buf_u32(out, payload->count);
    ST_wasm_buf_append(out, payload);
    ST_wasm_buf_free(payload);
}

static void st_wasm_const_expr(ST_wasm_buf_t *b, u8 valtype, i64 v) {
    if (valtype == ST_WASM_I64)
        ST_wasm_op_i64(b, v);
    else
        ST_wasm_op_i32(b, (i32)v);
    ST_wasm_op(b, ST_WASM_OP_END);
}

void ST_wasm_module_encode(ST_wasm_module_t *m, ST_wasm_buf_t *out) {
    for (u32 i = 0; i < 4; i++)
        ST_wasm_buf_u8(out, (u8)(ST_WASM_MAGIC >> (8 * i)));
    for (u32 i = 0; i < 4; i++)
        ST_wasm_buf_u8(out, (u8)(ST_WASM_VERSION >> (8 * i)));

    ST_wasm_buf_t s = {0};

    if (m->n_types) {
        ST_wasm_buf_u32(&s, m->n_types);
        for (u32 i = 0; i < m->n_types; i++) {
            ST_wasm_functype_t *t = &m->types[i];
            ST_wasm_buf_u8(&s, ST_WASM_FUNC_TYPE_FORM);
            ST_wasm_buf_u32(&s, t->n_params);
            ST_wasm_buf_bytes(&s, t->params, t->n_params);
            ST_wasm_buf_u32(&s, t->n_results);
            ST_wasm_buf_bytes(&s, t->results, t->n_results);
        }
        st_wasm_section(out, ST_WASM_SEC_TYPE, &s);
    }

    if (m->n_imports) {
        ST_wasm_buf_u32(&s, m->n_imports);
        for (u32 i = 0; i < m->n_imports; i++) {
            ST_wasm_import_t *im = &m->imports[i];
            ST_wasm_buf_name(&s, im->module, (u32)strlen(im->module));
            ST_wasm_buf_name(&s, im->name, (u32)strlen(im->name));
            ST_wasm_buf_u8(&s, ST_WASM_EXT_FUNC);
            ST_wasm_buf_u32(&s, im->type_idx);
        }
        st_wasm_section(out, ST_WASM_SEC_IMPORT, &s);
    }

    if (m->n_funcs) {
        ST_wasm_buf_u32(&s, m->n_funcs);
        for (u32 i = 0; i < m->n_funcs; i++)
            ST_wasm_buf_u32(&s, m->funcs[i].type_idx);
        st_wasm_section(out, ST_WASM_SEC_FUNCTION, &s);
    }

    if (m->has_table) {
        ST_wasm_buf_u32(&s, 1);
        ST_wasm_buf_u8(&s, ST_WASM_FUNCREF);
        ST_wasm_buf_u8(&s, 0x01); // limits with a maximum
        ST_wasm_buf_u32(&s, m->table_min);
        ST_wasm_buf_u32(&s, m->table_min);
        st_wasm_section(out, ST_WASM_SEC_TABLE, &s);
    }

    if (m->has_memory) {
        ST_wasm_buf_u32(&s, 1);
        if (m->mem_max) {
            ST_wasm_buf_u8(&s, 0x01);
            ST_wasm_buf_u32(&s, m->mem_min);
            ST_wasm_buf_u32(&s, m->mem_max);
        } else {
            ST_wasm_buf_u8(&s, 0x00);
            ST_wasm_buf_u32(&s, m->mem_min);
        }
        st_wasm_section(out, ST_WASM_SEC_MEMORY, &s);
    }

    if (m->n_globals) {
        ST_wasm_buf_u32(&s, m->n_globals);
        for (u32 i = 0; i < m->n_globals; i++) {
            ST_wasm_global_t *g = &m->globals[i];
            ST_wasm_buf_u8(&s, g->type);
            ST_wasm_buf_u8(&s, g->is_mutable ? 1 : 0);
            st_wasm_const_expr(&s, g->type, g->init);
        }
        st_wasm_section(out, ST_WASM_SEC_GLOBAL, &s);
    }

    if (m->n_exports) {
        ST_wasm_buf_u32(&s, m->n_exports);
        for (u32 i = 0; i < m->n_exports; i++) {
            ST_wasm_export_t *e = &m->exports[i];
            ST_wasm_buf_name(&s, e->name, (u32)strlen(e->name));
            ST_wasm_buf_u8(&s, e->kind);
            ST_wasm_buf_u32(&s, e->idx);
        }
        st_wasm_section(out, ST_WASM_SEC_EXPORT, &s);
    }

    if (m->has_start) {
        ST_wasm_buf_u32(&s, m->start_func);
        st_wasm_section(out, ST_WASM_SEC_START, &s);
    }

    if (m->n_elems) {
        ST_wasm_buf_u32(&s, m->n_elems);
        for (u32 i = 0; i < m->n_elems; i++) {
            ST_wasm_elem_t *e = &m->elems[i];
            ST_wasm_buf_u32(&s, 0); // active, table 0, funcref, vec(funcidx)
            ST_wasm_op_i32(&s, (i32)e->offset);
            ST_wasm_op(&s, ST_WASM_OP_END);
            ST_wasm_buf_u32(&s, e->count);
            for (u32 k = 0; k < e->count; k++)
                ST_wasm_buf_u32(&s, e->funcs[k]);
        }
        st_wasm_section(out, ST_WASM_SEC_ELEMENT, &s);
    }

    if (m->n_funcs) {
        ST_wasm_buf_u32(&s, m->n_funcs);
        for (u32 i = 0; i < m->n_funcs; i++) {
            ST_wasm_buf_u32(&s, m->funcs[i].body.count);
            ST_wasm_buf_append(&s, &m->funcs[i].body);
        }
        st_wasm_section(out, ST_WASM_SEC_CODE, &s);
    }

    if (m->n_datas) {
        ST_wasm_buf_u32(&s, m->n_datas);
        for (u32 i = 0; i < m->n_datas; i++) {
            ST_wasm_data_t *d = &m->datas[i];
            ST_wasm_buf_u32(&s, 0); // active, memory 0
            ST_wasm_op_i32(&s, (i32)d->offset);
            ST_wasm_op(&s, ST_WASM_OP_END);
            ST_wasm_buf_u32(&s, d->bytes.count);
            ST_wasm_buf_append(&s, &d->bytes);
        }
        st_wasm_section(out, ST_WASM_SEC_DATA, &s);
    }

    if (m->emit_names) {
        // custom section "name" -> function names subsection (ids ascending, imports first)
        ST_wasm_buf_t names = {0};
        u32 n_named = 0;
        for (u32 i = 0; i < m->n_imports; i++)
            n_named++;
        for (u32 i = 0; i < m->n_funcs; i++)
            if (m->funcs[i].name)
                n_named++;
        if (n_named) {
            ST_wasm_buf_t sub = {0};
            ST_wasm_buf_u32(&sub, n_named);
            for (u32 i = 0; i < m->n_imports; i++) {
                ST_wasm_buf_u32(&sub, i);
                ST_wasm_buf_name(&sub, m->imports[i].name, (u32)strlen(m->imports[i].name));
            }
            for (u32 i = 0; i < m->n_funcs; i++) {
                if (!m->funcs[i].name)
                    continue;
                ST_wasm_buf_u32(&sub, m->n_imports + i);
                ST_wasm_buf_name(&sub, m->funcs[i].name, (u32)strlen(m->funcs[i].name));
            }
            ST_wasm_buf_name(&names, "name", 4);
            ST_wasm_buf_u8(&names, ST_WASM_NAME_FUNCTION);
            ST_wasm_buf_u32(&names, sub.count);
            ST_wasm_buf_append(&names, &sub);
            ST_wasm_buf_free(&sub);
            st_wasm_section(out, ST_WASM_SEC_CUSTOM, &names);
        }
    }
}

// Layer 2: IR -> WASM
//
// Calling convention (internal, and also what indirect calls use; exports and imports present
// the declared 32 bit types through adapters, see "32 bit module boundary" below):
//   - one WASM parameter per ST_IR_PARAM / call argument, in order: i64 for integers and
//     pointers, f32/f64 for floats (f32 only when the IR type is 4 bytes wide, converted at the
//     boundary exactly like the SysV backend does with cvtsd2ss).
//   - results follow the x86 backend's "slots": 0, 1 or 2 8-byte slots come back as WASM
//     multi-value results. More than 2 slots is returned through a hidden i64 pointer that is
//     passed as the *first* parameter; slot i is stored at [ptr + 8*i].
//   - after a call that produced >= 2 slots the results are also spilled into a per call
//     buffer in the caller's frame, which is where ST_IR_EXTRACT_OP reads them from.
//
// Memory map (all addresses fit in 32 bits):
//   [0, 1024)                 reserved, reads as zero
//   [1024, data_end)          initialized data: strings, type info, initialized globals
//   [data_end, bss_end)       zero initialized globals (not part of the binary)
//   [stack_base, stack_top)   shadow stack, grows down from stack_top (WASM global 0)
//   [stack_top, ...)          free, exported as __heap_base (WASM global 1)

#define ST_WASM_DATA_BASE 1024u
#define ST_WASM_G_SP 0u
#define ST_WASM_G_HEAP_BASE 1u

ST_wasm_options_t ST_wasm_default_options(void) {
    ST_wasm_options_t o;
    o.stack_size = 1u << 20;
    o.extra_pages = 16;
    o.wasi = 1;
    o.export_memory = 1;
    o.export_table = 1;
    o.export_pub_fns = 1;
    o.names = 1;
    return o;
}

typedef struct {
    u8 *params;
    u32 n_params;
    u8 results[2];
    u32 n_results;
    u32 slots; // 8 byte return slots as counted by ST_abi_ret_slots
    b8 sret;   // slots > 2: hidden pointer is parameter 0
    b8 set;
    u32 type_idx;
} ST_wasm_sig_t;

typedef struct {
    ST_ir_fn_t *p;
    u32 i;
} ST_wasm_fnptr_t;

typedef struct {
    ST_ir_module_t *m;
    const ST_wasm_options_t *opt;
    ST_wasm_module_t wm;
    b8 failed;
    b8 emit_entry;

    u32 n_fns;
    ST_wasm_sig_t *sig;      // per IR function
    u32 *fn_idx;             // wasm function index per IR function (valid for imports and bodies)
    b8 *fn_import;           // IR function is imported (extern + referenced)
    b8 *fn_thunk;            // imported with a 32 bit signature, reached through a wide thunk
    u32 *fn_thunk_imp;       // wasm index of that real import (fn_idx holds the thunk)
    u32 *fn_tbl;             // table index, 0 if the function is never address-taken
    ST_wasm_fnptr_t *sorted; // pointer -> index lookup
    u32 n_table;             // number of address-taken functions

    u32 *str_hdr, *str_data;
    u32 *tinfo_addr;
    u32 *glob_addr;
    ST_wasm_buf_t data;
    u32 data_end, bss_end, scratch_addr, stack_base, stack_top;

    // runtime functions the IR calls by name that no IR function defines ('__st_bounds_fail',
    // 'st_string_eq'). Builtins get a body from this file, the rest become imports from "env".
    struct ST_wasm_rt_t {
        char *name;
        ST_wasm_sig_t sig;
        u32 idx;
        b8 builtin;
    } *rt;
    u32 n_rt;

    ST_ir_fn_t *main_fn;
    b8 main_wants_args;
    u32 imp_proc_exit, imp_args_sizes_get, imp_args_get;
} ST_wasm_gen_t;

static void st_wasm_error(ST_wasm_gen_t *g, ST_ir_fn_t *fn, const char *fmt, ...) {
    g->failed = 1;
    fprintf(stderr, "storthc: wasm backend: ");
    if (fn)
        fprintf(stderr, "in '" ST_sv_fmt "': ", ST_sv_args(fn->name));
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

static char *st_wasm_cstr(ST_string_t s) {
    char *p = malloc((size_t)s.len + 1);
    memcpy(p, s.data, s.len);
    p[s.len] = 0;
    return p;
}

static u32 st_wasm_align_up(u32 v, u32 a) {
    if (a <= 1)
        return v;
    return (v + a - 1) & ~(a - 1);
}

static ST_ir_inst_t *st_wasm_res(ST_ir_inst_t *v) {
    while (v && v->repl)
        v = v->repl;
    return v;
}

static b8 st_wasm_is_float(ST_ty_t *t) {
    return t && ST_ty_is_float(t);
}

static b8 st_wasm_is_void(ST_ty_t *t) {
    return !t || t->kind == ST_TY_VOID;
}

static b8 st_wasm_is_aggregate(ST_ty_t *t) {
    switch (t->kind) {
        case ST_TY_STRING:
        case ST_TY_ANY:
        case ST_TY_ARRAY:
        case ST_TY_DYN_ARRAY:
        case ST_TY_SLICE:
        case ST_TY_STRUCT:
        case ST_TY_TAG_UNION:
            return 1;
        default:
            return 0;
    }
}

// valtype used for an IR type at an ABI boundary
static u8 st_wasm_abi_vt(ST_ty_t *t) {
    if (st_wasm_is_float(t))
        return t->size == 4 ? ST_WASM_F32 : ST_WASM_F64;
    return ST_WASM_I64;
}

// valtype used for an IR value that lives in a local
static u8 st_wasm_local_vt(ST_ty_t *t) {
    return st_wasm_is_float(t) ? ST_WASM_F64 : ST_WASM_I64;
}

static void st_wasm_sig_free(ST_wasm_sig_t *s) {
    free(s->params);
    s->params = NULL;
}

static void st_wasm_sig_add_param(ST_wasm_sig_t *s, u8 vt) {
    s->params = realloc(s->params, (size_t)s->n_params + 1);
    s->params[s->n_params++] = vt;
}

static void st_wasm_sig_set_rets(ST_wasm_sig_t *s, const ST_tys_t *rets, ST_ty_t *fallback) {
    s->n_results = 0;
    if (!rets) {
        s->slots = st_wasm_is_void(fallback) ? 0 : 1;
        s->sret = 0;
        if (s->slots)
            s->results[s->n_results++] = st_wasm_abi_vt(fallback);
        return;
    }
    s->slots = ST_abi_ret_slots(rets);
    s->sret = ST_abi_ret_is_indirect(s->slots);
    if (s->sret)
        return;
    for (u32 i = 0; i < rets->count; i++) {
        ST_ty_t *t = rets->items[i];
        if (!t) {
            s->results[s->n_results++] = ST_WASM_I64;
            continue;
        }
        u32 n = (t->size + 7u) / 8u;
        for (u32 p = 0; p < n && s->n_results < 2; p++) {
            u8 k;
            if (st_wasm_is_aggregate(t))
                k = ST_abi_part_kind(t, p) == ST_ABI_PART_F64 ? ST_WASM_F64 : ST_WASM_I64;
            else
                k = p == 0 ? st_wasm_abi_vt(t) : ST_WASM_I64;
            s->results[s->n_results++] = k;
        }
    }
}

static void st_wasm_sig_finish(ST_wasm_gen_t *g, ST_wasm_sig_t *s) {
    // the hidden return pointer goes first
    u8 *all = malloc((size_t)s->n_params + 1);
    u32 n = 0;
    if (s->sret)
        all[n++] = ST_WASM_I64;
    for (u32 i = 0; i < s->n_params; i++)
        all[n++] = s->params[i];
    s->type_idx = ST_wasm_add_type(&g->wm, all, n, s->results, s->n_results);
    free(all);
    s->set = 1;
}

// signature of a function with a body, from its PARAM instructions
static void st_wasm_sig_from_body(ST_wasm_gen_t *g, ST_ir_fn_t *fn, ST_wasm_sig_t *s) {
    memset(s, 0, sizeof(*s));
    st_wasm_sig_set_rets(s, fn->ty ? &fn->ty->rets : NULL, NULL);
    for (u32 b = 0; b < fn->blocks.count; b++)
        for (ST_ir_inst_t *in = fn->blocks.items[b]->first; in; in = in->next)
            if (!in->removed && in->kind == ST_IR_PARAM)
                st_wasm_sig_add_param(s, st_wasm_abi_vt(in->ty));
    st_wasm_sig_finish(g, s);
}

static ST_ty_t *st_wasm_call_fn_ty(ST_ir_inst_t *in, ST_ir_fn_t *callee) {
    if (in->kind == ST_IR_CALL_INDIRECT)
        return in->call_ind.fn_ty;
    return callee ? callee->ty : NULL;
}

// signature as seen from a call site (externs and indirect calls have no body to ask)
static void st_wasm_sig_from_call(ST_wasm_gen_t *g, ST_ir_inst_t *in, ST_ir_fn_t *callee,
                                  ST_wasm_sig_t *s) {
    memset(s, 0, sizeof(*s));
    ST_ty_t *fty = st_wasm_call_fn_ty(in, callee);
    st_wasm_sig_set_rets(s, fty && fty->kind == ST_TY_FN ? &fty->rets : NULL, in->ty);
    ST_ir_insts_t *args = in->kind == ST_IR_CALL ? &in->call.args : &in->call_ind.args;
    for (u32 i = 0; i < args->count; i++) {
        ST_ir_inst_t *a = st_wasm_res(args->items[i]);
        st_wasm_sig_add_param(s, a && a->kind != ST_IR_MEM_ARG ? st_wasm_abi_vt(a->ty)
                                                              : ST_WASM_I64);
    }
    st_wasm_sig_finish(g, s);
}

// signature of a function that is only ever referenced by address (no call site to look at)
static void st_wasm_sig_from_fn_ty(ST_wasm_gen_t *g, ST_ir_fn_t *fn, ST_wasm_sig_t *s) {
    memset(s, 0, sizeof(*s));
    st_wasm_sig_set_rets(s, fn->ty ? &fn->ty->rets : NULL, NULL);
    if (fn->ty)
        for (u32 i = 0; i < fn->ty->params.count; i++)
            st_wasm_sig_add_param(s, st_wasm_abi_vt(fn->ty->params.items[i]));
    st_wasm_sig_finish(g, s);
}

// ---------------------------------------------------------------------------------------------
// 32 bit module boundary
// ---------------------------------------------------------------------------------------------
// Internally every integer and pointer is an i64 (see the calling convention above). That is an
// implementation detail the outside world should not see: the memory is a 32 bit memory, so a
// host (JS) deals in 32 bit addresses and table indices, and a function declared with 'i32'
// parameters must be callable with plain JS numbers. So the two places where code crosses the
// module boundary get a thin adapter that works from the *declared* Storth types:
//   - exports: a wrapper with the narrow signature that widens its arguments and calls the
//     internal function (st_wasm_emit_export_wrapper);
//   - imports: the real import has the narrow signature and an internal thunk with the wide
//     one wraps/widens around it (st_wasm_emit_import_thunk).
// Everything else (direct calls, function pointers, the table) keeps using the wide ABI.
//
// What is narrowed: int/bool/char/enum of up to 4 bytes, pointers and function pointers (a table
// index), the hidden return pointer, and for imports the aggregates that the wasm32 C ABI
// passes by pointer (see ST_ABI_WASM32). i64/u64 and floats stay as they are (f32 already is
// f32 at every ABI boundary). A small aggregate that an import returns comes back through a
// buffer on the shadow stack, which is what the wasm C ABI calls 'sret'.

// int/bool/char/enum of at most 4 bytes
static b8 st_wasm_narrow_scalar(ST_ty_t *t) {
    if (!t || t->size < 1 || t->size > 4)
        return 0;
    switch (t->kind) {
        case ST_TY_INT:
        case ST_TY_BOOL:
        case ST_TY_CHAR:
        case ST_TY_ENUM:
            return 1;
        default:
            return 0;
    }
}

static b8 st_wasm_signed_scalar(ST_ty_t *t) {
    return t && (t->kind == ST_TY_INT || t->kind == ST_TY_ENUM) && t->is_signed;
}

// addresses and table indices, which are 32 bit values on the host side
static b8 st_wasm_pointer_like(ST_ty_t *t) {
    return t && (t->kind == ST_TY_PTR || t->kind == ST_TY_FN);
}

static b8 st_wasm_boundary_i32(ST_ty_t *t) {
    return st_wasm_narrow_scalar(t) || st_wasm_pointer_like(t);
}

// aggregates that an extern receives/returns through memory under the wasm32 ABI
static b8 st_wasm_c_aggregate(ST_ty_t *t) {
    if (!t)
        return 0;
    switch (t->kind) {
        case ST_TY_STRUCT:
        case ST_TY_TAG_UNION:
        case ST_TY_ARRAY:
        case ST_TY_DYN_ARRAY:
        case ST_TY_SLICE:
            return 1;
        default:
            return 0;
    }
}

// Declared parameters must map 1:1 to wasm parameters (no string expansion) for a position to be
// matched with its declared type. The hidden return pointer is not part of 'params'.
static b8 st_wasm_params_map_1to1(ST_ir_fn_t *fn, const ST_wasm_sig_t *wide) {
    return fn->ty && fn->ty->kind == ST_TY_FN && !fn->is_variadic && !fn->ty->is_variadic &&
           fn->ty->params.count == wide->n_params;
}

// j indexes the declared parameters (== wide->params, so without the hidden pointer)
static b8 st_wasm_param_is_narrow(ST_ir_fn_t *fn, const ST_wasm_sig_t *wide, u32 j) {
    if (!st_wasm_params_map_1to1(fn, wide) || wide->params[j] != ST_WASM_I64)
        return 0;
    ST_ty_t *t = fn->ty->params.items[j];
    return st_wasm_boundary_i32(t) || (fn->is_extern && st_wasm_c_aggregate(t));
}

static b8 st_wasm_ret_is_narrow(ST_ir_fn_t *fn, const ST_wasm_sig_t *wide) {
    return fn->ty && fn->ty->kind == ST_TY_FN && !wide->sret && fn->ty->rets.count == 1 &&
           wide->n_results == 1 && wide->results[0] == ST_WASM_I64 &&
           st_wasm_boundary_i32(fn->ty->rets.items[0]);
}

// an import that returns a small aggregate: the host gets a pointer to fill in instead
static b8 st_wasm_ret_is_buffered(ST_ir_fn_t *fn, const ST_wasm_sig_t *wide) {
    return fn->is_extern && fn->ty && fn->ty->kind == ST_TY_FN && !wide->sret &&
           fn->ty->rets.count == 1 && st_wasm_c_aggregate(fn->ty->rets.items[0]) &&
           wide->n_results >= 1 && wide->n_results <= 2;
}

static b8 st_wasm_has_narrow(ST_ir_fn_t *fn, const ST_wasm_sig_t *wide) {
    if (wide->sret || st_wasm_ret_is_narrow(fn, wide) || st_wasm_ret_is_buffered(fn, wide))
        return 1;
    for (u32 j = 0; j < wide->n_params; j++)
        if (st_wasm_param_is_narrow(fn, wide, j))
            return 1;
    return 0;
}

// Only a plain extern gets the narrow signature: not variadic (every call shape of those is
// its own import, and a host cannot be asked for a Number in one and a BigInt in another), and
// not one that already has such differently typed imports of the same name.
static b8 st_wasm_import_narrowable(ST_wasm_gen_t *g, ST_ir_fn_t *fn, const ST_wasm_sig_t *wide) {
    if (!st_wasm_params_map_1to1(fn, wide))
        return 0;
    for (u32 r = 0; r < g->n_rt; r++)
        if (ST_string_eq_cstr(fn->name, g->rt[r].name))
            return 0;
    return st_wasm_has_narrow(fn, wide);
}

// type index of the narrow variant of 'wide'
static u32 st_wasm_narrow_type(ST_wasm_gen_t *g, ST_ir_fn_t *fn, const ST_wasm_sig_t *wide) {
    b8 buffered = st_wasm_ret_is_buffered(fn, wide);
    u8 *params = malloc((size_t)wide->n_params + 2);
    u32 n = 0;
    if (buffered || wide->sret)
        params[n++] = ST_WASM_I32;
    for (u32 j = 0; j < wide->n_params; j++)
        params[n++] = st_wasm_param_is_narrow(fn, wide, j) ? ST_WASM_I32 : wide->params[j];
    u8 results[2] = {wide->results[0], wide->results[1]};
    u32 n_results = wide->n_results;
    if (buffered)
        n_results = 0;
    else if (st_wasm_ret_is_narrow(fn, wide))
        results[0] = ST_WASM_I32;
    u32 idx = ST_wasm_add_type(&g->wm, params, n, results, n_results);
    free(params);
    return idx;
}

// [i32] -> [i64] holding the value normalized to 't', which is the invariant every i64 local of
// a narrow integer keeps (sign extended when signed, zero extended otherwise). The incoming
// i32 is not trusted to fit the declared width: JS happily passes 300 for a 'u8'. Pointers,
// aggregates passed by pointer and the hidden return pointer (t == NULL) are plain addresses.
static void st_wasm_widen_i32(ST_wasm_buf_t *c, ST_ty_t *t) {
    b8 narrow = st_wasm_narrow_scalar(t);
    b8 sgn = st_wasm_signed_scalar(t);
    if (narrow && t->kind == ST_TY_BOOL) {
        ST_wasm_op(c, ST_WASM_OP_I32_EQZ);
        ST_wasm_op(c, ST_WASM_OP_I32_EQZ);
    }
    ST_wasm_op(c, sgn ? ST_WASM_OP_I64_EXTEND_I32_S : ST_WASM_OP_I64_EXTEND_I32_U);
    if (!narrow)
        return;
    if (t->size == 1) {
        if (sgn)
            ST_wasm_op(c, ST_WASM_OP_I64_EXTEND8_S);
        else if (t->kind != ST_TY_BOOL) {
            ST_wasm_op_i64(c, 0xFF);
            ST_wasm_op(c, ST_WASM_OP_I64_AND);
        }
    } else if (t->size == 2) {
        if (sgn)
            ST_wasm_op(c, ST_WASM_OP_I64_EXTEND16_S);
        else {
            ST_wasm_op_i64(c, 0xFFFF);
            ST_wasm_op(c, ST_WASM_OP_I64_AND);
        }
    }
}

// narrow wrapper around the internal function 'fi'; returns its wasm index
static u32 st_wasm_emit_export_wrapper(ST_wasm_gen_t *g, u32 fi) {
    ST_ir_fn_t *fn = g->m->fns.items[fi];
    const ST_wasm_sig_t *w = &g->sig[fi];
    u32 ty = st_wasm_narrow_type(g, fn, w);
    ST_wasm_buf_t c = {0};
    u32 h = w->sret ? 1u : 0u;
    if (h) {
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 0);
        st_wasm_widen_i32(&c, NULL);
    }
    for (u32 j = 0; j < w->n_params; j++) {
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, h + j);
        if (st_wasm_param_is_narrow(fn, w, j))
            st_wasm_widen_i32(&c, fn->ty->params.items[j]);
    }
    ST_wasm_op_idx(&c, ST_WASM_OP_CALL, g->fn_idx[fi]);
    if (st_wasm_ret_is_narrow(fn, w))
        ST_wasm_op(&c, ST_WASM_OP_I32_WRAP_I64);
    ST_wasm_op(&c, ST_WASM_OP_END);
    char *name = st_wasm_cstr(fn->name);
    u32 idx = ST_wasm_add_func(&g->wm, ty, NULL, 0, &c, name);
    free(name);
    ST_wasm_buf_free(&c);
    return idx;
}

// wide function that forwards to the narrow import 'g->fn_thunk_imp[fi]'
static void st_wasm_emit_import_thunk(ST_wasm_gen_t *g, u32 fi) {
    ST_ir_fn_t *fn = g->m->fns.items[fi];
    const ST_wasm_sig_t *w = &g->sig[fi];
    b8 buffered = st_wasm_ret_is_buffered(fn, w);
    u32 h = w->sret ? 1u : 0u;
    u32 fp = h + w->n_params; // i32 local holding the result buffer
    u8 locals[1] = {ST_WASM_I32};
    ST_wasm_buf_t c = {0};
    const u32 buf_size = 16; // at most two 8 byte slots
    if (buffered) {
        ST_wasm_op_idx(&c, ST_WASM_OP_GLOBAL_GET, ST_WASM_G_SP);
        ST_wasm_op_i32(&c, (i32)buf_size);
        ST_wasm_op(&c, ST_WASM_OP_I32_SUB);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_TEE, fp);
        ST_wasm_op_idx(&c, ST_WASM_OP_GLOBAL_SET, ST_WASM_G_SP);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, fp);
    }
    if (h) {
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 0);
        ST_wasm_op(&c, ST_WASM_OP_I32_WRAP_I64);
    }
    for (u32 j = 0; j < w->n_params; j++) {
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, h + j);
        if (st_wasm_param_is_narrow(fn, w, j))
            ST_wasm_op(&c, ST_WASM_OP_I32_WRAP_I64);
    }
    ST_wasm_op_idx(&c, ST_WASM_OP_CALL, g->fn_thunk_imp[fi]);
    if (buffered) {
        for (u32 k = 0; k < w->n_results; k++) {
            ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, fp);
            ST_wasm_op_mem(&c,
                           w->results[k] == ST_WASM_F64 ? ST_WASM_OP_F64_LOAD : ST_WASM_OP_I64_LOAD,
                           3, 8 * k);
        }
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, fp);
        ST_wasm_op_i32(&c, (i32)buf_size);
        ST_wasm_op(&c, ST_WASM_OP_I32_ADD);
        ST_wasm_op_idx(&c, ST_WASM_OP_GLOBAL_SET, ST_WASM_G_SP);
    } else if (st_wasm_ret_is_narrow(fn, w)) {
        st_wasm_widen_i32(&c, fn->ty->rets.items[0]);
    }
    ST_wasm_op(&c, ST_WASM_OP_END);
    char *name = st_wasm_cstr(fn->name);
    u32 idx = ST_wasm_add_func(&g->wm, w->type_idx, locals, buffered ? 1 : 0, &c, name);
    free(name);
    ST_wasm_buf_free(&c);
    ST_assert(idx == g->fn_idx[fi]);
}

static b8 st_wasm_sig_same(const ST_wasm_sig_t *a, const ST_wasm_sig_t *b) {
    return a->type_idx == b->type_idx && a->sret == b->sret;
}

static int st_wasm_fnptr_cmp(const void *a, const void *b) {
    ST_ir_fn_t *x = ((const ST_wasm_fnptr_t *)a)->p;
    ST_ir_fn_t *y = ((const ST_wasm_fnptr_t *)b)->p;
    return x < y ? -1 : x > y ? 1 : 0;
}

static i32 st_wasm_fn_index(ST_wasm_gen_t *g, ST_ir_fn_t *fn) {
    if (!fn)
        return -1;
    ST_wasm_fnptr_t key = {fn, 0};
    ST_wasm_fnptr_t *hit = bsearch(&key, g->sorted, g->n_fns, sizeof(key), st_wasm_fnptr_cmp);
    return hit ? (i32)hit->i : -1;
}

static ST_ir_fn_t *st_wasm_callee(ST_wasm_gen_t *g, ST_ir_inst_t *in) {
    if (in->kind != ST_IR_CALL)
        return NULL;
    if (in->call.callee && st_wasm_fn_index(g, in->call.callee) >= 0)
        return in->call.callee;
    return ST_ir_module_find_fn(g->m, in->call.callee_name);
}

static u32 st_wasm_call_slots(ST_wasm_gen_t *g, ST_ir_inst_t *in) {
    ST_wasm_sig_t s;
    ST_ir_fn_t *callee = st_wasm_callee(g, in);
    ST_ty_t *fty = st_wasm_call_fn_ty(in, callee);
    memset(&s, 0, sizeof(s));
    st_wasm_sig_set_rets(&s, fty && fty->kind == ST_TY_FN ? &fty->rets : NULL, in->ty);
    return s.slots;
}

// SysV backend rule: first return value is float when the callee's first return type is
static b8 st_wasm_call_ret0_is_float(ST_wasm_gen_t *g, ST_ir_inst_t *in) {
    ST_ir_fn_t *callee = st_wasm_callee(g, in);
    ST_ty_t *fty = st_wasm_call_fn_ty(in, callee);
    if (fty && fty->kind == ST_TY_FN && fty->rets.count > 0 && fty->rets.items[0])
        return ST_ty_is_float(fty->rets.items[0]);
    return st_wasm_is_float(in->ty);
}

static b8 st_wasm_inst_has_value(ST_ir_inst_t *in) {
    if (in->removed)
        return 0;
    switch (in->kind) {
        case ST_IR_STORE:
        case ST_IR_MEMSET_ZERO:
        case ST_IR_MEM_ARG:
            return 0;
        default:
            return !st_wasm_is_void(in->ty);
    }
}

// One runtime entry per (name, signature): variadic C functions such as printf are imported
// once per distinct call signature, which WASM allows for the same host function
static i32 st_wasm_rt_find(ST_wasm_gen_t *g, ST_string_t name, u32 type_idx) {
    for (u32 i = 0; i < g->n_rt; i++)
        if (g->rt[i].sig.type_idx == type_idx && strlen(g->rt[i].name) == name.len &&
            !memcmp(g->rt[i].name, name.data, name.len))
            return (i32)i;
    return -1;
}

// registers the function called by 'in' under its call-site signature and returns its index
static i32 st_wasm_rt_ref(ST_wasm_gen_t *g, ST_string_t name, ST_ir_inst_t *in, ST_ir_fn_t *callee) {
    ST_wasm_sig_t seen;
    st_wasm_sig_from_call(g, in, callee, &seen);
    i32 r = st_wasm_rt_find(g, name, seen.type_idx);
    if (r >= 0) {
        st_wasm_sig_free(&seen);
        return r;
    }
    g->rt = realloc(g->rt, sizeof(*g->rt) * (g->n_rt + 1));
    r = (i32)g->n_rt++;
    g->rt[r].name = st_wasm_cstr(name);
    g->rt[r].sig = seen;
    g->rt[r].idx = 0;
    g->rt[r].builtin = !callee && !strcmp(g->rt[r].name, "st_string_eq");
    return r;
}

// bool st_string_eq(string *a, string *b): same length and same bytes
static void st_wasm_emit_string_eq(ST_wasm_gen_t *g, u32 rt) {
    ST_wasm_buf_t c = {0};
    // params: 0 a, 1 b (i64 pointers to {ptr,len}); locals: 2 pa, 3 la, 4 pb, 5 lb, 6 i
    u8 locals[5] = {ST_WASM_I32, ST_WASM_I32, ST_WASM_I32, ST_WASM_I32, ST_WASM_I32};
    for (u32 k = 0; k < 2; k++) {
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, k);
        ST_wasm_op(&c, ST_WASM_OP_I32_WRAP_I64);
        ST_wasm_op_mem(&c, ST_WASM_OP_I32_LOAD, 2, 0);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_SET, k ? 4 : 2);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, k);
        ST_wasm_op(&c, ST_WASM_OP_I32_WRAP_I64);
        ST_wasm_op_mem(&c, ST_WASM_OP_I32_LOAD, 2, 8);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_SET, k ? 5 : 3);
    }
    ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 3);
    ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 5);
    ST_wasm_op(&c, ST_WASM_OP_I32_NE);
    ST_wasm_op_block(&c, ST_WASM_OP_IF, ST_WASM_BLOCK_EMPTY);
    ST_wasm_op_i64(&c, 0);
    ST_wasm_op(&c, ST_WASM_OP_RETURN);
    ST_wasm_op(&c, ST_WASM_OP_END);
    ST_wasm_op_block(&c, ST_WASM_OP_LOOP, ST_WASM_BLOCK_EMPTY);
    ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 6);
    ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 3);
    ST_wasm_op(&c, ST_WASM_OP_I32_LT_U);
    ST_wasm_op_block(&c, ST_WASM_OP_IF, ST_WASM_BLOCK_EMPTY);
    ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 2);
    ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 6);
    ST_wasm_op(&c, ST_WASM_OP_I32_ADD);
    ST_wasm_op_mem(&c, ST_WASM_OP_I32_LOAD8_U, 0, 0);
    ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 4);
    ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 6);
    ST_wasm_op(&c, ST_WASM_OP_I32_ADD);
    ST_wasm_op_mem(&c, ST_WASM_OP_I32_LOAD8_U, 0, 0);
    ST_wasm_op(&c, ST_WASM_OP_I32_NE);
    ST_wasm_op_block(&c, ST_WASM_OP_IF, ST_WASM_BLOCK_EMPTY);
    ST_wasm_op_i64(&c, 0);
    ST_wasm_op(&c, ST_WASM_OP_RETURN);
    ST_wasm_op(&c, ST_WASM_OP_END);
    ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 6);
    ST_wasm_op_i32(&c, 1);
    ST_wasm_op(&c, ST_WASM_OP_I32_ADD);
    ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_SET, 6);
    ST_wasm_op_idx(&c, ST_WASM_OP_BR, 1);
    ST_wasm_op(&c, ST_WASM_OP_END);
    ST_wasm_op(&c, ST_WASM_OP_END);
    ST_wasm_op_i64(&c, 1);
    ST_wasm_op(&c, ST_WASM_OP_END);
    u32 idx = ST_wasm_add_func(&g->wm, g->rt[rt].sig.type_idx, locals, 5, &c, "st_string_eq");
    ST_assert(idx == g->rt[rt].idx);
    ST_wasm_buf_free(&c);
}

static u32 st_wasm_data_reserve(ST_wasm_gen_t *g, u32 size, u32 align) {
    u32 addr = st_wasm_align_up(g->data_end, align);
    u32 need = addr + size - ST_WASM_DATA_BASE;
    while (g->data.count < need)
        ST_wasm_buf_u8(&g->data, 0);
    g->data_end = addr + size;
    return addr;
}

static void st_wasm_data_put(ST_wasm_gen_t *g, u32 addr, u64 v, u32 size) {
    for (u32 i = 0; i < size; i++)
        g->data.items[addr - ST_WASM_DATA_BASE + i] = (u8)(v >> (8 * i));
}

static void st_wasm_data_scalar(ST_wasm_gen_t *g, u32 addr, u32 size, b8 is_float, i64 iv,
                                f64 fv) {
    if (is_float) {
        if (size == 4) {
            f32 f = (f32)fv;
            u32 bits;
            memcpy(&bits, &f, 4);
            st_wasm_data_put(g, addr, bits, 4);
        } else {
            u64 bits;
            memcpy(&bits, &fv, 8);
            st_wasm_data_put(g, addr, bits, 8);
        }
        return;
    }
    st_wasm_data_put(g, addr, (u64)iv, size >= 8 ? 8 : size);
}

static void st_wasm_layout_data(ST_wasm_gen_t *g) {
    ST_ir_module_t *m = g->m;
    g->data_end = ST_WASM_DATA_BASE;

    g->str_hdr = calloc(m->strs.count + 1, sizeof(u32));
    g->str_data = calloc(m->strs.count + 1, sizeof(u32));
    for (u32 i = 0; i < m->strs.count; i++) {
        ST_string_t s = m->strs.items[i];
        u32 d = st_wasm_data_reserve(g, s.len + 1, 1);
        memcpy(g->data.items + (d - ST_WASM_DATA_BASE), s.data, s.len);
        u32 h = st_wasm_data_reserve(g, 16, 8); // { ptr, len }
        st_wasm_data_put(g, h, d, 8);
        st_wasm_data_put(g, h + 8, s.len, 8);
        g->str_data[i] = d;
        g->str_hdr[i] = h;
    }

    // type info records: members table first (if any), then the 64 byte record
    g->tinfo_addr = calloc(m->tinfos.count + 1, sizeof(u32));
    u32 *mem_addr = calloc(m->tinfos.count + 1, sizeof(u32));
    for (u32 i = 0; i < m->tinfos.count; i++) {
        ST_ir_tinfo_t *t = &m->tinfos.items[i];
        if (t->members.count)
            mem_addr[i] = st_wasm_data_reserve(g, t->members.count * ST_MEMBER_SIZEOF, 8);
        g->tinfo_addr[i] = st_wasm_data_reserve(g, ST_TINFO_SIZEOF, 8);
    }
    for (u32 i = 0; i < m->tinfos.count; i++) {
        ST_ir_tinfo_t *t = &m->tinfos.items[i];
        u32 a = g->tinfo_addr[i];
        st_wasm_data_put(g, a + ST_TINFO_KIND, t->kind, 1);
        st_wasm_data_put(g, a + ST_TINFO_SIGNED, t->is_signed, 1);
        st_wasm_data_put(g, a + ST_TINFO_FLAG, t->is_flag, 1);
        st_wasm_data_put(g, a + ST_TINFO_NAME, g->str_data[t->name_idx], 8);
        st_wasm_data_put(g, a + ST_TINFO_NAME + 8, m->strs.items[t->name_idx].len, 8);
        st_wasm_data_put(g, a + ST_TINFO_SIZE, t->size, 4);
        st_wasm_data_put(g, a + ST_TINFO_ALIGN, t->align, 4);
        st_wasm_data_put(g, a + ST_TINFO_ELEM,
                         t->elem_idx >= 0 ? g->tinfo_addr[t->elem_idx] : 0, 8);
        st_wasm_data_put(g, a + ST_TINFO_COUNT, (u64)t->count, 8);
        st_wasm_data_put(g, a + ST_TINFO_MEMBERS, t->members.count ? mem_addr[i] : 0, 8);
        st_wasm_data_put(g, a + ST_TINFO_MEMBERS + 8, t->members.count, 8);
        for (u32 k = 0; k < t->members.count; k++) {
            ST_ir_member_t *mb = &t->members.items[k];
            u32 ma = mem_addr[i] + k * ST_MEMBER_SIZEOF;
            st_wasm_data_put(g, ma + ST_MEMBER_NAME, g->str_data[mb->name_idx], 8);
            st_wasm_data_put(g, ma + ST_MEMBER_NAME + 8, m->strs.items[mb->name_idx].len, 8);
            st_wasm_data_put(g, ma + ST_MEMBER_INFO,
                             mb->info_idx >= 0 ? g->tinfo_addr[mb->info_idx] : 0, 8);
            st_wasm_data_put(g, ma + ST_MEMBER_OFFSET, (u64)mb->offset, 8);
            st_wasm_data_put(g, ma + ST_MEMBER_VALUE, (u64)mb->value, 8);
        }
    }
    free(mem_addr);

    // Initialized globals. Addresses are assigned for every global first and the initializers
    // are filled afterwards: a field initializer can hold the address of another global
    // (the lowerer reuses the "function reference" record for '&some_global')
    g->glob_addr = calloc(m->globals.count + 1, sizeof(u32));
    for (u32 i = 0; i < m->globals.count; i++) {
        ST_ir_global_var_t *gv = &m->globals.items[i];
        if (gv->is_extern || (!gv->has_init && !gv->field_inits.count))
            continue;
        u32 size = gv->ty && gv->ty->size ? gv->ty->size : 8;
        u32 align = gv->ty && gv->ty->align ? gv->ty->align : 8;
        g->glob_addr[i] = st_wasm_data_reserve(g, size, align);
    }

    // zero initialized globals live after the image and cost nothing in the binary
    u32 cur = st_wasm_align_up(g->data_end, 16);
    for (u32 i = 0; i < m->globals.count; i++) {
        ST_ir_global_var_t *gv = &m->globals.items[i];
        if (gv->is_extern || gv->has_init || gv->field_inits.count)
            continue;
        u32 size = gv->ty && gv->ty->size ? gv->ty->size : 8;
        u32 align = gv->ty && gv->ty->align ? gv->ty->align : 8;
        cur = st_wasm_align_up(cur, align);
        g->glob_addr[i] = cur;
        cur += size;
    }
    cur = st_wasm_align_up(cur, 16);
    g->scratch_addr = cur;
    cur += 16;
    g->bss_end = cur;
    g->stack_base = st_wasm_align_up(cur, 16);
    g->stack_top = g->stack_base + st_wasm_align_up(g->opt->stack_size, 16);

    for (u32 i = 0; i < m->globals.count; i++) {
        ST_ir_global_var_t *gv = &m->globals.items[i];
        if (gv->is_extern || (!gv->has_init && !gv->field_inits.count))
            continue;
        u32 size = gv->ty && gv->ty->size ? gv->ty->size : 8;
        u32 a = g->glob_addr[i];
        if (!gv->field_inits.count) {
            st_wasm_data_scalar(g, a, size, gv->init_is_float, gv->init_int, gv->init_float);
            continue;
        }
        for (u32 k = 0; k < gv->field_inits.count; k++) {
            ST_ir_global_field_init_t *fi = &gv->field_inits.items[k];
            if (fi->is_fn_ref) {
                u64 v = 0;
                i32 fidx = st_wasm_fn_index(g, ST_ir_module_find_fn(m, fi->fn_name));
                if (fidx >= 0) {
                    v = g->fn_tbl[fidx]; // function pointers are table indices
                } else {
                    ST_ir_global_var_t *tg = ST_ir_module_find_global(m, fi->fn_name);
                    if (tg && !tg->is_extern)
                        v = g->glob_addr[tg - m->globals.items];
                    else
                        st_wasm_error(g, NULL, "global initializer refers to unknown symbol '" ST_sv_fmt "'",
                                      ST_sv_args(fi->fn_name));
                }
                st_wasm_data_put(g, a + fi->offset, v, 8);
            } else if (fi->is_str_ref) {
                st_wasm_data_put(g, a + fi->offset, g->str_data[fi->str_index], 8);
            } else {
                st_wasm_data_scalar(g, a + fi->offset, fi->size, fi->is_float, fi->i, fi->f);
            }
        }
    }
}

typedef struct {
    ST_wasm_gen_t *g;
    ST_ir_fn_t *fn;
    ST_wasm_sig_t *sig;
    ST_wasm_buf_t c;  // instruction bytes
    ST_wasm_buf_t lt; // types of the declared locals (after the parameters)
    u32 n_params;

    u32 n_ids;
    u32 *local_of; // IR value id -> local index, ~0u when the value has no local
    u32 fp_local, pc_local;
    u32 frame;

    u32 n_blocks;
    ST_ir_block_t **blocks;
    u32 *pos_of; // IR block id -> position in the dispatch order
    u32 n_pos_of;
    u32 cur_pos;
    u32 if_depth;
    b8 dispatch;
    u32 next_param;
} ST_wasm_fnctx_t;

static u32 st_wasm_new_local(ST_wasm_fnctx_t *x, u8 vt) {
    ST_wasm_buf_u8(&x->lt, vt);
    return x->n_params + x->lt.count - 1;
}

#define EMIT(x, op) ST_wasm_op(&(x)->c, ST_WASM_OP_##op)
#define EMIT_IDX(x, op, i) ST_wasm_op_idx(&(x)->c, ST_WASM_OP_##op, (i))

static void st_wasm_coerce(ST_wasm_fnctx_t *x, u8 from, u8 to) {
    if (from == to)
        return;
    switch (from) {
        case ST_WASM_F32:
            EMIT(x, F64_PROMOTE_F32);
            from = ST_WASM_F64;
            break;
        case ST_WASM_I32:
            EMIT(x, I64_EXTEND_I32_U);
            from = ST_WASM_I64;
            break;
        default:
            break;
    }
    if (from == to)
        return;
    switch (to) {
        case ST_WASM_F32:
            if (from == ST_WASM_I64)
                EMIT(x, F64_REINTERPRET_I64);
            EMIT(x, F32_DEMOTE_F64);
            break;
        case ST_WASM_F64:
            EMIT(x, F64_REINTERPRET_I64);
            break;
        case ST_WASM_I64:
            if (from == ST_WASM_F64)
                EMIT(x, I64_REINTERPRET_F64);
            break;
        case ST_WASM_I32:
            if (from == ST_WASM_F64)
                EMIT(x, I64_REINTERPRET_F64);
            EMIT(x, I32_WRAP_I64);
            break;
        default:
            break;
    }
}

// pushes the local of an IR value and returns the valtype that is now on the stack
static u8 st_wasm_get_raw(ST_wasm_fnctx_t *x, ST_ir_inst_t *v) {
    v = st_wasm_res(v);
    if (!v || v->id >= x->n_ids || x->local_of[v->id] == ~0u) {
        ST_wasm_op_i64(&x->c, 0);
        return ST_WASM_I64;
    }
    EMIT_IDX(x, LOCAL_GET, x->local_of[v->id]);
    u32 idx = x->local_of[v->id];
    // local types are kept in 'lt'; params never alias value locals
    return x->lt.items[idx - x->n_params];
}

static void st_wasm_get_i(ST_wasm_fnctx_t *x, ST_ir_inst_t *v) {
    st_wasm_coerce(x, st_wasm_get_raw(x, v), ST_WASM_I64);
}

static void st_wasm_get_f(ST_wasm_fnctx_t *x, ST_ir_inst_t *v) {
    st_wasm_coerce(x, st_wasm_get_raw(x, v), ST_WASM_F64);
}

// stores what is on the stack (valtype 'have') into the local of 'in', or drops it
static void st_wasm_set_result(ST_wasm_fnctx_t *x, ST_ir_inst_t *in, u8 have) {
    if (in->id >= x->n_ids || x->local_of[in->id] == ~0u) {
        EMIT(x, DROP);
        return;
    }
    u32 idx = x->local_of[in->id];
    st_wasm_coerce(x, have, x->lt.items[idx - x->n_params]);
    EMIT_IDX(x, LOCAL_SET, idx);
}

static void st_wasm_zero(ST_wasm_fnctx_t *x, u8 vt) {
    switch (vt) {
        case ST_WASM_F32:
            ST_wasm_op_f32(&x->c, 0);
            break;
        case ST_WASM_F64:
            ST_wasm_op_f64(&x->c, 0);
            break;
        case ST_WASM_I32:
            ST_wasm_op_i32(&x->c, 0);
            break;
        default:
            ST_wasm_op_i64(&x->c, 0);
            break;
    }
}

// re-normalizes an i64 on the stack to the width/signedness of an IR integer type
static void st_wasm_truncate_int(ST_wasm_fnctx_t *x, ST_ty_t *ty) {
    if (!ty || ty->kind != ST_TY_INT || ty->width >= 64)
        return;
    switch (ty->width) {
        case 32:
            if (ty->is_signed)
                EMIT(x, I64_EXTEND32_S);
            else {
                ST_wasm_op_i64(&x->c, 0xFFFFFFFFll);
                EMIT(x, I64_AND);
            }
            break;
        case 16:
            if (ty->is_signed)
                EMIT(x, I64_EXTEND16_S);
            else {
                ST_wasm_op_i64(&x->c, 0xFFFF);
                EMIT(x, I64_AND);
            }
            break;
        case 8:
            if (ty->is_signed)
                EMIT(x, I64_EXTEND8_S);
            else {
                ST_wasm_op_i64(&x->c, 0xFF);
                EMIT(x, I64_AND);
            }
            break;
        default:
            break;
    }
}

// same as above but driven by size (used by casts, like ST_int_narrow in the x86 backend)
static void st_wasm_narrow(ST_wasm_fnctx_t *x, ST_ty_t *ty) {
    u32 size = ty && ty->size ? ty->size : 8;
    b8 sgn = ty && (ty->kind == ST_TY_INT || ty->kind == ST_TY_ENUM) && ty->is_signed;
    switch (size) {
        case 1:
            if (sgn)
                EMIT(x, I64_EXTEND8_S);
            else {
                ST_wasm_op_i64(&x->c, 0xFF);
                EMIT(x, I64_AND);
            }
            break;
        case 2:
            if (sgn)
                EMIT(x, I64_EXTEND16_S);
            else {
                ST_wasm_op_i64(&x->c, 0xFFFF);
                EMIT(x, I64_AND);
            }
            break;
        case 4:
            if (sgn)
                EMIT(x, I64_EXTEND32_S);
            else {
                ST_wasm_op_i64(&x->c, 0xFFFFFFFFll);
                EMIT(x, I64_AND);
            }
            break;
        default:
            break;
    }
}

// address (i64) -> i32 for a memory access
static void st_wasm_get_addr(ST_wasm_fnctx_t *x, ST_ir_inst_t *v) {
    st_wasm_get_i(x, v);
    EMIT(x, I32_WRAP_I64);
}

// [addr:i32] -> [value], leaves an i64 or an f64
static void st_wasm_emit_load(ST_wasm_fnctx_t *x, ST_ty_t *ty) {
    if (st_wasm_is_float(ty)) {
        if (ty->size == 4) {
            ST_wasm_op_mem(&x->c, ST_WASM_OP_F32_LOAD, 2, 0);
            EMIT(x, F64_PROMOTE_F32);
        } else
            ST_wasm_op_mem(&x->c, ST_WASM_OP_F64_LOAD, 3, 0);
        return;
    }
    u32 size = ty && ty->size ? ty->size : 8;
    b8 sgn = ty && (ty->kind == ST_TY_INT || ty->kind == ST_TY_ENUM) && ty->is_signed;
    switch (size) {
        case 1:
            ST_wasm_op_mem(&x->c, sgn ? ST_WASM_OP_I64_LOAD8_S : ST_WASM_OP_I64_LOAD8_U, 0, 0);
            break;
        case 2:
            ST_wasm_op_mem(&x->c, sgn ? ST_WASM_OP_I64_LOAD16_S : ST_WASM_OP_I64_LOAD16_U, 1, 0);
            break;
        case 4:
            ST_wasm_op_mem(&x->c, sgn ? ST_WASM_OP_I64_LOAD32_S : ST_WASM_OP_I64_LOAD32_U, 2, 0);
            break;
        default:
            ST_wasm_op_mem(&x->c, ST_WASM_OP_I64_LOAD, 3, 0);
            break;
    }
}

// pushes the value operand of a store of type 'ty' and emits the store; [addr:i32] is on the stack
static void st_wasm_emit_store(ST_wasm_fnctx_t *x, ST_ty_t *ty, ST_ir_inst_t *v, u32 offset) {
    if (st_wasm_is_float(ty)) {
        st_wasm_get_f(x, v);
        if (ty->size == 4) {
            EMIT(x, F32_DEMOTE_F64);
            ST_wasm_op_mem(&x->c, ST_WASM_OP_F32_STORE, 2, offset);
        } else
            ST_wasm_op_mem(&x->c, ST_WASM_OP_F64_STORE, 3, offset);
        return;
    }
    st_wasm_get_i(x, v);
    u32 size = ty && ty->size ? ty->size : 8;
    switch (size) {
        case 1:
            ST_wasm_op_mem(&x->c, ST_WASM_OP_I64_STORE8, 0, offset);
            break;
        case 2:
            ST_wasm_op_mem(&x->c, ST_WASM_OP_I64_STORE16, 1, offset);
            break;
        case 4:
            ST_wasm_op_mem(&x->c, ST_WASM_OP_I64_STORE32, 2, offset);
            break;
        default:
            ST_wasm_op_mem(&x->c, ST_WASM_OP_I64_STORE, 3, offset);
            break;
    }
}

// pushes the address of a frame slot (fp + off) as an i32; callers widen it when they need i64
static void st_wasm_frame_addr(ST_wasm_fnctx_t *x, u32 off) {
    EMIT_IDX(x, LOCAL_GET, x->fp_local);
    ST_wasm_op_i32(&x->c, (i32)off);
    EMIT(x, I32_ADD);
}

static void st_wasm_bin_i(ST_wasm_fnctx_t *x, ST_ir_inst_t *in, ST_wasm_op_t op, b8 trunc) {
    st_wasm_get_i(x, in->bin.l);
    st_wasm_get_i(x, in->bin.r);
    ST_wasm_op(&x->c, op);
    if (trunc)
        st_wasm_truncate_int(x, in->ty);
    st_wasm_set_result(x, in, ST_WASM_I64);
}

static void st_wasm_bin_f(ST_wasm_fnctx_t *x, ST_ir_inst_t *in, ST_wasm_op_t op) {
    st_wasm_get_f(x, in->bin.l);
    st_wasm_get_f(x, in->bin.r);
    ST_wasm_op(&x->c, op);
    st_wasm_set_result(x, in, ST_WASM_F64);
}

static void st_wasm_cmp_i(ST_wasm_fnctx_t *x, ST_ir_inst_t *in, ST_wasm_op_t op) {
    st_wasm_get_i(x, in->bin.l);
    st_wasm_get_i(x, in->bin.r);
    ST_wasm_op(&x->c, op);
    EMIT(x, I64_EXTEND_I32_U);
    st_wasm_set_result(x, in, ST_WASM_I64);
}

static void st_wasm_cmp_f(ST_wasm_fnctx_t *x, ST_ir_inst_t *in, ST_wasm_op_t op) {
    st_wasm_get_f(x, in->bin.l);
    st_wasm_get_f(x, in->bin.r);
    ST_wasm_op(&x->c, op);
    EMIT(x, I64_EXTEND_I32_U);
    st_wasm_set_result(x, in, ST_WASM_I64);
}

static void st_wasm_emit_cast(ST_wasm_fnctx_t *x, ST_ir_inst_t *in) {
    ST_ir_inst_t *src = st_wasm_res(in->cast.v);
    ST_ty_t *sty = src ? src->ty : NULL;
    ST_ty_t *dty = in->ty;
    b8 sf = st_wasm_is_float(sty), df = st_wasm_is_float(dty);
    if (sf && df) {
        st_wasm_get_f(x, src);
        if (dty->size == 4) {
            EMIT(x, F32_DEMOTE_F64);
            EMIT(x, F64_PROMOTE_F32);
        }
        st_wasm_set_result(x, in, ST_WASM_F64);
    } else if (sf) {
        st_wasm_get_f(x, src);
        b8 u64 = dty && dty->kind == ST_TY_INT && !dty->is_signed && dty->size == 8;
        ST_wasm_op_fc(&x->c, u64 ? ST_WASM_FC_I64_TRUNC_SAT_F64_U : ST_WASM_FC_I64_TRUNC_SAT_F64_S);
        st_wasm_narrow(x, dty);
        st_wasm_set_result(x, in, ST_WASM_I64);
    } else if (df) {
        st_wasm_get_i(x, src);
        if (sty && !sty->is_signed && sty->size == 8)
            EMIT(x, F64_CONVERT_I64_U);
        else
            EMIT(x, F64_CONVERT_I64_S);
        if (dty->size == 4) {
            EMIT(x, F32_DEMOTE_F64);
            EMIT(x, F64_PROMOTE_F32);
        }
        st_wasm_set_result(x, in, ST_WASM_F64);
    } else {
        st_wasm_get_i(x, src);
        st_wasm_narrow(x, dty);
        st_wasm_set_result(x, in, ST_WASM_I64);
    }
}

// parallel copy of the phi inputs of 'to' that arrive from 'from'
static ST_ir_inst_t *st_wasm_phi_incoming(ST_ir_inst_t *phi, ST_ir_block_t *from) {
    for (u32 i = 0; i < phi->phi.preds.count; i++)
        if (phi->phi.preds.items[i] == from)
            return phi->phi.values.items[i];
    return NULL;
}

static void st_wasm_phi_copies(ST_wasm_fnctx_t *x, ST_ir_block_t *from, ST_ir_block_t *to) {
    u32 n = 0;
    for (ST_ir_inst_t *p = to->first; p; p = p->next) {
        if (p->removed || p->kind != ST_IR_PHI)
            continue;
        ST_ir_inst_t *v = st_wasm_phi_incoming(p, from);
        if (!v || p->id >= x->n_ids || x->local_of[p->id] == ~0u)
            continue;
        // push every incoming value first, then assign: that is what makes it a parallel copy
        u8 have = st_wasm_get_raw(x, v);
        st_wasm_coerce(x, have, x->lt.items[x->local_of[p->id] - x->n_params]);
        n++;
    }
    if (!n)
        return;
    for (ST_ir_inst_t *p = to->last; p; p = p->prev) {
        if (p->removed || p->kind != ST_IR_PHI)
            continue;
        if (!st_wasm_phi_incoming(p, from) || p->id >= x->n_ids || x->local_of[p->id] == ~0u)
            continue;
        EMIT_IDX(x, LOCAL_SET, x->local_of[p->id]);
    }
}

static void st_wasm_push_arg(ST_wasm_fnctx_t *x, ST_ir_inst_t *arg, u8 want) {
    arg = st_wasm_res(arg);
    if (arg && arg->kind == ST_IR_MEM_ARG) {
        // by-value memory aggregates only exist for C ABI externs; pass the address instead
        st_wasm_get_i(x, arg->mem_arg.addr);
        st_wasm_coerce(x, ST_WASM_I64, want);
        return;
    }
    u8 have = st_wasm_get_raw(x, arg);
    if (want == ST_WASM_F32 || want == ST_WASM_F64) {
        st_wasm_coerce(x, have, ST_WASM_F64);
        if (want == ST_WASM_F32)
            EMIT(x, F32_DEMOTE_F64);
        return;
    }
    st_wasm_coerce(x, have, want);
}

static void st_wasm_emit_call_common(ST_wasm_fnctx_t *x, ST_ir_inst_t *in, ST_wasm_sig_t *sig,
                                     ST_ir_insts_t *args, u32 ret_buf_off) {
    (void)in;
    ST_wasm_gen_t *g = x->g;
    if (sig->sret) {
        st_wasm_frame_addr(x, ret_buf_off);
        EMIT(x, I64_EXTEND_I32_U);
    }
    if (args->count != sig->n_params)
        st_wasm_error(g, x->fn, "call passes %u argument(s) but the callee takes %u", args->count,
                      sig->n_params);
    for (u32 i = 0; i < args->count; i++)
        st_wasm_push_arg(x, args->items[i], i < sig->n_params ? sig->params[i] : ST_WASM_I64);
}

static void st_wasm_after_call(ST_wasm_fnctx_t *x, ST_ir_inst_t *in, ST_wasm_sig_t *sig,
                               u32 ret_buf_off) {
    ST_wasm_gen_t *g = x->g;
    b8 has_local = in->id < x->n_ids && x->local_of[in->id] != ~0u;
    b8 ret0_float = st_wasm_call_ret0_is_float(g, in);
    u8 want_vt = ret0_float ? ST_WASM_F64 : ST_WASM_I64;

    if (sig->sret) {
        if (has_local) {
            st_wasm_frame_addr(x, ret_buf_off); // i32 address, which is what the load wants
            ST_wasm_op_mem(&x->c, ret0_float ? ST_WASM_OP_F64_LOAD : ST_WASM_OP_I64_LOAD, 3, 0);
            st_wasm_set_result(x, in, want_vt);
        }
        return;
    }
    if (sig->n_results == 0) {
        if (has_local) {
            st_wasm_zero(x, want_vt);
            st_wasm_set_result(x, in, want_vt);
        }
        return;
    }
    if (sig->n_results == 1) {
        u8 k = sig->results[0];
        if (k == ST_WASM_F32) {
            EMIT(x, F64_PROMOTE_F32);
            k = ST_WASM_F64;
        }
        if (has_local)
            st_wasm_set_result(x, in, k);
        else
            EMIT(x, DROP);
        return;
    }
    // two results are on the stack: park them in temps, spill both to the return buffer
    u8 k0 = sig->results[0], k1 = sig->results[1];
    u32 t0 = st_wasm_new_local(x, k0), t1 = st_wasm_new_local(x, k1);
    EMIT_IDX(x, LOCAL_SET, t1);
    EMIT_IDX(x, LOCAL_SET, t0);
    u32 tmps[2] = {t0, t1};
    u8 ks[2] = {k0, k1};
    for (u32 i = 0; i < 2; i++) {
        st_wasm_frame_addr(x, ret_buf_off + 8 * i);
        EMIT_IDX(x, LOCAL_GET, tmps[i]);
        if (ks[i] == ST_WASM_F32)
            EMIT(x, F64_PROMOTE_F32);
        ST_wasm_op_mem(&x->c,
                       ks[i] == ST_WASM_I64 ? ST_WASM_OP_I64_STORE : ST_WASM_OP_F64_STORE, 3, 0);
    }
    if (has_local) {
        EMIT_IDX(x, LOCAL_GET, t0);
        st_wasm_set_result(x, in, k0);
    }
}

static void st_wasm_emit_inst(ST_wasm_fnctx_t *x, ST_ir_inst_t *in) {
    _Static_assert(ST_IR_COUNT == 54, "IR changed: teach the wasm backend about the new op");
    ST_wasm_gen_t *g = x->g;
    if (in->removed)
        return;
    switch (in->kind) {
        case ST_IR_CONST_INT:
            ST_wasm_op_i64(&x->c, in->const_int);
            st_wasm_set_result(x, in, ST_WASM_I64);
            break;
        case ST_IR_CONST_FLOAT:
            ST_wasm_op_f64(&x->c, in->const_float);
            st_wasm_set_result(x, in, ST_WASM_F64);
            break;
        case ST_IR_CONST_STRING:
            ST_wasm_op_i64(&x->c, g->str_hdr[in->str_index]);
            st_wasm_set_result(x, in, ST_WASM_I64);
            break;
        case ST_IR_CONST_TINFO:
            ST_wasm_op_i64(&x->c, g->tinfo_addr[in->str_index]);
            st_wasm_set_result(x, in, ST_WASM_I64);
            break;

        case ST_IR_ADD: st_wasm_bin_i(x, in, ST_WASM_OP_I64_ADD, 1); break;
        case ST_IR_SUB: st_wasm_bin_i(x, in, ST_WASM_OP_I64_SUB, 1); break;
        case ST_IR_MUL: st_wasm_bin_i(x, in, ST_WASM_OP_I64_MUL, 1); break;
        case ST_IR_SDIV: st_wasm_bin_i(x, in, ST_WASM_OP_I64_DIV_S, 1); break;
        case ST_IR_UDIV: st_wasm_bin_i(x, in, ST_WASM_OP_I64_DIV_U, 1); break;
        case ST_IR_SREM: st_wasm_bin_i(x, in, ST_WASM_OP_I64_REM_S, 1); break;
        case ST_IR_UREM: st_wasm_bin_i(x, in, ST_WASM_OP_I64_REM_U, 1); break;
        case ST_IR_AND: st_wasm_bin_i(x, in, ST_WASM_OP_I64_AND, 0); break;
        case ST_IR_OR: st_wasm_bin_i(x, in, ST_WASM_OP_I64_OR, 0); break;
        case ST_IR_XOR: st_wasm_bin_i(x, in, ST_WASM_OP_I64_XOR, 0); break;
        // Unlike the x86 backend the left shift re-normalizes narrow results, otherwise a
        // 'u8 << 4' would keep bits above bit 7 in its i64 and break later comparisons.
        case ST_IR_SHL: st_wasm_bin_i(x, in, ST_WASM_OP_I64_SHL, 1); break;
        case ST_IR_LSHR: st_wasm_bin_i(x, in, ST_WASM_OP_I64_SHR_U, 0); break;
        case ST_IR_ASHR: st_wasm_bin_i(x, in, ST_WASM_OP_I64_SHR_S, 0); break;
        case ST_IR_FADD: st_wasm_bin_f(x, in, ST_WASM_OP_F64_ADD); break;
        case ST_IR_FSUB: st_wasm_bin_f(x, in, ST_WASM_OP_F64_SUB); break;
        case ST_IR_FMUL: st_wasm_bin_f(x, in, ST_WASM_OP_F64_MUL); break;
        case ST_IR_FDIV: st_wasm_bin_f(x, in, ST_WASM_OP_F64_DIV); break;

        case ST_IR_NEG:
            ST_wasm_op_i64(&x->c, 0);
            st_wasm_get_i(x, in->unary.v);
            EMIT(x, I64_SUB);
            st_wasm_truncate_int(x, in->ty);
            st_wasm_set_result(x, in, ST_WASM_I64);
            break;
        case ST_IR_FNEG:
            st_wasm_get_f(x, in->unary.v);
            EMIT(x, F64_NEG);
            st_wasm_set_result(x, in, ST_WASM_F64);
            break;
        case ST_IR_NOT:
            st_wasm_get_i(x, in->unary.v);
            ST_wasm_op_i64(&x->c, -1);
            EMIT(x, I64_XOR);
            st_wasm_truncate_int(x, in->ty);
            st_wasm_set_result(x, in, ST_WASM_I64);
            break;

        case ST_IR_ICMP_EQ: st_wasm_cmp_i(x, in, ST_WASM_OP_I64_EQ); break;
        case ST_IR_ICMP_NE: st_wasm_cmp_i(x, in, ST_WASM_OP_I64_NE); break;
        case ST_IR_ICMP_SLT: st_wasm_cmp_i(x, in, ST_WASM_OP_I64_LT_S); break;
        case ST_IR_ICMP_SLE: st_wasm_cmp_i(x, in, ST_WASM_OP_I64_LE_S); break;
        case ST_IR_ICMP_SGT: st_wasm_cmp_i(x, in, ST_WASM_OP_I64_GT_S); break;
        case ST_IR_ICMP_SGE: st_wasm_cmp_i(x, in, ST_WASM_OP_I64_GE_S); break;
        case ST_IR_ICMP_ULT: st_wasm_cmp_i(x, in, ST_WASM_OP_I64_LT_U); break;
        case ST_IR_ICMP_ULE: st_wasm_cmp_i(x, in, ST_WASM_OP_I64_LE_U); break;
        case ST_IR_ICMP_UGT: st_wasm_cmp_i(x, in, ST_WASM_OP_I64_GT_U); break;
        case ST_IR_ICMP_UGE: st_wasm_cmp_i(x, in, ST_WASM_OP_I64_GE_U); break;
        case ST_IR_FCMP_EQ: st_wasm_cmp_f(x, in, ST_WASM_OP_F64_EQ); break;
        case ST_IR_FCMP_NE: st_wasm_cmp_f(x, in, ST_WASM_OP_F64_NE); break;
        case ST_IR_FCMP_LT: st_wasm_cmp_f(x, in, ST_WASM_OP_F64_LT); break;
        case ST_IR_FCMP_LE: st_wasm_cmp_f(x, in, ST_WASM_OP_F64_LE); break;
        case ST_IR_FCMP_GT: st_wasm_cmp_f(x, in, ST_WASM_OP_F64_GT); break;
        case ST_IR_FCMP_GE: st_wasm_cmp_f(x, in, ST_WASM_OP_F64_GE); break;

        case ST_IR_CAST:
            st_wasm_emit_cast(x, in);
            break;

        case ST_IR_PARAM: {
            u32 pidx = (x->sig->sret ? 1u : 0u) + x->next_param++;
            EMIT_IDX(x, LOCAL_GET, pidx);
            st_wasm_set_result(x, in, st_wasm_abi_vt(in->ty));
        } break;

        case ST_IR_CALL: {
            ST_ir_fn_t *callee = st_wasm_callee(g, in);
            i32 ci = st_wasm_fn_index(g, callee);
            ST_wasm_sig_t seen;
            memset(&seen, 0, sizeof(seen));
            i32 r = -1;
            if (ci < 0 || callee->is_extern) {
                st_wasm_sig_from_call(g, in, callee, &seen);
                if (ci < 0 || !st_wasm_sig_same(&g->sig[ci], &seen))
                    r = st_wasm_rt_find(g, ci < 0 ? in->call.callee_name : callee->name,
                                        seen.type_idx);
                st_wasm_sig_free(&seen);
                if (ci < 0 && r < 0) {
                    st_wasm_error(g, x->fn, "call to unknown function '" ST_sv_fmt "'",
                                  ST_sv_args(in->call.callee_name));
                    EMIT(x, UNREACHABLE);
                    break;
                }
            }
            if (r >= 0) {
                st_wasm_emit_call_common(x, in, &g->rt[r].sig, &in->call.args,
                                         in->call.ret_buf_offset);
                EMIT_IDX(x, CALL, g->rt[r].idx);
                st_wasm_after_call(x, in, &g->rt[r].sig, in->call.ret_buf_offset);
                break;
            }
            ST_wasm_sig_t *sig = &g->sig[ci];
            st_wasm_emit_call_common(x, in, sig, &in->call.args, in->call.ret_buf_offset);
            EMIT_IDX(x, CALL, g->fn_idx[ci]);
            st_wasm_after_call(x, in, sig, in->call.ret_buf_offset);
        } break;

        case ST_IR_CALL_INDIRECT: {
            ST_wasm_sig_t sig;
            st_wasm_sig_from_call(g, in, NULL, &sig);
            st_wasm_emit_call_common(x, in, &sig, &in->call_ind.args, in->call_ind.ret_buf_offset);
            st_wasm_get_addr(x, in->call_ind.callee_ptr); // function pointers are table indices
            ST_wasm_op_call_indirect(&x->c, sig.type_idx, 0);
            st_wasm_after_call(x, in, &sig, in->call_ind.ret_buf_offset);
            st_wasm_sig_free(&sig);
        } break;

        case ST_IR_EXTRACT_OP: {
            ST_ir_inst_t *agg = st_wasm_res(in->extract.agg);
            u32 rc = 0;
            if (agg && (agg->kind == ST_IR_CALL || agg->kind == ST_IR_CALL_INDIRECT))
                rc = st_wasm_call_slots(g, agg);
            if (rc >= 2) {
                u32 base = agg->kind == ST_IR_CALL ? agg->call.ret_buf_offset
                                                   : agg->call_ind.ret_buf_offset;
                b8 f = st_wasm_is_float(in->ty);
                st_wasm_frame_addr(x, base + 8 * in->extract.index);
                ST_wasm_op_mem(&x->c, f ? ST_WASM_OP_F64_LOAD : ST_WASM_OP_I64_LOAD, 3, 0);
                st_wasm_set_result(x, in, f ? ST_WASM_F64 : ST_WASM_I64);
            } else if (in->extract.index == 0) {
                u8 have = st_wasm_get_raw(x, agg);
                st_wasm_set_result(x, in, have);
            } else {
                st_wasm_error(g, x->fn, "extract of index %u from a value that is not multi-return",
                              in->extract.index);
                EMIT(x, UNREACHABLE);
            }
        } break;

        case ST_IR_ALLOCA:
            st_wasm_frame_addr(x, in->alloca_.frame_off);
            EMIT(x, I64_EXTEND_I32_U);
            st_wasm_set_result(x, in, ST_WASM_I64);
            break;

        case ST_IR_LOAD:
            st_wasm_get_addr(x, in->load.addr);
            st_wasm_emit_load(x, in->ty);
            st_wasm_set_result(x, in, st_wasm_is_float(in->ty) ? ST_WASM_F64 : ST_WASM_I64);
            break;

        case ST_IR_STORE:
            st_wasm_get_addr(x, in->store.addr);
            st_wasm_emit_store(x, in->ty, in->store.v, 0);
            break;

        case ST_IR_ADDR:
            st_wasm_get_i(x, in->addr.base);
            if (in->addr.index) {
                st_wasm_get_i(x, in->addr.index);
                ST_wasm_op_i64(&x->c, in->addr.scale ? in->addr.scale : 1);
                EMIT(x, I64_MUL);
                EMIT(x, I64_ADD);
            }
            if (in->addr.offset) {
                ST_wasm_op_i64(&x->c, in->addr.offset);
                EMIT(x, I64_ADD);
            }
            st_wasm_set_result(x, in, ST_WASM_I64);
            break;

        case ST_IR_GLOBAL_ADDR: {
            ST_ir_fn_t *f = ST_ir_module_find_fn(g->m, in->global_name);
            i32 fi = st_wasm_fn_index(g, f);
            if (fi >= 0) {
                ST_wasm_op_i64(&x->c, g->fn_tbl[fi]);
            } else {
                ST_ir_global_var_t *gv = ST_ir_module_find_global(g->m, in->global_name);
                if (!gv || gv->is_extern) {
                    st_wasm_error(g, x->fn, "address of unsupported %s '" ST_sv_fmt "'",
                                  gv ? "extern global" : "symbol", ST_sv_args(in->global_name));
                    ST_wasm_op_i64(&x->c, 0);
                } else {
                    ST_wasm_op_i64(&x->c, g->glob_addr[gv - g->m->globals.items]);
                }
            }
            st_wasm_set_result(x, in, ST_WASM_I64);
        } break;

        case ST_IR_MEMSET_ZERO:
            st_wasm_get_addr(x, in->memset_.addr);
            ST_wasm_op_i32(&x->c, 0);
            ST_wasm_op_i32(&x->c, (i32)in->memset_.size);
            ST_wasm_op_fc(&x->c, ST_WASM_FC_MEMORY_FILL);
            ST_wasm_buf_u8(&x->c, 0); // memory index
            break;

        case ST_IR_INLINE_ASM:
            st_wasm_error(g, x->fn, "inline assembly cannot be lowered to WebAssembly");
            EMIT(x, UNREACHABLE);
            break;

        case ST_IR_PHI:      // assigned on the incoming edges
        case ST_IR_MEM_ARG:  // folded into the call that uses it
            break;
        case ST_IR_COUNT:
            break;
    }
}

// jump to another block of the dispatch loop
static void st_wasm_emit_jump(ST_wasm_fnctx_t *x, ST_ir_block_t *to) {
    ST_wasm_op_i32(&x->c, (i32)x->pos_of[to->id]);
    EMIT_IDX(x, LOCAL_SET, x->pc_local);
    EMIT_IDX(x, BR, x->n_blocks - 1 - x->cur_pos + x->if_depth);
}

static b8 st_wasm_is_next(ST_wasm_fnctx_t *x, ST_ir_block_t *b) {
    return x->pos_of[b->id] == x->cur_pos + 1;
}

static void st_wasm_emit_ret(ST_wasm_fnctx_t *x, ST_ir_term_t *t) {
    ST_wasm_sig_t *sig = x->sig;
    if (sig->sret) {
        for (u32 i = 0; i < t->rets.count; i++) {
            EMIT_IDX(x, LOCAL_GET, 0);
            EMIT(x, I32_WRAP_I64);
            u8 have = st_wasm_get_raw(x, t->rets.items[i]);
            ST_wasm_op_mem(&x->c, have == ST_WASM_I64 ? ST_WASM_OP_I64_STORE : ST_WASM_OP_F64_STORE,
                           3, 8 * i);
        }
    } else {
        for (u32 k = 0; k < sig->n_results; k++) {
            if (k < t->rets.count) {
                u8 have = st_wasm_get_raw(x, t->rets.items[k]);
                st_wasm_coerce(x, have, sig->results[k]);
            } else {
                st_wasm_zero(x, sig->results[k]);
            }
        }
    }
    if (x->frame) {
        EMIT_IDX(x, LOCAL_GET, x->fp_local);
        ST_wasm_op_i32(&x->c, (i32)x->frame);
        EMIT(x, I32_ADD);
        EMIT_IDX(x, GLOBAL_SET, ST_WASM_G_SP);
    }
    EMIT(x, RETURN);
}

static void st_wasm_emit_term(ST_wasm_fnctx_t *x, ST_ir_block_t *b) {
    ST_ir_term_t *t = &b->term;
    switch (t->kind) {
        case ST_IR_TERM_RET:
            st_wasm_emit_ret(x, t);
            break;
        case ST_IR_TERM_UNREACHABLE:
            EMIT(x, UNREACHABLE);
            break;
        case ST_IR_TERM_NONE:
            st_wasm_error(x->g, x->fn, "block %u ('" ST_sv_fmt "') never got a terminator", b->id,
                          ST_sv_args(b->name));
            EMIT(x, UNREACHABLE);
            break;
        case ST_IR_TERM_BR:
            st_wasm_phi_copies(x, b, t->t_block);
            if (!st_wasm_is_next(x, t->t_block))
                st_wasm_emit_jump(x, t->t_block);
            break;
        case ST_IR_TERM_COND_BR: {
            if (t->t_block == t->f_block) {
                st_wasm_phi_copies(x, b, t->t_block);
                if (!st_wasm_is_next(x, t->t_block))
                    st_wasm_emit_jump(x, t->t_block);
                break;
            }
            st_wasm_get_i(x, t->cond);
            if (st_wasm_is_next(x, t->t_block)) {
                // taken when cond == 0, fall through (after the copies) otherwise
                EMIT(x, I64_EQZ);
                ST_wasm_op_block(&x->c, ST_WASM_OP_IF, ST_WASM_BLOCK_EMPTY);
                x->if_depth++;
                st_wasm_phi_copies(x, b, t->f_block);
                st_wasm_emit_jump(x, t->f_block);
                x->if_depth--;
                EMIT(x, END);
                st_wasm_phi_copies(x, b, t->t_block);
            } else if (st_wasm_is_next(x, t->f_block)) {
                ST_wasm_op_i64(&x->c, 0);
                EMIT(x, I64_NE);
                ST_wasm_op_block(&x->c, ST_WASM_OP_IF, ST_WASM_BLOCK_EMPTY);
                x->if_depth++;
                st_wasm_phi_copies(x, b, t->t_block);
                st_wasm_emit_jump(x, t->t_block);
                x->if_depth--;
                EMIT(x, END);
                st_wasm_phi_copies(x, b, t->f_block);
            } else {
                ST_wasm_op_i64(&x->c, 0);
                EMIT(x, I64_NE);
                ST_wasm_op_block(&x->c, ST_WASM_OP_IF, ST_WASM_BLOCK_EMPTY);
                x->if_depth++;
                st_wasm_phi_copies(x, b, t->t_block);
                st_wasm_emit_jump(x, t->t_block);
                EMIT(x, ELSE);
                st_wasm_phi_copies(x, b, t->f_block);
                st_wasm_emit_jump(x, t->f_block);
                x->if_depth--;
                EMIT(x, END);
            }
        } break;
    }
}

static b8 st_wasm_alloca_like(ST_ir_inst_t *in) {
    return in->kind == ST_IR_ALLOCA;
}

// gives every alloca and multi-value return buffer a frame offset, returns the frame size
static u32 st_wasm_layout_frame(ST_wasm_gen_t *g, ST_ir_fn_t *fn) {
    u32 cur = 0;
    for (u32 b = 0; b < fn->blocks.count; b++) {
        for (ST_ir_inst_t *in = fn->blocks.items[b]->first; in; in = in->next) {
            if (in->removed)
                continue;
            if (st_wasm_alloca_like(in)) {
                u32 align = in->alloca_.align ? in->alloca_.align : 8;
                u32 size = in->alloca_.size ? in->alloca_.size : 8;
                cur = st_wasm_align_up(cur, align);
                in->alloca_.frame_off = cur;
                cur += size;
            } else if (in->kind == ST_IR_CALL || in->kind == ST_IR_CALL_INDIRECT) {
                u32 rc = st_wasm_call_slots(g, in);
                if (rc >= 2) {
                    cur = st_wasm_align_up(cur, 8);
                    if (in->kind == ST_IR_CALL)
                        in->call.ret_buf_offset = cur;
                    else
                        in->call_ind.ret_buf_offset = cur;
                    cur += rc * 8;
                }
            }
        }
    }
    return st_wasm_align_up(cur, 16);
}

static void st_wasm_emit_block(ST_wasm_fnctx_t *x, u32 pos) {
    x->cur_pos = pos;
    ST_ir_block_t *b = x->blocks[pos];
    for (ST_ir_inst_t *in = b->first; in; in = in->next)
        st_wasm_emit_inst(x, in);
    st_wasm_emit_term(x, b);
}

static void st_wasm_emit_fn(ST_wasm_gen_t *g, u32 fi) {
    ST_ir_fn_t *fn = g->m->fns.items[fi];
    ST_wasm_fnctx_t x;
    memset(&x, 0, sizeof(x));
    x.g = g;
    x.fn = fn;
    x.sig = &g->sig[fi];
    x.n_params = x.sig->n_params + (x.sig->sret ? 1u : 0u);
    x.n_blocks = fn->blocks.count;
    x.blocks = fn->blocks.items;

    x.n_ids = fn->next_value_id;
    x.local_of = malloc(sizeof(u32) * (x.n_ids + 1));
    for (u32 i = 0; i < x.n_ids; i++)
        x.local_of[i] = ~0u;

    x.n_pos_of = fn->next_block_id;
    for (u32 p = 0; p < x.n_blocks; p++)
        if (x.blocks[p]->id + 1 > x.n_pos_of)
            x.n_pos_of = x.blocks[p]->id + 1;
    x.pos_of = malloc(sizeof(u32) * (x.n_pos_of + 1));
    for (u32 i = 0; i < x.n_pos_of; i++)
        x.pos_of[i] = ~0u - 1; // never equals cur_pos + 1
    for (u32 p = 0; p < x.n_blocks; p++)
        x.pos_of[x.blocks[p]->id] = p;

    x.frame = st_wasm_layout_frame(g, fn);
    x.fp_local = st_wasm_new_local(&x, ST_WASM_I32);
    x.pc_local = st_wasm_new_local(&x, ST_WASM_I32);

    for (u32 p = 0; p < x.n_blocks; p++) {
        for (ST_ir_inst_t *in = x.blocks[p]->first; in; in = in->next) {
            if (!st_wasm_inst_has_value(in) || in->id >= x.n_ids)
                continue;
            u8 vt;
            if (in->kind == ST_IR_CALL || in->kind == ST_IR_CALL_INDIRECT)
                vt = st_wasm_call_ret0_is_float(g, in) ? ST_WASM_F64 : ST_WASM_I64;
            else
                vt = st_wasm_local_vt(in->ty);
            x.local_of[in->id] = st_wasm_new_local(&x, vt);
        }
    }

    if (x.n_blocks == 0) {
        EMIT(&x, UNREACHABLE);
    } else {
        if (x.frame) {
            EMIT_IDX(&x, GLOBAL_GET, ST_WASM_G_SP);
            ST_wasm_op_i32(&x.c, (i32)x.frame);
            EMIT(&x, I32_SUB);
            EMIT_IDX(&x, LOCAL_TEE, x.fp_local);
            EMIT_IDX(&x, GLOBAL_SET, ST_WASM_G_SP);
        }

        ST_ir_term_kind_t k0 = x.blocks[0]->term.kind;
        x.dispatch = !(x.n_blocks == 1 && (k0 == ST_IR_TERM_RET || k0 == ST_IR_TERM_UNREACHABLE ||
                                           k0 == ST_IR_TERM_NONE));
        if (!x.dispatch) {
            st_wasm_emit_block(&x, 0);
        } else {
            u32 entry_pos = 0;
            if (fn->entry && fn->entry->id < x.n_pos_of && x.pos_of[fn->entry->id] < x.n_blocks)
                entry_pos = x.pos_of[fn->entry->id];
            if (entry_pos) {
                ST_wasm_op_i32(&x.c, (i32)entry_pos);
                EMIT_IDX(&x, LOCAL_SET, x.pc_local);
            }
            // loop { block*N { br_table } code0 end code1 end ... }
            ST_wasm_op_block(&x.c, ST_WASM_OP_LOOP, ST_WASM_BLOCK_EMPTY);
            for (u32 p = 0; p < x.n_blocks; p++)
                ST_wasm_op_block(&x.c, ST_WASM_OP_BLOCK, ST_WASM_BLOCK_EMPTY);
            EMIT_IDX(&x, LOCAL_GET, x.pc_local);
            u32 *labels = malloc(sizeof(u32) * x.n_blocks);
            for (u32 p = 0; p < x.n_blocks; p++)
                labels[p] = p;
            ST_wasm_op_br_table(&x.c, labels, x.n_blocks, x.n_blocks - 1);
            free(labels);
            for (u32 p = 0; p < x.n_blocks; p++) {
                EMIT(&x, END); // closes block p: the code of block p starts right here
                st_wasm_emit_block(&x, p);
            }
            EMIT(&x, END);         // loop
            EMIT(&x, UNREACHABLE); // the last block always branches or returns
        }
    }
    EMIT(&x, END); // function

    char *name = st_wasm_cstr(fn->name);
    u32 idx = ST_wasm_add_func(&g->wm, x.sig->type_idx, x.lt.items, x.lt.count, &x.c, name);
    free(name);
    ST_assert(idx == g->fn_idx[fi]);

    free(x.local_of);
    free(x.pos_of);
    ST_wasm_buf_free(&x.c);
    ST_wasm_buf_free(&x.lt);
}

// _start: set up 'args' when main wants them, call main, exit with its result
static void st_wasm_emit_start(ST_wasm_gen_t *g) {
    ST_wasm_buf_t c = {0};
    ST_wasm_sig_t *msig = &g->sig[st_wasm_fn_index(g, g->main_fn)];
    u8 locals[8] = {ST_WASM_I32, ST_WASM_I32, ST_WASM_I32, ST_WASM_I32,
                    ST_WASM_I32, ST_WASM_I32, ST_WASM_I32, ST_WASM_I32};
    // locals: 0 argc, 1 bufsize, 2 arr, 3 argv, 4 buf, 5 i, 6 p, 7 n
    u32 n_locals = 0;

    if (g->main_wants_args && g->opt->wasi) {
        n_locals = 8;
        u32 s = g->scratch_addr;
        ST_wasm_op_i32(&c, (i32)s);
        ST_wasm_op_i32(&c, (i32)(s + 4));
        ST_wasm_op_idx(&c, ST_WASM_OP_CALL, g->imp_args_sizes_get);
        ST_wasm_op(&c, ST_WASM_OP_DROP);
        ST_wasm_op_i32(&c, (i32)s);
        ST_wasm_op_mem(&c, ST_WASM_OP_I32_LOAD, 2, 0);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_SET, 0);
        ST_wasm_op_i32(&c, (i32)(s + 4));
        ST_wasm_op_mem(&c, ST_WASM_OP_I32_LOAD, 2, 0);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_SET, 1);
        // arr = (sp - (16 + 4) * argc - bufsize) & ~15; sp = arr
        ST_wasm_op_idx(&c, ST_WASM_OP_GLOBAL_GET, ST_WASM_G_SP);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 0);
        ST_wasm_op_i32(&c, 20);
        ST_wasm_op(&c, ST_WASM_OP_I32_MUL);
        ST_wasm_op(&c, ST_WASM_OP_I32_SUB);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 1);
        ST_wasm_op(&c, ST_WASM_OP_I32_SUB);
        ST_wasm_op_i32(&c, -16);
        ST_wasm_op(&c, ST_WASM_OP_I32_AND);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_TEE, 2);
        ST_wasm_op_idx(&c, ST_WASM_OP_GLOBAL_SET, ST_WASM_G_SP);
        // argv = arr + 16 * argc; buf = argv + 4 * argc
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 2);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 0);
        ST_wasm_op_i32(&c, 16);
        ST_wasm_op(&c, ST_WASM_OP_I32_MUL);
        ST_wasm_op(&c, ST_WASM_OP_I32_ADD);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_SET, 3);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 3);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 0);
        ST_wasm_op_i32(&c, 4);
        ST_wasm_op(&c, ST_WASM_OP_I32_MUL);
        ST_wasm_op(&c, ST_WASM_OP_I32_ADD);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_SET, 4);
        // args_get(argv, buf)
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 3);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 4);
        ST_wasm_op_idx(&c, ST_WASM_OP_CALL, g->imp_args_get);
        ST_wasm_op(&c, ST_WASM_OP_DROP);
        // for i in 0..argc: arr[i] = { argv[i], strlen(argv[i]) }
        ST_wasm_op_block(&c, ST_WASM_OP_BLOCK, ST_WASM_BLOCK_EMPTY);
        ST_wasm_op_block(&c, ST_WASM_OP_LOOP, ST_WASM_BLOCK_EMPTY);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 5);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 0);
        ST_wasm_op(&c, ST_WASM_OP_I32_GE_U);
        ST_wasm_op_idx(&c, ST_WASM_OP_BR_IF, 1);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 3);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 5);
        ST_wasm_op_i32(&c, 2);
        ST_wasm_op(&c, ST_WASM_OP_I32_SHL);
        ST_wasm_op(&c, ST_WASM_OP_I32_ADD);
        ST_wasm_op_mem(&c, ST_WASM_OP_I32_LOAD, 2, 0);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_SET, 6);
        ST_wasm_op_i32(&c, 0);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_SET, 7);
        ST_wasm_op_block(&c, ST_WASM_OP_BLOCK, ST_WASM_BLOCK_EMPTY);
        ST_wasm_op_block(&c, ST_WASM_OP_LOOP, ST_WASM_BLOCK_EMPTY);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 6);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 7);
        ST_wasm_op(&c, ST_WASM_OP_I32_ADD);
        ST_wasm_op_mem(&c, ST_WASM_OP_I32_LOAD8_U, 0, 0);
        ST_wasm_op(&c, ST_WASM_OP_I32_EQZ);
        ST_wasm_op_idx(&c, ST_WASM_OP_BR_IF, 1);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 7);
        ST_wasm_op_i32(&c, 1);
        ST_wasm_op(&c, ST_WASM_OP_I32_ADD);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_SET, 7);
        ST_wasm_op_idx(&c, ST_WASM_OP_BR, 0);
        ST_wasm_op(&c, ST_WASM_OP_END);
        ST_wasm_op(&c, ST_WASM_OP_END);
        for (u32 half = 0; half < 2; half++) { // store ptr, then len
            ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 2);
            ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 5);
            ST_wasm_op_i32(&c, 4);
            ST_wasm_op(&c, ST_WASM_OP_I32_SHL);
            ST_wasm_op(&c, ST_WASM_OP_I32_ADD);
            ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, half ? 7 : 6);
            ST_wasm_op(&c, ST_WASM_OP_I64_EXTEND_I32_U);
            ST_wasm_op_mem(&c, ST_WASM_OP_I64_STORE, 3, half ? 8 : 0);
        }
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 5);
        ST_wasm_op_i32(&c, 1);
        ST_wasm_op(&c, ST_WASM_OP_I32_ADD);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_SET, 5);
        ST_wasm_op_idx(&c, ST_WASM_OP_BR, 0);
        ST_wasm_op(&c, ST_WASM_OP_END);
        ST_wasm_op(&c, ST_WASM_OP_END);
        // main(args.ptr, args.len)
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 2);
        ST_wasm_op(&c, ST_WASM_OP_I64_EXTEND_I32_U);
        ST_wasm_op_idx(&c, ST_WASM_OP_LOCAL_GET, 0);
        ST_wasm_op(&c, ST_WASM_OP_I64_EXTEND_I32_U);
    } else {
        for (u32 i = 0; i < msig->n_params; i++)
            ST_wasm_op_i64(&c, 0);
    }

    ST_wasm_op_idx(&c, ST_WASM_OP_CALL, g->fn_idx[st_wasm_fn_index(g, g->main_fn)]);

    if (g->opt->wasi) {
        if (msig->n_results == 2)
            ST_wasm_op(&c, ST_WASM_OP_DROP);
        if (msig->n_results >= 1 && msig->results[0] == ST_WASM_I64) {
            ST_wasm_op(&c, ST_WASM_OP_I32_WRAP_I64);
        } else {
            if (msig->n_results >= 1)
                ST_wasm_op(&c, ST_WASM_OP_DROP);
            ST_wasm_op_i32(&c, 0);
        }
        ST_wasm_op_idx(&c, ST_WASM_OP_CALL, g->imp_proc_exit);
    } else {
        for (u32 i = 0; i < msig->n_results; i++)
            ST_wasm_op(&c, ST_WASM_OP_DROP);
    }
    ST_wasm_op(&c, ST_WASM_OP_END);

    u32 ty = ST_wasm_add_type(&g->wm, NULL, 0, NULL, 0);
    u32 idx = ST_wasm_add_func(&g->wm, ty, locals, n_locals, &c, "_start");
    ST_wasm_add_export(&g->wm, "_start", ST_WASM_EXT_FUNC, idx);
    ST_wasm_buf_free(&c);
}

static void st_wasm_gen_free(ST_wasm_gen_t *g) {
    for (u32 i = 0; i < g->n_fns; i++)
        st_wasm_sig_free(&g->sig[i]);
    for (u32 i = 0; i < g->n_rt; i++) {
        free(g->rt[i].name);
        st_wasm_sig_free(&g->rt[i].sig);
    }
    free(g->rt);
    free(g->sig);
    free(g->fn_idx);
    free(g->fn_import);
    free(g->fn_thunk);
    free(g->fn_thunk_imp);
    free(g->fn_tbl);
    free(g->sorted);
    free(g->str_hdr);
    free(g->str_data);
    free(g->tinfo_addr);
    free(g->glob_addr);
    ST_wasm_buf_free(&g->data);
    ST_wasm_module_free(&g->wm);
}

// Looks at every call and every address-of-function to decide which externs become imports
// and which functions need a slot in the indirect call table
static void st_wasm_scan_refs(ST_wasm_gen_t *g) {
    ST_ir_module_t *m = g->m;

    for (u32 f = 0; f < g->n_fns; f++) {
        ST_ir_fn_t *fn = m->fns.items[f];
        if (fn->is_extern)
            continue;
        for (u32 b = 0; b < fn->blocks.count; b++) {
            for (ST_ir_inst_t *in = fn->blocks.items[b]->first; in; in = in->next) {
                if (in->removed || in->kind != ST_IR_CALL)
                    continue;
                ST_ir_fn_t *callee = st_wasm_callee(g, in);
                i32 ci = st_wasm_fn_index(g, callee);
                if (ci < 0) {
                    st_wasm_rt_ref(g, in->call.callee_name, in, NULL);
                    continue;
                }
                if (!callee->is_extern)
                    continue;
                g->fn_import[ci] = 1;
                ST_wasm_sig_t seen;
                st_wasm_sig_from_call(g, in, callee, &seen);
                if (!g->sig[ci].set) {
                    g->sig[ci] = seen;
                } else {
                    // another signature (variadic callee): becomes its own import
                    if (!st_wasm_sig_same(&g->sig[ci], &seen))
                        st_wasm_rt_ref(g, callee->name, in, callee);
                    st_wasm_sig_free(&seen);
                }
            }
        }
    }

    for (u32 f = 0; f < g->n_fns; f++) {
        ST_ir_fn_t *fn = m->fns.items[f];
        if (fn->is_extern)
            continue;
        for (u32 b = 0; b < fn->blocks.count; b++) {
            for (ST_ir_inst_t *in = fn->blocks.items[b]->first; in; in = in->next) {
                if (in->removed || in->kind != ST_IR_GLOBAL_ADDR)
                    continue;
                i32 ci = st_wasm_fn_index(g, ST_ir_module_find_fn(m, in->global_name));
                if (ci >= 0)
                    g->fn_tbl[ci] = ~0u;
            }
        }
    }
    for (u32 i = 0; i < m->globals.count; i++) {
        ST_ir_global_var_t *gv = &m->globals.items[i];
        for (u32 k = 0; k < gv->field_inits.count; k++) {
            ST_ir_global_field_init_t *fi = &gv->field_inits.items[k];
            if (!fi->is_fn_ref)
                continue;
            i32 ci = st_wasm_fn_index(g, ST_ir_module_find_fn(m, fi->fn_name));
            if (ci >= 0)
                g->fn_tbl[ci] = ~0u;
        }
    }

    // number the table slots (0 stays the null function pointer) and import address-only externs
    for (u32 f = 0; f < g->n_fns; f++) {
        if (g->fn_tbl[f] != ~0u)
            continue;
        g->fn_tbl[f] = ++g->n_table;
        ST_ir_fn_t *fn = m->fns.items[f];
        if (fn->is_extern) {
            g->fn_import[f] = 1;
            if (!g->sig[f].set)
                st_wasm_sig_from_fn_ty(g, fn, &g->sig[f]);
        }
    }
}

b8 ST_wasm_generate_ex(FILE *out, ST_ir_module_t *m, const ST_wasm_options_t *optp, b8 emit_entry) {
    ST_wasm_options_t def = ST_wasm_default_options();
    ST_wasm_gen_t g;
    memset(&g, 0, sizeof(g));
    g.m = m;
    g.opt = optp ? optp : &def;
    g.emit_entry = emit_entry;
    ST_wasm_module_init(&g.wm);
    g.wm.emit_names = g.opt->names;

    g.n_fns = m->fns.count;
    g.sig = calloc(g.n_fns + 1, sizeof(ST_wasm_sig_t));
    g.fn_idx = calloc(g.n_fns + 1, sizeof(u32));
    g.fn_import = calloc(g.n_fns + 1, sizeof(b8));
    g.fn_thunk = calloc(g.n_fns + 1, sizeof(b8));
    g.fn_thunk_imp = calloc(g.n_fns + 1, sizeof(u32));
    g.fn_tbl = calloc(g.n_fns + 1, sizeof(u32));
    g.sorted = malloc(sizeof(ST_wasm_fnptr_t) * (g.n_fns + 1));
    for (u32 i = 0; i < g.n_fns; i++)
        g.sorted[i] = (ST_wasm_fnptr_t){m->fns.items[i], i};
    qsort(g.sorted, g.n_fns, sizeof(ST_wasm_fnptr_t), st_wasm_fnptr_cmp);

    for (u32 i = 0; i < g.n_fns; i++)
        if (!m->fns.items[i]->is_extern)
            st_wasm_sig_from_body(&g, m->fns.items[i], &g.sig[i]);

    st_wasm_scan_refs(&g);

    g.main_fn = emit_entry ? ST_ir_module_find_fn(m, ST_cstr_to_str("main")) : NULL;
    i32 main_i = st_wasm_fn_index(&g, g.main_fn);
    if (emit_entry && (main_i < 0 || g.main_fn->is_extern)) {
        st_wasm_error(&g, NULL, "no 'main' function to build an entry point for");
        g.main_fn = NULL;
    }
    if (g.main_fn) {
        g.main_wants_args = g.main_fn->ty && g.main_fn->ty->params.count == 1;
        ST_wasm_sig_t *ms = &g.sig[main_i];
        if (ms->sret)
            st_wasm_error(&g, g.main_fn, "main may return at most two values");
        if (g.main_wants_args && ms->n_params != 2)
            st_wasm_error(&g, g.main_fn, "main(args) must take exactly (ptr, len)");
    }

    // imports first: they take the lowest function indices
    u32 n_imp = 0;
    if (g.main_fn && g.opt->wasi) {
        const u8 i32x1[1] = {ST_WASM_I32};
        const u8 i32x2[2] = {ST_WASM_I32, ST_WASM_I32};
        u32 t_exit = ST_wasm_add_type(&g.wm, i32x1, 1, NULL, 0);
        u32 t_args = ST_wasm_add_type(&g.wm, i32x2, 2, i32x1, 1);
        g.imp_proc_exit = ST_wasm_add_import_func(&g.wm, "wasi_snapshot_preview1", "proc_exit", t_exit);
        n_imp++;
        if (g.main_wants_args) {
            g.imp_args_sizes_get =
                ST_wasm_add_import_func(&g.wm, "wasi_snapshot_preview1", "args_sizes_get", t_args);
            g.imp_args_get =
                ST_wasm_add_import_func(&g.wm, "wasi_snapshot_preview1", "args_get", t_args);
            n_imp += 2;
        }
    }
    for (u32 i = 0; i < g.n_fns; i++) {
        ST_ir_fn_t *fn = m->fns.items[i];
        if (!fn->is_extern || !g.fn_import[i])
            continue;
        char *name = st_wasm_cstr(fn->name);
        if (st_wasm_import_narrowable(&g, fn, &g.sig[i])) {
            // the host sees the declared 32 bit signature; fn_idx becomes the wide thunk below
            u32 nty = st_wasm_narrow_type(&g, fn, &g.sig[i]);
            g.fn_thunk_imp[i] = ST_wasm_add_import_func(&g.wm, "env", name, nty);
            g.fn_thunk[i] = 1;
        } else {
            g.fn_idx[i] = ST_wasm_add_import_func(&g.wm, "env", name, g.sig[i].type_idx);
        }
        free(name);
        n_imp++;
    }
    for (u32 r = 0; r < g.n_rt; r++) {
        if (g.rt[r].builtin)
            continue;
        g.rt[r].idx = ST_wasm_add_import_func(&g.wm, "env", g.rt[r].name, g.rt[r].sig.type_idx);
        n_imp++;
    }
    u32 next = n_imp;
    for (u32 i = 0; i < g.n_fns; i++)
        if (!m->fns.items[i]->is_extern || g.fn_thunk[i])
            g.fn_idx[i] = next++;
    for (u32 r = 0; r < g.n_rt; r++)
        if (g.rt[r].builtin)
            g.rt[r].idx = next++;

    st_wasm_layout_data(&g);

    for (u32 i = 0; i < g.n_fns; i++) {
        if (!m->fns.items[i]->is_extern)
            st_wasm_emit_fn(&g, i);
        else if (g.fn_thunk[i])
            st_wasm_emit_import_thunk(&g, i);
    }

    for (u32 r = 0; r < g.n_rt; r++)
        if (g.rt[r].builtin)
            st_wasm_emit_string_eq(&g, r);

    if (g.main_fn)
        st_wasm_emit_start(&g);

    // globals: 0 = shadow stack pointer, 1 = heap base
    ST_wasm_add_global(&g.wm, ST_WASM_I32, 1, g.stack_top);
    u32 heap_g = ST_wasm_add_global(&g.wm, ST_WASM_I32, 0, g.stack_top);
    ST_wasm_add_export(&g.wm, "__heap_base", ST_WASM_EXT_GLOBAL, heap_g);

    u32 pages = (g.stack_top + ST_WASM_PAGE_SIZE - 1) / ST_WASM_PAGE_SIZE + g.opt->extra_pages;
    ST_wasm_set_memory(&g.wm, pages, 0);
    if (g.opt->export_memory)
        ST_wasm_add_export(&g.wm, "memory", ST_WASM_EXT_MEMORY, 0);

    // indirect call table: slot 0 is the null pointer and traps when called
    ST_wasm_set_table(&g.wm, g.n_table + 1);
    // hosts that start a callback by function pointer (a table index) need to reach the table
    if (g.opt->export_table)
        ST_wasm_add_export(&g.wm, "__indirect_function_table", ST_WASM_EXT_TABLE, 0);
    if (g.n_table) {
        u32 *elems = calloc(g.n_table, sizeof(u32));
        for (u32 i = 0; i < g.n_fns; i++)
            if (g.fn_tbl[i])
                elems[g.fn_tbl[i] - 1] = g.fn_idx[i];
        ST_wasm_add_elem(&g.wm, 1, elems, g.n_table);
        free(elems);
    }

    if (g.opt->export_pub_fns) {
        for (u32 i = 0; i < g.n_fns; i++) {
            ST_ir_fn_t *fn = m->fns.items[i];
            if (fn->is_extern || !fn->is_pub)
                continue;
            char *name = st_wasm_cstr(fn->name);
            b8 dup = !strcmp(name, "memory") || !strcmp(name, "_start") ||
                     !strcmp(name, "__heap_base");
            for (u32 e = 0; e < g.wm.n_exports && !dup; e++)
                dup = !strcmp(g.wm.exports[e].name, name);
            if (!dup) {
                u32 eidx = st_wasm_has_narrow(fn, &g.sig[i]) ? st_wasm_emit_export_wrapper(&g, i)
                                                             : g.fn_idx[i];
                ST_wasm_add_export(&g.wm, name, ST_WASM_EXT_FUNC, eidx);
            }
            free(name);
        }
    }

    if (g.data.count)
        ST_wasm_add_data(&g.wm, ST_WASM_DATA_BASE, g.data.items, g.data.count);

    b8 ok = !g.failed;
    if (ok) {
        ST_wasm_buf_t bin = {0};
        ST_wasm_module_encode(&g.wm, &bin);
        FILE *o = out ? out : stdout;
        ok = fwrite(bin.items, 1, bin.count, o) == bin.count;
        if (!ok)
            fprintf(stderr, "storthc: wasm backend: could not write the output\n");
        ST_wasm_buf_free(&bin);
    }
    st_wasm_gen_free(&g);
    return ok;
}

b8 ST_wasm_generate(FILE *out, ST_ir_module_t *m, ST_string_t src, ST_string_t file,
                    b8 emit_entry, b8 debug_info) {
    ST_unused(src);
    ST_unused(file);
    ST_wasm_options_t o = ST_wasm_default_options();
    o.names = debug_info;
    return ST_wasm_generate_ex(out, m, &o, emit_entry);
}
