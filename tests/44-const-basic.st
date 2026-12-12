#import "Libc";

ANSWER :: 42;
NEG :: -7;
PI :: 3.5;
FLAG :: true;
LETTER :: 'q';
LIMIT : i64 : 1000000;

pub fn main() -> i32 {
    printf("%d %d\n", ANSWER, NEG);
    printf("%f %d\n", PI, FLAG);
    printf("%c %ld\n", LETTER, LIMIT);
    return 0;
}
