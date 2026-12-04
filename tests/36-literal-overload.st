#import "Hash";
#import "Libc";
pub fn main() -> i32 {
    a : u32 = hash(7);
    b : u32 = hash(1.5);
    printf("%u %u\n", a, b);
    return 0;
}
