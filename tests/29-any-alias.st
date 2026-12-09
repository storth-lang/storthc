pub fn main() -> i32 {
    xs_any : [..]any;
    defer array_reset(&xs_any);
    foo : []string = {"1", "2", "33"};

    for x: foo {
        array_add(&xs_any, cast(any)x);
    }
    for i: 0..3 {
        array_add(&xs_any, cast(any)i);
    }

    array_add(&xs_any, cast(any)44);
    println("{}", xs_any);
    return 0;
}

#import "Prelude";
#import "Array";

