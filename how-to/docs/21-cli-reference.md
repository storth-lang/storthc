# 21 - storthc CLI reference

## Commands

| Command | Effect |
|---|---|
| `run <source>` | build and execute, exit code is the process's exit code |
| `build <source>` | link a final executable, don't run it |
| `build -c <source>` | stop after assembling: emit an object file |
| `build -s <source>` | stop after codegen: emit NASM assembly |
| `dump tokens <source>` | print the lexer's token stream |
| `dump ast <source>` | print the parsed and resolved AST |
| `dump ir <source>` | print the lowered SSA IR |

## Flags

`-o <path>` / `--output <path>`, sets the output path for `build`/`run`. Defaults: `test` (`test.o` with `-c`, `test.asm` with `-s`).

`-c` / `--obj` and `-s` / `--asm` are mutually exclusive.

`--noopt` skips the IR optimizer (see below) for `build`/`run`/`dump ir`. `--optstats` prints what it removed.

`--static` links a fully static executable (musl builds only); by default executables are dynamic.

`--linker "<flags>"` (or `--linker="<flags>"`) passes extra inputs and flags to `ld`, for `build` and `run`. The value is one string split on spaces (no quoting, so paths with spaces are not supported). The old `-` rest syntax is gone:

```
storthc run main.st --linker="foo.o -lraylib"
```

## The IR optimizer

Between lowering and the backend the IR goes through `src/middle/st_opt.c`. It is on by default and changes nothing about what a program does, only how much of it is emitted:

- **Unused code**: only what `main` can reach is emitted. A function, global, string or type record that nothing calls, takes the address of or names in an `#asm` block is dropped, which removes most of an imported module a program doesn't use (the whole `Libc` binding, the parts of `Logger`/`String` that are never called). `pub` functions and globals of the file you compile are kept, since an object file may be linked against other code.
- **Dead code in a function**: branches on constants fold, unreachable blocks go, and instructions nobody uses are deleted.
- **Dead stores**: stores to a local that is never read, stores whose value is overwritten before any read (including across blocks, field by field for structs), and stores overwritten later in the same block.
- **Alias analysis**: decides which of these are safe. A local whose address is never stored, passed, returned or put in an `#asm` block can't be touched by a call or a store through a pointer. Two different locals or globals never overlap, and fields of one struct are told apart by offset.
- **Redundant loads**: a load of a local or global that repeats an earlier load or store of it is dropped (8 byte values for store to load, since narrower integers and `f32` are normalized when they pass through memory).

Loads and stores through raw pointers are never removed or merged: there is no `volatile`, so `*port = 1; *port = 2;` stays as written. Debuggers see fewer variables in optimized builds, use `--noopt` to debug. `STORTHC_OPT_VERIFY=1` runs an IR verifier after the optimizer.

## Help

`-h`, `--help`, or `help` after any command or subcommand prints that command's own usage. Running a parent command (`build`, `dump`) with no subcommand also prints that command's usage, not the root one.

## Exit codes

`0` on success. `1` on a compile error, a missing subcommand, or no arguments at all. For `run` specifically, the compiled program's own exit code is returned instead.
