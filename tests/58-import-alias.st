struct Color #pack {
    r: u8;
    g: u8;
    b: u8;
    a: u8;
}

struct Bar {
    x: using Color;
}

fn main() {
    sb : text.String_Builder;
    sb.append(cast(char)65);
    for member : type_info(Bar).members {
        std.println("{}", member);
    }
    std.println("{}", sb.to_string());
}

alias std = #import "Core";
alias text = #import "String";
