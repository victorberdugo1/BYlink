# BYlink Instruction Reference, version 0.1

Source constructs and the IR instruction each one lowers to. IR instructions operate on typed virtual registers (`%N`, assigned once) and typed stack slots (`$N`, one per local variable plus compiler temporaries).

| Source | IR | Semantics |
|---|---|---|
| `a + b` | `add T a, b` | wrapping addition |
| `a - b` | `sub T a, b` | wrapping subtraction |
| `a * b` | `mul T a, b` | wrapping multiplication |
| `a / b` | `div T a, b` | truncating; traps on zero divisor and on signed MIN / -1 |
| `a % b` | `rem T a, b` | truncating remainder; same traps as `div` |
| `a & b`, `a \| b`, `a ^ b` | `and`, `or`, `xor` | bitwise (integers and `bool`) |
| `-a` | `sub T 0, a` | wrapping negation, signed types only |
| `a << b`, `a >> b` | `shl`, `shr` | integers; count >= width traps; `>>` is arithmetic when signed |
| `~a` | `xor T a, all-ones` | bitwise not |
| `!a` | `xor bool a, true` | logical not |
| `a == b` etc. | `cmp eq\|ne\|lt\|le\|gt\|ge T a, b` | result `bool`; ordering follows signedness of `T` |
| `a && b`, `a \|\| b` | slot, `condbr`, blocks | short-circuit |
| `a as U` | `cast T a to U` | truncate, sign-extend, zero-extend or reinterpret |
| local read | `load T $s` | |
| `let`, assignment | `store T v, $s` | |
| `let mut a: [T; N];` | `zero $s` | array slot zero-filled |
| `a[i]` | `loadelem T $s[i]` | traps if `i` is outside `0..N-1` |
| `a[i] = v;` | `storeelem T $s[i], v` | same bounds check |
| `let mut s: S;` | `zero $s` | blob slot zero-filled |
| `s.f`, `s.f = v;` | `offaddr $s+K` then `ptrload T` / `ptrstore T` | `K` is the field offset |
| `extern fn f(a: T) -> R;` | function without blocks | C calling convention |
| `"text"` | `straddr #N` | string table entry, NUL-terminated |
| `&a[i]` | `elemaddr T $s[i]` | bounds-checked address |
| `let mut v: [S; N];` | `zero $s` | blob slot of `N * sizeof(S)` bytes |
| `v[i].f`, `v[i].f = v;` | `elemaddr void $s[i] stride sizeof(S)`, `ptradd i8`, `ptrload T` / `ptrstore T` | index checked against `N` |
| `a = b;` (structs), `copy(S, d, s);` | `memcopy sizeof(S) d, s` | memmove, traps on null |
| `&f` | `funcaddr @f` | address of a function |
| `callptr(R, p, a, ...)` | `callptr R %p(T a, ...)` | indirect call, traps on null |
| `load(T, p)` | `ptrload T p` | traps on null |
| `store(T, p, v);` | `ptrstore T p, v` | traps on null |
| `padd(T, p, n)` | `ptradd T p, n` | no bounds check |
| `f(args)` | `call R @f(T a, ...)` | evaluated left to right |
| `if`, `while`, `break`, `continue` | `br bbN`, `condbr c, bbT, bbF` | |
| `return e` | `ret T v` / `ret void` | |

Valid operand types per instruction are listed in `LANGUAGE_SPECIFICATION.md`, section Types and conversions.
