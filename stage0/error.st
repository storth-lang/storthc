SEEN_MAX :: 256;
REC_MAX :: 256;

struct Location {
    filename: string;
    line: u32;
    column: u32;
}

struct Diagnostic {
    src: string;
    file: string;
    n_errors: u32;
    max_errors: u32;
    seen: [SEEN_MAX]u32;
    n_seen: u32;
    skip_notes: bool;
    rec :[REC_MAX]Location;
    n_rec: u32;
    recording: bool;
    supp: *Location;
    n_supp: u32;
}

trait Diagnoster($E) {
    self = *$E;
    fn error_at(self: *Self, fmt: string, arg: $T...) -> void;
    fn error_note(self: *Self, fmt: string, arg: $T...) -> void;
}

handle := Diagnoster(Diagnostic) {
    fn error_at(self: *Self, fmt: string, arg: $T...) -> void {
        todo("Not implmented");
    }
    fn error_note(self: *Self, fmt: string, arg: $T...) -> void {
        todo("Not implmented");
    }
};