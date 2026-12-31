fn main(args: []string) -> i32 {
    COMPILER_PATH :: "../build/storthc";

    str := "build";
    run := false;
    file := "main.st";
    cmd := [ COMPILER_PATH,
        "build",
        "--import_dir",
        "..",
        "--quiet",
        file,
        "-o",
        "stage0"
    ];
    println("{}", cmd);
    if !run_process(cmd) {
        return 1;
    }

    {
        if run {
            cmd := ["./stage0", file];
            run_process(cmd);
        }
    }
    return 0;
}


#import "Process";
#import "Core";
#import "Io";
