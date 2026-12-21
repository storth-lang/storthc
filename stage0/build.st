fn main(args: []string) -> i32 {
    COMPILER_PATH :: "../build/storthc";

    str := "build";
    run := false;
    if run then str = "run";
    file := "main.st";
    cmd := [ COMPILER_PATH,
        str,
        file,
        "--import_dir",
        "..",
        "--quiet",
        "-o",
        "stage0"
    ];
    println("{}", cmd);
    run_process(cmd);

    {
        cmd := ["./stage0", file];
        run_process(cmd);
    }
    return 0;
}


#import "Process";
#import "Prelude";
#import "Io";
