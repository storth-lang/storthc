#define NOB_IMPLEMENTATION
#define NOB_EXPERIMENTAL_DELETE_OLD
#include "./vendor/nob.h"
#undef da_append
#include "./src/utils/st_cli.h"

#define SRC "./src"
#define BUILD  "./build"
#define TARGET "storthc"
#define CONFIG "config.h"
#define TEST_TARGET "st_tester"
#define MUSL_PATH "vendor/musl-1.2.6.tar.gz"

#define LLVM_CONFIG "llvm-config"

#define STORTHC_VERSION_MAJOR 0
#define STORTHC_VERSION_MINOR 2
#define STORTHC_VERSION_PATCH 6

#define PREFIX(usr) temp_sprintf("%s/%s", (usr), ".local")
#define INSTALL_DIR "bin"
#define MODULES_DIR "modules"

#ifndef _WIN32
static const char *CC = "cc";
#define OBJ_EXT ".o"
#define EXE_EXT ""
#else
static const char *CC = "cl";
#define OBJ_EXT ".obj"
#define EXE_EXT ".exe"
#endif

const char *get_user_home(void) {
#ifndef _WIN32
    return getenv("HOME");
#else
    const char *home = getenv("HOME");
    return (home && *home) ? home : getenv("USERPROFILE");
#endif
}

typedef struct {
    const char **items;
    size_t count, capacity;
    bool enabled;
} Macro_t;

typedef struct {
    bool release, debug, main_rebuild;
    Macro_t macros;
    bool obj, src;
    bool extensions;
    File_Paths others;
} Option_t;

// TASK(20261211-110509): Make a PR to nob since this function is useful.
bool nob_delete_directory(const char *path) {
    bool result = true;
    Nob_File_Paths children = {0};
    size_t mark = nob_temp_save();

    int type = nob_get_file_type(path);
    if (type < 0) nob_return_defer(false);

    if (type != NOB_FILE_DIRECTORY) {
        nob_return_defer(nob_delete_file(path));
    }

    if (!nob_read_entire_dir(path, &children)) nob_return_defer(false);

    for (size_t i = 0; i < children.count; ++i) {
        const char *name = children.items[i];
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        const char *child = nob_temp_sprintf("%s/%s", path, name);
        if (!nob_delete_directory(child)) nob_return_defer(false);
    }

    result = nob_delete_file(path);

defer:
    nob_da_free(children);
    nob_temp_rewind(mark);
    return result;
}

NOBDEF bool nob_directory_exists(const char *file_path) {
    struct stat statbuf = {0};
    if (stat(file_path, &statbuf) != 0) {
        return false;
    }
    return S_ISDIR(statbuf.st_mode);
}

bool unpack_and_build_musl(Cmd *cmd) {
    bool ok = false;

    const char *start = nob_get_current_dir_temp();
    if (!start) return false;

    const char *archive = nob_path_name(MUSL_PATH);
    const char *suffix = ".tar.gz";
    size_t len = strlen(archive), n = strlen(suffix);
    if (len <= n || strcmp(archive + len - n, suffix) != 0) {
        nob_log(NOB_ERROR, "unexpected musl archive name: %s", archive);
        return false;
    }

    const char *src_dir   = temp_sprintf("%s/%s/%.*s", start, BUILD, (int)(len - n), archive);
    const char *build_dir = temp_sprintf("%s/%s/musl-build", start, BUILD);
    const char *prefix    = temp_sprintf("%s/root", build_dir);

    if (nob_file_exists(prefix) == 1) {
        nob_log(NOB_INFO, "musl already built at %s, skipping", prefix);
        return true;
    }

    if (nob_file_exists(src_dir) == 1) {
        nob_log(NOB_INFO, "%s exists, skipping extraction", src_dir);
    } else {
        cmd_append(cmd, "tar", "xpf", MUSL_PATH, "-C", BUILD);
        if (!cmd_run(cmd)) return false;
    }

    if (!nob_mkdir_if_not_exists(build_dir)) return false;
    if (!nob_set_current_dir(build_dir)) return false;

    cmd_append(cmd, temp_sprintf("%s/configure", src_dir),
               "CC=gcc",
               temp_sprintf("--prefix=%s", prefix),
               temp_sprintf("--syslibdir=%s/lib", prefix),
               "--enable-shared", "--enable-static");
    if (!cmd_run(cmd)) goto defer;

    cmd_append(cmd, "make", "-j");
    if (!cmd_run(cmd)) goto defer;

    cmd_append(cmd, "make", "install");
    if (!cmd_run(cmd)) goto defer;

    ok = true;
defer:
    nob_set_current_dir(start);
    return ok;
}

bool sync_build_mode(const char *mode) {
    const char *stamp = BUILD"/.mode";
    String_Builder old = {0};
    bool same = nob_file_exists(stamp) == 1 && read_entire_file(stamp, &old) &&
        old.count == strlen(mode) && memcmp(old.items, mode, old.count) == 0;
    nob_da_free(old);
    if (same) return true;
    Nob_File_Paths files = {0};
    if (!nob_read_entire_dir(BUILD, &files)) return false;
    for (size_t i = 0; i < files.count; ++i) {
        if (!nob_sv_end_with(nob_sv_from_cstr(files.items[i]), OBJ_EXT)) continue;
        if (!nob_delete_file(temp_sprintf("%s/%s", BUILD, files.items[i]))) return false;
    }
    return write_entire_file(stamp, mode, strlen(mode));
}

#ifndef _WIN32
const char *llvm_config(Cmd *cmd, const char *flag) {
    const char *tool = getenv("LLVM_CONFIG");
    if (!tool || !*tool) tool = LLVM_CONFIG;
    const char *tmp = temp_sprintf("%s/llvm_config.txt", BUILD);
    String_Builder out = {0};
    cmd_append(cmd, tool, flag);
    if (!cmd_run(cmd, .stdout_path = tmp)) return NULL;
    if (!read_entire_file(tmp, &out)) return NULL;
    while (out.count > 0 && (out.items[out.count - 1] == '\n' || out.items[out.count - 1] == '\r'))
        out.count--;
    sb_append_null(&out);
    return nob_delete_file(tmp) && out.items[0] ? out.items : NULL;
}
#endif

const char *system_crt_dir(Cmd *cmd, String_Builder *sb) {
#ifdef _WIN32
    (void)cmd;
    (void)sb;
    return "";
#else
    const char *tmp = temp_sprintf("%s/crtdir.txt", BUILD);
    cmd_append(cmd, "cc", "-print-file-name=crt1.o");
    if (!cmd_run(cmd, .stdout_path = tmp)) return NULL;
    if (!read_entire_file(tmp, sb)) return NULL;
    while (sb->count > 0 && (sb->items[sb->count - 1] == '\n' || sb->items[sb->count - 1] == '\r'))
        sb->count--;
    sb_append_null(sb);
    char *slash = strrchr(sb->items, '/');
    if (!slash) return NULL;
    *slash = 0;
    return nob_delete_file(tmp) ? sb->items : NULL;
#endif
}
#ifndef _WIN32
void compiler_set(Cmd *cmd, bool release, bool debug, bool extensions, Macro_t macros) {
    (void)extensions;
    cmd->count = 0;
    cmd_append(cmd, CC);
    cmd_append(cmd, "-std=c11");
    if (macros.items && macros.enabled) {
        for (size_t i = 0; i < macros.count; ++i) {
            cmd_append(cmd, macros.items[i]);
        }
    }
    if (release) cmd_append(cmd, "-O3");
    cmd_append(cmd, "-I"SRC);
    cmd_append(cmd, "-Wall");
    cmd_append(cmd, "-Wextra");
    cmd_append(cmd, "-Wno-missing-field-initializers");
    cmd_append(cmd, "-Wno-missing-braces");
    cmd_append(cmd, "-Wno-implicit-fallthrough");
    if (debug) cmd_append(cmd, "-g");
}
#else
void compiler_set(Cmd *cmd, bool release, bool debug, bool extensions, Macro_t macros) {
    cmd->count = 0;
    cmd_append(cmd, "cmd", "/c", CC);
    cmd_append(cmd, "/nologo");
    cmd_append(cmd, "/std:c11");
    if (!extensions) {
        cmd_append(cmd, "/Dcdecl=st_cdecl");
    }
    cmd_append(cmd, "/W3");
    cmd_append(cmd, "/D_CRT_SECURE_NO_WARNINGS");
    cmd_append(cmd, "/DWIN32_LEAN_AND_MEAN");
    if (macros.items && macros.enabled) {
        for (size_t i = 0; i < macros.count; ++i) {
            cmd_append(cmd, macros.items[i]);
        }
    }
    if (release) {
        cmd_append(cmd, "/O2");
        cmd_append(cmd, "/DNDEBUG");
    }
    cmd_append(cmd, "/I"SRC);
    if (debug) cmd_append(cmd, "/Z7");
}
#endif

bool add_file_for_build(Cmd *cmd, Procs *procs, const char *input_path,
                        const char *output_path, Option_t option) {
    const char *in = input_path;
    if (option.src) in = temp_sprintf("%s/%s", SRC, input_path);
    char *out = temp_sprintf("%s/%s", BUILD, output_path);
    if (input_path && !option.main_rebuild) {
        int err = nob_needs_rebuild1(out, in);
        if (err < 0) { exit(1); }
        if (!err) {
            nob_log(NOB_INFO, "%s does not need rebuild skipping.", in);
            return true;
        }
    }

    compiler_set(cmd, option.release, option.debug, option.extensions, option.macros);

#ifndef _WIN32
    if (option.obj) cmd_append(cmd, "-c");
    if (in) cmd_append(cmd, in);
    cmd_append(cmd, "-o", out);
    for (size_t i = 0; i < option.others.count; i++) {
        cmd_append(cmd, option.others.items[i]);
    }
#else
    if (option.obj) {
        cmd_append(cmd, "/c");
        if (in) cmd_append(cmd, in);
        cmd_append(cmd, temp_sprintf("/Fo:%s", out));
        for (size_t i = 0; i < option.others.count; i++) {
            cmd_append(cmd, option.others.items[i]);
        }
    } else {
        if (in) cmd_append(cmd, in);
        for (size_t i = 0; i < option.others.count; i++) {
            cmd_append(cmd, option.others.items[i]);
        }
        cmd_append(cmd, temp_sprintf("/Fe:%s", out));
        if (option.debug) cmd_append(cmd, "/link", "/DEBUG");
    }
#endif

    return nob_cmd_run(cmd, .async = procs);
}

void add_int_macro_to_build(Macro_t *m, const char *macro_name, int macro_value) {
#ifndef _WIN32
    const char *macro = temp_sprintf("-D%s=%d", macro_name, macro_value);
#else
    const char *macro = temp_sprintf("/D%s=%d", macro_name, macro_value);
#endif
    nob_da_append(m, macro);
}

void add_str_macro_to_build(Macro_t *m, const char *macro_name, const char *macro_value) {
#ifndef _WIN32
    const char *macro = temp_sprintf("-D%s=\"%s\"", macro_name, macro_value);
#else
    const char *macro = temp_sprintf("/D%s=\"%s\"", macro_name, macro_value);
#endif
    nob_da_append(m, macro);
}

const char *git_hash(Cmd *cmd, String_Builder *sb) {
    cmd_append(cmd, "git");
    cmd_append(cmd, "rev-parse");
    cmd_append(cmd, "HEAD");
    const char *config_path = temp_sprintf("%s/%s", BUILD, CONFIG);
    if (!cmd_run(cmd, .stdout_path = config_path)) return "unknown";
    if (!read_entire_file(config_path, sb)) return NULL;
    while (sb->count > 0 &&
           (sb->items[sb->count - 1] == '\n' ||
            sb->items[sb->count - 1] == '\r' ||
            sb->items[sb->count - 1] == '\0')) {
        sb->count--;
    }

    sb_append_null(sb);
    if (!nob_delete_file(config_path)) return NULL;
    return sb->items;
}

int main(int argc, char **argv) {
    GO_REBUILD_URSELF(argc, argv);
    Cmd cmd = {0};

    Procs procs = {0};
    String_Builder sb = {0};

    const char *usr = get_user_home();

    cli_t *cli = cli_init(NULL, "Build system for storth compiler");
    command_t *cmd_t = cli_root(cli);

    command_t *test_cmd  = cli_command(cmd_t, "test", "This will run the test suite of storth");
    command_t *build_cmd = cli_command(cmd_t, "build", "Will build storthc with musl and link it statically");
    command_t *system_lib_cmd = cli_command(build_cmd, "system_lib", "Build with the system libc and link it statically");
    command_t *dynamic_cmd = cli_command(build_cmd, "dynamic", "Build with musl and link it dynamically");
    command_t *clean_cmd = cli_command(cmd_t, "clean", "This will remove the entire build directory created as artifact");
    command_t *install_cmd = cli_command(cmd_t, "install", temp_sprintf("Install to storth to %s directory", PREFIX(usr ? usr : ".")));
    command_t *debug_cmd = cli_command(cmd_t, "debug", "This Will run storthc compiler and attach it to the debugger");

    bool dynamic = false;
    bool system_lib = false;
    bool system_dynamic = false;
    bool bind_generator = false;
    bool run_debug = false;

    cli_create_flag_bool(system_lib_cmd, "dynamic", "Link the system libc dynamically instead of statically",
                         &system_dynamic);
    cli_alias(system_lib_cmd, "dynamic", 'd');
    cli_create_flag_bool(system_lib_cmd, "bind_generator",
                         "Also build the 'bind' command (C to storth transpiler), needs libclang and llvm-config, links dynamically",
                         &bind_generator);
    cli_alias(system_lib_cmd, "bind_generator", 'b');

    int status = cli_parse(cli, argc, argv);
    if (argc == 1 || status == CLI_ERROR) {
        cli_usage(cli);
        goto err;
    }

    if (status == CLI_HELP) goto suc;
    command_t *active = cli_active_command(cli);
    if (active == test_cmd) {
        goto test;
    } else if (active == clean_cmd) {
        goto clean;
    } else if (active == install_cmd) {
        goto install;
    } else if (active == dynamic_cmd) {
        dynamic = true;
#ifdef _WIN32
        system_lib = true;
#endif
        goto build;
    } else if (active == system_lib_cmd) {
        system_lib = true;
        dynamic = system_dynamic || bind_generator;
        goto build;
    } else if (active == build_cmd) {
#ifdef _WIN32
        system_lib = true;
#endif
        goto build;
    } else if (active == debug_cmd) {
        run_debug = true;
        goto build;
    }
    cli_usage(cli);
    goto err;
clean:
    {
        if (!nob_delete_directory(BUILD)) goto err;

        const char *home = get_user_home();
        const char *prefix = getenv("STORTH_PREFIX");
        if (!prefix || !*prefix) {
            if (!home) { nob_log(NOB_ERROR, "HOME/USERPROFILE is not set and STORTH_PREFIX is empty"); goto err; }
            prefix = temp_sprintf("%s/.local/storth", home);
        }
        if (!nob_delete_directory(prefix)) goto err;
        goto suc;
    }

build:
    if (!mkdir_if_not_exists(BUILD)) goto err;

    String_Builder crt_sb = {0};
    const char *crt_dir = NULL;
    if (!sync_build_mode(system_lib
                         ? (dynamic ? "system-dynamic" : "system-static")
                         : dynamic ? "musl-dynamic" : "musl-static")) goto err;
    const char *llvm_include = NULL;
    const char *llvm_libdir = NULL;
    if (bind_generator) {
#ifdef _WIN32
        nob_log(NOB_ERROR, "the bind generator is only supported on Linux");
        goto err;
#else
        llvm_include = llvm_config(&cmd, "--includedir");
        llvm_libdir = llvm_config(&cmd, "--libdir");
        if (!llvm_include || !llvm_libdir) {
            nob_log(NOB_ERROR, "could not query llvm-config, install libclang or set LLVM_CONFIG to its path");
            goto err;
        }
#endif
    }
    if (system_lib) {
        crt_dir = system_crt_dir(&cmd, &crt_sb);
        if (!crt_dir) goto err;
    } else {
        if (!unpack_and_build_musl(&cmd)) goto err;
        CC = temp_sprintf("%s/%s/musl-build/root/bin/musl-gcc", nob_get_current_dir_temp(), BUILD);
    }

    // NOTE: default configuration
    const char *hash = git_hash(&cmd, &sb);
    static int stack_size = 256 * 1024 * 1024;
    const char *musl_root = temp_sprintf("%s/%s/musl-build/root", nob_get_current_dir_temp(), BUILD);

    Option_t opt = {
        .debug  = true,
        .main_rebuild = false,
        .src = true,
        .obj  = true,
        .release = false,
        .others = {0},
        .macros = {0},
    };

#ifdef _WIN32
    nob_da_append(&opt.others, dynamic ? (opt.debug ? "/MDd" : "/MD") : (opt.debug ? "/MTd" : "/MT"));
#endif

#ifndef _WIN32
    #define add_to_build(x, y) add_file_for_build(&cmd, &procs, (x), (y OBJ_EXT), opt)
#else
    #define add_to_build(x, y) add_file_for_build(&cmd, NULL, (x), (y OBJ_EXT), opt)
#endif

    add_str_macro_to_build(&opt.macros, "STORTHC_GIT_HASH", hash);
    if (system_lib) {
        add_int_macro_to_build(&opt.macros, "ST_SYSTEM_LIBC", 1);
        add_str_macro_to_build(&opt.macros, "ST_SYS_CRT_DIR", crt_dir);
    } else {
        add_str_macro_to_build(&opt.macros, "ST_MUSL_ROOT", musl_root);
    }

    add_int_macro_to_build(&opt.macros, "STORTHC_VERSION_MAJOR", STORTHC_VERSION_MAJOR);
    add_int_macro_to_build(&opt.macros, "STORTHC_VERSION_MINOR", STORTHC_VERSION_MINOR);
    add_int_macro_to_build(&opt.macros, "STORTHC_VERSION_PATCH", STORTHC_VERSION_PATCH);
    add_int_macro_to_build(&opt.macros, "ST_STACK_SIZE", stack_size);
    add_int_macro_to_build(&opt.macros, "ST_BIND_GENERATOR", bind_generator);

    if (!add_to_build("frontend/st_ast.c", "st_ast")) goto err;
    if (!add_to_build("frontend/st_lexer.c", "st_lexer")) goto err;
    if (!add_to_build("frontend/st_load.c", "st_load")) goto err;
    if (!add_to_build("frontend/st_lsp.c", "st_lsp")) goto err;
    if (!add_to_build("frontend/st_module.c", "st_module")) goto err;
    if (!add_to_build("frontend/st_parser.c", "st_parser")) goto err;
    if (!add_to_build("frontend/st_semantic.c", "st_semantic")) goto err;
    if (!add_to_build("frontend/st_types.c", "st_types")) goto err;
    if (!add_to_build("frontend/comptime/st_comptime.c", "st_comptime")) goto err;
    if (!add_to_build("frontend/comptime/st_comptime_compile.c", "st_comptime_compile")) goto err;
    if (!add_to_build("frontend/comptime/st_comptime_native.c", "st_comptime_native")) goto err;

    if (!add_to_build("utils/st_cli.c", "st_cli")) goto err;
    if (!add_to_build("utils/st_diagnostic.c", "st_diagnostic")) goto err;
    if (!add_to_build("utils/st_ht.c", "st_ht")) goto err;
    if (!add_to_build("utils/st_process.c", "st_process")) goto err;
    if (!add_to_build("utils/st_srcmap.c", "st_srcmap")) goto err;
    if (!add_to_build("utils/st_string.c", "st_string")) goto err;
    if (!add_to_build("utils/st_arena.c", "st_arena")) goto err;

#ifndef _WIN32
    if (!add_to_build("utils/platform/st_platform_linux.c", "st_platform_linux")) goto err;
    if (!add_to_build("utils/platform/st_process_linux.c", "st_process_linux")) goto err;
#else
    opt.extensions = true;
    if (!add_to_build("utils/platform/st_platform_win32.c", "st_platform_win32")) goto err;
    if (!add_to_build("utils/platform/st_process_win32.c", "st_process_win32")) goto err;
    opt.extensions = false;
#endif

    if (!add_to_build("middle/st_abi.c", "st_abi")) goto err;
    if (!add_to_build("middle/st_ir.c", "st_ir")) goto err;
    if (!add_to_build("middle/st_lower.c", "st_lower")) goto err;
    if (!add_to_build("middle/st_opt.c", "st_opt")) goto err;

    if (!add_to_build("backend/st_address_sanitizer.c", "st_address_sanitizer")) goto err;
    if (!add_to_build("backend/st_dwarf.c", "st_dwarf")) goto err;
    if (!add_to_build("backend/st_wasm.c", "st_wasm")) goto err;
    {
        const char *nasm_deps[] = {
            SRC"/backend/st_nasm.c",
            SRC"/backend/st_nasm_x86_64_linux.c",
            SRC"/backend/st_nasm_x64_win32.c",
        };
        int stale = nob_needs_rebuild(BUILD"/st_nasm"OBJ_EXT, nasm_deps, NOB_ARRAY_LEN(nasm_deps));
        if (stale < 0) goto err;
        opt.main_rebuild = stale;
        if (!add_to_build("backend/st_nasm.c", "st_nasm")) goto err;
        opt.main_rebuild = false;
    }

    {
        const char *chasm_deps[] = {
            SRC"/backend/st_chasm.c",
            SRC"/backend/st_chasm.h",
            "vendor/asm_x64.c",
            "vendor/asm_x64.h",
        };
        int stale = nob_needs_rebuild(BUILD"/st_chasm"OBJ_EXT, chasm_deps, NOB_ARRAY_LEN(chasm_deps));
        if (stale < 0) goto err;
        opt.main_rebuild = stale;
        opt.extensions = true;
        if (!add_to_build("backend/st_chasm.c", "st_chasm")) goto err;
        opt.extensions = false;
        opt.main_rebuild = false;
    }

    opt.macros.enabled = true;
    opt.main_rebuild = true;
    opt.extensions = true;
    if (llvm_include) nob_da_append(&opt.others, temp_sprintf("-I%s", llvm_include));
    if (!add_to_build("st_main.c", "st_main")) goto err;
    opt.extensions = false;
    if (!nob_procs_wait_and_reset(&procs)) goto err;

    opt.others.count = 0;
#ifdef _WIN32
    nob_da_append(&opt.others, dynamic ? (opt.debug ? "/MDd" : "/MD") : (opt.debug ? "/MTd" : "/MT"));
#endif

    Nob_File_Paths files = {0};
    if (!nob_read_entire_dir(BUILD, &files)) goto err;

    const char *test_obj = temp_sprintf("%s%s", TEST_TARGET, OBJ_EXT);
    const char *main_obj = temp_sprintf("%s%s", "st_main", OBJ_EXT);

    for (size_t i = 0; i < files.count; ++i) {
        const char *f = files.items[i];

        if (!nob_sv_end_with(nob_sv_from_cstr(f), OBJ_EXT)) continue;
        if (strcmp(f, test_obj) == 0) continue;
        if (strcmp(f, main_obj) == 0) continue;

        nob_da_append(&opt.others, temp_sprintf("%s/%s", BUILD, f));
    }

    // Explicitly include the application entry point.
    nob_da_append(&opt.others, temp_sprintf("%s/%s", BUILD, main_obj));

#ifndef _WIN32
    if (!dynamic) nob_da_append(&opt.others, "-static");
    if (system_lib) nob_da_append(&opt.others, "-lm");
    if (llvm_libdir) {
        nob_da_append(&opt.others, temp_sprintf("-L%s", llvm_libdir));
        nob_da_append(&opt.others, temp_sprintf("-Wl,-rpath,%s", llvm_libdir));
        nob_da_append(&opt.others, "-lclang");
    }
#endif

    opt.src = false;
    opt.obj = false;
    if (!add_file_for_build(&cmd, NULL, NULL, TARGET EXE_EXT, opt)) goto err;

    nob_log(NOB_INFO, "[%s] is built successfully at %s directory%s (%s)\n", TARGET EXE_EXT, BUILD,
            bind_generator ? " with the bind generator" : "", dynamic ? "dynamic" : "static");

    if (run_debug) {
        cmd.count = 0;

        cmd_append(&cmd,
            "gdbserver",
            "127.0.0.1:1234",
            "./build/storthc",
            "build"
        );

        if (!cmd_run(&cmd)) goto err;
    }
    goto suc;


install:
    {
        const char *home = get_user_home();
        const char *prefix = getenv("STORTH_PREFIX");
        if (!prefix || !*prefix) {
            if (!home) { nob_log(NOB_ERROR, "HOME/USERPROFILE is not set and STORTH_PREFIX is empty"); goto err; }
            prefix = temp_sprintf("%s/.local/storth", home);
        }
        const char *dirs[] = {"bin", "lib", "modules", "include"};

        if (nob_directory_exists(prefix))
            if (!nob_delete_directory(prefix)) goto err;

        if (!nob_mkdir_if_not_exists(prefix)) goto err;
        for (size_t i = 0; i < NOB_ARRAY_LEN(dirs); ++i) {
            if (!nob_mkdir_if_not_exists(temp_sprintf("%s/%s", prefix, dirs[i]))) goto err;
        }
        if (!nob_copy_file(BUILD"/"TARGET EXE_EXT, temp_sprintf("%s/bin/%s%s", prefix, TARGET, EXE_EXT))) goto err;
#ifndef _WIN32
        const char *root = temp_sprintf("%s/musl-build/root", BUILD);
        if (nob_file_exists(root) == 1) {
            cmd_append(&cmd, "cp", "-a", temp_sprintf("%s/lib/.", root), temp_sprintf("%s/lib", prefix));
            if (!cmd_run(&cmd)) goto err;
            cmd_append(&cmd, "cp", "-a", temp_sprintf("%s/include/.", root), temp_sprintf("%s/include", prefix));
            if (!cmd_run(&cmd)) goto err;
        }
#endif
        if (!nob_copy_directory_recursively("modules", temp_sprintf("%s/modules", prefix))) goto err;
        nob_log(NOB_INFO, "installed to %s (add %s/bin to PATH)", prefix, prefix);
        goto suc;
    }

test:
    {
        if (!mkdir_if_not_exists(BUILD)) goto err;
        const char *test_exe_obj = temp_sprintf("%s/%s%s", BUILD, TEST_TARGET, OBJ_EXT);
        Option_t opt = {
            .debug  = true,
            .main_rebuild = false,
            .src = false,
            .obj  = true,
            .release = false,
            .others = {0},
            .macros = {0},
        };

#ifdef _WIN32
        nob_da_append(&opt.others, dynamic ? (opt.debug ? "/MDd" : "/MD") : (opt.debug ? "/MTd" : "/MT"));
#endif
        if (!add_file_for_build(&cmd, NULL, "tests/st_tester.c", TEST_TARGET OBJ_EXT, opt)) goto err;
        opt.src = false;
        opt.obj = false;
        opt.others.count = 0;
#ifdef _WIN32
        nob_da_append(&opt.others, dynamic ? (opt.debug ? "/MDd" : "/MD") : (opt.debug ? "/MTd" : "/MT"));
#endif
        nob_da_append(&opt.others, test_exe_obj);
#ifndef _WIN32
        if (!dynamic && !system_lib) nob_da_append(&opt.others, "-static");
        if (system_lib) nob_da_append(&opt.others, "-lm");
#endif
        if (!add_file_for_build(&cmd, NULL, NULL, TEST_TARGET EXE_EXT, opt)) goto err;
        else nob_log(NOB_INFO, "[%s] is built successfully at %s directory\n", TEST_TARGET EXE_EXT, BUILD);
        const char *test_exe_path = temp_sprintf("%s/%s%s", BUILD, TEST_TARGET, EXE_EXT);
        cmd_append(&cmd, test_exe_path);
        cmd_append(&cmd, "-timeout");
        cmd_append(&cmd, "6000");
        cmd_append(&cmd, "-dir");
        cmd_append(&cmd, "tests");
        if (!cmd_run(&cmd)) goto err;
    }

suc:
    return 0;

err:
    return 1;
}
// TASK(20261211-044055): Add parallel build
// TASK(20261211-044058): Add command line flags for build
// TASK(20261211-094730): migrate test from make to nob
// TASK(20261211-110511): Add proper module path and install option support.
// TASK(20261211-110512): Make this cli flag parser self explorable
// TASK(20261210-115419): Packaging and musl part of my source code
// TASK(20261216-145006): Make subcommands be combinable
#include "src/utils/st_cli.c"
