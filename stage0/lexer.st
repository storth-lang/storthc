union Token {
    Integer(i64);
    Float(f64);
    String(string);
    Identifier(string);
    Symbol(string);
    Invalid(char);
    Eof;
}

enum Keyword {
    Pub;
    Fn;
    Count;
}

fn keyword_list() -> []string {
    // TASK(20261217-201334): Use temporary allocator
    keywords :[..]string;
    for i: 0..cast(i32)Keyword.Count {
        name := enum_name(cast(Keyword)i);
        array_add(&keywords, to_lower(name));
    }

    return keywords;
}

impl Token {
    // TASK(20261214-102931): Bug the ir does not seal only one valid case even though it should!
    fn is_keyword(self: *Self, keyword: string) -> bool {
        if self {
            case Identifier(kw) { if kw == keyword then return true; }
            default { return false; }
        }

        return false;
    }
}

// TASK(20261214-011522): We will use arena later
struct Lexer {
    src: string;
    pos: u32;
    file: string;
    line: u32;
    col: u32;
    error: LexerError;
    diag: Diagnostic;
}

trait LexerError($E) {
    self = *$E;
    fn error_at(self: *Self, fmt: string, args: []any) -> void;
}

error := LexerError(Lexer) {
    fn error_at(self: *Self, fmt: string, args: []any) -> void {
        handle.error_at(&self.diag, fmt, args);
    }
};

impl Lexer {
    fn peek(self: *Self, n : u32 = 0) -> Option(char) {
        if self.pos + n >= cast(u32)self.src.len then return Option.None;
        return .Some(self.src[self.pos + n]);
    }

    fn skip_whitespace(self: *Self) {
        while self.pos < cast(u32)self.src.len {
            c := self.src[self.pos];
            if c == ' ' or c == '\t' or c == '\r' or c == '\n' {
                self.advance();
            } else {
                break;
            }
        }
    }

    fn advance(self: *Self) -> char {
        c := self.src[self.pos];
        self.pos += 1;
        return c;
    }

    fn lex_symbol(self: *Self) -> Token {
        c := self.advance();
        next := self.peek();

        if next == Option.Some('=') {
            if c {
                case '=' { self.advance(); return .Symbol("=="); }
                case '!' { self.advance(); return .Symbol("!="); }
                case '-' { self.advance(); return .Symbol("-="); }
                case '>' { self.advance(); return .Symbol(">="); }
                case '<' { self.advance(); return .Symbol("<="); }
                case '+' { self.advance(); return .Symbol("+="); }
                case '%' { self.advance(); return .Symbol("%="); }
                case '/' { self.advance(); return .Symbol("/="); }
                case '*' { self.advance(); return .Symbol("*="); }
            }
        }

        if next == Option.Some('&') and c == '&' {
            self.advance();
            return .Symbol("&");
        }

        if next == Option.Some('|') and c == '|' {
            self.advance();
            return .Symbol("|");
        }

        sb : String_Builder;
        sb.append(self.src[self.pos - 1]);

        return .Symbol(sb.to_string());
    }

    fn lex_string(self: *Self) -> Token {
        fn decode_escape(c: char) -> Option(char) {
            escape_code :[]char = { 'n', 'r', '\\', 't', '0', '"'};
            decoded_chars:[]char = { '\n', '\r', '\\', '\t', '0', '"'};

            for i, code: escape_code{
                if code == c then return .Some(decoded_chars[i]);
            }

            return .None;
        }

        sb: String_Builder;
        self.advance();

        while self.pos < cast(u32)self.src.len {
            c := self.advance();
            if c == '"' then return .String(sb.to_string());
            if c == '\\' {
                if self.pos >= cast(u32)self.src.len then return .Invalid('\\');
                escape := self.advance();
                decoded := decode_escape(escape);
                if decoded.is_none() {
                    return .Invalid(escape);
                }
                sb.append(decoded.unwrap());
            } else {
                sb.append(c);
            }
        }

        return .Invalid('"');
    }

    fn lex_number(self: *Self) -> Token {
        value : i64 = 0;
        while self.pos < cast(u32)self.src.len and is_digit(self.src[self.pos]) {
            digit := cast(i64)self.advance() - cast(i64)'0';
            value = value * 10 + digit;
        }

        // TASK(20261214-011523): Compare Option payload
        if self.peek() == Option.Some('.') {
                next := self.peek(1).unwrap();
                if is_digit(next) {
                    self.advance();
                    float := cast(f64)value;
                    divisor : f64 = 10.0;

                    while self.pos < cast(u32)self.src.len and is_digit(self.src[self.pos]) {
                        digit := cast(i64)self.advance() - cast(i64)'0';
                        float += cast(f64)digit / divisor;
                        divisor *= 10.0;
                    }

                    return .Float(float);
                }
            }
        return .Integer(value);
    }

    fn lex_identifier(self: *Self) -> Token {
        sb: String_Builder;
        while self.pos < cast(u32)self.src.len {
            c := self.src[self.pos];
            if !is_alpha(c) and !is_digit(c) and c != '_' {
                break;
            }
            sb.append(self.advance());
        }

        return .Identifier(sb.to_string());
    }

    fn next(self: *Self) -> Option(Token) {
        self.set_error(error);

        self.skip_whitespace();
        if self.pos >= cast(u32)self.src.len then return .None;

        c := self.peek().unwrap();
        if is_digit(c) then return .Some(self.lex_number());
        if is_alpha(c) or c == '_' then return .Some(self.lex_identifier());
        if is_symbol(c) then return .Some(self.lex_symbol());
        if c == '"' then return .Some(self.lex_string());
        return .Some(.Invalid(self.advance()));
    }

    fn set_error(self: *Self, err: LexerError) {
        self.error = err;
    }
}

fn is_symbol(c: char) -> bool {
    return contains("+-*/%=!<> &|^~?:;,(){}[].#", c) and c != ' ';
}
