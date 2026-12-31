#import "Core";
#import "Mem";
#import "String";

fn fill(n: i64) -> i64 {
    sb : String_Builder;
    for i: 0..n {
        sb.append(cast(char)(cast(i64)'a' + i % 26));
    }
    text := sb.to_string();
    bad : i64 = 0;
    for i: 0..text.len {
        if text[i] != cast(char)(cast(i64)'a' + i % 26) { bad += 1; }
    }
    return cast(i64)text.len - bad;
}

fn main() {
    before := allocator;

    pool := Flat_Pool.init();
    defer pool.deinit();
    set_allocator(pool.as_allocator());
    a := fill(20000);
    word := "cloned";
    copy := allocator.clone(word.ptr, cast(u32)word.len);
    set_allocator(before);
    println("{} {}", a, to_string(copy));

    temp := Temp_Allocator.init(size = 1024 * 1024);
    defer temp.deinit();
    set_allocator(temp.as_allocator());
    b := fill(20000);
    set_allocator(before);
    println("{}", b);
}
