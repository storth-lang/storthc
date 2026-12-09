#import "Libc";

struct Counter { n: i64; }

fn for_expansion(c: *Counter, body: #body) {
    i : i64 = 0;
    while i < c.n {
        defer printf("end %d\n", cast(i32) i);
        body(i);
        i += 1;
    }
}

struct Box { a: i64; b: i64; }

fn for_expansion(bx: Box, body: #body) {
    tmp : i64 = bx.a;
    body(tmp, bx.b);
}

pub fn main() -> i32 {
    c : Counter;
    c.n = 4;
    for i: c {
        if i == 1 then continue;
        if i == 3 then break;
        printf("body %d\n", cast(i32) i);
    }
    tmp := 5;
    bx : Box;
    bx.a = 1;
    bx.b = 2;
    for x, y: bx {
        printf("%d %d %d\n", cast(i32) x, cast(i32) y, cast(i32) tmp);
    }
    return 0;
}
