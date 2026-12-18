enum Types : i8 {
    I8,
    I16,
    I32,
    I64,
    Count,
}

enum TokenKind {
    Float;
    Types;
    Integer;
    Symbol;
    String;
    Identifier;
    Keyword;
    Invalid;
    Character;
    Eof;
}

enum Keywords: i8 {
    Fn,
    Count,
}

fn keywords_to_string() -> []string {
    buf: [..]string;
    for i: 0..cast(i64)Keywords.Count {
        array_add(&buf, enum_name(cast(Keywords)i).to_lower());
    }
    return buf;
}

fn types_name() -> []string {
    buf: [..]string;
    for i: 0..cast(i64)Types.Count {
        array_add(&buf, enum_name(cast(Types)i).to_lower());
    }
    return buf;
}
