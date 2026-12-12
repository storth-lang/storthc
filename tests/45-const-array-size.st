#import "Libc";

WIDTH :: 4;
HEIGHT :: 3;
CELLS :: WIDTH * HEIGHT;

grid : [CELLS]i32;

pub fn main() -> i32 {
    local : [WIDTH + 1]i32;
    i := 0;
    while i < CELLS {
        grid[i] = i * 2;
        i += 1;
    }
    j := 0;
    while j < WIDTH + 1 {
        local[j] = j;
        j += 1;
    }
    printf("%d %d %d\n", grid[0], grid[CELLS - 1], local[WIDTH]);
    printf("%d\n", cast(i32)sizeof(grid) / cast(i32)sizeof(i32));
    return 0;
}
