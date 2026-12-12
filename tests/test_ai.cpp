#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "ai/byai.h"
#include "ai/byb.h"
#include "driver/pipeline.h"
#include "harness.h"
#include "ir/verify.h"
#include "parser/parser.h"

#ifndef _WIN32
#include <sys/wait.h>
#endif

using namespace bylink;
namespace fs = std::filesystem;

namespace {

const char* kCorpus[] = {
    "module a;\nfn main() -> i32 { return 7; }\n",
    "module a;\nconst K: i32 = 3 * 4;\nfn main() -> i32 { return K + 1; }\n",
    "module a;\nfn sq(n: i32) -> i32 { return n * n; }\nfn main() -> i32 {\n  let mut t: i32 = 0;\n  let mut i: i32 = 1;\n  while i <= 10 { t = t + sq(i); i = i + 1; }\n  return t % 256;\n}\n",
    "module a;\nfn f(x: u8, y: i64) -> i64 { return (x as i64) + y - -3; }\nfn main() -> i32 { return f(200, 5) as i32 & 0x7F; }\n",
    "module a;\nfn main() -> i32 {\n  let a: bool = true;\n  let b: bool = false;\n  if a && !b || b { return 1; } else if b { return 2; } else { return 3; }\n}\n",
    "module a;\nfn g() { }\nfn main() -> i32 { g(); { let x: i32 = 5; g(); } return ~0 + 1; }\n",
    "module a;\nfn main() -> i32 {\n  let mut i: i32 = 0;\n  while true { i = i + 1; if i == 9 { break; } if i < 3 { continue; } }\n  return i;\n}\n",
    "module a;\nfn main() -> i32 {\n  let mut a: [i32; 4];\n  let mut i: i32 = 0;\n  while i < 4 { a[i] = i * 3; i = i + 1; }\n  return a[1] + a[3] + (a[2] as i64 as i32);\n}\n",
    "module a;\nconst H: f64 = 0.5;\nfn f(x: f32, y: f64) -> f64 { return (x as f64) * y - -2.5e1 + H; }\nfn main() -> i32 { let z: f32 = 1.5f32; if f(z, 2.0) > 3.0 { return (f(z, 2.0) % 7.0) as i32; } return 3f64 as i32; }\n",
};

std::string irOf(const std::string& input, OptLevel level, InputKind kind) { return ir::print(compileToIR(input, level, kind)); }

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

CompileError decodeError(const std::string& text) {
  try {
    ai::decode(text);
  } catch (const CompileError& e) {
    return e;
  }
  throw std::runtime_error("expected a decode error");
}

int exitCodeOf(const std::string& input, InputKind kind, const std::string& name) {
  fs::path dir = fs::temp_directory_path() / "bylink-tests";
  fs::create_directories(dir);
  fs::path exe = dir / name;
  fs::remove(exe);
  BuildOptions options;
  options.input = kind;
  buildExecutable(input, name, exe.string(), options);
  int raw = std::system(("\"" + exe.string() + "\"").c_str());
#ifdef _WIN32
  return raw;
#else
  return WIFEXITED(raw) ? WEXITSTATUS(raw) : -1;
#endif
}

}

TEST(ai_roundtrip_preserves_ir_at_every_level) {
  for (const char* source : kCorpus) {
    std::string byai = compileToByai(source);
    for (OptLevel level : {OptLevel::O0, OptLevel::O2}) {
      std::string expected = irOf(source, level, InputKind::Source);
      CHECK_EQ(irOf(byai, level, InputKind::Byai), expected);
      std::string byb = compileToByb(source, level);
      CHECK_EQ(irOf(byb, level, InputKind::Byb), expected);
    }
  }
}

TEST(ai_text_encoding_is_canonical_and_stable) {
  for (const char* source : kCorpus) {
    std::string byai = compileToByai(source);
    CHECK_EQ(ai::encode(ai::decode(byai)), byai);
    CHECK_EQ(compileToByai(source), byai);
  }
}

TEST(ai_binary_encoding_is_canonical_and_stable) {
  for (const char* source : kCorpus) {
    std::string byb = compileToByb(source, OptLevel::O0);
    CHECK_EQ(ai::encodeBinary(ai::decodeBinary(byb)), byb);
    CHECK_EQ(compileToByb(source, OptLevel::O0), byb);
  }
}

TEST(ai_identifiers_that_collide_with_keywords_are_renamed) {
  const char* source =
      "module a;\nconst end: i32 = 2;\nfn add(and: i32, end_: i32) -> i32 { let mut or: i32 = and; or = or + end + end_; return or; }\n"
      "fn main() -> i32 { return add(1, 3); }\n";
  std::string byai = compileToByai(source);
  CHECK_EQ(irOf(byai, OptLevel::O0, InputKind::Byai), irOf(source, OptLevel::O0, InputKind::Source));
  CHECK_EQ(exitCodeOf(byai, InputKind::Byai, "ai_collide"), 6);
}

TEST(ai_native_execution_from_all_representations) {
  const char* source = kCorpus[2];
  CHECK_EQ(exitCodeOf(source, InputKind::Source, "ai_src"), 129);
  CHECK_EQ(exitCodeOf(compileToByai(source), InputKind::Byai, "ai_text"), 129);
  CHECK_EQ(exitCodeOf(compileToByb(source, OptLevel::O2), InputKind::Byb, "ai_bin"), 129);
}

TEST(ai_decoder_reports_positioned_errors) {
  CompileError version = decodeError("byai 2\nmodule a\n");
  CHECK(version.category() == Category::Syntax);
  CHECK_EQ(version.loc().line, 1u);
  CHECK(contains(version.what(), "unsupported BYAI version"));

  CompileError missing = decodeError("byai 1\nmodule a\nfn main > i32\n  ret add 1\nend\n");
  CHECK_EQ(missing.loc().line, 4u);
  CHECK(contains(missing.what(), "expected an operand"));

  CompileError extra = decodeError("byai 1\nmodule a\nfn main > i32\n  ret add 1i32 2i32 3i32\nend\n");
  CHECK_EQ(extra.loc().line, 4u);
  CHECK(contains(extra.what(), "check operand counts"));

  CompileError unknown = decodeError("byai 1\nmodule a\nfn main > i32\n  ret call nope\nend\n");
  CHECK(contains(unknown.what(), "undefined function"));

  CompileError reserved = decodeError("byai 1\nmodule a\nfn main > i32\n  let add i32 1\n  ret 0\nend\n");
  CHECK(contains(reserved.what(), "reserved"));

  CompileError open = decodeError("byai 1\nmodule a\nfn main > i32\n  ret 0\n");
  CHECK(contains(open.what(), "expected 'end'"));

  CompileError elseOnly = decodeError("byai 1\nmodule a\nfn main > i32\n  else\n  ret 0\nend\n");
  CHECK(contains(elseOnly.what(), "'else' without"));

  CompileError nonAscii = decodeError("byai 1\nmodule a\nfn main > i32\n  ret \xC3\xA9\nend\n");
  CHECK(nonAscii.category() == Category::Lexical);
}

TEST(ai_semantic_errors_still_come_from_the_shared_checker) {
  try {
    compileToIR("byai 1\nmodule a\nfn main > i32\n  ret true\nend\n", OptLevel::O0, InputKind::Byai);
    CHECK(false);
  } catch (const CompileError& e) {
    CHECK(e.category() == Category::Type);
    CHECK_EQ(e.loc().line, 4u);
  }
}

TEST(ai_decoder_rejects_deep_nesting) {
  std::string text = "byai 1\nmodule a\nfn main > i32\n  ret ";
  for (int i = 0; i < 100000; ++i) text += "neg ";
  text += "1\nend\n";
  CHECK(contains(decodeError(text).what(), "nesting is too deep"));
}

TEST(ai_binary_decoder_survives_truncation_and_bit_flips) {
  for (const char* source : kCorpus) {
    std::string good = compileToByb(source, OptLevel::O0);
    for (size_t n = 0; n < good.size(); ++n) {
      try {
        ai::decodeBinary(good.substr(0, n));
        CHECK(false);
      } catch (const CompileError&) {
      }
    }
    for (size_t i = 0; i < good.size(); ++i) {
      for (int bit = 0; bit < 8; ++bit) {
        std::string bad = good;
        bad[i] = static_cast<char>(bad[i] ^ (1 << bit));
        try {
          ir::Module m = ai::decodeBinary(bad);
          CHECK_EQ(ai::encodeBinary(m), bad);
        } catch (const CompileError&) {
        }
      }
    }
  }
}

TEST(ai_binary_decoder_rejects_bad_headers_and_trailing_data) {
  std::string good = compileToByb(kCorpus[0], OptLevel::O0);
  const std::string badInputs[] = {"", "BYIX", std::string("BYIR\x07", 5), good + "x", std::string("BYIR\x00\x01", 6) + "a\xFF\xFF\xFF\xFF\x0F"};
  for (const std::string& bad : badInputs) {
    try {
      ai::decodeBinary(bad);
      CHECK(false);
    } catch (const CompileError&) {
    }
  }
}

TEST(ir_verifier_rejects_malformed_modules) {
  ir::Module good = compileToIR(kCorpus[2], OptLevel::O0);
  ir::verify(good);

  ir::Module typeMismatch = good;
  for (ir::Instr& in : typeMismatch.functions.back().blocks[0].instrs) {
    if (in.op == ir::Opcode::Store) in.type = Type::I64;
  }
  bool threw = false;
  try {
    ir::verify(typeMismatch);
  } catch (const CompileError&) {
    threw = true;
  }
  CHECK(threw);

  ir::Module noTerminator = good;
  noTerminator.functions[0].blocks[0].instrs.pop_back();
  threw = false;
  try {
    ir::verify(noTerminator);
  } catch (const CompileError&) {
    threw = true;
  }
  CHECK(threw);

  ir::Module useBeforeDef = good;
  ir::Function& f = useBeforeDef.functions.back();
  f.blocks[0].instrs.insert(f.blocks[0].instrs.begin(), f.blocks[0].instrs.back());
  threw = false;
  try {
    ir::verify(useBeforeDef);
  } catch (const CompileError&) {
    threw = true;
  }
  CHECK(threw);
}

TEST(ai_arrays_roundtrip_all_representations) {
  const char* source =
      "module a;\nfn main() -> i32 { let mut at: [i32; 3]; let mut arr: [i32; 3]; at[1] = 4; arr[at[1] - 3] = at[1] + 2; return arr[1]; }\n";
  CHECK_EQ(exitCodeOf(source, InputKind::Source, "ai_arr_src"), 6);
  std::string text = compileToByai(source);
  CHECK(contains(text, "arr at_ i32 3"));
  CHECK_EQ(exitCodeOf(text, InputKind::Byai, "ai_arr_text"), 6);
  CHECK_EQ(exitCodeOf(compileToByb(source, OptLevel::O2), InputKind::Byb, "ai_arr_bin"), 6);
  CompileError length = decodeError("byai 1\nmodule a\nfn main > i32\n  arr x i32 0\n  ret 0\nend\n");
  CHECK(contains(length.what(), "array length"));
  CompileError missing = decodeError("byai 1\nmodule a\nfn main > i32\n  arr x i32 2\n  ret at x\nend\n");
  CHECK(contains(missing.what(), "expected an operand"));
}

TEST(ir_verifier_rejects_malformed_arrays) {
  ir::Module good = compileToIR("module a;\nfn main() -> i32 { let mut a: [i32; 4]; a[1] = 2; return a[1]; }", OptLevel::O0);
  ir::verify(good);
  auto rejects = [&](auto mutate) {
    ir::Module bad = good;
    mutate(bad.functions[0]);
    try {
      ir::verify(bad);
    } catch (const CompileError&) {
      return true;
    }
    return false;
  };
  CHECK(rejects([](ir::Function& f) { f.slots[0].length = 0; }));
  CHECK(rejects([](ir::Function& f) { f.slots[0].length = kMaxArrayLength + 1; }));
  CHECK(rejects([](ir::Function& f) {
    for (ir::Instr& in : f.blocks[0].instrs) {
      if (in.op == ir::Opcode::StoreElem) in.operands[0] = ir::Value::constant(Type::Bool, 1);
    }
  }));
  CHECK(rejects([](ir::Function& f) {
    for (ir::Instr& in : f.blocks[0].instrs) {
      if (in.op == ir::Opcode::LoadElem) in.type = Type::I64;
    }
  }));
}

TEST(ai_pointers_roundtrip_all_representations) {
  const char* source =
      "module a;\nfn sum(p: ptr, n: i32) -> i32 { let mut s: i32 = 0; let mut i: i32 = 0; while i < n { s = s + load(i32, padd(i32, p, i)); i = i + 1; } return s; }\n"
      "fn main() -> i32 { let mut peek: [i32; 3]; peek[0] = 4; peek[1] = 5; peek[2] = 6; let q: ptr = null; store(i32, &peek[0], 7); if q == null { return sum(&peek[0], 3); } return 0; }\n";
  CHECK_EQ(exitCodeOf(source, InputKind::Source, "ai_ptr_src"), 18);
  std::string text = compileToByai(source);
  CHECK(contains(text, "peek_"));
  CHECK(contains(text, "poke i32 addr peek_ 0 7"));
  CHECK_EQ(exitCodeOf(text, InputKind::Byai, "ai_ptr_text"), 18);
  CHECK_EQ(exitCodeOf(compileToByb(source, OptLevel::O2), InputKind::Byb, "ai_ptr_bin"), 18);
}

TEST(ir_verifier_rejects_malformed_pointers) {
  ir::Module good = compileToIR("module a;\nfn main() -> i32 { let mut a: [i32; 2]; let p: ptr = &a[0]; store(i32, p, 1); return load(i32, padd(i32, p, 1)); }", OptLevel::O0);
  ir::verify(good);
  auto rejects = [&](auto mutate) {
    ir::Module bad = good;
    mutate(bad.functions[0]);
    try {
      ir::verify(bad);
    } catch (const CompileError&) {
      return true;
    }
    return false;
  };
  CHECK(rejects([](ir::Function& f) {
    for (ir::Instr& in : f.blocks[0].instrs) {
      if (in.op == ir::Opcode::PtrLoad) in.operands[0] = ir::Value::constant(Type::I64, 0);
    }
  }));
  CHECK(rejects([](ir::Function& f) {
    for (ir::Instr& in : f.blocks[0].instrs) {
      if (in.op == ir::Opcode::PtrLoad) in.operands[0] = ir::Value::constant(Type::Ptr, 8);
    }
  }));
  CHECK(rejects([](ir::Function& f) {
    for (ir::Instr& in : f.blocks[0].instrs) {
      if (in.op == ir::Opcode::PtrAdd) in.operands[1] = ir::Value::constant(Type::Bool, 1);
    }
  }));
  CHECK(rejects([](ir::Function& f) {
    for (ir::Instr& in : f.blocks[0].instrs) {
      if (in.op == ir::Opcode::PtrStore) in.operands[1] = ir::Value::constant(Type::I8, 1);
    }
  }));
}

TEST(ai_structs_roundtrip_all_representations) {
  const char* source =
      "module a;\nstruct Pair { lo: u8, hi: i32 }\n"
      "fn total(p: ptr) -> i32 { return load(Pair.lo, p) as i32 + load(Pair.hi, p); }\n"
      "fn main() -> i32 { let mut blob: Pair; blob.lo = 2u8; blob.hi = 40; let mut two: [i32; 4]; two[3] = 1; "
      "return total(&blob) + load(i32, padd(Pair, &two[0], 0)) + sizeof(Pair) as i32 - 8; }\n";
  CHECK_EQ(exitCodeOf(source, InputKind::Source, "ai_st_src"), 42);
  std::string text = compileToByai(source);
  CHECK(contains(text, "blob blob_ 8"));
  CHECK(contains(text, "addrat blob_ 4"));
  CHECK(!contains(text, "Pair"));
  CHECK_EQ(exitCodeOf(text, InputKind::Byai, "ai_st_text"), 42);
  CHECK_EQ(exitCodeOf(compileToByb(source, OptLevel::O2), InputKind::Byb, "ai_st_bin"), 42);
  CompileError size = decodeError("byai 1\nmodule a\nfn main > i32\n  blob x 0\n  ret 0\nend\n");
  CHECK(contains(size.what(), "blob size"));
  std::string outside;
  try {
    compileToIR("byai 1\nmodule a\nfn main > i32\n  blob x 8\n  ret peek i32 addrat x 8\nend\n", OptLevel::O0, InputKind::Byai);
  } catch (const CompileError& error) {
    outside = error.what();
  }
  CHECK(contains(outside, "outside"));
}

TEST(ir_verifier_rejects_malformed_blobs) {
  ir::Module good = compileToIR("module a;\nstruct P { a: i32, b: i32 }\nfn main() -> i32 { let mut v: P; v.b = 1; return v.b; }", OptLevel::O0);
  ir::verify(good);
  auto rejects = [&](auto mutate) {
    ir::Module bad = good;
    mutate(bad.functions[0]);
    try {
      ir::verify(bad);
    } catch (const CompileError&) {
      return true;
    }
    return false;
  };
  CHECK(rejects([](ir::Function& f) { f.slots[0].length = kMaxBlobBytes + 1; }));
  CHECK(rejects([](ir::Function& f) {
    for (ir::Instr& in : f.blocks[0].instrs) {
      if (in.op == ir::Opcode::OffAddr) in.offset = 8;
    }
  }));
  CHECK(rejects([](ir::Function& f) {
    for (ir::Instr& in : f.blocks[0].instrs) {
      if (in.op == ir::Opcode::OffAddr) in.slot = 99;
    }
  }));
  CHECK(rejects([](ir::Function& f) { f.slots[0].type = Type::I32; }));
}

TEST(ai_struct_arrays_roundtrip_all_representations) {
  const char* source =
      "module a;\nstruct P { a: i32, b: u8 }\n"
      "fn main() -> i32 { let mut v: [P; 3]; v[2].a = 40; v[1].b = 2u8; return v[2].a + v[1].b as i32 + load(P.b, &v[1]) as i32 - 2; }\n";
  CHECK_EQ(exitCodeOf(source, InputKind::Source, "ai_sa_src"), 42);
  std::string text = compileToByai(source);
  CHECK(contains(text, "blob v 24"));
  CHECK(contains(text, "addrelem v 8"));
  CHECK(!contains(text, "struct"));
  CHECK_EQ(exitCodeOf(text, InputKind::Byai, "ai_sa_text"), 42);
  CHECK_EQ(exitCodeOf(compileToByb(source, OptLevel::O2), InputKind::Byb, "ai_sa_bin"), 42);
  std::string badStride;
  try {
    compileToIR("byai 1\nmodule a\nfn main > i32\n  blob x 12\n  ret peek i32 addrelem x 8 0\nend\n", OptLevel::O0, InputKind::Byai);
  } catch (const CompileError& error) {
    badStride = error.what();
  }
  CHECK(contains(badStride, "stride"));
}

TEST(ir_verifier_rejects_malformed_element_addresses) {
  ir::Module good = compileToIR("module a;\nstruct P { a: i32, b: i32 }\nfn main() -> i32 { let mut v: [P; 2]; v[1].b = 1; return v[1].b; }", OptLevel::O0);
  ir::verify(good);
  auto rejects = [&](auto mutate) {
    ir::Module bad = good;
    mutate(bad.functions[0]);
    try {
      ir::verify(bad);
    } catch (const CompileError&) {
      return true;
    }
    return false;
  };
  auto each = [](ir::Function& f, auto change) {
    for (ir::Instr& in : f.blocks[0].instrs) {
      if (in.op == ir::Opcode::ElemAddr) change(in);
    }
  };
  CHECK(rejects([&](ir::Function& f) { each(f, [](ir::Instr& in) { in.offset = 0; }); }));
  CHECK(rejects([&](ir::Function& f) { each(f, [](ir::Instr& in) { in.offset = 3; }); }));
  CHECK(rejects([&](ir::Function& f) { each(f, [](ir::Instr& in) { in.type = Type::I32; }); }));
}

TEST(ai_struct_by_value_roundtrip_all_representations) {
  const char* source =
      "module a;\nstruct P { a: i32, b: u8 }\n"
      "fn make(a: i32) -> P { let mut r: P; r.a = a; r.b = 2u8; return r; }\n"
      "fn sum(p: P, q: P) -> i32 { p.a = p.a + 0i32; return p.a + q.a + q.b as i32; }\n"
      "fn main() -> i32 { let mut x: P; x = make(30i32); let mut y: P; y = make(10i32); return sum(x, y); }\n";
  CHECK_EQ(exitCodeOf(source, InputKind::Source, "ai_bv_src"), 42);
  std::string text = compileToByai(source);
  CHECK(contains(text, "fn make ret_out:ptr a:i32 > ptr"));
  CHECK(contains(text, "fn sum p_in:ptr q_in:ptr > i32"));
  CHECK(!contains(text, "struct"));
  CHECK_EQ(exitCodeOf(text, InputKind::Byai, "ai_bv_text"), 42);
  CHECK_EQ(exitCodeOf(compileToByb(source, OptLevel::O2), InputKind::Byb, "ai_bv_bin"), 42);
}

TEST(ai_static_variables_roundtrip_all_representations) {
  const char* source =
      "module a;\nstruct P { a: i32, b: u8 }\nstatic n: i32;\nstatic t: [i32; 4];\nstatic p: P;\nstatic v: [P; 2];\n"
      "fn put(x: i32) { n = x; t[1] = x; p.a = x; v[1].a = x; }\n"
      "fn main() -> i32 { put(10i32); return n + t[1] + p.a + v[1].a + 2; }\n";
  CHECK_EQ(exitCodeOf(source, InputKind::Source, "ai_stat_src"), 42);
  std::string text = compileToByai(source);
  CHECK(contains(text, "static n i32"));
  CHECK(contains(text, "static t arr i32 4"));
  CHECK(contains(text, "static p blob 8"));
  CHECK(contains(text, "static v blob 16"));
  CHECK_EQ(exitCodeOf(text, InputKind::Byai, "ai_stat_text"), 42);
  CHECK_EQ(exitCodeOf(compileToByb(source, OptLevel::O2), InputKind::Byb, "ai_stat_bin"), 42);
  CHECK(contains(compileToByai("module a;\nstatic at: i32;\nfn main() -> i32 { at = 3; return at; }\n"), "static at_ i32"));
}

TEST(ir_verifier_rejects_malformed_statics) {
  ir::Module good = compileToIR("module a;\nstatic n: i32;\nfn main() -> i32 { n = 1; return n; }", OptLevel::O0);
  ir::verify(good);
  auto rejects = [&](auto change) {
    ir::Module bad = good;
    change(bad);
    try {
      ir::verify(bad);
    } catch (const CompileError&) {
      return true;
    }
    return false;
  };
  CHECK(rejects([](ir::Module& m) { m.statics[0].type = Type::I64; }));
  CHECK(rejects([](ir::Module& m) { m.statics.push_back(ir::Slot{Type::I32, kMaxArrayLength + 1}); }));
  CHECK(rejects([](ir::Module& m) { m.statics.clear(); }));
}

TEST(ai_struct_copy_roundtrip_all_representations) {
  const char* source =
      "module a;\nstruct P { a: i32, b: u8 }\n"
      "fn main() -> i32 { let mut x: P; let mut y: P; y.a = 40; y.b = 2u8; x = y; return x.a + x.b as i32; }\n";
  CHECK_EQ(exitCodeOf(source, InputKind::Source, "ai_sc_src"), 42);
  std::string text = compileToByai(source);
  CHECK(contains(text, "copy 8 "));
  CHECK_EQ(exitCodeOf(text, InputKind::Byai, "ai_sc_text"), 42);
  CHECK_EQ(exitCodeOf(compileToByb(source, OptLevel::O2), InputKind::Byb, "ai_sc_bin"), 42);
}

TEST(ir_verifier_rejects_malformed_copies) {
  ir::Module good = compileToIR("module a;\nstruct P { a: i32 }\nfn main() -> i32 { let mut x: P; let mut y: P; x = y; return x.a; }", OptLevel::O0);
  ir::verify(good);
  auto rejects = [&](auto change) {
    ir::Module bad = good;
    for (ir::Block& b : bad.functions[0].blocks) {
      for (ir::Instr& in : b.instrs) change(in);
    }
    try {
      ir::verify(bad);
    } catch (const CompileError&) {
      return true;
    }
    return false;
  };
  CHECK(rejects([](ir::Instr& in) { if (in.op == ir::Opcode::MemCopy) in.offset = 0; }));
  CHECK(rejects([](ir::Instr& in) { if (in.op == ir::Opcode::MemCopy) in.offset = kMaxBlobBytes + 1; }));
  CHECK(rejects([](ir::Instr& in) { if (in.op == ir::Opcode::MemCopy) in.operands[1].type = Type::I32; }));
}

TEST(ai_function_pointers_roundtrip_all_representations) {
  const char* source =
      "module a;\nfn add(a: i32, b: i32) -> i32 { return a + b; }\nfn note() { }\n"
      "fn main() -> i32 { let f: ptr = &add; callptr(void, &note); return callptr(i32, f, 40i32, 2i32); }\n";
  CHECK_EQ(exitCodeOf(source, InputKind::Source, "ai_fp_src"), 42);
  std::string text = compileToByai(source);
  CHECK(contains(text, "fnaddr add"));
  CHECK(contains(text, "callp i32 2"));
  CHECK(contains(text, "callp void 0"));
  CHECK_EQ(exitCodeOf(text, InputKind::Byai, "ai_fp_text"), 42);
  CHECK_EQ(exitCodeOf(compileToByb(source, OptLevel::O2), InputKind::Byb, "ai_fp_bin"), 42);
  std::string unknown;
  try {
    compileToIR("byai 1\nmodule a\nfn main > i32\n  ret peek i32 fnaddr nope\nend\n", OptLevel::O0, InputKind::Byai);
  } catch (const CompileError& error) {
    unknown = error.what();
  }
  CHECK(contains(unknown, "nope"));
}

TEST(ir_verifier_rejects_malformed_indirect_calls) {
  ir::Module good = compileToIR("module a;\nfn id(a: i32) -> i32 { return a; }\nfn main() -> i32 { return callptr(i32, &id, 3i32); }", OptLevel::O0);
  ir::verify(good);
  auto rejects = [&](auto change) {
    ir::Module bad = good;
    for (ir::Function& f : bad.functions) {
      for (ir::Block& b : f.blocks) {
        for (ir::Instr& in : b.instrs) change(in);
      }
    }
    try {
      ir::verify(bad);
    } catch (const CompileError&) {
      return true;
    }
    return false;
  };
  CHECK(rejects([](ir::Instr& in) { if (in.op == ir::Opcode::FuncAddr) in.callee = "missing"; }));
  CHECK(rejects([](ir::Instr& in) { if (in.op == ir::Opcode::CallPtr) in.operands[0].type = Type::I32; }));
  CHECK(rejects([](ir::Instr& in) { if (in.op == ir::Opcode::CallPtr) in.operands.clear(); }));
}

TEST(ai_strings_roundtrip_all_representations) {
  const char* source =
      "module a;\nfn len(s: ptr) -> i32 { let mut n: i32 = 0; while load(u8, padd(u8, s, n)) != 0u8 { n = n + 1; } return n; }\n"
      "fn main() -> i32 { return len(\"hi there\") + len(\"\") * 100 + len(\"hi there\") - 7; }\n";
  CHECK_EQ(exitCodeOf(source, InputKind::Source, "ai_s_src"), 9);
  std::string text = compileToByai(source);
  CHECK(contains(text, "str 6869207468657265"));
  CHECK(contains(text, "str -"));
  CHECK_EQ(exitCodeOf(text, InputKind::Byai, "ai_s_text"), 9);
  ir::Module module = compileToIR(source, OptLevel::O0);
  CHECK_EQ(module.strings.size(), 2u);
  CHECK_EQ(exitCodeOf(compileToByb(source, OptLevel::O2), InputKind::Byb, "ai_s_bin"), 9);
  CHECK(contains(ir::print(module), "string #0 \"hi there\""));
  CompileError odd = decodeError("byai 1\nmodule a\nfn main > i32\n  ret peek u8 str 6\nend\n");
  CHECK(contains(odd.what(), "even number"));
  CompileError bad = decodeError("byai 1\nmodule a\nfn main > i32\n  ret peek u8 str zz\nend\n");
  CHECK(contains(bad.what(), "invalid hexadecimal"));
}

TEST(ir_verifier_rejects_malformed_strings) {
  ir::Module good = compileToIR("module a;\nfn main() -> i32 { return load(u8, \"x\") as i32; }", OptLevel::O0);
  ir::verify(good);
  ir::Module missing = good;
  missing.strings.clear();
  bool threw = false;
  try {
    ir::verify(missing);
  } catch (const CompileError&) {
    threw = true;
  }
  CHECK(threw);
  ir::Module huge = good;
  huge.strings[0] = std::string(kMaxStringBytes + 1, 'a');
  threw = false;
  try {
    ir::verify(huge);
  } catch (const CompileError&) {
    threw = true;
  }
  CHECK(threw);
}

TEST(ai_extern_roundtrip_all_representations) {
  const char* source =
      "module a;\nextern fn strlen(s: ptr) -> u64;\nextern fn exit(code: i32);\nextern fn pick(at: ptr, arr: i64) -> f32;\n"
      "fn main() -> i32 { let n: u64 = strlen(\"four\"); if n == 4u64 { return 4; } exit(1); return 0; }\n";
  CHECK_EQ(exitCodeOf(source, InputKind::Source, "ai_e_src"), 4);
  std::string text = compileToByai(source);
  CHECK(contains(text, "extern strlen a0:ptr > u64\n"));
  CHECK(contains(text, "extern exit a0:i32\n"));
  CHECK(contains(text, "extern pick a0:ptr a1:i64 > f32\n"));
  CHECK_EQ(exitCodeOf(text, InputKind::Byai, "ai_e_text"), 4);
  CHECK_EQ(exitCodeOf(compileToByb(source, OptLevel::O2), InputKind::Byb, "ai_e_bin"), 4);
  ir::Module module = compileToIR(source, OptLevel::O0);
  CHECK(module.functions[0].isExtern());
  CHECK(!module.functions[3].isExtern());
  CHECK(contains(ir::print(module), "extern @strlen(ptr %0) -> u64\n"));
}

TEST(ir_verifier_rejects_malformed_externs) {
  ir::Module good = compileToIR("module a;\nextern fn f(a: i32);\nfn main() -> i32 { f(1); return 0; }", OptLevel::O0);
  ir::verify(good);
  auto rejects = [&](auto mutate) {
    ir::Module bad = good;
    mutate(bad);
    try {
      ir::verify(bad);
    } catch (const CompileError&) {
      return true;
    }
    return false;
  };
  CHECK(rejects([](ir::Module& m) { m.functions[0].regCount = 1; }));
  CHECK(rejects([](ir::Module& m) { m.functions[0].slots.push_back(ir::Slot{Type::I32, 0}); }));
  CHECK(rejects([](ir::Module& m) { m.functions[0].params[0] = Type::Void; }));
  CHECK(rejects([](ir::Module& m) { m.functions[1].blocks.clear(); }));
}

TEST(ai_shifts_roundtrip_all_representations) {
  const char* source =
      "module a;\nfn main() -> i32 { let x: u32 = 3u32; let n: u32 = 4u32; return ((x << n) >> 2u32) as i32; }\n";
  CHECK_EQ(exitCodeOf(source, InputKind::Source, "ai_sh_src"), 12);
  std::string text = compileToByai(source);
  CHECK(contains(text, "shr shl x n 2u32"));
  CHECK_EQ(exitCodeOf(text, InputKind::Byai, "ai_sh_text"), 12);
  CHECK_EQ(exitCodeOf(compileToByb(source, OptLevel::O2), InputKind::Byb, "ai_sh_bin"), 12);
}
