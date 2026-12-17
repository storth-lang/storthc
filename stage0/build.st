#!/usr/bin/env ../build/storthc

pub fn main(args: []string) -> i32 {
    COMPILER_PATH :: "../build/storthc";

    rebuild(args);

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
        "stage0"
    ];
    println("{}", cmd);
    process := run_process(cmd);
    return 0;
}


#import "Process";
#import "Prelude";
#import "Io";
