struct Parser {
    tokens: [..]Token;
    error: Diagnoster;
    pos: u32;
    src: string;
    file: string;
    n_errors: u32;
    no_struct_lit: u32;
    no_bitor: u32; // > 0 while parsing a capture list initializer: a bare '|' ends it
    srcs: Srcs_Map;
    suppress_errors: u32;
    nested_fns: [..]Declaration;
    impl_methods: [..]Methods;
    impl_consumed: bool;
    scope_file: bool;
    // TASK(20261217-201407): I need to make this as much as the user provides
    scope_stack: [16]bool;
    scope_depth: u32;
    fn_name_stack: [..]string;
    type_params: [..]string;
    outer_generics: [..]string;
    next_block_id: u32;
    next_trait_impl_id: u32;
    trait_impl_depth: u32; // > 0 while parsing the body of a trait implementation
    next_lambda_id: u32;
    cur_block_id: u32; // id of the innermost block being parsed (0 outside any body)
    in_comptime_scope: bool;
    expr_depth: u32;
}

impl Parser {
    fn peek(self: *Self, i : i64 = 0) -> Option(*Token) {
        if i < self.tokens.count { return .None; }
        return .Some(&self.tokens.items[i]);
    }

    fn at_symbol(self: *Self, s: string) -> bool {
        tok := self.peek();
        if tok {
            case Some(t) {
                if t.name == s && t.kind == .Symbol {
                    return true;
                }
            }
            default { }
        }
        return false;
    }

    fn at_keyword(self: *Self, kw: Keywords) -> bool {
        Keywords_List := keywords_to_string();
        tok := self.peek();
        if tok {
            case Some(t) {
                if t.name == Keywords_List[cast(i32)kw] && t.kind == .Keyword { return true; }
            }
            default { }
        }
        return false;
    }

    fn current_line(self: *Self) -> i32 {
        tok := self.peek();
        if tok {
            case Some(t) { return t.loc.line; }
            default {}
        }

        if self.tokens.count > 0 {
            return self.tokens.items[self.tokens.count - 1].loc.line;
        }
        return 1;
    }

    fn current_column(self: *Self) -> i32 {
        tok := self.peek();
        if tok {
            case Some(t) { return t.loc.line; }
            default {}
        }

        if self.tokens.count > 0 {
            return self.tokens.items[self.tokens.count - 1].loc.column;
        }
        return 1;
    }
}

struct Srcs_Map {}
struct Methods {}
