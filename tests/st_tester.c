// st_tester - snapshot test runner for storthc.
//
// Ported from tsoding/b's btest (https://git.com/tsoding/b, src/btest.rs).
// Expectations live in a human readable, diff friendly JSON file (tests.json)
// instead of an opaque binary blob. Self contained: libc + POSIX only.
//
//   cc -std=c11 -Wall -Wextra -pthread -o build/st_tester tests/st_tester.c
//
// See tests/NOTES.txt for the file format and the full flag list.

#define _XOPEN_SOURCE 700

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_JSON     "tests.json"
#define DEFAULT_COMPILER "../build/storthc"
#define DEFAULT_IMPORT   ".."
#define GARBAGE_DIR      "build"
#define MAX_DIFF_LINES   12

#define RESET  "\x1b[0m"
#define GREEN  "\x1b[32m"
#define RED    "\x1b[31m"
#define BLUE   "\x1b[94m"
#define GREY   "\x1b[90m"
#define YELLOW "\x1b[33m"

static int g_color;
static int g_quiet;

static const char *col(const char *c) { return g_color ? c : ""; }

static void die(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "ERROR: ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    exit(1);
}

static void *xrealloc(void *p, size_t n) {
    p = realloc(p, n ? n : 1);
    if (!p) die("out of memory");
    return p;
}

static char *xstrdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = xrealloc(NULL, n);
    memcpy(p, s, n);
    return p;
}

static char *xsprintf(const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    char *p = xrealloc(NULL, (size_t)n + 1);
    vsnprintf(p, (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    return p;
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

// ---------------------------------------------------------------- byte buffer

typedef struct {
    char *p;
    size_t len, cap;
} buf_t;

static void buf_push(buf_t *b, const void *data, size_t n) {
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 256;
        while (cap < b->len + n + 1) cap *= 2;
        b->p = xrealloc(b->p, cap);
        b->cap = cap;
    }
    if (n) memcpy(b->p + b->len, data, n);
    b->len += n;
    b->p[b->len] = 0; // always NUL terminated
}

static void buf_str(buf_t *b, const char *s) { buf_push(b, s, strlen(s)); }

// Always leaves a valid (possibly empty) string in b->p when it returns 1.
static int read_file(const char *path, buf_t *out) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    char tmp[4096];
    size_t n;
    while ((n = fread(tmp, 1, sizeof tmp, f)) > 0) buf_push(out, tmp, n);
    int ok = !ferror(f);
    fclose(f);
    if (!out->p) buf_push(out, "", 0);
    return ok;
}

static int write_file(const char *path, const buf_t *b) {
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    int ok = fwrite(b->p, 1, b->len, f) == b->len;
    return fclose(f) == 0 && ok;
}

// ------------------------------------------------------------------ test rows

typedef enum { STATE_ENABLED, STATE_DISABLED } state_t;

typedef struct {
    char *name;
    char *expected_stdout;
    int expected_status;
    int expected_build_fail;
    state_t state;
    char *comment;
} row_t;

typedef struct {
    row_t *items;
    size_t count, cap;
} table_t;

static row_t *table_find(table_t *t, const char *name) {
    for (size_t i = 0; i < t->count; i++)
        if (strcmp(t->items[i].name, name) == 0) return &t->items[i];
    return NULL;
}

static row_t *table_add(table_t *t, const char *name) {
    if (t->count == t->cap) {
        t->cap = t->cap ? t->cap * 2 : 64;
        t->items = xrealloc(t->items, t->cap * sizeof *t->items);
    }
    row_t *r = &t->items[t->count++];
    memset(r, 0, sizeof *r);
    r->name = xstrdup(name);
    r->expected_stdout = xstrdup("");
    r->comment = xstrdup("");
    return r;
}

static void row_set_str(char **field, const char *v) {
    free(*field);
    *field = xstrdup(v);
}

static int row_cmp(const void *a, const void *b) {
    return strcmp(((const row_t *)a)->name, ((const row_t *)b)->name);
}

// ----------------------------------------------------------------------- JSON
//
// Just enough JSON for tests.json: an array of flat objects whose values are
// strings or integers. Anything else is a parse error with line:col.

typedef struct {
    const char *path;
    const char *s;
    size_t i, n;
} jp_t;

static void jp_fail(jp_t *j, const char *msg) {
    size_t line = 1, colm = 1;
    for (size_t k = 0; k < j->i && k < j->n; k++) {
        if (j->s[k] == '\n') line++, colm = 1;
        else colm++;
    }
    die("%s:%zu:%zu: %s", j->path, line, colm, msg);
}

static void jp_ws(jp_t *j) {
    while (j->i < j->n && isspace((unsigned char)j->s[j->i])) j->i++;
}

static int jp_peek(jp_t *j) {
    jp_ws(j);
    return j->i < j->n ? (unsigned char)j->s[j->i] : -1;
}

static void jp_expect(jp_t *j, char c) {
    if (jp_peek(j) != c) {
        char m[48];
        snprintf(m, sizeof m, "expected `%c`", c);
        jp_fail(j, m);
    }
    j->i++;
}

static void utf8_push(buf_t *b, unsigned cp) {
    char o[4];
    size_t n;
    if (cp < 0x80) o[0] = (char)cp, n = 1;
    else if (cp < 0x800) o[0] = (char)(0xC0 | cp >> 6), o[1] = (char)(0x80 | (cp & 0x3F)), n = 2;
    else if (cp < 0x10000)
        o[0] = (char)(0xE0 | cp >> 12), o[1] = (char)(0x80 | ((cp >> 6) & 0x3F)),
        o[2] = (char)(0x80 | (cp & 0x3F)), n = 3;
    else
        o[0] = (char)(0xF0 | cp >> 18), o[1] = (char)(0x80 | ((cp >> 12) & 0x3F)),
        o[2] = (char)(0x80 | ((cp >> 6) & 0x3F)), o[3] = (char)(0x80 | (cp & 0x3F)), n = 4;
    buf_push(b, o, n);
}

static unsigned jp_hex4(jp_t *j) {
    unsigned v = 0;
    for (int k = 0; k < 4; k++) {
        if (j->i >= j->n || !isxdigit((unsigned char)j->s[j->i])) jp_fail(j, "bad \\u escape");
        char c = j->s[j->i++];
        v = v * 16 + (unsigned)(isdigit((unsigned char)c) ? c - '0' : (tolower(c) - 'a' + 10));
    }
    return v;
}

// Returns a malloc'd NUL terminated string. Embedded NULs are not supported
// (they cannot be part of text output we snapshot anyway).
static char *jp_string(jp_t *j) {
    jp_expect(j, '"');
    buf_t b = {0};
    for (;;) {
        if (j->i >= j->n) jp_fail(j, "unterminated string");
        char c = j->s[j->i++];
        if (c == '"') break;
        if (c != '\\') {
            buf_push(&b, &c, 1);
            continue;
        }
        if (j->i >= j->n) jp_fail(j, "unterminated escape");
        c = j->s[j->i++];
        switch (c) {
        case '"': case '\\': case '/': buf_push(&b, &c, 1); break;
        case 'n': buf_push(&b, "\n", 1); break;
        case 'r': buf_push(&b, "\r", 1); break;
        case 't': buf_push(&b, "\t", 1); break;
        case 'b': buf_push(&b, "\b", 1); break;
        case 'f': buf_push(&b, "\f", 1); break;
        case 'u': {
            unsigned cp = jp_hex4(j);
            if (cp >= 0xD800 && cp < 0xDC00 && j->i + 1 < j->n && j->s[j->i] == '\\' && j->s[j->i + 1] == 'u') {
                j->i += 2;
                unsigned lo = jp_hex4(j);
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            }
            if (cp == 0) jp_fail(j, "\\u0000 is not supported");
            utf8_push(&b, cp);
            break;
        }
        default: jp_fail(j, "unknown escape");
        }
    }
    if (!b.p) buf_push(&b, "", 0);
    return b.p;
}

static long jp_int(jp_t *j) {
    jp_ws(j);
    char *end;
    errno = 0;
    long v = strtol(j->s + j->i, &end, 10);
    if (end == j->s + j->i || errno) jp_fail(j, "expected an integer");
    j->i = (size_t)(end - j->s);
    return v;
}

static void table_load(table_t *t, const char *path) {
    buf_t b = {0};
    if (!read_file(path, &b)) {
        if (!g_quiet) fprintf(stderr, "INFO: %s doesn't exist. Nothing to load.\n", path);
        return;
    }
    if (!g_quiet) fprintf(stderr, "INFO: loading %s...\n", path);

    jp_t j = {path, b.p, 0, b.len};
    jp_expect(&j, '[');
    if (jp_peek(&j) == ']') return;
    for (;;) {
        size_t row_start = j.i;
        char *name = NULL, *out = NULL, *comment = NULL;
        int status = 0, build_fail = 0;
        state_t state = STATE_ENABLED;

        jp_expect(&j, '{');
        if (jp_peek(&j) != '}') {
            for (;;) {
                char *key = jp_string(&j);
                jp_expect(&j, ':');
                if (!strcmp(key, "case")) free(name), name = jp_string(&j);
                else if (!strcmp(key, "expected_stdout")) free(out), out = jp_string(&j);
                else if (!strcmp(key, "expected_status")) status = (int)jp_int(&j);
                else if (!strcmp(key, "expected_build_fail")) build_fail = (int)jp_int(&j);
                else if (!strcmp(key, "comment")) free(comment), comment = jp_string(&j);
                else if (!strcmp(key, "state")) {
                    char *s = jp_string(&j);
                    if (!strcmp(s, "Enabled")) state = STATE_ENABLED;
                    else if (!strcmp(s, "Disabled")) state = STATE_DISABLED;
                    else fprintf(stderr, "WARNING: invalid state name `%s`\n", s);
                    free(s);
                } else {
                    j.i = row_start;
                    char m[256];
                    snprintf(m, sizeof m, "unknown test row field `%.100s`", key);
                    jp_fail(&j, m);
                }
                free(key);
                if (jp_peek(&j) == ',') { j.i++; continue; }
                break;
            }
        }
        jp_expect(&j, '}');

        if (!name) {
            fprintf(stderr, "WARNING: row without a `case` field, ignoring it\n");
            free(out), free(comment);
        } else if (table_find(t, name)) {
            fprintf(stderr, "WARNING: redefinition of case `%s`, keeping only the first\n", name);
            free(name), free(out), free(comment);
        } else {
            row_t *r = table_add(t, name);
            if (out) free(r->expected_stdout), r->expected_stdout = out;
            if (comment) free(r->comment), r->comment = comment;
            r->expected_status = status;
            r->expected_build_fail = build_fail;
            r->state = state;
            free(name);
        }

        if (jp_peek(&j) == ',') { j.i++; continue; }
        break;
    }
    jp_expect(&j, ']');
    free(b.p);
}

static void json_str(buf_t *b, const char *s) {
    buf_str(b, "\"");
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        switch (*p) {
        case '"': buf_str(b, "\\\""); break;
        case '\\': buf_str(b, "\\\\"); break;
        case '\n': buf_str(b, "\\n"); break;
        case '\r': buf_str(b, "\\r"); break;
        case '\t': buf_str(b, "\\t"); break;
        default:
            if (*p < 0x20 || *p == 0x7F) {
                char e[8];
                snprintf(e, sizeof e, "\\u%04x", *p);
                buf_str(b, e);
            } else buf_push(b, p, 1);
        }
    }
    buf_str(b, "\"");
}

static void table_save(table_t *t, const char *path) {
    qsort(t->items, t->count, sizeof *t->items, row_cmp); // sorted => tidy git diffs
    buf_t b = {0};
    buf_str(&b, "[\n");
    for (size_t i = 0; i < t->count; i++) {
        row_t *r = &t->items[i];
        char num[32];
        snprintf(num, sizeof num, "%d", r->expected_status);
        buf_str(&b, "    {\n        \"case\": ");
        json_str(&b, r->name);
        buf_str(&b, ",\n        \"expected_stdout\": ");
        json_str(&b, r->expected_stdout);
        buf_str(&b, ",\n        \"expected_status\": ");
        buf_str(&b, num);
        if (r->expected_build_fail) buf_str(&b, ",\n        \"expected_build_fail\": 1");
        buf_str(&b, ",\n        \"state\": ");
        json_str(&b, r->state == STATE_ENABLED ? "Enabled" : "Disabled");
        buf_str(&b, ",\n        \"comment\": ");
        json_str(&b, r->comment);
        buf_str(&b, i + 1 < t->count ? "\n    },\n" : "\n    }\n");
    }
    buf_str(&b, "]\n");
    if (!g_quiet) fprintf(stderr, "INFO: saving %s...\n", path);
    if (!write_file(path, &b)) die("could not write %s: %s", path, strerror(errno));
    free(b.p);
}

// ------------------------------------------------------------ running a case

typedef struct {
    const char *compiler;
    const char *import_dir;
    const char *root;  // absolute project root, scrubbed from output
    const char *dir;   // absolute tests dir, scrubbed from output
    int timeout_s;
} cfg_t;

typedef enum { OUT_BUILD_FAIL, OUT_BUILD_TIMEOUT, OUT_RAN, OUT_RUN_TIMEOUT } outcome_kind_t;

typedef struct {
    outcome_kind_t kind;
    int status;        // exit status (128+signal if killed) of the failing step / the program
    char *stdout_text; // normalized
    char *stderr_text; // normalized, only shown for diagnostics
    char *build_log;   // compiler output, shown on build failure
    double ms;
} outcome_t;

// Run argv with stdout/stderr redirected into files. Returns the exit status
// (128+sig if killed by a signal) or -1 if the timeout hit (child is killed).
static int spawn_wait(char *const argv[], const char *out_path, const char *err_path, int timeout_s) {
    pid_t pid = fork();
    if (pid < 0) die("fork: %s", strerror(errno));
    if (pid == 0) {
        int in = open("/dev/null", O_RDONLY);
        int out = open(out_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        int err = open(err_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (in < 0 || out < 0 || err < 0) _exit(126);
        dup2(in, 0), dup2(out, 1), dup2(err, 2);
        close(in), close(out), close(err);
        execvp(argv[0], argv);
        dprintf(2, "exec %s: %s\n", argv[0], strerror(errno));
        _exit(127);
    }
    double deadline = now_ms() + timeout_s * 1000.0;
    int st;
    for (;;) {
        pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid) break;
        if (r < 0 && errno != EINTR) die("waitpid: %s", strerror(errno));
        if (now_ms() > deadline) {
            kill(pid, SIGKILL);
            waitpid(pid, &st, 0);
            return -1;
        }
        struct timespec ts = {0, 2 * 1000 * 1000};
        nanosleep(&ts, NULL);
    }
    if (WIFEXITED(st)) return WEXITSTATUS(st);
    if (WIFSIGNALED(st)) return 128 + WTERMSIG(st);
    return 255;
}

// Replace every occurrence of `from` in `s` with `to`. Consumes s.
static char *replace_all(char *s, const char *from, const char *to) {
    size_t fl = strlen(from);
    if (!fl || !strstr(s, from)) return s;
    buf_t b = {0};
    for (const char *p = s; *p;) {
        if (!strncmp(p, from, fl)) buf_str(&b, to), p += fl;
        else buf_push(&b, p++, 1);
    }
    free(s);
    return b.p ? b.p : xstrdup("");
}

// Strip ANSI escapes and scmachine specific absolute paths so snapshots
// are portable between checkouts. Consumes s.
static char *normalize(char *s, const cfg_t *c) {
    s = replace_all(s, c->dir, "<tests>"); // tests dir lives inside root: do it first
    s = replace_all(s, c->root, "<root>");
    buf_t b = {0};
    static const char tmp_prefix[] = "/tmp/storthc_build_";
    for (const char *p = s; *p;) {
        if (!strncmp(p, tmp_prefix, sizeof tmp_prefix - 1)) {
            p += sizeof tmp_prefix - 1;
            while (isdigit((unsigned char)*p)) p++;
            buf_str(&b, "<tmp>");
        } else if (p[0] == '\x1b' && p[1] == '[') {
            p += 2;
            while (*p && !(*p >= '@' && *p <= '~')) p++;
            if (*p) p++;
        } else buf_push(&b, p++, 1);
    }
    free(s);
    return b.p ? b.p : xstrdup("");
}

static char *slurp(const char *path) {
    buf_t b = {0};
    read_file(path, &b);
    return b.p ? b.p : xstrdup("");
}

static void run_case(const cfg_t *c, const char *name, outcome_t *o) {
    memset(o, 0, sizeof *o);
    double t0 = now_ms();

    char *src = xsprintf("%s.st", name);
    char *exe = xsprintf("%s/%s", GARBAGE_DIR, name);
    char *bout = xsprintf("%s/%s.build.out", GARBAGE_DIR, name);
    char *berr = xsprintf("%s/%s.build.err", GARBAGE_DIR, name);
    char *rout = xsprintf("%s/%s.run.out", GARBAGE_DIR, name);
    char *rerr = xsprintf("%s/%s.run.err", GARBAGE_DIR, name);

    remove(exe);
    char *const build[] = {(char *)c->compiler, "build", src, "--quiet", "--import_dir",
                           (char *)c->import_dir, "-o", exe, NULL};
    int bs = spawn_wait(build, bout, berr, c->timeout_s);
    if (bs != 0) {
        o->kind = bs < 0 ? OUT_BUILD_TIMEOUT : OUT_BUILD_FAIL;
        o->status = bs;
        char *a = slurp(bout), *e = slurp(berr);
        buf_t b = {0};
        buf_str(&b, a), buf_str(&b, e);
        free(a), free(e);
        o->build_log = normalize(b.p ? b.p : xstrdup(""), c);
        o->stdout_text = xstrdup(o->build_log);
        o->stderr_text = xstrdup("");
    } else {
        // No stdbuf (its glibc LD_PRELOAD cannot load into a musl process): programs
        // exit through libc, so stdio is flushed even into a pipe/file.
        char *const run[] = {exe, NULL};
        int rs = spawn_wait(run, rout, rerr, c->timeout_s);
        o->kind = rs < 0 ? OUT_RUN_TIMEOUT : OUT_RAN;
        o->status = rs;
        o->stdout_text = normalize(slurp(rout), c);
        o->stderr_text = normalize(slurp(rerr), c);
        o->build_log = xstrdup("");
    }

    remove(exe), remove(bout), remove(berr), remove(rout), remove(rerr);
    free(src), free(exe), free(bout), free(berr), free(rout), free(rerr);
    o->ms = now_ms() - t0;
}

// --------------------------------------------------------------------- jobs

typedef enum {
    RES_OK,
    RES_NEVER_RECORDED,
    RES_MISMATCH,
    RES_BUILD_FAIL,
    RES_TIMEOUT,
    RES_DISABLED,
    RES_RECORDED,
    RES_COUNT
} result_t;

static const struct {
    const char *tag;
    const char *color;
    const char *desc;
} RESULT[RES_COUNT] = {
    [RES_OK] = {" OK ", GREEN, "passed"},
    [RES_NEVER_RECORDED] = {"NEW?", BLUE, "never recorded"},
    [RES_MISMATCH] = {"FAIL", RED, "unexpected stdout or exit status"},
    [RES_BUILD_FAIL] = {"BLD!", RED, "build failed"},
    [RES_TIMEOUT] = {"TIME", RED, "timeout"},
    [RES_DISABLED] = {"SKIP", GREY, "disabled"},
    [RES_RECORDED] = {"REC ", BLUE, "recorded"},
};

typedef struct {
    const char *name;
    const row_t *row; // NULL if never recorded. Valid only until the table is modified.
    int record;
    result_t result;
    outcome_t out;
    int ran, done;
} job_t;

typedef struct {
    const cfg_t *cfg;
    job_t *jobs;
    size_t count, next, flushed;
    pthread_mutex_t mu;
} pool_t;

static void print_ms(double ms) {
    if (ms >= 1000.0) printf("  %s%.2fs%s", col(GREY), ms / 1000.0, col(RESET));
    else printf("  %s%.0fms%s", col(GREY), ms, col(RESET));
}

static void print_indented(const char *text) {
    const char *p = text;
    while (*p) {
        size_t n = strcspn(p, "\n");
        printf("       %s|%s %.*s\n", col(GREY), col(RESET), (int)n, p);
        p += n + (p[n] == '\n');
    }
}

static void print_diff(const char *exp, const char *got) {
    unsigned line = 1, shown = 0, hidden = 0;
    while (*exp || *got) {
        size_t el = strcspn(exp, "\n"), gl = strcspn(got, "\n");
        if (el != gl || memcmp(exp, got, el) != 0) {
            if (shown < MAX_DIFF_LINES) {
                printf("       %sline %u%s\n", col(GREY), line, col(RESET));
                printf("       %s- %.*s%s\n", col(RED), (int)el, exp, col(RESET));
                printf("       %s+ %.*s%s\n", col(GREEN), (int)gl, got, col(RESET));
                shown++;
            } else hidden++;
        }
        exp += el + (exp[el] == '\n');
        got += gl + (got[gl] == '\n');
        line++;
    }
    if (hidden) printf("       %s... %u more differing lines%s\n", col(GREY), hidden, col(RESET));
}

static int result_is_bad(result_t r) {
    return r == RES_MISMATCH || r == RES_BUILD_FAIL || r == RES_TIMEOUT || r == RES_NEVER_RECORDED;
}

static void print_job(const job_t *j) {
    result_t r = j->result;
    if (g_quiet && !result_is_bad(r)) return;

    printf("[%s%s%s] %s", col(RESULT[r].color), RESULT[r].tag, col(RESET), j->name);
    if (j->ran) print_ms(j->out.ms);
    if (r == RES_RECORDED)
        printf("  %sstatus %d, %zu bytes of %s%s", col(GREY), j->out.status, strlen(j->out.stdout_text),
               j->out.kind == OUT_BUILD_FAIL ? "build error" : "stdout", col(RESET));
    printf("\n");

    if (r == RES_BUILD_FAIL) {
        printf("       %sbuild failed%s (status %d)\n", col(YELLOW), col(RESET), j->out.status);
        print_indented(j->out.build_log);
    } else if (r == RES_TIMEOUT) {
        printf("       %stimed out%s\n", col(YELLOW), col(RESET));
    } else if (r == RES_NEVER_RECORDED) {
        printf("       %snever recorded%s, run with `-a record -c %s`\n", col(YELLOW), col(RESET), j->name);
    } else if (r == RES_MISMATCH) {
        if (j->row->expected_build_fail && j->out.kind != OUT_BUILD_FAIL)
            printf("       %sexpected a build failure%s, but it built\n", col(YELLOW), col(RESET));
        if (j->out.status != j->row->expected_status)
            printf("       %sstatus%s: expected %d, got %s%d%s\n", col(YELLOW), col(RESET),
                   j->row->expected_status, col(RED), j->out.status, col(RESET));
        if (strcmp(j->out.stdout_text, j->row->expected_stdout) != 0) {
            printf("       %soutput mismatch%s (expected %zu bytes, got %zu bytes):\n", col(YELLOW), col(RESET),
                   strlen(j->row->expected_stdout), strlen(j->out.stdout_text));
            print_diff(j->row->expected_stdout, j->out.stdout_text);
        }
        if (j->out.stderr_text[0]) {
            printf("       %sstderr:%s\n", col(YELLOW), col(RESET));
            print_indented(j->out.stderr_text);
        }
    }
}

static void flush_ready(pool_t *p) {
    while (p->flushed < p->count && p->jobs[p->flushed].done) print_job(&p->jobs[p->flushed++]);
    fflush(stdout);
}

static void do_job(const cfg_t *c, job_t *j) {
    if (j->row && j->row->state == STATE_DISABLED) {
        j->result = RES_DISABLED;
        return;
    }
    j->ran = 1;
    run_case(c, j->name, &j->out);
    outcome_t *o = &j->out;

    int build_failed = o->kind == OUT_BUILD_FAIL;
    if (o->kind == OUT_BUILD_TIMEOUT || o->kind == OUT_RUN_TIMEOUT) j->result = RES_TIMEOUT;
    else if (build_failed && (o->status == 126 || o->status == 127)) j->result = RES_BUILD_FAIL;
    else if (j->record) j->result = RES_RECORDED;
    else if (!j->row) j->result = build_failed ? RES_BUILD_FAIL : RES_NEVER_RECORDED;
    else if (build_failed && !j->row->expected_build_fail) j->result = RES_BUILD_FAIL;
    else if (build_failed == j->row->expected_build_fail && o->status == j->row->expected_status &&
             !strcmp(o->stdout_text, j->row->expected_stdout))
        j->result = RES_OK;
    else j->result = RES_MISMATCH;
}

static void *worker(void *arg) {
    pool_t *p = arg;
    for (;;) {
        pthread_mutex_lock(&p->mu);
        size_t i = p->next;
        if (i < p->count) p->next++;
        pthread_mutex_unlock(&p->mu);
        if (i >= p->count) break;

        do_job(p->cfg, &p->jobs[i]);

        pthread_mutex_lock(&p->mu);
        p->jobs[i].done = 1;
        flush_ready(p);
        pthread_mutex_unlock(&p->mu);
    }
    return NULL;
}

static void run_pool(const cfg_t *c, job_t *jobs, size_t n, int threads) {
    pool_t p = {c, jobs, n, 0, 0, PTHREAD_MUTEX_INITIALIZER};
    if (threads < 1) threads = 1;
    if ((size_t)threads > n) threads = (int)n;
    if (threads <= 1) {
        worker(&p);
        return;
    }
    pthread_t *ids = xrealloc(NULL, sizeof(pthread_t) * (size_t)threads);
    int started = 0;
    for (int i = 0; i < threads; i++)
        if (pthread_create(&ids[i], NULL, worker, &p) == 0) started++;
    if (!started) worker(&p);
    for (int i = 0; i < started; i++) pthread_join(ids[i], NULL);
    free(ids);
}

// ------------------------------------------------------------------- helpers

static int str_cmp(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static int matches_any(char *const *pats, size_t n, const char *s) {
    for (size_t i = 0; i < n; i++)
        if (fnmatch(pats[i], s, 0) == 0) return 1;
    return 0;
}

static void push_str(char ***arr, size_t *n, const char *s) {
    *arr = xrealloc(*arr, (*n + 1) * sizeof **arr);
    (*arr)[(*n)++] = xstrdup(s);
}

static int file_exists(const char *path) { return access(path, F_OK) == 0; }

static void usage(FILE *f, const char *prog) {
    fprintf(f,
        "Storth Compiler Testing Tool (snapshot tests, ported from tsoding/b btest)\n"
        "Usage: %s [OPTIONS]\n"
        "OPTIONS:\n"
        "  -a <action>      replay (default) | record | prune | disable | enable | count\n"
        "  -alist           Print the list of actions\n"
        "  -c <glob>        Select test cases (repeatable). Case name = file name without .st\n"
        "  -xc <glob>       Exclude test cases (repeatable)\n"
        "  -clist           Print the selected test cases and exit\n"
        "  -comment <text>  Comment to store when using `-a disable`\n"
        "  -dir <path>      Directory with the *.st files (default: .)\n"
        "  -file <path>     JSON file with the expectations (default: " DEFAULT_JSON ", relative to -dir)\n"
        "  -storthc <path>  Compiler to test (default: " DEFAULT_COMPILER ", relative to -dir)\n"
        "  -I <path>        Passed to the compiler as --import_dir (default: " DEFAULT_IMPORT ")\n"
        "  -j <n>           Parallel jobs (default: number of CPUs)\n"
        "  -timeout <sec>   Timeout of every build and every run (default: 30)\n"
        "  -q               Only print failures and the summary\n"
        "  -nocolor         Disable colors\n"
        "  -help            Print this help\n",
        prog);
}

static void print_actions(void) {
    printf("Available actions:\n"
           "  replay  - Run the selected cases and compare with " DEFAULT_JSON ".\n"
           "  record  - Run the selected cases and store their stdout and exit status.\n"
           "  prune   - Drop rows of deleted cases and re-save the file sorted.\n"
           "  disable - Disable the selected cases (optionally with -comment).\n"
           "  enable  - Enable the selected cases again.\n"
           "  count   - Print the amount of rows.\n");
}

static const char *next_arg(int argc, char **argv, int *i) {
    if (*i + 1 >= argc) {
        usage(stderr, argv[0]);
        die("flag `%s` needs a value", argv[*i]);
    }
    return argv[++*i];
}

typedef enum { ACT_REPLAY, ACT_RECORD, ACT_PRUNE, ACT_DISABLE, ACT_ENABLE, ACT_COUNT } action_t;

int main(int argc, char **argv) {
    action_t action = ACT_REPLAY;
    char **sel = NULL, **excl = NULL;
    size_t nsel = 0, nexcl = 0;
    int list_cases = 0;
    const char *comment = NULL, *dir = ".", *json_path = DEFAULT_JSON;
    const char *compiler = DEFAULT_COMPILER, *import_dir = DEFAULT_IMPORT;
    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    int threads = ncpu > 0 ? (int)ncpu : 1, timeout_s = 30;
    g_color = isatty(1);

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-help") || !strcmp(a, "--help") || !strcmp(a, "-h")) usage(stdout, argv[0]), exit(0);
        else if (!strcmp(a, "-alist")) print_actions(), exit(0);
        else if (!strcmp(a, "-a")) {
            const char *v = next_arg(argc, argv, &i);
            if (!strcmp(v, "replay")) action = ACT_REPLAY;
            else if (!strcmp(v, "record")) action = ACT_RECORD;
            else if (!strcmp(v, "prune")) action = ACT_PRUNE;
            else if (!strcmp(v, "disable")) action = ACT_DISABLE;
            else if (!strcmp(v, "enable")) action = ACT_ENABLE;
            else if (!strcmp(v, "count")) action = ACT_COUNT;
            else die("unknown action `%s` (see -alist)", v);
        } else if (!strcmp(a, "-c")) push_str(&sel, &nsel, next_arg(argc, argv, &i));
        else if (!strcmp(a, "-xc")) push_str(&excl, &nexcl, next_arg(argc, argv, &i));
        else if (!strcmp(a, "-clist")) list_cases = 1;
        else if (!strcmp(a, "-comment")) comment = next_arg(argc, argv, &i);
        else if (!strcmp(a, "-dir")) dir = next_arg(argc, argv, &i);
        else if (!strcmp(a, "-file")) json_path = next_arg(argc, argv, &i);
        else if (!strcmp(a, "-storthc")) compiler = next_arg(argc, argv, &i);
        else if (!strcmp(a, "-I")) import_dir = next_arg(argc, argv, &i);
        else if (!strcmp(a, "-j")) threads = atoi(next_arg(argc, argv, &i));
        else if (!strcmp(a, "-timeout")) timeout_s = atoi(next_arg(argc, argv, &i));
        else if (!strcmp(a, "-q")) g_quiet = 1;
        else if (!strcmp(a, "-nocolor")) g_color = 0;
        else {
            usage(stderr, argv[0]);
            die("unknown flag `%s`", a);
        }
    }

    if (chdir(dir) != 0) die("cannot enter directory `%s`: %s", dir, strerror(errno));
    char cwd[PATH_MAX], rootbuf[PATH_MAX];
    if (!getcwd(cwd, sizeof cwd)) die("getcwd: %s", strerror(errno));
    const char *root = realpath(import_dir, rootbuf) ? rootbuf : cwd;
    cfg_t cfg = {compiler, import_dir, root, cwd, timeout_s};

    // Discover every case: all *.st files in the directory, sorted.
    char **all = NULL;
    size_t nall = 0;
    DIR *d = opendir(".");
    if (!d) die("cannot read directory `%s`: %s", cwd, strerror(errno));
    for (struct dirent *e; (e = readdir(d));) {
        size_t n = strlen(e->d_name);
        if (e->d_name[0] == '.' || n < 4 || strcmp(e->d_name + n - 3, ".st") != 0) continue;
        char *name = xstrdup(e->d_name);
        name[n - 3] = 0;
        push_str(&all, &nall, name);
        free(name);
    }
    closedir(d);
    qsort(all, nall, sizeof *all, str_cmp);

    // Select with -c / -xc globs.
    char **cases = NULL;
    size_t ncases = 0;
    for (size_t i = 0; i < nall; i++) {
        int pick = nsel == 0 || matches_any(sel, nsel, all[i]);
        if (pick && !matches_any(excl, nexcl, all[i])) push_str(&cases, &ncases, all[i]);
    }
    for (size_t k = 0; k < nsel; k++) {
        int hit = 0;
        for (size_t i = 0; i < nall && !hit; i++) hit = fnmatch(sel[k], all[i], 0) == 0;
        if (!hit) die("unknown test case `%s`", sel[k]);
    }

    if (list_cases) {
        fprintf(stderr, "Test cases:\n");
        for (size_t i = 0; i < ncases; i++) fprintf(stderr, "    %s\n", cases[i]);
        return 0;
    }

    table_t tt = {0};
    table_load(&tt, json_path);

    // Rows of deleted cases are dropped on load (and re-saved by -a prune).
    size_t kept = 0;
    for (size_t i = 0; i < tt.count; i++) {
        char *src = xsprintf("%s.st", tt.items[i].name);
        if (file_exists(src)) tt.items[kept++] = tt.items[i];
        else fprintf(stderr, "WARNING: %s does not exist. Ignoring case `%s`...\n", src, tt.items[i].name);
        free(src);
    }
    tt.count = kept;

    if (action == ACT_COUNT) {
        printf("%zu\n", tt.count);
        return 0;
    }
    if (action == ACT_PRUNE) {
        table_save(&tt, json_path);
        return 0;
    }
    if (action == ACT_DISABLE || action == ACT_ENABLE) {
        for (size_t i = 0; i < ncases; i++) {
            row_t *r = table_find(&tt, cases[i]);
            if (!r) r = table_add(&tt, cases[i]);
            r->state = action == ACT_DISABLE ? STATE_DISABLED : STATE_ENABLED;
            if (action == ACT_DISABLE && comment) row_set_str(&r->comment, comment);
            if (!g_quiet) fprintf(stderr, "INFO: %s %s\n", action == ACT_DISABLE ? "disabling" : "enabling", cases[i]);
        }
        table_save(&tt, json_path);
        return 0;
    }

    // replay / record
    if (mkdir(GARBAGE_DIR, 0755) != 0 && errno != EEXIST) die("cannot create %s/: %s", GARBAGE_DIR, strerror(errno));
    {
        buf_t gi = {0};
        buf_str(&gi, "*\n");
        write_file(GARBAGE_DIR "/.gitignore", &gi);
        free(gi.p);
    }

    job_t *jobs = calloc(ncases ? ncases : 1, sizeof *jobs);
    if (!jobs) die("out of memory");
    for (size_t i = 0; i < ncases; i++) {
        jobs[i].name = cases[i];
        jobs[i].row = table_find(&tt, cases[i]);
        jobs[i].record = action == ACT_RECORD;
    }

    double t0 = now_ms();
    run_pool(&cfg, jobs, ncases, threads);
    double total = now_ms() - t0;

    size_t counts[RES_COUNT] = {0};
    for (size_t i = 0; i < ncases; i++) counts[jobs[i].result]++;

    if (action == ACT_RECORD) {
        for (size_t i = 0; i < ncases; i++) {
            job_t *j = &jobs[i];
            row_t *r = table_find(&tt, j->name);
            if (j->result == RES_RECORDED) {
                if (!r) r = table_add(&tt, j->name);
                row_set_str(&r->expected_stdout, j->out.stdout_text);
                r->expected_status = j->out.status;
                r->expected_build_fail = j->out.kind == OUT_BUILD_FAIL;
                row_set_str(&r->comment, "");
            } else if (j->result == RES_BUILD_FAIL && !r) {
                r = table_add(&tt, j->name);
                row_set_str(&r->comment, "Failed to build on record");
            } else if (j->result == RES_TIMEOUT && !r) {
                r = table_add(&tt, j->name);
                row_set_str(&r->comment, "Timed out on record");
            }
        }
        table_save(&tt, json_path);
    }

    size_t bad = 0;
    for (int r = 0; r < RES_COUNT; r++)
        if (result_is_bad((result_t)r)) bad += counts[r];

    printf("\n%zu cases", ncases);
    for (int r = 0; r < RES_COUNT; r++) {
        if (!counts[r]) continue;
        printf(", %s%zu %s%s", col(RESULT[r].color), counts[r], RESULT[r].desc, col(RESET));
    }
    printf("  %s(%.2fs, -j %d)%s\n", col(GREY), total / 1000.0, threads, col(RESET));

    return action == ACT_REPLAY && bad ? 1 : 0;
}
