#import "Hash_Table";
#import "Libc";

struct P { x: i32; y: i32; }

pub fn main() -> i32 {
    a := P{1, 2};
    b := P{1, 2};
    c := P{1, 3};
    printf("%d %d %d\n", a == b, a == c, a != c);
    t : Table(P, i32);
    t.set(P{1, 2}, 3);
    printf("%d\n", t.contains(P{1, 2}));
    return 0;
}
