# BYlink IR Specification, version 0 (`.byir`)

The IR is produced after semantic analysis and is printable (`bylc --emit-ir`) but the text form is not parseable. Its binary encoding is `.byb`, specified in `BYB_FORMAT_SPECIFICATION.md`.

The IR is target independent: integer types of fixed width, virtual registers, numbered slots, no pointers and no physical registers. Function and module names are ASCII identifiers; the verifier enforces this. Details of what varies by target are in `PORTABILITY_ARCHITECTURE.md`.

## Structure

A module contains functions. A function has typed parameters, a return type, a list of typed slots, and a list of basic blocks numbered `bb0..`. `bb0` is the entry block. Every block ends with exactly one terminator (`br`, `condbr`, `ret`) and contains no other terminator.

Parameters occupy registers `%0..%(n-1)`. The entry block stores each parameter into slot `$i` (slots `0..n-1` are the parameters, followed by locals, followed by compiler temporaries).

Registers are defined exactly once. Mutable state lives only in slots, accessed with `load` and `store`; there are no phi nodes. LLVM promotes slots to registers.

## Text format

```
byir 0
module NAME

func @NAME(T %0, T %1) -> R {
  slot $0: T
  slot $1: T[N]
bb0:
  store T %0, $0
  %2 = load T $0
  %3 = add T %2, 5
  condbr %4, bb1, bb2
bb1:
  ret T %3
}
```

A slot is scalar (`T`) or an array of `N` elements (`T[N]`, `1 <= N <= 65536`). `load` and `store` address scalar slots only. `zero $s` fills an array slot with zeros, `loadelem T $s[idx]` and `storeelem T $s[idx], v` access one element; `idx` is any integer type and an index outside `0..N-1` (negative values included) traps.

A slot may also be a blob (`void[N]`, `1 <= N <= 65536` bytes) that holds a struct; `zero` accepts it and `offaddr $s+K` yields a `ptr` to byte `K` of the blob (`K < N`), which is then accessed with `ptrload` and `ptrstore`. Struct layout is resolved before the IR, so the IR has no struct types.

A function with no blocks is an external declaration: it has parameters and a return type, no slots and no registers, and is printed as `extern @name(types) -> ret`. Calls to it use the C calling convention and the plain symbol name.

A module carries static variables (`static $gN: T`, `T[len]` for arrays and blobs, at most 65536, zero-initialised, one copy per program). Instructions that name a slot (`load`, `store`, `loadelem`, `storeelem`, `elemaddr`, `offaddr`, `zero`) reach them as `$gN`; in `.byb` a static slot id is `N` with bit 30 set (`1 << 30`). A module carries a string table (`string #N "..."`, at most 65536 strings of at most 65536 bytes); `memcopy N %d, %s` copies `N` bytes (1..65536) from `%s` to `%d` with memmove semantics (overlap is allowed); a null operand traps. `funcaddr @f` yields a `ptr` to function `f` (internal or extern). `callptr T %p(args)` calls through a pointer with the C calling convention; the signature is the result type plus the argument types, nothing checks it against the target (a mismatch is undefined behaviour) and a null target traps. `straddr #N` yields a `ptr` to the N-th string followed by a NUL.

`elemaddr T $s[idx]` yields a `ptr` to an element with the same bounds trap as `loadelem`. On a blob slot it is written `elemaddr void $s[idx] stride K`: `K` must divide the blob size, the index is checked against `size / K` and the result points `idx * K` bytes into the blob. `ptrload T p` and `ptrstore T p, v` access memory through a pointer and trap on null; `ptradd T p, n` is `p + n * sizeof(T)`. Pointer comparison is `cmp eq|ne ptr`; `cast` converts `ptr` to and from `u64` only.

Constants print as plain decimal (signed types signed, unsigned types unsigned), `true`/`false`, or for floats a round-trip decimal (`%.9g` for f32, `%.17g` for f64), `nan`, `inf` or `-inf`. Types: `i8 i16 i32 i64 u8 u16 u32 u64 f32 f64 ptr bool void`. The only `ptr` constant is `null`. Float `add sub mul div rem` follow IEEE 754 (no trap), float comparisons are ordered (`!=` is unordered-or-not-equal), float `and or xor shl shr` are invalid, `shl` and `shr` (arithmetic for signed types) trap when the count is at least the bit width, and a cast to an integer from a float saturates with NaN as 0. Signedness is carried by the type and selects signed or unsigned division, remainder, comparison and extension.

## Optimization passes (run at -O1 and above)

1. Constant folding of `add sub mul div rem and or xor shl shr`, `cmp` and `cast` with constant operands, using the same arithmetic routines as the compile-time constant evaluator. Trapping operations (division by zero, MIN / -1, an out-of-range shift count) are never folded.
2. `condbr` with a constant condition becomes `br`.
3. Unreachable block removal.

The passes repeat until nothing changes. At `-O0` none of them run. Further optimization is performed by Clang/LLVM at the chosen level.

## Lowering to LLVM IR

- Types map to `iN` (`bool` is `i1`); signedness only selects instructions.
- `main` is emitted with external linkage as `@main`; every other function is `internal` and named `@"module.name"`.
- Slots become `alloca` instructions in the entry block.
- `div`/`rem` are emitted with an explicit check that branches to `llvm.trap` on zero divisor and, for signed types, on MIN / -1.
- Same-width casts emit no instruction.
- `target triple` is the output of `clang -dumpmachine`.
