# Storthc

Blame the skill on the developer not the tool. As tool are just temporary solution to fix the devs skill issue.
The dev should always know what they are doing regardless of the tool.

A programming language aimed for ease of use for people desiring simplicity. C is already the best language and this is not acting like a replacment pipe yourselves down.

Please refer to the license and contribution:

 - [Discord](https://discord.gg/vDEvWV9ybN)
 - [License](./LICENSE)
 - [Contribution](./CONTRIBUTION.md)
 - [vendor](https://github.com/aqilc/chasm)

## Building

### Linux

Variants are sub commands of `build`: `./nob build` (musl, static), `./nob build dynamic` (musl, dynamic) and `./nob build system_lib`
(system libc, static, add `-d` to link dynamically). `./nob -h` and `./nob build -h` list them.

To also build the `bind` command (C to storth transpiler) you need libclang and `llvm-config`, and it is only available with the system libc build,
which then links dynamically:

```sh
./nob build system_lib --bind_generator
```

nob finds libclang through `llvm-config`; set `LLVM_CONFIG` to use another one. With nix, `nix build` builds it with the bind generator
and `nix build .#storth` is the plain build without llvm. `nix develop` has llvm and nasm in the shell.

The default build:

```sh
cc nob.c -o nob
./nob build
```

 ```sh
./nob build system_lib
 ```


If you are on Nixos
```sh
nix develop
cc nob.c -o nob
./nob
```


### Windows

Do note that you have to be in developer mode to access the cl compiler. Then run build.
Also since we do not have stand alone linker you are always required to be in dev shell for windows so that it links the programs successfully.

```console
cl nob.c
.\nob.exe build
```

## Papers and Ideas:

- The idea of the language is heavily inspired by rust and jai but also by an idea of embeeding jit comptime for context awarness in a compiler.

- Over time it evolved more into how to do amazing genefic
programming.

- stdlib design: https://codeberg.org/memfd/libsmh
- Hash Table: https://arxiv.org/pdf/2501.02305
- SSA IR paper: https://c9x.me/compile/bib/braun13cc.pdf

## Status

- [x] No llvm backend
- [-] Custom standard library
- [x] Row polymorphism
- [ ] Jit compile time
- [ ] Self hosted
- [ ] Independent IR
- [ ] IR Optimization
- [x] Musl integration
- [ ] Custom C transpiler
- [ ] Custom assembler
- [x] Incremental build system for windows


## Libc integration

Libc is even though has pronlems it is still a universal way to do things and trying to replace C is not my objective my main objective is having something usable on top of libc and most languages do not try to do that but rather replace libc.

There is no selling point of why you should use my language over zig or rust. Because you use something to solve a problem and all language do solve problems. But mostly ideas about how we could have done generic programming and multi-stage compilation might sound good to you if so be my guest and use it.

