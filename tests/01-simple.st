fn main() -> i32 {
    printf("Hello world\n");
    return 0;
}

extern fn printf(ft:*char, ...) -> i32;
