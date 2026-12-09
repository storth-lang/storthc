pub fn main() -> i32 {
    xs : [10]i64;
    for it, &x: xs {
        *x = it * 2;
    }
    print("{}\n", xs);

    return 0;
}

#import "Prelude";

