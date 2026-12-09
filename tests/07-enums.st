enum Color {
    Red,
    Green,
    Yellow,
}

enum_flag Permission : u8 {
    Read,
    Write,
}

fn print_color(color: Color) {
    print("Color is =>");

    if color {
        case .Red then print("Red\n");
        case .Green then print("Green\n");
        default { print("Default boo\n"); }
    }
}

pub fn main() -> i32 {
    print_color(.Red);
    bit_set : Permission = .Read | .Write;
    print("Size of Permission {} and bit mask is {}\n",
           sizeof(bit_set), bit_set);
    return 0;
}

#import "Prelude";
