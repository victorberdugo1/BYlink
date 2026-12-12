#include "harness.h"
#include "lexer/lexer.h"

using namespace bylink;

namespace {

std::string lexError(const std::string& source, Loc* loc = nullptr) {
  try {
    tokenize(source);
  } catch (const CompileError& e) {
    CHECK(e.category() == Category::Lexical);
    if (loc) *loc = e.loc();
    return e.what();
  }
  return "";
}

}

TEST(lexer_tokens_and_positions) {
  auto tokens = tokenize("fn main() -> i32 {\n  return 0x2A;\n}");
  CHECK_EQ(tokens.size(), 12u);
  CHECK(tokens[0].kind == Tok::KwFn);
  CHECK(tokens[1].kind == Tok::Ident);
  CHECK(tokens[4].kind == Tok::Arrow);
  CHECK(tokens[5].kind == Tok::TypeName);
  CHECK(*tokens[5].type == Type::I32);
  CHECK(tokens[8].kind == Tok::Int);
  CHECK_EQ(tokens[8].magnitude, 42u);
  CHECK_EQ(tokens[8].loc.line, 2u);
  CHECK_EQ(tokens[8].loc.column, 10u);
  CHECK(tokens.back().kind == Tok::End);
}

TEST(lexer_suffix_and_comments) {
  auto tokens = tokenize("// comment\n 7u8 // trailing\n");
  CHECK_EQ(tokens.size(), 2u);
  CHECK(*tokens[0].type == Type::U8);
  CHECK_EQ(tokens[0].loc.line, 2u);
}

TEST(lexer_operators) {
  auto tokens = tokenize("== != <= >= && || -> = < > & | ! ~");
  Tok expected[] = {Tok::EqEq, Tok::NotEq, Tok::Le, Tok::Ge, Tok::AmpAmp, Tok::PipePipe, Tok::Arrow,
                    Tok::Assign, Tok::Lt, Tok::Gt, Tok::Amp, Tok::Pipe, Tok::Bang, Tok::Tilde};
  for (size_t i = 0; i < 14; ++i) CHECK(tokens[i].kind == expected[i]);
}

TEST(lexer_errors) {
  Loc loc;
  CHECK(lexError("fn $", &loc).find("unexpected character") != std::string::npos);
  CHECK_EQ(loc.column, 4u);
  CHECK(lexError("1x").find("invalid integer literal suffix") != std::string::npos);
  CHECK(lexError("1bool").find("invalid integer literal suffix") != std::string::npos);
  CHECK(lexError("99999999999999999999").find("too large") != std::string::npos);
  CHECK(lexError("0x").find("no digits") != std::string::npos);
}

TEST(lexer_float_literals) {
  auto tokens = tokenize("1.5 2e3 1.5f32 3f64");
  CHECK(tokens[0].kind == Tok::Float);
  CHECK_EQ(tokens[0].text, std::string("1.5"));
  CHECK(tokens[1].kind == Tok::Float);
  CHECK(tokens[2].kind == Tok::Float);
  CHECK(tokens[2].type == Type::F32);
  CHECK(tokens[3].kind == Tok::Float);
  CHECK(tokens[3].type == Type::F64);
  CHECK(lexError("1.5i32").find("invalid float literal suffix") != std::string::npos);
}

TEST(lexer_brackets) {
  auto tokens = tokenize("a[0]");
  CHECK(tokens[1].kind == Tok::LBracket);
  CHECK(tokens[3].kind == Tok::RBracket);
}

TEST(lexer_pointer_keywords) {
  auto tokens = tokenize("null load store padd ptr &");
  CHECK(tokens[0].kind == Tok::KwNull);
  CHECK(tokens[1].kind == Tok::KwLoad);
  CHECK(tokens[2].kind == Tok::KwStore);
  CHECK(tokens[3].kind == Tok::KwPadd);
  CHECK(tokens[4].kind == Tok::TypeName);
  CHECK(tokens[4].type == Type::Ptr);
  CHECK(tokens[5].kind == Tok::Amp);
}

TEST(lexer_struct_tokens) {
  auto tokens = tokenize("struct sizeof p.x 1.5");
  CHECK(tokens[0].kind == Tok::KwStruct);
  CHECK(tokens[1].kind == Tok::KwSizeof);
  CHECK(tokens[3].kind == Tok::Dot);
  CHECK(tokens[5].kind == Tok::Float);
}

TEST(lexer_string_literals) {
  auto tokens = tokenize("\"hi\" \"a\\n\\t\\\\\\\"\\x41\\0\" \"\"");
  CHECK(tokens[0].kind == Tok::Str);
  CHECK_EQ(tokens[0].text, std::string("hi"));
  CHECK_EQ(tokens[1].text, std::string("a\n\t\\\"A\0", 7));
  CHECK_EQ(tokens[2].text, std::string());
  CHECK(lexError("\"abc").find("unterminated") != std::string::npos);
  CHECK(lexError("\"abc\ndef\"").find("unterminated") != std::string::npos);
  CHECK(lexError("\"\\q\"").find("unknown escape") != std::string::npos);
  CHECK(lexError("\"\\x4\"").find("hexadecimal") != std::string::npos);
  CHECK(lexError("\"a\tb\"").find("control character") != std::string::npos);
  CHECK(lexError("\"" + std::string(70000, 'a') + "\"").find("longer than") != std::string::npos);
}

TEST(lexer_extern_keyword) {
  auto tokens = tokenize("extern fn");
  CHECK(tokens[0].kind == Tok::KwExtern);
  CHECK(tokens[1].kind == Tok::KwFn);
}

TEST(lexer_shift_operators) {
  auto tokens = tokenize("a << b >> c <= d >= e < f > g");
  CHECK(tokens[1].kind == Tok::Shl);
  CHECK(tokens[3].kind == Tok::Shr);
  CHECK(tokens[5].kind == Tok::Le);
  CHECK(tokens[7].kind == Tok::Ge);
  CHECK(tokens[9].kind == Tok::Lt);
  CHECK(tokens[11].kind == Tok::Gt);
}
