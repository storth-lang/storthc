union Option {
    None;
    Some($T);
}

impl Option {
    fn unwrap_or(self: Self, val: $T) -> $T {
        if self {
            case Some(v) { return v; }
            case None { return val; }
        }
    }

    fn is_none(self: Self) -> bool {
        if self {
            case None { return true; }
            default { return false; }
        }
    }

    fn is_some(self: Self) -> bool {
        if self {
            case None { return false; }
            default { return true; }
        }
    }

    fn unwrap(self: Self, msg := "", loc := #caller_location) -> $T {
        if self {
            case Some(v) { return v; }
            case None { panic(msg, loc); }
        }
    }

    fn map(self: Self, func: fn(x: $T) -> $T, loc := #caller_location) -> $T {
        if self {
            case Some(v) { return fun(v); }
            case None { panic("Trying to map on none value", loc); }
        }
    }

    fn map_or(self: Self, func: fn(x: $T) -> $T, val: $T) -> $T {
        if self {
            case Some(v) { return fun(v); }
            case None { return val; }
        }
    }
}

union Result {
    Ok($O);
    Err($E);
}

impl Result {
    fn is_ok(self: Self) -> bool {
        if self {
            case Ok(v) { return true; }
            case Err(_) { return false; }
        }
    }

    fn is_err(self: Self) -> bool {
        if self {
            case Err(v) { return true; }
            case Ok(_) { return false; }
        }
    }

    fn unwrap(self: Self, msg := "", loc := #caller_location) -> $O {
        if self {
            case Ok(v) { return v; }
            case Err(e) {
                panic(msg, loc);
            }
        }
    }

    fn ok(self: Self, loc := #caller_location) -> $O {
        if self {
            case Ok(v) { return v; }
            case Err(e) {
                panic("Value is not okay {}", loc, e);
            }
        }
    }

    fn unwrap_or(self: Self, val: $O) -> $O {
        if self {
            case Ok(v) { return v; }
            case Err(_) { return val; }
        }
    }

    fn map(self: Self, func: fn(x: $O) -> $O, loc := #caller_location) -> $O {
        if self {
            case Ok(v) { return func(v); }
            case Error(e) {
                panic("Could not map because of error {}", loc, e);
            }
        }
    }

    fn map_or(self: Self, func: fn(x: $O) -> $O, val: $O) -> $O {
        if self {
            case Ok(v) { return fun(v); }
            case Error(_) { return val; }
        }
    }
}

// TASK(20261217-201326): Have a format specifier for acceping variadic in panic handler
fn panic(msg := "", loc:= #caller_location) -> noreturn {
    Libc.printf("%s:%d:%d: Panic %s\n", loc.filename, loc.line, loc.column, cstr(msg));
    exit(1);
}

fn is_digit(c: char) -> bool {
    return c >= '0' and c <= '9';
}

fn is_alpha(c: char) -> bool {
    return (c >= 'a' and c <= 'z') or (c >= 'A' and c <= 'Z');
}

#import "Libc";
