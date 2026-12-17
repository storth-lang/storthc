fn map(arr: [..]$T, f: fn(x: $T) -> $U) -> [..]$U {
    out : [..]$U;
    i : i64 = 0;
    while i < arr.count {
        array_add(&out, f(arr.items[i]));
        i += 1;
    }
    return out;
}

fn filter_map(arr: [..]$T, f: fn(x: $T) -> Option($U)) -> [..]$U {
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

fn filter(arr: [..]$T, keep: fn(x: $T) -> bool) -> [..]$T {
    out : [..]$T;
    i : i64 = 0;
    while i < arr.count {
        if keep(arr.items[i]) then array_add(&out, arr.items[i]);
        i += 1;
    }
    return out;
}

fn take(arr: [..]$T, n: i64) -> [..]$T {
    out : [..]$T;
    i : i64 = 0;
    while i < arr.count and i < n {
        array_add(&out, arr.items[i]);
        i += 1;
    }
    return out;
}

fn rev(arr: [..]$T) -> [..]$T {
    out : [..]$T;
    i := arr.count;
    while i > 0 {
        i -= 1;
        array_add(&out, arr.items[i]);
    }
    return out;
}

fn sort_with(arr: [..]$T, before: fn(a: $T, b: $T) -> bool) -> [..]$T {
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

fn split(s: string, sep: char) -> []string {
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

struct Iterator {
    array: []$T;
}

impl Iterator {
    fn iterate(arg: []$T) -> Self {
        return { arg };
    }

    fn map(self: *Self, func: fn(a: any) -> any) -> Self {
        temp: [..]$T;
        for s: self.array {
            array_add(&temp, cast($T)func(s));
        }
        return { temp };
    }

    fn collect(self: *Self) -> []$T {
        return self.array;
    }
}

#import "Array";
#import "Core";