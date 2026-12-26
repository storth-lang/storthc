fn main(args: []string) -> i32 {
    if args.len <= 1 {
        // println("<{}> Please provide a file", args[0]);
        return 1;
    }
    path :: args[1];
    tokens : [..]Token;

    buffer, ok := fs.read(path);
    if !ok { return 1; }

    src := buffer.to_string();
    reporter := Reporter { src = src, max_errors = 20 };
    lexer := Lexer {
        src, loc = {
            filename = path, line = 1, column = 1,
        },
        diag = diagnoster_for(&reporter),
    };
    while true {
        token := lexer.next();
        if token.is_none() { break; }
        array_add(&tokens, token.unwrap());
    }

    dump_tokens(tokens);
    return 0;
}

#load "ast.st";
#load "lexer.st";
#load "types.st";
#load "error.st";
#load "parser.st";

#import "Io";
#import "Core";
#import "String";
#import "Prelude";

// TASK(20261214-011525): Use temporary Allocator
// TASK(20261214-011526): Error interface and make lexer implement it.
// TASK(20261214-011527): Parser is basically an dynamic array of tokens and the main lexer.
