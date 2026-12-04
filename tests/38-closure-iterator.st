#import "Logger";
#import "Array";
#import "Allocator";
#import "Error";

pub struct Iter {
    next: closure() -> Option($T);
}

pub fn iter(arr: [..]$T) -> Iter($T) {
    st := cast(*i64) allocator.allocate(8).unwrap();
    *st = 0;
    return Iter($T) { next = fn() -> Option($T) |arr, st| {
        if *st >= arr.count then return .None;
        v := arr.items[*st];
        *st += 1;
        return .Some(v);
    } };
}

pub fn main() -> i32 {
    xs : [..]i64;
    array_add(&xs, cast(i64) 1, cast(i64) 2, cast(i64) 3);
    it := iter(xs);
    while true {
        r := it.next();
        if r {
            case Some(v) { println("{}", v); }
            case None    { break; }
        }
    }
    return 0;
}
