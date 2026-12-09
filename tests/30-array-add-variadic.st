pub fn main() -> i32 {
    xs : [..]i32;
    defer array_reset(&xs);
    array_add(&xs, 1);
    array_add(&xs, 2, 3, 4);
    array_add(&xs);
    ys := [10, 20];
    array_add(&xs, ...ys);

    a : [..]any;
    defer array_reset(&a);
    s : []string = {"a", "b"};
    array_add(&a, cast(any)s[0], cast(any)s[1],
              cast(any)7);
    println("{} {}", xs, a);
    return 0;
}

#import "Prelude";
#import "Array";

