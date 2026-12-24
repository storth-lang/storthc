Single_Symbols :: "+-*/%=<>!&|^~(){}[],;:.#?@$";
Multi_Symbols: [27]string = {
    "...", "<<=", ">>=", "..=", "->", "=>", "==", "!=", "<=", ">=",
    "&&",  "||",  "<<",  ">>", "+=", "-=", "*=", "/=", "%=",
    "&=",  "|=",  "^=",  "::", ":=", "..", "++", "--",
};

struct Lexer {
    src: string;
    pos: i64;
    loc: Source_Code_Location;
    diag: Diagnoster;
}

impl Lexer {
    fn peek(self: *Self, n : i64 = 0) -> Option(char) {
        if self.pos + n >= self.src.len { return .None; }
        return .Some(self.src[self.pos + n]);
    }

    fn advance(self: *Self) -> Option(char) {
        if self.pos >= self.src.len { return .None; }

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
        beg := self.loc;
        start := self.pos;

        self.advance();
        sb: String_Builder;

        while true {
            if self.pos >= self.src.len
               || self.peek() == Option.Some('\n') {
                self.diag.error(beg, "Unterminated String Literal");
                return false;
            }

            c := self.advance();
            if c == Option.Some('"') { break; }
            if c == Option.Some('\\') {
                if !self.lex_escape(&sb) {
                    self.lex_skip_line();
                    return false;
                }
                continue;
            }
            // TASK(20261218-131146): This should have been the logic 'if c.is_some() then sb.append(c.unwrap()); '
            if c {
                case Some(ch) { sb.append(ch); }
                // @note: This cond should not be a thing but is
                default {}
            }

        }
        t.kind = .String;
        t.loc = beg;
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
            if self.pos >= self.src.len { return .None; }
            c := self.peek();
            c2 := self.peek(1);
            t.loc.filename = self.loc.filename;
            if c == Option.Some('/') && c2 == Option.Some('/') {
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

            // TODO: Chaining c.is_some() and is_digit(c.unwrap()) results into asan error.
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
        beg := self.loc;
        start := self.pos;
        if self.peek() == Option.Some('#') and is_alpha(self.peek(1)) {
            self.advance();
            while is_ident(self.peek()) {
                self.advance();
            }
            t.kind = .Symbol;
            t.loc = beg;
            t.name = self.src[start..self.pos];
            return true;
        }

        for mul: Multi_Symbols {
            len := mul.len;
            if mul == self.src {
                while 0..len { self.advance(); }
                t.kind = .Symbol;
                t.loc = beg;
                t.name = self.src[start..self.pos];
                return true;
            }
        }

        single := self.src[start..start+1];
        if is_symbol(single) {
            self.advance();
            t.kind = .Symbol;
            t.loc= beg;
            t.name = single;
            return true;
        }

        self.diag.error(beg, "Unexpected character {}", self.peek());
        self.advance();
        return false;
    }

    fn lex_character(self: *Self, t: *Token) -> bool {
        beg := self.loc;
        start := self.pos;
        self.advance();
        if self.pos >= self.src.len or self.peek() == Option.Some('\n') {
            self.diag.error(beg, "Unterminated character literal");
            return false;
        }

        c := self.advance();
        // if c.is_some() {
        //      if c.unwrap() {
        //      }
        // }
        //
        if c {
            case Some(ch) {
            if ch {
                case '\'' {
                    self.diag.error(beg, "Empty character literal");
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
            // @note: dunno if this should be an error
            default {}
        }

        if self.peek() != Option.Some('\'') {
            self.diag.error(beg, "Unterminated character literal, expected closing '");
            self.lex_skip_line();
            return false;
        }

        self.advance();

        t.kind = .Character;
        t.loc = beg;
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
    beg := self.loc;
    start := self.pos;

    n : i64 = 0;

    buf: [128]char;
    is_float: bool = false;

    // TASK(20261218-131147): Add octal number support
    c  := self.peek();
    c2 := self.peek(1);
    if c == Option.Some('0') and
       (c2 == Option.Some('x') or c2 == Option.Some('X')) {
           self.advance();
           self.advance();
           while is_hex(self.peek()) or self.peek() == Option.Some('_') {
                d := self.advance();
                if d != Option.Some('_') and n < buf.len - 1 {
                    append_to_buf(d, &buf, &n);
                }
           }
           if n == 0 {
               self.diag.error(beg, "Hexadeicmal has no digit");
               return false;
           }
           buf[n] = cast(char)0;
           t.value.i = str_to_integer(buf[..n], 16);
    } else if c == Option.Some('0') and
       (c2 == Option.Some('b') or c2 == Option.Some('B')) {
           self.advance();
           self.advance();
           while self.peek() == Option.Some('0')
               || self.peek() == Option.Some('1') {
               d := self.advance();
               if d != Option.Some('_') and n < buf.len - 1 {
                   append_to_buf(d, &buf, &n);
               }
           }
           if n == 0 {
               self.diag.error(beg, "Binary literal has no digit");
               return false;
           }
           buf[n] = cast(char)0;
           t.value.i = str_to_integer(buf[..n], 2);
    } else if c == Option.Some('0') and
       (c2 == Option.Some('o') or c2 == Option.Some('O')) {
           self.advance();
           if c2 == Option.Some('o') or c2 == Option.Some('O') {
               self.advance();
           }
           if is_digit(c2) && !is_octal(c2) {
               self.diag.error(beg, "Untermianted octal literal");
           }
           while is_octal(self.peek()) || self.peek() == Option.Some('_') {
               d := self.advance();
               if d != Option.Some('_') and n < buf.len - 1 {
                   append_to_buf(d, &buf, &n);
               }
           }
           if n == 0 {
               self.diag.error(beg, "Octal literal has no digit");
               return false;
           }
           buf[n] = cast(char)0;
           t.value.i = str_to_integer(buf[..n], 8);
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
            if n < buf.len - 1 { append_to_buf(self.advance(), &buf, &n); }
            if sign == Option.Some('+') || sign == Option.Some('-') {
                if n < buf.len - 1 { append_to_buf(self.advance(), &buf, &n); }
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
        if is_float { t.value.f = str_to_float(buf); }
        else { t.value.i = str_to_integer(buf[..n], 10); }
        }

        if is_alpha(self.peek()) {
            self.diag.error(beg, "Invalid character to numerical literal");
            while is_ident(self.peek()) {
                self.advance();
            }
            return false;
        }

        t.kind = .Integer;
        if is_float { t.kind = .Float; }
        t.loc = beg;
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

    fn skip_block_comment(self: *Self) -> bool {
        // TODO: Found a bug with multi line declration `beg, pos := self.loc, self.pos`
        beg := self.loc;
        pos :=self.pos;
        self.advance();
        self.advance();
        depth := 1;
        while self.pos < self.src.len && depth > 0 {
            c := self.peek();
            c2 := self.peek(1);
            if c == Option.Some('/') && c2 == Option.Some('*') {
                depth += 1;
                self.advance();
                self.advance();
            } else if c == Option.Some('*') && c2 == Option.Some('/') {
                depth -= 1;
                self.advance();
                self.advance();
            } else {
                self.advance();
            }

        }
        if depth > 0 {
            self.diag.error(beg, "Unterminated block comment");
            return false;
        }

        return true;
    }

    fn lex_escape(self: *Self, sb: *String_Builder) -> bool {
        beg := self.loc;
        pos := self.pos;
        e := self.advance();
        if e {
            case Some(v) {
                if v {
                    case 'n' {
                        sb.append('\n');
                        return true;
                    }
                    case 't' {
                        sb.append('\t');
                        return true;
                    }
                    case 'r' {
                        sb.append('\r');
                        return true;
                    }
                    case '0' {
                        sb.append('\0');
                        return true;
                    }
                    case 'e' {
                        sb.append('\e');
                        return true;
                    }
                    case '\\' {
                        sb.append('\\');
                        return true;
                    }
                    case '\'' {
                        sb.append('\'');
                        return true;
                    }
                    case '"' {
                        sb.append('"');
                        return true;
                    }
                    case 'x' {
                        h1 := self.peek();
                        h2 := self.peek(1);
                        if !is_hex(h1) || !is_hex(h2) {
                            self.diag.error(beg, "invalid hex escape, expected \\xNN");
                            return false;
                        }
                        self.advance();
                        self.advance();
                        buf : [3]char = {h1.unwrap(), h2.unwrap(), cast(char)0};
                        sb.append(cast(char)str_to_integer(buf[..2], 16));
                        return true;
                    }
                    default {
                        self.diag.error(beg, "invalid escape sequence");
                        return false;
                    }
                }
            }
            default {}
        }
        unreachable("Unreachable");
        return false;
    }

    fn lex_doc_comment(self: *Self, t: *Token) -> bool {
        beg := self.loc;
        start := self.pos;
        self.advance();
        self.advance();
        self.advance();
        if self.peek() == Option.Some(' ') {
            self.advance();
        }

        body := self.pos;
        self.skip_line();
        t.kind = .Doccomment;
        t.loc = beg;
        t.name = self.src[start..self.pos];
        t.value.str = self.src[body..self.pos];
        return true;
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
    // TODO: I should be able to compare Option.Some with >= <= and stuff
   if c {
       case Some(val) {
           return is_digit(c) || val >= 'a' && val <= 'f' || val >= 'A' && val <= 'F';
       }
       default { return false; }
   }
}

fn is_primitive(s: string) -> bool {
    for types: types_name() {
        if s == types { return true; }
    }
    return false;
}

// TASK(20261218-131148): function overloading with different types failed
fn c_to_lower(c: char) -> char {
    if c >= 'A' && c <= 'Z' {
        return cast(char)(cast(i32)c + (cast(i32)'a' - cast(i32)'A'));
    }
    return c;
}

fn is_space(c: char) -> bool {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

fn digit_value(c: char) -> i64 {
    if c >= '0' && c <= '9' {
        return cast(i64)c - cast(i64)'0';
    }

    if c >= 'a' && c <= 'f' {
        return cast(i64)c - cast(i64)'a' + 10;
    }
    if c >= 'A' && c <= 'F' {
        return cast(i64)c - cast(i64)'A' + 10;
    }

    return -1;
}

fn str_to_integer(buf: []char, base: i64) -> i64 {
    i : i64 = 0;
    result: i64 = 0;
    while i < buf.len {
        d := digit_value(buf[i]);
        if d < 0 || d >= base {
            break;
        }
        result = result * base + d;
        i += 1;
    }

    return result;
}

fn str_to_float(buf: []char) -> f64 {
    todo("Not Implemented");
}

fn is_octal(c: Option(char)) -> bool {
    if c {
        case Some(val) {  return '0' <= val && val <= '7'; }
        default { return false; }
    }
}

fn dump_tokens(tokens: []Token) {
    for i, t: tokens {
        print("{}:{}:{}: {} {}", t.loc.filename, t.loc.line, t.loc.column, enum_name(t.kind), t.name);
        if t.kind {
            case .Integer    { print("    (= {})", t.value.i); }
            case .Float      { print("    (= {})", t.value.f); }
            case .String     { print("    (str = {})", t.value.str); }
            case .Identifier { print("    (str = {})", t.value.str); }
            case .Character  { print("    (= {})", t.value.c); }
            default {}
        }
        print("\n");
    }
}

// TASK(20261218-131149): Multiline symbols is not working
// TASK(20261218-131145): Multi_Symbol Arrays as globals is failing unless I specify the size and also not make it a const
// TASK(20261214-011522): We will use arena later
// TODO: Add support for float number but I am to lazy to parse floats by hand right now.
