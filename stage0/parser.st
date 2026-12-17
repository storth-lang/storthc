struct Parser {
    tokens: [..]Token;
    pos: u32;
}

// TASK(20261215-161743): @Bug index into a dynamic array fails at lowering which is weird
impl Parser {
    fn peek(self: *Self) -> Option(Token) {
        if self.pos >= cast(u32)self.tokens.count then return .None;
        return .Some(self.tokens.items[self.pos]);
    }

    fn advance(self: *Self) -> Option(Token) {
        token := self.peek();
        if token.is_none() then return .None;

        if self.pos < cast(u32)self.tokens.count {
            self.pos += 1;
        }

        return token;
    }

    fn at_symbol(self: *Self, wanted: string) -> bool {
        token := self.peek();
        if token.is_none() then return false;

        if token.unwrap() {
            case Symbol(v) { return v == wanted; }
            default { return false; }
        }
    }

    fn consume(self: *Self, wanted: string) -> bool {
        if !self.at_symbol(wanted) then return false;
        self.advance();
        return true;
    }

    fn parse(self: *Self) -> bool {
        while self.peek().is_some() {
            if self.consume(";") then continue;
            if !self.parse_expression() then return false;

            if self.peek().is_some() and !self.consume(";") {
                return false;
            }
        }
        return true;
    }

    fn parse_expression(self: *Self, min := 0) -> bool {
        if !self.parse_unary() then return false;

        while true {
            token := self.peek();
            if token.is_none() then return true;

            operator := "";
            if token.unwrap() {
                case Symbol(value) { operator = value; }
                default { return true; }
            }

            precedence := self.binary_precedence(operator);
            if precedence < min then return true;

            self.advance();
            if !self.parse_expression(precedence + 1) then return false;
        }

        // TASK(20261217-201335): Fix my semantic analysis so that it actally sees we are returning.
        panic("Unreachable");
    }

    fn parse_unary(self: *Self) -> bool {
        if self.at_symbol("-") or self.at_symbol("!") {
            self.advance();
            return self.parse_unary();
        }
        return self.parse_primary();
    }

    fn parse_primary(self: *Self) -> bool {
        token := self.advance();
        if token.is_none() then return false;

        if token.unwrap() {
            case Integer(_) then return true;
            case Float(_) then return true;
            case String(_) then return true;
            case Identifier(_) then return true;

            case Symbol(v) {
                if v == "(" {
                    if !self.parse_expression() then return false;
                    return self.consume(")");
                }
            }

            default { return false; }
        }
        panic("Unreachable");
    }

    fn binary_precedence(self: *Self, operator: string) -> i32 {
        if operator {
            case "||" then return 1;
            case "&&" then return 2;
            default then panic("Not implemented");
        }
        panic("Unreachable");
    }
}
