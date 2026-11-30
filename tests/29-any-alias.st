#import "Logger";
#import "Array";

// cast(any) of an lvalue in a loop must reference the element, not a shared temporary.
// Expected: ["1", "2", "33", 44]
pub fn main(args: []string) -> i32 {
    xs_any : [..]any;
    foo : []string = {"1", "2", "33"};

    for i: 0..foo.len {
        array_add(&xs_any, cast(any)foo[i]);
    }
    for i: 0..3 {
        array_add(&xs_any, cast(any)i);
    }

    array_add(&xs_any, cast(any)44);
    println("{}", xs_any);
    array_reset(&xs_any);
    return 0;
}
