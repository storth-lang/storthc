pub struct Entry {
    key: $K;
    value: $V;
    hash: u32;
}

pub struct Table {
    entries: [..]Entry($K, $V);
    cmp_fn: fn(a: $K, b: $K) -> bool;
    hash_fn: fn(key: $K) -> u32;

    collision: u32;
    len: i64;
    allocator: Allocator;
}

fn cmp(a: $K, b: $K) -> bool {
    return a == b;
}

pub impl Table {
    fn init(self: *Self, alloc: Allocator = allocator) {
        self.allocator = alloc;
    }

    fn deinit(self: *Self) {
        if self.entries.items != null then self.allocator.deallocate(self.entries.items);
        self.entries.items = null;
        self.entries.count = 0;
        self.entries.capacity = 0;
        self.collision = 0;
        self.len = 0;
    }

    fn ensure_init(self: *Self, loc : Source_Code_Location) {
        has_alloc := cast(*void) self.allocator.self != null;
        has_hash  := cast(*void) self.hash_fn.call != null;
        has_cmp   := cast(*void) self.cmp_fn.call != null;

        if has_alloc then return;

        if !has_hash and !has_cmp {
            self.allocator = allocator;
            return;
        }
        assert(false, "Table is partially initialized, call init() manually", loc);
    }

    fn hash_of(self: *Self, key: $K) -> u32 {
        if cast(*void) self.hash_fn.call == null then return hash(key);
        return self.hash_fn(key);
    }

    fn keys_equal(self: *Self, a: $K, b: $K) -> bool {
        if cast(*void) self.cmp_fn.call == null then return cmp(a, b);
        return self.cmp_fn(a, b);
    }

    fn slot_hash(self: *Self, key: $K) -> u32 {
        h := self.hash_of(key);
        if h < 2 then h += 2;
        return h;
    }

    fn grow(self: *Self) {
        old_cap := cast(u64) self.entries.capacity;
        old := self.entries.items;
        new_cap : u64 = 16;
        if old_cap != 0 then new_cap = old_cap * 2;

        bytes := cast(u32) (new_cap * sizeof(Entry));
        fresh := cast(*Entry) self.allocator.allocate(bytes).unwrap();

        z : u64 = 0;
        while z < new_cap {
            fresh[z].hash = 0;
            z += 1;
        }

        mask := new_cap - 1;
        i : u64 = 0;
        while i < old_cap {
            src := old[i];
            if src.hash >= 2 {
                j := cast(u64) src.hash & mask;
                while fresh[j].hash != 0 {
                    j = (j + 1) & mask;
                }
                fresh[j] = src;
            }
            i += 1;
        }

        if old != null then self.allocator.deallocate(old);
        self.entries.items = fresh;
        self.entries.capacity = cast(i64) new_cap;
        self.entries.count = self.len; 
    }

    fn set(self: *Self, key: $K, value: $V, loc := #caller_location) {
        self.ensure_init(loc = loc);

        cap := cast(u64) self.entries.capacity;
        used := cast(u64) self.entries.count;
        if cap == 0 or (used + 1) * 4 > cap * 3 {
            self.grow();
            cap = cast(u64) self.entries.capacity;
        }

        h := self.slot_hash(key);
        mask := cap - 1;
        i := cast(u64) h & mask;
        while true {
            slot := &self.entries.items[i];
            if slot.hash == 0 {
                slot.key = key;
                slot.value = value;
                slot.hash = h;
                self.entries.count += 1;
                self.len += 1;
                return;
            }
            if slot.hash == h and self.keys_equal(slot.key, key) {
                slot.value = value;
                return;
            }
            self.collision += 1;
            i = (i + 1) & mask;
        }
    }

    fn get(self: *Self, key: $K) -> Option($V) {
        cap := cast(u64) self.entries.capacity;
        if cap == 0 then return .None;

        h := self.slot_hash(key);
        mask := cap - 1;
        i := cast(u64) h & mask;
        while true {
            slot := &self.entries.items[i];
            if slot.hash == 0 then return .None;
            if slot.hash == h and self.keys_equal(slot.key, key) then return .Some(slot.value);
            i = (i + 1) & mask;
        }
        return .None;
    }

    fn find(self: *Self, key: $K) -> *Entry {
        cap := cast(u64) self.entries.capacity;
        if cap == 0 then return null;

        h := self.slot_hash(key);
        mask := cap - 1;
        i := cast(u64) h & mask;
        while true {
            slot := &self.entries.items[i];
            if slot.hash == 0 then return null;
            if slot.hash == h and self.keys_equal(slot.key, key) then return slot;
            i = (i + 1) & mask;
        }
        return null;
    }

    fn contains(self: *Self, key: $K) -> bool {
        return self.find(key) != null;
    }

    fn remove(self: *Self, key: $K) -> bool {
        slot := self.find(key);
        if slot == null then return false;
        slot.hash = 1; 
        self.len -= 1;
        return true;
    }

    fn clear(self: *Self) {
        i : i64 = 0;
        while i < self.entries.capacity {
            self.entries.items[i].hash = 0;
            i += 1;
        }
        self.entries.count = 0;
        self.len = 0;
    }

    fn entry(self: *Self, key: $K, fallback: $V, loc := #caller_location) -> *$V {
        e := self.find(key);
        if e == null {
            self.set(key, fallback, loc = loc);
            e = self.find(key);
        }
        return &e.value;
    }

    fn to_array(self: *Self) -> [..]Entry($K, $V) {
        out : [..]Entry($K, $V);
        i : i64 = 0;
        while i < self.entries.capacity {
            e := &self.entries.items[i];
            if e.hash >= 2 then array_push(&out, *e);
            i += 1;
        }
        return out;
    }

    fn add(self: *Self, key: $K, by: $V = 1, loc := #caller_location) {
        e := self.find(key);
        if e != null {
            e.value += by;
            return;
        }
        self.set(key, by, loc = loc);
    }

    fn most_common(self: *Self, n: i32) -> [..]$K {
        return self.ranked(n, true);
    }

    fn least_common(self: *Self, n: i32) -> [..]$K {
        return self.ranked(n, false);
    }

    fn ranked(self: *Self, n: i32, most: bool) -> [..]$K {
        keys : [..]$K;
        vals : [..]$V;
        i : i64 = 0;
        while i < self.entries.capacity {
            e := &self.entries.items[i];
            if e.hash >= 2 {
                pos := cast(i32) keys.count;
                while pos > 0 {
                    pv := vals.items[pos - 1];
                    pk := keys.items[pos - 1];
                    better := e.key < pk;
                    if e.value != pv {
                        better = e.value < pv;
                        if most then better = e.value > pv;
                    }
                    if !better then break;
                    pos -= 1;
                }
                if pos < n {
                    array_insert(&keys, pos, e.key);
                    array_insert(&vals, pos, e.value);
                    if keys.count > cast(i64) n {
                        keys.count -= 1;
                        vals.count -= 1;
                    }
                }
            }
            i += 1;
        }
        array_reset(&vals);
        return keys;
    }

    fn for_each(self: *Self, f: fn(key: $K, value: $V)) {
        i : i64 = 0;
        while i < self.entries.capacity {
            e := &self.entries.items[i];
            if e.hash >= 2 then f(e.key, e.value);
            i += 1;
        }
    }

    fn operator [](self: *Self, key: $K) -> Option($V) {
        return self.get(key);
    }

}

pub fn for_expansion(self: *Table($K, $V), body: #body) {
    i : i64 = 0;
    while i < self.entries.capacity {
        e := &self.entries.items[i];
        i += 1;
        if e.hash >= 2 then body(e.key, e.value);
    }
}

#import "Allocator";
#import "Error";
#import "Hash";
#import "Array";
#import "Logger";
