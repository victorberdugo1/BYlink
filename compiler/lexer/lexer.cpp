#include "lexer/lexer.h"

#include <cctype>
#include <string_view>
#include <unordered_map>

namespace bylink {

namespace {

const std::unordered_map<std::string, Tok>& keywords() {
  static const std::unordered_map<std::string, Tok> table{
      {"module", Tok::KwModule}, {"fn", Tok::KwFn},         {"let", Tok::KwLet},
      {"mut", Tok::KwMut},       {"const", Tok::KwConst},   {"if", Tok::KwIf},
      {"else", Tok::KwElse},     {"while", Tok::KwWhile},   {"return", Tok::KwReturn},
      {"break", Tok::KwBreak},   {"continue", Tok::KwContinue}, {"as", Tok::KwAs},
      {"true", Tok::KwTrue},     {"false", Tok::KwFalse},
      {"null", Tok::KwNull},     {"load", Tok::KwLoad},     {"store", Tok::KwStore},
      {"padd", Tok::KwPadd},     {"struct", Tok::KwStruct}, {"sizeof", Tok::KwSizeof},
      {"extern", Tok::KwExtern},   {"callptr", Tok::KwCallPtr}, {"copy", Tok::KwCopy}, {"static", Tok::KwStatic},
  };
  return table;
}

bool isIdentStart(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
bool isIdentPart(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

int digitValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

class Lexer {
 public:
  explicit Lexer(const std::string& source) : src_(source) {}

  std::vector<Token> run() {
    std::vector<Token> tokens;
    for (;;) {
      skipTrivia();
      if (pos_ >= src_.size()) break;
      tokens.push_back(next());
    }
    Token end;
    end.kind = Tok::End;
    end.loc = here();
    end.text = "end of file";
    tokens.push_back(end);
    return tokens;
  }

 private:
  const std::string& src_;
  size_t pos_ = 0;
  uint32_t line_ = 1;
  uint32_t column_ = 1;

  Loc here() const { return Loc{line_, column_}; }
  char peek(size_t ahead = 0) const { return pos_ + ahead < src_.size() ? src_[pos_ + ahead] : '\0'; }

  char advance() {
    char c = src_[pos_++];
    if (c == '\n') {
      ++line_;
      column_ = 1;
    } else {
      ++column_;
    }
    return c;
  }

  [[noreturn]] void fail(Loc loc, const std::string& message) const {
    throw CompileError(Category::Lexical, loc, message);
  }

  void skipTrivia() {
    for (;;) {
      char c = peek();
      if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
        advance();
      } else if (c == '/' && peek(1) == '/') {
        while (pos_ < src_.size() && peek() != '\n') advance();
      } else {
        return;
      }
    }
  }

  Token make(Tok kind, Loc loc, const std::string& text) const {
    Token t;
    t.kind = kind;
    t.loc = loc;
    t.text = text;
    return t;
  }

  Token next() {
    Loc loc = here();
    char c = peek();
    if (isIdentStart(c)) return word(loc);
    if (std::isdigit(static_cast<unsigned char>(c))) return number(loc);
    if (c == '"') return stringLiteral(loc);
    return punctuation(loc);
  }

  Token stringLiteral(Loc loc) {
    advance();
    std::string text;
    for (;;) {
      if (pos_ >= src_.size() || peek() == '\n') fail(loc, "unterminated string literal");
      char c = advance();
      if (c == '"') break;
      if (static_cast<unsigned char>(c) < 0x20) fail(loc, "control character in string literal; use an escape");
      text += c == '\\' ? escape(loc) : c;
      if (text.size() > kMaxStringBytes) fail(loc, "string literal is longer than " + std::to_string(kMaxStringBytes) + " bytes");
    }
    return make(Tok::Str, loc, text);
  }

  char escape(Loc loc) {
    char c = pos_ < src_.size() ? advance() : '\0';
    switch (c) {
      case 'n': return '\n';
      case 't': return '\t';
      case 'r': return '\r';
      case '0': return '\0';
      case '\\': return '\\';
      case '"': return '"';
      case 'x': {
        int high = digitValue(peek());
        int low = digitValue(peek(1));
        if (high < 0 || low < 0) fail(loc, "'\\x' needs two hexadecimal digits");
        advance();
        advance();
        return static_cast<char>(high * 16 + low);
      }
      default: fail(loc, std::string("unknown escape '\\") + c + "' in string literal");
    }
  }

  Token word(Loc loc) {
    std::string text;
    while (isIdentPart(peek())) text += advance();
    if (auto type = typeFromName(text)) {
      Token t = make(Tok::TypeName, loc, text);
      t.type = type;
      return t;
    }
    auto it = keywords().find(text);
    return make(it != keywords().end() ? it->second : Tok::Ident, loc, text);
  }

  Token number(Loc loc) {
    if (peek() == '0' && (peek(1) == 'x' || peek(1) == 'X')) return hexNumber(loc);
    NumberSpan span = scanDecimalNumber(std::string_view(src_).substr(pos_));
    std::string digits;
    for (size_t i = 0; i < span.length; ++i) digits += advance();
    std::optional<Type> suffix = numberSuffix(span.isFloat ? "float" : "integer");
    if (span.isFloat || (suffix && isFloat(*suffix))) return floatToken(loc, digits, suffix);
    return integerToken(loc, digits, 10, suffix);
  }

  Token hexNumber(Loc loc) {
    std::string text;
    text += advance();
    text += advance();
    if (digitValue(peek()) < 0) fail(loc, "hexadecimal literal has no digits");
    while (digitValue(peek()) >= 0) text += advance();
    return integerToken(loc, text, 16, numberSuffix("integer"));
  }

  std::optional<Type> numberSuffix(const char* kind) {
    if (!isIdentStart(peek())) return std::nullopt;
    Loc suffixLoc = here();
    std::string suffix;
    while (isIdentPart(peek())) suffix += advance();
    auto type = typeFromName(suffix);
    if (!type) fail(suffixLoc, std::string("invalid ") + kind + " literal suffix '" + suffix + "'");
    return type;
  }

  Token integerToken(Loc loc, const std::string& digits, unsigned base, std::optional<Type> suffix) {
    if (suffix && !isInteger(*suffix)) fail(loc, "invalid integer literal suffix '" + std::string(typeName(*suffix)) + "'");
    uint64_t value = 0;
    size_t start = base == 16 ? 2 : 0;
    for (size_t i = start; i < digits.size(); ++i) {
      uint64_t digit = static_cast<uint64_t>(digitValue(digits[i]));
      if (value > (~uint64_t{0} - digit) / base) fail(loc, "integer literal '" + digits + "' is too large");
      value = value * base + digit;
    }
    Token t = make(Tok::Int, loc, digits + (suffix ? typeName(*suffix) : ""));
    t.magnitude = value;
    t.type = suffix;
    return t;
  }

  Token floatToken(Loc loc, const std::string& digits, std::optional<Type> suffix) {
    if (suffix && !isFloat(*suffix)) fail(loc, "invalid float literal suffix '" + std::string(typeName(*suffix)) + "'");
    Token t = make(Tok::Float, loc, digits);
    t.type = suffix;
    return t;
  }

  Token punctuation(Loc loc) {
    char c = advance();
    auto two = [&](char second, Tok doubled, Tok single, const char* doubledText, const char* singleText) {
      if (peek() == second) {
        advance();
        return make(doubled, loc, doubledText);
      }
      return make(single, loc, singleText);
    };
    switch (c) {
      case '(': return make(Tok::LParen, loc, "(");
      case ')': return make(Tok::RParen, loc, ")");
      case '{': return make(Tok::LBrace, loc, "{");
      case '}': return make(Tok::RBrace, loc, "}");
      case '[': return make(Tok::LBracket, loc, "[");
      case ']': return make(Tok::RBracket, loc, "]");
      case '.': return make(Tok::Dot, loc, ".");
      case ',': return make(Tok::Comma, loc, ",");
      case ':': return make(Tok::Colon, loc, ":");
      case ';': return make(Tok::Semi, loc, ";");
      case '+': return make(Tok::Plus, loc, "+");
      case '*': return make(Tok::Star, loc, "*");
      case '/': return make(Tok::Slash, loc, "/");
      case '%': return make(Tok::Percent, loc, "%");
      case '^': return make(Tok::Caret, loc, "^");
      case '~': return make(Tok::Tilde, loc, "~");
      case '-': return two('>', Tok::Arrow, Tok::Minus, "->", "-");
      case '=': return two('=', Tok::EqEq, Tok::Assign, "==", "=");
      case '!': return two('=', Tok::NotEq, Tok::Bang, "!=", "!");
      case '<': return peek() == '<' ? (advance(), make(Tok::Shl, loc, "<<")) : two('=', Tok::Le, Tok::Lt, "<=", "<");
      case '>': return peek() == '>' ? (advance(), make(Tok::Shr, loc, ">>")) : two('=', Tok::Ge, Tok::Gt, ">=", ">");
      case '&': return two('&', Tok::AmpAmp, Tok::Amp, "&&", "&");
      case '|': return two('|', Tok::PipePipe, Tok::Pipe, "||", "|");
      default: fail(loc, std::string("unexpected character '") + c + "'");
    }
  }
};

}

std::vector<Token> tokenize(const std::string& source) { return Lexer(source).run(); }

}
