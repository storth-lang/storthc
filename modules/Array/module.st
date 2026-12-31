/*
                           Array Module : 2026-12-17
This module contains convinient ways to work with arrays in storth.
Firstly there are three types of arrays to learn about in storth.

    [N]  -> This is a fixed sized array of length N.
    []   -> This is a slice or a view on a collection.
    [..] -> And this is a dynamic array an array that grows in size
            with distinct three fields(items, count, capacity).

Things to note is that there is a notion of allocators so where every you
see an allocator.some_func() just be aware of the fact that the it is
using the current allocator context in ideal world scenario what you what
is to make the array functions, them selves accept custom allocator and use
the default one until specified to change it.

@Primitive Explanation:

[] | [N] -> Is an array that have 2 fields len, ptr.
[..] -> It is a an array with three fields items, count, capacity.

Things to know:
    - You can pass a dynamic array to a function that accept a slice it will be implcity
      converted for you into a slice.
      @example: fn foo(x: []$T) {}
                b : [..]u32;
                foo(b); // This is valid!!

@func: fn array_reserve(arr: *[..]$T, size := 256, elem := sizeof($T));
@note: This will reserve a set capacity of the array that is specified by
       default just 256 bytes * sizeof the type
@example: x : [..]i32;
          array_reserve(&x); // This will reserve 256 * sizeof(i32)

Arrays are first class so they hold a pointer and a len field built in.
@func: fn array_reserve(arr: *[..]$T, size := 256, elem := sizeof($T)) -> void; 
*/

fn array_reserve(arr: *[..]$T, size := 256, elem := sizeof($T)) {
    if arr.capacity == 0 {
        arr.capacity = cast(i64) (size * elem);
    } else {
        arr.capacity *= 2 * cast(i64) elem;
    }

    arr.items = allocator.reallocate(arr.items, cast(u32)arr.capacity).unwrap();
}

fn array_push(arr: *[..]any, item: any) -> void {
    if arr.count >= arr.capacity { array_reserve(arr); }
    a := item;
    size := cast(u32) a.info.size;
    if a.data != null && size > 0 {
        mem := allocator.allocate(size).unwrap();
        allocator.copy(mem, a.data, size);
        a.data = mem;
    }
    arr.items[arr.count] = a;
    arr.count += 1;
}

fn array_push(arr: *[..]$T, item: $T) -> void {
    if arr.count >= arr.capacity { array_reserve(arr); }
    arr.items[arr.count] = item;
    arr.count += 1;
}

fn array_reset(arr: *[..]any) {
    i : i64 = 0;
    while i < arr.count {
        allocator.deallocate(arr.items[i].data);
        i += 1;
    }
    allocator.deallocate(arr.items);
    arr.items = null;
    arr.count = 0;
    arr.capacity = 0;
}

fn array_add(arr: *[..]$T) -> void { }

fn array_add(arr: *[..]$T, first: $T, rest: $U...) -> void {
    array_push(arr, first);
    array_add(arr, ...rest);
}

fn array_reset(arr: *[..]$T) {
    allocator.deallocate(arr.items);
    arr.items = null;
    arr.count = 0;
    arr.capacity = 0;
}

fn shift(array: *[]$T) -> void {
    if array.len <= 0 { return; }
    slice(array, 1, cast(i32) array.len);
}

fn reverse(arr: []$T) {
    start : i64 = 0;
    end := arr.len - 1;
    while start < end {
        temp := arr[start];
        arr[start] = arr[end];
        arr[end] = temp;
        start += 1;
        end -= 1;
    }
}

fn array_insert(arr: *[..]$T, index: i32, value: $T) {
    if index < 0 || cast(i64) index > arr.count { return; }
    if arr.count >= arr.capacity { array_reserve(arr); }

    i := arr.count;
    while i > cast(i64) index {
        arr.items[i] = arr.items[i - 1];
        i -= 1;
    }
    arr.items[index] = value;
    arr.count += 1;
}

fn array_contains(array: []$T, c: $T) -> bool {
    for a: array {
        if a == c { return true; }
    }
    return false;
}

#import "Mem";
