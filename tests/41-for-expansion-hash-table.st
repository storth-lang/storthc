#import "Hash_Table";
#import "Libc";

pub fn find_value(t: *Table(i64, i64), want: i64) -> i64 {
    for k, v: t {
        if v == want then return k;
    }
    return -1;
}

pub fn main() -> i32 {
    t : Table(i64, i64);
    for i: 0..10 { t.set(cast(i64) i, cast(i64) i * 3); }
    t.remove(cast(i64) 4);

    total : i64 = 0;
    count : i64 = 0;
    for k, v: t {
        if k == 7 then continue;
        total += v;
        count += 1;
    }
    printf("total=%d count=%d\n", cast(i32) total, cast(i32) count);

    seen : i64 = 0;
    for k, v: t {
        seen += 1;
        if seen == 3 then break;
    }
    printf("seen=%d\n", cast(i32) seen);

    for k: t {
        total += k;
    }
    printf("total2=%d\n", cast(i32) total);

    printf("find=%d none=%d\n", cast(i32) find_value(&t, 15), cast(i32) find_value(&t, 1000));
    return 0;
}
