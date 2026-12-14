pub fn run_process(argv: []string) -> bool {
    pid: i32 = fork();
    if (pid == 0) {
        c_arg: [1024]*char;
        c_argv: [1024]*char;

        if argv.len == 0 or argv.len >= 1024 then exit(1);
        length := cast(u32)argv.len;

        for i: 0..length {
            arg_len := cast(u32)argv[i].len;
            c_arg[i] = allocator.allocate(arg_len + 1).unwrap();
            c_argv[i] = cstr(argv[i]);
        }
        execvp(c_argv[0], &c_argv[0]);
        exit(1);
    } else {
        if (pid > 0) {
            status: i32;
            waitpid(pid, &status, 0);
            if (((status & 127) == 0) && (((status & 65280) >> 8) == 0)) {
                return true;
            }
        }
    }
    return false;
}

#import "Mem";
#import "Os";
