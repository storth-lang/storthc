fn main() -> i32 {
    _, ok := dir.read("../.");
    if !ok { return -1; }
    return 0;
}

#import "Io";
