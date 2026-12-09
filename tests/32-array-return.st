// TASK(20261205-162517): This does not work
fn pair(a: i64, b: i64) -> [2]i64 {
    return {a * 2, b * 2};
}

pub fn main() -> i32 {
    r := pair(3, 4);
    println("{} {}", r[0], r[1]);
    println("{}", pair(5, 6)[1]);
    return 0;
}

#import "Prelude";

