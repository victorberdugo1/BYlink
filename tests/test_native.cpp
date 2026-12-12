#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "driver/pipeline.h"
#include "harness.h"

#ifndef _WIN32
#include <sys/wait.h>
#endif

using namespace bylink;
namespace fs = std::filesystem;

namespace {

struct RunResult {
  bool exited = false;
  int code = -1;
  int rawStatus = 0;
};

fs::path scratch() {
  fs::path dir = fs::temp_directory_path() / "bylink-tests";
  fs::create_directories(dir);
  return dir;
}

RunResult run(const std::string& command) {
  RunResult r;
  r.rawStatus = std::system(command.c_str());
#ifdef _WIN32
  r.exited = true;
  r.code = r.rawStatus;
#else
  r.exited = WIFEXITED(r.rawStatus);
  r.code = r.exited ? WEXITSTATUS(r.rawStatus) : -1;
#endif
  return r;
}

std::string quoted(const fs::path& p) { return "\"" + p.string() + "\""; }

std::string exeName(const std::string& name) {
#ifdef _WIN32
  return name + ".exe";
#else
  return name;
#endif
}

RunResult compileAndRun(const std::string& source, OptLevel level, const std::string& name) {
  fs::path exe = scratch() / exeName(name);
  fs::remove(exe);
  BuildOptions options;
  options.opt = level;
  buildExecutable(source, name + ".by", exe.string(), options);
  return run(quoted(exe));
}

std::string readFile(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

void expectExit(const std::string& body, int expected, const std::string& name) {
  const OptLevel levels[] = {OptLevel::O0, OptLevel::O1, OptLevel::O2, OptLevel::O3, OptLevel::Os};
  for (OptLevel level : levels) {
    RunResult r = compileAndRun("module t;\n" + body, level, name);
    if (!r.exited || r.code != expected) {
      harness::reportFailure(name.c_str(), 0,
                             std::string("at -") + optFlag(level) + " exit code " + std::to_string(r.code) + " expected " + std::to_string(expected));
    }
  }
}

}

TEST(native_return_constant) { expectExit("fn main() -> i32 { return 42; }", 42, "n_const"); }

TEST(native_arithmetic) {
  expectExit("fn main() -> i32 { let a: i32 = 17; let b: i32 = 5; return a * b + a / b - a % b; }", 86, "n_arith");
}

TEST(native_wraparound_and_casts) {
  expectExit("fn main() -> i32 { let a: u8 = 250; let b: u8 = a + 10; return b as i32; }", 4, "n_wrap");
  expectExit("fn main() -> i32 { let a: i32 = 300; return (a as u8) as i32; }", 44, "n_trunc");
  expectExit("fn main() -> i32 { let a: i8 = -1; return (a as i32) + 101; }", 100, "n_sext");
  expectExit("fn main() -> i32 { let a: u8 = 255; return ((a as i32) == 255) as i32 + 20; }", 21, "n_zext");
  expectExit("fn main() -> i32 { let a: i32 = -1; let b: u32 = a as u32; return (b > 5u32) as i32 + 7; }", 8, "n_unsigned_cmp");
}

TEST(native_functions_and_recursion) {
  expectExit("fn fib(n: i32) -> i32 { if n < 2 { return n; } return fib(n - 1) + fib(n - 2); } fn main() -> i32 { return fib(10); }", 55, "n_fib");
  expectExit("fn add(a: i32, b: i32) -> i32 { return a + b; } fn main() -> i32 { return add(40, 2); }", 42, "n_add");
}

TEST(native_loops) {
  expectExit("fn main() -> i32 { let mut s: i32 = 0; let mut i: i32 = 1; while i <= 10 { s = s + i; i = i + 1; } return s; }", 55, "n_while");
  expectExit("fn main() -> i32 { let mut s: i32 = 0; let mut i: i32 = 0; while true { i = i + 1; if i > 10 { break; } if i % 2 == 0 { continue; } s = s + i; } return s; }", 25, "n_break");
}

TEST(native_conditionals) {
  expectExit("fn pick(a: i32) -> i32 { if a == 1 { return 10; } else if a == 2 { return 20; } else { return 30; } } fn main() -> i32 { return pick(1) + pick(2) + pick(3) - 50; }", 10, "n_elseif");
}

TEST(native_short_circuit_avoids_trap) {
  expectExit("fn main() -> i32 { let zero: i32 = 0; if false && (1 / zero == 0) { return 1; } if true || (1 / zero == 0) { return 7; } return 2; }", 7, "n_shortcircuit");
}

TEST(native_constants) {
  expectExit("const A: i32 = 6 * 7; const B: i32 = A - 2; fn main() -> i32 { return B; }", 40, "n_consts");
}

TEST(native_bitwise_and_unary) {
  expectExit("fn main() -> i32 { let a: i32 = 12; return (a & 10) + (a | 3) + (a ^ 5) + (~a) + 1 + (-a) + 12; }", 8 + 15 + 9 - 13 + 1 - 12 + 12, "n_bits");
}

TEST(native_division_by_zero_traps) {
  RunResult r = compileAndRun("module t;\nfn main() -> i32 { let zero: i32 = 0; return 1 / zero; }\n", OptLevel::O0, "n_trap");
  CHECK(r.rawStatus != 0);
#ifndef _WIN32
  CHECK(!r.exited || r.code > 128);
#endif
}

TEST(native_signed_overflow_division_traps) {
  RunResult r = compileAndRun("module t;\nfn main() -> i32 { let a: i32 = -2147483648; let b: i32 = -1; return a / b; }\n", OptLevel::O2, "n_trap_min");
  CHECK(r.rawStatus != 0);
}

TEST(native_examples) {
  struct Example {
    const char* file;
    int expected;
  };
  const Example examples[] = {{"hello.by", 42}, {"arithmetic.by", 54}, {"functions.by", 55}, {"control_flow.by", 56}, {"file_io.by", 47}};
  for (const Example& example : examples) {
    fs::path path = fs::path(BYLINK_EXAMPLES_DIR) / example.file;
    RunResult r = compileAndRun(readFile(path), OptLevel::O2, std::string("ex_") + example.file);
    CHECK(r.exited);
    CHECK_EQ(r.code, example.expected);
  }
}

TEST(cli_end_to_end) {
  fs::path exe = scratch() / exeName("cli_hello");
  fs::remove(exe);
  fs::path source = fs::path(BYLINK_EXAMPLES_DIR) / "hello.by";
  RunResult build = run(quoted(BYLC_PATH) + " " + quoted(source) + " -O3 -o " + quoted(exe));
  CHECK_EQ(build.code, 0);
  RunResult executed = run(quoted(exe));
  CHECK_EQ(executed.code, 42);
}

TEST(cli_diagnostics_and_exit_codes) {
  fs::path bad = scratch() / "bad.by";
  std::ofstream(bad) << "module bad;\nfn main() -> i32 {\n  return true;\n}\n";
  fs::path err = scratch() / "bad.err";
  RunResult r = run(quoted(BYLC_PATH) + " " + quoted(bad) + " -o " + quoted(scratch() / "bad_out") + " 2> " + quoted(err));
  CHECK_EQ(r.code, 1);
  std::string message = readFile(err);
  CHECK(message.find(":3:10: error[type]:") != std::string::npos);
  RunResult usage = run(quoted(BYLC_PATH) + " 2> " + quoted(err));
  CHECK_EQ(usage.code, 2);
  RunResult target = run(quoted(BYLC_PATH) + " " + quoted(fs::path(BYLINK_EXAMPLES_DIR) / "hello.by") + " --target riscv32-unknown-elf -o " + quoted(scratch() / "t_out") + " 2> " + quoted(err));
  CHECK_EQ(target.code, 2);
  CHECK(readFile(err).find("unsupported target") != std::string::npos);
  CHECK(!fs::exists(scratch() / "t_out"));
}

TEST(cli_emit_modes) {
  fs::path source = fs::path(BYLINK_EXAMPLES_DIR) / "functions.by";
  fs::path ll = scratch() / "functions.ll";
  fs::path ir = scratch() / "functions.byir";
  CHECK_EQ(run(quoted(BYLC_PATH) + " " + quoted(source) + " --emit-llvm -o " + quoted(ll)).code, 0);
  CHECK_EQ(run(quoted(BYLC_PATH) + " " + quoted(source) + " --emit-ir -o " + quoted(ir)).code, 0);
  CHECK(readFile(ll).find("define i32 @main()") != std::string::npos);
  CHECK(readFile(ir).find("func @fib(i32 %0) -> i32") != std::string::npos);
  CHECK_EQ(run(quoted(BYLC_PATH) + " --version").code, 0);
}

TEST(native_float_arithmetic) {
  expectExit("fn main() -> i32 { let a: f64 = 7.5; let b: f64 = 2.0; return ((a * b + a / b) as i32); }", 18, "n_fmath");
  expectExit("fn main() -> i32 { let a: f32 = 0.5f32; let b: f32 = a + a; return (b * 10f32) as i32; }", 10, "n_f32");
  expectExit("fn main() -> i32 { let a: f64 = 7.5; return (a % 2.0 * 10.0) as i32; }", 15, "n_frem");
  expectExit("fn main() -> i32 { let a: f64 = 2.0; let b: f64 = -a; return (b + 5.0) as i32; }", 3, "n_fneg");
}

TEST(native_float_compare_and_nan) {
  expectExit("fn main() -> i32 { let z: f64 = 0.0; let n: f64 = z / z; let mut r: i32 = 0; if n == n { r = r + 1; } if n != n { r = r + 2; } if n < 1.0 { r = r + 4; } let one: f64 = 1.0; if one < 2.0 { r = r + 8; } return r; }", 10, "n_nan");
  expectExit("fn main() -> i32 { let z: f64 = 0.0; let inf: f64 = 1.0 / z; if inf > 1e308 { return 1; } return 0; }", 1, "n_inf");
}

TEST(native_float_casts) {
  expectExit("fn main() -> i32 { let x: f64 = 300.7; return (x as u8) as i32; }", 255, "n_sat_hi");
  expectExit("fn main() -> i32 { let x: f64 = -4.0; return (x as u8) as i32; }", 0, "n_sat_lo");
  expectExit("fn main() -> i32 { let z: f64 = 0.0; return (z / z) as i32; }", 0, "n_sat_nan");
  expectExit("fn main() -> i32 { let i: i64 = 41; let f: f32 = i as f32; return (f as f64 + 1.0) as i32; }", 42, "n_i2f");
  expectExit("fn f(x: f64) -> f64 { return x * x; } fn main() -> i32 { return f(f(3.0)) as i32; }", 81, "n_fcall");
}

TEST(native_arrays) {
  expectExit("fn main() -> i32 { let mut a: [i32; 5]; let mut i: i32 = 0; while i < 5 { a[i] = i * i; i = i + 1; } return a[2] + a[4]; }", 20, "n_arr_sum");
  expectExit("fn main() -> i32 { let mut a: [u8; 3]; return a[0] as i32 + a[1] as i32 + a[2] as i32; }", 0, "n_arr_zero");
  expectExit("fn main() -> i32 { let mut t: i32 = 0; let mut r: i32 = 0; while r < 3 { let mut a: [i32; 2]; t = t + a[0]; a[0] = 7; r = r + 1; } return t; }", 0, "n_arr_rezero");
  expectExit("fn main() -> i32 { let mut a: [f64; 3]; a[1] = 2.5; a[2] = a[1] * 2.0; return a[2] as i32; }", 5, "n_arr_f64");
  expectExit("fn main() -> i32 { let mut a: [i32; 4]; let i: u8 = 3; a[i] = 9; let j: i8 = 3; return a[j]; }", 9, "n_arr_idx_types");
  expectExit("fn main() -> i32 { let mut a: [i32; 4]; let mut b: [i32; 4]; a[1] = 1; b[1] = 10; return a[1] + b[1]; }", 11, "n_arr_two");
}

TEST(native_array_index_out_of_bounds_traps) {
  const std::string over = "module t;\nfn main() -> i32 { let mut a: [i32; 4]; let i: i32 = 4; return a[i]; }";
  const std::string under = "module t;\nfn main() -> i32 { let mut a: [i32; 4]; let i: i32 = 0 - 1; a[i] = 1; return 0; }";
  for (const std::string& program : {over, under}) {
    RunResult r = compileAndRun(program, OptLevel::O0, "n_arr_trap");
    CHECK(!r.exited || r.code != 0);
  }
}

TEST(native_pointers) {
  const std::string get = "fn get(p: ptr, i: i64) -> i32 { return load(i32, padd(i32, p, i)); }\n";
  expectExit(get + "fn main() -> i32 { let mut a: [i32; 4]; a[2] = 7; a[3] = 5; return get(&a[0], 2) + get(&a[1], 2); }", 12, "n_ptr_load");
  expectExit("fn fill(p: ptr, n: i32, v: u8) { let mut i: i32 = 0; while i < n { store(u8, padd(u8, p, i), v); i = i + 1; } }\n"
             "fn main() -> i32 { let mut a: [u8; 4]; fill(&a[0], 4, 9u8); return a[0] as i32 + a[3] as i32; }", 18, "n_ptr_store");
  expectExit("fn main() -> i32 { let mut a: [f64; 2]; store(f64, &a[1], 2.5); return (a[1] * 2.0) as i32; }", 5, "n_ptr_f64");
  expectExit("fn main() -> i32 { let mut a: [i32; 2]; let mut slot: [u8; 8]; a[1] = 3; store(ptr, &slot[0], &a[1]); return load(i32, load(ptr, &slot[0])); }", 3, "n_ptr_ptr");
  expectExit("fn main() -> i32 { let mut a: [i32; 2]; let p: ptr = &a[0]; let q: ptr = padd(i32, p, 1); let mut r: i32 = 0; if p == q { r = r + 1; } if p != q { r = r + 2; } if p != null { r = r + 4; } return r; }", 6, "n_ptr_cmp");
  expectExit("fn main() -> i32 { let mut a: [i32; 2]; let u: u64 = &a[0] as u64; let p: ptr = u as ptr; store(i32, p, 11); return a[0]; }", 11, "n_ptr_cast");
  expectExit("fn main() -> i32 { let mut a: [i32; 3]; a[0] = 1; a[1] = 2; a[2] = 3; let end: ptr = padd(i32, &a[0], 3); let mut p: ptr = &a[0]; let mut s: i32 = 0; while p != end { s = s + load(i32, p); p = padd(i32, p, 1); } return s; }", 6, "n_ptr_walk");
}

TEST(native_pointer_traps) {
  const std::string nullLoad = "module t;\nfn main() -> i32 { let p: ptr = null; return load(i32, p); }";
  const std::string nullStore = "module t;\nfn main() -> i32 { let p: ptr = null; store(i32, p, 1); return 0; }";
  const std::string badAddr = "module t;\nfn main() -> i32 { let mut a: [i32; 2]; let i: i32 = 2; return load(i32, &a[i]); }";
  for (const std::string& program : {nullLoad, nullStore, badAddr}) {
    RunResult r = compileAndRun(program, OptLevel::O0, "n_ptr_trap");
    CHECK(!r.exited || r.code != 0);
  }
}

TEST(native_structs) {
  const std::string point = "struct Point { x: f64, y: f64 }\n";
  expectExit(point + "fn main() -> i32 { let mut p: Point; p.x = 1.5; p.y = p.x * 4.0; return (p.x + p.y) as i32; }", 7, "n_st_basic");
  expectExit("struct M { a: u8, b: i32, c: u8, d: i64 }\nfn main() -> i32 { return sizeof(M) as i32; }", 24, "n_st_size");
  expectExit("struct M { a: u8, b: i32, c: u8, d: i64 }\nfn main() -> i32 { let mut m: M; m.a = 1u8; m.b = 20; m.c = 3u8; m.d = 100; return m.a as i32 + m.b + m.c as i32 + m.d as i32; }", 124, "n_st_layout");
  expectExit("struct P { a: i32, b: i32 }\nfn sum(p: ptr) -> i32 { return load(P.a, p) + load(P.b, p); }\nfn bump(p: ptr) { store(P.b, p, load(P.b, p) + 1); }\n"
             "fn main() -> i32 { let mut v: P; v.a = 3; v.b = 4; bump(&v); return sum(&v); }", 8, "n_st_ptr");
  expectExit("struct P { a: i32, b: i32 }\nfn main() -> i32 { let mut v: P; let p: ptr = &v.b; store(i32, p, 9); return v.b + v.a; }", 9, "n_st_fieldaddr");
  expectExit("struct P { a: i32, b: i32 }\nfn main() -> i32 { let mut arr: [i32; 6]; let mut i: i32 = 0; while i < 6 { arr[i] = i; i = i + 1; } let p: ptr = padd(P, &arr[0], 1); return load(P.b, p) * 10 + load(P.a, p); }", 32, "n_st_padd");
  expectExit("struct P { a: i32 }\nfn main() -> i32 { let mut t: i32 = 0; let mut r: i32 = 0; while r < 3 { let mut v: P; t = t + v.a; v.a = 5; r = r + 1; } return t; }", 0, "n_st_rezero");
  expectExit("struct P { a: i32 }\nfn main() -> i32 { let mut s: P; let mut t: P; s.a = 4; t.a = 5; return s.a * t.a; }", 20, "n_st_two");
}

TEST(native_struct_arrays) {
  const std::string pair = "struct P { a: i32, b: u8 }\n";
  expectExit(pair + "fn main() -> i32 { let mut v: [P; 4]; v[1].a = 5; v[2].b = 3u8; v[3].a = 100; return v[1].a + v[2].b as i32 + v[3].a + v[0].a; }", 108, "n_sa_basic");
  expectExit(pair + "fn main() -> i32 { let mut v: [P; 5]; let mut i: i32 = 0; while i < 5 { v[i].a = i * i; v[i].b = i as u8; i = i + 1; } let mut t: i32 = 0; i = 0; while i < 5 { t = t + v[i].a + v[i].b as i32; i = i + 1; } return t; }", 40, "n_sa_loop");
  expectExit(pair + "fn sum(p: ptr) -> i32 { return load(P.a, p) + load(P.b, p) as i32; }\nfn main() -> i32 { let mut v: [P; 3]; v[2].a = 30; v[2].b = 4u8; return sum(&v[2]) + sum(&v[0]); }", 34, "n_sa_addr");
  expectExit(pair + "fn main() -> i32 { let mut v: [P; 3]; v[2].a = 7; return load(P.a, padd(P, &v[0], 2)); }", 7, "n_sa_padd");
  expectExit("struct P { a: i32 }\nfn main() -> i32 { let mut t: i32 = 0; let mut r: i32 = 0; while r < 3 { let mut v: [P; 2]; t = t + v[1].a; v[1].a = 5; r = r + 1; } return t; }", 0, "n_sa_rezero");
  expectExit(pair + "fn main() -> i32 { let mut v: [P; 2]; return sizeof(P) as i32 + v[0].a; }", 8, "n_sa_size");
  for (const std::string& program : {pair + "fn main() -> i32 { let mut v: [P; 3]; let i: i32 = 3; v[i].a = 1; return 0; }", pair + "fn main() -> i32 { let mut v: [P; 3]; let i: i32 = 0 - 1; return v[i].a; }"}) {
    RunResult r = compileAndRun("module t;\n" + program, OptLevel::O0, "n_sa_trap");
    CHECK(!r.exited || r.code != 0);
  }
}

TEST(native_struct_by_value) {
  const std::string defs = "struct P { a: i32, b: u8 }\n";
  expectExit(defs + "fn bump(p: P) -> i32 { p.a = p.a + 100; return p.a; }\nfn main() -> i32 { let mut x: P; x.a = 5; let r: i32 = bump(x); return r - 100 + x.a * 10; }", 55, "n_bv_copy_in");
  expectExit(defs + "fn make(a: i32, b: u8) -> P { let mut r: P; r.a = a; r.b = b; return r; }\nfn main() -> i32 { let mut x: P; x = make(40i32, 2u8); return x.a + x.b as i32; }", 42, "n_bv_return");
  expectExit(defs + "fn id(p: P) -> P { return p; }\nfn main() -> i32 { let mut x: P; let mut y: P; x.a = 7; x.b = 3u8; y = id(id(id(x))); return y.a + y.b as i32; }", 10, "n_bv_chain");
  expectExit(defs + "fn make(a: i32) -> P { let mut r: P; r.a = a; return r; }\nfn sum(p: P, q: P) -> i32 { return p.a + q.a; }\nfn main() -> i32 { return sum(make(20i32), make(22i32)); }", 42, "n_bv_two_temps");
  expectExit(defs + "fn make(a: i32) -> P { let mut r: P; r.a = a; return r; }\nfn main() -> i32 { let mut v: [P; 3]; let mut i: i32 = 0; while i < 3 { v[i] = make(i * 10); i = i + 1; } return v[0].a + v[1].a + v[2].a; }", 30, "n_bv_array_store");
  expectExit(defs + "static g: P;\nfn swap(p: P) -> P { let mut r: P; r.a = g.a; g.a = p.a; return r; }\nfn main() -> i32 { let mut x: P; let mut y: P; x.a = 9; g.a = 4; y = swap(x); return g.a * 10 + y.a - 50; }", 44, "n_bv_static");
  expectExit(defs + "fn pick(p: P, q: P, first: bool) -> P { if first { return p; } return q; }\nfn main() -> i32 { let mut a: P; let mut b: P; a.a = 1; b.a = 2; let mut r: P; r = pick(a, b, false); let mut s: P; s = pick(a, b, true); return r.a * 10 + s.a; }", 21, "n_bv_branches");
  expectExit(defs + "fn grow(p: P, n: i32) -> P { if n == 0 { return p; } p.a = p.a + 1; return grow(p, n - 1); }\nfn main() -> i32 { let mut x: P; let mut y: P; y = grow(x, 5); return y.a + x.a; }", 5, "n_bv_recursion");
  expectExit(defs + "fn same(p: P) -> P { return p; }\nfn main() -> i32 { let mut x: P; x.a = 3; x = same(x); x = same(x); return x.a; }", 3, "n_bv_alias");
  expectExit(defs + "fn make() -> P { let mut r: P; r.a = 8; return r; }\nfn main() -> i32 { make(); return 6; }", 6, "n_bv_discard");
}

TEST(native_static_variables) {
  expectExit("static n: i32;\nfn bump() { n = n + 1; }\nfn main() -> i32 { bump(); bump(); bump(); return n; }", 3, "n_st_counter");
  expectExit("static n: i32;\nfn main() -> i32 { return n; }", 0, "n_st_zero");
  expectExit("static t: [i32; 8];\nfn fill() { let mut i: i32 = 0; while i < 8 { t[i] = i * 2; i = i + 1; } }\nfn main() -> i32 { fill(); return t[7] + t[3]; }", 20, "n_st_array");
  expectExit("struct P { a: i32, b: u8 }\nstatic p: P;\nstatic v: [P; 4];\nfn main() -> i32 { p.a = 30; p.b = 2u8; copy(P, &v[3], &p); return v[3].a + v[3].b as i32 + load(P.a, &v[3]) - 20; }", 42, "n_st_struct");
  expectExit("static n: i32;\nfn main() -> i32 { n = 7; let n: i32 = 1; return n; }", 1, "n_st_shadow");
  expectExit("static b: [u8; 4];\nfn main() -> i32 { let p: ptr = &b[1]; store(u8, p, 9u8); return b[1] as i32 + load(u8, padd(u8, p, 0i32)) as i32; }", 18, "n_st_pointer");
  expectExit("static hook: ptr;\nfn two() -> i32 { return 2; }\nfn main() -> i32 { hook = &two; return callptr(i32, hook) + callptr(i32, hook); }", 4, "n_st_hook");
  RunResult r = compileAndRun("module t;\nstatic b: [i32; 2];\nfn main() -> i32 { let i: i32 = 2; return b[i]; }", OptLevel::O0, "n_st_trap");
  CHECK(!r.exited || r.code != 0);
}

TEST(native_struct_copy) {
  const std::string pair = "struct P { a: i32, b: u8 }\n";
  expectExit(pair + "fn main() -> i32 { let mut x: P; let mut y: P; y.a = 40; y.b = 2u8; x = y; y.a = 0; return x.a + x.b as i32; }", 42, "n_sc_local");
  expectExit(pair + "fn main() -> i32 { let mut v: [P; 3]; let mut y: P; y.a = 9; y.b = 1u8; copy(P, &v[2], &y); copy(P, &v[0], &v[2]); return v[0].a + v[0].b as i32 + v[1].a; }", 10, "n_sc_array");
  expectExit(pair + "fn main() -> i32 { let mut x: P; x.a = 5; x = x; return x.a; }", 5, "n_sc_self");
  RunResult r = compileAndRun("module t;\nstruct P { a: i32 }\nfn main() -> i32 { let mut x: P; copy(P, null, &x); return 0; }", OptLevel::O0, "n_sc_null");
  CHECK(!r.exited || r.code != 0);
}

TEST(native_function_pointers) {
  expectExit("fn add(a: i32, b: i32) -> i32 { return a + b; }\nfn mul(a: i32, b: i32) -> i32 { return a * b; }\nfn apply(f: ptr, x: i32, y: i32) -> i32 { return callptr(i32, f, x, y); }\nfn main() -> i32 { return apply(&add, 3, 4) * 10 + apply(&mul, 2, 3) - 29; }", 47, "n_fp_basic");
  expectExit("fn one() -> i32 { return 1; }\nfn two() -> i32 { return 2; }\nfn main() -> i32 { let mut t: [ptr; 2]; t[0] = &one; t[1] = &two; let mut s: i32 = 0; let mut i: i32 = 0; while i < 2 { s = s * 10 + callptr(i32, t[i]); i = i + 1; } return s; }", 12, "n_fp_table");
  expectExit("struct Ops { f: ptr, k: i32 }\nfn dbl(x: i64) -> i64 { return x * 2; }\nfn main() -> i32 { let mut o: Ops; o.f = &dbl; o.k = 20; return callptr(i64, o.f, o.k as i64) as i32 + 2; }", 42, "n_fp_struct");
  expectExit("fn small(a: u8, b: i8) -> u8 { return a + b as u8; }\nfn main() -> i32 { return callptr(u8, &small, 200u8, 0i8 - 1i8) as i32; }", 199, "n_fp_narrow");
  expectExit("fn scale(x: f64) -> f64 { return x * 2.5; }\nfn main() -> i32 { return callptr(f64, &scale, 4.0f64) as i32; }", 10, "n_fp_float");
}

TEST(native_function_pointer_to_extern) {
  expectExit("extern fn abs(x: i32) -> i32;\nfn main() -> i32 { return callptr(i32, &abs, 0i32 - 42i32); }", 42, "n_fp_extern");
}

TEST(native_null_function_pointer_traps) {
  RunResult r = compileAndRun("module t;\nfn main() -> i32 { return callptr(i32, null); }", OptLevel::O0, "n_fp_null");
  CHECK(!r.exited || r.code != 0);
}

TEST(native_strings) {
  expectExit("fn main() -> i32 { return load(u8, \"A\") as i32; }", 65, "n_str_first");
  expectExit("fn main() -> i32 { let s: ptr = \"hey\"; return load(u8, padd(u8, s, 2)) as i32; }", 121, "n_str_third");
  expectExit("fn main() -> i32 { let s: ptr = \"hey\"; return load(u8, padd(u8, s, 3)) as i32; }", 0, "n_str_nul");
  expectExit("fn main() -> i32 { let s: ptr = \"a\\x00b\"; return load(u8, padd(u8, s, 2)) as i32; }", 98, "n_str_embedded_nul");
  expectExit("fn main() -> i32 { let s: ptr = \"\\n\\t\\\\\\\"\"; return load(u8, s) as i32 + load(u8, padd(u8, s, 3)) as i32; }", 44, "n_str_escapes");
  expectExit("fn len(s: ptr) -> i32 { let mut n: i32 = 0; while load(u8, padd(u8, s, n)) != 0u8 { n = n + 1; } return n; }\nfn main() -> i32 { return len(\"hello world\"); }", 11, "n_str_len");
  expectExit("fn main() -> i32 { if \"same\" == \"same\" { return 1; } return 0; }", 1, "n_str_pool");
}

TEST(native_extern_libc) {
  expectExit("extern fn strlen(s: ptr) -> u64;\nfn main() -> i32 { return strlen(\"hello world\") as i32; }", 11, "n_ext_strlen");
  expectExit("extern fn abs(x: i32) -> i32;\nfn main() -> i32 { return abs(0 - 5); }", 5, "n_ext_abs");
  expectExit("extern fn exit(code: i32);\nfn main() -> i32 { exit(9); return 0; }", 9, "n_ext_exit");
  expectExit("extern fn sqrt(x: f64) -> f64;\nfn main() -> i32 { return sqrt(144.0) as i32; }", 12, "n_ext_sqrt");
  expectExit("extern fn tmpfile() -> ptr;\nextern fn fwrite(p: ptr, size: u64, count: u64, f: ptr) -> u64;\nextern fn fread(p: ptr, size: u64, count: u64, f: ptr) -> u64;\n"
             "extern fn rewind(f: ptr);\nextern fn fclose(f: ptr) -> i32;\n"
             "fn main() -> i32 { let f: ptr = tmpfile(); if f == null { return 99; } fwrite(\"hello\", 1u64, 5u64, f); rewind(f); let mut buf: [u8; 8]; "
             "let n: u64 = fread(&buf[0], 1u64, 8u64, f); fclose(f); return n as i32 * 10 + buf[1] as i32 - 100; }",
             51, "n_ext_file");
}

TEST(native_shifts) {
  expectExit("fn main() -> i32 { let a: u32 = 1; let n: u32 = 5; return (a << n) as i32; }", 32, "n_shl");
  expectExit("fn main() -> i32 { let a: u32 = 200; let n: u32 = 3; return (a >> n) as i32; }", 25, "n_shr");
  expectExit("fn main() -> i32 { let a: i32 = 0 - 64; let n: i32 = 2; return (a >> n) + 100; }", 84, "n_sar");
  expectExit("fn main() -> i32 { let a: u8 = 129u8; let n: u8 = 1u8; return (a << n) as i32 + (a >> n) as i32; }", 66, "n_u8");
  expectExit("fn main() -> i32 { let a: u64 = 1u64; return ((a << 40u64) >> 38u64) as i32; }", 4, "n_u64");
  expectExit("fn main() -> i32 { return (2 + 1 << 2) + (8 >> 1 & 3) - 1; }", 11, "n_prec");
  expectExit("fn main() -> i32 { let mut h: u32 = 0u32; let mut i: u32 = 0u32; while i < 4u32 { h = (h << 8u32) | (i + 1u32); i = i + 1u32; } return (h >> 24u32) as i32 * 10 + (h & 255u32) as i32; }", 14, "n_pack");
}

TEST(native_shift_count_traps) {
  const std::string tooBig = "module t;\nfn main() -> i32 { let n: u32 = 32u32; let a: u32 = 1u32; return (a << n) as i32; }";
  const std::string negative = "module t;\nfn main() -> i32 { let n: i32 = 0 - 1; let a: i32 = 1; return a >> n; }";
  for (const std::string& program : {tooBig, negative}) {
    RunResult r = compileAndRun(program, OptLevel::O0, "n_shift_trap");
    CHECK(!r.exited || r.code != 0);
  }
}
