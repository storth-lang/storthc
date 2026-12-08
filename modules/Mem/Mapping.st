struct Mapping {
    base: *u8;
    size: u32;
}

impl Mapping {
    fn init(size := DEFAULT_CAPACITY) > Self {
        mmap(null, size)
    }
}
