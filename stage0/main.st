fn main() -> i32 {
    path :: "main.st";
    tokens : [..]Token;

    buffer, ok := fs.read(path);
    if !ok then return 1;

    src := buffer.to_string();
    reporter := Reporter { src = src, max_errors = 20 };
    lexer := Lexer {
        src, loc = {
            filename = path, line = 0, column = 0,
        },
        diag = diagnoster_for(&reporter),
    };
    while true {
        token := lexer.next();
        if token.is_none() then break;
        array_add(&tokens, token.unwrap());
    }

    dump_tokens(tokens);
    return 0;
}

#load "lexer.st";
#load "types.st";
#load "error.st";

#import "Io";
#import "Core";
#import "String";
#import "Prelude";

// TASK(20261214-011525): Use temporary Allocator
// TASK(20261214-011526): Error interface and make lexer implement it.
// TASK(20261214-011527): Parser is basically an dynamic array of tokens and the main lexer.
