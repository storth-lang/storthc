#import "Prelude";

struct V2 { x: i64; y: i64; }

impl V2 {
    fn operator +(self: V2, o: V2) -> V2 { return V2{self.x + o.x, self.y + o.y}; }
    fn operator -(self: V2) -> V2 { return V2{0 - self.x, 0 - self.y}; }
    fn operator !(self: V2) -> bool { return self.x == 0 and self.y == 0; }
}

fn operator -(a: V2, b: V2) -> V2 { return V2{a.x - b.x, a.y - b.y}; }
fn operator ==(a: V2, b: V2) -> bool { return a.x == b.x and a.y == b.y; }
fn operator <(a: V2, b: V2) -> bool { return a.x < b.x; }
fn operator >=(a: V2, b: V2) -> bool { return a.y >= b.y; }

struct Grid { cells: [4]i64; }
impl Grid {
    fn operator [](self: *Grid, i: i64) -> *i64 { return &self.cells[i]; }
}

pub fn main() -> i32 {
    a := V2{1, 2};
    b := V2{3, 4};
    c := a + b;
    d := b - a;
    e := -a;
    a += b;
    g : Grid;
    g[1] = 7;
    g[2] += 5;
    z := V2{0, 0};
    println("{} {} {} {} {} {} {} {}", c.x, d.y, e.x, a.x, g[1], g[2], a != b, !z);
    if a < b or a > b or a <= b or a >= b { println("cmp ok"); }
    return 0;
}
