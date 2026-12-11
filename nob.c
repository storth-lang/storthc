// TASK(20261205-131847)
//
#define NOB_IMPLEMENTATION
#define NOB_EXPERIMENTAL_DELETE_OLD
#include "./vendor/nob.h"

#define SRC "./src"
#define BUILD  "./build"
#define TARGET "storthc"

// TODO: Add parallel build
// TODO: Add unified macros for build, bind gen and more
typedef struct {
    bool release, debug;
    bool obj, src;
    File_Paths others;
} Option_t;

void compiler_set(Cmd *cmd, bool release, bool debug) {
    cmd->count = 0;
    cmd_append(cmd, "clang");
    cmd_append(cmd, "-std=c11");
    if (release) cmd_append(cmd, "-O3");
    cmd_append(cmd, "-I"SRC);
    cmd_append(cmd, "-Wall");
    cmd_append(cmd, "-Wextra");
    cmd_append(cmd, "-Wno-missing-field-initializers");
    cmd_append(cmd, "-Wno-missing-braces");
    cmd_append(cmd, "-Wno-implicit-fallthrough");
    if (debug) cmd_append(cmd, "-g");
}

bool add_file_for_build(Cmd *cmd, const char *input_path,
        const char *output_path, Option_t option) {
    compiler_set(cmd, option.release, option.debug);
    const char *in = input_path;
    if (option.src) in  = temp_sprintf("%s/%s", SRC, input_path);
    char *out = temp_sprintf("%s/%s", BUILD, output_path);
    int err = nob_needs_rebuild1(out, in);

    if (err < 0) { exit(1); }
    if (!err) {
        nob_log(NOB_INFO, "%s does not need rebuild skipping.", in);
        return true;
    }
    if (option.obj) cmd_append(cmd, "-c");

    if (in) cmd_append(cmd, in);
    cmd_append(cmd, "-o");
    cmd_append(cmd, out);

    if(option.others.count > 0) {
        for(int i = 0; i < option.others.count; i++) {
            cmd_append(cmd, option.others.items[i]);
        }
    }

    return nob_cmd_run(cmd);
}

int main(int argc, char **argv) {
    GO_REBUILD_URSELF(argc, argv);
    if (!nob_mkdir_if_not_exists(BUILD)) goto err;

    Cmd cmd = {0};
    Option_t opt = {
        .debug  = true,
        .src = true,
        .obj  = true,
        .release = false,
        .others = NULL,
    };

    if (!add_file_for_build(&cmd, "frontend/st_ast.c", "st_ast.o", opt)) goto err;
    if (!add_file_for_build(&cmd, "frontend/st_lexer.c", "st_lexer.o", opt)) goto err;
    if (!add_file_for_build(&cmd, "frontend/st_load.c", "st_load.o", opt)) goto err;
    if (!add_file_for_build(&cmd, "frontend/st_module.c", "st_module.o", opt)) goto err;
    if (!add_file_for_build(&cmd, "frontend/st_parser.c", "st_parser.o", opt)) goto err;
    if (!add_file_for_build(&cmd, "frontend/st_semantic.c", "st_semantic.o", opt)) goto err;
    if (!add_file_for_build(&cmd, "frontend/st_types.c", "st_types.o", opt)) goto err;
    if (!add_file_for_build(&cmd, "frontend/comptime/st_comptime.c", "st_comptime.o", opt)) goto err;
    if (!add_file_for_build(&cmd, "frontend/comptime/st_comptime_compile.c", "st_comptime_compile.o", opt)) goto err;
    if (!add_file_for_build(&cmd, "frontend/comptime/st_comptime_native.c", "st_comptime_native.o", opt)) goto err;

    if (!add_file_for_build(&cmd, "utils/st_arena.c", "st_arena.o", opt)) goto err;
    if (!add_file_for_build(&cmd, "utils/st_cli.c", "st_cli.o", opt)) goto err;
    if (!add_file_for_build(&cmd, "utils/st_diagnostic.c", "st_diagnostic.o", opt)) goto err;
    if (!add_file_for_build(&cmd, "utils/st_ht.c", "st_ht.o", opt)) goto err;
    if (!add_file_for_build(&cmd, "utils/st_process.c", "st_process.o", opt)) goto err;
    if (!add_file_for_build(&cmd, "utils/st_srcmap.c", "st_srcmap.o", opt)) goto err;
    if (!add_file_for_build(&cmd, "utils/st_string.c", "st_string.o", opt)) goto err;
    if (!add_file_for_build(&cmd, "utils/st_arena.c", "st_arena.o", opt)) goto err;

#ifndef _WIN32
    if (!add_file_for_build(&cmd, "utils/platform/st_platform_linux.c", "st_platform_linux.o", opt)) goto err;
    if (!add_file_for_build(&cmd, "utils/platform/st_process_linux.c", "st_process_linux.o", opt)) goto err;
#else
    if (!add_file_for_build(&cmd, "utils/platform/st_platform_win32.c", "st_platform_win32.o", opt)) goto err;
    if (!add_file_for_build(&cmd, "utils/platform/st_process_win32.c", "st_process_win32.o", opt)) goto err;
#endif

    if (!add_file_for_build(&cmd, "middle/st_abi.c", "st_abi.o", opt)) goto err;
    if (!add_file_for_build(&cmd, "middle/st_ir.c", "st_ir.o", opt)) goto err;
    if (!add_file_for_build(&cmd, "middle/st_lower.c", "st_lower.o", opt)) goto err;
    if (!add_file_for_build(&cmd, "middle/st_opt.c", "st_opt.o", opt)) goto err;

    if (!add_file_for_build(&cmd, "backend/st_address_sanitizer.c", "st_address_sanitizer.o", opt)) goto err;
    if (!add_file_for_build(&cmd, "backend/st_dwarf.c", "st_dwarf.o", opt)) goto err;
    if (!add_file_for_build(&cmd, "backend/st_nasm.c", "st_nasm.o", opt)) goto err;
#ifndef _WIN32
    if (!add_file_for_build(&cmd, "backend/st_fasm_x86_64_linux.c", "st_fasm.o", opt)) goto err;
#endif

    const char *main_obj = "st_main.o";
    if (!add_file_for_build(&cmd, "st_main.c", main_obj, opt)) goto err;

    Nob_File_Paths files = {0};
    if (!nob_read_entire_dir(BUILD, &files)) goto err;
    for (int i = 0; i < files.count; ++i) {
        if (strcmp("..", files.items[i]) == 0) continue;
        if (strcmp(".", files.items[i]) == 0) continue;
        da_append(&opt.others,
                temp_sprintf("%s/%s", BUILD,files.items[i]));
    }

    da_append(&opt.others, "-lm");
    opt.src = false;
    opt.obj = false;
    if (!add_file_for_build(&cmd, NULL, TARGET, opt)) goto err;

    nob_log(NOB_INFO, "[%s] is built successfully at %s directory\n", TARGET, BUILD);
    return 0;

err:
    return 1;
}
