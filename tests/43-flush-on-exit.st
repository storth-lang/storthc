pub fn main() -> i32 {
    printf("no newline, still flushed");
    return 0;
}

extern fn printf(fmt: *char, ...) -> i32 ;
