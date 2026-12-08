#import "Libc";
#import "Array";
#import "Allocator";
#import "Error";

struct Iterator {
    next : fn() -> Option($T);
}

fn make(arr: [..]$T) -> Iterator($T) {
    idx := cast(*i64) allocator.allocate(sizeof(i64)).unwrap();
    *idx = 0;
    return {
        next = fn() -> Option($T) |arr, idx| {
            if *idx >= arr.count then return .None;
            v := arr.items[*idx];
            *idx += 1;
            return .Some(v);
        }
    };
}

fn for_expansion(it: Iterator($T), body: #body) {
    last : $T;
    while true {
        r := it.next();
        if r {
            case Some(v) { last = v; body(last); }
            case None { break; }
        }
    }
}

fn user_generic(xs: [..]i64, seed: $T) -> $T {
    acc : $T = seed;
    for x: make(xs) {
        acc = acc + cast($T) x;
    }
    return acc;
}

pub fn main() -> i32 {
    xs : [..]i64;
    array_add(&xs, cast(i64) 1, cast(i64) 2, cast(i64) 3);
    a := user_generic(xs, cast(i32) 10);
    b := user_generic(xs, cast(f64) 0.5);
    printf("%d %.1f\n", a, b);
    return 0;
}
