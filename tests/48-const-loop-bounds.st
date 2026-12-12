#import "Libc";

COUNT :: 5;
START :: 2;
STEP :: 3;

enum Level : u8 {
    Low := START;
    Mid := START * STEP;
    High := START * STEP + COUNT;
}

pub fn main() -> i32 {
    total := 0;
    for i: START..COUNT {
        total += i * STEP;
    }
    for i: 0..=COUNT {
        total += 1;
    }
    printf("%d\n", total);
    printf("%d %d %d\n", cast(i32)Level.Low, cast(i32)Level.Mid, cast(i32)Level.High);
    if total > COUNT * STEP {
        printf("above\n");
    } else {
        printf("below\n");
    }
    return 0;
}
