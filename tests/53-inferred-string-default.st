#import "Io";

fn id(v: i64, m := "") -> i64 { println("v={} m=[{}]", v, m); return v; }

fn main() -> i32 {
    id(97);
    id(98, "ab");
    c: Option(i64) = .Some(5);
    println("{}", c.unwrap());
    println("{}", c.unwrap("msg"));
    return 0;
}
