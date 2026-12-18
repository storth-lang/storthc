/*
                           Array Module : 2026-12-17
This module contains convinient ways to work with arrays in storth.
Firstly there are three types of arrays to learn about in storth.

    [N]  -> This is a fixed sized array of length N.
    []   -> This is a slice or a view on a collection.
    [..] -> And this is a dynamic array an array that grows in size
            with distinct three fields.

Arrays are first class so they hold a pointer and a len field built in.
*/

fn array_reserve(arr: *[..]$T, size: i32 = 256) -> void {
    if arr.capacity == 0 {
        arr.capacity = cast(i64) size;
    } else {
        arr.capacity *= 2;
    }

    bytes := cast(u32) arr.capacity * cast(u32) sizeof($T);

    arr.items = allocator.reallocate(arr.items, bytes).unwrap();
}

fn array_push(arr: *[..]any, item: any) -> void {
    if arr.count >= arr.capacity then array_reserve(arr);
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
    if arr.count >= arr.capacity then array_reserve(arr);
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

fn slice(array: []$T, start: i32, end: i32) -> []$T {
    result : []$T;
    if start < 0 || start > end || cast(i64) end > array.len then return result;

    len := end - start;
    bytes := cast(u32) sizeof(array[0]) * cast(u32) len;
    result.ptr = cast(*type_of(result[0]))allocator.allocate(bytes).unwrap();
    if result.ptr == null then return result;

    allocator.copy(result.ptr, array.ptr + start, bytes);
    result.len = cast(i64) len;
    return result;
}

fn slice(array: *[]$T, start: i32, end: i32) -> void {
    if start < 0 || start > end || array.ptr == null then return;
    if cast(i64) end > array.len then return;
    array.ptr = array.ptr + start;
    array.len = cast(i64) (end - start);
}

fn shift(array: *[]$T) -> void {
    if array.len <= 0 then return;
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
    if index < 0 || cast(i64) index > arr.count then return;
    if arr.count >= arr.capacity then array_reserve(arr);

    i := arr.count;
    while i > cast(i64) index {
        arr.items[i] = arr.items[i - 1];
        i -= 1;
    }
    arr.items[index] = value;
    arr.count += 1;
}

fn product(arr: [..]$T) -> $T {
    r : $T = 1;
    i : i64 = 0;
    while i < arr.count {
        r = r * arr.items[i];
        i += 1;
    }
    return r;
}

fn sum(arr: [..]$T) -> $T {
    r : $T = 0;
    i : i64 = 0;
    while i < arr.count {
        r = r + arr.items[i];
        i += 1;
    }
    return r;
}

fn array_contains(array: []$T, c: $T) -> bool {
    for a: array {
        if a == c then return true;
    }
    return false;
}

#import "Mem";
