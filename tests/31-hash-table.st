#import "Hash_Table";
#import "Libc";

struct P { x: i32; y: i32; }

pub fn main() -> i32 {
    ti : Table(i64, i64);
    for k: 0..100 { ti.set(cast(i64) k, cast(i64) k * 2); }
    ti.remove(cast(i64) 5);
    printf("len=%d has5=%d has6=%d\n", cast(i32) ti.len, ti.contains(cast(i64) 5), ti.contains(cast(i64) 6));

    ts : Table(string, i64);
    ts.set("a", 1);
    ts.set("b", 2);
    r := ts.get("b");
    if r { case Some(v) { printf("b=%d\n", cast(i32) v); } case None { printf("none\n"); } }


    tl : Table(i64, i64);
    tl.init();
    tl.hash_fn = fn(k: i64) -> u32 { return cast(u32) (k % 7); };
    tl.cmp_fn  = fn(a: i64, b: i64) -> bool { return a == b; };
    tl.set(14, 1);
    tl.set(21, 2);

    sum : i64 = 0;
    ti.for_each(fn(k: i64, v: i64) |&sum| { sum += v; });
    printf("sum=%d\n", cast(i32) sum);
    return 0;
}
