/*
                           String Module : 2026-12-08
This is strorth string module that contains a set of useful functions
that will aid you in converting to string and checking ends and what
not. Strings are essential primitive data types so here is the entire
list of functions and what they do with each examples.

@def: string is a primitive type which is a fat struct with a pointer
to a character and a length acting as a string view. The internal
representation of string type is as follows:
    struct string {
       ptr: *char;
       len: i64;
    }

@builtin: By default if you want to slice a string and get a new viewq
you can use the range operator '..' in the string. And to make it
inclusive you can use '..=' operator.
@example:
    str := "Hello, world";
    hello := str[0..5];
    foo := str[..5];
    bar := "Bar Boba"[4..];

@func: fn to_string(arr: []char) -> string;
@note: the to_string accepts either an array of characters and then
converts them into a string. since this function accepts a slice passing
a dynamic array of characters is also valid.
@example:
    xs := ['h', 'e', 'l', 'l', 'o'];
    str := to_string(xs);

@func: fn to_string(arr: *char) -> string;
@note: the to_string accepts a c string which is a character pointer and
that obviously null terminated and converts that into a string.
@example:
    xs := readline("> ");
    str := to_string(xs);

    extern fn readline(c: *char) -> *char;

@func: fn to_cstring(arr: string) -> *char;
@note: the to_cstring accepts a storth string then converts into a c
string the reason we have this function instead of doing str.ptr in some
senarios is that by default string will be passed as char* in a c
string function however when havijg c string in variadic since we do
not in c know the type you should pass it as a to_cstring();
@example:
    str := "Hello world";
    printf("%s\n", to_cstring(str));

@func: fn contains(s: string, c: char) -> bool;
@note: the contains function checks if a character exists with in the
string it return a success(i.e. true) other wise it returns false.
@example:
xs := contains("Fl Bar", 'l');
if xs {
   //condition
}

// TASK(20261208-153829): make 'ends_with' accept a constained type of char[] and string
@func: fn ends_with(buf: []char, str: string) -> bool;
@note: This function will iterate over the entire buffer and check if
the last view of it is identical to str.
@example:
    xs := ['h', 'e', 'l', 'l', 'o'];
    cond := ends_with(xs, "lo");
    if cond {
       //condition
    }

// TASK(20261208-155236): Leaks memory internally make use of temp allocator or sth.
@func: fn format(fmt: string, args: $T...) -> string;
@note: This function will accept a format specifier string with % and
replaces the args in place similar to how sprintf from c does it.
@example:
    struct Person {
        name: string;
        age: u32;
    }

    person: Person = {"aboba", 33};
    xs := format("This is % int % struct", 55, person);

@func: fn split(str: string, c: $T(u8, char)) -> (string, string);
@note: This function accepts a separator that is a either a character
or a u8 from which we see up until we find that char and slice the
original string with out modifying it.
@example:
    hello, world := split("Hello, World-Foo", ',');
    foo: string;
    world, foo = split(world, '-');

@func: fn split(xs: *string, n: char) -> string;
@note: This function accepts a separator that is a either a character
or a u8 from which we see up until we find that char and slice the
original string and modifying it.
@example:
    hello, world := split("Hello, World-Foo", ',');
    foo := split(&world, '-');

// TASK(20261208-160535): Document string builder.

@func: fn as_chars(s: string) -> []char;
@note: This will convert a string into an array of bytes with out any copy.
@example:
    buffer := as_chars("Hello world");
*/

fn to_string(arr: []char, copy := false) -> string {
    if copy { return to_string(allocator.clone(arr.ptr, cast(u32)arr.len)); }

    return string {
        ptr = arr.ptr,
        len = arr.len,
    };
}

fn to_string(arr: *char, copy := false) -> string {
    if copy {
        return to_string(allocator.clone(arr, cast(u32)strlen(arr)));
    }
    return string {
        ptr = arr,
        len = strlen(arr),
    };
}

fn to_cstring(arr: string) -> *char {
    return cstr(arr);
}

fn contains(s: string, c: char) -> bool {
    for idk, character: s {
        if character == c { return true; }
    }
    return false;
}

fn ends_with(buf: []char, str: string) -> bool {
    str_len := str.len - 1;
    buf_len := buf.len - 1;
    while str_len > 0 and buf_len > 0{
        if buf[buf_len] == str[str_len]  {
            buf_len -= 1;
            str_len -= 1;
            continue;
        } else { return false; }
    }

    return true;
}

fn format(fmt: string, args: $T...) -> string {
    sb : String_Builder;
    format_to(&sb, format_sink, fmt, ...args);
    return sb.to_string();
}

fn split(str: string, c: $T(u8, char)) -> (string, string) {
    i : i64 = 0;
    while i < str.len and str[i] != cast(char)c {
        i += 1;
    }
    new := str[..i];
    rest := str[i+1..];
    return new, rest;
}

fn split(xs: *string, n: i64) -> string {
    if n > xs.len { n = xs.len; }
    new_str := *xs;
    *xs = string {
        ptr = xs.ptr + n,
        len = xs.len - n,
    };
    return new_str[..n];
}

fn to_lower(str: string) -> string {
    lower: String_Builder;
    for c: str {
        if c >= 'A' and c <= 'Z' {
            bytes := cast(i64)c + (cast(i64)'a' - cast(i64)'A');
            lower.append(cast(char)bytes);
        } else  {
            lower.append(c);
        }
    }
    return lower.to_string();
}

fn to_upper(str: string) -> string {
    upper: String_Builder;
    for c: str {
        if c >= 'a' and c <= 'z' {
            bytes := cast(i64)c + (cast(i64)'A' - cast(i64)'a');
            upper.append(cast(char)bytes);
        } else  {
            upper.append(c);
        }
    }
    return upper.to_string();
}

fn ends_with(s: string, suffix: string) -> bool {
    sl := cast(i64)s.len;
    xl := cast(i64)suffix.len;
    if xl > sl { return false; }
    start := sl - xl;
    return s[start..sl] == suffix;
}

fn as_bytes(m: string) -> []char {
    return m.ptr[..m.len];
}

#load "String_Builder.st";

#import "Array";
#import "Libc";
#import "Mem";
#import "Core";
