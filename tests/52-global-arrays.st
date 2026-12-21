#import "Io";

struct P { a: i64; }

p: P = {a = 1};
xs: [3]i64 = {1, 2, 3};
names: [3]string = {"d", "e", "f"};

fn main() -> i32 {
    println("{} {} {} {}", p.a, xs[2], names[0], names[2]);
    return 0;
}
