fn alive_based_on_file(loc := #caller_location) {
    path :: loc.filename;
    input, _:= fs.read(path);

    sv := input.to_string();
    line: string;
    while sv.len > 0 {
        line, sv = split(sv, '\n');
        println("|{}|", line);
    }
}

pub fn main(args: []string) -> i32 {
    alive_based_on_file();
    return 0;
}

#import "Prelude";
#import "String";
#import "Io";

