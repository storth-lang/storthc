#import "Core";
#import "Io";
struct Color #pack {
    r: u8;
    g: u8;
    b: u8;
    a: u8;
}

impl Color {
    fn assign(self: using *Self, slice: [4]u8) {
        r = slice[0];
        g = slice[1];
        b = slice[2];
        a = slice[3];
    }
}

fn foo() -> Color {
    return {0, 0, 255, 255};
}

struct Bar {
    x: using Color;
}

struct Outer {
    inner: using Bar;
    n: i64;
}

alias cock = fn (x: i32, y: i32) -> i32;
alias dick = fn (x: i32, y: i32) -> i32;
alias Paint = Color;

fn add(x: i32, y: i32) -> i32 {
    return x + y;
}

fn apply(f: dick, a: i32, b: i32) -> i32 {
    return f(a, b);
}

fn show(c: using Color) {
    print("{} {} {} {}\n", r, g, b, a);
}

struct Ops {
    op: cock;
}

fn main() {
    {
        x := Color{};
        using x;
        r = 255;
        g = 254;
        b = 253;
        a = 252;
        r -= 1;
        p := &g;
        *p = 7;
    }

    c: Paint = foo();
    show(c);
    arr: [4]u8;
    arr[0] = 1;
    arr[1] = 2;
    arr[2] = 3;
    arr[3] = 4;
    c.assign(arr);
    show(c);

    bar: Bar;
    bar.r = 9;
    bar.a += 3;
    print("{} {} {}\n", bar.r, bar.x.r, bar.a);

    o: Outer;
    o.g = 5;
    using o;
    g += 1;
    n = 42;
    print("{} {} {}\n", o.inner.x.g, o.n, g);

    f: cock = add;
    h: dick = f;
    ops: Ops;
    using ops;
    op = h;
    print("{} {}\n", apply(f, 2, 3), op(10, 20));
}
