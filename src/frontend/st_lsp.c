#ifndef _WIN32
#define _XOPEN_SOURCE 700
#endif

#include <stdarg.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#define ST_lsp_dup _dup
#define ST_lsp_dup2 _dup2
#define ST_lsp_fileno _fileno
#define ST_lsp_sys_read(fd, p, n) _read((fd), (p), (unsigned)(n))
#define ST_lsp_sys_write(fd, p, n) _write((fd), (p), (unsigned)(n))
#define ST_LSP_NULL_DEVICE "NUL"
#else
#include <poll.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#define ST_lsp_dup dup
#define ST_lsp_dup2 dup2
#define ST_lsp_fileno fileno
#define ST_lsp_sys_read(fd, p, n) read((fd), (p), (size_t)(n))
#define ST_lsp_sys_write(fd, p, n) write((fd), (p), (size_t)(n))
#define ST_LSP_NULL_DEVICE "/dev/null"
#endif

#include "../utils/platform/st_platform.h"
#include "../utils/st_diagnostic.h"
#include "../utils/st_ht.h"
#include "../utils/st_srcmap.h"
#include "../utils/st_types.h"
#include "st_load.h"
#include "st_lsp.h"
#include "st_module.h"
#include "st_parser.h"
#include "st_semantic.h"

#define ST_LSP_MAX_MESSAGE (64u << 20)
#define ST_LSP_TIMEOUT_SECONDS 10
#define ST_LSP_MAX_HOVER_LINES 40

typedef enum {
    ST_JSON_NULL,
    ST_JSON_BOOL,
    ST_JSON_NUMBER,
    ST_JSON_STRING,
    ST_JSON_ARRAY,
    ST_JSON_OBJECT,
} ST_json_kind_t;

typedef struct {
    ST_json_kind_t kind;
    ST_string_t key, str, raw;
    i64 num;
    u32 end;
} ST_json_node_t;

typedef struct {
    ST_json_node_t *items;
    u32 count, capacity;
} ST_json_t;

typedef struct {
    u32 *items;
    u32 count, capacity;
} ST_json_stack_t;

typedef enum {
    ST_JSON_WANT_VALUE,
    ST_JSON_WANT_KEY,
    ST_JSON_WANT_COLON,
    ST_JSON_WANT_NEXT,
} ST_json_state_t;

typedef struct {
    ST_arena_t *arena;
    ST_string_t path, uri, text;
    b8 open, dirty;
} ST_lsp_doc_t;

typedef struct {
    ST_lsp_doc_t **items;
    u32 count, capacity;
} ST_lsp_docs_t;

typedef struct {
    ST_arena_t *arena, *msg;
    ST_strings_t import_dirs;
    ST_lsp_docs_t docs;
    int out_fd;
    b8 running, shutdown;
    u8 in[65536];
    u32 in_pos, in_len;
} ST_lsp_t;

typedef struct {
    ST_json_t json;
    ST_string_t id;
} ST_lsp_msg_t;

typedef struct {
    ST_string_t path, src;
    ST_srcmap_t srcs;
    ST_program_t prog;
    ST_decls_t imports;
} ST_lsp_unit_t;

typedef struct {
    ST_lsp_doc_t *doc;
    ST_string_t id;
    u32 line, character;
} ST_lsp_query_t;

#define ST_LSP_MAX_CHAIN 16

typedef struct {
    ST_string_t name;
    b8 call;
    u32 index;
} ST_lsp_segment_t;

typedef struct {
    ST_string_t word, qual;
    ST_lsp_segment_t chain[ST_LSP_MAX_CHAIN];
    u32 n_chain, from, to;
    b8 dot;
    u32 line;
} ST_lsp_cursor_t;

typedef struct {
    ST_ty_t *ty;
    ST_tyexpr_t *te;
    ST_decl_t *decl;
} ST_lsp_type_t;

typedef enum {
    ST_LSP_PARSE,
    ST_LSP_CHECK,
    ST_LSP_TYPED,
} ST_lsp_mode_t;

typedef struct {
    ST_string_t name;
    ST_tyexpr_t *te;
    ST_expr_t *init;
    u32 line, col, ret;
    b8 found, element;
} ST_lsp_local_t;

typedef struct {
    ST_lsp_local_t *items;
    u32 count, capacity;
} ST_lsp_locals_t;

typedef struct {
    ST_arena_t *arena;
    ST_sb_t *out;
    ST_ht_t seen;
    u32 count, rank;
} ST_lsp_items_t;

typedef void (*ST_lsp_job_t)(ST_lsp_t *ls, void *ctx);
typedef void (*ST_lsp_handler_t)(ST_lsp_t *ls, ST_lsp_msg_t *msg);

static ST_string_t ST_lsp_lit(const char *s) {
    return ST_cstr_to_str((char *)s);
}

static ST_string_t ST_lsp_copy(ST_arena_t *a, ST_string_t s) {
    u8 *p = ST_arena_push(a, s.len + 1);
    if (s.len)
        memcpy(p, s.data, s.len);
    p[s.len] = 0;
    return (ST_string_t){.data = p, .len = s.len};
}

static void ST_lsp_put(ST_arena_t *a, ST_sb_t *sb, const void *data, u32 len) {
    const u8 *p = data;
    for (u32 i = 0; i < len; i++)
        ST_da_append_arena(a, sb, p[i]);
}

static void ST_lsp_puts(ST_arena_t *a, ST_sb_t *sb, const char *s) {
    ST_lsp_put(a, sb, s, (u32)strlen(s));
}

static void ST_lsp_fmt(ST_arena_t *a, ST_sb_t *sb, const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0)
        ST_lsp_put(a, sb, buf, ST_MIN((u32)n, (u32)sizeof(buf) - 1));
}

static void ST_lsp_str(ST_arena_t *a, ST_sb_t *sb, ST_string_t s) {
    ST_lsp_puts(a, sb, "\"");
    for (u32 i = 0; i < s.len; i++) {
        u8 c = s.data[i];
        if (c == '"' || c == '\\') {
            ST_da_append_arena(a, sb, (u8)'\\');
            ST_da_append_arena(a, sb, c);
        } else if (c == '\n') {
            ST_lsp_puts(a, sb, "\\n");
        } else if (c == '\t') {
            ST_lsp_puts(a, sb, "\\t");
        } else if (c < 0x20) {
            ST_lsp_fmt(a, sb, "\\u%04x", c);
        } else {
            ST_da_append_arena(a, sb, c);
        }
    }
    ST_lsp_puts(a, sb, "\"");
}

static void ST_lsp_write_all(int fd, const void *data, u32 len) {
    const u8 *p = data;
    while (len) {
        i64 n = (i64)ST_lsp_sys_write(fd, p, len);
        if (n <= 0)
            return;
        p += n;
        len -= (u32)n;
    }
}

static void ST_lsp_send(ST_lsp_t *ls, ST_sb_t *body) {
    char head[64];
    int n = snprintf(head, sizeof(head), "Content-Length: %u\r\n\r\n", body->count);
    ST_lsp_write_all(ls->out_fd, head, (u32)n);
    ST_lsp_write_all(ls->out_fd, body->items, body->count);
}

static void ST_lsp_reply(ST_lsp_t *ls, ST_string_t id, const char *result, u32 len) {
    ST_sb_t sb = {0};
    ST_lsp_puts(ls->msg, &sb, "{\"jsonrpc\":\"2.0\",\"id\":");
    ST_lsp_put(ls->msg, &sb, id.data, id.len);
    ST_lsp_puts(ls->msg, &sb, ",\"result\":");
    ST_lsp_put(ls->msg, &sb, result, len);
    ST_lsp_puts(ls->msg, &sb, "}");
    ST_lsp_send(ls, &sb);
}

static void ST_lsp_reply_cstr(ST_lsp_t *ls, ST_string_t id, const char *result) {
    ST_lsp_reply(ls, id, result, (u32)strlen(result));
}

static void ST_lsp_reply_error(ST_lsp_t *ls, ST_string_t id, int code, const char *message) {
    ST_sb_t sb = {0};
    ST_lsp_puts(ls->msg, &sb, "{\"jsonrpc\":\"2.0\",\"id\":");
    ST_lsp_put(ls->msg, &sb, id.data, id.len);
    ST_lsp_fmt(ls->msg, &sb, ",\"error\":{\"code\":%d,\"message\":", code);
    ST_lsp_str(ls->msg, &sb, ST_lsp_lit(message));
    ST_lsp_puts(ls->msg, &sb, "}}");
    ST_lsp_send(ls, &sb);
}

static int ST_json_hex(u8 c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

static b8 ST_json_u4(ST_string_t s, u32 at, u32 *out) {
    if (at + 4 > s.len)
        return 0;
    u32 v = 0;
    for (u32 i = 0; i < 4; i++) {
        int h = ST_json_hex(s.data[at + i]);
        if (h < 0)
            return 0;
        v = v * 16 + (u32)h;
    }
    *out = v;
    return 1;
}

static u32 ST_json_utf8(u8 *dst, u32 cp) {
    if (cp < 0x80) {
        dst[0] = (u8)cp;
        return 1;
    }
    if (cp < 0x800) {
        dst[0] = (u8)(0xC0 | (cp >> 6));
        dst[1] = (u8)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        dst[0] = (u8)(0xE0 | (cp >> 12));
        dst[1] = (u8)(0x80 | ((cp >> 6) & 0x3F));
        dst[2] = (u8)(0x80 | (cp & 0x3F));
        return 3;
    }
    dst[0] = (u8)(0xF0 | (cp >> 18));
    dst[1] = (u8)(0x80 | ((cp >> 12) & 0x3F));
    dst[2] = (u8)(0x80 | ((cp >> 6) & 0x3F));
    dst[3] = (u8)(0x80 | (cp & 0x3F));
    return 4;
}

static b8 ST_json_string(ST_arena_t *a, ST_string_t s, u32 *pos, ST_string_t *out) {
    u32 i = *pos + 1, end = i;
    while (end < s.len && s.data[end] != '"')
        end += s.data[end] == '\\' ? 2 : 1;
    if (end >= s.len)
        return 0;
    u8 *buf = ST_arena_push(a, end - i + 1);
    u32 n = 0;
    while (i < end) {
        u8 c = s.data[i++];
        if (c != '\\') {
            buf[n++] = c;
            continue;
        }
        c = s.data[i++];
        switch (c) {
        case 'n': buf[n++] = '\n'; break;
        case 't': buf[n++] = '\t'; break;
        case 'r': buf[n++] = '\r'; break;
        case 'b': buf[n++] = '\b'; break;
        case 'f': buf[n++] = '\f'; break;
        case 'u': {
            u32 cp = 0, lo = 0;
            if (!ST_json_u4(s, i, &cp))
                return 0;
            i += 4;
            if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < end && s.data[i] == '\\' &&
                s.data[i + 1] == 'u' && ST_json_u4(s, i + 2, &lo) && lo >= 0xDC00 && lo < 0xE000) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                i += 6;
            }
            n += ST_json_utf8(buf + n, cp);
        } break;
        default: buf[n++] = c; break;
        }
    }
    buf[n] = 0;
    *out = (ST_string_t){.data = buf, .len = n};
    *pos = end + 1;
    return 1;
}

static b8 ST_json_scan(ST_arena_t *a, ST_string_t s, ST_json_t *out) {
    ST_json_state_t state = ST_JSON_WANT_VALUE;
    ST_json_stack_t stack = {0};
    ST_string_t key = {0};
    u32 i = 0;
    while (i < s.len) {
        u8 c = s.data[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            i++;
            continue;
        }
        ST_json_node_t *top = stack.count ? &out->items[stack.items[stack.count - 1]] : NULL;
        if (top && ((c == '}' && top->kind == ST_JSON_OBJECT) ||
                    (c == ']' && top->kind == ST_JSON_ARRAY))) {
            top->end = out->count;
            stack.count -= 1;
            state = ST_JSON_WANT_NEXT;
            i++;
            continue;
        }
        switch (state) {
        case ST_JSON_WANT_KEY:
            if (c != '"' || !ST_json_string(a, s, &i, &key))
                return 0;
            state = ST_JSON_WANT_COLON;
            break;
        case ST_JSON_WANT_COLON:
            if (c != ':')
                return 0;
            state = ST_JSON_WANT_VALUE;
            i++;
            break;
        case ST_JSON_WANT_NEXT:
            if (c != ',' || !top)
                return 0;
            state = top->kind == ST_JSON_OBJECT ? ST_JSON_WANT_KEY : ST_JSON_WANT_VALUE;
            i++;
            break;
        case ST_JSON_WANT_VALUE: {
            ST_json_node_t node = {.key = key};
            u32 start = i;
            key = (ST_string_t){0};
            state = ST_JSON_WANT_NEXT;
            if (c == '{' || c == '[') {
                node.kind = c == '{' ? ST_JSON_OBJECT : ST_JSON_ARRAY;
                state = c == '{' ? ST_JSON_WANT_KEY : ST_JSON_WANT_VALUE;
                ST_da_append_arena(a, &stack, out->count);
                i++;
            } else if (c == '"') {
                node.kind = ST_JSON_STRING;
                if (!ST_json_string(a, s, &i, &node.str))
                    return 0;
            } else {
                while (i < s.len && !strchr(",}] \t\r\n", s.data[i]))
                    i++;
                if (i == start)
                    return 0;
                if (c == 't' || c == 'f') {
                    node.kind = ST_JSON_BOOL;
                    node.num = c == 't';
                } else if (c != 'n') {
                    node.kind = ST_JSON_NUMBER;
                    b8 neg = c == '-';
                    for (u32 k = start + (u32)neg; k < i && s.data[k] >= '0' && s.data[k] <= '9'; k++)
                        node.num = node.num * 10 + (s.data[k] - '0');
                    if (neg)
                        node.num = -node.num;
                }
            }
            node.raw = (ST_string_t){.data = s.data + start, .len = i - start};
            node.end = out->count + 1;
            ST_da_append_arena(a, out, node);
        } break;
        }
    }
    return out->count && !stack.count;
}

static ST_json_node_t *ST_json_child(ST_json_t *j, u32 parent, ST_string_t key) {
    ST_json_node_t *p = &j->items[parent];
    for (u32 i = parent + 1; i < p->end; i = j->items[i].end)
        if (ST_string_eq(j->items[i].key, key))
            return &j->items[i];
    return NULL;
}

static ST_json_node_t *ST_json_path(ST_json_t *j, const char *path) {
    u32 at = 0;
    ST_json_node_t *node = j->count ? &j->items[0] : NULL;
    while (node && *path) {
        u32 n = 0;
        while (path[n] && path[n] != '.')
            n++;
        node = ST_json_child(j, at, (ST_string_t){.data = (u8 *)path, .len = n});
        if (node)
            at = (u32)(node - j->items);
        path += n + (path[n] == '.');
    }
    return node;
}

static ST_string_t ST_json_get_str(ST_json_t *j, const char *path) {
    ST_json_node_t *n = ST_json_path(j, path);
    return n && n->kind == ST_JSON_STRING ? n->str : (ST_string_t){0};
}

static u32 ST_json_get_u32(ST_json_t *j, const char *path) {
    ST_json_node_t *n = ST_json_path(j, path);
    return n && n->kind == ST_JSON_NUMBER && n->num > 0 ? (u32)n->num : 0;
}

static ST_string_t ST_lsp_uri_to_path(ST_arena_t *a, ST_string_t uri) {
    u32 i = 0;
    if (uri.len >= 7 && memcmp(uri.data, "file://", 7) == 0)
        i = 7;
    u8 *buf = ST_arena_push(a, uri.len + 1);
    u32 n = 0;
    while (i < uri.len) {
        if (uri.data[i] == '%' && i + 2 < uri.len && ST_json_hex(uri.data[i + 1]) >= 0 &&
            ST_json_hex(uri.data[i + 2]) >= 0) {
            buf[n++] = (u8)(ST_json_hex(uri.data[i + 1]) * 16 + ST_json_hex(uri.data[i + 2]));
            i += 3;
        } else {
            buf[n++] = uri.data[i++];
        }
    }
    buf[n] = 0;
    char *p = (char *)buf;
#ifdef _WIN32
    if (n > 2 && p[0] == '/' && p[2] == ':')
        p++;
#endif
    ST_string_t abs = ST_abs_path(a, p);
    return ST_lsp_copy(a, abs);
}

static void ST_lsp_uri(ST_arena_t *a, ST_sb_t *sb, ST_string_t path) {
    ST_sb_t uri = {0};
    ST_lsp_puts(a, &uri, "file://");
    if (path.len && path.data[0] != '/')
        ST_lsp_puts(a, &uri, "/");
    for (u32 i = 0; i < path.len; i++) {
        u8 c = path.data[i] == '\\' ? '/' : path.data[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            strchr("/-._~:", c))
            ST_da_append_arena(a, &uri, c);
        else
            ST_lsp_fmt(a, &uri, "%%%02X", c);
    }
    ST_lsp_str(a, sb, (ST_string_t){.data = uri.items, .len = uri.count});
}

static b8 ST_lsp_ident_char(u8 c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

static ST_string_t ST_lsp_line(ST_string_t src, u32 line) {
    u32 i = 0;
    for (u32 cur = 0; cur < line && i < src.len; i++)
        if (src.data[i] == '\n')
            cur++;
    u32 end = i;
    while (end < src.len && src.data[end] != '\n')
        end++;
    return (ST_string_t){.data = src.data + i, .len = end - i};
}

static u32 ST_lsp_utf16(ST_string_t line, u32 byte) {
    u32 units = 0;
    for (u32 i = 0; i < byte && i < line.len; i++) {
        u8 c = line.data[i];
        if ((c & 0xC0) != 0x80)
            units += c >= 0xF0 ? 2 : 1;
    }
    return units;
}

static u32 ST_lsp_byte(ST_string_t line, u32 units) {
    u32 i = 0;
    for (u32 u = 0; i < line.len && u < units;) {
        u += line.data[i] >= 0xF0 ? 2 : 1;
        i++;
        while (i < line.len && (line.data[i] & 0xC0) == 0x80)
            i++;
    }
    return i;
}

static void ST_lsp_range(ST_arena_t *a, ST_sb_t *sb, ST_string_t src, u32 line, u32 byte, u32 len) {
    ST_string_t text = ST_lsp_line(src, line);
    ST_lsp_fmt(a, sb,
               "{\"start\":{\"line\":%u,\"character\":%u},\"end\":{\"line\":%u,\"character\":%u}}",
               line, ST_lsp_utf16(text, byte), line, ST_lsp_utf16(text, byte + len));
}

static ST_lsp_doc_t *ST_lsp_find_doc(ST_lsp_t *ls, ST_string_t uri) {
    for (u32 i = 0; i < ls->docs.count; i++)
        if (ls->docs.items[i]->open && ST_string_eq(ls->docs.items[i]->uri, uri))
            return ls->docs.items[i];
    return NULL;
}

static void ST_lsp_store_doc(ST_lsp_t *ls, ST_string_t uri, ST_string_t text) {
    ST_lsp_doc_t *doc = ST_lsp_find_doc(ls, uri);
    for (u32 i = 0; !doc && i < ls->docs.count; i++)
        if (!ls->docs.items[i]->open)
            doc = ls->docs.items[i];
    if (!doc) {
        doc = ST_arena_push_zeroed(ls->arena, sizeof(*doc));
        doc->arena = ST_arena_alloc();
        ST_da_append_arena(ls->arena, &ls->docs, doc);
    }
    ST_arena_reset(doc->arena);
    doc->uri = ST_lsp_copy(doc->arena, uri);
    doc->path = ST_lsp_uri_to_path(doc->arena, uri);
    doc->text = ST_lsp_copy(doc->arena, text);
    doc->open = 1;
    doc->dirty = 1;
}

static void ST_lsp_overlays(ST_lsp_t *ls, ST_lsp_doc_t *main_doc, ST_string_t main_text) {
    ST_overlays_t *ov = ST_arena_push_zeroed(ls->msg, sizeof(*ov));
    for (u32 i = 0; i < ls->docs.count; i++) {
        ST_lsp_doc_t *d = ls->docs.items[i];
        if (!d->open)
            continue;
        ST_overlay_t o = {.path = d->path, .text = d == main_doc ? main_text : d->text};
        ST_da_append_arena(ls->msg, ov, o);
    }
    ST_set_overlays(ov);
}

static b8 ST_lsp_loads(ST_arena_t *a, ST_string_t file, ST_string_t src, ST_string_t target) {
    u32 dir = file.len;
    while (dir && file.data[dir - 1] != '/' && file.data[dir - 1] != '\\')
        dir -= 1;
    for (u32 i = 0; i + 5 < src.len; i++) {
        if (src.data[i] == '/' && src.data[i + 1] == '/') {
            while (i < src.len && src.data[i] != '\n')
                i++;
            continue;
        }
        if (memcmp(src.data + i, "#load", 5) != 0)
            continue;
        u32 at = i + 5;
        while (at < src.len && (src.data[at] == ' ' || src.data[at] == '\t'))
            at++;
        if (at >= src.len || src.data[at] != '"')
            continue;
        u32 end = ++at;
        while (end < src.len && src.data[end] != '"' && src.data[end] != '\n')
            end++;
        ST_sb_t path = {0};
        ST_lsp_put(a, &path, file.data, dir);
        ST_lsp_put(a, &path, src.data + at, end - at);
        ST_da_append_arena(a, &path, (u8)0);
        if (ST_string_eq(ST_abs_path(a, (char *)path.items), target))
            return 1;
    }
    return 0;
}

static ST_string_t ST_lsp_loader(ST_arena_t *a, ST_string_t target) {
    u32 len = target.len;
    for (u32 up = 0; up < 3; up++) {
        while (len && target.data[len - 1] != '/' && target.data[len - 1] != '\\')
            len -= 1;
        if (len < 2)
            break;
        len -= 1;
        ST_sb_t pattern = {0};
        ST_lsp_put(a, &pattern, target.data, len);
        ST_lsp_put(a, &pattern, "/*.st", 6);
        ST_glob_t g = {0};
        if (!ST_glob((char *)pattern.items, &g))
            continue;
        ST_string_t found = {0};
        for (u32 i = 0; !found.len && i < g.gl_pathc; i++) {
            ST_string_t file = ST_lsp_copy(a, ST_abs_path(a, g.gl_pathv[i]));
            ST_string_t src;
            if (!ST_string_eq(file, target) && ST_read_entire_file(a, &src, (char *)file.data) &&
                ST_lsp_loads(a, file, src, target))
                found = file;
        }
        ST_glob_free(&g);
        if (found.len)
            return found;
    }
    return (ST_string_t){0};
}

static ST_string_t ST_lsp_root(ST_arena_t *a, ST_string_t path) {
    for (u32 depth = 0; depth < 8; depth++) {
        ST_string_t loader = ST_lsp_loader(a, path);
        if (!loader.len)
            break;
        path = loader;
    }
    return path;
}

static b8 ST_lsp_analyze(ST_lsp_t *ls, ST_lsp_doc_t *doc, ST_string_t text, ST_lsp_mode_t mode,
                         ST_lsp_unit_t *u) {
    ST_arena_t *a = ls->msg;
    *u = (ST_lsp_unit_t){.path = doc->path, .src = text};
    ST_lsp_overlays(ls, doc, text);
    ST_srcmap_init(a, &u->srcs);

    ST_string_t root = ST_lsp_root(a, doc->path);
    ST_tokens_t tokens;
    if (!ST_load_file(a, root, &u->srcs, &tokens))
        return 0;
    ST_string_t src = ST_srcmap_get(&u->srcs, root);
    b8 parsed = ST_parse(a, tokens, src, root, &u->srcs, &u->prog);
    if (mode == ST_LSP_CHECK && !parsed)
        return 0;

    for (u32 i = 0; i < u->prog.decls.count; i++) {
        ST_decl_t *d = u->prog.decls.items[i];
        if (d && d->kind == ST_DE_IMPORT)
            ST_da_append_arena(a, &u->imports, d);
    }

    ST_diag_t diag = {.src = src, .file = root, .max_errors = ST_SEMA_MAX_ERRORS};
    b8 modules = ST_modules_process(a, &u->prog, root, &u->srcs, &diag, &ls->import_dirs);
    if (mode == ST_LSP_PARSE)
        return 1;
    if (mode == ST_LSP_CHECK && !modules)
        return 0;

    ST_sema_t *sema = ST_arena_push_zeroed(a, sizeof(*sema));
    ST_sema_opts_t opts = {.no_entry = 1};
    return ST_sema_run_ex(a, &u->prog, src, root, &u->srcs, sema, &opts);
}

static b8 ST_lsp_isolated(ST_lsp_t *ls, ST_lsp_job_t job, void *ctx, FILE *capture) {
    fflush(stderr);
#ifdef _WIN32
    int saved = ST_lsp_dup(2);
    if (capture)
        ST_lsp_dup2(ST_lsp_fileno(capture), 2);
    job(ls, ctx);
    fflush(stderr);
    ST_lsp_dup2(saved, 2);
    _close(saved);
    return 1;
#else
    pid_t pid = fork();
    if (pid < 0)
        return 0;
    if (pid == 0) {
        if (capture)
            ST_lsp_dup2(ST_lsp_fileno(capture), 2);
        alarm(ST_LSP_TIMEOUT_SECONDS);
        job(ls, ctx);
        fflush(stderr);
        _exit(0);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) != pid)
        return 0;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
#endif
}

static void ST_lsp_check_job(ST_lsp_t *ls, void *ctx) {
    ST_lsp_doc_t *doc = ctx;
    ST_lsp_unit_t unit;
    ST_lsp_analyze(ls, doc, doc->text, ST_LSP_CHECK, &unit);
}

static ST_string_t ST_lsp_strip_ansi(ST_arena_t *a, FILE *f) {
    fflush(f);
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size <= 0)
        return (ST_string_t){0};
    u8 *buf = ST_arena_push(a, (u64)size);
    u32 len = (u32)fread(buf, 1, (size_t)size, f), n = 0;
    for (u32 i = 0; i < len; i++) {
        if (buf[i] == 0x1b) {
            while (i < len && buf[i] != 'm')
                i++;
            continue;
        }
        if (buf[i] != '\r')
            buf[n++] = buf[i];
    }
    return (ST_string_t){.data = buf, .len = n};
}

static b8 ST_lsp_number(ST_string_t s, u32 *at, u32 *out) {
    u32 i = *at, v = 0;
    while (i < s.len && s.data[i] >= '0' && s.data[i] <= '9')
        v = v * 10 + (s.data[i++] - '0');
    if (i == *at || i >= s.len || s.data[i] != ':')
        return 0;
    *at = i + 1;
    *out = v;
    return 1;
}

typedef struct {
    ST_string_t file, message;
    u32 line, col;
    b8 note;
} ST_lsp_diag_line_t;

static b8 ST_lsp_parse_diag(ST_string_t s, ST_lsp_diag_line_t *out) {
    if (s.len < 3 || (s.data[0] != '/' && s.data[1] != ':'))
        return 0;
    for (u32 i = 2; i < s.len; i++) {
        if (s.data[i] != ':')
            continue;
        u32 at = i + 1;
        if (!ST_lsp_number(s, &at, &out->line) || !ST_lsp_number(s, &at, &out->col))
            continue;
        if (at >= s.len || s.data[at] != ' ')
            return 0;
        at++;
        out->note = s.len - at >= 6 && memcmp(s.data + at, "note: ", 6) == 0;
        if (out->note)
            at += 6;
        else if (s.len - at >= 7 && memcmp(s.data + at, "error: ", 7) == 0)
            at += 7;
        else
            return 0;
        out->file = (ST_string_t){.data = s.data, .len = i};
        out->message = (ST_string_t){.data = s.data + at, .len = s.len - at};
        return 1;
    }
    return 0;
}

static void ST_lsp_emit_diag(ST_arena_t *a, ST_sb_t *sb, ST_lsp_doc_t *doc,
                             ST_lsp_diag_line_t *d, ST_sb_t *notes, u32 *count) {
    ST_sb_t message = {0};
    u32 line = 0, byte = 0, len = 1;
    if (ST_string_eq(d->file, doc->path)) {
        line = d->line ? d->line - 1 : 0;
        byte = d->col ? d->col - 1 : 0;
        ST_string_t text = ST_lsp_line(doc->text, line);
        while (byte + len < text.len && ST_lsp_ident_char(text.data[byte + len]) &&
               ST_lsp_ident_char(text.data[byte]))
            len++;
    } else if (d->file.len) {
        ST_lsp_put(a, &message, "in ", 3);
        ST_lsp_put(a, &message, d->file.data, d->file.len);
        ST_lsp_fmt(a, &message, ":%u:%u: ", d->line, d->col);
    }
    ST_lsp_put(a, &message, d->message.data, d->message.len);
    ST_lsp_put(a, &message, notes->items, notes->count);

    if ((*count)++)
        ST_lsp_puts(a, sb, ",");
    ST_lsp_puts(a, sb, "{\"range\":");
    ST_lsp_range(a, sb, doc->text, line, byte, len);
    ST_lsp_puts(a, sb, ",\"severity\":1,\"source\":\"storthc\",\"message\":");
    ST_lsp_str(a, sb, (ST_string_t){.data = message.items, .len = message.count});
    ST_lsp_puts(a, sb, "}");
}

static void ST_lsp_publish(ST_lsp_t *ls, ST_lsp_doc_t *doc, ST_string_t log, b8 crashed) {
    ST_arena_t *a = ls->msg;
    ST_sb_t sb = {0}, notes = {0};
    ST_lsp_diag_line_t pending = {0};
    b8 has_pending = 0;
    u32 count = 0;
    ST_string_t last = {0};

    ST_lsp_puts(a, &sb,
                "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":{\"uri\":");
    ST_lsp_str(a, &sb, doc->uri);
    ST_lsp_puts(a, &sb, ",\"diagnostics\":[");

    u32 start = 0;
    for (u32 i = 0; i <= log.len; i++) {
        if (i < log.len && log.data[i] != '\n')
            continue;
        ST_string_t line = {.data = log.data + start, .len = i - start};
        start = i + 1;
        if (line.len)
            last = line;
        ST_lsp_diag_line_t d;
        if (!ST_lsp_parse_diag(line, &d))
            continue;
        if (d.note) {
            ST_lsp_puts(a, &notes, "\nnote (");
            ST_lsp_put(a, &notes, d.file.data, d.file.len);
            ST_lsp_fmt(a, &notes, ":%u): ", d.line);
            ST_lsp_put(a, &notes, d.message.data, d.message.len);
            continue;
        }
        if (has_pending)
            ST_lsp_emit_diag(a, &sb, doc, &pending, &notes, &count);
        notes = (ST_sb_t){0};
        pending = d;
        has_pending = 1;
    }
    if (has_pending)
        ST_lsp_emit_diag(a, &sb, doc, &pending, &notes, &count);

    if (crashed) {
        ST_sb_t message = {0}, none = {0};
        ST_lsp_puts(a, &message, "storthc crashed or timed out while analysing this file: ");
        ST_lsp_put(a, &message, last.data, last.len);
        ST_lsp_diag_line_t d = {.message = {.data = message.items, .len = message.count}};
        ST_lsp_emit_diag(a, &sb, doc, &d, &none, &count);
    }

    ST_lsp_puts(a, &sb, "]}}");
    ST_lsp_send(ls, &sb);
}

static FILE *ST_lsp_capture(void) {
#ifdef _WIN32
    char *name = _tempnam(NULL, "stlsp");
    if (!name)
        return NULL;
    FILE *f = fopen(name, "w+bTD");
    free(name);
    return f;
#else
    return tmpfile();
#endif
}

static void ST_lsp_check(ST_lsp_t *ls, ST_lsp_doc_t *doc) {
    doc->dirty = 0;
    FILE *capture = ST_lsp_capture();
    if (!capture)
        return;
    b8 ok = ST_lsp_isolated(ls, ST_lsp_check_job, doc, capture);
    ST_lsp_publish(ls, doc, ST_lsp_strip_ansi(ls->msg, capture), !ok);
    fclose(capture);
}

static ST_string_t ST_lsp_short_name(ST_decl_t *d) {
    ST_string_t n = d->display_name.len ? d->display_name : d->name;
    for (u32 i = n.len; i >= 3; i--)
        if (n.data[i - 3] == '_' && n.data[i - 2] == '_')
            return (ST_string_t){.data = n.data + i - 1, .len = n.len - i + 1};
    return n;
}

static b8 ST_lsp_generated(ST_string_t n) {
    if (!n.len)
        return 1;
    for (u32 i = 0; i < n.len; i++)
        if (!ST_lsp_ident_char(n.data[i]))
            return 1;
    return 0;
}

static b8 ST_lsp_member_of(ST_decl_t *d, ST_string_t owner, ST_string_t *member) {
    ST_string_t n = d->name;
    if (!owner.len || n.len <= owner.len + 2 || memcmp(n.data, owner.data, owner.len) != 0 ||
        n.data[owner.len] != '_' || n.data[owner.len + 1] != '_')
        return 0;
    *member = (ST_string_t){.data = n.data + owner.len + 2, .len = n.len - owner.len - 2};
    return 1;
}

static ST_decl_t *ST_lsp_find_decl(ST_lsp_unit_t *u, ST_string_t name) {
    ST_decl_t *fallback = NULL;
    for (u32 i = 0; i < u->prog.decls.count; i++) {
        ST_decl_t *d = u->prog.decls.items[i];
        if (!d || d->kind == ST_DE_IMPORT)
            continue;
        if (ST_string_eq(d->name, name))
            return d;
        if (!fallback && ST_string_eq(ST_lsp_short_name(d), name))
            fallback = d;
    }
    return fallback;
}

static ST_string_t ST_lsp_module_of(ST_lsp_unit_t *u, ST_string_t alias) {
    for (u32 i = 0; i < u->imports.count; i++)
        if (ST_string_eq(u->imports.items[i]->import_.alias, alias))
            return u->imports.items[i]->import_.module_name;
    return (ST_string_t){0};
}

static void ST_lsp_add_local(ST_arena_t *a, ST_lsp_locals_t *out, ST_string_t name, ST_tyexpr_t *te,
                             ST_expr_t *init, u32 line, u32 col) {
    ST_lsp_local_t l = {.name = name, .te = te, .init = init, .line = line, .col = col, .found = 1};
    if (name.len)
        ST_da_append_arena(a, out, l);
}

static void ST_lsp_last_local(ST_lsp_locals_t *out, ST_string_t name, u32 ret, b8 element) {
    if (!out->count || !ST_string_eq(out->items[out->count - 1].name, name))
        return;
    out->items[out->count - 1].ret = ret;
    out->items[out->count - 1].element = element;
}

static void ST_lsp_walk_stmt(ST_arena_t *a, ST_stmt_t *s, u32 line, ST_lsp_locals_t *out);

static void ST_lsp_walk(ST_arena_t *a, ST_stmts_t *body, u32 line, ST_lsp_locals_t *out) {
    for (u32 i = 0; i < body->count; i++)
        ST_lsp_walk_stmt(a, body->items[i], line, out);
}

static void ST_lsp_walk_stmt(ST_arena_t *a, ST_stmt_t *s, u32 line, ST_lsp_locals_t *out) {
    if (!s || s->line > line)
        return;
    switch (s->kind) {
    case ST_ST_DECL:
        ST_lsp_add_local(a, out, s->decl.name, s->decl.te, s->decl.init, s->line, s->col);
        break;
    case ST_ST_MULTI_BIND:
        if (s->multi.declare)
            for (u32 i = 0; i < s->multi.n_names; i++) {
                b8 one = s->multi.values.count == 1;
                ST_expr_t *value = one                       ? s->multi.values.items[0]
                                   : i < s->multi.values.count ? s->multi.values.items[i]
                                                               : NULL;
                ST_lsp_add_local(a, out, s->multi.names[i], NULL, value, s->line, s->col);
                ST_lsp_last_local(out, s->multi.names[i], one ? i : 0, 0);
            }
        break;
    case ST_ST_IF:
        ST_lsp_walk(a, &s->if_.then_body, line, out);
        ST_lsp_walk_stmt(a, s->if_.else_stmt, line, out);
        break;
    case ST_ST_SWITCH:
        for (u32 i = 0; i < s->switch_.cases.count; i++)
            ST_lsp_walk(a, &s->switch_.cases.items[i].body, line, out);
        break;
    case ST_ST_WHILE:
        ST_lsp_walk(a, &s->while_.body, line, out);
        break;
    case ST_ST_FOR_RANGE:
        ST_lsp_add_local(a, out, s->for_range.iter, s->for_range.iter_te, NULL, s->line, s->col);
        ST_lsp_walk(a, &s->for_range.body, line, out);
        break;
    case ST_ST_FOR_ARRAY:
        ST_lsp_add_local(a, out, s->for_array.iter, NULL, s->for_array.target, s->line, s->col);
        ST_lsp_last_local(out, s->for_array.iter, 0, 1);
        ST_lsp_add_local(a, out, s->for_array.spec_iter, NULL, NULL, s->line, s->col);
        ST_lsp_walk(a, &s->for_array.body, line, out);
        break;
    case ST_ST_BLOCK:
        ST_lsp_walk(a, &s->block, line, out);
        break;
    case ST_ST_DEFER:
        ST_lsp_walk_stmt(a, s->defer_stmt, line, out);
        break;
    default:
        break;
    }
}

static ST_decl_t *ST_lsp_locals(ST_arena_t *a, ST_lsp_unit_t *u, u32 line, ST_lsp_locals_t *out) {
    ST_decl_t *fn = NULL;
    for (u32 i = 0; i < u->prog.decls.count; i++) {
        ST_decl_t *d = u->prog.decls.items[i];
        if (d && d->kind == ST_DE_FN && d->line <= line && ST_string_eq(d->file, u->path) &&
            (!fn || d->line > fn->line))
            fn = d;
    }
    if (!fn)
        return NULL;
    for (u32 i = 0; i < fn->fn.sig.params.count; i++) {
        ST_param_t *p = &fn->fn.sig.params.items[i];
        ST_lsp_add_local(a, out, p->name, p->te, NULL, p->line, p->col);
    }
    ST_lsp_walk(a, &fn->fn.body, line, out);
    return fn;
}

static ST_lsp_local_t ST_lsp_find_local(ST_lsp_locals_t *locals, ST_string_t name) {
    for (u32 i = locals->count; i > 0; i--)
        if (ST_string_eq(locals->items[i - 1].name, name))
            return locals->items[i - 1];
    return (ST_lsp_local_t){0};
}

static ST_string_t ST_lsp_base_name(ST_string_t n) {
    u32 len = 0;
    while (len < n.len && ST_lsp_ident_char(n.data[len]))
        len++;
    n.len = len;
    return n;
}

static ST_lsp_type_t ST_lsp_from_te(ST_lsp_unit_t *u, ST_tyexpr_t *te, ST_decl_t *fn) {
    ST_lsp_type_t t = {.te = te};
    if (!te)
        return t;
    if (te->resolved) {
        t.ty = te->resolved;
        return t;
    }
    while (te->kind == ST_TE_PTR && te->inner)
        te = te->inner;
    ST_string_t name = te->name;
    if (fn && ST_string_eq_cstr(name, "Self"))
        for (u32 i = fn->name.len; i >= 3; i--)
            if (fn->name.data[i - 3] == '_' && fn->name.data[i - 2] == '_') {
                name = (ST_string_t){.data = fn->name.data, .len = i - 3};
                break;
            }
    if (name.len)
        t.decl = ST_lsp_find_decl(u, name);
    return t;
}

static ST_lsp_type_t ST_lsp_strip(ST_lsp_type_t t) {
    while (t.ty && t.ty->kind == ST_TY_PTR && t.ty->inner)
        t.ty = t.ty->inner;
    while (!t.ty && t.te && t.te->kind == ST_TE_PTR && t.te->inner)
        t.te = t.te->inner;
    if (t.ty)
        t.decl = t.ty->decl;
    return t;
}

static ST_lsp_type_t ST_lsp_element(ST_lsp_unit_t *u, ST_lsp_type_t t, ST_decl_t *fn) {
    t = ST_lsp_strip(t);
    if (t.ty && t.ty->inner)
        return (ST_lsp_type_t){.ty = t.ty->inner};
    if (!t.ty && t.te && t.te->inner)
        return ST_lsp_from_te(u, t.te->inner, fn);
    return (ST_lsp_type_t){0};
}

static ST_lsp_type_t ST_lsp_returns(ST_lsp_unit_t *u, ST_decl_t *d, u32 ret) {
    ST_fn_sig_t *sig = d && d->kind == ST_DE_FN          ? &d->fn.sig
                       : d && d->kind == ST_DE_EXTERN_FN ? &d->extern_fn.sig
                                                         : NULL;
    if (!sig || ret >= sig->rets.count)
        return (ST_lsp_type_t){0};
    return ST_lsp_from_te(u, sig->rets.items[ret], d);
}

static ST_lsp_type_t ST_lsp_local_type(ST_lsp_unit_t *u, ST_lsp_local_t *l, ST_decl_t *fn) {
    if (l->te)
        return ST_lsp_from_te(u, l->te, fn);
    ST_expr_t *init = l->init;
    if (!init)
        return (ST_lsp_type_t){0};
    if (init->kind == ST_EX_CALL && init->call.callee && init->call.callee->kind == ST_EX_IDENT) {
        ST_lsp_type_t t = ST_lsp_returns(u, ST_lsp_find_decl(u, init->call.callee->name), l->ret);
        if (l->element)
            return ST_lsp_element(u, t, fn);
        if (t.ty || t.decl || l->ret)
            return t;
    }
    ST_lsp_type_t t = {.ty = init->ty};
    if (!t.ty && init->kind == ST_EX_STRUCT_LIT)
        t.decl = ST_lsp_find_decl(u, init->struct_lit.type_name);
    return l->element ? ST_lsp_element(u, t, fn) : t;
}

static ST_decl_t *ST_lsp_member_decl(ST_lsp_unit_t *u, ST_string_t owner, ST_string_t name) {
    for (u32 i = 0; i < u->prog.decls.count; i++) {
        ST_decl_t *d = u->prog.decls.items[i];
        ST_string_t member;
        if (d && ST_lsp_member_of(d, owner, &member) && ST_string_eq(member, name))
            return d;
    }
    return NULL;
}

static ST_lsp_type_t ST_lsp_field(ST_lsp_unit_t *u, ST_lsp_type_t t, ST_string_t name) {
    t = ST_lsp_strip(t);
    for (u32 i = 0; t.ty && i < t.ty->fields.count; i++)
        if (ST_string_eq(t.ty->fields.items[i].name, name))
            return (ST_lsp_type_t){.ty = t.ty->fields.items[i].ty};
    if (t.decl && t.decl->kind == ST_DE_STRUCT)
        for (u32 i = 0; i < t.decl->struct_.fields.count; i++) {
            ST_field_spec_t *f = &t.decl->struct_.fields.items[i];
            if (ST_string_eq(f->name, name))
                return f->anon ? (ST_lsp_type_t){.decl = f->anon} : ST_lsp_from_te(u, f->te, NULL);
        }
    return (ST_lsp_type_t){0};
}

static ST_lsp_type_t ST_lsp_chain(ST_lsp_t *ls, ST_lsp_unit_t *u, ST_lsp_cursor_t *c,
                                  ST_string_t *prefix) {
    ST_lsp_type_t t = {0};
    *prefix = (ST_string_t){0};
    if (!c->n_chain)
        return t;
    ST_lsp_locals_t locals = {0};
    ST_decl_t *fn = ST_lsp_locals(ls->msg, u, c->line + 1, &locals);
    u32 at = 0;
    ST_lsp_segment_t *head = &c->chain[at];
    ST_string_t module = ST_lsp_module_of(u, head->name);
    ST_lsp_local_t local = ST_lsp_find_local(&locals, head->name);
    if (local.found) {
        t = ST_lsp_local_type(u, &local, fn);
    } else if (module.len) {
        if (c->n_chain == 1) {
            *prefix = module;
            return t;
        }
        head = &c->chain[++at];
        ST_decl_t *d = ST_lsp_member_decl(u, module, head->name);
        if (head->call)
            t = ST_lsp_returns(u, d, 0);
        else if (d && d->kind == ST_DE_GLOBAL)
            t = ST_lsp_from_te(u, d->global_.te, NULL);
        else
            t.decl = d;
    } else {
        ST_decl_t *d = ST_lsp_find_decl(u, head->name);
        if (head->call)
            t = ST_lsp_returns(u, d, 0);
        else if (d && d->kind == ST_DE_GLOBAL)
            t = ST_lsp_from_te(u, d->global_.te, NULL);
        else
            t.decl = d;
    }
    for (u32 i = 0; i < head->index; i++)
        t = ST_lsp_element(u, t, fn);

    for (at++; at < c->n_chain; at++) {
        ST_lsp_segment_t *seg = &c->chain[at];
        if (seg->call) {
            ST_lsp_type_t owner = ST_lsp_strip(t);
            ST_decl_t *m = owner.decl ? ST_lsp_member_decl(u, ST_lsp_base_name(owner.decl->name),
                                                           seg->name)
                                      : NULL;
            t = ST_lsp_returns(u, m ? m : ST_lsp_find_decl(u, seg->name), 0);
        } else {
            t = ST_lsp_field(u, t, seg->name);
        }
        for (u32 i = 0; i < seg->index; i++)
            t = ST_lsp_element(u, t, fn);
    }
    t = ST_lsp_strip(t);
    if (t.decl)
        *prefix = ST_lsp_base_name(t.decl->name);
    return t;
}

static ST_lsp_cursor_t ST_lsp_cursor_at(ST_string_t text, u32 line, u32 at) {
    ST_lsp_cursor_t c = {.line = line};
    ST_string_t l = ST_lsp_line(text, line);
    u32 start = at, end = at;
    while (start > 0 && ST_lsp_ident_char(l.data[start - 1]))
        start -= 1;
    while (end < l.len && ST_lsp_ident_char(l.data[end]))
        end++;
    c.word = (ST_string_t){.data = l.data + start, .len = end - start};
    c.from = start;
    c.to = end;
    ST_lsp_segment_t reversed[ST_LSP_MAX_CHAIN];
    u32 n = 0, i = start;
    while (i > 0 && l.data[i - 1] == '.' && n < ST_LSP_MAX_CHAIN) {
        c.dot = 1;
        i -= 1;
        ST_lsp_segment_t seg = {0};
        while (i > 0 && (l.data[i - 1] == ')' || l.data[i - 1] == ']')) {
            u8 close = l.data[i - 1], open = close == ')' ? '(' : '[';
            u32 depth = 0;
            while (i > 0) {
                i -= 1;
                if (l.data[i] == close)
                    depth++;
                else if (l.data[i] == open && !--depth)
                    break;
            }
            if (close == ')')
                seg.call = 1;
            else
                seg.index++;
        }
        u32 stop = i;
        while (i > 0 && ST_lsp_ident_char(l.data[i - 1]))
            i -= 1;
        if (i == stop)
            break;
        seg.name = (ST_string_t){.data = l.data + i, .len = stop - i};
        reversed[n++] = seg;
        c.from = i;
    }
    c.n_chain = n;
    for (u32 k = 0; k < n; k++)
        c.chain[k] = reversed[n - 1 - k];
    if (n)
        c.qual = c.chain[n - 1].name;
    return c;
}

static ST_lsp_cursor_t ST_lsp_cursor(ST_string_t text, u32 line, u32 character) {
    return ST_lsp_cursor_at(text, line, ST_lsp_byte(ST_lsp_line(text, line), character));
}

static void ST_lsp_location(ST_lsp_t *ls, ST_string_t id, ST_lsp_unit_t *u, ST_string_t file,
                            ST_string_t word, u32 line, u32 col) {
    ST_string_t src = ST_srcmap_get(&u->srcs, file);
    u32 row = line ? line - 1 : 0, byte = col ? col - 1 : 0;
    ST_string_t text = ST_lsp_line(src, row);
    for (u32 i = byte; word.len && i + word.len <= text.len; i++) {
        if (memcmp(text.data + i, word.data, word.len) == 0 &&
            (!i || !ST_lsp_ident_char(text.data[i - 1])) &&
            (i + word.len == text.len || !ST_lsp_ident_char(text.data[i + word.len]))) {
            byte = i;
            break;
        }
    }
    ST_sb_t sb = {0};
    ST_lsp_puts(ls->msg, &sb, "{\"uri\":");
    ST_lsp_uri(ls->msg, &sb, file);
    ST_lsp_puts(ls->msg, &sb, ",\"range\":");
    ST_lsp_range(ls->msg, &sb, src, row, byte, word.len);
    ST_lsp_puts(ls->msg, &sb, "}");
    ST_lsp_reply(ls, id, (char *)sb.items, sb.count);
}

static ST_string_t ST_lsp_snippet(ST_string_t src, ST_decl_t *d) {
    ST_string_t first = ST_lsp_line(src, d->line ? d->line - 1 : 0);
    b8 block = d->kind == ST_DE_STRUCT || d->kind == ST_DE_ENUM || d->kind == ST_DE_TAG_UNION ||
               d->kind == ST_DE_TRAIT;
    while (first.len && (first.data[0] == ' ' || first.data[0] == '\t'))
        ST_chop_left_n(&first, 1);
    u8 *end = src.data + src.len;
    u8 *p = first.data;
    u32 depth = 0, lines = 0;
    for (; p < end && lines < ST_LSP_MAX_HOVER_LINES; p++) {
        if (*p == '\n')
            lines++;
        if (block) {
            if (*p == '{')
                depth++;
            if (*p == '}' && depth && !--depth) {
                p++;
                break;
            }
        } else if (*p == '{' || *p == ';') {
            break;
        }
    }
    while (p > first.data && (p[-1] == ' ' || p[-1] == '\n' || p[-1] == '\r'))
        p--;
    return (ST_string_t){.data = first.data, .len = (u32)(p - first.data)};
}

static void ST_lsp_hover_reply(ST_lsp_t *ls, ST_string_t id, ST_string_t code) {
    ST_sb_t value = {0}, sb = {0};
    ST_lsp_puts(ls->msg, &value, "```storth\n");
    ST_lsp_put(ls->msg, &value, code.data, code.len);
    ST_lsp_puts(ls->msg, &value, "\n```");
    ST_lsp_puts(ls->msg, &sb, "{\"contents\":{\"kind\":\"markdown\",\"value\":");
    ST_lsp_str(ls->msg, &sb, (ST_string_t){.data = value.items, .len = value.count});
    ST_lsp_puts(ls->msg, &sb, "}}");
    ST_lsp_reply(ls, id, (char *)sb.items, sb.count);
}

static void ST_lsp_resolve(ST_lsp_t *ls, ST_lsp_query_t *q, b8 hover) {
    ST_lsp_unit_t u;
    ST_lsp_analyze(ls, q->doc, q->doc->text, ST_LSP_TYPED, &u);
    ST_lsp_cursor_t c = ST_lsp_cursor(q->doc->text, q->line, q->character);
    if (!c.word.len) {
        ST_lsp_reply_cstr(ls, q->id, "null");
        return;
    }

    ST_decl_t *found = NULL;
    if (c.dot && c.n_chain) {
        ST_string_t prefix;
        ST_lsp_type_t owner = ST_lsp_chain(ls, &u, &c, &prefix);
        found = ST_lsp_member_decl(&u, prefix, c.word);
        if (!found && owner.decl && owner.decl->kind == ST_DE_STRUCT) {
            for (u32 i = 0; i < owner.decl->struct_.fields.count; i++) {
                ST_field_spec_t *f = &owner.decl->struct_.fields.items[i];
                if (!ST_string_eq(f->name, c.word))
                    continue;
                ST_string_t src = ST_srcmap_get(&u.srcs, owner.decl->file);
                if (hover)
                    ST_lsp_hover_reply(ls, q->id, ST_lsp_line(src, f->line ? f->line - 1 : 0));
                else
                    ST_lsp_location(ls, q->id, &u, owner.decl->file, c.word, f->line, f->col);
                return;
            }
        }
    } else if (!c.dot) {
        ST_lsp_locals_t locals = {0};
        ST_decl_t *fn = ST_lsp_locals(ls->msg, &u, q->line + 1, &locals);
        ST_lsp_local_t local = ST_lsp_find_local(&locals, c.word);
        if (local.found) {
            if (!hover) {
                ST_lsp_location(ls, q->id, &u, u.path, c.word, local.line, local.col);
                return;
            }
            ST_lsp_type_t t = ST_lsp_local_type(&u, &local, fn);
            ST_decl_t *decl = ST_lsp_strip(t).decl;
            if (t.ty || decl) {
                ST_sb_t code = {0};
                ST_lsp_put(ls->msg, &code, c.word.data, c.word.len);
                ST_lsp_puts(ls->msg, &code, ": ");
                if (t.ty) {
                    ST_lsp_puts(ls->msg, &code, ST_ty_cstr(ls->msg, t.ty));
                } else {
                    ST_string_t name = ST_lsp_short_name(decl);
                    ST_lsp_put(ls->msg, &code, name.data, name.len);
                }
                ST_lsp_hover_reply(ls, q->id,
                                   (ST_string_t){.data = code.items, .len = code.count});
            } else {
                ST_lsp_hover_reply(ls, q->id,
                                   ST_lsp_line(u.src, local.line ? local.line - 1 : 0));
            }
            return;
        }
    }

    if (!found)
        found = ST_lsp_find_decl(&u, c.word);
    if (!found || !found->file.len) {
        ST_lsp_reply_cstr(ls, q->id, "null");
        return;
    }
    if (hover)
        ST_lsp_hover_reply(ls, q->id,
                           ST_lsp_snippet(ST_srcmap_get(&u.srcs, found->file), found));
    else
        ST_lsp_location(ls, q->id, &u, found->file, c.word, found->line, found->col);
}

static void ST_lsp_signature_job(ST_lsp_t *ls, void *ctx) {
    ST_lsp_query_t *q = ctx;
    ST_string_t line = ST_lsp_line(q->doc->text, q->line);
    u32 at = ST_lsp_byte(line, q->character), depth = 0, active = 0, open = 0;
    b8 found = 0;
    for (u32 i = at; i > 0 && !found; i--) {
        u8 ch = line.data[i - 1];
        if (ch == ')' || ch == ']' || ch == '}') {
            depth++;
        } else if ((ch == '(' || ch == '[' || ch == '{') && depth) {
            depth--;
        } else if (ch == '(') {
            open = i - 1;
            found = 1;
        } else if (ch == ',' && !depth) {
            active++;
        }
    }
    if (!found) {
        ST_lsp_reply_cstr(ls, q->id, "null");
        return;
    }

    ST_string_t text = ST_lsp_copy(ls->msg, q->doc->text);
    ST_string_t blank = ST_lsp_line(text, q->line);
    if (!memchr(blank.data, '{', blank.len) && !memchr(blank.data, '}', blank.len))
        memset(blank.data, ' ', blank.len);
    ST_lsp_unit_t u;
    ST_lsp_analyze(ls, q->doc, text, ST_LSP_TYPED, &u);

    ST_lsp_cursor_t c = ST_lsp_cursor_at(q->doc->text, q->line, open);
    ST_decl_t *fn = NULL;
    b8 method = 0;
    if (c.dot && c.n_chain) {
        ST_string_t prefix;
        ST_lsp_type_t owner = ST_lsp_chain(ls, &u, &c, &prefix);
        fn = ST_lsp_member_decl(&u, prefix, c.word);
        method = owner.decl && !ST_lsp_module_of(&u, c.qual).len;
    }
    if (!fn && c.word.len)
        fn = ST_lsp_find_decl(&u, c.word);
    if (!fn || (fn->kind != ST_DE_FN && fn->kind != ST_DE_EXTERN_FN)) {
        ST_lsp_reply_cstr(ls, q->id, "null");
        return;
    }

    ST_fn_sig_t *sig = fn->kind == ST_DE_FN ? &fn->fn.sig : &fn->extern_fn.sig;
    if (method && sig->params.count && ST_string_eq_cstr(sig->params.items[0].name, "self"))
        active++;
    ST_string_t label = ST_lsp_snippet(ST_srcmap_get(&u.srcs, fn->file), fn);
    ST_sb_t sb = {0};
    ST_lsp_puts(ls->msg, &sb, "{\"signatures\":[{\"label\":");
    ST_lsp_str(ls->msg, &sb, label);
    ST_lsp_puts(ls->msg, &sb, ",\"parameters\":[");
    u32 i = 0, count = 0, nest = 0;
    while (i < label.len && label.data[i] != '(')
        i++;
    for (u32 start = ++i; i < label.len; i++) {
        u8 ch = label.data[i];
        if (ch == '(' || ch == '[') {
            nest++;
        } else if ((ch == ')' || ch == ']') && nest) {
            nest--;
        } else if ((ch == ',' && !nest) || ch == ')') {
            while (start < i && (label.data[start] == ' ' || label.data[start] == '\n'))
                start++;
            if (start < i) {
                if (count++)
                    ST_lsp_puts(ls->msg, &sb, ",");
                ST_lsp_puts(ls->msg, &sb, "{\"label\":");
                ST_lsp_str(ls->msg, &sb,
                           (ST_string_t){.data = label.data + start, .len = i - start});
                ST_lsp_puts(ls->msg, &sb, "}");
            }
            start = i + 1;
            if (ch == ')')
                break;
        }
    }
    if (count && active >= count && (sig->is_variadic || sig->has_any_pack || sig->has_generic_pack))
        active = count - 1;
    ST_lsp_fmt(ls->msg, &sb, "]}],\"activeSignature\":0,\"activeParameter\":%u}", active);
    ST_lsp_reply(ls, q->id, (char *)sb.items, sb.count);
}

static void ST_lsp_hover_job(ST_lsp_t *ls, void *ctx) {
    ST_lsp_resolve(ls, ctx, 1);
}

static void ST_lsp_definition_job(ST_lsp_t *ls, void *ctx) {
    ST_lsp_resolve(ls, ctx, 0);
}

static void ST_lsp_item(ST_lsp_items_t *items, ST_string_t label, int kind) {
    if (ST_lsp_generated(label))
        return;
    ST_ht_generic_t key = {.tag = label.data, .size = label.len};
    if (ST_ht_get(&items->seen, key).tag)
        return;
    ST_ht_generic_t *stored = ST_arena_push(items->arena, sizeof(*stored));
    *stored = key;
    ST_ht_set(&items->seen, stored, (ST_ht_generic_t){.tag = (void *)1});
    if (items->count++)
        ST_lsp_puts(items->arena, items->out, ",");
    ST_lsp_puts(items->arena, items->out, "{\"label\":");
    ST_lsp_str(items->arena, items->out, label);
    ST_lsp_fmt(items->arena, items->out, ",\"kind\":%d,\"sortText\":\"%u", kind, items->rank);
    ST_lsp_put(items->arena, items->out, label.data, label.len);
    ST_lsp_puts(items->arena, items->out, "\"}");
}

static int ST_lsp_completion_kind(ST_decl_kind_t kind) {
    switch (kind) {
    case ST_DE_FN:
    case ST_DE_EXTERN_FN: return 3;
    case ST_DE_STRUCT:
    case ST_DE_TAG_UNION: return 22;
    case ST_DE_ENUM: return 13;
    case ST_DE_CONST: return 21;
    case ST_DE_TRAIT: return 8;
    case ST_DE_TYPE_ALIAS: return 7;
    default: return 6;
    }
}

static void ST_lsp_variants(ST_lsp_items_t *items, ST_decl_t *d) {
    ST_variant_specs_t *v = d->kind == ST_DE_ENUM        ? &d->enum_.variants
                            : d->kind == ST_DE_TAG_UNION ? &d->tag_union.variants
                                                         : NULL;
    for (u32 i = 0; v && i < v->count; i++)
        ST_lsp_item(items, v->items[i].name, 20);
}

static void ST_lsp_members(ST_lsp_t *ls, ST_lsp_unit_t *u, ST_lsp_cursor_t *c,
                           ST_lsp_items_t *items) {
    if (!c->n_chain) {
        for (u32 i = 0; i < u->prog.decls.count; i++)
            if (u->prog.decls.items[i])
                ST_lsp_variants(items, u->prog.decls.items[i]);
        return;
    }
    ST_string_t prefix;
    ST_lsp_type_t t = ST_lsp_chain(ls, u, c, &prefix);
    for (u32 i = 0; t.ty && i < t.ty->fields.count; i++)
        ST_lsp_item(items, t.ty->fields.items[i].name, 5);
    if ((t.ty && (t.ty->kind == ST_TY_STRING || t.ty->kind == ST_TY_ARRAY)) ||
        (!t.ty && t.te && t.te->kind == ST_TE_NAME && ST_string_eq_cstr(t.te->name, "string"))) {
        ST_lsp_item(items, ST_lsp_lit("len"), 5);
        ST_lsp_item(items, ST_lsp_lit("ptr"), 5);
    }
    if (t.decl) {
        ST_lsp_variants(items, t.decl);
        if (t.decl->kind == ST_DE_STRUCT)
            for (u32 i = 0; i < t.decl->struct_.fields.count; i++)
                ST_lsp_item(items, t.decl->struct_.fields.items[i].name, 5);
    }
    for (u32 i = 0; i < u->prog.decls.count; i++) {
        ST_decl_t *d = u->prog.decls.items[i];
        ST_string_t member;
        if (d && ST_lsp_member_of(d, prefix, &member))
            ST_lsp_item(items, member, ST_lsp_completion_kind(d->kind));
    }
}

static void ST_lsp_completion_job(ST_lsp_t *ls, void *ctx) {
    ST_lsp_query_t *q = ctx;
    ST_string_t text = ST_lsp_copy(ls->msg, q->doc->text);
    ST_string_t line = ST_lsp_line(text, q->line);
    ST_lsp_cursor_t c = ST_lsp_cursor(q->doc->text, q->line, q->character);

    if (!memchr(line.data, '{', line.len) && !memchr(line.data, '}', line.len)) {
        memset(line.data, ' ', line.len);
    } else if (c.to > c.from) {
        u32 head = (u32)(line.data - text.data) + c.from;
        u32 tail = (u32)(line.data - text.data) + c.to;
        ST_sb_t patched = {0};
        ST_lsp_put(ls->msg, &patched, text.data, head);
        ST_lsp_puts(ls->msg, &patched, "true");
        ST_lsp_put(ls->msg, &patched, text.data + tail, text.len - tail);
        text = (ST_string_t){.data = patched.items, .len = patched.count};
    }

    ST_lsp_unit_t u;
    ST_lsp_analyze(ls, q->doc, text, ST_LSP_TYPED, &u);
    ST_sb_t sb = {0};
    ST_lsp_items_t items = {.arena = ls->msg, .out = &sb};
    ST_ht_init(ls->msg, &items.seen, 256);
    ST_lsp_puts(ls->msg, &sb, "[");

    if (c.dot) {
        ST_lsp_members(ls, &u, &c, &items);
    } else {
        ST_lsp_locals_t locals = {0};
        ST_lsp_locals(ls->msg, &u, q->line + 1, &locals);
        for (u32 i = 0; i < locals.count; i++)
            ST_lsp_item(&items, locals.items[i].name, 6);
        for (u32 rank = 1; rank <= 3; rank += 2) {
            items.rank = rank;
            for (u32 i = 0; i < u.prog.decls.count; i++) {
                ST_decl_t *d = u.prog.decls.items[i];
                if (!d || d->kind == ST_DE_IMPORT || ST_string_eq(d->file, u.path) != (rank == 1))
                    continue;
                ST_string_t name = ST_lsp_short_name(d);
                if (rank == 1 || (name.len && name.data[0] != '_'))
                    ST_lsp_item(&items, name, ST_lsp_completion_kind(d->kind));
            }
        }
        items.rank = 2;
        for (u32 i = 0; i < u.imports.count; i++)
            ST_lsp_item(&items, u.imports.items[i]->import_.alias, 9);
        for (u32 i = 0; i < ST_KEYWORD_COUNT; i++)
            ST_lsp_item(&items, ST_lsp_lit(ST_keyword_names[i]), 14);
        for (u32 i = 0; i < ST_TYPE_COUNT; i++)
            ST_lsp_item(&items, ST_lsp_lit(ST_type_names[i]), 7);
    }

    ST_lsp_puts(ls->msg, &sb, "]");
    ST_lsp_reply(ls, q->id, (char *)sb.items, sb.count);
}

static int ST_lsp_symbol_kind(ST_decl_kind_t kind) {
    switch (kind) {
    case ST_DE_FN:
    case ST_DE_EXTERN_FN: return 12;
    case ST_DE_STRUCT: return 23;
    case ST_DE_ENUM:
    case ST_DE_TAG_UNION: return 10;
    case ST_DE_CONST: return 14;
    case ST_DE_TRAIT: return 11;
    case ST_DE_TYPE_ALIAS: return 5;
    default: return 13;
    }
}

static void ST_lsp_symbols_job(ST_lsp_t *ls, void *ctx) {
    ST_lsp_query_t *q = ctx;
    ST_lsp_unit_t u;
    ST_lsp_analyze(ls, q->doc, q->doc->text, ST_LSP_PARSE, &u);
    ST_sb_t sb = {0};
    u32 count = 0;
    ST_lsp_puts(ls->msg, &sb, "[");
    for (u32 i = 0; i < u.prog.decls.count; i++) {
        ST_decl_t *d = u.prog.decls.items[i];
        if (!d || d->kind == ST_DE_IMPORT || !ST_string_eq(d->file, u.path))
            continue;
        ST_string_t name = ST_lsp_short_name(d);
        if (ST_lsp_generated(name))
            continue;
        u32 row = d->line ? d->line - 1 : 0;
        u32 len = ST_lsp_line(q->doc->text, row).len;
        if (count++)
            ST_lsp_puts(ls->msg, &sb, ",");
        ST_lsp_puts(ls->msg, &sb, "{\"name\":");
        ST_lsp_str(ls->msg, &sb, name);
        ST_lsp_fmt(ls->msg, &sb, ",\"kind\":%d,\"range\":", ST_lsp_symbol_kind(d->kind));
        ST_lsp_range(ls->msg, &sb, q->doc->text, row, 0, len);
        ST_lsp_puts(ls->msg, &sb, ",\"selectionRange\":");
        ST_lsp_range(ls->msg, &sb, q->doc->text, row, 0, len);
        ST_lsp_puts(ls->msg, &sb, "}");
    }
    ST_lsp_puts(ls->msg, &sb, "]");
    ST_lsp_reply(ls, q->id, (char *)sb.items, sb.count);
}

static void ST_lsp_query(ST_lsp_t *ls, ST_lsp_msg_t *msg, ST_lsp_job_t job) {
    ST_lsp_query_t q = {
        .doc = ST_lsp_find_doc(ls, ST_json_get_str(&msg->json, "params.textDocument.uri")),
        .id = msg->id,
        .line = ST_json_get_u32(&msg->json, "params.position.line"),
        .character = ST_json_get_u32(&msg->json, "params.position.character"),
    };
    if (!q.doc) {
        ST_lsp_reply_cstr(ls, msg->id, "null");
        return;
    }
    FILE *capture = ST_lsp_capture();
    if (!ST_lsp_isolated(ls, job, &q, capture))
        ST_lsp_reply_cstr(ls, msg->id, "null");
    if (capture)
        fclose(capture);
}

static void ST_lsp_on_initialize(ST_lsp_t *ls, ST_lsp_msg_t *msg) {
    ST_lsp_reply_cstr(ls, msg->id,
                      "{\"capabilities\":{"
                      "\"textDocumentSync\":{\"openClose\":true,\"change\":1,\"save\":true},"
                      "\"completionProvider\":{\"triggerCharacters\":[\".\"]},"
                      "\"signatureHelpProvider\":{\"triggerCharacters\":[\"(\",\",\"]},"
                      "\"hoverProvider\":true,"
                      "\"definitionProvider\":true,"
                      "\"documentSymbolProvider\":true},"
                      "\"serverInfo\":{\"name\":\"storthc\"}}");
}

static void ST_lsp_on_shutdown(ST_lsp_t *ls, ST_lsp_msg_t *msg) {
    ls->shutdown = 1;
    ST_lsp_reply_cstr(ls, msg->id, "null");
}

static void ST_lsp_on_exit(ST_lsp_t *ls, ST_lsp_msg_t *msg) {
    ST_unused(msg);
    ls->running = 0;
}

static void ST_lsp_on_open(ST_lsp_t *ls, ST_lsp_msg_t *msg) {
    ST_lsp_store_doc(ls, ST_json_get_str(&msg->json, "params.textDocument.uri"),
                     ST_json_get_str(&msg->json, "params.textDocument.text"));
}

static void ST_lsp_on_change(ST_lsp_t *ls, ST_lsp_msg_t *msg) {
    ST_json_node_t *changes = ST_json_path(&msg->json, "params.contentChanges");
    if (!changes || changes->kind != ST_JSON_ARRAY)
        return;
    u32 at = (u32)(changes - msg->json.items);
    ST_json_node_t *text = NULL;
    for (u32 i = at + 1; i < changes->end; i = msg->json.items[i].end) {
        ST_json_node_t *t = ST_json_child(&msg->json, i, ST_lsp_lit("text"));
        if (t)
            text = t;
    }
    if (text)
        ST_lsp_store_doc(ls, ST_json_get_str(&msg->json, "params.textDocument.uri"), text->str);
}

static void ST_lsp_on_save(ST_lsp_t *ls, ST_lsp_msg_t *msg) {
    ST_unused(msg);
    for (u32 i = 0; i < ls->docs.count; i++)
        ls->docs.items[i]->dirty = ls->docs.items[i]->open;
}

static void ST_lsp_on_close(ST_lsp_t *ls, ST_lsp_msg_t *msg) {
    ST_lsp_doc_t *doc =
        ST_lsp_find_doc(ls, ST_json_get_str(&msg->json, "params.textDocument.uri"));
    if (!doc)
        return;
    ST_lsp_publish(ls, doc, (ST_string_t){0}, 0);
    doc->open = 0;
    doc->dirty = 0;
}

static void ST_lsp_on_completion(ST_lsp_t *ls, ST_lsp_msg_t *msg) {
    ST_lsp_query(ls, msg, ST_lsp_completion_job);
}

static void ST_lsp_on_hover(ST_lsp_t *ls, ST_lsp_msg_t *msg) {
    ST_lsp_query(ls, msg, ST_lsp_hover_job);
}

static void ST_lsp_on_definition(ST_lsp_t *ls, ST_lsp_msg_t *msg) {
    ST_lsp_query(ls, msg, ST_lsp_definition_job);
}

static void ST_lsp_on_signature(ST_lsp_t *ls, ST_lsp_msg_t *msg) {
    ST_lsp_query(ls, msg, ST_lsp_signature_job);
}

static void ST_lsp_on_symbols(ST_lsp_t *ls, ST_lsp_msg_t *msg) {
    ST_lsp_query(ls, msg, ST_lsp_symbols_job);
}

static const struct {
    const char *method;
    ST_lsp_handler_t handler;
} ST_lsp_methods[] = {
    {"initialize", ST_lsp_on_initialize},
    {"shutdown", ST_lsp_on_shutdown},
    {"exit", ST_lsp_on_exit},
    {"textDocument/didOpen", ST_lsp_on_open},
    {"textDocument/didChange", ST_lsp_on_change},
    {"textDocument/didSave", ST_lsp_on_save},
    {"textDocument/didClose", ST_lsp_on_close},
    {"textDocument/completion", ST_lsp_on_completion},
    {"textDocument/hover", ST_lsp_on_hover},
    {"textDocument/signatureHelp", ST_lsp_on_signature},
    {"textDocument/definition", ST_lsp_on_definition},
    {"textDocument/documentSymbol", ST_lsp_on_symbols},
};

static void ST_lsp_dispatch(ST_lsp_t *ls, ST_string_t body) {
    ST_lsp_msg_t msg = {0};
    if (!ST_json_scan(ls->msg, body, &msg.json))
        return;
    ST_string_t method = ST_json_get_str(&msg.json, "method");
    ST_json_node_t *id = ST_json_path(&msg.json, "id");
    if (id)
        msg.id = id->raw;
    if (!method.len)
        return;
    if (ls->shutdown && id) {
        ST_lsp_reply_error(ls, msg.id, -32600, "server is shutting down");
        return;
    }
    for (u32 i = 0; i < ST_array_len(ST_lsp_methods); i++) {
        if (ST_string_eq_cstr(method, ST_lsp_methods[i].method)) {
            ST_lsp_methods[i].handler(ls, &msg);
            return;
        }
    }
    if (id)
        ST_lsp_reply_error(ls, msg.id, -32601, "method not found");
}

static b8 ST_lsp_read(ST_lsp_t *ls, u8 *dst, u32 len) {
    while (len) {
        if (ls->in_pos == ls->in_len) {
            i64 n = (i64)ST_lsp_sys_read(0, ls->in, sizeof(ls->in));
            if (n <= 0)
                return 0;
            ls->in_pos = 0;
            ls->in_len = (u32)n;
        }
        u32 take = ST_MIN(len, ls->in_len - ls->in_pos);
        memcpy(dst, ls->in + ls->in_pos, take);
        ls->in_pos += take;
        dst += take;
        len -= take;
    }
    return 1;
}

static b8 ST_lsp_receive(ST_lsp_t *ls, ST_string_t *body) {
    char line[256];
    u32 n = 0, length = 0;
    for (;;) {
        u8 c;
        if (!ST_lsp_read(ls, &c, 1))
            return 0;
        if (c != '\n') {
            if (c != '\r' && n + 1 < sizeof(line))
                line[n++] = (char)c;
            continue;
        }
        if (!n)
            break;
        line[n] = 0;
        if (strncmp(line, "Content-Length:", 15) == 0)
            length = (u32)strtoul(line + 15, NULL, 10);
        n = 0;
    }
    if (!length || length > ST_LSP_MAX_MESSAGE)
        return 0;
    body->data = ST_arena_push(ls->msg, length);
    body->len = length;
    return ST_lsp_read(ls, body->data, length);
}

static b8 ST_lsp_pending(ST_lsp_t *ls) {
    if (ls->in_pos < ls->in_len)
        return 1;
#ifdef _WIN32
    return 0;
#else
    struct pollfd p = {.fd = 0, .events = POLLIN};
    return poll(&p, 1, 0) > 0;
#endif
}

int ST_lsp_run(ST_arena_t *arena, ST_strings_t import_dirs) {
    ST_lsp_t *ls = ST_arena_push_zeroed(arena, sizeof(*ls));
    ls->arena = arena;
    ls->msg = ST_arena_alloc();
    ls->import_dirs = import_dirs;
    ls->running = 1;

#ifdef _WIN32
    _setmode(0, _O_BINARY);
    _setmode(1, _O_BINARY);
#endif
    fflush(stdout);
    ls->out_fd = ST_lsp_dup(1);
    if (ls->out_fd < 0 || !freopen(ST_LSP_NULL_DEVICE, "w", stdout))
        return 1;

    while (ls->running) {
        ST_arena_free(ls->msg);
        ls->msg = ST_arena_alloc();
        ST_string_t body;
        if (!ST_lsp_receive(ls, &body))
            break;
        ST_lsp_dispatch(ls, body);
        for (u32 i = 0; i < ls->docs.count && !ST_lsp_pending(ls); i++)
            if (ls->docs.items[i]->dirty)
                ST_lsp_check(ls, ls->docs.items[i]);
    }

    ST_set_overlays(NULL);
    for (u32 i = 0; i < ls->docs.count; i++)
        ST_arena_free(ls->docs.items[i]->arena);
    ST_arena_free(ls->msg);
    return ls->shutdown ? 0 : 1;
}
