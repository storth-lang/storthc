// Every run of decimal digits in `s` as a non-negative integer.
pub fn parse_ints(s: string) -> [..]i64 {
    out : [..]i64;
    cur : i64 = 0;
    in_num := false;
    for ch: s {
        if ch >= '0' and ch <= '9' {
            cur = cur * 10 + (cast(i64) ch - 48);
            in_num = true;
        } else if in_num {
            array_push(&out, cur);
            cur = 0;
            in_num = false;
        }
    }
    if in_num then array_push(&out, cur);
    return out;
}

#import "Array";
