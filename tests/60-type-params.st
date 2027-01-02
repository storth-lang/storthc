fn zero(T: Type) -> T { x : T; return x; }
fn show(T: Type) { println("{}", T.name); }
fn runtime_name(info: *Type_Info) { println("{}", info.name); }

struct Box($T) { v: T; }

fn main() {
    println("{}", zero(i32));
    show(i64);
    show(Box(i32));
    t : Type = i32;
    runtime_name(t);
}

#import "Core";
