#import "Libc";

SMALL : u8 : 200;
WIDE : i64 : 5000000000;
RATIO : f32 : 0.25;
HALF : f64 : 0.5;
DOUBLED :: SMALL * 2;
MASK : u32 : 0xdeadbeef;
NEGATIVE : i32 : -2147483647;

pub fn main() -> i32 {
    printf("%d %ld\n", cast(i32)SMALL, WIDE);
    printf("%f %f\n", cast(f64)RATIO, HALF);
    printf("%d %u %d\n", cast(i32)DOUBLED, MASK, NEGATIVE);
    return 0;
}
