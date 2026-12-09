pub fn main() -> i32 {
    {
        xs : []u32 = { 1, 2, 3 };
        for x: xs { print("hello world {}\n", x); }
    }

    {
        xs : [..]u32;
        for it: 0..5 { array_add(&xs, cast(u32)it * 3); }
        for it, x: xs {
            print("Index {} => Value {}\n", it, x);
        }
    }

    return 0;
}

#import "Prelude";
#import "Array";

