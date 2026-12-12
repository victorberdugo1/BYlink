#include "harness.h"
#include "parser/parser.h"
#include "semantic/sema.h"

using namespace bylink;

namespace {

void accept(const std::string& body) {
  ast::Module m = parse("module t;\n" + body);
  analyze(m);
}

void reject(const std::string& body, Category category, const std::string& fragment) {
  try {
    accept(body);
  } catch (const CompileError& e) {
    CHECK(e.category() == category);
    if (std::string(e.what()).find(fragment) == std::string::npos) {
      harness::reportFailure(__FILE__, __LINE__, "message '" + std::string(e.what()) + "' lacks '" + fragment + "'");
    }
    return;
  }
  harness::reportFailure(__FILE__, __LINE__, "program was accepted: " + body);
}

}

TEST(sema_accepts_valid_programs) {
  accept("fn main() -> i32 { let x: i64 = 5; let y: i64 = x * 2 + 1; return (y as i32) - 1; }");
  accept("const A: u8 = 200; const B: u8 = A + 55; fn main() -> i32 { return B as i32; }");
  accept("fn f(a: bool) -> bool { return !a || a && true; }");
  accept("fn main() -> i32 { let mut i: i32 = 0; while true { if i > 3 { break; } i = i + 1; } return i; }");
  accept("fn a() -> i32 { return b(); } fn b() -> i32 { return 1; }");
  accept("fn f(x: i8) -> i8 { return -x; } fn g() -> i8 { return -128; }");
}

TEST(sema_type_errors) {
  reject("fn f() -> i32 { let x: i32 = 1; let y: i64 = x; return 0; }", Category::Type, "expected 'i64' but found 'i32'");
  reject("fn f(a: i32, b: i64) -> i32 { return a + b; }", Category::Type, "different types");
  reject("fn f() -> i32 { return true; }", Category::Type, "expected 'i32' but found 'bool'");
  reject("fn f() -> i32 { return 300u8; }", Category::Type, "does not fit");
  reject("fn f() -> i8 { return 128; }", Category::Type, "does not fit");
  reject("fn f() -> u8 { return -1; }", Category::Type, "does not fit");
  reject("fn f(a: u32) -> u32 { return -a; }", Category::Type, "signed integer");
  reject("fn f(a: i32) -> bool { return a; }", Category::Type, "expected 'bool'");
  reject("fn f(a: i32) -> i32 { if a { return 1; } return 0; }", Category::Type, "expected 'bool'");
  reject("fn f() -> bool { return 1 < 2; }", Category::Type, "cannot infer");
  reject("fn f(a: i32) -> bool { return a as bool; }", Category::Type, "compare with zero");
  reject("fn f(a: bool, b: bool) -> bool { return a < b; }", Category::Type, "not supported for type 'bool'");
  reject("fn f() { return 1; }", Category::Type, "void function");
  reject("fn f() -> i32 { return; }", Category::Type, "expected a return value");
  reject("fn g() { } fn f() -> i32 { return g(); }", Category::Type, "'void'");
  reject("fn f(a: i32) -> i32 { return f(true); }", Category::Type, "expected 'i32' but found 'bool'");
}

TEST(sema_semantic_errors) {
  reject("fn f() -> i32 { return x; }", Category::Semantic, "undefined variable 'x'");
  reject("fn f() -> i32 { return g(); }", Category::Semantic, "undefined function 'g'");
  reject("fn f() -> i32 { let x: i32 = 1; x = 2; return x; }", Category::Semantic, "immutable");
  reject("const K: i32 = 1; fn f() -> i32 { K = 2; return K; }", Category::Semantic, "constant");
  reject("fn f() -> i32 { let a: i32 = 1; let a: i32 = 2; return a; }", Category::Semantic, "already declared");
  reject("fn f(a: i32, a: i32) -> i32 { return a; }", Category::Semantic, "already declared");
  reject("fn f() { } fn f() { }", Category::Semantic, "already defined");
  reject("fn f(a: i32) -> i32 { return f(1, 2); }", Category::Semantic, "expects 1 argument");
  reject("fn f() { break; }", Category::Semantic, "outside of a loop");
  reject("fn f() -> i32 { return 1; return 2; }", Category::Semantic, "unreachable");
  reject("fn f(a: bool) -> i32 { if a { return 1; } }", Category::Semantic, "every path");
  reject("fn f() -> i32 { while true { return 1; } }", Category::Semantic, "every path");
  reject("fn main(a: i32) -> i32 { return a; }", Category::Semantic, "'main' must have");
  reject("fn main() { }", Category::Semantic, "'main' must have");
  reject("const K: i32 = 1 / 0; fn f() { }", Category::Semantic, "division by zero");
  reject("fn g() -> i32 { return 1; } const K: i32 = g(); fn f() { }", Category::Semantic, "not a compile-time constant");
}

TEST(sema_scoping) {
  accept("fn f() -> i32 { let a: i32 = 1; { let a: i32 = 2; } return a; }");
  reject("fn f() -> i32 { { let b: i32 = 2; } return b; }", Category::Semantic, "undefined variable 'b'");
}

TEST(sema_floats) {
  accept("fn main() -> i32 { let x: f64 = 1.5; let y: f32 = 2f32; let z: f64 = -x * 2.0 + 1e2; if z > 0.0 { return (y as f64 + z) as i32; } return 0; }");
  accept("const PI: f64 = 3.14159; const TAU: f64 = PI * 2.0; fn main() -> i32 { return TAU as i32; }");
  accept("fn f(a: f64, b: f64) -> f64 { return a % b; }");
  reject("fn f() -> f64 { return 1; }", Category::Type, "1.0");
  reject("fn f(a: f64, b: f32) -> f64 { return a + b; }", Category::Type, "different types");
  reject("fn f(a: f64) -> f64 { return a & a; }", Category::Type, "");
  reject("fn f(a: f64) -> f64 { return ~a; }", Category::Type, "");
  reject("fn f(a: bool) -> f64 { return a as f64; }", Category::Type, "");
  reject("fn f(a: f64) -> bool { return a as bool; }", Category::Type, "");
  reject("fn f() -> i32 { let a: i32 = 1.5; return a; }", Category::Type, "cannot initialise");
  reject("const K: f32 = 1e39; fn f() { }", Category::Type, "does not fit");
}

TEST(sema_arrays) {
  accept("fn main() -> i32 { let mut a: [i32; 4]; a[0] = 5; a[1u8] = a[0] + 1; let i: i64 = 2; a[i] = a[1]; return a[i] + a[3]; }");
  accept("fn main() -> i32 { let mut f: [f64; 2]; f[1] = 2.5; return f[1] as i32; }");
  accept("fn main() -> i32 { let mut b: [bool; 2]; b[0] = true; if b[0] && !b[1] { return 1; } return 0; }");
  reject("fn f() { let a: [i32; 4]; }", Category::Semantic, "let mut");
  reject("fn f() { let mut a: [i32; 0]; }", Category::Syntax, "between 1 and");
  reject("fn f() { let mut a: [i32; 70000]; }", Category::Syntax, "between 1 and");
  reject("fn f() { let mut a: [void; 2]; }", Category::Syntax, "void");
  reject("fn f() -> i32 { let mut a: [i32; 4]; return a; }", Category::Type, "index it");
  reject("fn f() { let mut a: [i32; 4]; a = 1; }", Category::Type, "as a whole");
  reject("fn f() -> i32 { let mut a: [i32; 4]; return a[4]; }", Category::Semantic, "out of bounds");
  reject("fn f() { let mut a: [i32; 4]; a[-1i32] = 0; }", Category::Semantic, "index -1");
  reject("fn f() -> i32 { let x: i32 = 1; return x[0]; }", Category::Type, "not an array");
  reject("fn f() -> i32 { return y[0]; }", Category::Semantic, "not defined");
  reject("fn f() -> i32 { let mut a: [i32; 4]; return a[1.5]; }", Category::Type, "");
  reject("fn f() -> i32 { let mut a: [i32; 4]; return a[true]; }", Category::Type, "integer");
  reject("fn f() { let mut a: [i32; 4]; a[0] = 1u8; }", Category::Type, "");
}

TEST(sema_pointers) {
  accept("fn get(p: ptr, i: i64) -> i32 { return load(i32, padd(i32, p, i)); } fn main() -> i32 { let mut a: [i32; 4]; a[2] = 7; return get(&a[0], 2); }");
  accept("fn put(p: ptr) { store(f64, p, 1.5); } fn run() { let mut a: [f64; 1]; put(&a[0]); }");
  accept("fn f(p: ptr) -> bool { return p == null || p != null; }");
  accept("fn f(p: ptr) -> u64 { return p as u64; } fn g(x: u64) -> ptr { return x as ptr; }");
  accept("const N: ptr = null; fn f() -> ptr { return N; }");
  accept("fn f(p: ptr) { let mut q: ptr = p; q = padd(u8, q, 3u8); }");
  reject("fn f(p: ptr) -> bool { return p < p; }", Category::Type, "not supported");
  reject("fn f(p: ptr) -> ptr { return p + p; }", Category::Type, "not supported");
  reject("fn f(p: ptr) -> i32 { return p as i32; }", Category::Type, "only to and from");
  reject("fn f(x: i32) -> ptr { return x as ptr; }", Category::Type, "only to and from");
  reject("fn f() -> ptr { return 0; }", Category::Type, "");
  reject("fn f(x: i32) -> i32 { return load(i32, x); }", Category::Type, "expected 'ptr'");
  reject("fn f(p: ptr) { store(i32, p, 1u8); }", Category::Type, "");
  reject("fn f(p: ptr) -> ptr { return padd(i32, p, 1.5); }", Category::Type, "");
  reject("fn f(p: ptr) { store(void, p, 1); }", Category::Syntax, "void");
  reject("fn f() -> ptr { let mut a: [i32; 2]; return &a[2]; }", Category::Semantic, "out of bounds");
  reject("fn f() -> ptr { let x: i32 = 1; return &x[0]; }", Category::Type, "not an array");
  reject("fn f(a: i32) -> i32 { return -null; }", Category::Type, "");
}

TEST(sema_structs) {
  const std::string point = "struct Point { x: f64, y: f64 }\n";
  accept(point + "fn main() -> i32 { let mut p: Point; p.x = 1.5; p.y = p.x * 2.0; return p.y as i32; }");
  accept("struct Mixed { a: u8, b: i32, c: u8, d: f64, e: ptr }\nfn f() -> u64 { return sizeof(Mixed) + sizeof(i16) + sizeof(ptr); }");
  accept(point + "fn get(p: ptr) -> f64 { return load(Point.y, p); } fn put(p: ptr, v: f64) { store(Point.x, p, v); } fn main() -> i32 { let mut q: Point; put(&q, 2.0); return get(&q) as i32; }");
  accept(point + "fn f(p: ptr, n: u8) -> ptr { return padd(Point, p, n); } fn g() -> ptr { let mut a: Point; return &a.y; }");
  accept("fn main() -> i32 { let mut p: Later; p.v = 3; return p.v; }\nstruct Later { v: i32 }");
  reject("struct A { x: i32 } struct A { y: i32 }\nfn f() { }", Category::Semantic, "already defined");
  reject("struct A { x: i32, x: i32 }\nfn f() { }", Category::Semantic, "duplicate field");
  reject("struct A { x: i32 }\nfn f() { let a: A; }", Category::Semantic, "let mut");
  reject("fn f() { let mut a: Nope; }", Category::Semantic, "unknown struct");
  reject("struct A { x: i32 }\nfn f() { let mut a: A; a.y = 1; }", Category::Semantic, "no field");
  reject("struct A { x: i32 }\nfn f() { let mut a: A; a.x = 1u8; }", Category::Type, "");
  reject("struct A { x: i32 }\nfn f() -> i32 { let mut a: A; return a; }", Category::Type, "access a field");
  reject("struct A { x: i32 }\nfn f() { let mut a: A; a = 1; }", Category::Type, "as a whole");
  reject("struct A { x: i32 }\nfn f() -> i32 { let a: i32 = 1; return a.x; }", Category::Type, "not a struct");
  reject("struct A { x: i32 }\nfn f(p: ptr) -> i32 { return load(A, p); }", Category::Type, "whole struct");
  reject("struct A { x: i32 }\nfn f() -> ptr { let x: i32 = 1; return &x; }", Category::Type, "not a struct");
  reject("struct A { x: i32 }\nfn f() -> ptr { let mut a: A; a[0] = 1; return null; }", Category::Type, "not an array");
  reject("struct A { x: void }\nfn f() { }", Category::Syntax, "void");
  reject("struct A { }\nfn f() { }", Category::Syntax, "field name");
}

TEST(sema_struct_arrays) {
  const std::string pair = "struct P { a: i32, b: u8 }\n";
  accept(pair + "fn main() -> i32 { let mut v: [P; 4]; v[1].a = 5; v[2].b = 3u8; return v[1].a + v[2].b as i32; }");
  accept(pair + "fn f() -> ptr { let mut v: [P; 4]; return &v[3]; }");
  accept(pair + "fn f(i: i32) -> i32 { let mut v: [P; 2]; v[i].a = 1; return load(P.a, &v[i]); }");
  reject(pair + "fn f() { let mut v: [P; 4]; v[4].a = 1; }", Category::Semantic, "out of bounds");
  reject(pair + "fn f() -> i32 { let mut v: [P; 4]; return v[0].c; }", Category::Semantic, "no field");
  reject(pair + "fn f() { let mut v: [P; 4]; v[0] = 1; }", Category::Type, "struct value");
  reject(pair + "fn f() -> i32 { let mut v: [P; 4]; return v[0]; }", Category::Type, "holds structs");
  reject(pair + "fn f() { let v: [P; 4]; }", Category::Semantic, "let mut");
  reject(pair + "fn f() { let mut v: [Nope; 4]; }", Category::Semantic, "unknown struct");
  reject(pair + "fn f() { let mut v: [P; 20000]; }", Category::Semantic, "exceeds");
  reject(pair + "fn f() -> i32 { let mut v: [P; 4]; return v.a; }", Category::Type, "not a struct");
  reject(pair + "fn f() -> i32 { let mut v: P; return v[0].a; }", Category::Type, "not an array");
  reject("fn f() -> i32 { let mut v: [i32; 4]; return v[0].a; }", Category::Type, "not an array of structs");
  reject(pair + "fn f() { let mut v: [P; 4]; v = 1; }", Category::Type, "as a whole");
}

TEST(sema_static_variables) {
  accept("static n: i32;\nfn main() -> i32 { n = 5; return n; }");
  accept("static buf: [u8; 16];\nfn main() -> i32 { buf[3] = 7u8; return buf[3] as i32; }");
  accept("struct P { a: i32, b: u8 }\nstatic p: P;\nstatic v: [P; 3];\nfn main() -> i32 { p.a = 1; v[2].b = 2u8; let mut q: P; q = p; copy(P, &v[0], &p); return q.a; }");
  accept("static n: i32;\nfn main() -> i32 { let n: i32 = 9; return n; }");
  accept("fn main() -> i32 { return later; }\nstatic later: i32;");
  accept("static hook: ptr;\nfn f() -> i32 { return 4; }\nfn main() -> i32 { hook = &f; return callptr(i32, hook); }");
  reject("static n: i32;\nstatic n: i32;\nfn main() -> i32 { return 0; }", Category::Semantic, "already defined");
  reject("const n: i32 = 1;\nstatic n: i32;\nfn main() -> i32 { return 0; }", Category::Semantic, "already defined");
  reject("fn n() { }\nstatic n: i32;\nfn main() -> i32 { return 0; }", Category::Semantic, "already defined");
  reject("static buf: [u8; 4];\nfn main() -> i32 { buf[4] = 1u8; return 0; }", Category::Semantic, "out of bounds");
  reject("static buf: [u8; 4];\nfn main() -> i32 { return buf; }", Category::Type, "cannot be used as a value");
  reject("static n: i32;\nconst c: i32 = n;\nfn main() -> i32 { return 0; }", Category::Semantic, "compile-time constant");
  reject("static n: Nope;\nfn main() -> i32 { return 0; }", Category::Semantic, "unknown struct");
  reject("static n: void;\nfn main() -> i32 { return 0; }", Category::Syntax, "");
  reject("static n: [i32; 0];\nfn main() -> i32 { return 0; }", Category::Syntax, "");
  reject("static n: i32 = 1;\nfn main() -> i32 { return 0; }", Category::Syntax, "';'");
}

TEST(sema_struct_by_value) {
  const std::string defs = "struct P { a: i32, b: u8 }\nstruct Q { a: i32 }\n";
  accept(defs + "fn take(p: P) -> i32 { return p.a; }\nfn main() -> i32 { let mut x: P; return take(x); }");
  accept(defs + "fn make(a: i32) -> P { let mut r: P; r.a = a; return r; }\nfn main() -> i32 { let mut x: P; x = make(3i32); return x.a; }");
  accept(defs + "fn id(p: P) -> P { return p; }\nfn main() -> i32 { let mut x: P; let mut y: P; y = id(id(x)); return y.a; }");
  accept(defs + "fn make() -> P { let mut r: P; return r; }\nfn take(p: P) { }\nfn main() -> i32 { take(make()); make(); return 0; }");
  accept(defs + "static g: P;\nfn take(p: P) { }\nfn main() -> i32 { let mut v: [P; 2]; take(g); take(v[1]); v[0] = g; g = v[1]; return 0; }");
  accept(defs + "fn take(p: P, n: i32) -> i32 { p.a = n; return p.a; }\nfn main() -> i32 { let mut x: P; return take(x, 1i32); }");
  accept(defs + "fn take(p_in: i32, p: P) -> i32 { return p_in + p.a; }\nfn main() -> i32 { let mut x: P; return take(1i32, x); }");
  reject(defs + "fn take(p: P) { }\nfn main() -> i32 { let mut q: Q; take(q); return 0; }", Category::Type, "struct value of type 'P'");
  reject(defs + "fn take(p: P) { }\nfn main() -> i32 { take(1i32); return 0; }", Category::Type, "struct value of type 'P'");
  reject(defs + "fn take(p: P) { }\nfn main() -> i32 { take(); return 0; }", Category::Semantic, "expects 1 argument");
  reject(defs + "fn make() -> P { let mut r: Q; return r; }\nfn main() -> i32 { return 0; }", Category::Type, "struct value of type 'P'");
  reject(defs + "fn make() -> P { return; }\nfn main() -> i32 { return 0; }", Category::Type, "return value");
  reject(defs + "fn make() -> P { let mut r: P; }\nfn main() -> i32 { return 0; }", Category::Semantic, "every path");
  reject(defs + "fn make() -> P { let mut r: P; return r; }\nfn main() -> i32 { let x: i32 = make(); return 0; }", Category::Type, "must be assigned");
  reject(defs + "fn make() -> P { let mut r: P; return r; }\nfn main() -> i32 { let p: ptr = make(); return 0; }", Category::Type, "must be assigned");
  reject(defs + "fn make() -> P { let mut r: P; return r; }\nfn main() -> i32 { let mut x: Q; x = make(); return 0; }", Category::Type, "as a whole");
  reject(defs + "fn f() -> i32 { let mut r: P; return r; }\nfn main() -> i32 { return 0; }", Category::Type, "cannot be used as a value");
  reject(defs + "extern fn c(p: P);\nfn main() -> i32 { return 0; }", Category::Semantic, "by value");
  reject(defs + "extern fn c() -> P;\nfn main() -> i32 { return 0; }", Category::Semantic, "by value");
  reject(defs + "fn take(p: Nope) { }\nfn main() -> i32 { return 0; }", Category::Semantic, "unknown struct");
  reject(defs + "fn make() -> Nope { }\nfn main() -> i32 { return 0; }", Category::Semantic, "unknown struct");
  reject(defs + "fn take(p: P, p: P) { }\nfn main() -> i32 { return 0; }", Category::Semantic, "already declared");
  reject(defs + "fn main() -> P { let mut r: P; return r; }", Category::Semantic, "'main' must have");
}

TEST(sema_struct_copy) {
  const std::string pair = "struct P { a: i32, b: u8 }\nstruct Q { a: i32, b: u8 }\n";
  accept(pair + "fn main() -> i32 { let mut x: P; let mut y: P; y.a = 4; x = y; return x.a; }");
  accept(pair + "fn main() -> i32 { let mut v: [P; 2]; let mut y: P; copy(P, &v[1], &y); copy(P, &y, &v[0]); return 0; }");
  reject(pair + "fn f() { let mut x: P; let mut y: Q; x = y; }", Category::Type, "as a whole");
  reject(pair + "fn f() { let mut x: P; let y: i32 = 1; x = y; }", Category::Type, "as a whole");
  reject(pair + "fn f() { let mut x: P; x = x.a; }", Category::Type, "as a whole");
  reject(pair + "fn f() { let mut x: P; let mut v: [P; 2]; x = v; }", Category::Type, "as a whole");
  reject(pair + "fn f() { let mut x: P; copy(Nope, &x, &x); }", Category::Semantic, "unknown struct");
  reject(pair + "fn f() { let mut x: P; copy(P, 1i32, &x); }", Category::Type, "'ptr'");
}

TEST(sema_function_pointers) {
  const std::string add = "fn add(a: i32, b: i32) -> i32 { return a + b; }\n";
  accept(add + "fn main() -> i32 { let f: ptr = &add; return callptr(i32, f, 1i32, 2i32); }");
  accept(add + "fn run(f: ptr) -> i32 { return callptr(i32, f, 3i32, 4i32); } fn main() -> i32 { return run(&add); }");
  accept("fn hit() { }\nfn main() -> i32 { callptr(void, &hit); return 0; }");
  accept("fn later() -> i32 { return 1; }\nfn main() -> i32 { return callptr(i32, &later) + callptr(i32, &back); }\nfn back() -> i32 { return 2; }");
  accept("extern fn abs(x: i32) -> i32;\nfn main() -> i32 { return callptr(i32, &abs, 0i32 - 5i32); }");
  reject("fn main() -> i32 { return callptr(i32, &nope); }", Category::Semantic, "");
  reject(add + "fn main() -> i32 { return callptr(i32, 5, 1i32, 2i32); }", Category::Type, "");
  reject(add + "fn main() -> i32 { let x: i32 = callptr(void, &add, 1i32, 2i32); return x; }", Category::Type, "void");
  reject(add + "fn main() -> i32 { return callptr(i32); }", Category::Syntax, "");
  reject(add + "fn main() -> i32 { let f: ptr = &add; return f(1i32, 2i32); }", Category::Semantic, "undefined function");
  reject(add + "fn main() -> i32 { return (&add) as i32; }", Category::Type, "");
}

TEST(sema_strings) {
  accept("fn f() -> ptr { return \"hello\"; }");
  accept("fn f() -> i32 { return load(u8, \"A\") as i32; }");
  accept("fn f() -> bool { return \"a\" == \"a\"; }");
  reject("fn f() -> i32 { return \"x\"; }", Category::Type, "");
  reject("fn f() -> ptr { return \"x\" + 1; }", Category::Type, "");
  reject("const S: ptr = \"x\"; fn f() { }", Category::Semantic, "compile-time constant");
}

TEST(sema_extern_functions) {
  accept("extern fn strlen(s: ptr) -> u64;\nfn main() -> i32 { return strlen(\"abc\") as i32; }");
  accept("extern fn exit(code: i32);\nfn main() -> i32 { exit(3); return 0; }");
  accept("extern fn later(a: f64, b: i16) -> f32;\nfn f() -> f32 { return later(1.5, 2i16); }");
  reject("extern fn main() -> i32;", Category::Semantic, "cannot be declared extern");
  reject("extern fn f(); fn f() { }", Category::Semantic, "already");
  reject("extern fn f(a: i32);\nfn g() { f(1u8); }", Category::Type, "");
  reject("extern fn f(a: i32);\nfn g() { f(); }", Category::Semantic, "expects 1");
  reject("extern fn f(a: void);", Category::Syntax, "void");
  reject("extern fn f()\nfn g() { }", Category::Syntax, "';'");
  reject("extern f();", Category::Syntax, "'fn'");
}

TEST(sema_shifts) {
  accept("fn f(a: u32, n: u32) -> u32 { return (a << n) | (a >> 3) & 255; }");
  accept("fn f(a: i64) -> i64 { return a >> 63 << 1; }");
  accept("const MASK: u32 = (1 << 12) - 1; fn f() -> u32 { return MASK; }");
  reject("fn f(a: u32, n: u8) -> u32 { return a << n; }", Category::Type, "different types");
  reject("fn f(a: f64) -> f64 { return a << 1.0; }", Category::Type, "not supported");
  reject("fn f(a: bool) -> bool { return a << a; }", Category::Type, "not supported");
  reject("fn f(a: ptr) -> ptr { return a >> a; }", Category::Type, "not supported");
  reject("const BAD: u8 = 1u8 << 8u8; fn f() { }", Category::Semantic, "shift out of range");
}
