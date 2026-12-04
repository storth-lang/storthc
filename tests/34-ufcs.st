#import "Logger";
#import "Array";
#import "Iter";
#import "Io";
#import "Hash_Table";

fn solution(ids: [..]i64) -> [2]i64 {
    f : Table(i64, i64);
    for id: ids { *f.entry(id, 0) += 1; }

    sorted := f.to_array()
        .sort_with(fn(a: Entry(i64, i64), b: Entry(i64, i64)) -> bool { return a.value > b.value; })
        .map(fn(e: Entry(i64, i64)) -> i64 { return e.key; });
    return { sorted.take(3).product(), sorted.rev().take(3).product() };
}

pub fn main(args: []string) -> i32 {
    input, ok := read_input(args);
    if !ok then return 1;
    r := solution(input.split('\n').filter_map(parse_int));
    println("part 1: {}", r[0]);
    println("part 2: {}", r[1]);
    return 0;
}
