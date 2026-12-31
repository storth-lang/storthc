#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#endif

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#endif

#include "backend/st_address_sanitizer.h"
#include "backend/st_dwarf.h"
#include "backend/st_chasm.h"
#include "backend/st_nasm.h"
#include "backend/st_wasm.h"
#include "frontend/st_lexer.h"
#include "frontend/st_load.h"
#include "frontend/st_lsp.h"
#include "frontend/st_module.h"
#include "frontend/st_parser.h"
#include "frontend/st_semantic.h"
#include "frontend/comptime/st_comptime.h"
#include "frontend/comptime/st_comptime_compile.h"
#include "middle/st_abi.h"
#include "middle/st_lower.h"
#include "middle/st_opt.h"
#include "utils/st_cli.h"
#include "utils/st_arena.h"
#include "utils/st_helper.h"
#include "utils/st_process.h"
#include "utils/st_string.h"
#include "utils/platform/st_platform.h"

#ifndef STORTHC_VERSION_MAJOR
#define STORTHC_VERSION_MAJOR 0
#endif
#ifndef STORTHC_VERSION_MINOR
#define STORTHC_VERSION_MINOR 0
#endif
#ifndef STORTHC_VERSION_PATCH
#define STORTHC_VERSION_PATCH 0
#endif
#ifndef STORTHC_GIT_HASH
#define STORTHC_GIT_HASH "unknown"
#endif

#if ST_BIND_GENERATOR
#define STBIND_IMPLEMENTATION
#include "utils/st_clang_bindgen.h"
#endif

// @note:
// Root (install prefix) of the musl that executables are linked against. nob defines it.
// $STORTHC_MUSL_ROOT overrides it; else we try 'musl-build/root' next to the compiler exe.
#ifndef ST_MUSL_ROOT
#define ST_MUSL_ROOT ""
#endif
#ifndef ST_SYSTEM_LIBC
#define ST_SYSTEM_LIBC 0
#endif
#ifndef ST_SYS_CRT_DIR
#define ST_SYS_CRT_DIR "/usr/lib"
#endif
#ifndef ST_SYS_INTERP
#if defined(__aarch64__)
#define ST_SYS_INTERP "/lib/ld-linux-aarch64.so.1"
#else
#define ST_SYS_INTERP "/lib64/ld-linux-x86-64.so.2"
#endif
#endif

#define ST_STR2(x) #x
#define ST_STR(x) ST_STR2(x)
#define STORTHC_VERSION_STRING                                                                  \
    ST_STR(STORTHC_VERSION_MAJOR) "." ST_STR(STORTHC_VERSION_MINOR) "." ST_STR(                 \
        STORTHC_VERSION_PATCH)

#ifndef ST_TIME_START
#define ST_TIME_START() f64 st_time_last_ = ST_get_current_time()
#define ST_TIME_MARK(acc)                                                                      \
    do {                                                                                       \
        f64 st_time_now_ = ST_get_current_time();                                              \
        *(acc) += (st_time_now_ - st_time_last_) * 1000.0;                                     \
        st_time_last_ = st_time_now_;                                                          \
    } while (0)
#endif

#ifdef _WIN32
#define ST_PATH_SEP '\\'
#define ST_EXE_SUFFIX ".exe"
#define ST_CT_LIB_FMT "%s.dll"
#define ST_CT_CACHE_GLOB "storthc-ct-*"
#else
#define ST_PATH_SEP '/'
#define ST_EXE_SUFFIX ""
#define ST_CT_LIB_FMT "lib%s.so"
#define ST_CT_CACHE_GLOB "storthc-ct-*"
#endif

#define ST_WASM_SUFFIX ".wasm"

static void st_error(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, ST_COLOR_BOLD "storthc: " ST_COLOR_BOLD_RED "error: " ST_COLOR_RESET);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

static void st_print_proc(ST_proc_t *p) {
    fputs("  ", stderr);
    for (u32 i = 0; p->opt.args[i]; i++)
        fprintf(stderr, "%s%s", i ? " " : "", p->opt.args[i]);
    if (!p->exited_normally)
        fputs("  (could not start or did not exit normally)\n", stderr);
    else if (p->exit_code != 0)
        fprintf(stderr, "  (exit code %d)\n", p->exit_code);
    else
        fputc('\n', stderr);
}

static b8 st_run_step(ST_procs_t *procs, const char *what) {
    u32 n = procs->count;
    if (ST_run_processes(procs))
        return 1;
    st_error("%s failed", what);
    for (u32 i = 0; i < n; i++)
        st_print_proc(&procs->items[i]);
    return 0;
}

static void st_print_version(void) {
    fprintf(stdout, "storthc %s (%s)\n", STORTHC_VERSION_STRING, STORTHC_GIT_HASH);
}

typedef enum {
    ST_STAGE_TOKENS,
    ST_STAGE_AST,
    ST_STAGE_IR,
    ST_STAGE_ASM,
    ST_STAGE_OBJ,
    ST_STAGE_EXE,
    ST_STAGE_WASM,
    ST_STAGE_RUN,
} st_stage_t;

// @note: A target decides which backend + toolchain a 'build' goes through
//   host : nasm + system linker -> native executable (default)
//   wasm : built-in wasm backend, no external tools -> .wasm module
typedef enum {
    ST_TARGET_HOST,
    ST_TARGET_WASM,
    ST_TARGET_COUNT,
} st_target_t;

typedef struct {
    const char *name;
    const char *desc;
    b8 (*probe)(char *why, size_t cap);
} st_target_info_t;

static b8 st_tool_in_path(const char *name) {
#ifdef _WIN32
    char buf[MAX_PATH];
    return SearchPathA(NULL, name, ".exe", MAX_PATH, buf, NULL) != 0;
#else
    const char *path = getenv("PATH");
    if (!path || !*path)
        return 0;
    const char *p = path;
    for (;;) {
        const char *end = strchr(p, ':');
        size_t dlen = end ? (size_t)(end - p) : strlen(p);
        char full[4096];
        // An empty PATH entry means the current directory.
        if (dlen == 0)
            snprintf(full, sizeof(full), "./%s", name);
        else
            snprintf(full, sizeof(full), "%.*s/%s", (int)dlen, p, name);
        struct stat st;
        if (stat(full, &st) == 0 && S_ISREG(st.st_mode) && access(full, X_OK) == 0)
            return 1;
        if (!end)
            return 0;
        p = end + 1;
    }
#endif
}

static const char *st_host_triple(void) {
#if defined(__x86_64__) || defined(_M_X64)
#define ST_ARCH_STR "x86_64"
#elif defined(__aarch64__) || defined(_M_ARM64)
#define ST_ARCH_STR "aarch64"
#else
#define ST_ARCH_STR "unknown"
#endif
#if defined(_WIN32)
    return ST_ARCH_STR "-windows";
#elif defined(__APPLE__)
    return ST_ARCH_STR "-macos";
#elif defined(__linux__)
    return ST_ARCH_STR "-linux";
#else
    return ST_ARCH_STR "-unknown";
#endif
}

static b8 st_probe_host(char *why, size_t cap) {
#ifdef _WIN32
    const char *linker = "link";
#else
    const char *linker = "ld";
#endif
#ifdef _WIN32
    b8 has_nasm = st_tool_in_path("nasm");
#else
    b8 has_nasm = 1;
#endif
    b8 has_ld = st_tool_in_path(linker);
    if (has_nasm && has_ld)
        return 1;
    snprintf(why, cap, "missing from PATH: %s%s%s", has_nasm ? "" : "nasm",
             (!has_nasm && !has_ld) ? ", " : "", has_ld ? "" : linker);
    return 0;
}

static b8 st_probe_wasm(char *why, size_t cap) {
    (void)why;
    (void)cap;
    return 1;
}

static const st_target_info_t g_targets[ST_TARGET_COUNT] = {
    [ST_TARGET_HOST] = {"host", "native executable for this machine", st_probe_host},
    [ST_TARGET_WASM] = {"wasm", "WebAssembly module (--noentry builds one without 'main')", st_probe_wasm},
};

// NULL means "not given" -> host
static b8 st_target_parse(const char *name, st_target_t *out) {
    if (!name || !*name) {
        *out = ST_TARGET_HOST;
        return 1;
    }
    for (u32 i = 0; i < ST_TARGET_COUNT; i++) {
        if (strcmp(name, g_targets[i].name) == 0) {
            *out = (st_target_t)i;
            return 1;
        }
    }
    return 0;
}

static void st_print_targets(void) {
    char why[ST_TARGET_COUNT][128] = {{0}};
    b8 avail[ST_TARGET_COUNT];
    for (u32 i = 0; i < ST_TARGET_COUNT; i++)
        avail[i] = g_targets[i].probe(why[i], sizeof(why[i]));

    printf("Available targets:\n");
    for (u32 i = 0; i < ST_TARGET_COUNT; i++) {
        if (!avail[i])
            continue;
        if (i == ST_TARGET_HOST)
            printf("  %-6s %s  [%s] (default)\n", g_targets[i].name, g_targets[i].desc,
                   st_host_triple());
        else
            printf("  %-6s %s\n", g_targets[i].name, g_targets[i].desc);
    }
    b8 header = 0;
    for (u32 i = 0; i < ST_TARGET_COUNT; i++) {
        if (avail[i])
            continue;
        if (!header) {
            printf("\nUnavailable on this machine:\n");
            header = 1;
        }
        printf("  %-6s %s (%s)\n", g_targets[i].name, g_targets[i].desc, why[i]);
    }
}

// Handles 'storthc -t list' and 'storthc build -t list' (also --target / '=' forms) before
// the normal parse, so it works without a subcommand or a source file
static b8 st_wants_target_list(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *val = NULL;
        if (strcmp(a, "-") == 0)
            break; // everything after a lone '-' is pass-through
        if (!strcmp(a, "-t") || !strcmp(a, "--target") || !strcmp(a, "-target"))
            val = i + 1 < argc ? argv[i + 1] : NULL;
        else if (!strncmp(a, "-t=", 3))
            val = a + 3;
        else if (!strncmp(a, "--target=", 9))
            val = a + 9;
        else if (!strncmp(a, "-target=", 8))
            val = a + 8;
        if (val && strcmp(val, "list") == 0)
            return 1;
    }
    return 0;
}
/* ---- targets end ---- */

static char *st_abs_path_cstr(ST_arena_t *arena, const char *path) {
    ST_string_t s = ST_abs_path(arena, path);
    char *out = ST_arena_push(arena, s.len + 1);
    memcpy(out, s.data, s.len);
    out[s.len] = 0;
    return out;
}

static char *st_temp_path(ST_arena_t *arena, const char *name) {
#ifdef _WIN32
    // Intermediates go in .build under the current directory (Temp is unreliable under wine)
    CreateDirectoryA(".build", NULL); // fine if it already exists
    char dir[MAX_PATH];
    DWORD n = GetFullPathNameA(".build\\", MAX_PATH, dir, NULL);
    if (n == 0 || n >= MAX_PATH) {
        memcpy(dir, ".build\\", 8);
        n = 7;
    }
#else
    const char *dir = "/tmp/";
    u32 n = 5;
#endif
    u32 name_len = (u32)strlen(name);
    char *out = ST_arena_push(arena, n + name_len + 1);
    memcpy(out, dir, n);
    memcpy(out + n, name, name_len + 1);
    return out;
}

static char *st_temp_unique(ST_arena_t *arena, const char *stem, const char *ext) {
#ifdef _WIN32
    unsigned long pid = (unsigned long)GetCurrentProcessId();
#else
    unsigned long pid = (unsigned long)getpid();
#endif
    char name[128];
    snprintf(name, sizeof(name), "%s_%lu%s", stem, pid, ext);
    return st_temp_path(arena, name);
}

static char *st_default_out_name(ST_arena_t *arena, const char *path, const char *suffix) {
    const char *base = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\')
            base = p + 1;
    u32 len = (u32)strlen(base);
    const char *dot = NULL;
    for (u32 i = 0; i < len; i++)
        if (base[i] == '.')
            dot = base + i;
    u32 out_len = dot ? (u32)(dot - base) : len;
    if (out_len == 0)
        out_len = len;
    u32 suffix_len = (u32)strlen(suffix);
    char *out = ST_arena_push(arena, out_len + suffix_len + 1);
    memcpy(out, base, out_len);
    memcpy(out + out_len, suffix, suffix_len + 1);
    return out;
}

static void st_append_assemble(ST_procs_t *procs, const char *asm_path, const char *obj_path) {
#ifdef _WIN32
    ST_append_process(procs, "nasm", "-f", "win64", "-O1", asm_path, "-o", obj_path);
#else
    ST_append_process(procs, "nasm", "-f", "elf64", "-O1", asm_path, "-o", obj_path);
#endif
}

#ifdef _WIN32
static const char *st_translate_win_ldflag(ST_arena_t *arena, const char *flag) {
    size_t len = strlen(flag);
    if (len > 2 && flag[0] == '-' && flag[1] == 'l') {
        const char *name = flag + 2;
        size_t name_len = strlen(name);
        b8 has_ext = name_len > 4 && (strcmp(name + name_len - 4, ".lib") == 0 ||
                                      strcmp(name + name_len - 4, ".dll") == 0);
        size_t total = name_len + (has_ext ? 0 : 4);
        char *out = ST_arena_push(arena, total + 1);
        memcpy(out, name, name_len);
        if (!has_ext)
            memcpy(out + name_len, ".lib", 4);
        out[total] = 0;
        return out;
    }
    if (len > 2 && flag[0] == '-' && flag[1] == 'L') {
        const char *path = flag + 2;
        size_t path_len = strlen(path);
        size_t total = 9 + path_len;
        char *out = ST_arena_push(arena, total + 1);
        memcpy(out, "/LIBPATH:", 9);
        memcpy(out + 9, path, path_len + 1);
        return out;
    }
    return flag;
}
#endif

#if !defined(_WIN32) && !ST_SYSTEM_LIBC
static b8 st_is_file(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

// @note: A usable musl root has lib/libc.a and lib/libc.so
static b8 st_musl_root_ok(const char *root) {
    static const char *need[] = {"libc.a", "libc.so", "crt1.o", "crti.o", "crtn.o"};
    char p[4096];
    if (!root || !*root)
        return 0;
    for (size_t i = 0; i < sizeof(need) / sizeof(need[0]); i++) {
        snprintf(p, sizeof(p), "%s/lib/%s", root, need[i]);
        if (!st_is_file(p))
            return 0;
    }
    return 1;
}

static const char *st_musl_lib(ST_arena_t *arena, const char *root, const char *name) {
    char *p = ST_arena_push(arena, strlen(root) + strlen(name) + sizeof("/lib/"));
    sprintf(p, "%s/lib/%s", root, name);
    return p;
}

static const char *st_find_musl_root(ST_arena_t *arena) {
    const char *env = getenv("STORTHC_MUSL_ROOT");
    if (env && *env) {
        if (st_musl_root_ok(env))
            return env;
        st_error("$STORTHC_MUSL_ROOT='%s' is not a musl root (needs lib/libc.a, libc.so, crt1.o, crti.o, crtn.o)", env);
        return NULL;
    }
    if (st_musl_root_ok(ST_MUSL_ROOT))
        return ST_MUSL_ROOT;

    char exe[4096];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n > 0) {
        exe[n] = 0;
        char *slash = strrchr(exe, '/');
        if (slash) {
            *slash = 0;
            char *cand = ST_arena_push(arena, strlen(exe) + sizeof("/musl-build/root"));
            sprintf(cand, "%s/musl-build/root", exe);
            if (st_musl_root_ok(cand))
                return cand;
            cand = ST_arena_push(arena, strlen(exe) + sizeof("/.."));
            sprintf(cand, "%s/..", exe);
            if (st_musl_root_ok(cand))
                return cand;
        }
    }
    st_error("could not find musl (looked in $STORTHC_MUSL_ROOT, '%s', <compiler dir>/musl-build/root, <compiler dir>/..). "
             "Run ./nob to build it.", ST_MUSL_ROOT);
    return NULL;
}
#endif

static bool g_static_link;

static b8 st_append_link(ST_arena_t *arena, ST_procs_t *procs, const char *out_path,
                         const char *obj_path, strings_t *ldflags) {
    ST_proc_opt_t opt = {0};
    u32 n = 0;
#ifdef _WIN32
    u32 out_len = (u32)strlen(out_path);
    char *out_flag = ST_arena_push(arena, out_len + 6);
    memcpy(out_flag, "/out:", 5);
    memcpy(out_flag + 5, out_path, out_len + 1);
    opt.args[n++] = "link";
    opt.args[n++] = "/nologo";
    opt.args[n++] = "/subsystem:console";
    opt.args[n++] = out_flag;
    opt.args[n++] = obj_path;
    opt.args[n++] = "kernel32.lib";
    // opt.args[n++] = "user32.lib";
    opt.args[n++] = "gdi32.lib";
    opt.args[n++] = "msvcrt.lib";
    opt.args[n++] = "vcruntime.lib";
    opt.args[n++] = "ucrt.lib";
    opt.args[n++] = "legacy_stdio_definitions.lib";
#elif ST_SYSTEM_LIBC
    ST_unused(arena);
    if (g_static_link) {
        st_error("--static is not supported with a system libc build");
        return 0;
    }
    opt.args[n++] = "ld";
    opt.args[n++] = "-o";
    opt.args[n++] = out_path;
    opt.args[n++] = "--dynamic-linker=" ST_SYS_INTERP;
    opt.args[n++] = "-z";
    opt.args[n++] = "noexecstack";
    opt.args[n++] = ST_SYS_CRT_DIR "/crt1.o";
    opt.args[n++] = ST_SYS_CRT_DIR "/crti.o";
    opt.args[n++] = obj_path;
    opt.args[n++] = "-L" ST_SYS_CRT_DIR;
    if (ldflags)
        for (u32 i = 0; i < ldflags->count && n < MAX_ARGS - 4; i++)
            opt.args[n++] = ldflags->items[i];
    opt.args[n++] = "-lc";
    opt.args[n++] = ST_SYS_CRT_DIR "/crtn.o";
#else
    // Against our own musl: dynamic by default (loader <root>/lib/libc.so), fully static with --static.
    const char *root = st_find_musl_root(arena);
    if (!root)
        return 0;
    char *real_root = realpath(root, NULL);
    if (real_root)
        root = real_root;
    char *libdir = ST_arena_push(arena, strlen(root) + sizeof("-L/lib"));
    sprintf(libdir, "-L%s/lib", root);
    char *interp = ST_arena_push(arena, strlen(root) + sizeof("--dynamic-linker=/lib/libc.so"));
    sprintf(interp, "--dynamic-linker=%s/lib/libc.so", root);

    opt.args[n++] = "ld";
    opt.args[n++] = "-o";
    opt.args[n++] = out_path;
    opt.args[n++] = g_static_link ? "-static" : interp;
    opt.args[n++] = "-z";
    opt.args[n++] = "noexecstack";
    opt.args[n++] = st_musl_lib(arena, root, "crt1.o");
    opt.args[n++] = st_musl_lib(arena, root, "crti.o");
    opt.args[n++] = obj_path;
    opt.args[n++] = libdir;
    if (ldflags)
        for (u32 i = 0; i < ldflags->count && n < MAX_ARGS - 4; i++)
            opt.args[n++] = ldflags->items[i];
    opt.args[n++] = "-lc";
    opt.args[n++] = st_musl_lib(arena, root, "crtn.o");
#endif
#ifdef _WIN32
    if (ldflags)
        for (u32 i = 0; i < ldflags->count && n < MAX_ARGS; i++)
            opt.args[n++] = st_translate_win_ldflag(arena, ldflags->items[i]);
#endif
    ST_append_process_opt(procs, opt);
    return 1;
}

static void st_split_flags(ST_arena_t *arena, const char *s, strings_t *out) {
    if (!s)
        return;
    size_t len = strlen(s);
    char *buf = ST_arena_push(arena, len + 1);
    memcpy(buf, s, len + 1);
    out->items = ST_arena_push(arena, sizeof(char *) * (len / 2 + 2));
    out->count = 0;
    for (char *t = strtok(buf, " \t\n"); t; t = strtok(NULL, " \t\n"))
        out->items[out->count++] = t;
    out->capacity = out->count;
}

static void st_print_summary(double t_frontend, double t_middle, double t_backend_write,
                             double t_assemble, double t_link) {
    double total = t_frontend + t_middle + t_backend_write + t_assemble + t_link;
    fprintf(stderr, ST_COLOR_BOLD ST_COLOR_CYAN "summary\n" ST_COLOR_RESET);
    fprintf(stderr, "  " ST_COLOR_CYAN "frontend" ST_COLOR_RESET "   " ST_COLOR_WHITE "%8.2f ms\n" ST_COLOR_RESET,
            t_frontend);
    fprintf(stderr, "  " ST_COLOR_CYAN "middle" ST_COLOR_RESET "     " ST_COLOR_WHITE "%8.2f ms\n" ST_COLOR_RESET,
            t_middle);
    fprintf(stderr, "  " ST_COLOR_CYAN "backend" ST_COLOR_RESET "    " ST_COLOR_WHITE "%8.2f ms\n" ST_COLOR_RESET,
            t_backend_write);
    fprintf(stderr, "  " ST_COLOR_CYAN "assemble" ST_COLOR_RESET "   " ST_COLOR_WHITE "%8.2f ms\n" ST_COLOR_RESET,
            t_assemble);
    fprintf(stderr, "  " ST_COLOR_CYAN "link" ST_COLOR_RESET "       " ST_COLOR_WHITE "%8.2f ms\n" ST_COLOR_RESET,
            t_link);
    fprintf(stderr, "  " ST_COLOR_BOLD ST_COLOR_YELLOW "total" ST_COLOR_RESET "      " ST_COLOR_BOLD
            ST_COLOR_YELLOW "%8.2f ms\n" ST_COLOR_RESET, total);
}

static void st_ct_load_ldflag_libs(strings_t *ldflags) {
    const char *search_paths[64];
    u32 n_search_paths = 0;
    ST_forrange(0, ldflags->count) {
        const char *flag = ldflags->items[i];
        if (flag[0] == '-' && flag[1] == 'L' && flag[2] != '\0' &&
            n_search_paths < ST_array_len(search_paths))
            search_paths[n_search_paths++] = flag + 2;
    }
    ST_forrange(0, ldflags->count) {
        const char *flag = ldflags->items[i];
        if (!(flag[0] == '-' && flag[1] == 'l' && flag[2] != '\0'))
            continue;
        char libname[300];
        snprintf(libname, sizeof(libname), ST_CT_LIB_FMT, flag + 2);
        void *h = ST_ct_lib_load(libname);
        for (u32 k = 0; !h && k < n_search_paths; k++) {
            char full_path[512];
            snprintf(full_path, sizeof(full_path), "%s%c%s", search_paths[k], ST_PATH_SEP,
                     libname);
            h = ST_ct_lib_load(full_path);
        }
        if (!h)
            fprintf(stderr,
                    "storthc: warning: could not load '%s' for "
                    "'#comptime' extern calls (from '%s')\n",
                    libname, flag);
    }
}

// @note: the cli.h library's own 'strings_t' (a bare char**) is what
// -import_dir values arrive as; ST_modules_process wants an 'ST_strings_t'
// (ST_string_t entries, arena-backed) instead
static ST_strings_t st_convert_strings(ST_arena_t *arena, strings_t *in) {
    ST_strings_t out = {0};
    if (!in)
        return out;
    for (u32 i = 0; i < in->count; i++) {
        ST_string_t s = ST_cstr_to_str(in->items[i]);
        ST_da_append_arena(arena, &out, s);
    }
    return out;
}

static bool g_no_opt = false, g_opt_stats = false, g_use_nasm = false;
// --noentry: the program is a library; no 'main' is required, wrapped or emitted
static bool g_no_entry = false;

static b8 st_compile(ST_arena_t *arena, const char *path, st_stage_t stage, const char *output,
                     strings_t *ldflags, strings_t *import_dirs, i32 *run_exit_code, b8 no_debug,
                     b8 quiet) {
    ST_procs_t procs;
    ST_procs_init(arena, &procs);
    b8 ok = 0;
    const char *tmp_asm = NULL;
    const char *tmp_obj = NULL;
    ST_TIME_START();
    double t_frontend = 0, t_middle = 0, t_backend_write = 0, t_assemble = 0, t_link = 0;
    b8 summary_printed = 0;

    b8 want_debug = !no_debug;

    ST_string_t file = ST_abs_path(arena, path);
    ST_srcmap_t srcs;
    ST_srcmap_init(arena, &srcs);

    ST_tokens_t tokens;
    if (!ST_load_file(arena, ST_cstr_to_str((char *)path), &srcs, &tokens)) {
        st_error("could not load '%s'", path);
        goto done;
    }
    ST_TIME_MARK(&t_frontend);
    if (stage == ST_STAGE_TOKENS) {
        ST_dump_token(tokens);
        ok = 1;
        goto done;
    }

    ST_string_t src = ST_srcmap_get(&srcs, file);
    ST_program_t prog = {0};
    if (!ST_parse(arena, tokens, src, file, &srcs, &prog)) {
        st_error("parsing '%s' failed", path);
        goto done;
    }
    ST_TIME_MARK(&t_frontend);

    ST_strings_t st_import_dirs = st_convert_strings(arena, import_dirs);
    ST_diag_t mod_diag = {.src = src, .file = file, .max_errors = ST_SEMA_MAX_ERRORS};
    if (!ST_modules_process(arena, &prog, file, &srcs, &mod_diag, &st_import_dirs)) {
        st_error("module resolution for '%s' failed", path);
        goto done;
    }
    ST_TIME_MARK(&t_frontend);

#ifndef _WIN32
    // The ASan runtime is NASM code, so it only exists for the host target
    if (stage != ST_STAGE_WASM && !ST_asan_instrument(arena, &prog, &srcs)) {
        st_error("asan instrumentation failed");
        goto done;
    }
#endif
    ST_TIME_MARK(&t_frontend);

    if (stage == ST_STAGE_AST) {
        ST_dump_program(stdout, &prog);
        ok = 1;
        goto done;
    }

    ST_sema_t sema = {0};
    ST_sema_opts_t sema_opts = {.no_entry = g_no_entry};
    if (!ST_sema_run_ex(arena, &prog, src, file, &srcs, &sema, &sema_opts)) {
        st_error("semantic analysis for '%s' failed", path);
        goto done;
    }
    ST_TIME_MARK(&t_frontend);

    {
        ST_decl_t *comptime_main = NULL;
        ST_forrange(0, prog.decls.count) {
            ST_decl_t *d = prog.decls.items[i];
            if (d && d->kind == ST_DE_FN && d->fn.sig.is_comptime &&
                ST_string_eq_cstr(d->name, "main"))
                comptime_main = d;
        }

        if (comptime_main) {
            if (stage == ST_STAGE_ASM || stage == ST_STAGE_OBJ || stage == ST_STAGE_EXE ||
                stage == ST_STAGE_WASM) {
                fprintf(stderr,
                        "storthc: 'main' is marked '#comptime' -- it has no object code to "
                        "emit, only 'dump ir', 'dump ast', or 'run' are meaningful for it\n");
                goto done;
            }
            if (stage == ST_STAGE_RUN) {
                if (ldflags)
                    st_ct_load_ldflag_libs(ldflags);
                ST_ct_chunk_t chunk;
                ST_ct_chunk_init(arena, &chunk);
                u32 entry_ip = 0, cerr_line = 0, cerr_col = 0;
                ST_string_t cerr_file = file;
                char cerr_msg[256] = {0};
                if (!ST_ct_compile_program(arena, &chunk, &prog, &sema, src, file, comptime_main,
                                           &entry_ip, &cerr_line, &cerr_col, &cerr_file, cerr_msg,
                                           sizeof(cerr_msg))) {
                    ST_string_t err_src = cerr_file.len ? ST_srcmap_get(&srcs, cerr_file) : src;
                    ST_diag_t diag = {.src = err_src.len ? err_src : src,
                                      .file = cerr_file.len ? cerr_file : file,
                                      .max_errors = ST_SEMA_MAX_ERRORS};
                    ST_diag_error(&diag, cerr_line, cerr_col, "%s", cerr_msg);
                    goto done;
                }
                ST_ct_vm_t *vm = ST_arena_push(arena, sizeof(*vm));
                ST_ct_vm_init(vm);
                ST_ct_val_t result = {0};
                ST_ct_status_t vst = ST_ct_run(vm, &chunk, &result);
                if (vst != ST_CT_OK) {
                    ST_string_t vfile = ST_ct_chunk_file_at(&chunk, vm->err_ip);
                    if (!vfile.len)
                        vfile = file;
                    ST_string_t vsrc = ST_srcmap_get(&srcs, vfile);
                    ST_diag_t diag = {.src = vsrc.len ? vsrc : src, .file = vfile,
                                      .max_errors = ST_SEMA_MAX_ERRORS};
                    if (vst == ST_CT_ERR_COMPTIME)
                        ST_diag_error(&diag, vm->err_line, 1, "%s", vm->err_msg);
                    else
                        ST_diag_error(&diag, vm->err_line, 1, "internal: comptime VM error: %s",
                                      vm->err_msg);
                    goto done;
                }
                ok = 1;
                if (run_exit_code)
                    *run_exit_code = result.kind == ST_CT_INT ? (i32)result.i : 0;
                goto done;
            }
        }
    }

    ST_ir_module_t mod = {0};
    // Comptime code already ran on the host; from here on the program is lowered for its target
    if (stage == ST_STAGE_WASM)
        ST_abi_set_target(ST_ABI_WASM32);
    if (!ST_lower_program(arena, &prog, &sema, src, file, &mod)) {
        st_error("lowering '%s' to IR failed", path);
        goto done;
    }
    if (!g_no_opt) {
        ST_opt_t opt;
        ST_opt_default(&opt);
        if (!ST_opt_run(&mod, &opt)) {
            st_error("optimizer produced invalid IR for '%s' (rerun with --noopt)", path);
            goto done;
        }
        if (g_opt_stats)
            ST_opt_print_stats(stderr, &opt);
    }
    ST_TIME_MARK(&t_middle);

    if (stage == ST_STAGE_IR) {
        ST_ir_dump_module(stdout, &mod);
        ok = 1;
        goto done;
    }

    if (stage == ST_STAGE_WASM) {
        const char *wasm_path = output ? output : st_default_out_name(arena, path, ST_WASM_SUFFIX);
        FILE *wf = fopen(wasm_path, "wb");
        if (!wf) {
            st_error("could not open '%s' for writing", wasm_path);
            goto done;
        }
        // @note: the backend builds '_start' around 'main' unless --noentry was given
        b8 wasm_ok = ST_wasm_generate(wf, &mod, src, file, !g_no_entry, 0);
        fclose(wf);
        ST_TIME_MARK(&t_backend_write);
        if (!wasm_ok) {
            remove(wasm_path);
            st_error("wasm code generation failed for '%s'", path);
            goto done;
        }
        ok = 1;
        goto done;
    }

    const char *obj_path = NULL;
#ifdef _WIN32
    b8 use_chasm = 0;
#else
    b8 use_chasm = !g_use_nasm;
#endif

    if (use_chasm && stage != ST_STAGE_ASM) {
        const char *obj = stage == ST_STAGE_OBJ ? (output ? output : "test.o")
                                                 : st_temp_unique(arena, "storthc_build", ".o");
        if (stage != ST_STAGE_OBJ)
            tmp_obj = obj;
        FILE *of = fopen(obj, "wb");
        if (!of) {
            st_error("could not open '%s' for writing", obj);
            goto done;
        }
        b8 obj_ok = ST_chasm_generate(of, &mod, src, file, !g_no_entry, want_debug);
        if (fclose(of) != 0)
            obj_ok = 0;
        ST_TIME_MARK(&t_assemble);
        if (!obj_ok) {
            remove(obj);
            st_error("code generation failed for '%s' (rerun with --nasm to compare)", path);
            goto done;
        }
        if (stage == ST_STAGE_OBJ) {
            ok = 1;
            goto done;
        }
        obj_path = obj;
        goto link;
    }

    const char *asm_path = stage == ST_STAGE_ASM ? (output ? output : "test.asm")
                                                  :
#ifdef _WIN32
                           st_temp_path(arena, st_default_out_name(arena, path, ".asm"));
#else
                           st_temp_unique(arena, "storthc_build", ".asm");
#endif
    if (stage != ST_STAGE_ASM)
        tmp_asm = asm_path;
    FILE *f = fopen(asm_path, "wb");
    if (!f) {
        st_error("could not open '%s' for writing", asm_path);
        goto done;
    }

    b8 asm_ok = ST_nasm_generate(f, &mod, src, file, !g_no_entry, want_debug);
    ST_TIME_MARK(&t_backend_write);
#ifndef _WIN32
    if (asm_ok) {
        ST_asan_write_runtime_asm(f);
        ST_TIME_MARK(&t_backend_write);
    }
#endif
    if (fclose(f) != 0)
        asm_ok = 0;
    if (!asm_ok) {
        st_error("code generation failed (asm target was '%s')", asm_path);
        goto done;
    }
    if (stage == ST_STAGE_ASM) {
        ok = 1;
        goto done;
    }

    obj_path = stage == ST_STAGE_OBJ ? (output ? output : "test.o")
                                     :
#ifdef _WIN32
                                     st_temp_path(arena, st_default_out_name(arena, path, ".o"));
#else
                                     st_temp_unique(arena, "storthc_build", ".o");
#endif
    if (stage != ST_STAGE_OBJ)
        tmp_obj = obj_path;

    st_append_assemble(&procs, asm_path, obj_path);
    if (!st_run_step(&procs, "assembling"))
        goto done;
    ST_TIME_MARK(&t_assemble);
    if (stage == ST_STAGE_OBJ) {
        ok = 1;
        goto done;
    }

link:;
    const char *exe_path = output ? output : st_default_out_name(arena, path, ST_EXE_SUFFIX);
    if (!st_append_link(arena, &procs, exe_path, obj_path, ldflags))
        goto done;
    if (!st_run_step(&procs, "linking"))
        goto done;
    ST_TIME_MARK(&t_link);
    if (stage == ST_STAGE_EXE) {
        ok = 1;
        goto done;
    }

    if (!quiet)
        st_print_summary(t_frontend, t_middle, t_backend_write, t_assemble, t_link);
    summary_printed = 1;

    ST_append_process(&procs, st_abs_path_cstr(arena, exe_path));
    {
        ST_proc_t *run_proc = &procs.items[procs.count - 1];
        if (!ST_run_process(run_proc) && !run_proc->exited_normally) {
            st_error("could not run '%s'", exe_path);
            st_print_proc(run_proc);
            goto done;
        }
        ok = 1;
        if (run_exit_code)
            *run_exit_code = run_proc->exit_code;
    }

done:
    if (!quiet && !summary_printed && ok)
        st_print_summary(t_frontend, t_middle, t_backend_write, t_assemble, t_link);
#ifdef _WIN32
    // Keep .build intact: under wine 'link' can return before it has read the object
    ST_unused(tmp_asm);
    ST_unused(tmp_obj);
#else
    if (ok) {
        if (tmp_asm)
            remove(tmp_asm);
        if (tmp_obj)
            remove(tmp_obj);
    }
#endif
    return ok;
}

static void st_clean_comptime_cache(ST_arena_t *arena) {
    ST_glob_t g = {0};
    if (ST_glob(st_temp_path(arena, ST_CT_CACHE_GLOB), &g)) {
        for (u32 i = 0; i < g.gl_pathc; i++) {
#ifndef _WIN32
            struct stat st;
            if (stat(g.gl_pathv[i], &st) == 0 && difftime(time(NULL), st.st_mtime) < 120.0)
                continue;
#endif
            remove(g.gl_pathv[i]);
        }
        ST_glob_free(&g);
    }
}

int main(int argc, char **argv) {
    if (argc == 2 && (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-version") == 0)) {
        st_print_version();
        return 0;
    }

    if (st_wants_target_list(argc, argv)) {
        st_print_targets();
        return 0;
    }

    ST_arena_t *arena = ST_arena_alloc();
    st_clean_comptime_cache(arena);

    cli_t *cli = cli_init("storthc", "The Storth compiler");
    command_t *root = cli_root(cli);

    command_t *version = cli_command(root, "version", "Print version information");

    command_t *dump = cli_command(root, "dump", "Dump an intermediate stage of compilation");
    command_t *dump_tokens = cli_command(dump, "tokens", "Dump the lexer's token stream");
    command_t *dump_ast = cli_command(dump, "ast", "Dump the parsed and resolved AST");
    command_t *dump_ir = cli_command(dump, "ir", "Dump the lowered SSA IR");

    char *src_tokens = NULL, *src_ast = NULL, *src_ir = NULL;
    cli_positional(dump_tokens, "source", "Storth source file", &src_tokens, true);
    cli_positional(dump_ast, "source", "Storth source file", &src_ast, true);
    cli_positional(dump_ir, "source", "Storth source file", &src_ir, true);
    const char *noopt_desc = "Skip the IR optimizer (dead code, dead store elimination)";
    const char *optstats_desc = "Print what the IR optimizer removed";
    cli_create_flag_bool(dump_ir, "noopt", noopt_desc, &g_no_opt);
    cli_create_flag_bool(dump_ir, "optstats", optstats_desc, &g_opt_stats);

    command_t *build = cli_command(
        root, "build", "Build source for a target (default: host executable)");

    // @note: The driver should not be aware of any entry point 'main'
    char *target_build = NULL;
    cli_create_flag_string(build, "target",
                           "Target to build for: host (default), wasm. Use '-t list' to show "
                           "the targets available on this machine",
                           &target_build);
    cli_alias(build, "target", 't');
    cli_create_flag_bool(build, "noentry",
                         "Do not require an entry point: 'main' is not needed (wasm library "
                         "module; for host only together with -c or -s)",
                         &g_no_entry);

    bool no_debug = false, quiet = false, emit_obj = false, emit_asm = false;
    strings_t import_dirs = {0};
    const char *nodebug_desc =
        "Skip per-instruction debug-info collection during codegen (faster "
        "assembly, but a crash reports a raw address instead of a "
        "symbolicated file:line)";
    const char *static_desc = "Link a fully static executable (default: dynamic)";
    const char *linker_desc =
        "Extra linker inputs and flags as ONE string, split on spaces: --linker=\"foo.o -lraylib\"";
    const char *nasm_desc = "Assemble with an external NASM instead of the built-in chasm assembler";
    const char *quiet_desc = "Suppress the timing summary (useful for snapshot-testing output)";
    const char *import_dir_desc =
        "Add a directory to search for '#import' modules. Relative paths are resolved against "
        "the current working directory.";

    char *src_build = NULL, *out_build = NULL;
    strings_t build_ldflags = {0};
    cli_positional(build, "source", "Storth source file", &src_build, true);
    cli_create_flag_string(build, "output", "Output path (default: <source>, <source>.wasm for wasm; test.o with -c, test.asm with -s)",
                           &out_build);
    cli_alias(build, "output", 'o');
    cli_create_flag_bool(build, "obj", "Stop after assembling: emit an object file (host target only)", &emit_obj);
    cli_alias(build, "obj", 'c');
    cli_create_flag_bool(build, "asm", "Stop after codegen: emit NASM assembly", &emit_asm);
    cli_alias(build, "asm", 's');
    cli_create_flag_bool(build, "nodebug", nodebug_desc, &no_debug);
    cli_create_flag_bool(build, "quiet", quiet_desc, &quiet);
    cli_create_flag_bool(build, "static", static_desc, &g_static_link);
    cli_create_flag_bool(build, "noopt", noopt_desc, &g_no_opt);
    cli_create_flag_bool(build, "nasm", nasm_desc, &g_use_nasm);
    cli_create_flag_bool(build, "optstats", optstats_desc, &g_opt_stats);
    cli_create_flag_strings(build, "import_dir", import_dir_desc, &import_dirs);
    char *linker_build = NULL;
    cli_create_flag_string(build, "linker", linker_desc, &linker_build);

    command_t *run = cli_command(root, "run", "Build an executable and run it");
    char *src_run = NULL, *out_run = NULL;
    strings_t run_ldflags = {0};
    cli_positional(run, "source", "Storth source file", &src_run, true);
    cli_create_flag_string(run, "output", "Output executable path", &out_run);
    cli_alias(run, "output", 'o');
    cli_create_flag_bool(run, "nodebug", nodebug_desc, &no_debug);
    cli_create_flag_bool(run, "quiet", quiet_desc, &quiet);
    cli_create_flag_bool(run, "static", static_desc, &g_static_link);
    cli_create_flag_bool(run, "noopt", noopt_desc, &g_no_opt);
    cli_create_flag_bool(run, "nasm", nasm_desc, &g_use_nasm);
    cli_create_flag_bool(run, "optstats", optstats_desc, &g_opt_stats);
    cli_create_flag_strings(run, "import_dir", import_dir_desc, &import_dirs);
    char *linker_run = NULL;
    cli_create_flag_string(run, "linker", linker_desc, &linker_run);

    command_t *lsp = cli_command(root, "lsp", "Run the language server over stdin/stdout");
    cli_create_flag_strings(lsp, "import_dir", import_dir_desc, &import_dirs);
    command_t *bind = cli_command(root, "bind", "Transpile a C file into storth file");

#ifdef ST_BIND_GENERATOR
    char *src_bind  = NULL;
    char *out_bind  = NULL;
    strings_t clang_flags = {0};

    cli_positional(bind, "source", "Storth source file", &src_bind, true);
    cli_create_flag_string(bind, "output", "Output to storth path (.st)", &out_bind);
    cli_alias(bind, "output", 'o');
    cli_rest(bind, "Extra flags passed through to 'ld' (after a lone '-')", &clang_flags);
#endif

    cli_status_t status = cli_parse(cli, argc, argv);

    b8 ok = 0;
    i32 run_exit_code = 0;
    command_t *active = NULL;
    if (argc == 1) {
        cli_usage(cli);
        goto done;
    }
    if (status == CLI_HELP) {
        ok = 1;
        goto done;
    }
    if (status == CLI_ERROR)
        goto done;

    active = cli_active_command(cli);
    if (active == version) {
        st_print_version();
        ok = 1;
    } else if (active == lsp)
        ok = ST_lsp_run(arena, st_convert_strings(arena, &import_dirs)) == 0;
    else if (active == dump_tokens)
        ok = st_compile(arena, src_tokens, ST_STAGE_TOKENS, NULL, NULL, NULL, NULL, 0, 0);
    else if (active == dump_ast)
        ok = st_compile(arena, src_ast, ST_STAGE_AST, NULL, NULL, NULL, NULL, 0, 0);
    else if (active == dump_ir)
        ok = st_compile(arena, src_ir, ST_STAGE_IR, NULL, NULL, NULL, NULL, 0, 0);
    else if (active == build) {
        st_target_t target;
        if (!st_target_parse(target_build, &target)) {
            st_error("unknown target '%s' (run 'storthc -t list' to see available targets)",
                     target_build);
            goto done;
        }
        if (emit_asm && emit_obj) {
            st_error("-c (object file) and -s (assembly) are mutually exclusive");
            goto done;
        }
        if (target == ST_TARGET_WASM) {
            if (emit_asm || emit_obj) {
                st_error("-%c has no meaning for target 'wasm': it always writes one finished "
                         "module (use --noentry to build one without 'main')",
                         emit_asm ? 's' : 'c');
                goto done;
            }
            if (g_static_link || linker_build) {
                st_error("--static and --linker only apply to the 'host' target");
                goto done;
            }
            ok = st_compile(arena, src_build, ST_STAGE_WASM, out_build, NULL, &import_dirs, NULL,
                            no_debug, quiet);
        } else {
            st_stage_t stage = emit_asm ? ST_STAGE_ASM : emit_obj ? ST_STAGE_OBJ : ST_STAGE_EXE;
            if (g_no_entry && stage == ST_STAGE_EXE) {
                st_error("--noentry cannot produce an executable (nothing to start); "
                         "add -c for an object file or -s for assembly");
                goto done;
            }
            st_split_flags(arena, linker_build, &build_ldflags);
            ok = st_compile(arena, src_build, stage, out_build, &build_ldflags, &import_dirs, NULL,
                            no_debug, quiet);
        }
    }
    else if (active == run) {
        st_split_flags(arena, linker_run, &run_ldflags);
        ok = st_compile(arena, src_run, ST_STAGE_RUN, out_run, &run_ldflags, &import_dirs,
                        &run_exit_code, no_debug, quiet);
    } else if (active == bind) {
#if ST_BIND_GENERATOR
	char *err = NULL;
	char *generated = stbind_generate_string(src_bind, (const char **)clang_flags.items,
						 (i32)clang_flags.count, &err);
    if (!generated) {
        fprintf(stderr, "storth bind gen: %s\n", err ? err : "unknown error");
        free(err);
	ok = 0;
	goto done;
    }

    const char *out_path = out_bind ? out_bind : "a.st";
    FILE *f = fopen(out_path, "wb");
    if (!f) {
        fprintf(stderr, "storth bind gen: could not open file %s for writing\n", out_path);
        free(err);
	ok = 0;
	goto done;
    }

    fwrite(generated, strlen(generated), sizeof(*generated), f);
    fclose(f);
    free(generated);

    ok = 1;
#else
    fprintf(stderr, "storth is not built with binding generator support\n");
#endif
    goto done;
    }
    else if (active)
        cli_command_usage(active);
    else
        cli_usage(cli);

done:
    cli_destroy(cli);
    ST_arena_free(arena);
    if (ok && active == run)
        return run_exit_code;
    return ok ? 0 : 1;
}
