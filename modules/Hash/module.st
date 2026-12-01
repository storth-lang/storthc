// Generic hashing for the standard library.
//
//   hash(x)  -> u32   works for ints, bool, char, floats, strings, slices,
//                     pointers, and falls back to hashing the raw bytes of any
//                     other (plain data) type.
//
// Overload your own type by adding `fn hash(key: MyType) -> u32` in your code
// or hand a lambda to a Table (see Hash_Table).

pub fn mix32(x: u32) -> u32 {
    h := x;
    h = h ^ (h >> 16);
    h = h * 2246822507;
    h = h ^ (h >> 13);
    h = h * 3266489909;
    h = h ^ (h >> 16);
    return h;
}

pub fn mix64(x: u64) -> u32 {
    h := x;
    h = (h ^ (h >> 33)) * 18397679294719823053;
    h = (h ^ (h >> 33)) * 14181476777654086739;
    h = h ^ (h >> 33);
    return cast(u32) h;
}

pub fn hash_combine(a: u32, b: u32) -> u32 {
    return a ^ (b + 2654435769 + (a << 6) + (a >> 2));
}

// FNV-1a over raw memory.
pub fn hash_bytes(data: *void, n: u64) -> u32 {
    h : u32 = 2166136261;
    p := cast(*u8) data;
    i : u64 = 0;
    while i < n {
        h = (h ^ cast(u32) p[i]) * 16777619;
        i += 1;
    }
    return h;
}

pub fn hash(key: i8) -> u32 {
    return mix32(cast(u32) key);
}

pub fn hash(key: i16) -> u32 {
    return mix32(cast(u32) key);
}

pub fn hash(key: i32) -> u32 {
    return mix32(cast(u32) key);
}

pub fn hash(key: u8) -> u32 {
    return mix32(cast(u32) key);
}

pub fn hash(key: u16) -> u32 {
    return mix32(cast(u32) key);
}

pub fn hash(key: u32) -> u32 {
    return mix32(cast(u32) key);
}

pub fn hash(key: bool) -> u32 {
    return mix32(cast(u32) key);
}

pub fn hash(key: char) -> u32 {
    return mix32(cast(u32) key);
}

pub fn hash(key: i64) -> u32 {
    return mix64(cast(u64) key);
}

pub fn hash(key: u64) -> u32 {
    return mix64(cast(u64) key);
}

pub fn hash(key: f32) -> u32 {
    k := key;
    return hash_bytes(cast(*void) &k, cast(u64) sizeof(f32));
}

pub fn hash(key: f64) -> u32 {
    k := key;
    return hash_bytes(cast(*void) &k, cast(u64) sizeof(f64));
}

pub fn hash(key: string) -> u32 {
    return hash_bytes(cast(*void) key.ptr, cast(u64) key.len);
}

pub fn hash(key: *void) -> u32 {
    return mix64(cast(u64) key);
}

pub fn hash(key: $T) -> u32 {
    k := key;
    return hash_bytes(cast(*void) &k, cast(u64) sizeof($T));
}
