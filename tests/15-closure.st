struct Counter {
    hits: i32;
}

fn call_with(f: $F, v: i32) -> i32 {
    return f(v);
}

fn scaled(k: i32, v: i32) -> i32 {
    mul := fn(x: i32) -> i32 |k| { return x * k; };
    return mul(v);
}

fn main() -> i32 {
    a := 10;
    b := 3;
    f := fn(x: i32, a: any, b: any) -> i32 { return x * a + b; };
    print("multi: {}\n", f(2, a, b));
    a = 1000;
    print("copy: {}\n", f(2));

    n := 5;
    inc := fn() -> i32 |&n| { n += 1; return n; };
    print("ref: {} {}\n", inc(), inc());
    print("outer n: {}\n", n);
    n = 100;
    print("ref sees outer: {}\n", inc());

    c := Counter { hits = 0 };
    bump := fn(by: i32) |&c, a| { c.hits += by + a; };
    bump(1);
    bump(2);
    print("struct: {}\n", c.hits);

    print("param: {}\n", scaled(6, 7));
    print("generic: {}\n", call_with(f, 3));
    base := 7;
    outer := fn(x: i32) -> i32 |base| {
        inner := fn(y: i32) -> i32 |base| { return y + base; };
        return inner(x) * 2;
    };
    print("nested: {}\n", outer(1));

    total := 0;
    for i: 0..3 {
        fn(x: i32) |&total, i| { total += x * i; }(10);
    }
    print("loop: {}\n", total);

    fn add_total(x: i32) -> i32 |&total| { return total + x; }
    print("named: {}\n", add_total(1));

    fn triple(x: i32) -> i32 { return x * 3; }
    print("sibling: {}\n", fn(x: i32) -> i32 { return triple(x) + 1; }(4));
    return 0;
}

#import "Core";
