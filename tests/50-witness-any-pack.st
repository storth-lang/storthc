struct Sink {
    seen: i32;
}

trait Logger($E) {
    self = *$E;
    fn log(self: *Self, tag: string, args: any...) -> void;
}

sink_log := Logger(Sink) {
    fn log(self: *Self, tag: string, args: any...) -> void {
        self.seen += cast(i32)args.len;
        println("{} {}", tag, args.len);
    }
};

fn make(s: *Sink) -> Logger {
    l := sink_log;
    l.self = s;
    return l;
}

fn main() -> i32 {
    s : Sink;
    l := make(&s);
    l.log("zero");
    l.log("one", 1);
    l.log("three", 1, "x", 2.5);
    println("{}", s.seen);
    return 0;
}

#import "Prelude";
