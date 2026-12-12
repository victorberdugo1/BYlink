#include "parser/parser.h"

#include <utility>

#include "lexer/lexer.h"

namespace bylink {

namespace {

using ast::BinaryKind;
using ast::Expr;
using ast::ExprKind;
using ast::ExprPtr;
using ast::Stmt;
using ast::StmtKind;
using ast::StmtList;
using ast::StmtPtr;
using ast::UnaryKind;

struct BinaryInfo {
  BinaryKind kind;
  int precedence;
};

std::optional<BinaryInfo> binaryInfo(Tok tok) {
  switch (tok) {
    case Tok::PipePipe: return BinaryInfo{BinaryKind::LogOr, 1};
    case Tok::AmpAmp: return BinaryInfo{BinaryKind::LogAnd, 2};
    case Tok::EqEq: return BinaryInfo{BinaryKind::Eq, 3};
    case Tok::NotEq: return BinaryInfo{BinaryKind::Ne, 3};
    case Tok::Lt: return BinaryInfo{BinaryKind::Lt, 3};
    case Tok::Le: return BinaryInfo{BinaryKind::Le, 3};
    case Tok::Gt: return BinaryInfo{BinaryKind::Gt, 3};
    case Tok::Ge: return BinaryInfo{BinaryKind::Ge, 3};
    case Tok::Pipe: return BinaryInfo{BinaryKind::BitOr, 4};
    case Tok::Caret: return BinaryInfo{BinaryKind::BitXor, 5};
    case Tok::Amp: return BinaryInfo{BinaryKind::BitAnd, 6};
    case Tok::Shl: return BinaryInfo{BinaryKind::Shl, 7};
    case Tok::Shr: return BinaryInfo{BinaryKind::Shr, 7};
    case Tok::Plus: return BinaryInfo{BinaryKind::Add, 8};
    case Tok::Minus: return BinaryInfo{BinaryKind::Sub, 8};
    case Tok::Star: return BinaryInfo{BinaryKind::Mul, 9};
    case Tok::Slash: return BinaryInfo{BinaryKind::Div, 9};
    case Tok::Percent: return BinaryInfo{BinaryKind::Rem, 9};
    default: return std::nullopt;
  }
}

constexpr size_t kMaxNesting = 256;

class Parser {
 public:
  explicit Parser(std::vector<Token> tokens) : tokens_(std::move(tokens)) {}

  ast::Module parseModule() {
    ast::Module module;
    const Token& header = expect(Tok::KwModule, "'module'");
    module.loc = header.loc;
    module.name = expect(Tok::Ident, "a module name").text;
    expect(Tok::Semi, "';'");
    while (peek().kind != Tok::End) {
      if (peek().kind == Tok::KwFn || peek().kind == Tok::KwExtern) {
        module.functions.push_back(parseFunction());
      } else if (peek().kind == Tok::KwStruct) {
        module.structs.push_back(parseStruct());
      } else if (peek().kind == Tok::KwConst) {
        module.consts.push_back(parseConst());
      } else if (peek().kind == Tok::KwStatic) {
        module.statics.push_back(parseStatic());
      } else {
        fail(peek(), "expected 'fn', 'extern', 'const', 'struct' or 'static' but found '" + peek().text + "'");
      }
    }
    return module;
  }

 private:
  std::vector<Token> tokens_;
  size_t pos_ = 0;
  size_t depth_ = 0;

  class DepthGuard {
   public:
    DepthGuard(Parser& parser, const Token& at) : parser_(parser) {
      if (++parser_.depth_ > kMaxNesting) parser_.fail(at, "nesting is too deep (limit " + std::to_string(kMaxNesting) + ")");
    }
    DepthGuard(const DepthGuard&) = delete;
    DepthGuard& operator=(const DepthGuard&) = delete;
    ~DepthGuard() { --parser_.depth_; }

   private:
    Parser& parser_;
  };

  const Token& peek(size_t ahead = 0) const {
    size_t index = pos_ + ahead;
    return tokens_[index < tokens_.size() ? index : tokens_.size() - 1];
  }

  const Token& advance() {
    const Token& token = tokens_[pos_];
    if (pos_ + 1 < tokens_.size()) ++pos_;
    return token;
  }

  bool match(Tok kind) {
    if (peek().kind != kind) return false;
    advance();
    return true;
  }

  [[noreturn]] void fail(const Token& at, const std::string& message) const {
    throw CompileError(Category::Syntax, at.loc, message);
  }

  const Token& expect(Tok kind, const std::string& what) {
    if (peek().kind != kind) fail(peek(), "expected " + what + " but found '" + peek().text + "'");
    return advance();
  }

  Type parseType(bool allowVoid) {
    const Token& token = expect(Tok::TypeName, "a type");
    if (!allowVoid && *token.type == Type::Void) fail(token, "'void' is only allowed as a return type");
    return *token.type;
  }

  ast::StructDecl parseStruct() {
    ast::StructDecl decl;
    decl.loc = advance().loc;
    decl.name = expect(Tok::Ident, "a struct name").text;
    expect(Tok::LBrace, "'{'");
    do {
      ast::StructField field;
      field.loc = peek().loc;
      field.name = expect(Tok::Ident, "a field name").text;
      expect(Tok::Colon, "':'");
      field.type = parseType(false);
      decl.fields.push_back(std::move(field));
    } while (match(Tok::Comma));
    expect(Tok::RBrace, "'}'");
    return decl;
  }

  struct MemberRef {
    Type type = Type::Void;
    std::string structName;
    std::string field;
  };

  MemberRef parseMemberRef(bool allowField) {
    MemberRef ref;
    if (peek().kind != Tok::Ident) {
      ref.type = parseType(false);
      return ref;
    }
    ref.structName = advance().text;
    if (allowField && match(Tok::Dot)) ref.field = expect(Tok::Ident, "a field name").text;
    return ref;
  }

  ast::Const parseConst() {
    ast::Const c;
    c.loc = advance().loc;
    c.name = expect(Tok::Ident, "a constant name").text;
    expect(Tok::Colon, "':'");
    c.type = parseType(false);
    expect(Tok::Assign, "'='");
    c.init = parseExpr();
    expect(Tok::Semi, "';'");
    return c;
  }

  ast::Function parseFunction() {
    ast::Function f;
    f.isExtern = match(Tok::KwExtern);
    f.loc = expect(Tok::KwFn, "'fn'").loc;
    f.name = expect(Tok::Ident, "a function name").text;
    expect(Tok::LParen, "'('");
    if (peek().kind != Tok::RParen) {
      do {
        ast::Param p;
        p.loc = peek().loc;
        p.name = expect(Tok::Ident, "a parameter name").text;
        expect(Tok::Colon, "':'");
        if (peek().kind == Tok::Ident) {
          p.structName = advance().text;
        } else {
          p.type = parseType(false);
        }
        f.params.push_back(std::move(p));
      } while (match(Tok::Comma));
    }
    expect(Tok::RParen, "')'");
    if (match(Tok::Arrow)) {
      if (peek().kind == Tok::Ident) {
        f.retStruct = advance().text;
      } else {
        f.ret = parseType(true);
      }
    }
    if (f.isExtern) {
      expect(Tok::Semi, "';'");
    } else {
      f.body = parseBlock();
    }
    return f;
  }

  StmtList parseBlock() {
    DepthGuard guard(*this, peek());
    expect(Tok::LBrace, "'{'");
    StmtList list;
    while (peek().kind != Tok::RBrace) {
      if (peek().kind == Tok::End) fail(peek(), "expected '}' but found end of file");
      list.push_back(parseStmt());
    }
    advance();
    return list;
  }

  StmtPtr makeStmt(StmtKind kind, Loc loc) {
    auto s = std::make_unique<Stmt>();
    s->kind = kind;
    s->loc = loc;
    return s;
  }

  StmtPtr parseStmt() {
    const Token& first = peek();
    switch (first.kind) {
      case Tok::KwLet: return parseLet();
      case Tok::KwIf: return parseIf();
      case Tok::KwWhile: return parseWhile();
      case Tok::KwReturn: return parseReturn();
      case Tok::KwBreak:
      case Tok::KwContinue: {
        StmtPtr s = makeStmt(first.kind == Tok::KwBreak ? StmtKind::Break : StmtKind::Continue, first.loc);
        advance();
        expect(Tok::Semi, "';'");
        return s;
      }
      case Tok::LBrace: {
        StmtPtr s = makeStmt(StmtKind::Block, first.loc);
        s->body = parseBlock();
        return s;
      }
      case Tok::KwStore: return parsePtrStore();
      case Tok::KwCopy: return parsePtrCopy();
      case Tok::KwCallPtr: return parseCallStmt();
      case Tok::Ident:
        if (peek(1).kind == Tok::Assign) return parseAssign();
        if (peek(1).kind == Tok::LBracket) return parseAssignIndex();
        if (peek(1).kind == Tok::Dot) return parseAssignField();
        return parseCallStmt();
      default: fail(first, "expected a statement but found '" + first.text + "'");
    }
  }

  bool parseAggregateType(Type& type, std::string& structName, uint32_t& arrayLength) {
    if (peek().kind == Tok::Ident) {
      structName = advance().text;
      return true;
    }
    if (!match(Tok::LBracket)) return false;
    if (peek().kind == Tok::Ident) {
      structName = advance().text;
    } else {
      type = parseType(false);
    }
    expect(Tok::Semi, "';'");
    arrayLength = parseArrayLength();
    expect(Tok::RBracket, "']'");
    return true;
  }

  ast::Static parseStatic() {
    ast::Static s;
    s.loc = advance().loc;
    s.local.name = expect(Tok::Ident, "a variable name").text;
    s.local.isMutable = true;
    expect(Tok::Colon, "':' (variables need an explicit type)");
    if (!parseAggregateType(s.local.type, s.local.structName, s.local.arrayLength)) s.local.type = parseType(false);
    expect(Tok::Semi, "';'");
    return s;
  }

  StmtPtr parseLet() {
    StmtPtr s = makeStmt(StmtKind::Let, advance().loc);
    s->isMutable = match(Tok::KwMut);
    s->name = expect(Tok::Ident, "a variable name").text;
    expect(Tok::Colon, "':' (variables need an explicit type)");
    if (parseAggregateType(s->declType, s->structName, s->arrayLength)) {
      expect(Tok::Semi, "';'");
      return s;
    }
    s->declType = parseType(false);
    expect(Tok::Assign, "'='");
    s->expr = parseExpr();
    expect(Tok::Semi, "';'");
    return s;
  }

  StmtPtr parsePtrStore() {
    StmtPtr s = makeStmt(StmtKind::PtrStore, advance().loc);
    expect(Tok::LParen, "'('");
    MemberRef ref = parseMemberRef(true);
    s->declType = ref.type;
    s->structName = ref.structName;
    s->field = ref.field;
    expect(Tok::Comma, "','");
    s->index = parseExpr();
    expect(Tok::Comma, "','");
    s->expr = parseExpr();
    expect(Tok::RParen, "')'");
    expect(Tok::Semi, "';'");
    return s;
  }

  StmtPtr parsePtrCopy() {
    StmtPtr s = makeStmt(StmtKind::PtrCopy, advance().loc);
    expect(Tok::LParen, "'('");
    s->structName = expect(Tok::Ident, "a struct name").text;
    expect(Tok::Comma, "','");
    s->index = parseExpr();
    expect(Tok::Comma, "','");
    s->expr = parseExpr();
    expect(Tok::RParen, "')'");
    expect(Tok::Semi, "';'");
    return s;
  }

  ExprPtr parsePtrIntrinsic(ExprKind kind, size_t operandCount) {
    ExprPtr e = makeExpr(kind, advance().loc);
    expect(Tok::LParen, "'('");
    MemberRef ref = parseMemberRef(kind == ExprKind::PtrLoad);
    e->castTo = ref.type;
    e->structName = ref.structName;
    e->field = ref.field;
    for (size_t i = 0; i < operandCount; ++i) {
      expect(Tok::Comma, "','");
      e->operands.push_back(parseExpr());
    }
    expect(Tok::RParen, "')'");
    return e;
  }

  ExprPtr parseIndirectCall() {
    ExprPtr e = makeExpr(ExprKind::CallPtr, advance().loc);
    expect(Tok::LParen, "'('");
    e->castTo = parseType(true);
    expect(Tok::Comma, "','");
    e->operands.push_back(parseExpr());
    while (match(Tok::Comma)) e->operands.push_back(parseExpr());
    expect(Tok::RParen, "')'");
    return e;
  }

  uint32_t parseArrayLength() {
    const Token& token = expect(Tok::Int, "an array length");
    if (token.type) fail(token, "an array length cannot have a type suffix");
    if (token.magnitude == 0 || token.magnitude > kMaxArrayLength) {
      fail(token, "array length must be between 1 and " + std::to_string(kMaxArrayLength));
    }
    return static_cast<uint32_t>(token.magnitude);
  }

  ExprPtr parseIndexSuffix() {
    expect(Tok::LBracket, "'['");
    ExprPtr index = parseExpr();
    expect(Tok::RBracket, "']'");
    return index;
  }

  StmtPtr parseAssignField() {
    const Token& name = advance();
    advance();
    StmtPtr s = makeStmt(StmtKind::AssignField, name.loc);
    s->name = name.text;
    s->field = expect(Tok::Ident, "a field name").text;
    expect(Tok::Assign, "'='");
    s->expr = parseExpr();
    expect(Tok::Semi, "';'");
    return s;
  }

  StmtPtr parseAssignIndex() {
    const Token& name = advance();
    StmtPtr s = makeStmt(StmtKind::AssignIndex, name.loc);
    s->name = name.text;
    s->index = parseIndexSuffix();
    if (match(Tok::Dot)) {
      s->kind = StmtKind::AssignField;
      s->field = expect(Tok::Ident, "a field name").text;
    }
    expect(Tok::Assign, "'='");
    s->expr = parseExpr();
    expect(Tok::Semi, "';'");
    return s;
  }

  StmtPtr parseAssign() {
    const Token& name = advance();
    StmtPtr s = makeStmt(StmtKind::Assign, name.loc);
    s->name = name.text;
    advance();
    s->expr = parseExpr();
    expect(Tok::Semi, "';'");
    return s;
  }

  StmtPtr parseCallStmt() {
    StmtPtr s = makeStmt(StmtKind::Call, peek().loc);
    s->expr = parseExpr();
    if (s->expr->kind != ExprKind::Call && s->expr->kind != ExprKind::CallPtr) throw CompileError(Category::Syntax, s->loc, "expression statements must be function calls");
    expect(Tok::Semi, "';'");
    return s;
  }

  StmtPtr parseIf() {
    DepthGuard guard(*this, peek());
    StmtPtr s = makeStmt(StmtKind::If, advance().loc);
    s->expr = parseExpr();
    s->body = parseBlock();
    if (match(Tok::KwElse)) {
      s->hasElse = true;
      if (peek().kind == Tok::KwIf) {
        s->elseBody.push_back(parseIf());
      } else {
        s->elseBody = parseBlock();
      }
    }
    return s;
  }

  StmtPtr parseWhile() {
    StmtPtr s = makeStmt(StmtKind::While, advance().loc);
    s->expr = parseExpr();
    s->body = parseBlock();
    return s;
  }

  StmtPtr parseReturn() {
    StmtPtr s = makeStmt(StmtKind::Return, advance().loc);
    if (peek().kind != Tok::Semi) s->expr = parseExpr();
    expect(Tok::Semi, "';'");
    return s;
  }

  ExprPtr makeExpr(ExprKind kind, Loc loc) {
    auto e = std::make_unique<Expr>();
    e->kind = kind;
    e->loc = loc;
    return e;
  }

  ExprPtr parseExpr() { return parseBinary(1); }

  ExprPtr parseBinary(int minPrecedence) {
    DepthGuard guard(*this, peek());
    ExprPtr lhs = parseCast();
    for (size_t chain = 0;; ++chain) {
      auto info = binaryInfo(peek().kind);
      if (!info || info->precedence < minPrecedence) return lhs;
      if (depth_ + chain >= kMaxNesting) fail(peek(), "nesting is too deep (limit " + std::to_string(kMaxNesting) + ")");
      Loc loc = advance().loc;
      ExprPtr rhs = parseBinary(info->precedence + 1);
      ExprPtr e = makeExpr(ExprKind::Binary, loc);
      e->binary = info->kind;
      e->operands.push_back(std::move(lhs));
      e->operands.push_back(std::move(rhs));
      lhs = std::move(e);
    }
  }

  ExprPtr parseCast() {
    ExprPtr e = parseUnary();
    for (size_t chain = 0; peek().kind == Tok::KwAs; ++chain) {
      if (depth_ + chain >= kMaxNesting) fail(peek(), "nesting is too deep (limit " + std::to_string(kMaxNesting) + ")");
      Loc loc = advance().loc;
      ExprPtr cast = makeExpr(ExprKind::Cast, loc);
      cast->castTo = parseType(false);
      cast->operands.push_back(std::move(e));
      e = std::move(cast);
    }
    return e;
  }

  ExprPtr parseUnary() {
    const Token& token = peek();
    if (token.kind == Tok::Minus && (peek(1).kind == Tok::Int || peek(1).kind == Tok::Float)) {
      advance();
      ExprPtr literal = peek().kind == Tok::Int ? parseIntLiteral() : parseFloatLiteral();
      literal->negative = true;
      literal->loc = token.loc;
      return literal;
    }
    std::optional<UnaryKind> kind;
    if (token.kind == Tok::Minus) kind = UnaryKind::Neg;
    if (token.kind == Tok::Bang) kind = UnaryKind::Not;
    if (token.kind == Tok::Tilde) kind = UnaryKind::BitNot;
    if (token.kind == Tok::Amp) return parseAddressOf();
    if (!kind) return parsePrimary();
    DepthGuard guard(*this, token);
    advance();
    ExprPtr e = makeExpr(ExprKind::Unary, token.loc);
    e->unary = *kind;
    e->operands.push_back(parseUnary());
    return e;
  }

  ExprPtr makeExprAdvancing(ExprKind kind) { return makeExpr(kind, advance().loc); }

  ExprPtr parseAddressOf() {
    Loc loc = advance().loc;
    const std::string& name = expect(Tok::Ident, "a variable name").text;
    if (peek().kind == Tok::LBracket) {
      ExprPtr e = makeExpr(ExprKind::AddrOf, loc);
      e->name = name;
      e->operands.push_back(parseIndexSuffix());
      return e;
    }
    ExprPtr e = makeExpr(ExprKind::FieldAddr, loc);
    e->name = name;
    if (match(Tok::Dot)) e->field = expect(Tok::Ident, "a field name").text;
    return e;
  }

  ExprPtr parseIntLiteral() {
    const Token& token = advance();
    ExprPtr e = makeExpr(ExprKind::IntLit, token.loc);
    e->magnitude = token.magnitude;
    e->suffix = token.type;
    e->name = token.text;
    return e;
  }

  ExprPtr parseFloatLiteral() {
    const Token& token = advance();
    ExprPtr e = makeExpr(ExprKind::FloatLit, token.loc);
    e->suffix = token.type;
    e->name = token.text;
    return e;
  }

  ExprPtr parsePrimary() {
    const Token& token = peek();
    switch (token.kind) {
      case Tok::Int: return parseIntLiteral();
      case Tok::Float: return parseFloatLiteral();
      case Tok::KwTrue:
      case Tok::KwFalse: {
        ExprPtr e = makeExpr(ExprKind::BoolLit, token.loc);
        e->boolValue = token.kind == Tok::KwTrue;
        advance();
        return e;
      }
      case Tok::Str: {
        ExprPtr e = makeExpr(ExprKind::StrLit, token.loc);
        e->name = token.text;
        advance();
        return e;
      }
      case Tok::KwNull: return makeExprAdvancing(ExprKind::NullLit);
      case Tok::KwLoad: return parsePtrIntrinsic(ExprKind::PtrLoad, 1);
      case Tok::KwPadd: return parsePtrIntrinsic(ExprKind::PtrAdd, 2);
      case Tok::KwSizeof: return parsePtrIntrinsic(ExprKind::SizeOf, 0);
      case Tok::KwCallPtr: return parseIndirectCall();
      case Tok::Ident: {
        advance();
        if (peek().kind == Tok::Dot) {
          advance();
          ExprPtr e = makeExpr(ExprKind::Field, token.loc);
          e->name = token.text;
          e->field = expect(Tok::Ident, "a field name").text;
          return e;
        }
        if (peek().kind == Tok::LBracket) {
          ExprPtr index = parseIndexSuffix();
          bool member = match(Tok::Dot);
          ExprPtr e = makeExpr(member ? ExprKind::Field : ExprKind::Index, token.loc);
          e->name = token.text;
          if (member) e->field = expect(Tok::Ident, "a field name").text;
          e->operands.push_back(std::move(index));
          return e;
        }
        if (peek().kind != Tok::LParen) {
          ExprPtr e = makeExpr(ExprKind::Ident, token.loc);
          e->name = token.text;
          return e;
        }
        advance();
        ExprPtr call = makeExpr(ExprKind::Call, token.loc);
        call->name = token.text;
        if (peek().kind != Tok::RParen) {
          do {
            call->operands.push_back(parseExpr());
          } while (match(Tok::Comma));
        }
        expect(Tok::RParen, "')'");
        return call;
      }
      case Tok::LParen: {
        advance();
        ExprPtr e = parseExpr();
        expect(Tok::RParen, "')'");
        return e;
      }
      default: fail(token, "expected an expression but found '" + token.text + "'");
    }
  }
};

}

ast::Module parse(const std::string& source) { return Parser(tokenize(source)).parseModule(); }

}
