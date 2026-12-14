pub fn main() -> i32 {
    path :: "main.st";
    buffer, ok := fs.read(path);
    if !ok then return 1;
    lexer := Lexer { src = buffer.to_string(), file = path};
    while true {
        token := lexer.next();
        if token.is_none() then break;
        println("{}", token.unwrap());
    }
    return 0;
}


#load "lexer.st";

#import "Io";
#import "Core";
#import "String";
#import "Prelude";

// TASK(20261214-011525): Use temporary Allocator
// TASK(20261214-011526): Error interface and make lexer implement it.
// TASK(20261214-011527): Parser is basically an dynamic array of tokens and the main lexer.
