# New ways of trait

- STATUS: OPEN
- PRIORITY: 100
- TAGS: trait, frontend

```rs
trait Writer($T) {
    fn write(out: *void, fmt: string, args: $A...) -> void;
}

struct stderr {
    handle: *void;
}

writer := Writer(stderr) {
    fn write(out: *void, fmt: string, args: $A...) -> void {
        eprintln(fmt, args);
    }
};

foo := Writer(stderr) {
    fn write(out: *void, fmt: string, args: $A...) -> void {
        eprintln(fmt, args);
    }
};

struct Lexer {
    err: Error;
}

struct Parser {
    err: Error;
}

// TODO: Some syntax to do lookup
lex := Error{ handle = writer };

// TODO: Figure out a way how to deterministically
lex := Error{ from_scope(handle) }; // only valid for compile time
lex := Error{ pass(handle) };

{
    // lex.error_at(fmt, arg);
    lex.error_at[handle = writer](fmt, arg);
    {
        lex.error_at[handle = foo](fmt, arg);
    }
    lex.err.handle= err.writer;
}

trait Error($T) {
    handle: Writer; // capture of var not a value
    fn error_at(self: *Self, fmt: string, args: $A...) -> void {
        handle.write(fmt, args);
    }
}
```
