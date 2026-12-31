#include "st_chasm.h"

#ifdef _WIN32

b8 ST_chasm_generate(FILE *out, ST_ir_module_t *m, ST_string_t src,
                     ST_string_t file, b8 emit_entry, b8 debug_info) {
    ST_unused(out);
    ST_unused(m);
    ST_unused(src);
    ST_unused(file);
    ST_unused(emit_entry);
    ST_unused(debug_info);
    fprintf(stderr, "chasm: COFF output is not supported, use --nasm\n");
    return 0;
}

b8 ST_chasm_assemble(const char *asm_path, const char *obj_path) {
    ST_unused(asm_path);
    ST_unused(obj_path);
    fprintf(stderr, "chasm: COFF output is not supported, use --nasm\n");
    return 0;
}

#else

#include <ctype.h>
#include <elf.h>
#include <stdarg.h>
#include <string.h>

#include "st_address_sanitizer.h"
#include "st_nasm.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wtype-limits"
#include "../../vendor/asm_x64.c"
#pragma GCC diagnostic pop

#define CH_MAX_TERMS 6
#define CH_MAX_OPERANDS 4
#define CH_WIDE_PLACEHOLDER 0x7FFFFFF0
#define CH_NO_REG 0x10

typedef struct {
    u8 *data;
    u64 len, cap;
} ch_buf_t;

typedef struct ch_sym_t ch_sym_t;

typedef struct {
    i64 value;
    u32 count;
    ch_sym_t *sym[CH_MAX_TERMS];
    i32 sign[CH_MAX_TERMS];
} ch_expr_t;

struct ch_sym_t {
    const char *name;
    u32 len;
    i32 section;
    u64 value;
    b8 defined, global, external, is_equ, used, resolving;
    ch_expr_t equ;
    u32 index, id;
};

typedef enum { CH_FIX_ABS, CH_FIX_PCREL, CH_FIX_BRANCH } ch_fix_kind_t;

typedef struct {
    u64 offset, end;
    u32 size, line, line_len;
    const char *line_start;
    b8 sign_extended;
    ch_fix_kind_t kind;
    ch_expr_t expr;
} ch_fix_t;

typedef struct {
    Elf64_Rela *items;
    u32 count, capacity;
} ch_relas_t;

typedef struct {
    ch_fix_t *items;
    u32 count, capacity;
} ch_fixes_t;

typedef struct {
    const char *name;
    ch_buf_t data;
    u64 size, align, flags;
    u32 type, sym_index, shndx;
    ch_fixes_t fixes;
    ch_relas_t relas;
} ch_section_t;

typedef struct {
    ch_section_t **items;
    u32 count, capacity;
} ch_sections_t;

typedef struct {
    ch_sym_t **items;
    u32 count, capacity;
} ch_syms_t;

typedef struct {
    ST_arena_t *arena;
    ch_sections_t sections;
    ch_syms_t syms;
    ch_sym_t **table;
    u32 table_cap;
    i32 cur;
    const char *scope;
    u32 scope_len;
    u32 line;
    const char *line_start;
    u32 line_len;
    b8 default_rel;
    b8 failed;
} ch_t;

typedef enum { CH_OP_REG, CH_OP_IMM, CH_OP_MEM } ch_op_kind_t;

typedef struct {
    ch_op_kind_t kind;
    u64 mask;
    u32 size;
    u32 num;
    b8 is_short;
    b8 rip;
    u32 base, index, scale, segment;
    b8 addr32;
    ch_expr_t expr;
} ch_operand_t;

typedef struct {
    const char *p, *end;
} ch_cursor_t;

static void ch_error(ch_t *c, const char *fmt, ...) {
    if (c->failed)
        return;
    c->failed = 1;
    fprintf(stderr, "chasm: line %u: ", c->line);
    va_list args;
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fprintf(stderr, "\n    %.*s\n", (int)c->line_len, c->line_start ? c->line_start : "");
}

static void ch_buf_reserve(ch_t *c, ch_buf_t *b, u64 extra) {
    if (b->len + extra <= b->cap)
        return;
    u64 cap = b->cap ? b->cap * 2 : 4096;
    while (cap < b->len + extra)
        cap *= 2;
    u8 *data = ST_arena_push(c->arena, cap);
    if (b->len)
        memcpy(data, b->data, b->len);
    b->data = data;
    b->cap = cap;
}

static void ch_buf_put(ch_t *c, ch_buf_t *b, const void *data, u64 len) {
    ch_buf_reserve(c, b, len);
    memcpy(b->data + b->len, data, len);
    b->len += len;
}

static ch_section_t *ch_cur(ch_t *c) {
    return c->sections.items[c->cur];
}

static u64 ch_here(ch_t *c) {
    ch_section_t *s = ch_cur(c);
    return s->type == SHT_NOBITS ? s->size : s->data.len;
}

static void ch_emit(ch_t *c, const void *data, u64 len) {
    ch_section_t *s = ch_cur(c);
    if (s->type == SHT_NOBITS) {
        ch_error(c, "initialized data in a nobits section");
        return;
    }
    ch_buf_put(c, &s->data, data, len);
}

static void ch_emit_fill(ch_t *c, u8 byte, u64 len) {
    ch_section_t *s = ch_cur(c);
    if (s->type == SHT_NOBITS) {
        s->size += len;
        return;
    }
    ch_buf_reserve(c, &s->data, len);
    memset(s->data.data + s->data.len, byte, len);
    s->data.len += len;
}

static i32 ch_section(ch_t *c, const char *name, u32 len) {
    for (u32 i = 0; i < c->sections.count; i++) {
        const char *n = c->sections.items[i]->name;
        if (strlen(n) == len && memcmp(n, name, len) == 0)
            return (i32)i;
    }
    ch_section_t *s = ST_arena_push_zeroed(c->arena, sizeof(*s));
    char *copy = ST_arena_push(c->arena, len + 1);
    memcpy(copy, name, len);
    copy[len] = 0;
    s->name = copy;
    s->type = SHT_PROGBITS;
    s->flags = SHF_ALLOC;
    s->align = 1;
    if (strcmp(copy, ".text") == 0) {
        s->flags = SHF_ALLOC | SHF_EXECINSTR;
        s->align = 16;
    } else if (strcmp(copy, ".data") == 0) {
        s->flags = SHF_ALLOC | SHF_WRITE;
        s->align = 4;
    } else if (strcmp(copy, ".bss") == 0) {
        s->flags = SHF_ALLOC | SHF_WRITE;
        s->type = SHT_NOBITS;
        s->align = 4;
    } else if (strcmp(copy, ".rodata") == 0) {
        s->align = 4;
    }
    ST_da_append_arena(c->arena, &c->sections, s);
    return (i32)c->sections.count - 1;
}

static u32 ch_hash(const char *s, u32 len) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < len; i++)
        h = (h ^ (u8)s[i]) * 16777619u;
    return h;
}

static ch_sym_t *ch_sym_new(ch_t *c, const char *name, u32 len) {
    ch_sym_t *s = ST_arena_push_zeroed(c->arena, sizeof(*s));
    char *copy = ST_arena_push(c->arena, len + 1);
    memcpy(copy, name, len);
    copy[len] = 0;
    s->name = copy;
    s->len = len;
    s->section = -1;
    s->id = c->syms.count;
    ST_da_append_arena(c->arena, &c->syms, s);
    return s;
}

static ch_sym_t *ch_intern(ch_t *c, const char *name, u32 len) {
    if ((c->syms.count + 1) * 2 >= c->table_cap) {
        u32 cap = c->table_cap ? c->table_cap * 2 : 4096;
        ch_sym_t **table = ST_arena_push_zeroed(c->arena, sizeof(*table) * cap);
        for (u32 i = 0; i < c->table_cap; i++) {
            ch_sym_t *s = c->table[i];
            if (!s)
                continue;
            u32 slot = ch_hash(s->name, s->len) & (cap - 1);
            while (table[slot])
                slot = (slot + 1) & (cap - 1);
            table[slot] = s;
        }
        c->table = table;
        c->table_cap = cap;
    }
    u32 slot = ch_hash(name, len) & (c->table_cap - 1);
    while (c->table[slot]) {
        ch_sym_t *s = c->table[slot];
        if (s->len == len && memcmp(s->name, name, len) == 0)
            return s;
        slot = (slot + 1) & (c->table_cap - 1);
    }
    c->table[slot] = ch_sym_new(c, name, len);
    return c->table[slot];
}

static ch_sym_t *ch_symbol(ch_t *c, const char *name, u32 len) {
    if (name[0] != '.' || (len > 1 && name[1] == '.'))
        return ch_intern(c, name, len);
    char *full = ST_arena_push(c->arena, c->scope_len + len);
    if (c->scope_len)
        memcpy(full, c->scope, c->scope_len);
    memcpy(full + c->scope_len, name, len);
    return ch_intern(c, full, c->scope_len + len);
}

static ch_sym_t *ch_position(ch_t *c) {
    ch_sym_t *s = ch_sym_new(c, "", 0);
    s->defined = 1;
    s->section = c->cur;
    s->value = ch_here(c);
    return s;
}

static void ch_skip(ch_cursor_t *cur) {
    while (cur->p < cur->end && isspace((u8)*cur->p))
        cur->p++;
}

static b8 ch_accept(ch_cursor_t *cur, char glyph) {
    ch_skip(cur);
    if (cur->p < cur->end && *cur->p == glyph) {
        cur->p++;
        return 1;
    }
    return 0;
}

static b8 ch_ident_start(char glyph) {
    return isalpha((u8)glyph) || glyph == '_' || glyph == '.' || glyph == '?' || glyph == '@' || glyph == '$';
}

static b8 ch_ident_char(char glyph) {
    return ch_ident_start(glyph) || isdigit((u8)glyph) || glyph == '#' || glyph == '~';
}

static b8 ch_word(ch_cursor_t *cur, const char **out, u32 *len) {
    ch_skip(cur);
    if (cur->p >= cur->end || !ch_ident_start(*cur->p))
        return 0;
    const char *start = cur->p++;
    while (cur->p < cur->end && ch_ident_char(*cur->p))
        cur->p++;
    *out = start;
    *len = (u32)(cur->p - start);
    return 1;
}

static b8 ch_is(const char *word, u32 len, const char *lit) {
    for (u32 i = 0; i < len; i++)
        if (!lit[i] || tolower((u8)word[i]) != lit[i])
            return 0;
    return lit[len] == 0;
}

static b8 ch_keyword(ch_cursor_t *cur, const char *lit) {
    ch_cursor_t save = *cur;
    const char *w;
    u32 n;
    if (ch_word(cur, &w, &n) && ch_is(w, n, lit))
        return 1;
    *cur = save;
    return 0;
}

typedef struct {
    const char *name;
    u64 mask;
    u32 num, size;
} ch_reg_t;

static const char *ch_gpr64[] = {"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
                                 "r8",  "r9",  "r10", "r11", "r12", "r13", "r14", "r15"};
static const char *ch_gpr32[] = {"eax", "ecx", "edx",  "ebx",  "esp",  "ebp",  "esi",  "edi",
                                 "r8d", "r9d", "r10d", "r11d", "r12d", "r13d", "r14d", "r15d"};
static const char *ch_gpr16[] = {"ax",  "cx",  "dx",   "bx",   "sp",   "bp",   "si",   "di",
                                 "r8w", "r9w", "r10w", "r11w", "r12w", "r13w", "r14w", "r15w"};
static const char *ch_gpr8[] = {"al",  "cl",  "dl",   "bl",   "spl",  "bpl",  "sil",  "dil",
                                "r8b", "r9b", "r10b", "r11b", "r12b", "r13b", "r14b", "r15b"};
static const char *ch_gpr8h[] = {"ah", "ch", "dh", "bh"};
static const char *ch_sregs[] = {"es", "cs", "ss", "ds", "fs", "gs"};

static b8 ch_numbered(const char *w, u32 n, const char *prefix, u32 limit, u32 *num) {
    u32 p = (u32)strlen(prefix);
    if (n <= p || n > p + 2)
        return 0;
    u32 v = 0;
    for (u32 i = 0; i < n; i++) {
        if (i < p) {
            if (tolower((u8)w[i]) != prefix[i])
                return 0;
        } else {
            if (!isdigit((u8)w[i]))
                return 0;
            v = v * 10 + (u32)(w[i] - '0');
        }
    }
    *num = v;
    return v < limit;
}

static b8 ch_register(const char *w, u32 n, ch_reg_t *r) {
    for (u32 i = 0; i < 16; i++) {
        if (ch_is(w, n, ch_gpr64[i])) {
            *r = (ch_reg_t){ch_gpr64[i], R64 | (i == 0 ? RAX : 0), i, 8};
            return 1;
        }
        if (ch_is(w, n, ch_gpr32[i])) {
            *r = (ch_reg_t){ch_gpr32[i], R32 | (i == 0 ? EAX : 0), i, 4};
            return 1;
        }
        if (ch_is(w, n, ch_gpr16[i])) {
            *r = (ch_reg_t){ch_gpr16[i], R16 | (i == 0 ? AX : 0) | (i == 2 ? DX : 0), i, 2};
            return 1;
        }
        if (ch_is(w, n, ch_gpr8[i])) {
            *r = (ch_reg_t){ch_gpr8[i], R8 | (i == 0 ? AL : 0) | (i == 1 ? CL : 0), i, 1};
            return 1;
        }
    }
    for (u32 i = 0; i < 4; i++)
        if (ch_is(w, n, ch_gpr8h[i])) {
            *r = (ch_reg_t){ch_gpr8h[i], RH, i + 4, 1};
            return 1;
        }
    for (u32 i = 0; i < 6; i++)
        if (ch_is(w, n, ch_sregs[i])) {
            *r = (ch_reg_t){ch_sregs[i], SREG | (i == 4 ? FS : 0) | (i == 5 ? GS : 0), i + 1, 0};
            return 1;
        }
    u32 num;
    if (ch_numbered(w, n, "xmm", 16, &num)) {
        *r = (ch_reg_t){"xmm", XMM | (num == 0 ? XMM_0 : 0), num, 0};
        return 1;
    }
    if (ch_numbered(w, n, "ymm", 16, &num)) {
        *r = (ch_reg_t){"ymm", YMM, num, 0};
        return 1;
    }
    if (ch_numbered(w, n, "mm", 8, &num)) {
        *r = (ch_reg_t){"mm", MM, num, 0};
        return 1;
    }
    if (ch_numbered(w, n, "st", 8, &num)) {
        *r = (ch_reg_t){"st", ST | (num == 0 ? ST_0 : 0), num, 0};
        return 1;
    }
    if (ch_numbered(w, n, "cr", 9, &num)) {
        *r = (ch_reg_t){"cr", num == 8 ? CR8 : CR0_7, num, 0};
        return 1;
    }
    if (ch_numbered(w, n, "dr", 8, &num)) {
        *r = (ch_reg_t){"dr", DREG, num, 0};
        return 1;
    }
    return 0;
}

static void ch_expr_add(ch_t *c, ch_expr_t *a, const ch_expr_t *b, i32 sign) {
    a->value = (i64)((u64)a->value + (sign > 0 ? (u64)b->value : 0ull - (u64)b->value));
    for (u32 i = 0; i < b->count; i++) {
        if (a->count == CH_MAX_TERMS) {
            ch_error(c, "expression has too many symbols");
            return;
        }
        a->sym[a->count] = b->sym[i];
        a->sign[a->count] = b->sign[i] * sign;
        a->count++;
    }
}

static ch_expr_t ch_parse_expr(ch_t *c, ch_cursor_t *cur);

static i32 ch_digit(char glyph) {
    if (isdigit((u8)glyph))
        return glyph - '0';
    if (isalpha((u8)glyph))
        return tolower((u8)glyph) - 'a' + 10;
    return 99;
}

static u64 ch_parse_number(ch_t *c, ch_cursor_t *cur) {
    const char *s = cur->p;
    while (cur->p < cur->end && (isalnum((u8)*cur->p) || *cur->p == '_'))
        cur->p++;
    const char *e = cur->p;
    u32 base = 10;
    if (e - s > 2 && s[0] == '0' && tolower((u8)s[1]) == 'x') {
        base = 16;
        s += 2;
    } else if (e - s > 2 && s[0] == '0' && tolower((u8)s[1]) == 'b') {
        base = 2;
        s += 2;
    } else if (tolower((u8)e[-1]) == 'h') {
        base = 16;
        e--;
    }
    u64 v = 0;
    for (; s < e; s++) {
        if (*s == '_')
            continue;
        i32 d = ch_digit(*s);
        if (d >= (i32)base) {
            ch_error(c, "bad number");
            return 0;
        }
        v = v * base + (u64)d;
    }
    return v;
}

static ch_expr_t ch_parse_primary(ch_t *c, ch_cursor_t *cur) {
    ch_expr_t r = {0};
    ch_skip(cur);
    if (cur->p >= cur->end) {
        ch_error(c, "expected an expression");
        return r;
    }
    char glyph = *cur->p;
    if (glyph == '(') {
        cur->p++;
        r = ch_parse_expr(c, cur);
        if (!ch_accept(cur, ')'))
            ch_error(c, "expected ')'");
    } else if (glyph == '-' || glyph == '+' || glyph == '~') {
        cur->p++;
        ch_expr_t v = ch_parse_primary(c, cur);
        if (glyph == '-')
            ch_expr_add(c, &r, &v, -1);
        else if (glyph == '+')
            r = v;
        else if (v.count)
            ch_error(c, "'~' needs a constant");
        else
            r.value = ~v.value;
    } else if (isdigit((u8)glyph)) {
        r.value = (i64)ch_parse_number(c, cur);
    } else if (glyph == '\'' || glyph == '"') {
        cur->p++;
        u32 shift = 0;
        while (cur->p < cur->end && *cur->p != glyph) {
            if (shift < 64)
                r.value |= (i64)((u64)(u8)*cur->p << shift);
            shift += 8;
            cur->p++;
        }
        if (!ch_accept(cur, glyph))
            ch_error(c, "unterminated character constant");
    } else if (glyph == '$' && (cur->p + 1 >= cur->end || !ch_ident_char(cur->p[1]) || cur->p[1] == '$')) {
        cur->p++;
        r.count = 1;
        r.sign[0] = 1;
        if (cur->p < cur->end && *cur->p == '$') {
            cur->p++;
            r.sym[0] = ch_sym_new(c, "", 0);
            r.sym[0]->defined = 1;
            r.sym[0]->section = c->cur;
        } else {
            r.sym[0] = ch_position(c);
        }
    } else {
        const char *w;
        u32 n;
        if (!ch_word(cur, &w, &n)) {
            ch_error(c, "unexpected '%c' in expression", glyph);
            cur->p = cur->end;
            return r;
        }
        if (w[0] == '$' && n > 1) {
            w++;
            n--;
        }
        r.count = 1;
        r.sign[0] = 1;
        r.sym[0] = ch_symbol(c, w, n);
    }
    return r;
}

static i32 ch_peek_binop(ch_cursor_t *cur, u32 *width) {
    ch_skip(cur);
    if (cur->p >= cur->end)
        return 0;
    char a = cur->p[0], b = cur->p + 1 < cur->end ? cur->p[1] : 0;
    *width = 1;
    if ((a == '<' && b == '<') || (a == '>' && b == '>')) {
        *width = 2;
        return 4;
    }
    if (a == '*' || a == '/' || a == '%')
        return 6;
    if (a == '+' || a == '-')
        return 5;
    if (a == '&')
        return 3;
    if (a == '^')
        return 2;
    if (a == '|')
        return 1;
    return 0;
}

static ch_expr_t ch_parse_binary(ch_t *c, ch_cursor_t *cur, i32 min) {
    ch_expr_t lhs = ch_parse_primary(c, cur);
    for (;;) {
        u32 width;
        i32 prec = ch_peek_binop(cur, &width);
        if (!prec || prec < min || c->failed)
            return lhs;
        char op = *cur->p;
        cur->p += width;
        ch_expr_t rhs = ch_parse_binary(c, cur, prec + 1);
        if (op == '+' || op == '-') {
            ch_expr_add(c, &lhs, &rhs, op == '+' ? 1 : -1);
            continue;
        }
        if (lhs.count || rhs.count) {
            ch_error(c, "operator '%c' needs constants", op);
            return lhs;
        }
        u64 a = (u64)lhs.value, b = (u64)rhs.value;
        if ((op == '/' || op == '%') && !b) {
            ch_error(c, "division by zero");
            return lhs;
        }
        switch (op) {
        case '*': a *= b; break;
        case '/': a /= b; break;
        case '%': a %= b; break;
        case '<': a = b < 64 ? a << b : 0; break;
        case '>': a = b < 64 ? a >> b : 0; break;
        case '&': a &= b; break;
        case '^': a ^= b; break;
        case '|': a |= b; break;
        }
        lhs.value = (i64)a;
    }
}

static ch_expr_t ch_parse_expr(ch_t *c, ch_cursor_t *cur) {
    return ch_parse_binary(c, cur, 1);
}

static u32 ch_size_keyword(ch_cursor_t *cur) {
    static const struct {
        const char *name;
        u32 size;
    } sizes[] = {{"byte", 1},     {"word", 2},   {"dword", 4},    {"qword", 8},
                 {"oword", 16},   {"xmmword", 16}, {"yword", 32}, {"ymmword", 32}};
    for (u32 i = 0; i < ST_array_len(sizes); i++)
        if (ch_keyword(cur, sizes[i].name))
            return sizes[i].size;
    return 0;
}

static u64 ch_mem_mask(u32 size) {
    switch (size) {
    case 1: return M8;
    case 2: return M16;
    case 4: return M32;
    case 8: return M64;
    case 16: return M128;
    case 32: return M256;
    default: return X64_ALLMEMMASK;
    }
}

static const char *ch_term_end(const char *p, const char *end) {
    i32 depth = 0;
    b8 operand = 0;
    for (; p < end; p++) {
        if (*p == '(') {
            depth++;
        } else if (*p == ')') {
            depth--;
            operand = 1;
        } else if ((*p == '+' || *p == '-') && !depth && operand) {
            return p;
        } else if (ch_ident_char(*p)) {
            operand = 1;
        } else if (!isspace((u8)*p)) {
            operand = 0;
        }
    }
    return end;
}

static b8 ch_term_register(ch_t *c, const char *p, const char *end, ch_reg_t *reg, u32 *scale) {
    ch_cursor_t cur = {p, end};
    b8 found = 0;
    i64 factor = 1;
    b8 negative = ch_accept(&cur, '-');
    if (!negative)
        ch_accept(&cur, '+');
    for (;;) {
        ch_cursor_t save = cur;
        const char *w;
        u32 n;
        ch_reg_t r;
        if (ch_word(&cur, &w, &n) && ch_register(w, n, &r)) {
            if (found)
                return 0;
            found = 1;
            *reg = r;
        } else {
            cur = save;
            ch_expr_t v = ch_parse_primary(c, &cur);
            if (v.count)
                return 0;
            factor *= v.value;
        }
        if (!ch_accept(&cur, '*'))
            break;
    }
    ch_skip(&cur);
    if (!found || cur.p != cur.end)
        return 0;
    if (negative || (factor != 1 && factor != 2 && factor != 4 && factor != 8)) {
        ch_error(c, "invalid register scale");
        factor = 1;
    }
    *scale = (u32)factor;
    return 1;
}

static b8 ch_has_register(const char *p, const char *end) {
    ch_cursor_t cur = {p, end};
    while (cur.p < cur.end) {
        const char *w;
        u32 n;
        ch_reg_t r;
        if (isdigit((u8)*cur.p)) {
            while (cur.p < cur.end && isalnum((u8)*cur.p))
                cur.p++;
        } else if (ch_word(&cur, &w, &n)) {
            if (ch_register(w, n, &r))
                return 1;
        } else if (cur.p < cur.end) {
            cur.p++;
        }
    }
    return 0;
}

static void ch_parse_memory(ch_t *c, ch_cursor_t *cur, ch_operand_t *op) {
    op->kind = CH_OP_MEM;
    op->base = op->index = CH_NO_REG;
    op->scale = 1;
    b8 rel = c->default_rel;
    if (ch_keyword(cur, "rel"))
        rel = 1;
    else if (ch_keyword(cur, "abs"))
        rel = 0;
    u32 inner = ch_size_keyword(cur);
    if (inner)
        op->size = inner;
    ch_cursor_t save = *cur;
    const char *w;
    u32 n;
    ch_reg_t seg;
    if (ch_word(cur, &w, &n) && ch_register(w, n, &seg) && (seg.mask & SREG) && ch_accept(cur, ':'))
        op->segment = seg.num;
    else
        *cur = save;

    const char *close = memchr(cur->p, ']', (size_t)(cur->end - cur->p));
    if (!close) {
        ch_error(c, "expected ']'");
        cur->p = cur->end;
        return;
    }
    const char *p = cur->p;
    b8 reg32 = 0, reg64 = 0;
    while (p < close && !c->failed) {
        const char *e = ch_term_end(p, close);
        if (ch_has_register(p, e)) {
            ch_reg_t r;
            u32 scale;
            if (!ch_term_register(c, p, e, &r, &scale) || (r.size != 8 && r.size != 4)) {
                ch_error(c, "invalid register in address");
                break;
            }
            if (r.size == 4)
                reg32 = 1;
            else
                reg64 = 1;
            if (scale == 1 && op->base == CH_NO_REG) {
                op->base = r.num;
            } else if (op->index == CH_NO_REG) {
                op->index = r.num;
                op->scale = scale;
            } else {
                ch_error(c, "too many registers in address");
            }
        } else {
            ch_cursor_t term = {p, e};
            i32 sign = 1;
            if (ch_accept(&term, '-'))
                sign = -1;
            else
                ch_accept(&term, '+');
            ch_expr_t v = ch_parse_binary(c, &term, 6);
            ch_skip(&term);
            if (term.p != term.end) {
                term.p = p;
                sign = 1;
                v = ch_parse_expr(c, &term);
            }
            ch_expr_add(c, &op->expr, &v, sign);
        }
        p = e;
        while (p < close && isspace((u8)*p))
            p++;
    }
    cur->p = close + 1;
    if (op->index == 4) {
        if (op->scale != 1 || op->base == 4)
            ch_error(c, "rsp cannot be an index register");
        u32 t = op->base;
        op->base = 4;
        op->index = t;
    }
    if (reg32 && reg64)
        ch_error(c, "mixed address register sizes");
    op->addr32 = reg32;
    op->rip = rel && op->base == CH_NO_REG && op->index == CH_NO_REG && op->segment < 5;
    op->mask = ch_mem_mask(op->size);
}

static void ch_parse_operand(ch_t *c, ch_cursor_t *cur, ch_operand_t *op) {
    memset(op, 0, sizeof(*op));
    for (;;) {
        u32 size = ch_size_keyword(cur);
        if (size)
            op->size = size;
        else if (ch_keyword(cur, "short"))
            op->is_short = 1;
        else if (!ch_keyword(cur, "near") && !ch_keyword(cur, "strict") && !ch_keyword(cur, "ptr"))
            break;
    }
    if (ch_accept(cur, '[')) {
        ch_parse_memory(c, cur, op);
    } else {
        ch_cursor_t save = *cur;
        const char *w;
        u32 n;
        ch_reg_t r;
        if (ch_word(cur, &w, &n) && ch_register(w, n, &r)) {
            op->kind = CH_OP_REG;
            op->mask = r.mask;
            op->num = r.num;
            op->size = r.size;
        } else {
            *cur = save;
            op->kind = CH_OP_IMM;
            op->expr = ch_parse_expr(c, cur);
            if (ch_keyword(cur, "wrt")) {
                const char *s;
                u32 sn;
                ch_word(cur, &s, &sn);
            }
        }
    }
    ch_skip(cur);
    if (cur->p != cur->end)
        ch_error(c, "unexpected text after operand");
}

#define CH_OPCODE_SLOTS 8192
#define CH_MNEMONIC_MAX 32

static u32 ch_opcode_slot(const char *name, u32 len) {
    static u16 slots[CH_OPCODE_SLOTS];
    static b8 ready = 0;
    if (!ready) {
        for (u32 i = 0; i < ST_array_len(x64Table); i++) {
            const char *n = x64Table[i].name;
            u32 at = ch_hash(n, (u32)strlen(n)) & (CH_OPCODE_SLOTS - 1);
            while (slots[at])
                at = (at + 1) & (CH_OPCODE_SLOTS - 1);
            slots[at] = (u16)(i + 1);
        }
        ready = 1;
    }
    u32 at = ch_hash(name, len) & (CH_OPCODE_SLOTS - 1);
    while (slots[at]) {
        const char *n = x64Table[slots[at] - 1].name;
        if (strlen(n) == len && memcmp(n, name, len) == 0)
            return slots[at];
        at = (at + 1) & (CH_OPCODE_SLOTS - 1);
    }
    return 0;
}

static i32 ch_opcode(const char *w, u32 n) {
    static const struct {
        const char *alias, *name;
    } aliases[] = {{"retn", "ret"},      {"cmovpo", "cmovnp"}, {"setc", "setb"},
                   {"setnc", "setae"},   {"cmovc", "cmovb"},   {"cmovnc", "cmovae"}};
    char lower[CH_MNEMONIC_MAX];
    if (n >= CH_MNEMONIC_MAX)
        return -1;
    for (u32 i = 0; i < n; i++)
        lower[i] = (char)tolower((u8)w[i]);
    u32 slot = ch_opcode_slot(lower, n);
    if (slot)
        return (i32)slot - 1;
    for (u32 i = 0; i < ST_array_len(aliases); i++)
        if (ch_is(w, n, aliases[i].alias))
            return ch_opcode(aliases[i].name, (u32)strlen(aliases[i].name));
    return -1;
}

static b8 ch_name_in(const char *name, const char *const *list, u32 count) {
    for (u32 i = 0; i < count; i++)
        if (strcmp(name, list[i]) == 0)
            return 1;
    return 0;
}

static const char *const ch_shift_names[] = {"rcl", "rcr", "rol", "ror", "sal", "sar", "shl", "shr"};
static const char *const ch_unsigned_imm_names[] = {"rcl", "rcr", "rol", "ror", "sal",  "sar",
                                                    "shl", "shr", "shld", "shrd", "bt", "btc",
                                                    "btr", "bts", "int", "in",   "out",  "enter"};

static b8 ch_in_range(i64 v, i64 lo, i64 hi) {
    return v >= lo && v <= hi;
}

static b8 ch_imm_fits(const char *name, const x64LookupActualIns *v, u32 j, const ch_operand_t *op) {
    u64 want = v->args[j];
    u64 dest = v->args[0];
    i64 value = op->expr.value;
    if (op->expr.count)
        return (want & (IMM8 | IMM16 | IMM32 | IMM64)) != 0;
    if (want & ONE)
        return value == 1;
    if (want & IMM8) {
        b8 raw = (j > 0 && (dest & (R8 | RH | AL | M8 | XMM | XMM_0 | YMM | MM))) ||
                 ch_name_in(name, ch_unsigned_imm_names, ST_array_len(ch_unsigned_imm_names));
        return ch_in_range(value, -128, raw ? 255 : 127);
    }
    if (want & IMM16) {
        b8 raw = (dest & (R16 | AX | M16)) || j == 0 || strcmp(name, "enter") == 0;
        return ch_in_range(value, -32768, raw ? 65535 : 32767);
    }
    if (want & IMM32) {
        b8 sx = (j > 0 && (dest & (R64 | RAX | M64))) || (j == 0 && strcmp(name, "push") == 0);
        return ch_in_range(value, INT32_MIN, sx ? INT32_MAX : (i64)UINT32_MAX);
    }
    return (want & IMM64) != 0;
}

static u32 ch_imm_size(u64 type) {
    if (type & IMM8)
        return 1;
    if (type & IMM16)
        return 2;
    if (type & IMM32)
        return 4;
    if (type & IMM64)
        return 8;
    return 0;
}

typedef struct {
    u8 bytes[32];
    u32 len;
    const x64LookupActualIns *variant;
} ch_encoded_t;

static void ch_push_immediate(ch_t *c, const ch_operand_t *op) {
    i64 value = op->expr.value;
    u8 code = 0x68;
    if (!op->expr.count && ch_in_range(value, -128, 127)) {
        u8 bytes[2] = {0x6A, (u8)value};
        ch_emit(c, bytes, 2);
        return;
    }
    if (!op->expr.count && !ch_in_range(value, INT32_MIN, INT32_MAX)) {
        ch_error(c, "push immediate does not fit in 32 bits");
        return;
    }
    ch_emit(c, &code, 1);
    if (op->expr.count) {
        ch_section_t *s = ch_cur(c);
        ch_fix_t fix = {0};
        fix.offset = ch_here(c);
        fix.size = 4;
        fix.end = fix.offset + 4;
        fix.kind = CH_FIX_ABS;
        fix.sign_extended = 1;
        fix.expr = op->expr;
        fix.line = c->line;
        fix.line_start = c->line_start;
        fix.line_len = c->line_len;
        ST_da_append_arena(c->arena, &s->fixes, fix);
        ch_emit_fill(c, 0, 4);
        return;
    }
    i32 wide = (i32)value;
    ch_emit(c, &wide, 4);
}

static void ch_instruction(ch_t *c, i32 opcode, ch_operand_t *ops, u32 count) {
    const x64LookupGeneralIns *general = &x64Table[opcode];
    const char *name = general->name;
    b8 is_shift = ch_name_in(name, ch_shift_names, ST_array_len(ch_shift_names));
    b8 has_rel = 0;
    for (u32 i = 0; i < general->numactualins; i++)
        if (general->ins[i].rel_oper &&
            (general->ins[i].args[general->ins[i].rel_oper - 1] & (REL8 | REL32)))
            has_rel = 1;

    if (strcmp(name, "push") == 0 && count == 1 && ops[0].kind == CH_OP_IMM) {
        ch_push_immediate(c, &ops[0]);
        return;
    }

    u32 gpr_size = 0;
    for (u32 j = 0; j < count; j++)
        if (ops[j].kind == CH_OP_REG && ops[j].size && !(is_shift && j == 1))
            gpr_size = ops[j].size;

    b8 unsized = 0;
    i32 rex_forbidden = 0, rex_needed = 0;
    for (u32 j = 0; j < count; j++) {
        ch_operand_t *op = &ops[j];
        if (op->kind == CH_OP_MEM && !op->size) {
            if (strcmp(name, "lea") == 0)
                continue;
            if (strcmp(name, "push") == 0 || strcmp(name, "pop") == 0 ||
                strcmp(name, "call") == 0 || strcmp(name, "jmp") == 0)
                op->mask = M64;
            else if (strcmp(name, "movsxd") == 0)
                op->mask = M32;
            else if (gpr_size && strcmp(name, "movzx") != 0 && strcmp(name, "movsx") != 0)
                op->mask = ch_mem_mask(gpr_size);
            else
                unsized = 1;
        }
        if (op->kind == CH_OP_REG) {
            if (op->mask & RH)
                rex_forbidden = 1;
            if (((op->mask & (R8 | R16 | R32 | R64 | XMM | YMM)) && op->num >= 8) ||
                ((op->mask & R8) && op->num >= 4) || (op->mask & R64))
                rex_needed = 1;
        }
        if (op->kind == CH_OP_MEM && ((op->base != CH_NO_REG && op->base >= 8) ||
                                      (op->index != CH_NO_REG && op->index >= 8)))
            rex_needed = 1;
    }
    if (rex_forbidden && rex_needed) {
        ch_error(c, "high byte registers cannot be used with a REX prefix");
        return;
    }

    b8 symbolic_imm = 0;
    for (u32 j = 0; j < count; j++)
        if (ops[j].kind == CH_OP_IMM && ops[j].expr.count && !has_rel)
            symbolic_imm = 1;

    ch_encoded_t best = {0};
    u32 best_rank = 0;
    u64 seen_mem = 0;
    for (u32 i = 0; i < general->numactualins; i++) {
        const x64LookupActualIns *v = &general->ins[i];
        if (v->arglen != count)
            continue;
        x64Ins ins = {0};
        ins.op = (x64Op)(opcode + 1);
        b8 ok = 1;
        u32 rank = 0;
        for (u32 j = 0; j < count && ok; j++) {
            const ch_operand_t *op = &ops[j];
            u64 want = v->args[j];
            x64Operand *out = &ins.params[j];
            if (op->kind == CH_OP_REG) {
                ok = (want & op->mask) != 0 ||
                     ((op->mask & RH) && (want & R8) && (want & M8));
                out->type = (x64OperandType)op->mask;
                out->value = op->num;
            } else if (op->kind == CH_OP_MEM) {
                ok = (want & op->mask) != 0;
                u64 value;
                if (op->rip) {
                    value = (u64)1 << 61;
                } else {
                    u32 disp = op->expr.count ? CH_WIDE_PLACEHOLDER : (u32)op->expr.value;
                    u32 scale = op->scale == 8 ? 3 : op->scale == 4 ? 2 : op->scale == 2 ? 1 : 0;
                    value = (u64)disp | (u64)op->base << 32 | (u64)op->index << 40 |
                            (u64)scale << 48;
                }
                value |= (u64)op->segment << 56;
                if (op->addr32)
                    value |= (u64)1 << 60;
                out->type = (x64OperandType)(want & op->mask);
                out->value = (i64)value;
            } else if (has_rel) {
                b8 short_only = 1;
                for (u32 k = 0; k < general->numactualins; k++)
                    if (general->ins[k].rel_oper && general->ins[k].args[j] == REL32)
                        short_only = 0;
                ok = want == ((op->is_short || short_only) ? REL8 : REL32);
                out->type = (x64OperandType)want;
                out->value = 0;
            } else {
                ok = (want & (ONE | IMM8 | IMM16 | IMM32 | IMM64)) &&
                     ch_imm_fits(name, v, j, op);
                out->type = (x64OperandType)want;
                out->value = op->expr.count ? 0 : op->expr.value;
                if (ok && op->expr.count) {
                    u32 size = ch_imm_size(want);
                    b8 wide_mov = strcmp(name, "mov") == 0 && (v->args[0] & (R64 | RAX));
                    rank = size == 8 && wide_mov ? 4 : size == 4 ? 3 : size == 2 ? 2 : size == 1;
                }
            }
        }
        if (!ok)
            continue;
        for (u32 j = 0; j < count; j++)
            if (ops[j].kind == CH_OP_MEM)
                seen_mem |= v->args[j] & ops[j].mask & X64_ALLMEMMASK;
        u8 bytes[32] = {0};
        u32 len = encode(&ins, (x64LookupActualIns *)v, bytes);
        if (cur_error.error) {
            ch_error(c, "%s", x64error(NULL));
            return;
        }
        if (!len)
            continue;
        b8 better = !best.variant || (symbolic_imm && rank > best_rank) ||
                    ((!symbolic_imm || rank == best_rank) && len < best.len);
        if (better) {
            memcpy(best.bytes, bytes, sizeof(bytes));
            best.len = len;
            best.variant = v;
            best_rank = rank;
        }
    }
    if (!best.variant) {
        ch_error(c, "invalid operands for '%s'", name);
        return;
    }
    if (unsized && (seen_mem & (seen_mem - 1))) {
        ch_error(c, "operation size not specified for '%s'", name);
        return;
    }

    u64 start = ch_here(c);
    u64 end = start + best.len;
    ch_emit(c, best.bytes, best.len);
    ch_section_t *s = ch_cur(c);
    const x64LookupActualIns *v = best.variant;
    u32 imm_size = v->imm_oper ? ch_imm_size(v->args[v->imm_oper - 1]) : v->is4_oper ? 1 : 0;

    for (u32 j = 0; j < count; j++) {
        ch_operand_t *op = &ops[j];
        ch_fix_t fix = {0};
        fix.line = c->line;
        fix.line_start = c->line_start;
        fix.line_len = c->line_len;
        fix.end = end;
        fix.expr = op->expr;
        if (op->kind == CH_OP_MEM && (op->rip || op->expr.count)) {
            if (op->rip && !op->expr.count) {
                i32 disp = (i32)op->expr.value;
                memcpy(s->data.data + end - imm_size - 4, &disp, 4);
                continue;
            }
            fix.offset = end - imm_size - 4;
            fix.size = 4;
            fix.sign_extended = 1;
            fix.kind = op->rip ? CH_FIX_PCREL : CH_FIX_ABS;
        } else if (op->kind == CH_OP_IMM && has_rel) {
            if (!op->expr.count) {
                ch_error(c, "branch target must be a label");
                return;
            }
            fix.size = v->args[j] == REL8 ? 1 : 4;
            fix.offset = end - fix.size;
            fix.kind = CH_FIX_BRANCH;
        } else if (op->kind == CH_OP_IMM && op->expr.count) {
            fix.size = ch_imm_size(v->args[j]);
            fix.offset = end - fix.size;
            fix.sign_extended = (v->args[0] & (R64 | RAX | M64)) != 0;
            fix.kind = CH_FIX_ABS;
        } else {
            continue;
        }
        ST_da_append_arena(c->arena, &s->fixes, fix);
    }
}

static void ch_data_value(ch_t *c, u32 size, ch_expr_t *v) {
    if (v->count) {
        ch_section_t *s = ch_cur(c);
        ch_fix_t fix = {0};
        fix.offset = ch_here(c);
        fix.size = size;
        fix.end = fix.offset + size;
        fix.kind = CH_FIX_ABS;
        fix.expr = *v;
        fix.line = c->line;
        fix.line_start = c->line_start;
        fix.line_len = c->line_len;
        ST_da_append_arena(c->arena, &s->fixes, fix);
        ch_emit_fill(c, 0, size);
        return;
    }
    u64 value = (u64)v->value;
    ch_emit(c, &value, size);
}

static b8 ch_float_literal(ch_cursor_t *cur, double *out) {
    ch_cursor_t probe = *cur;
    ch_skip(&probe);
    const char *s = probe.p;
    if (s < probe.end && (*s == '-' || *s == '+'))
        s++;
    if (s >= probe.end || !isdigit((u8)*s))
        return 0;
    while (s < probe.end && isdigit((u8)*s))
        s++;
    if (s >= probe.end || *s != '.')
        return 0;
    char tmp[64];
    size_t n = ST_MIN((size_t)(probe.end - probe.p), sizeof(tmp) - 1);
    memcpy(tmp, probe.p, n);
    tmp[n] = 0;
    char *stop;
    *out = strtod(tmp, &stop);
    cur->p = probe.p + (stop - tmp);
    return 1;
}

static void ch_string_data(ch_t *c, ch_cursor_t *cur, u32 size) {
    char quote = *cur->p++;
    u64 start = ch_here(c);
    while (cur->p < cur->end && *cur->p != quote) {
        u8 byte = (u8)*cur->p++;
        if (quote == '`' && byte == '\\' && cur->p < cur->end) {
            char e = *cur->p++;
            switch (e) {
            case 'n': byte = '\n'; break;
            case 't': byte = '\t'; break;
            case 'r': byte = '\r'; break;
            case '0': byte = 0; break;
            case 'x': {
                u32 v = 0;
                for (u32 i = 0; i < 2 && cur->p < cur->end && isxdigit((u8)*cur->p); i++)
                    v = v * 16 + (u32)ch_digit(*cur->p++);
                byte = (u8)v;
                break;
            }
            default: byte = (u8)e; break;
            }
        }
        ch_emit(c, &byte, 1);
    }
    if (!ch_accept(cur, quote))
        ch_error(c, "unterminated string");
    u64 written = ch_here(c) - start;
    if (written % size)
        ch_emit_fill(c, 0, size - written % size);
}

static void ch_data(ch_t *c, ch_cursor_t *cur, u32 size) {
    do {
        ch_skip(cur);
        if (cur->p >= cur->end)
            break;
        double f;
        if (*cur->p == '"' || *cur->p == '\'' || *cur->p == '`') {
            ch_string_data(c, cur, size);
        } else if ((size == 4 || size == 8) && ch_float_literal(cur, &f)) {
            float single = (float)f;
            ch_emit(c, size == 4 ? (void *)&single : (void *)&f, size);
        } else {
            ch_expr_t v = ch_parse_expr(c, cur);
            ch_data_value(c, size, &v);
        }
    } while (!c->failed && ch_accept(cur, ','));
    ch_skip(cur);
    if (cur->p != cur->end)
        ch_error(c, "unexpected text in data");
}

static u64 ch_constant(ch_t *c, ch_cursor_t *cur) {
    ch_expr_t v = ch_parse_expr(c, cur);
    if (v.count || v.value < 0 || v.value > (1ll << 31)) {
        ch_error(c, "expected a non negative constant");
        return 0;
    }
    return (u64)v.value;
}

static void ch_align(ch_t *c, ch_cursor_t *cur) {
    u64 align = ch_constant(c, cur);
    if (!align || (align & (align - 1))) {
        ch_error(c, "alignment must be a power of two");
        return;
    }
    ch_section_t *s = ch_cur(c);
    if (align > s->align)
        s->align = align;
    u8 fill = (s->flags & SHF_EXECINSTR) ? 0x90 : 0;
    if (ch_accept(cur, ',')) {
        ch_keyword(cur, "db");
        fill = (u8)ch_constant(c, cur);
    }
    ch_emit_fill(c, fill, (align - (ch_here(c) & (align - 1))) & (align - 1));
}

static void ch_section_directive(ch_t *c, ch_cursor_t *cur) {
    const char *w;
    u32 n;
    if (!ch_word(cur, &w, &n)) {
        ch_error(c, "expected a section name");
        return;
    }
    c->cur = ch_section(c, w, n);
    ch_section_t *s = ch_cur(c);
    while (ch_word(cur, &w, &n)) {
        if (ch_is(w, n, "progbits"))
            s->type = SHT_PROGBITS;
        else if (ch_is(w, n, "nobits"))
            s->type = SHT_NOBITS;
        else if (ch_is(w, n, "alloc"))
            s->flags |= SHF_ALLOC;
        else if (ch_is(w, n, "noalloc"))
            s->flags &= ~(u64)SHF_ALLOC;
        else if (ch_is(w, n, "exec"))
            s->flags |= SHF_EXECINSTR;
        else if (ch_is(w, n, "noexec"))
            s->flags &= ~(u64)SHF_EXECINSTR;
        else if (ch_is(w, n, "write"))
            s->flags |= SHF_WRITE;
        else if (ch_is(w, n, "nowrite"))
            s->flags &= ~(u64)SHF_WRITE;
        else if (ch_is(w, n, "align") && ch_accept(cur, '='))
            s->align = ch_constant(c, cur);
        else
            ch_error(c, "unknown section attribute '%.*s'", (int)n, w);
    }
}

static u32 ch_data_width(const char *w, u32 n, const char *prefix) {
    if (n != strlen(prefix) + 1)
        return 0;
    for (u32 i = 0; i + 1 < n; i++)
        if (tolower((u8)w[i]) != prefix[i])
            return 0;
    switch (tolower((u8)w[n - 1])) {
    case 'b': return 1;
    case 'w': return 2;
    case 'd': return 4;
    case 'q': return 8;
    default: return 0;
    }
}

static void ch_define(ch_t *c, ch_sym_t *s) {
    if (s->defined) {
        ch_error(c, "symbol '%s' is defined twice", s->name);
        return;
    }
    s->defined = 1;
    s->section = c->cur;
    s->value = ch_here(c);
}

static b8 ch_is_mnemonic(const char *w, u32 n) {
    static const char *const words[] = {"section", "segment", "global", "extern", "default",
                                        "bits",    "cpu",     "align",  "alignb", "times",
                                        "rep",     "repe",    "repz",   "repne",  "repnz",
                                        "lock",    "equ"};
    for (u32 i = 0; i < ST_array_len(words); i++)
        if (ch_is(w, n, words[i]))
            return 1;
    return ch_data_width(w, n, "d") || ch_data_width(w, n, "res") || ch_opcode(w, n) >= 0;
}

static void ch_statement(ch_t *c, ch_cursor_t cur) {
    const char *w;
    u32 n;
    ch_skip(&cur);
    if (cur.p >= cur.end || c->failed)
        return;
    if (!ch_word(&cur, &w, &n)) {
        ch_error(c, "expected a label or instruction");
        return;
    }

    b8 colon = ch_accept(&cur, ':');
    if (colon || !ch_is_mnemonic(w, n)) {
        ch_reg_t reg;
        if (ch_register(w, n, &reg)) {
            ch_error(c, "register name '%.*s' cannot be a label", (int)n, w);
            return;
        }
        if (!colon) {
            ch_cursor_t look = cur;
            const char *next;
            u32 next_len;
            ch_skip(&look);
            if (look.p < look.end &&
                (!ch_word(&look, &next, &next_len) || !ch_is_mnemonic(next, next_len))) {
                ch_error(c, "unknown instruction '%.*s'", (int)n, w);
                return;
            }
        }
        if (w[0] == '$' && n > 1) {
            w++;
            n--;
        }
        ch_sym_t *sym = ch_symbol(c, w, n);
        if (w[0] != '.') {
            c->scope = sym->name;
            c->scope_len = sym->len;
        }
        if (ch_keyword(&cur, "equ")) {
            if (sym->defined) {
                ch_error(c, "symbol '%s' is defined twice", sym->name);
                return;
            }
            sym->equ = ch_parse_expr(c, &cur);
            sym->is_equ = 1;
            sym->defined = 1;
            return;
        }
        ch_define(c, sym);
        ch_skip(&cur);
        if (cur.p < cur.end)
            ch_statement(c, cur);
        return;
    }

    if (ch_is(w, n, "section") || ch_is(w, n, "segment")) {
        ch_section_directive(c, &cur);
        return;
    }
    if (ch_is(w, n, "global") || ch_is(w, n, "extern")) {
        b8 global = ch_is(w, n, "global");
        do {
            if (!ch_word(&cur, &w, &n)) {
                ch_error(c, "expected a symbol name");
                return;
            }
            if (w[0] == '$' && n > 1) {
                w++;
                n--;
            }
            ch_sym_t *sym = ch_symbol(c, w, n);
            if (global)
                sym->global = 1;
            else
                sym->external = 1;
        } while (ch_accept(&cur, ','));
        return;
    }
    if (ch_is(w, n, "default")) {
        if (ch_keyword(&cur, "rel"))
            c->default_rel = 1;
        else if (ch_keyword(&cur, "abs"))
            c->default_rel = 0;
        return;
    }
    if (ch_is(w, n, "bits") || ch_is(w, n, "cpu"))
        return;
    if (ch_is(w, n, "align") || ch_is(w, n, "alignb")) {
        ch_align(c, &cur);
        return;
    }
    if (ch_is(w, n, "times")) {
        u64 times = ch_constant(c, &cur);
        for (u64 i = 0; i < times && !c->failed; i++)
            ch_statement(c, cur);
        return;
    }
    u32 width = ch_data_width(w, n, "d");
    if (width) {
        ch_data(c, &cur, width);
        return;
    }
    width = ch_data_width(w, n, "res");
    if (width) {
        u64 count = ch_constant(c, &cur);
        ch_emit_fill(c, 0, count * width);
        return;
    }
    u8 prefix = 0;
    if (ch_is(w, n, "rep") || ch_is(w, n, "repe") || ch_is(w, n, "repz"))
        prefix = 0xF3;
    else if (ch_is(w, n, "repne") || ch_is(w, n, "repnz"))
        prefix = 0xF2;
    else if (ch_is(w, n, "lock"))
        prefix = 0xF0;
    if (prefix) {
        ch_emit(c, &prefix, 1);
        ch_statement(c, cur);
        return;
    }

    i32 opcode = ch_opcode(w, n);
    if (opcode < 0) {
        ch_error(c, "unknown instruction '%.*s'", (int)n, w);
        return;
    }
    ch_operand_t ops[CH_MAX_OPERANDS];
    u32 count = 0;
    ch_skip(&cur);
    while (cur.p < cur.end && !c->failed) {
        if (count == CH_MAX_OPERANDS) {
            ch_error(c, "too many operands");
            return;
        }
        const char *start = cur.p;
        char quote = 0;
        i32 depth = 0;
        while (cur.p < cur.end && (quote || depth || *cur.p != ',')) {
            char glyph = *cur.p++;
            if (quote)
                quote = glyph == quote ? 0 : quote;
            else if (glyph == '\'' || glyph == '"')
                quote = glyph;
            else if (glyph == '(' || glyph == '[')
                depth++;
            else if (glyph == ')' || glyph == ']')
                depth--;
        }
        ch_cursor_t one = {start, cur.p};
        ch_parse_operand(c, &one, &ops[count++]);
        if (cur.p < cur.end)
            cur.p++;
    }
    if (count == 2 && ops[1].kind == CH_OP_IMM && strcmp(x64Table[opcode].name, "imul") == 0) {
        ops[2] = ops[1];
        ops[1] = ops[0];
        count = 3;
    }
    if (!c->failed)
        ch_instruction(c, opcode, ops, count);
}

static void ch_parse(ch_t *c, const char *text, size_t len) {
    const char *p = text, *end = text + len;
    while (p < end && !c->failed) {
        const char *eol = memchr(p, '\n', (size_t)(end - p));
        if (!eol)
            eol = end;
        const char *stop = p;
        char quote = 0;
        while (stop < eol) {
            if (quote) {
                if (quote == '`' && *stop == '\\' && stop + 1 < eol)
                    stop++;
                else if (*stop == quote)
                    quote = 0;
            } else if (*stop == '"' || *stop == '\'' || *stop == '`') {
                quote = *stop;
            } else if (*stop == ';') {
                break;
            }
            stop++;
        }
        c->line++;
        c->line_start = p;
        c->line_len = (u32)(eol - p);
        ch_statement(c, (ch_cursor_t){p, stop});
        p = eol + 1;
    }
}

static void ch_flatten(ch_t *c, const ch_expr_t *e, i32 sign, ch_expr_t *out) {
    out->value = (i64)((u64)out->value + (sign > 0 ? (u64)e->value : 0ull - (u64)e->value));
    for (u32 i = 0; i < e->count && !c->failed; i++) {
        ch_sym_t *s = e->sym[i];
        i32 sg = e->sign[i] * sign;
        if (s->is_equ) {
            if (s->resolving) {
                ch_error(c, "circular definition of '%s'", s->name);
                return;
            }
            s->resolving = 1;
            ch_flatten(c, &s->equ, sg, out);
            s->resolving = 0;
            continue;
        }
        if (out->count == CH_MAX_TERMS) {
            ch_error(c, "expression has too many symbols");
            return;
        }
        out->sym[out->count] = s;
        out->sign[out->count] = sg;
        out->count++;
    }
}

static void ch_cancel(ch_expr_t *e) {
    for (u32 i = 0; i < e->count; i++) {
        if (!e->sym[i] || e->sign[i] < 0 || !e->sym[i]->defined)
            continue;
        for (u32 j = 0; j < e->count; j++) {
            if (!e->sym[j] || e->sign[j] > 0 || !e->sym[j]->defined ||
                e->sym[j]->section != e->sym[i]->section)
                continue;
            e->value += (i64)(e->sym[i]->value - e->sym[j]->value);
            e->sym[i] = e->sym[j] = NULL;
            break;
        }
    }
    u32 count = 0;
    for (u32 i = 0; i < e->count; i++) {
        if (!e->sym[i])
            continue;
        e->sym[count] = e->sym[i];
        e->sign[count] = e->sign[i];
        count++;
    }
    e->count = count;
}

static void ch_patch(ch_t *c, ch_section_t *s, const ch_fix_t *f, i64 value) {
    if (f->size < 8) {
        u32 bits = f->size * 8;
        i64 lo = -(1ll << (bits - 1));
        b8 is_signed = f->kind != CH_FIX_ABS || f->sign_extended;
        i64 hi = is_signed ? (1ll << (bits - 1)) - 1 : (1ll << bits) - 1;
        if (value < lo || value > hi) {
            ch_error(c, "value does not fit in %u bytes", f->size);
            return;
        }
    }
    memcpy(s->data.data + f->offset, &value, f->size);
}

static void ch_resolve(ch_t *c) {
    for (u32 sec = 0; sec < c->sections.count; sec++) {
        ch_section_t *s = c->sections.items[sec];
        for (u32 i = 0; i < s->fixes.count && !c->failed; i++) {
            ch_fix_t *f = &s->fixes.items[i];
            c->line = f->line;
            c->line_start = f->line_start;
            c->line_len = f->line_len;
            ch_expr_t e = {0};
            ch_flatten(c, &f->expr, 1, &e);
            ch_cancel(&e);
            if (c->failed)
                return;

            ch_sym_t *target = NULL, *minus = NULL;
            for (u32 k = 0; k < e.count; k++) {
                if (!e.sym[k]->defined && !e.sym[k]->external && !e.sym[k]->global) {
                    ch_error(c, "undefined symbol '%s'", e.sym[k]->name);
                    return;
                }
                if (e.sign[k] > 0 && !target)
                    target = e.sym[k];
                else if (e.sign[k] < 0 && !minus)
                    minus = e.sym[k];
                else {
                    ch_error(c, "expression cannot be relocated");
                    return;
                }
            }

            i64 addend = e.value;
            b8 pcrel = f->kind != CH_FIX_ABS;
            if (pcrel) {
                if (minus || !target) {
                    ch_error(c, "invalid relative target");
                    return;
                }
                if (target->defined && target->section == (i32)sec) {
                    ch_patch(c, s, f, (i64)target->value + addend - (i64)f->end);
                    continue;
                }
                addend -= (i64)(f->end - f->offset);
            } else if (minus) {
                if (!target || !minus->defined || minus->section != (i32)sec) {
                    ch_error(c, "expression cannot be relocated");
                    return;
                }
                addend += (i64)(f->offset - minus->value);
                pcrel = 1;
            } else if (!target) {
                ch_patch(c, s, f, addend);
                continue;
            }

            u32 type;
            if (f->size == 4)
                type = pcrel ? R_X86_64_PC32 : f->sign_extended ? R_X86_64_32S : R_X86_64_32;
            else if (f->size == 8)
                type = pcrel ? R_X86_64_PC64 : R_X86_64_64;
            else {
                ch_error(c, "a %u byte field cannot hold an address", f->size);
                return;
            }
            if (f->kind == CH_FIX_BRANCH && !target->defined)
                type = R_X86_64_PLT32;

            u32 index;
            if (target->defined && !target->global) {
                index = c->sections.items[target->section]->sym_index;
                addend += (i64)target->value;
            } else {
                target->used = 1;
                index = target->id | 0x80000000u;
            }
            memset(s->data.data + f->offset, 0, f->size);
            Elf64_Rela r = {f->offset, ELF64_R_INFO((u64)index, type), addend};
            ST_da_append_arena(c->arena, &s->relas, r);
        }
    }
}

static u32 ch_string(ch_t *c, ch_buf_t *tab, const char *s) {
    u32 at = (u32)tab->len;
    ch_buf_put(c, tab, s, strlen(s) + 1);
    return at;
}

typedef struct {
    Elf64_Shdr hdr;
    const void *data;
} ch_out_section_t;

static b8 ch_write(ch_t *c, FILE *out) {
    ch_buf_t strtab = {0}, shstrtab = {0}, symtab = {0};
    ch_string(c, &strtab, "");
    ch_string(c, &shstrtab, "");

    Elf64_Sym null_sym = {0};
    ch_buf_put(c, &symtab, &null_sym, sizeof(null_sym));
    u32 nsyms = 1;
    for (u32 i = 0; i < c->sections.count; i++) {
        ch_section_t *s = c->sections.items[i];
        s->shndx = i + 1;
        s->sym_index = nsyms++;
        Elf64_Sym sym = {0};
        sym.st_info = ELF64_ST_INFO(STB_LOCAL, STT_SECTION);
        sym.st_shndx = (Elf64_Half)s->shndx;
        ch_buf_put(c, &symtab, &sym, sizeof(sym));
    }

    ch_resolve(c);
    if (c->failed)
        return 0;

    u32 first_global = 0;
    for (u32 pass = 0; pass < 2; pass++) {
        if (pass == 1)
            first_global = nsyms;
        for (u32 i = 0; i < c->syms.count; i++) {
            ch_sym_t *s = c->syms.items[i];
            if (!s->len || s->is_equ)
                continue;
            b8 is_global = s->global || (!s->defined && s->external);
            if (is_global != (pass == 1) || (!s->defined && !s->used))
                continue;
            Elf64_Sym sym = {0};
            sym.st_name = ch_string(c, &strtab, s->name);
            sym.st_info = ELF64_ST_INFO(is_global ? STB_GLOBAL : STB_LOCAL, STT_NOTYPE);
            if (s->defined) {
                sym.st_shndx = (Elf64_Half)c->sections.items[s->section]->shndx;
                sym.st_value = s->value;
            }
            s->index = nsyms++;
            ch_buf_put(c, &symtab, &sym, sizeof(sym));
        }
    }

    u32 nrela = 0;
    for (u32 i = 0; i < c->sections.count; i++) {
        ch_section_t *s = c->sections.items[i];
        if (s->relas.count)
            nrela++;
        for (u32 k = 0; k < s->relas.count; k++) {
            u64 info = s->relas.items[k].r_info;
            u32 index = (u32)ELF64_R_SYM(info);
            if (index & 0x80000000u)
                s->relas.items[k].r_info = ELF64_R_INFO(
                    (u64)c->syms.items[index & 0x7FFFFFFFu]->index, ELF64_R_TYPE(info));
        }
    }

    u32 nsec = 1 + c->sections.count + 1 + nrela + 3;
    ch_out_section_t *secs = ST_arena_push_zeroed(c->arena, sizeof(*secs) * nsec);
    u32 at = 1;
    for (u32 i = 0; i < c->sections.count; i++) {
        ch_section_t *s = c->sections.items[i];
        ch_out_section_t *o = &secs[at++];
        o->hdr.sh_name = ch_string(c, &shstrtab, s->name);
        o->hdr.sh_type = s->type;
        o->hdr.sh_flags = s->flags;
        o->hdr.sh_addralign = s->align;
        o->hdr.sh_size = s->type == SHT_NOBITS ? s->size : s->data.len;
        o->data = s->data.data;
    }
    ch_out_section_t *note = &secs[at++];
    note->hdr.sh_name = ch_string(c, &shstrtab, ".note.GNU-stack");
    note->hdr.sh_type = SHT_PROGBITS;
    note->hdr.sh_addralign = 1;

    u32 symtab_index = at + nrela;
    for (u32 i = 0; i < c->sections.count; i++) {
        ch_section_t *s = c->sections.items[i];
        if (!s->relas.count)
            continue;
        size_t n = strlen(s->name);
        char *name = ST_arena_push(c->arena, n + 6);
        memcpy(name, ".rela", 5);
        memcpy(name + 5, s->name, n + 1);
        ch_out_section_t *o = &secs[at++];
        o->hdr.sh_name = ch_string(c, &shstrtab, name);
        o->hdr.sh_type = SHT_RELA;
        o->hdr.sh_flags = SHF_INFO_LINK;
        o->hdr.sh_link = symtab_index;
        o->hdr.sh_info = s->shndx;
        o->hdr.sh_addralign = 8;
        o->hdr.sh_entsize = sizeof(Elf64_Rela);
        o->hdr.sh_size = (u64)s->relas.count * sizeof(Elf64_Rela);
        o->data = s->relas.items;
    }

    ch_out_section_t *st = &secs[at++];
    st->hdr.sh_name = ch_string(c, &shstrtab, ".symtab");
    st->hdr.sh_type = SHT_SYMTAB;
    st->hdr.sh_link = symtab_index + 1;
    st->hdr.sh_info = first_global;
    st->hdr.sh_addralign = 8;
    st->hdr.sh_entsize = sizeof(Elf64_Sym);
    st->hdr.sh_size = symtab.len;
    st->data = symtab.data;

    ch_out_section_t *str = &secs[at++];
    str->hdr.sh_name = ch_string(c, &shstrtab, ".strtab");
    str->hdr.sh_type = SHT_STRTAB;
    str->hdr.sh_addralign = 1;
    str->hdr.sh_size = strtab.len;
    str->data = strtab.data;

    ch_out_section_t *shs = &secs[at++];
    shs->hdr.sh_name = ch_string(c, &shstrtab, ".shstrtab");
    shs->hdr.sh_type = SHT_STRTAB;
    shs->hdr.sh_addralign = 1;
    shs->hdr.sh_size = shstrtab.len;
    shs->data = shstrtab.data;

    u64 offset = sizeof(Elf64_Ehdr);
    for (u32 i = 1; i < nsec; i++) {
        u64 align = secs[i].hdr.sh_addralign ? secs[i].hdr.sh_addralign : 1;
        offset = (offset + align - 1) / align * align;
        secs[i].hdr.sh_offset = offset;
        if (secs[i].hdr.sh_type != SHT_NOBITS)
            offset += secs[i].hdr.sh_size;
    }
    u64 shoff = (offset + 7) & ~(u64)7;

    Elf64_Ehdr eh = {0};
    memcpy(eh.e_ident, ELFMAG, SELFMAG);
    eh.e_ident[EI_CLASS] = ELFCLASS64;
    eh.e_ident[EI_DATA] = ELFDATA2LSB;
    eh.e_ident[EI_VERSION] = EV_CURRENT;
    eh.e_type = ET_REL;
    eh.e_machine = EM_X86_64;
    eh.e_version = EV_CURRENT;
    eh.e_shoff = shoff;
    eh.e_ehsize = sizeof(Elf64_Ehdr);
    eh.e_shentsize = sizeof(Elf64_Shdr);
    eh.e_shnum = (Elf64_Half)nsec;
    eh.e_shstrndx = (Elf64_Half)(nsec - 1);

    u8 zeros[64] = {0};
    u64 pos = fwrite(&eh, 1, sizeof(eh), out);
    for (u32 i = 1; i < nsec; i++) {
        if (secs[i].hdr.sh_type == SHT_NOBITS || !secs[i].hdr.sh_size)
            continue;
        while (pos < secs[i].hdr.sh_offset && !ferror(out))
            pos += fwrite(zeros, 1, ST_MIN(sizeof(zeros), secs[i].hdr.sh_offset - pos), out);
        pos += fwrite(secs[i].data, 1, secs[i].hdr.sh_size, out);
    }
    while (pos < shoff && !ferror(out))
        pos += fwrite(zeros, 1, ST_MIN(sizeof(zeros), shoff - pos), out);
    for (u32 i = 0; i < nsec; i++)
        fwrite(&secs[i].hdr, 1, sizeof(secs[i].hdr), out);
    return fflush(out) == 0 && !ferror(out);
}

static b8 ch_assemble_file(FILE *in, FILE *out) {
    if (fflush(in) != 0 || fseek(in, 0, SEEK_END) != 0)
        return 0;
    long size = ftell(in);
    if (size < 0)
        return 0;
    rewind(in);

    ch_t c = {0};
    c.arena = ST_arena_alloc();
    char *text = ST_arena_push(c.arena, (u64)size + 1);
    b8 ok = fread(text, 1, (size_t)size, in) == (size_t)size;
    if (ok) {
        text[size] = 0;
        c.cur = ch_section(&c, ".text", 5);
        ch_parse(&c, text, (size_t)size);
        ok = !c.failed && ch_write(&c, out);
    }
    ST_arena_free(c.arena);
    return ok;
}

b8 ST_chasm_generate(FILE *out, ST_ir_module_t *m, ST_string_t src,
                     ST_string_t file, b8 emit_entry, b8 debug_info) {
    FILE *text = tmpfile();
    if (!text) {
        fprintf(stderr, "chasm: could not create a temporary file\n");
        return 0;
    }
    b8 ok = ST_nasm_generate(text, m, src, file, emit_entry, debug_info);
    if (ok) {
        ST_asan_write_runtime_asm(text);
        ok = ch_assemble_file(text, out);
    }
    fclose(text);
    return ok;
}

b8 ST_chasm_assemble(const char *asm_path, const char *obj_path) {
    FILE *in = fopen(asm_path, "rb");
    if (!in) {
        fprintf(stderr, "chasm: could not open '%s'\n", asm_path);
        return 0;
    }
    FILE *out = fopen(obj_path, "wb");
    if (!out) {
        fprintf(stderr, "chasm: could not open '%s' for writing\n", obj_path);
        fclose(in);
        return 0;
    }
    b8 ok = ch_assemble_file(in, out);
    fclose(in);
    if (fclose(out) != 0)
        ok = 0;
    if (!ok)
        remove(obj_path);
    return ok;
}

#endif
