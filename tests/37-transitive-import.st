#import "Hash_Table";

fn hash(x: i64) -> u32 { return 1; }   // root's own 'hash' must keep winning

pub fn main() -> i32 {
    t : Table(i64, i64);
    t.set(1, 2);
    println("{} {}", t.len, hash(5));
    return 0;
}
