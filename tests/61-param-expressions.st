enum Mode { A; B; }
N :: 2;

struct Array(N: i64, T: Type) { data: [N]T; }
struct Tagged(m: Mode) { x: i64; }

union Small(N: i64, T: Type) { Inline([N]T); One(T); Empty; }
union Plain { Val(i64); Empty; }

fn show(T: Type) { println("{}", T.name); }
fn make() -> Small(4, i64) { return .Empty; }

fn local(T: Type) { println("{} {}", sizeof(Array(3, T)), Array(3, T).name); }

fn main() {
    show(Array(4, i32));
    show(Tagged(.B));
    show(Tagged(Mode.A));
    t : Type = Array(N + 2, i32);
    println("{} {}", t.name, sizeof(Array(8, i64)));
    local(u8);
    local(i64);

    a := Array(2, i32){};
    println("{}", a.data.len);

    u : Small(4, i64) = .Empty;
    v := Small(4, i64).One(5);
    w := Small(2 + 2, i64).Empty;
    println("{} {} {}", u == .Empty, u != .Empty, .Empty == w);
    println("{} {} {}", v == .One, v == .One(5), v == .One(6));
    println("{}", make() == .Empty);

    p : Plain = .Val(1);
    println("{} {}", p == .Val, p == .Empty);
}

#import "Core";
