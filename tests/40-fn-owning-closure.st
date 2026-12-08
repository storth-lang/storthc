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

    fn collect(self: Self) -> [..]$T {
        out : [..]$T;
        while true {
            r := self.next();
            if r {
                case Some(v) { array_add(&out, v); }
                case None { break; }
            }
        }
        return out;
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

fn make_adder(k: i32) -> fn(x: i32) -> i32 {
    return fn(x: i32) -> i32 |k| { return x + k; };
}

pub fn main() -> i32 {
    xs : [..]i64;
    array_add(&xs, cast(i64) 1, cast(i64) 2, cast(i64) 3);
    doubled := Iterator.iter(xs).map(fn(x: i64) -> i64 { return x * 2; }).collect();
    add5 : fn(x: i32) -> i32 = make_adder(5);
    println("{} {}", doubled.count, add5(10));
    return 0;
}
