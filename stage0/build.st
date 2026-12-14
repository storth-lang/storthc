pub fn main() -> i32 {
    COMPILER_PATH :: "../build/storthc";
    BUILD_DIR :: "build";
    if !dir.create(BUILD_DIR) then return 1;
    str := "build";
    run := !false;
    if run then str = "run";
    file := "main.st";
    cmd := [ COMPILER_PATH,
        str,
        file,
        "--import_dir",
        "..",
        "--quiet",
        "-o",
        format("{}/{}", BUILD_DIR, "strothc-stage0")
    ];
    println("{}", cmd);
    process := run_process(cmd);
    return 0;
}


#import "Process";
#import "Prelude";
#import "Io";
