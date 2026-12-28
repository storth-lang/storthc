trait Allocator($T) {
   self = *$T;
    fn reallocate(self: *Self, ptr: *void, size : u32) -> Option(*void);
    fn allocate(self: *Self, size : u32) -> Option(*void);
    fn copy(self: *Self, ptr: *void, ptr2 : *void, size : u32) -> void;
    fn deallocate(self: *Self, ptr: *void) -> void;
    fn clone(self: *Self, ptr: *char, size : u32) -> []char;
}

struct Libc{}
inst := Libc{};

libc := Allocator(Libc) {
    self = &inst;
    fn allocate(self: *Self, size : u32) -> Option(*void) {
        p := malloc(cast(u64)size);
        if p == null { return .None; }
        memset(p, 0, cast(u64)size);
        return .Some(p);
    }
    fn reallocate(self: *Self, ptr: *void, size : u32) -> Option(*void) {
        p := realloc(ptr, cast(u64)size);
        if p == null { return .None; }
        return .Some(p);
    }
    fn copy(self: *Self, ptr: *void, ptr2 : *void, size : u32) -> void {
        Libc.memcpy(ptr, ptr2, cast(u64)size);
    }
    fn deallocate(self: *Self, ptr: *void) -> void {
        if ptr != null {
            free(ptr);
            ptr = null;
        }
    }

    fn clone(self: *Self, ptr: *char, size : u32) -> []char {
        buffer := cast(*char)allocate(self, size).unwrap();
        for i: 0..size {
            buffer[i] = ptr[i];
        }
        buffer[size] = cast(char)0;
        return buffer[..size];
    }
};

// NOTE: This is the default context allocator
allocator : Allocator = libc;

fn set_allocator(a: Allocator) {
    allocator = a;
}

fn get_allocator() -> Allocator {
    return allocator;
}

#load "Flat_Pool.st";
#load "Temp_Allocator.st";

#import "Libc";
#import "Core";
