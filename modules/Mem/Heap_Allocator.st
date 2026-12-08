struct Heap_Allocator {
    base: *u8;
    size: u32;
    allocator: Allocator;
}

DEFAULT_CAPACITY : u32 : 256 * 1024;

impl Heap_Allocator {
    fn init(size := DEFAULT_CAPACITY,
            alloc: Allocator = libc, loc := #caller_location) -> Self {
        base := alloc.allocate(size);
    }

    fn new(self: *Self, size: u32) -> *void {
    }
}

