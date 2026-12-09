struct Op {
    name: string;
    run: fn(a: i32, b: i32) -> i32;
}

fn apply(f: fn(x: i32) -> i32, v: i32) -> i32 {
    return f(v);
}

fn twice(f: fn(x: i32) -> i32, v: i32) -> i32 {
    return f(f(v));
}

fn make_adder() -> fn(x: i32) -> i32 {
    return fn(x: i32) -> i32 { return x + 100; };
}

fn generic_show(v: $T) {
    f := fn(x: i32) -> i32 { return x + 1; };
    print("generic: {}\n", f(cast(i32) v));
}

fn outer() -> i32 {
    fn helper(x: i32) -> i32 { return x * 7; }
    g := fn(x: i32) -> i32 { return x - 1; };
    return helper(g(4));
}

pub fn main() -> i32 {
    dbl := fn(x: i32) -> i32 { return x * 2; };
    print("dbl: {}\n", dbl(21));

    print("apply: {}\n", apply(fn(x: i32) -> i32 { return x + 1; }, 4));
    print("twice: {}\n", twice(dbl, 5));

    print("immediate: {}\n", fn(x: i32) -> i32 { return x * 3; }(3));

    op := Op{ name = "sub", run = fn(a: i32, b: i32) -> i32 { return a - b; } };
    print("struct: {}\n", op.run(10, 3));
    fns : [2]fn(x: i32) -> i32;
    fns[0] = fn(x: i32) -> i32 { return x + 10; };
    fns[1] = fn(x: i32) -> i32 { return x + 20; };
    print("array: {} {}\n", fns[0](1), fns[1](1));

    add100 := make_adder();
    print("returned: {}\n", add100(1));
    nest := fn(x: i32) -> i32 {
        inner := fn(y: i32) -> i32 { return y * y; };
        return inner(x) + 1;
    };
    print("nested: {}\n", nest(5));

    hello := fn() { print("hello from a lambda\n"); };
    hello();
    defer fn() { print("deferred lambda\n"); }();

    print("outer: {}\n", outer());
    generic_show(1);
    generic_show(cast(i64) 2);
    return 0;
}

#import "Prelude";

