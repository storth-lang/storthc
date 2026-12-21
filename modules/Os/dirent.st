_DIRENT_H :: 1;
_DIRENT_MATCHES_DIRENT64 :: 1;
PTHREAD_STACK_MIN :: 16384;
MAXNAMLEN :: 255;
DT_UNKNOWN :: 0;
DT_FIFO :: 1;
DT_CHR :: 2;
DT_DIR :: 4;
DT_BLK :: 6;
DT_REG :: 8;
DT_LNK :: 10;
DT_SOCK :: 12;
DT_WHT :: 14;

using DIR *void;
struct dirent {
    d_ino: u64;
    d_off: i64;
    d_reclen: u16;
    d_type: u8;
    d_name: [256]char;
}

extern fn closedir(__dirp: *DIR) -> i32;

extern fn opendir(__name: *char) -> *DIR;

extern fn fdopendir(__fd: i32) -> *DIR;

extern fn readdir(__dirp: *DIR) -> *dirent;

extern fn readdir_r(__dirp: *DIR, __entry: *dirent, __result: **dirent) -> i32;

extern fn rewinddir(__dirp: *DIR) -> void;

extern fn seekdir(__dirp: *DIR, __pos: i64) -> void;

extern fn telldir(__dirp: *DIR) -> i64;

extern fn dirfd(__dirp: *DIR) -> i32;

extern fn scandir(__dir: *char, __namelist: ***dirent, __selector: *fn(a0: *dirent) -> i32, __cmp: *fn(a0: **dirent, a1: **dirent) -> i32) -> i32;

extern fn alphasort(__e1: **dirent, __e2: **dirent) -> i32;

extern fn getdirentries(__fd: i32, __buf: *char, __nbytes: u64, __basep: *i64) -> i64;
