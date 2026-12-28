
UTIME_NOW :: 1073741823;
UTIME_OMIT :: 1073741822;
S_IFMT :: 61440;
S_IFDIR :: 16384;
S_IFCHR :: 8192;
S_IFBLK :: 24576;
S_IFREG :: 32768;
S_IFIFO :: 4096;
S_IFLNK :: 40960;
S_IFSOCK :: 49152;
S_ISUID :: 2048;
S_ISGID :: 1024;
S_ISVTX :: 512;
S_IRUSR :: 256;
S_IWUSR :: 128;
S_IXUSR :: 64;
S_IRWXU :: 448;
S_IREAD :: 256;
S_IWRITE :: 128;
S_IEXEC :: 64;
S_IRGRP :: 32;
S_IWGRP :: 16;
S_IXGRP :: 8;
S_IRWXG :: 56;
S_IROTH :: 4;
S_IWOTH :: 2;
S_IXOTH :: 1;
S_IRWXO :: 7;
ACCESSPERMS :: 511;
ALLPERMS :: 4095;
DEFFILEMODE :: 438;
S_BLKSIZE :: 512;

struct stat {
    st_dev: u64;
    st_ino: u64;
    st_nlink: u64;
    st_mode: u32;
    st_uid: u32;
    st_gid: u32;
    __pad0: i32;
    st_rdev: u64;
    st_size: i64;
    st_blksize: i64;
    st_blocks: i64;
    st_atim: timespec;
    st_mtim: timespec;
    st_ctim: timespec;
    __glibc_reserved: [3]i64;
}

extern fn stat(__file: *char, __buf: *stat) -> i32;

extern fn fstat(__fd: i32, __buf: *stat) -> i32;

extern fn fstatat(__fd: i32, __file: *char, __buf: *stat, __flag: i32) -> i32;

extern fn lstat(__file: *char, __buf: *stat) -> i32;

extern fn chmod(__file: *char, __mode: u32) -> i32;

extern fn lchmod(__file: *char, __mode: u32) -> i32;

extern fn fchmod(__fd: i32, __mode: u32) -> i32;

extern fn fchmodat(__fd: i32, __file: *char, __mode: u32, __flag: i32) -> i32;

extern fn umask(__mask: u32) -> u32;

extern fn mkdir(__path: *char, __mode: u32) -> i32;

extern fn mkdirat(__fd: i32, __path: *char, __mode: u32) -> i32;

extern fn mknod(__path: *char, __mode: u32, __dev: u64) -> i32;

extern fn mknodat(__fd: i32, __path: *char, __mode: u32, __dev: u64) -> i32;

extern fn mkfifo(__path: *char, __mode: u32) -> i32;

extern fn mkfifoat(__fd: i32, __path: *char, __mode: u32) -> i32;

extern fn utimensat(__fd: i32, __path: *char, __times: *timespec, __flags: i32) -> i32;

extern fn futimens(__fd: i32, __times: *timespec) -> i32;

fn S_ISDIR(mode: $T0) -> bool {
    return ((cast(i64) mode & 61440) == 16384);
}

fn S_ISCHR(mode: $T0) -> bool {
    return ((cast(i64) mode & 61440) == 8192);
}

fn S_ISBLK(mode: $T0) -> bool {
    return ((cast(i64) mode & 61440) == 24576);
}

fn S_ISREG(mode: $T0) -> bool {
    return ((cast(i64) mode & 61440) == 32768);
}

fn S_ISFIFO(mode: $T0) -> bool {
    return ((cast(i64) mode & 61440) == 4096);
}

fn S_ISLNK(mode: $T0) -> bool {
    return ((cast(i64) mode & 61440) == 40960);
}

fn S_ISSOCK(mode: $T0) -> bool {
    return ((cast(i64) mode & 61440) == 49152);
}

