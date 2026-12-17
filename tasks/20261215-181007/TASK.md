# Tagged unions should be castable

- STATUS: OPEN
- PRIORITY: 100
- TAGS:

[seggy@penger expermiental]$ cat main.st
union  Arrow($A, $R) { Print; }
struct Unit {}
struct IO($A)   {}

// TASK(20261215-181007): Tagged unions should be castable
print := cast(Arrow(string, IO(Unit)))Arrow.Print;

pub fn main() -> i32 {
    return 0;
}

#import "Mem";
#import "Prelude";
[seggy@penger expermiental]$
