pub fn main() -> i32 {
    path :: "main.st";
    buffer, ok := fs.read(path);
    tokens : [..]Token;
    if !ok then return 1;
    lexer := Lexer { buffer.to_string(), 0, path };
    while true {
        token := lexer.next();
        if token.is_none() then break;
        array_add(&tokens, token.unwrap());
        println("{}", token.unwrap());
    }

    p: Parser = { tokens, 0 };
    if p.parse() { println("Parse Ok"); }
    else { println("Parse Error"); }

    return 0;
}

#load "lexer.st";
#load "error.st";
#load "parser.st";

#import "Io";
#import "Core";
#import "String";
#import "Prelude";

// TASK(20261214-011525): Use temporary Allocator
// TASK(20261214-011526): Error interface and make lexer implement it.
// TASK(20261214-011527): Parser is basically an dynamic array of tokens and the main lexer.
