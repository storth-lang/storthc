#import "Libc";

BASE :: 10;
SHIFTED :: 1 << 4;
MASKED :: 0xff & 0x3c;
ORED :: 0x0f | 0xf0;
MIXED :: (BASE + 2) * 3 - 4 / 2;
MODULO :: 17 % 5;
BIG :: BASE * BASE * BASE;
FRACTION :: 1.5 * 2.0;
SIZE_OF_I32 :: sizeof(i32);

pub fn main() -> i32 {
    printf("%d %d %d %d\n", SHIFTED, MASKED, ORED, MIXED);
    printf("%d %d %f\n", MODULO, BIG, FRACTION);
    printf("%ld\n", cast(i64)SIZE_OF_I32);
    return 0;
}
