#import "Io";

struct S { n: i64; }

fn apply(s: *S, f: fn(p: *S) -> void) { f(s); }

impl S {
    fn go(self: *Self, out: *i64) {
        apply(self, fn(p: *S) |out| { *out = p.n; });
    }
}

fn main() -> i32 {
    s: S;
    s.n = 5;
    x: i64 = 0;
    s.go(&x);
    println("{}", x);
    return 0;
}
