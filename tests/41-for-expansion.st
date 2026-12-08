#import "Logger";
#import "Array";
#import "Allocator";
#import "Error";

pub struct Iterator {
    next : fn() -> Option($T);
}

pub impl Iterator {
    fn map(self: Self, f: fn(x: $T) -> $U) -> Iterator($U) {
        src := cast(*Iterator($T)) allocator.allocate(sizeof(Iterator($T))).unwrap();
        *src = self;
        return {
            next = fn() -> Option($U) |src, f| {
                r := src.next();
                if r {
                    case Some(v) { return .Some(f(v)); }
                    case None    { return .None; }
                }
            }
        };
    }

    fn iter(arr: [..]$T) -> Iterator($T) {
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
}

fn for_expansion(it: Iterator($T), body: #body) {
    while true {
        r := it.next();
        if r {
            case Some(v) { body(v); }
            case None { break; }
        }
    }
}

fn first_over(xs: [..]i64, limit: i64) -> i64 {
    for x: Iterator.iter(xs) {
        if x > limit then return x;
    }
    return -1;
}

pub fn main() -> i32 {
    xs : [..]i64;
    array_add(&xs, cast(i64) 1, cast(i64) 2, cast(i64) 3, cast(i64) 4, cast(i64) 5);

    acc : i64 = 0;
    for x: Iterator.iter(xs) {
        if x == 2 then continue;
        if x == 5 then break;
        acc += x;
    }
    println("acc {}", acc);

    v := 100;
    for x: Iterator.iter(xs).map(fn(x: i64) -> i64 { return x * 10; }) {
        println("{} {}", v, x);
    }

    total : i64 = 0;
    for a: Iterator.iter(xs) {
        for b: Iterator.iter(xs) {
            if b > a then break;
            total += 1;
        }
    }
    println("pairs {}", total);
    println("first {} {}", first_over(xs, 3), first_over(xs, 9));
    return 0;
}
