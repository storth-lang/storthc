enum Types : i8 {
    Void,
    Bool,
    Char,
    String,
    Any,
    Int,
    Float,
    Untyped_int,
    Untyped_float,
    Ptr,
    Array,
    Dyn_array,
    Slice,
    Struct,
    Enum,
    Tag_union,
    Fn,
    Typeid,
    Count,
}

enum TokenKind {
    Types;
    Integer;
    Float;
    Symbol;
    String;
    Identifier;
    Keyword;
    Doccomment;
    Character;
    Count;
}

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


enum Keywords: i8 {
    Fn;
    Struct;
    Enum;
    Extern;
    Null;
    If;
    Else;
    While;
    For;
    Cast;
    Type_of;
    Type_info;
    Sizeof;
    And;
    Or;
    Not;
    Default;
    Enum_flag;
    Union;
    Case;
    Return;
    Using;
    Break;
    Continue;
    Defer;
    True;
    False;
    Const;
    Static;
    Label;
    Goto;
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

