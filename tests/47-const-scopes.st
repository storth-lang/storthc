#import "Libc";

ROWS :: 2;
COLS :: 3;

struct Matrix {
    data: [ROWS * COLS]i32;
    tag: i32;
}

fn fill(m: *Matrix, step: i32 = ROWS) {
    i := 0;
    while i < ROWS * COLS {
        m.data[i] = i * step;
        i += 1;
    }
}

pub fn main() -> i32 {
    LOCAL :: 5;
    SCALED :: LOCAL * COLS;
    m : Matrix;
    fill(&m);
    printf("%d %d %d\n", m.data[0], m.data[ROWS * COLS - 1], SCALED);
    printf("%d\n", cast(i32)sizeof(Matrix));
    arr : [LOCAL]i32;
    printf("%d\n", cast(i32)(sizeof(arr) / sizeof(i32)));
    return 0;
}
