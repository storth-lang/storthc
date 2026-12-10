pub fn main() -> i32 {
    _, ok := dir.read("../.");
    if !ok then return -1;
    return 0;
}

#import "Io";
