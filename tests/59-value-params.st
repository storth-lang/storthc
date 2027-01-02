enum Overflow { Drop; Wrap; }
N_DEFAULT :: 3;

struct Array(N: i64, T: Type) {
    data: [N]T;
    len: i64;
}

impl Array {
    fn append(self: using *Self, val: T) -> bool {
        if len == N { return false; }
        data[len] = val;
        len += 1;
        return true;
    }
    fn cap(self: *Self) -> i64 { return N; }
}

struct Ring(N: i64, mode: Overflow, checked: bool) {
    data: [N * 2]u8;
}

impl Ring {
    fn describe(self: *Self) {
        if mode == .Wrap { println("wrap {} {}", N, checked); }
        else { println("drop {} {}", N, checked); }
    }
}

union Small(N: i64, T: Type_Info) {
    Inline([N]T);
    Empty;
}

fn attach(left: Array($A, $T), right: Array($B, T)) -> Array(A + B, T) {
    result : Array(A + B, T);
    result.len = 0;
    for i: 0..left.len  { result.append(left.data[i]); }
    for i: 0..right.len { result.append(right.data[i]); }
    return result;
}

fn main() {
    a : Array(2, i32);
    b : Array(N_DEFAULT, i32);
    a.len = 0; b.len = 0;
    a.append(1); a.append(2);
    println("{}", a.append(9));
    b.append(3);
    c := attach(a, b);
    println("{} {} {}", c.len, c.cap(), c.data[2]);
    d : Array(1 + 1, i32) = a;
    println("{} {}", d.cap(), d.data.len);
    r : Ring(4, .Wrap, true);
    s : Ring(2, Overflow.Drop, false);
    r.describe();
    s.describe();
    u : Small(4, i64) = .Empty;
    println("{} {}", r.data.len, s.data.len);
}

#import "Core";
