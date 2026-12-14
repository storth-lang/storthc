pub union Option {
    None;
    Some($T);
}

pub impl Option {
    pub fn unwrap_or(self: Self, val: $T) -> $T {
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

    pub fn unwrap(self: Self, msg := "", loc := #caller_location) -> $T {
        if self {
            case Some(v) { return v; }
            case None { panic(msg, loc); }
        }
    }

    pub fn map(self: Self, func: fn(x: $T) -> $T, loc := #caller_location) -> $T {
        if self {
            case Some(v) { return fun(v); }
            case None { panic("Trying to map on none value", loc); }
        }
    }

    pub fn map_or(self: Self, func: fn(x: $T) -> $T, val: $T) -> $T {
        if self {
            case Some(v) { return fun(v); }
            case None { return val; }
        }
    }

    pub fn operator ==(self: Self, value: Option($T)) -> bool {
        v : $T;
        if self {
            case Some(va) then v = va;
            case None then return false;
        }

        if value {
            case Some(va) {
                if v == va then return true;
            }
            case None { return false; }
        }
        return false;
    }
}

pub union Result {
    Ok($O);
    Error($E);
}

pub impl Result {
    pub fn is_ok(self: Self) -> bool {
        if self {
            case Ok(v) { return true; }
            case Error(_) { return false; }
        }
    }

    pub fn is_err(self: Self) -> bool {
        if self {
            case Error(v) { return true; }
            case Ok(_) { return false; }
        }
    }

    pub fn unwrap(self: Self, msg := "", loc := #caller_location) -> $O {
        if self {
            case Ok(v) { return v; }
            case Error(e) {
                panic(msg, loc);
            }
        }
    }

    pub fn ok(self: Self, loc := #caller_location) -> $O {
        if self {
            case Ok(v) { return v; }
            case Error(e) {
                panic("Value is not okay {}", loc, e);
            }
        }
    }

    pub fn unwrap_or(self: Self, val: $O) -> $O {
        if self {
            case Ok(v) { return v; }
            case Error(_) { return val; }
        }
    }

    pub fn map(self: Self, func: fn(x: $O) -> $O, loc := #caller_location) -> $O {
        if self {
            case Ok(v) { return func(v); }
            case Error(e) {
                panic("Could not map because of error {}", loc, e);
            }
        }
    }

    pub fn map_or(self: Self, func: fn(x: $O) -> $O, val: $O) -> $O {
        if self {
            case Ok(v) { return fun(v); }
            case Error(_) { return val; }
        }
    }
}

// TODO: Have a format specifier for acceping variadic in panic handler
pub fn panic(msg := "", loc:= #caller_location) -> noreturn {
    Libc.printf("%s:%d:%d: Panic %s\n", loc.filename, loc.line, loc.column, cstr(msg));
    exit(1);
}

pub fn is_digit(c: char) -> bool {
    return c >= '0' and c <= '9';
}

pub fn is_alpha(c: char) -> bool {
    return (c >= 'a' and c <= 'z') or (c >= 'A' and c <= 'Z');
}

#import "Libc";
