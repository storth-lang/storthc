struct Holder {
    allocator : Allocator;
    data : *char;
}

fn grow(h: *Holder, n: u32) {
    h.data = h.allocator.reallocate(h.data, n).unwrap();
}

pub fn main() -> i32 {
    h := Holder { allocator, null };
    grow(&h, 2);
    h.data[0] = cast(char)65;
    h.data[1] = cast(char)0;
    println("{}\n", h.data);
    return 0;
}

#import "Prelude";
#import "Mem";

