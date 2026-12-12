# BYlink Language Specification, version 0.1

## Lexical structure

- Whitespace separates tokens. `//` starts a comment that runs to end of line.
- Identifiers: `[A-Za-z_][A-Za-z0-9_]*`.
- Keywords: `module fn let mut const if else while return break continue as true false`.
- Type names: `i8 i16 i32 i64 u8 u16 u32 u64 f32 f64 ptr bool void`.
- Integer literals: decimal or hexadecimal (`0x2A`), with an optional type suffix directly attached (`7u8`, `0xFFi64`). A leading `-` directly before a literal is part of the literal.
- Float literals: digits with a fraction (`1.5`), an exponent (`2e3`, `1.5e-3`) or both, with an optional suffix `f32` or `f64` (`1.5f32`). An integer with a float suffix (`3f32`) is a float literal. A float literal with no suffix takes the type expected by its context and is an error if there is none. An unsuffixed integer literal never becomes a float: write `1.0`.
- Arrays: `let mut a: [T; N];` declares a local array of `N` elements of any value type `T`, with `1 <= N <= 65536` written as a plain decimal literal. The array is zero-filled each time the declaration executes and must be declared `let mut`. Elements are read with `a[i]` and written with `a[i] = v;`. The index may have any integer type and is an expression of that type (an unsuffixed literal index is `i64`). An index outside `0..N-1`, including a negative one, traps at run time; a constant index outside the range is a compile-time error. An array name is not a value: it cannot be assigned, read, passed or returned as a whole.
- Pointers: `ptr` is one opaque pointer type; it carries no pointee type. `null` is the null pointer. `&a[i]` is the address of element `i` of local array `a` (the index is bounds-checked like `a[i]`; `&a[N]` is an error). `load(T, p)` reads a `T` through `p`, `store(T, p, v);` writes one, and `padd(T, p, n)` is `p` advanced by `n` elements of `T` (`n` any integer type, may be negative, no bounds check). Pointers compare with `==` and `!=` only. `p as u64` and `x as ptr` (from `u64` only) convert between a pointer and its address. `load` and `store` trap on a null pointer and are unaligned-safe (`align 1`). They are **not** bounds-checked: reading or writing outside the object a pointer came from, or through a pointer to an array whose function has returned, is undefined behaviour. `null`, `load`, `store`, `padd`, `struct` and `sizeof` are keywords. Pointers may be parameters, locals, results, constants (`null` only) and array elements.
- Structs: `struct Name { a: T, b: U }` declares a record at top level, in any order relative to its uses. Fields are scalar value types (not arrays or structs), 1 to 256 per struct. Layout is fixed and target independent: each field sits at the next offset that is a multiple of its size (`bool`, `i8`, `u8` 1; `i16`, `u16` 2; `i32`, `u32`, `f32` 4; `i64`, `u64`, `f64`, `ptr` 8, so `ptr` fields always reserve 8 bytes), and the struct size is rounded up to its largest field size. `let mut s: Name;` declares a zero-filled local struct (zeroed each time the declaration executes, `mut` required). `s.a` reads and `s.a = v;` writes a field; a struct is not a value and cannot be assigned, passed or returned. `&s` is a `ptr` to the struct and `&s.a` a `ptr` to a field. Through a pointer, `load(Name.a, p)` and `store(Name.a, p, v);` access a field at its offset, and `padd(Name, p, n)` advances `n` whole structs. `static NAME: T;` declares a module-level variable (`T` scalar, `[T; N]`, a struct `S` or `[S; N]`). It is zero-initialised before `main`, mutable, shared by all functions, has no initialiser, and is used exactly like a local of the same type (`n = n + 1`, `a[i]`, `p.x`, `&a[i]`, `p = q`). It may be used before its declaration. A local or parameter with the same name shadows it; it shares the namespace of functions and constants; constants cannot refer to it. `static` is a keyword. A struct may be a parameter (`fn f(p: S)`) and a return type (`fn f() -> S`). A parameter is a private copy: changes inside the function never reach the caller. A struct value is a struct variable (local, parameter or `static`), an element `v[i]` of a struct array, or a call to a function returning a struct. Struct values may be passed to struct parameters, returned with `return`, and assigned with `a = value;` or `v[i] = value;`; the type must match exactly. A call that returns a struct is only valid in those positions or as a statement (the result is discarded), never inside arithmetic or as a `ptr`. `extern` functions cannot take or return structs by value, and `main` cannot return one. Internally the struct travels by pointer: the callee copies each struct parameter on entry, a returning function receives a hidden first `ptr` parameter that `return` copies into, and the caller supplies a hidden temporary; the generated `.byai` shows these as ordinary `ptr` parameters named `NAME_in` and `ret_out`. `a = value;` where `a` is a struct variable copies all its bytes; `copy(Name, dst, src);` copies one `Name` between two pointers (both may be elements such as `&v[i]`); overlap is allowed and a null pointer traps; `copy` is a keyword. `&f` where `f` is a function (a local of the same name takes precedence) is a `ptr` to it. `callptr(R, p, a, b)` calls through `p` with the C calling convention and returns `R` (`void` allowed, usable as a statement); arguments are typed by their own types (so literals need a suffix), the signature is not checked against the target, a mismatch is undefined behaviour, a null `p` traps, and at most 255 arguments are allowed. `callptr` is a keyword. `sizeof(T)` is a `u64` constant for a scalar type (`ptr` counts 8) or a struct. `let mut v: [Name; N];` declares a zero-filled local array of `N` structs (`N` 1..65536, total size at most 65536 bytes, `mut` required). `v[i].a` reads and `v[i].a = x;` writes a field; the index is bounds-checked exactly like a value array (a constant out-of-range index is a compile error, otherwise it traps). `&v[i]` is a `ptr` to element `i` and works with `load(Name.a, p)`, `store` and `padd`. An element is not a value: `v[i]` alone, `v[i] = x;` and `v = x;` are errors.
- Strings: a string literal `"text"` has type `ptr` and points to static, read-only bytes followed by a NUL. Escapes are `\n \t \r \0 \\ \" \xHH`; a raw newline or control character is an error, other bytes pass through unchanged, and a literal holds at most 65536 bytes. Identical literals share one object, so `"a" == "a"` is true. There is no string type and no length: scan for the NUL with `load(u8, padd(u8, s, i))`. Writing through a string pointer is undefined behaviour. A string literal is not a compile-time constant.
- External functions: `extern fn name(a: T, b: U) -> R;` declares a function defined outside the module, with the C calling convention and the symbol `name` (no module prefix). It is called like any function. The declared types are passed exactly as written, so they must match the C prototype of the target (`i32` for `int`, `ptr` for any pointer, `u64` for `size_t` on a 64-bit target). `i8`/`i16` are sign-extended and `u8`/`u16`/`bool` zero-extended at the call. Variadic functions such as `printf` cannot be declared. `main` cannot be extern and an extern name cannot repeat a function in the module. The program is linked with the platform C library, so `fopen`, `fread`, `fwrite`, `fclose`, `strlen`, `exit` and the rest of libc are available (see `examples/file_io.by`). Calling an undefined symbol is a link error, not a compile error.
- Shifts: `a << n` and `a >> n` are defined for integer types only, and `n` has the same type as `a` (an unsuffixed literal count takes it). `<<` discards the bits shifted out; `>>` is arithmetic (sign-filling) for signed types and logical for unsigned types. A count that is greater than or equal to the bit width of the type, including any negative count, traps at run time and is an error in a constant expression.
- Floating point semantics: IEEE 754 binary32 and binary64. `+ - * /` follow IEEE rules (division by zero gives infinity or NaN, it does not trap), `%` is `fmod`, unary `-` flips the sign. `& | ^ ~` are rejected. Comparisons are ordered: with a NaN operand every comparison except `!=` is false and `!=` is true. Casts between integers and floats and between `f32` and `f64` are explicit; float to integer saturates and maps NaN to 0; `bool` and floats do not convert. A constant expression whose result is NaN is not folded and is computed at run time.
- Operators and punctuation: `( ) { } , : ; -> = == != < <= > >= + - * / % & | ^ ~ ! && ||`.

## Grammar

```
module      = "module" IDENT ";" { item }
item        = function | constant
constant    = "const" IDENT ":" type "=" expr ";"
function    = "fn" IDENT "(" [ param { "," param } ] ")" [ "->" type ] block
param       = IDENT ":" type
type        = "i8" | "i16" | "i32" | "i64" | "u8" | "u16" | "u32" | "u64" | "f32" | "f64" | "ptr" | "bool" | "void"
block       = "{" { stmt } "}"
stmt        = let | assign | if | while | return | "break" ";" | "continue" ";" | call ";" | block
let         = "let" [ "mut" ] IDENT ":" type "=" expr ";"
assign      = IDENT "=" expr ";"
if          = "if" expr block [ "else" ( if | block ) ]
while       = "while" expr block
return      = "return" [ expr ] ";"
expr        = binary
binary      = cast { BINOP cast }
cast        = unary { "as" type }
unary       = ( "-" | "!" | "~" ) unary | primary
primary     = INT | "true" | "false" | IDENT | IDENT "(" [ expr { "," expr } ] ")" | "(" expr ")"
```

`void` is valid only as a function return type. A function without `->` returns `void`.

Binary operator precedence, tightest first (all left associative):

| Level | Operators |
|---|---|
| 9 | `*` `/` `%` |
| 8 | `+` `-` |
| 7 | `<<` `>>` |
| 6 | `&` |
| 5 | `^` |
| 4 | `\|` |
| 3 | `==` `!=` `<` `<=` `>` `>=` |
| 2 | `&&` |
| 1 | `\|\|` |

Unary operators bind tighter than `as`, which binds tighter than every binary operator.

## Types and conversions

- Every expression has exactly one type. There are no implicit conversions.
- Binary operands must have identical types. Result type is the operand type, or `bool` for comparisons and logical operators.
- `+ - * / %` require integers. `& | ^` require integers or `bool`. `== !=` require integers or `bool`. `< <= > >=` require integers. `&& || !` require `bool`. Unary `-` requires a signed integer. `~` requires an integer.
- An unsuffixed integer literal takes its type from context: the declared type of a `let`, `const`, parameter or return type, or the type of the other operand of a binary operator. If no type can be determined, it is an error. A literal must fit its type (`-128` fits `i8`; `128` does not).
- `x as T` converts between integer types and from `bool` to an integer. Integer to `bool` is not allowed; compare with zero. Conversion rule: truncate when narrowing; sign-extend when widening from a signed type; zero-extend when widening from an unsigned type or `bool`; same-width conversion reinterprets the bits.

## Arithmetic semantics

- `+`, `-`, `*` and unary `-` wrap modulo 2^N (two's complement). There is no undefined overflow.
- `/` and `%` truncate toward zero. Division or remainder by zero traps. Signed division or remainder of the minimum value by `-1` traps. A trap terminates the process abnormally (hardware trap instruction).
- `~` flips all bits.
- Comparisons use signed ordering for signed types and unsigned ordering for unsigned types.
- Operands are evaluated left to right. `&&` and `||` short-circuit. `&`, `|`, `^` do not.

## Declarations and scope

- Functions and constants share one global namespace; duplicates are errors. Functions may be used before their definition. A constant may only refer to earlier constants.
- `const` initializers must be compile-time constant: literals, other constants, and unary, binary, comparison and cast operations on them. A constant division by zero is a compile error.
- Variables require an explicit type and an initializer. They are immutable unless declared `let mut`. Parameters are immutable.
- A block opens a scope. Redeclaring a name in the same scope is an error; an inner scope may shadow an outer name. Locals shadow constants.

## Control flow

- `if` and `while` conditions must be `bool`. Braces are mandatory.
- `break` and `continue` are valid only inside `while`.
- Statements after `return`, `break`, `continue`, or an `if`/`else` where both branches terminate, are rejected as unreachable.
- A non-void function must return on every path. A `while` loop is never assumed to terminate the function, even `while true`.

## Entry point and output

A program that builds an executable must define `fn main() -> i32`. Its return value is the process exit code (the operating system may keep only the low 8 bits).

## Diagnostics

Format: `file:line:column: error[category]: message`. Categories: `lexical`, `syntax`, `type`, `semantic`, `toolchain`. The compiler reports the first error only.

## Not yet implemented

Typed pointers, nested or array-valued struct fields, struct-valued fields, typed function pointers, array parameters and returns, array copies, multiple files, SIMD, atomics, threads, inline assembly, system interface.
