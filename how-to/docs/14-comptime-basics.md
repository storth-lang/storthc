# 14 - Compile-time basics

storth has no macros. Anything that needs to happen before the program runs is real storth code, executed by the compiler itself.

## #if

Branch decided at compile time, only the taken branch's code exists in the final program:

```rs
#if kind(v) {
    case "i32" then io_write_int(fd, v);
    case "string" then io_write_str(fd, v);
    default { #comp_error(caller, "print: no formatter for this argument's type"); }
}
```

## kind

Returns a string naming the general category of a value's type: `"i32"`, `"string"`, `"struct"`, and so on. Meaningful only at compile time, since it's asking about a type, not a runtime value.

## sizeof / typeof

Compile-time introspection: the size of a type, or the type of an expression.

## Type values

`Type` is a value that names a type. It is a pointer to the type's runtime record (`*Type_Info`, the same record `any` carries), so it can be stored in a struct, passed to a function and compared:

```rs
struct Flag {
    name: string;
    type: Type;
    default_value: any;
}

fn flag_var(name: string, type: Type, def_val: $T, desc: string) -> $T { ... }

run := flag_var("run", bool, false, "Run it");
```

A type name written where a value is expected is that type's `Type`: `bool`, `i32`, `Point`, `Perm`. Inside a generic function the parameter name works too, `t : Type = T;`. Two `Type` values compare equal with `==` exactly when they name the same type, and the record's fields are available through the value: `t.name`, `t.size`, `t.align`, `t.kind`, `t.members`.

```rs
a : Type = bool;
println("{} {} {}", a, a.name, a.size);   // type bool bool 1
println("{}", a == i32);                   // false
```

`Type` values print as `type <name>`. A type that is not a single name (`[]i32`, `*Node`, `Opt(i32)`) is written `type_info([]i32)`, which gives the same kind of value. A type of your own called `Type` takes precedence over the built in one.

A bare type name passed to a parameter that is not a `Type` keeps its old meaning: the function receives the string `"type Point"`.

## #comp_error

Aborts compilation with a message you write:

```rs
#comp_error(caller, "print: no formatter for this argument's type");
```

Used to turn "this doesn't make sense" into a clear error at the actual call site, instead of a confusing one from inside a function's internals.

## #fields

Iterates a struct's fields at compile time:

```rs
for idx, field: #fields(v) {
    print_value(fd, field);
}
```

No `#` needed on the `for` itself, walking a type's fields has no runtime equivalent, so the compiler already treats it as compile-time regardless.
