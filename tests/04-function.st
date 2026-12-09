pub fn find_name_and_reverse(list: []string, want: string) -> (string, bool) {
    fn reverse(name: string) -> string {
        rev : string;
        rev.ptr = allocator.allocate(cast(u32)name.len).unwrap();
        for i: name.len-1..=0 {
            *(rev.ptr + rev.len) = name[i];
            rev.len += 1;
        }
        return rev;
    }
    found := false;
    rev : string;
    for str: list {
        if str == want {
            rev = reverse(str);
            found = !found;
        }
    }

    return rev, found;
}

pub fn main() -> i32 {
    rev, ok := find_name_and_reverse(["Foo", "Bar", "Urmom"], "Foo");
    if !ok then return 1;

    println("Reversed string is {}", rev);
    return 0;
}

#import "Prelude";
#import "Mem";
