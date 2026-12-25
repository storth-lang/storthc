
_SYS_MMAN_H :: 1;
MAP_32BIT :: 64;
MAP_ABOVE4G :: 128;
SHADOW_STACK_SET_TOKEN :: 1;
MAP_GROWSDOWN :: 256;
MAP_DENYWRITE :: 2048;
MAP_EXECUTABLE :: 4096;
MAP_LOCKED :: 8192;
MAP_NORESERVE :: 16384;
MAP_POPULATE :: 32768;
MAP_NONBLOCK :: 65536;
MAP_STACK :: 131072;
MAP_HUGETLB :: 262144;
MAP_SYNC :: 524288;
MAP_FIXED_NOREPLACE :: 1048576;
PROT_READ :: 1;
PROT_WRITE :: 2;
PROT_EXEC :: 4;
PROT_NONE :: 0;
PROT_GROWSDOWN :: 16777216;
PROT_GROWSUP :: 33554432;
MAP_SHARED :: 1;
MAP_PRIVATE :: 2;
MAP_SHARED_VALIDATE :: 3;
MAP_DROPPABLE :: 8;
MAP_TYPE :: 15;
MAP_FIXED :: 16;
MAP_FILE :: 0;
MAP_ANONYMOUS :: 32;
MAP_ANON :: 32;
MAP_HUGE_SHIFT :: 26;
MAP_HUGE_MASK :: 63;
MAP_HUGE_16KB :: 939524096;
MAP_HUGE_64KB :: 1073741824;
MAP_HUGE_512KB :: 1275068416;
MAP_HUGE_1MB :: 1342177280;
MAP_HUGE_2MB :: 1409286144;
MAP_HUGE_8MB :: 1543503872;
MAP_HUGE_16MB :: 1610612736;
MAP_HUGE_32MB :: 1677721600;
MAP_HUGE_256MB :: 1879048192;
MAP_HUGE_512MB :: 1946157056;
MAP_HUGE_1GB :: 2013265920;
MAP_HUGE_2GB :: 2080374784;
MAP_HUGE_16GB :: cast(u32) 2281701376;
MS_ASYNC :: 1;
MS_SYNC :: 4;
MS_INVALIDATE :: 2;
MADV_NORMAL :: 0;
MADV_RANDOM :: 1;
MADV_SEQUENTIAL :: 2;
MADV_WILLNEED :: 3;
MADV_DONTNEED :: 4;
MADV_FREE :: 8;
MADV_REMOVE :: 9;
MADV_DONTFORK :: 10;
MADV_DOFORK :: 11;
MADV_MERGEABLE :: 12;
MADV_UNMERGEABLE :: 13;
MADV_HUGEPAGE :: 14;
MADV_NOHUGEPAGE :: 15;
MADV_DONTDUMP :: 16;
MADV_DODUMP :: 17;
MADV_WIPEONFORK :: 18;
MADV_KEEPONFORK :: 19;
MADV_COLD :: 20;
MADV_PAGEOUT :: 21;
MADV_POPULATE_READ :: 22;
MADV_POPULATE_WRITE :: 23;
MADV_DONTNEED_LOCKED :: 24;
MADV_COLLAPSE :: 25;
MADV_HWPOISON :: 100;
MADV_GUARD_INSTALL :: 102;
MADV_GUARD_REMOVE :: 103;
POSIX_MADV_NORMAL :: 0;
POSIX_MADV_RANDOM :: 1;
POSIX_MADV_SEQUENTIAL :: 2;
POSIX_MADV_WILLNEED :: 3;
POSIX_MADV_DONTNEED :: 4;
MCL_CURRENT :: 1;
MCL_FUTURE :: 2;
MCL_ONFAULT :: 4;
MAP_FAILED :: -1;

extern fn mmap(__addr: *void, __len: u64, __prot: i32, __flags: i32, __fd: i32, __offset: i64) -> *void;

extern fn munmap(__addr: *void, __len: u64) -> i32;

extern fn mprotect(__addr: *void, __len: u64, __prot: i32) -> i32;

extern fn msync(__addr: *void, __len: u64, __flags: i32) -> i32;

extern fn madvise(__addr: *void, __len: u64, __advice: i32) -> i32;

extern fn posix_madvise(__addr: *void, __len: u64, __advice: i32) -> i32;

extern fn mlock(__addr: *void, __len: u64) -> i32;

extern fn munlock(__addr: *void, __len: u64) -> i32;

extern fn mlockall(__flags: i32) -> i32;

extern fn munlockall() -> i32;

extern fn mincore(__start: *void, __len: u64, __vec: *u8) -> i32;

extern fn shm_open(__name: *char, __oflag: i32, __mode: u32) -> i32;

extern fn shm_unlink(__name: *char) -> i32;

