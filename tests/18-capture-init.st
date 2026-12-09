fn apply(f: fn(x: i32) -> i32, v: i32) -> i32 {
    return f(v);
}

fn keep(f: fn(x: i32) -> i32, v: i32) -> i32 {
    return f(v);
}

pub fn main() -> i32 {
    base := 5;
    n := 0;

    f := fn(x: i32) -> i32 |a: i32 = 1, b: i32 = 2| {
        return x * a * b;
    };
    print("f: {}\n", f(10));

    g := fn(x: i32) -> i32 |k := 3, m = 4, base| {
        return x + k + m + base;
    };
    print("g: {}\n", g(1));

    h := fn(x: i32) -> i32 |scale: i32 = base * 2 + 1, &n| {
        n += 1; return x * scale;
    };

    print("h: {}\n", h(2));
    print("n: {}\n", n);

    print("apply: {}\n", apply(fn(x: i32) -> i32 |off: i32 = 100| { return x + off; }, 1));
    print("keep: {}\n", keep(fn(x: i32) -> i32 |off: i32 = 7| { return x + off; }, 1));

    outer := fn(x: i32) -> i32 |a: i32 = 2| {
        inner := fn(y: i32) -> i32 |a, c: i32 = 10| { return y * a + c; };
        return inner(x);
    };
    print("outer: {}\n", outer(4));

    bits := fn(x: i32) -> i32 |mask: i32 = (0xF0 | 0x0F), sh: i32 = (1 | 2)| { return (x & mask) << sh; };
    print("bits: {}\n", bits(1));
    return 0;
}

#import "Prelude";

