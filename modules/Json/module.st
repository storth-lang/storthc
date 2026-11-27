#import "Logger";
#import "Allocator";
#import "Array";

pub union Object {
    Boolean(bool);
    Number(f64);
    String(string);
    Array([]Object);
    Object([]Entry);
    Null;
}

pub struct Entry {
    key: string;
    value: Object;
}

// A nested JSON object stored in an 'any' becomes a '[]Pair'.
pub struct Pair {
    key: string;
    value: any;
}

pub struct Json {
    entries: [..]Entry;
    blocks: [..]u64;
    allocator: Allocator;
}

enum Token_Kind { Invalid; Left_Brace; Right_Brace; Left_Bracket; Right_Bracket; Colon; Comma; String; Number; True; False; Null; Eof; }

struct Token { kind: Token_Kind; text: string; pos: i64; }
struct Parser { tokens: []Token; pos: i64; failed: bool; }

fn put(addr: u64, value: $T) {
    dst := cast(*$T)addr;
    *dst = value;
}
fn is_digit(c: char) -> bool { return c >= '0' && c <= '9'; }
fn is_alpha(c: char) -> bool { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
fn is_space(c: char) -> bool { return c == ' ' || c == '\n' || c == '\t' || c == '\r'; }
fn is_number_char(c: char) -> bool { return is_digit(c) || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E'; }
fn punct_kind(c: char) -> Token_Kind {
    if c == '{' { return Token_Kind.Left_Brace; }
    if c == '}' { return Token_Kind.Right_Brace; }
    if c == '[' { return Token_Kind.Left_Bracket; }
    if c == ']' { return Token_Kind.Right_Bracket; }
    if c == ':' { return Token_Kind.Colon; }
    if c == ',' { return Token_Kind.Comma; }
    return Token_Kind.Invalid;
}
fn word_kind(word: string) -> Token_Kind {
    if word == "true" { return Token_Kind.True; }
    if word == "false" { return Token_Kind.False; }
    if word == "null" { return Token_Kind.Null; }
    return Token_Kind.Invalid;
}
fn make_token(kind: Token_Kind, text: string, pos: i64) -> Token {
    t : Token;
    t.kind = kind;
    t.text = text;
    t.pos = pos;
    return t;
}
fn tokenize(content: string) -> [..]Token {
    tokens : [..]Token;
    n : i64 = cast(i64)content.len;
    i : i64 = 0;
    while i < n {
        c := content[i];
        if is_space(c) { i = i + 1; continue; }
        kind := punct_kind(c);
        if kind != Token_Kind.Invalid {
            array_add(&tokens, make_token(kind, content[i..i + 1], i));
            i = i + 1;
            continue;
        }
        if c == '"' {
            start := i + 1;
            j := start;
            while j < n && content[j] != '"' {
                if content[j] == '\\' { j = j + 1; }
                j = j + 1;
            }
            if j >= n {
                log_error("json: unterminated string at offset {}", i);
                array_add(&tokens, make_token(Token_Kind.Invalid, content[i..n], i));
                break;
            }
            array_add(&tokens, make_token(Token_Kind.String, content[start..j], i));
            i = j + 1;
            continue;
        }
        if c == '-' || is_digit(c) {
            j := i;
            while j < n && is_number_char(content[j]) { j = j + 1; }
            array_add(&tokens, make_token(Token_Kind.Number, content[i..j], i));
            i = j;
            continue;
        }
        if is_alpha(c) {
            j := i;
            while j < n && is_alpha(content[j]) { j = j + 1; }
            word := content[i..j];
            array_add(&tokens, make_token(word_kind(word), word, i));
            i = j;
            continue;
        }
        log_error("json: unexpected character at offset {}", i);
        array_add(&tokens, make_token(Token_Kind.Invalid, content[i..i + 1], i));
        break;
    }
    array_add(&tokens, make_token(Token_Kind.Eof, content[n..n], n));
    return tokens;
}
fn digit_value(c: char) -> f64 { return cast(f64)(cast(i32)c - cast(i32)'0'); }
fn scale10(value: f64, exponent: i64) -> f64 {
    e := exponent;
    if e > 400 { e = 400; }
    if e < 0 - 400 { e = 0 - 400; }
    result := value;
    k : i64 = 0;
    if e >= 0 {
        while k < e { result = result * 10.0; k = k + 1; }
    } else {
        limit := 0 - e;
        while k < limit { result = result / 10.0; k = k + 1; }
    }
    return result;
}
fn parse_number(text: string) -> f64 {
    n : i64 = text.len;
    i : i64 = 0;
    negative := false;
    if i < n && text[i] == '-' { negative = true; i = i + 1; }
    mantissa : f64 = 0.0;
    fraction_digits : i64 = 0;
    while i < n && is_digit(text[i]) {
        mantissa = mantissa * 10.0 + digit_value(text[i]);
        i = i + 1;
    }
    if i < n && text[i] == '.' {
        i = i + 1;
        while i < n && is_digit(text[i]) {
            mantissa = mantissa * 10.0 + digit_value(text[i]);
            fraction_digits = fraction_digits + 1;
            i = i + 1;
        }
    }
    exponent : i64 = 0;
    if i < n && (text[i] == 'e' || text[i] == 'E') {
        i = i + 1;
        exponent_negative := false;
        if i < n && text[i] == '-' { exponent_negative = true; i = i + 1; }
        else if i < n && text[i] == '+' { i = i + 1; }
        while i < n && is_digit(text[i]) {
            if exponent < 100000 { exponent = exponent * 10 + (cast(i64)text[i] - 0); }
            i = i + 1;
        }
        if exponent_negative { exponent = 0 - exponent; }
    }
    result := scale10(mantissa, exponent - fraction_digits);
    if negative { result = 0.0 - result; }
    return result;
}
fn peek(p: *Parser) -> Token {
    count : i64 = p.tokens.len;
    index := p.pos;
    if index > count - 1 { index = count - 1; }
    return p.tokens[index];
}
fn advance(p: *Parser) { p.pos = p.pos + 1; }
fn fail(p: *Parser, message: string) {
    t := peek(p);
    log_error("json: {} at offset {}", message, t.pos);
    p.failed = true;
}
fn parse_value(p: *Parser) -> Object {
    t := peek(p);
    if t.kind == Token_Kind.String { advance(p); return Object.String(t.text); }
    if t.kind == Token_Kind.Number { advance(p); return Object.Number(parse_number(t.text)); }
    if t.kind == Token_Kind.True { advance(p); return Object.Boolean(true); }
    if t.kind == Token_Kind.False { advance(p); return Object.Boolean(false); }
    if t.kind == Token_Kind.Null { advance(p); return Object.Null; }
    if t.kind == Token_Kind.Left_Bracket { advance(p); return Object.Array(parse_array(p)); }
    if t.kind == Token_Kind.Left_Brace {
        advance(p);
        entries : [..]Entry;
        parse_entries(p, &entries);
        return Object.Object(entries);
    }
    fail(p, "unexpected token");
    return Object.Null;
}
fn parse_array(p: *Parser) -> []Object {
    items : [..]Object;
    if peek(p).kind == Token_Kind.Right_Bracket { advance(p); return items; }
    while !p.failed {
        value := parse_value(p);
        array_add(&items, value);
        next := peek(p);
        if next.kind == Token_Kind.Comma { advance(p); continue; }
        if next.kind == Token_Kind.Right_Bracket { advance(p); break; }
        fail(p, "expected ',' or ']'");
    }
    return items;
}
fn parse_entries(p: *Parser, entries: *[..]Entry) {
    if peek(p).kind == Token_Kind.Right_Brace { advance(p); return; }
    while !p.failed {
        key := peek(p);
        if key.kind != Token_Kind.String { fail(p, "expected a string key"); return; }
        advance(p);
        if peek(p).kind != Token_Kind.Colon { fail(p, "expected ':'"); return; }
        advance(p);
        e : Entry;
        e.key = key.text;
        e.value = parse_value(p);
        array_add(entries, e);
        next := peek(p);
        if next.kind == Token_Kind.Comma { advance(p); continue; }
        if next.kind == Token_Kind.Right_Brace { advance(p); return; }
        fail(p, "expected ',' or '}'");
    }
}
pub fn parse(content: string, json: *Json) -> bool {
    tokens := tokenize(content);
    parser : Parser;
    parser.tokens = tokens;
    if peek(&parser).kind != Token_Kind.Left_Brace {
        fail(&parser, "expected '{' at the start of the document");
        array_reset(&tokens);
        return false;
    }
    advance(&parser);
    parse_entries(&parser, &json.entries);
    if !parser.failed && peek(&parser).kind != Token_Kind.Eof {
        fail(&parser, "unexpected content after the root object");
    }
    array_reset(&tokens);
    return !parser.failed;
}
pub fn object_get(entries: []Entry, key: string, out: *Object) -> bool {
    n : i64 = entries.len;
    for i: 0..n {
        if entries[i].key == key { *out = entries[i].value; return true; }
    }
    return false;
}
fn store_number(addr: u64, name: string, n: f64) -> bool {
    if name == "f64" { put(addr, n); return true; }
    if name == "f32" { put(addr, cast(f32)n); return true; }
    if name == "i8" { put(addr, cast(i8)n); return true; }
    if name == "i16" { put(addr, cast(i16)n); return true; }
    if name == "i32" { put(addr, cast(i32)n); return true; }
    if name == "i64" { put(addr, cast(i64)n); return true; }
    if name == "u8" { put(addr, cast(u8)n); return true; }
    if name == "u16" { put(addr, cast(u16)n); return true; }
    if name == "u32" { put(addr, cast(u32)n); return true; }
    if name == "u64" { put(addr, cast(u64)n); return true; }
    return false;
}
// Every block serialize() hands out is remembered in json.blocks, so json_free() can release
// them all. Values written into a struct by serialize() live as long as the Json does.
fn heap(json: *Json, size: u32) -> u64 {
    p := allocator.allocate(size).unwrap();
    addr := cast(u64)p;
    array_add(&json.blocks, addr);
    return addr;
}

// Stores 'v' into the 'any' at 'addr': the type record comes from the 'any' conversion, the
// value is copied to the heap so the 'any' stays valid after this function returns.
fn make_any(json: *Json, addr: u64, v: $T) {
    a : any = v;
    mem := heap(json, cast(u32)sizeof($T));
    put(mem, v);
    a.data = cast(*void)mem;
    put(addr, a);
}

fn any_slice(json: *Json, items: []Object) -> []any {
    result : []any;
    count : i64 = items.len;
    if count == 0 {
        return result;
    }
    esize : u64 = cast(u64)sizeof(any);
    mem := heap(json, cast(u32)(esize * cast(u64)count));
    for i: 0..count {
        store_any(json, mem + esize * cast(u64)i, items[i]);
    }
    result.ptr = cast(*any)mem;
    result.len = count;
    return result;
}

fn pair_slice(json: *Json, entries: []Entry) -> []Pair {
    result : []Pair;
    count : i64 = entries.len;
    if count == 0 {
        return result;
    }
    esize : u64 = cast(u64)sizeof(Pair);
    mem := heap(json, cast(u32)(esize * cast(u64)count));
    for i: 0..count {
        pair := cast(*Pair)(mem + esize * cast(u64)i);
        pair.key = entries[i].key;
        store_any(json, cast(u64)&pair.value, entries[i].value);
    }
    result.ptr = cast(*Pair)mem;
    result.len = count;
    return result;
}

// Every JSON value fits into an 'any':
//   true/false -> bool, number -> f64, string -> string,
//   array -> []any (recursively), object -> []Pair (recursively),
//   null -> a null *void (info.kind == 9).
fn store_any(json: *Json, addr: u64, value: Object) -> bool {
    if value {
        case Boolean(b) {
            make_any(json, addr, b);
            return true;
        }
        case Number(n) {
            make_any(json, addr, n);
            return true;
        }
        case String(s) {
            make_any(json, addr, s);
            return true;
        }
        case Array(items) {
            make_any(json, addr, any_slice(json, items));
            return true;
        }
        case Object(entries) {
            make_any(json, addr, pair_slice(json, entries));
            return true;
        }
        case Null {
            nothing : *void = null;
            make_any(json, addr, nothing);
            return true;
        }
    }
    return false;
}

fn store_slice(json: *Json, addr: u64, info: *Type_Info, items: []Object) -> bool {
    elem := info.elem;
    count : i64 = items.len;
    if count == 0 {
        return true;
    }
    esize : u64 = cast(u64)elem.size;
    mem := heap(json, cast(u32)(esize * cast(u64)count));
    for i: 0..count {
        eaddr := mem + esize * cast(u64)i;
        if elem.kind == 4 {
            store_any(json, eaddr, items[i]);
        } else {
            store_value(json, eaddr, elem, items[i]);
        }
    }
    put(addr, mem);
    put(addr + 8, count);
    return true;
}

fn store_value(json: *Json, addr: u64, info: *Type_Info, value: Object) -> bool {
    if value {
        case Boolean(b) {
            if info.name != "bool" { return false; }
            put(addr, b);
            return true;
        }
        case Number(n) { return store_number(addr, info.name, n); }
        case String(s) {
            if info.name != "string" { return false; }
            put(addr, s);
            return true;
        }
        case Object(entries) {
            if info.kind == 4 { return store_any(json, addr, value); }
            fill_struct(json, entries, addr, info);
            return true;
        }
        case Array(items) {
            if info.kind == 4 { return store_any(json, addr, value); }
            if info.kind != 12 { return false; }
            return store_slice(json, addr, info, items);
        }
        case Null {
            if info.kind == 4 { return store_any(json, addr, value); }
            return false;
        }
    }
    return false;
}

fn fill_struct(json: *Json, entries: []Entry, base: u64, info: *Type_Info) -> i32 {
    filled : i32 = 0;
    n : i64 = info.members.len;
    i : i64 = 0;
    while i < n {
        field := info.members[i];
        value : Object;
        if object_get(entries, field.name, &value) {
            offset : u64 = cast(u64)field.offset;
            addr := base + offset;
            if store_value(json, addr, field.info, value) { filled = filled + 1; }
        }
        i = i + 1;
    }
    return filled;
}

pub fn serialize(json: *Json, out: *$T) -> i32 {
    info : *Type_Info = type_info($T);
    base : u64 = cast(u64)out;
    return fill_struct(json, json.entries, base, info);
}

fn free_object(value: Object) {
    if value {
        case Array(items) {
            count : i64 = items.len;
            for i: 0..count { free_object(items[i]); }
            allocator.deallocate(items.ptr);
        }
        case Object(entries) {
            count : i64 = entries.len;
            for i: 0..count { free_object(entries[i].value); }
            allocator.deallocate(entries.ptr);
        }
        case Boolean(b) { }
        case Number(n) { }
        case String(s) { }
        case Null { }
    }
}

// Releases the parsed document and everything serialize() allocated for it. Structs filled
// by serialize() must not be used after this (their slices and 'any' values are freed).
pub fn json_free(json: *Json) {
    count : i64 = json.entries.count;
    for i: 0..count { free_object(json.entries.items[i].value); }
    array_reset(&json.entries);
    blocks : i64 = json.blocks.count;
    for i: 0..blocks { allocator.deallocate(cast(*void)json.blocks.items[i]); }
    array_reset(&json.blocks);
}
