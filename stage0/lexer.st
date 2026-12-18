Single_Symbols :: "+-*/%=<>!&|^~(){}[],;:.#?@$";
// TODO: Multi_Symbol Arrays as globals is failing unless I specify the size and also not make it a
// const
Multi_Symbols: [27]string = {
    "...", "<<=", ">>=", "..=", "->", "=>", "==", "!=", "<=", ">=",
    "&&",  "||",  "<<",  ">>", "+=", "-=", "*=", "/=", "%=",
    "&=",  "|=",  "^=",  "::", ":=", "..", "++", "--",
};


struct Token {
    kind: TokenKind;
    value: struct #union {
        i: i64;
        f: f64;
        c: char;
        str: string;
    };
    name: string;
    loc: Source_Code_Location;
}

// TASK(20261214-011522): We will use arena later
struct Lexer {
    src: string;
    pos: i64;
    loc: Source_Code_Location;
    diag: Diagnoster;
}

impl Lexer {
    fn peek(self: *Self, n : i64 = 0) -> Option(char) {
        if self.pos + n >= self.src.len then return .None;
        return .Some(self.src[self.pos + n]);
    }

    fn advance(self: *Self) -> Option(char) {
        if self.pos >= self.src.len then return .None;

        c := self.src[self.pos];
        self.pos += 1;

        if c == '\n' {
            self.loc.line += 1;
            self.loc.column = 1;
        } else {
            self.loc.column += 1;
        }
        return .Some(c);
    }

    fn lex_string(self: *Self, t: *Token) -> bool {
        line := self.loc.line;
        col := self.loc.column;
        start := self.pos;

        self.advance();
        sb: String_Builder;

        while true {
            if self.pos >= self.src.len
               || self.peek() == Option.Some('\n') {
                self.diag.error(self.loc, "Unterminated String Literal");
            }

            c := self.advance();
            if c == Option.Some('"') then break;
            if c == Option.Some('\\') {
                if !self.lex_escape(&sb) {
                    self.lex_skip_line();
                    return false;
                }
                continue;
            }
            // TODO: This should have been the logic 'if c.is_some() then sb.append(c.unwrap()); '
            if c {
                case Some(ch) { sb.append(ch); }
                // @note: This cond should not be a thing but is
                default {}
            }

        }
        t.kind = .String;
        t.loc.line = line;
        t.loc.column  = col;
        t.name = self.src[start..self.pos];
        t.value.str = t.name;
        return true;
    }

    fn lex_skip_line(self: *Self) {
        while self.pos < self.src.len and self.peek() != Option.Some('\n') {
            self.advance();
        }
    }

    fn next(self: *Self) -> Option(Token) {
        t : Token;
        while true {
            while is_whitespace(self.peek()) and self.pos < self.src.len {
                self.advance();
            }
            if self.pos >= self.src.len then return .None;
            c := self.peek();
            c2 := self.peek(1);
            t.loc.filename = self.loc.filename;
            if c == Option.Some('/') && c == Option.Some('/') {
                if self.pos + 2 < self.src.len && self.src[self.pos + 2] == '/' {
                    if self.lex_doc_comment(&t) { return .Some(t); }
                    continue;
                }
                self.skip_line();
                continue;
            }
            if c == Option.Some('/') && c2 == Option.Some('*') {
                self.skip_block_comment();
                continue;
            }

            // Chaining c.is_some() and is_digit(c.unwrap()) results into asan error.
            if c.is_some() {
                if is_digit(c) {
                    if self.lex_number(&t) { return .Some(t); }
                    continue;
                }

                if is_ident_start(c) {
                    if self.lex_ident(&t) { return .Some(t); }
                    continue;
                }
            }

            if c == Option.Some('"') {
                if self.lex_string(&t) { return .Some(t); }
                continue;
            }

            if c == Option.Some('\'') {
                if self.lex_character(&t) { return .Some(t); }
                continue;
            }

            if self.lex_symbol(&t) { return .Some(t); }
        }
        unreachable("Some bug");
    }

    fn lex_symbol(self: *Self, t: *Token) -> bool {
        line := self.loc.line;
        col  := self.loc.column;
        start := self.pos;
        if self.peek() == Option.Some('#') and is_alpha(self.peek(1)) {
            self.advance();
            while is_ident(self.peek()) {
                self.advance();
            }
            t.kind = .Symbol;
            t.loc.line = line;
            t.loc.column = col;
            t.name = self.src[start..self.pos];
            return true;
        }

        for mul: Multi_Symbols {
            len := mul.len;
            if mul == self.src {
                while 0..len { self.advance(); }
                t.kind = .Symbol;
                t.loc.line = line;
                t.loc.column = col;
                t.name = self.src[start..self.pos];
                return true;
            }
        }

        single := self.src[start..start+1];
        if is_symbol(single) {
            self.advance();
            t.kind = .Symbol;
            t.loc.line = line;
            t.loc.column = col;
            t.name = single;
            return true;
        }

        self.diag.error(self.loc, "Unexpected character {}", self.peek());
        self.advance();
        return false;
    }

    fn lex_character(self: *Self, t: *Token) -> bool {
        line := self.loc.line;
        col := self.loc.column;
        start := self.pos;
        self.advance();
        if self.pos >= self.src.len or self.peek() == Option.Some('\n') {
            self.diag.error(self.loc, "Unterminated character literal");
            return false;
        }

        c := self.advance();
        if c {
            case Some(ch) {
            if ch {
                case '\'' {
                    self.diag.error(self.loc, "Empty character literal");
                    return false;
                }
                case '\\' {
                    sb: String_Builder;
                    if !self.lex_escape(&sb) {
                        self.lex_skip_line();
                        return false;
                    }

                    c = .Some(sb.data[0]);
                }
            }
            }
            // @dunno: Should this be an error
            default {}
        }

        if self.peek() != Option.Some('\'') {
            self.diag.error(self.loc, "Unterminated character literal, expected closing '");
            self.lex_skip_line();
            return false;
        }

        self.advance();

        t.kind = .Character;
        t.loc.line = line;
        t.loc.column = col;
        t.name = self.src[start..self.pos];
        t.value.c = c.unwrap();

        return true;
    }

    fn lex_ident(self: *Self, t: *Token) -> bool {
        line := self.loc.line;
        col := self.loc.column;
        start := self.pos;

        while is_ident(self.peek()) {
            self.advance();
        }

        text := self.src[start..self.pos];
        if is_keyword(text) {
            t.kind = .Keyword;
        } else if is_primitive(text) {
            t.kind = .Types;
        } else {
            t.kind = .Identifier;
        }
        t.value.str = text;
        t.loc.line = line;
        t.loc.column = col;
        t.name = text;
        return true;
    }

    fn lex_number(self: *Self, t: *Token) -> bool {
    line, col := self.loc.line, self.loc.column;
    start := self.pos;

    n : i64 = 0;

    buf: [128]char;
    is_float: bool = false;

    // TODO: Add octal number support
    c, c2 := self.peek(), self.peek(1);
    if c == Option.Some('0') and
       (c2 == Option.Some('x') or c2 == Option.Some('X')) {
           self.advance();
           self.advance();
           while is_hex(self.peek()) or self.peek() == Option.Some('_') {
               todo("Hexadecimal not yet");
           }
           if n == 0 {
               self.diag.error(self.loc, "Hexadeicmal has no digit");
               return false;
           }
    } else if c == Option.Some('0') and
       (c2 == Option.Some('b') or c2 == Option.Some('B')) {
           self.advance();
           self.advance();
           while self.peek() == Option.Some('0')
               || self.peek() == Option.Some('1') {
               todo("Binary number not yet");
           }
           if n == 0 {
               self.diag.error(self.loc, "Binary literal has no digit");
               return false;
           }
    } else {
        while is_digit(self.peek()) or self.peek() == Option.Some('_') {
            d := self.advance();
            if d != Option.Some('_') and n < buf.len - 1 {
                append_to_buf(d, &buf, &n);
            }
        }

        if self.peek() == Option.Some('.') and is_digit(self.peek(1)) {
            is_float = true;
            if n < buf.len - 1 {
                append_to_buf(self.advance(), &buf, &n);
                while is_digit(self.peek()) or self.peek() == Option.Some('_') {
                    d := self.advance();
                    if d != Option.Some('_') and n < buf.len - 1 {
                        append_to_buf(d, &buf, &n);
                    }
                }
            }
        }

        e := self.peek();
        if e == Option.Some('e') || e == Option.Some('E') {
            sign := self.peek(1);
            save_pos := self.pos;
            save_line := self.loc.line;
            save_col := self.loc.column;
            if n < buf.len - 1 then append_to_buf(self.advance(), &buf, &n);
            if sign == Option.Some('+') || sign == Option.Some('-') {
                if n < buf.len - 1 then append_to_buf(self.advance(), &buf, &n);
            }
            if !is_digit(self.peek()) {
                self.pos = save_pos;
                self.loc.line = save_line;
                self.loc.column = save_col;
                if sign == Option.Some('+') || sign == Option.Some('-') {
                    n -= 2;
                } else {
                    n -= 1;
                }
            } else {
                is_float = true;
                while is_digit(self.peek()) {
                    d := self.advance();
                    if (n < buf.len - 1) {
                        append_to_buf(self.advance(), &buf, &n);
                    }
                }
            }
        }

        buf[n] = cast(char)0;
        if is_float then t.value.f = str_to_float(buf);
        else then t.value.i = str_to_integer(buf);
        }

        if is_alpha(self.peek()) {
            self.diag.error(self.loc, "Invalid character to numerical literal");
            while is_ident(self.peek()) {
                self.advance();
            }
            return false;
        }

        t.kind = .Integer;
        if is_float then t.kind = .Float;
        t.loc.line = line;
        t.loc.column = col;
        t.name = self.src[start..self.pos];
        return true;

        fn append_to_buf(d: Option(char), buf: *[]char, n: *i64) {
            if d {
                case Some(c) {
                    buf.ptr[*n]= c;
                    *n += 1;
                }
                default { return; }
            }
        }
    }

    fn skip_line(self: *Self) {
        while self.pos < self.src.len and self.peek() != Option.Some('\n') {
            self.advance();
        }
    }

    fn skip_block_comment(self: *Self) {
        todo("Not implemented");
    }

    fn lex_escape(self: *Self, sb: *String_Builder) -> bool {
        todo("Not implemented");
    }

    fn lex_doc_comment(self: *Self, t: *Token) -> bool {
        todo("Not implemented");
    }
}

#scope_file

fn is_whitespace(character: Option(char)) -> bool {
    if character.is_none() { return false; }
    buf: []char= {'\r', '\n', '\t', ' '};
    for c: buf {
        if Option.Some(c) == character { return true; }
    }
    return false;
}

fn is_keyword(s: string) -> bool {
    for kw: keywords_to_string() {
        if kw == s { return true; }
    }
    return false;
}

fn is_symbol(s: string) -> bool {
    if s.len == 1 {
        for c: Single_Symbols {
            if s[0] == c { return true; }
        }
        return false;
    }

    for str: Multi_Symbols {
        if str == s { return true; }
    }
    return false;
}

fn unreachable(str: string) -> noreturn {
    eprintln("{}", str);
    exit(1);
}

fn is_digit(c: Option(char)) -> bool {
    if c {
        case Some(v) { return is_digit(v); }
        default { return false; }
    }
}

fn is_alpha(c: Option(char)) -> bool {
    if c {
        case Some(v) { return is_alpha(v); }
        default { return false; }
    }
}

fn is_digit(c: char) -> bool {
    return c >= '0' && c <= '9';
}

fn is_alpha(c: char) -> bool {
    return (c >= 'a' and c <= 'z') or (c >= 'A' and c <= 'Z');
}

fn is_ident_start(c: Option(char)) -> bool {
    return is_alpha(c) or c == Option.Some('_');
}

fn is_ident(c: Option(char)) -> bool {
    return is_ident_start(c) or is_digit(c);
}

fn is_hex(c: Option(char)) -> bool {
    todo("Not implemented");
}

fn is_primitive(s: string) -> bool {
    for types: types_name() {
        if s == types { return true; }
    }
    return false;
}

// TODO: function overloading with different types failed
fn c_to_lower(c: char) -> char {
    if c >= 'A' && c <= 'Z' {
        return cast(char)(cast(i32)c + (cast(i32)'a' - cast(i32)'A'));
    }
    return c;
}

fn is_space(c: char) -> bool {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

fn str_to_integer(buf: []char) -> i64 {
    i: i64 = 0;
    while i < buf.len && is_space(buf[i]) {
        i = i + 1;
    }

    sign: i64 = 1;
    if i < buf.len {
        if buf[i] == '-' {
            sign = -1;
            i = i + 1;
        } else if buf[i] == '+' {
            i = i + 1;
        }
    }

    result: i64 = 0;
    while i < buf.len && is_digit(buf[i]) {
        digit: i64 = cast(i64)buf[i] - 0;
        result = result * 10 + digit;
        i = i + 1;
    }

    return result * sign;
}

fn str_to_float(buf: []char) -> f64 {
    todo("Not Implemented");
}

fn dump_tokens(tokens: []Token) {
    for i, t: tokens {
        print("{}:{}:{}: {} {}", t.loc.filename, t.loc.line, t.loc.column, enum_name(t.kind), t.name);
        if t.kind {
            case .Integer    then print("    (= {})", t.value.i);
            case .Float      then print("    (= {})", t.value.f);
            case .String     then print("    (str = {})", t.value.str);
            case .Identifier then print("    (str = {})", t.value.str);
            case .Character  then print("    (= {})", t.value.c);
            default {}
        }
        print("\n");
    }
}

// TODO: Multiline symbols is not working
