pub fn map(arr: [..]$T, f: fn(x: $T) -> $U) -> [..]$U {
    out : [..]$U;
    i : i64 = 0;
    while i < arr.count {
        array_add(&out, f(arr.items[i]));
        i += 1;
    }
    return out;
}

pub fn filter_map(arr: [..]$T, f: fn(x: $T) -> Option($U)) -> [..]$U {
    out : [..]$U;
    i : i64 = 0;
    while i < arr.count {
        r := f(arr.items[i]);
        if r {
            case Some(v) { array_add(&out, v); }
            case None    { }
        }
        i += 1;
    }
    return out;
}

pub fn filter(arr: [..]$T, keep: fn(x: $T) -> bool) -> [..]$T {
    out : [..]$T;
    i : i64 = 0;
    while i < arr.count {
        if keep(arr.items[i]) then array_add(&out, arr.items[i]);
        i += 1;
    }
    return out;
}

pub fn take(arr: [..]$T, n: i64) -> [..]$T {
    out : [..]$T;
    i : i64 = 0;
    while i < arr.count and i < n {
        array_add(&out, arr.items[i]);
        i += 1;
    }
    return out;
}

pub fn rev(arr: [..]$T) -> [..]$T {
    out : [..]$T;
    i := arr.count;
    while i > 0 {
        i -= 1;
        array_add(&out, arr.items[i]);
    }
    return out;
}

pub fn sort_with(arr: [..]$T, before: fn(a: $T, b: $T) -> bool) -> [..]$T {
    out : [..]$T;
    i : i64 = 0;
    while i < arr.count {
        array_add(&out, arr.items[i]);
        j := i;
        while j > 0 and before(out.items[j], out.items[j - 1]) {
            t := out.items[j];
            out.items[j] = out.items[j - 1];
            out.items[j - 1] = t;
            j -= 1;
        }
        i += 1;
    }
    return out;
}

pub fn split(s: string, sep: char) -> [..]string {
    out : [..]string;
    start : i64 = 0;
    i : i64 = 0;
    while i < s.len {
        if s.ptr[i] == sep {
            array_add(&out, string { ptr = s.ptr + start, len = i - start });
            start = i + 1;
        }
        i += 1;
    }
    if start < s.len then array_add(&out, string { ptr = s.ptr + start, len = s.len - start });
    return out;
}

pub fn parse_int(s: string) -> Option(i64) {
    if s.len == 0 then return .None;
    neg := false;
    i : i64 = 0;
    if s.ptr[0] == '-' {
        neg = true;
        i = 1;
        if s.len == 1 then return .None;
    }
    n : i64 = 0;
    while i < s.len {
        c := s.ptr[i];
        if c < '0' or c > '9' then return .None;
        n = n * 10 + (cast(i64) c - 48);
        i += 1;
    }
    if neg then n = 0 - n;
    return .Some(n);
}

#import "Array";
#import "Error";
