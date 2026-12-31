struct Flat_Pool {
    base      : *u8;
    used      : u64;
    capacity  : u64;
    allocator : Allocator;
}

impl Flat_Pool {
    fn init(allocator : Allocator = allocator, size : u64 = 1024 * 256,
            loc := #caller_location) -> Self {
        p := allocator.allocate(cast(u32)size);
        if p {
            case Some(v) { return { cast(*u8)v, 0, size, allocator }; }
            case None { assert(false, "Could not allocate Memory", loc); }
        }
        return {};
    }

    fn deinit(self: *Self) {
        self.allocator.deallocate(self.base);
        self.used = 0;
        self.capacity = 0;
    }

    fn push(self: *Self, size: u64, align : u64 = 16,
                loc := #caller_location) -> *void {
        assert(self.capacity > 0, "Trying to allocate on non initialized pool", loc);
        cur := cast(u64)self.base + self.used;

        aligned := (cur + (align - 1)) & ~(align - 1);
        new_used := (aligned - cast(u64)self.base) + size;

        if new_used > self.capacity or new_used < self.used { return null; }
        self.used = new_used;
        return cast(*void)aligned;
    }

    fn new(self: *Self, type: Type_Info, loc := #caller_location) -> *type {
        return cast(*type)self.push(sizeof(type), align_of(type), loc);
    }

    fn push_block(self: *Self, size: u64) -> *void {
        p := self.push(size + 16);
        if p == null { return null; }
        *(cast(*u64)p) = size;
        return cast(*void)(cast(u64)p + 16);
    }

    fn resize_block(self: *Self, ptr: *void, size: u64) -> *void {
        if ptr == null { return self.push_block(size); }
        assert(cast(u64)ptr >= cast(u64)self.base and cast(u64)ptr < cast(u64)self.base + self.used,
               "Reallocating a pointer this pool does not own");
        old := *(cast(*u64)(cast(u64)ptr - 16));
        if size <= old { return ptr; }
        fresh := self.push_block(size);
        if fresh == null { return null; }
        Libc.memcpy(fresh, ptr, old);
        return fresh;
    }

    fn as_allocator(self: *Self) -> Allocator {
        a := Allocator(Flat_Pool) {
            self = self;
            fn allocate(self: *Self, size : u32) -> Option(*void) {
                p := self.push_block(cast(u64)size);
                if p == null { return .None; }
                return .Some(p);
            }
            fn reallocate(self: *Self, ptr: *void, size : u32) -> Option(*void) {
                p := self.resize_block(ptr, cast(u64)size);
                if p == null { return .None; }
                return .Some(p);
            }
            fn copy(self: *Self, ptr: *void, ptr2 : *void, size : u32) -> void {
                Libc.memcpy(ptr, ptr2, cast(u64)size);
            }
            fn deallocate(self: *Self, ptr: *void) -> void {}
            fn clone(self: *Self, ptr: *char, size : u32) -> []char {
                buffer := cast(*char)self.push_block(cast(u64)size + 1);
                assert(buffer != null, "Allocator ran out of memory while cloning");
                Libc.memcpy(cast(*void)buffer, cast(*void)ptr, cast(u64)size);
                buffer[size] = cast(char)0;
                return buffer[..size];
            }
        };
        return a;
    }
}
