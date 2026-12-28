#load "socket.st";
#load "socket_type.st";
#load "unistd.st";
#load "dirent.st";
#load "mman.st";
#load "epoll.st";
#load "errno.st";
#load "stat.st";

fn map_errno_value(e: i32) -> string {
    c_strerr := strerror(e);
    return string {
        ptr = c_strerr,
        len = strlen(c_strerr),
    };
}

fn errno() -> string {
    c_strerr := strerror(*__errno_location());
    return string {
        ptr = c_strerr,
        len = strlen(c_strerr),
    };
}

#scope_file
extern fn strlen(c: *char) -> u32;
extern fn printf(fmt: *char, ...) -> i32;
extern fn strerror(__errnum: i32) -> *char;
extern fn abs(fd: i32) -> i32;
