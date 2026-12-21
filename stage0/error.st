SEEN_MAX :: 256;
RED :: "\x1b[1;31m";
YELLOW :: "\x1b[1;33m";
CYAN :: "\x1b[1;36m";
RESET :: "\x1b[0m";

struct Reporter {
    src: string;
    n_errors: u32;
    max_errors: u32;
    seen: [SEEN_MAX]i32;
    n_seen: u32;
    skip_notes: bool;
}

trait Diagnoster($E) {
    self = *$E;
    fn error(self: *Self, loc: Source_Code_Location, fmt: string, args: any...) -> void;
    fn warn(self: *Self, loc: Source_Code_Location, fmt: string, args: any...) -> void;
    fn note(self: *Self, fmt: string, args: any...) -> void;
    fn errors(self: *Self) -> u32;
}

impl Reporter {
    fn admit(self: *Self, loc: Source_Code_Location) -> bool {
        key := loc.line * 4099 + loc.column;
        for i: 0..cast(i64)self.n_seen {
            if self.seen[i] == key {
                self.skip_notes = true;
                return false;
            }
        }
        if self.n_seen < SEEN_MAX {
            self.seen[self.n_seen] = key;
            self.n_seen += 1;
        }
        self.skip_notes = false;
        self.n_errors += 1;
        return true;
    }

    fn line_text(self: *Self, line: i64) -> string {
        start : i64 = 0;
        current : i64 = 1;
        i : i64 = 0;
        while i < self.src.len && current < line {
            if self.src[i] == '\n' {
                current += 1;
                start = i + 1;
            }
            i += 1;
        }
        end := start;
        while end < self.src.len && self.src[end] != '\n' {
            end += 1;
        }
        if end > start && self.src[end - 1] == '\r' {
            end -= 1;
        }
        return self.src[start..end];
    }

    fn caret(self: *Self, loc: Source_Code_Location) {
        text := self.line_text(cast(i64)loc.line);
        col := loc.column - 1;
        eprint("  {}\n  ", text);
        for i: 0..col {
            if cast(i64)i < text.len && text[i] == '\t' {
                eprint("\t");
            } else {
                eprint(" ");
            }
        }
        eprint("{}^{}\n", RED, RESET);
    }
}

handle := Diagnoster(Reporter) {
    fn error(self: *Self, loc: Source_Code_Location, fmt: string, args: any...) -> void {
        if !self.admit(loc) then return;
        eprint("{}:{}:{}: {}error{}: ", loc.filename, loc.line, loc.column, RED, RESET);
        eprint_args(fmt, args);
        eprint("\n");
        self.caret(loc);
    }

    fn warn(self: *Self, loc: Source_Code_Location, fmt: string, args: any...) -> void {
        self.skip_notes = false;
        eprint("{}:{}:{}: {}warning{}: ", loc.filename, loc.line, loc.column, YELLOW, RESET);
        eprint_args(fmt, args);
        eprint("\n");
        self.caret(loc);
    }

    fn note(self: *Self, fmt: string, args: any...) -> void {
        if self.skip_notes then return;
        eprint("  {}note{}: ", CYAN, RESET);
        eprint_args(fmt, args);
        eprint("\n");
    }

    fn errors(self: *Self) -> u32 {
        return self.n_errors;
    }
};

fn eprint_args(fmt: string, args: []any) {
    o : Out;
    o.fd = 2;
    o.fmt = fmt;
    for a: args {
        if format_text(&o) {
            out_any(&o, a);
        }
    }
    format_args(&o);
    out_flush(&o);
}

fn diagnoster_for(r: *Reporter) -> Diagnoster {
    d := handle;
    d.self = r;
    return d;
}
