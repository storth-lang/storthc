enum Keyword {
    Pub;
    Fn;
    Count;
}

pub fn enum_to_list(e: $T) -> []string {
    println("{}", type_of(e));
    eprint("Type {} is not an enumation\n", e);
    exit(1);
}

pub fn main() -> i8 {
    // @TASK(20261217-201333): How the fuck is Keyword a string????
    list := enum_to_list(Keyword);
    return 0;
}

#import "Core";
#import "Array";
#import "String";
#import "Prelude";
