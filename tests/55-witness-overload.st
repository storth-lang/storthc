trait W($T) {
    self = *$T;
    fn write(self: *Self, arg: string, times: i64 = 3) -> i64;
    fn write(self: *Self, arg: []char, times: i64 = 5) -> i64;
    fn write(self: *Self, arg: i64) -> i64;
}

a : i32 = 1;
b : u8 = 2;

first := W(i32) {
    self = &a;
    fn write(self: *Self, arg: string, times: i64 = 3) -> i64 {
        return self.write(arg.ptr[..arg.len]) + self.write(times);
    }
    fn write(self: *Self, arg: []char, times: i64 = 5) -> i64 {
        return cast(i64)arg.len * times;
    }
    fn write(self: *Self, arg: i64) -> i64 {
        return arg * 1000;
    }
};

second := W(u8) {
    self = &b;
    fn write(self: *Self, arg: []char, times: i64 = 5) -> i64 { return 1; }
    fn write(self: *Self, arg: string, times: i64 = 3) -> i64 { return self.write(arg.ptr[..arg.len], times) + 1; }
    fn write(self: *Self, arg: i64) -> i64 { return 9; }
};

fn main() {
    println("{} {} {}", first.write("ab"), first.write("ab", 2), W(i32).write("ab"));
    println("{} {}", second.write("x"), second.write(4));
    defaults();
}

#import "Core";

fn pick(a: i64, k: i64 = 1) -> i64 { return a * k; }
fn pick(a: string, k: i64 = 10) -> i64 { return k; }

fn defaults() {
    println("{} {} {}", pick(3), pick("x"), pick("x", 4));
}
