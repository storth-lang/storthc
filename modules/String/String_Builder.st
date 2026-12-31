struct String_Builder {
    data: *char;
    count: u32;
    capacity: u32;
    allocator : Allocator;
}

impl String_Builder {
    fn reserve(self: *Self, size : u32 = 256, elem : u32 = sizeof(String_Builder) + sizeof(*char)) {
        self.allocator = allocator;
        if self.count < self.capacity { return; }
        cap : u32 = self.capacity * 2;
        if cap == 0 { cap = size * elem; }
        if cap < 256 { cap = 256; }
        while cap <= self.count {
            cap *= 2;
        }
        self.data = self.allocator.reallocate(self.data, cap).unwrap("String_Builder ran out of memory");
        self.capacity = cap;
    }

    fn reserve_bytes(self: *Self, n: u32) {
        self.allocator = allocator;
        need := self.count + n;
        if need <= self.capacity { return; }
        cap : u32 = self.capacity;
        if cap == 0 { cap = 256; }
        while cap < need {
            cap *= 2;
        }
        self.data = self.allocator.reallocate(self.data, cap).unwrap("String_Builder ran out of memory");
        self.capacity = cap;
    }

    fn add_to_builder(self: *Self) {}

    fn add_to_builder(self: *Self, str: $T(string, []char)) {
        n := cast(u32) str.len;
        self.reserve_bytes(n);
        self.allocator.copy(self.data + self.count, str.ptr, n);
        self.count += n;
    }

    fn add_to_builder(self: *Self, str: *char) {
        n := cast(u32) strlen(str);
        self.reserve_bytes(n);
        self.allocator.copy(self.data + self.count, str, n);
        self.count += n;
    }

    fn add_to_builder(self: *Self, str: $U(*char, []char, string),
                      args: $T(*char, []char, string)...) {
        self.add_to_builder(str);
        self.add_to_builder(...args);
    }

    fn append(self: *Self, c: char) {
        self.reserve(sizeof(c));
        self.data[self.count] = c;
        self.count += 1;
    }

    fn to_string(self: Self) -> string {
        return string {
            ptr = self.data,
            len = self.count
        };
    }

    fn to_cstring(self: Self) -> *char {
        return cstr(self.to_string());
    }

    fn format(self: *Self, fmt: string, args: $T...) {
        format_to(self, format_sink, fmt, ...args);
    }
}

fn format_sink(s: *void, p: *char, n: u64) {
    sb := cast(*String_Builder) s;
    sb.add_to_builder(string { ptr = p, len = n });
}
