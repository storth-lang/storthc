pub fn main() -> i8 {
    WIDTH: i64 : 80;
    GEN: i64 : 40;

    next: [WIDTH]i32;
    cells: [WIDTH]i32;

    cells[WIDTH / 2] = 1;

    for i: 0..GEN {
        for j: 0..WIDTH {
            if cells[j] {
                case 1 then print("#");
                default then print(" ");
            }
        }
        print("\n");

        for j: 0..WIDTH {
            left := cells[(j - 1 + WIDTH) % WIDTH];
            center := cells[j];
            right := cells[(j + 1) % WIDTH];

            pattern := (left << 2) | (center << 1) | right;
            next[j] = (110 >> pattern) & 1;
        }

        for j: 0..WIDTH {
            cells[j] = next[j];
        }
    }

    return 0;
}

#import "Prelude";
