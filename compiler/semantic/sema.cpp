#include "semantic/sema.h"

#include <algorithm>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace bylink {

namespace {

using ast::BinaryKind;
using ast::Expr;
using ast::ExprKind;
using ast::ExprPtr;
using ast::Stmt;
using ast::StmtPtr;
using ast::StmtKind;
using ast::StmtList;
using ast::UnaryKind;

struct Signature {
  std::vector<Type> params;
  std::vector<std::string> paramStructs;
  Type ret;
  std::string retStruct;
};

struct ConstInfo {
  Type type;
  uint64_t bits;
};

bool isUntypedLiteral(const Expr& e) { return (e.kind == ExprKind::IntLit || e.kind == ExprKind::FloatLit) && !e.suffix; }

struct FieldLayout {
  std::string name;
  Type type;
  uint32_t offset;
};

struct StructLayout {
  std::vector<FieldLayout> fields;
  uint32_t size = 0;
};

class Analyzer {
 public:
  explicit Analyzer(ast::Module& module) : module_(module) {}

  void run() {
    declareStructs();
    declareTopLevel();
    declareStatics();
    for (ast::Const& c : module_.consts) checkConst(c);
    for (ast::Function& f : module_.functions) {
      if (!f.isExtern) checkFunction(f);
    }
  }

 private:
  ast::Module& module_;
  std::unordered_set<std::string> topLevelNames_;
  std::unordered_map<std::string, StructLayout> structs_;
  std::unordered_map<std::string, Signature> functions_;
  std::unordered_map<std::string, ConstInfo> consts_;
  std::unordered_map<std::string, int> staticIds_;
  ast::Function* fn_ = nullptr;
  std::unordered_set<std::string> takenNames_;
  StmtList prologue_;
  std::vector<std::unordered_map<std::string, int>> scopes_;
  int loopDepth_ = 0;

  [[noreturn]] static void fail(Category category, Loc loc, const std::string& message) {
    throw CompileError(category, loc, message);
  }

  static std::string quoted(const std::string& s) { return "'" + s + "'"; }

  static void expectType(Type found, Type expected, Loc loc) {
    if (found != expected) {
      fail(Category::Type, loc,
           std::string("expected ") + quoted(typeName(expected)) + " but found " + quoted(typeName(found)));
    }
  }

  void declareStructs() {
    for (const ast::StructDecl& decl : module_.structs) {
      if (structs_.count(decl.name) != 0) fail(Category::Semantic, decl.loc, "struct " + quoted(decl.name) + " is already defined");
      if (decl.fields.size() > kMaxStructFields) fail(Category::Semantic, decl.loc, "struct " + quoted(decl.name) + " has more than " + std::to_string(kMaxStructFields) + " fields");
      StructLayout layout;
      std::unordered_set<std::string> names;
      uint32_t end = 0;
      uint32_t alignment = 1;
      for (const ast::StructField& field : decl.fields) {
        if (!names.insert(field.name).second) fail(Category::Semantic, field.loc, "duplicate field " + quoted(field.name) + " in struct " + quoted(decl.name));
        uint32_t size = byteSize(field.type);
        uint32_t offset = (end + size - 1) / size * size;
        layout.fields.push_back(FieldLayout{field.name, field.type, offset});
        end = offset + size;
        alignment = std::max(alignment, size);
      }
      layout.size = (end + alignment - 1) / alignment * alignment;
      if (layout.size > kMaxBlobBytes) fail(Category::Semantic, decl.loc, "struct " + quoted(decl.name) + " is larger than " + std::to_string(kMaxBlobBytes) + " bytes");
      structs_.emplace(decl.name, std::move(layout));
    }
  }

  const StructLayout& findStruct(const std::string& name, Loc loc) const {
    auto it = structs_.find(name);
    if (it == structs_.end()) fail(Category::Semantic, loc, "unknown struct " + quoted(name));
    return it->second;
  }

  const FieldLayout& member(const std::string& structName, const std::string& field, Loc loc) const {
    for (const FieldLayout& candidate : findStruct(structName, loc).fields) {
      if (candidate.name == field) return candidate;
    }
    fail(Category::Semantic, loc, "struct " + quoted(structName) + " has no field " + quoted(field));
  }

  static ExprPtr makeNode(ExprKind kind, Type type, Loc loc) {
    auto e = std::make_unique<Expr>();
    e->kind = kind;
    e->type = type;
    e->loc = loc;
    return e;
  }

  static ExprPtr makeConstant(Type type, uint64_t bits, Loc loc) {
    ExprPtr e = makeNode(ExprKind::IntLit, type, loc);
    e->magnitude = bits;
    e->name = std::to_string(bits);
    e->suffix = type;
    e->constBits = bits;
    return e;
  }

  static ExprPtr makeFieldAddress(const std::string& name, int local, uint32_t offset, Loc loc) {
    ExprPtr e = makeNode(ExprKind::FieldAddr, Type::Ptr, loc);
    e->name = name;
    e->local = local;
    e->offset = offset;
    return e;
  }

  static ExprPtr makeByteOffset(ExprPtr pointer, uint32_t offset) {
    Loc loc = pointer->loc;
    ExprPtr e = makeNode(ExprKind::PtrAdd, Type::Ptr, loc);
    e->castTo = Type::I8;
    e->operands.push_back(std::move(pointer));
    e->operands.push_back(makeConstant(Type::I64, offset, loc));
    return e;
  }

  void resolvePointerMember(const std::string& structName, const std::string& field, Loc loc, Type& type, ExprPtr& pointer) {
    if (structName.empty()) return;
    if (field.empty()) fail(Category::Type, loc, "a whole struct cannot be loaded or stored; name a field as " + quoted(structName + ".field"));
    const FieldLayout& found = member(structName, field, loc);
    type = found.type;
    if (found.offset != 0) pointer = makeByteOffset(std::move(pointer), found.offset);
  }

  uint32_t structStorage(const std::string& structName, uint32_t count, Loc loc) const {
    uint64_t bytes = static_cast<uint64_t>(findStruct(structName, loc).size) * std::max<uint32_t>(count, 1);
    if (bytes > kMaxBlobBytes) fail(Category::Semantic, loc, "storage for " + quoted(structName) + " exceeds " + std::to_string(kMaxBlobBytes) + " bytes");
    return static_cast<uint32_t>(bytes);
  }

  void declareTopLevelName(const std::string& name, Loc loc) {
    if (!topLevelNames_.insert(name).second) fail(Category::Semantic, loc, quoted(name) + " is already defined");
  }

  void declareStatics() {
    if (module_.statics.size() > kMaxStatics) fail(Category::Semantic, module_.statics[kMaxStatics].loc, "more than " + std::to_string(kMaxStatics) + " static variables");
    for (size_t i = 0; i < module_.statics.size(); ++i) {
      ast::Static& s = module_.statics[i];
      declareTopLevelName(s.local.name, s.loc);
      if (!s.local.structName.empty()) s.local.blobBytes = structStorage(s.local.structName, s.local.arrayLength, s.loc);
      staticIds_.emplace(s.local.name, static_cast<int>(kStaticFlag | static_cast<uint32_t>(i)));
    }
  }

  static void collectNames(const StmtList& list, std::unordered_set<std::string>& names) {
    for (const StmtPtr& s : list) {
      if (s->kind == StmtKind::Let) names.insert(s->name);
      collectNames(s->body, names);
      collectNames(s->elseBody, names);
    }
  }

  static std::unordered_set<std::string> namesIn(const ast::Function& f) {
    std::unordered_set<std::string> names;
    for (const ast::Param& p : f.params) names.insert(p.name);
    collectNames(f.body, names);
    return names;
  }

  static std::string freshName(std::string base, std::unordered_set<std::string>& taken) {
    while (taken.count(base) != 0) base += "_";
    taken.insert(base);
    return base;
  }

  void passStructsByPointer(ast::Function& f) {
    bool byValue = !f.retStruct.empty();
    for (const ast::Param& p : f.params) byValue = byValue || !p.structName.empty();
    if (!byValue) return;
    if (f.isExtern) fail(Category::Semantic, f.loc, "extern function " + quoted(f.name) + " cannot take or return structs by value");
    std::unordered_set<std::string> taken = namesIn(f);
    for (ast::Param& p : f.params) {
      if (p.structName.empty()) continue;
      findStruct(p.structName, p.loc);
      p.valueName = p.name;
      p.name = freshName(p.name + "_in", taken);
      p.type = Type::Ptr;
    }
    if (f.retStruct.empty()) return;
    findStruct(f.retStruct, f.loc);
    ast::Param out;
    out.name = freshName("ret_out", taken);
    out.type = Type::Ptr;
    out.loc = f.loc;
    f.params.insert(f.params.begin(), std::move(out));
    f.ret = Type::Ptr;
  }

  void declareTopLevel() {
    for (const ast::Const& c : module_.consts) declareTopLevelName(c.name, c.loc);
    for (ast::Function& f : module_.functions) {
      declareTopLevelName(f.name, f.loc);
      if (f.isExtern && f.name == "main") fail(Category::Semantic, f.loc, "'main' cannot be declared extern");
      if (f.name == "main" && (!f.params.empty() || f.ret != Type::I32)) {
        fail(Category::Semantic, f.loc, "'main' must have the signature 'fn main() -> i32'");
      }
      passStructsByPointer(f);
      Signature sig{{}, {}, f.ret, f.retStruct};
      for (const ast::Param& p : f.params) {
        sig.params.push_back(p.type);
        sig.paramStructs.push_back(p.structName);
      }
      functions_.emplace(f.name, std::move(sig));
    }
  }

  void checkConst(ast::Const& c) {
    Type found = checkValue(*c.init, c.type);
    expectType(found, c.type, c.init->loc);
    c.bits = evalConst(*c.init);
    consts_.emplace(c.name, ConstInfo{c.type, c.bits});
  }

  uint64_t evalConst(const Expr& e) {
    if (e.constBits) return *e.constBits;
    switch (e.kind) {
      case ExprKind::Unary: {
        uint64_t v = evalConst(*e.operands[0]);
        Type t = e.type;
        switch (e.unary) {
          case UnaryKind::Neg: return *evalBinary(BinOp::Sub, t, isFloat(t) ? floatBits(t, -0.0) : 0, v);
          case UnaryKind::Not: return v ^ 1;
          case UnaryKind::BitNot: return truncate(t, ~v);
        }
        break;
      }
      case ExprKind::Binary: {
        uint64_t a = evalConst(*e.operands[0]);
        uint64_t b = evalConst(*e.operands[1]);
        if (e.binary == BinaryKind::LogAnd) return a & b;
        if (e.binary == BinaryKind::LogOr) return a | b;
        Type operandType = e.operands[0]->type;
        if (ast::isComparison(e.binary)) return evalCompare(ast::toCmpOp(e.binary), operandType, a, b) ? 1 : 0;
        auto result = evalBinary(ast::toBinOp(e.binary), e.type, a, b);
        if (!result) fail(Category::Semantic, e.loc, "division by zero, shift out of range or overflow in constant expression");
        return *result;
      }
      case ExprKind::Cast: return evalCast(e.operands[0]->type, e.type, evalConst(*e.operands[0]));
      default: break;
    }
    fail(Category::Semantic, e.loc, "expression is not a compile-time constant");
  }

  void checkFunction(ast::Function& f) {
    fn_ = &f;
    scopes_.clear();
    loopDepth_ = 0;
    scopes_.emplace_back();
    takenNames_ = namesIn(f);
    prologue_.clear();
    for (const ast::Param& p : f.params) declareLocal(p.name, p.type, false, p.loc);
    for (size_t i = 0; i < f.params.size(); ++i) {
      if (!f.params[i].structName.empty()) copyValueParameter(f.params[i], static_cast<int>(i));
    }
    checkBlock(f.body);
    f.body.insert(f.body.begin(), std::make_move_iterator(prologue_.begin()), std::make_move_iterator(prologue_.end()));
    prologue_.clear();
    if (f.ret != Type::Void && !ast::terminates(f.body)) {
      fail(Category::Semantic, f.loc, "function " + quoted(f.name) + " does not return a value on every path");
    }
    fn_ = nullptr;
  }

  StmtPtr makeStatement(StmtKind kind, Loc loc) {
    auto s = std::make_unique<Stmt>();
    s->kind = kind;
    s->loc = loc;
    return s;
  }

  StmtPtr makeLocalStruct(const std::string& name, int local, const std::string& structName, Loc loc) {
    StmtPtr s = makeStatement(StmtKind::Let, loc);
    s->name = name;
    s->local = local;
    s->isMutable = true;
    s->structName = structName;
    s->blobBytes = localAt(local).blobBytes;
    return s;
  }

  StmtPtr makeCopy(ExprPtr destination, ExprPtr source, uint32_t bytes, Loc loc) {
    StmtPtr s = makeStatement(StmtKind::PtrCopy, loc);
    s->blobBytes = bytes;
    s->index = std::move(destination);
    s->expr = std::move(source);
    return s;
  }

  ExprPtr makeLocalRead(const std::string& name, int local, Type type, Loc loc) {
    ExprPtr e = makeNode(ExprKind::Ident, type, loc);
    e->name = name;
    e->local = local;
    return e;
  }

  void copyValueParameter(const ast::Param& p, int pointerLocal) {
    int local = declareLocal(p.valueName, Type::Void, true, p.loc, 0, findStruct(p.structName, p.loc).size, p.structName);
    prologue_.push_back(makeLocalStruct(p.valueName, local, p.structName, p.loc));
    prologue_.push_back(makeCopy(makeFieldAddress(p.valueName, local, 0, p.loc), makeLocalRead(p.name, pointerLocal, Type::Ptr, p.loc), localAt(local).blobBytes, p.loc));
  }

  ExprPtr declareTemporary(const std::string& structName, Loc loc) {
    std::string name = freshName("tmp", takenNames_);
    int local = static_cast<int>(fn_->locals.size());
    fn_->locals.push_back(ast::Local{name, Type::Void, true, 0, findStruct(structName, loc).size, structName});
    prologue_.push_back(makeLocalStruct(name, local, structName, loc));
    return makeFieldAddress(name, local, 0, loc);
  }

  const ast::Local& localAt(int id) const { return ast::localAt(module_, fn_, id); }

  int declareLocal(const std::string& name, Type type, bool isMutable, Loc loc, uint32_t arrayLength = 0, uint32_t blobBytes = 0, const std::string& structName = std::string()) {
    if (scopes_.back().count(name) != 0) fail(Category::Semantic, loc, quoted(name) + " is already declared in this scope");
    int index = static_cast<int>(fn_->locals.size());
    fn_->locals.push_back(ast::Local{name, type, isMutable, arrayLength, blobBytes, structName});
    scopes_.back()[name] = index;
    return index;
  }

  std::optional<int> findLocal(const std::string& name) const {
    for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
      auto it = scope->find(name);
      if (it != scope->end()) return it->second;
    }
    auto staticVariable = staticIds_.find(name);
    if (staticVariable != staticIds_.end()) return staticVariable->second;
    return std::nullopt;
  }

  void checkBlock(StmtList& list) {
    scopes_.emplace_back();
    for (size_t i = 0; i < list.size(); ++i) {
      if (i > 0 && ast::terminates(*list[i - 1])) fail(Category::Semantic, list[i]->loc, "unreachable statement");
      checkStmt(*list[i]);
    }
    scopes_.pop_back();
  }

  void checkStmt(Stmt& s) {
    switch (s.kind) {
      case StmtKind::Let: {
        if (!s.structName.empty() || s.blobBytes > 0) {
          if (!s.structName.empty()) s.blobBytes = structStorage(s.structName, s.arrayLength, s.loc);
          if (!s.isMutable) fail(Category::Semantic, s.loc, "struct " + quoted(s.name) + " must be declared with 'let mut'");
          s.local = declareLocal(s.name, Type::Void, true, s.loc, s.arrayLength, s.blobBytes, s.structName);
          break;
        }
        if (s.arrayLength > 0) {
          if (!s.isMutable) fail(Category::Semantic, s.loc, "array " + quoted(s.name) + " must be declared with 'let mut'");
          s.local = declareLocal(s.name, s.declType, true, s.loc, s.arrayLength);
          break;
        }
        Type found = checkValue(*s.expr, s.declType);
        expectType(found, s.declType, s.expr->loc);
        s.local = declareLocal(s.name, s.declType, s.isMutable, s.loc);
        break;
      }
      case StmtKind::Assign: {
        auto local = findLocal(s.name);
        if (!local) {
          if (consts_.count(s.name) != 0) fail(Category::Semantic, s.loc, "cannot assign to constant " + quoted(s.name));
          fail(Category::Semantic, s.loc, "undefined variable " + quoted(s.name));
        }
        const ast::Local& target = localAt(*local);
        if (target.arrayLength > 0) fail(Category::Type, s.loc, "cannot assign to array " + quoted(s.name) + " as a whole; assign its elements");
        if (target.blobBytes > 0) {
          resolveStructCopy(s, *local);
          break;
        }
        if (!target.isMutable) fail(Category::Semantic, s.loc, "cannot assign to immutable variable " + quoted(s.name));
        expectType(checkValue(*s.expr, target.type), target.type, s.expr->loc);
        s.local = *local;
        break;
      }
      case StmtKind::AssignIndex: {
        int element = elementLocal(s.name, s.loc);
        if (!localAt(element).structName.empty()) {
          resolveElementCopy(s, element);
          break;
        }
        s.local = arrayLocal(s.name, s.loc);
        const ast::Local& target = localAt(s.local);
        checkIndex(*s.index, s.name, target.arrayLength);
        expectType(checkValue(*s.expr, target.type), target.type, s.expr->loc);
        break;
      }
      case StmtKind::PtrCopy:
        if (!s.structName.empty()) {
          s.blobBytes = findStruct(s.structName, s.loc).size;
          s.structName.clear();
        }
        checkPointerOperand(*s.index);
        checkPointerOperand(*s.expr);
        break;
      case StmtKind::PtrStore:
        checkPointerOperand(*s.index);
        resolvePointerMember(s.structName, s.field, s.loc, s.declType, s.index);
        s.structName.clear();
        s.field.clear();
        expectType(checkValue(*s.expr, s.declType), s.declType, s.expr->loc);
        break;
      case StmtKind::AssignField: {
        if (s.index) {
          Type fieldType = Type::Void;
          ExprPtr address = elementFieldAddress(s.name, std::move(s.index), s.field, s.loc, fieldType);
          expectType(checkValue(*s.expr, fieldType), fieldType, s.expr->loc);
          s.kind = StmtKind::PtrStore;
          s.declType = fieldType;
          s.index = std::move(address);
          s.name.clear();
          s.field.clear();
          break;
        }
        int local = structLocal(s.name, s.loc);
        const FieldLayout& found = member(localAt(local).structName, s.field, s.loc);
        expectType(checkValue(*s.expr, found.type), found.type, s.expr->loc);
        s.kind = StmtKind::PtrStore;
        s.declType = found.type;
        s.index = makeFieldAddress(s.name, local, found.offset, s.loc);
        s.name.clear();
        s.field.clear();
        break;
      }
      case StmtKind::If:
        expectType(checkValue(*s.expr, Type::Bool), Type::Bool, s.expr->loc);
        checkBlock(s.body);
        if (s.hasElse) checkBlock(s.elseBody);
        break;
      case StmtKind::While:
        expectType(checkValue(*s.expr, Type::Bool), Type::Bool, s.expr->loc);
        ++loopDepth_;
        checkBlock(s.body);
        --loopDepth_;
        break;
      case StmtKind::Return:
        checkReturn(s);
        break;
      case StmtKind::Break:
      case StmtKind::Continue:
        if (loopDepth_ == 0) fail(Category::Semantic, s.loc, std::string(s.kind == StmtKind::Break ? "'break'" : "'continue'") + " outside of a loop");
        break;
      case StmtKind::Call:
        checkExpr(*s.expr, std::nullopt);
        break;
      case StmtKind::Block:
        checkBlock(s.body);
        break;
    }
  }

  void returnStructValue(Stmt& s) {
    if (!s.expr) fail(Category::Type, s.loc, "expected a return value of struct " + quoted(fn_->retStruct));
    requireStructValue(*s.expr, fn_->retStruct);
    const ast::Param& out = fn_->params.front();
    StmtPtr copy = makeCopy(makeLocalRead(out.name, 0, Type::Ptr, s.loc), std::move(s.expr), findStruct(fn_->retStruct, s.loc).size, s.loc);
    StmtPtr done = makeStatement(StmtKind::Return, s.loc);
    done->expr = makeLocalRead(out.name, 0, Type::Ptr, s.loc);
    s.kind = StmtKind::Block;
    s.body.push_back(std::move(copy));
    s.body.push_back(std::move(done));
  }

  void checkReturn(Stmt& s) {
    if (!fn_->retStruct.empty()) {
      returnStructValue(s);
      return;
    }
    if (fn_->ret == Type::Void) {
      if (s.expr) fail(Category::Type, s.expr->loc, "a void function cannot return a value");
      return;
    }
    if (!s.expr) fail(Category::Type, s.loc, std::string("expected a return value of type ") + quoted(typeName(fn_->ret)));
    expectType(checkValue(*s.expr, fn_->ret), fn_->ret, s.expr->loc);
  }

  Type checkValue(Expr& e, std::optional<Type> expected) {
    Type t = checkExpr(e, expected);
    if (t == Type::Void) fail(Category::Type, e.loc, "expression has type 'void' and produces no value");
    if (e.kind == ExprKind::Call && !e.structName.empty()) {
      fail(Category::Type, e.loc, "struct " + quoted(e.structName) + " returned by " + quoted(e.name) + " must be assigned to a struct variable or passed as an argument");
    }
    return t;
  }

  bool resolveStructValue(Expr& e, const std::string& structName) {
    if (e.kind == ExprKind::Call) {
      e.type = checkCall(e);
      return e.structName == structName;
    }
    if (e.kind == ExprKind::Ident) {
      auto local = findLocal(e.name);
      if (!local) return false;
      const ast::Local& found = localAt(*local);
      if (found.arrayLength != 0 || found.structName != structName) return false;
      ExprPtr address = makeFieldAddress(e.name, *local, 0, e.loc);
      e = std::move(*address);
      return true;
    }
    if (e.kind == ExprKind::Index) {
      auto local = findLocal(e.name);
      if (!local || localAt(*local).arrayLength == 0 || localAt(*local).structName != structName) return false;
      const ast::Local& array = localAt(*local);
      checkIndex(*e.operands[0], e.name, array.arrayLength);
      e.kind = ExprKind::AddrOf;
      e.local = *local;
      e.offset = findStruct(structName, e.loc).size;
      e.type = Type::Ptr;
      return true;
    }
    return false;
  }

  void requireStructValue(Expr& e, const std::string& structName) {
    if (!resolveStructValue(e, structName)) fail(Category::Type, e.loc, "expected a struct value of type " + quoted(structName));
  }

  Type checkExpr(Expr& e, std::optional<Type> expected) {
    switch (e.kind) {
      case ExprKind::IntLit: return e.type = checkIntLiteral(e, expected);
      case ExprKind::FloatLit: return e.type = checkFloatLiteral(e, expected);
      case ExprKind::BoolLit:
        e.constBits = e.boolValue ? 1 : 0;
        return e.type = Type::Bool;
      case ExprKind::Ident: return e.type = checkIdent(e);
      case ExprKind::Unary: return e.type = checkUnary(e, expected);
      case ExprKind::Binary: return e.type = checkBinary(e, expected);
      case ExprKind::Call: return e.type = checkCall(e);
      case ExprKind::Cast: return e.type = checkCast(e);
      case ExprKind::Index: return e.type = checkIndexExpr(e);
      case ExprKind::StrLit: return e.type = Type::Ptr;
      case ExprKind::NullLit:
        e.constBits = 0;
        return e.type = Type::Ptr;
      case ExprKind::AddrOf: return e.type = checkAddressOf(e);
      case ExprKind::PtrLoad:
        checkPointerOperand(*e.operands[0]);
        resolvePointerMember(e.structName, e.field, e.loc, e.castTo, e.operands[0]);
        e.structName.clear();
        e.field.clear();
        return e.type = e.castTo;
      case ExprKind::Field: return checkField(e);
      case ExprKind::FieldAddr: return e.type = checkFieldAddress(e);
      case ExprKind::SizeOf: return checkSizeOf(e);
      case ExprKind::FuncAddr: return e.type = checkFunctionAddress(e);
      case ExprKind::CallPtr: return e.type = checkIndirectCall(e);
      case ExprKind::PtrAdd: return e.type = checkPtrAdd(e);
    }
    return Type::Void;
  }

  Type checkIntLiteral(Expr& e, std::optional<Type> expected) {
    Type t;
    if (e.suffix) {
      t = *e.suffix;
    } else if (expected && isInteger(*expected)) {
      t = *expected;
    } else if (expected && isFloat(*expected)) {
      fail(Category::Type, e.loc, "integer literal " + quoted(e.name) + " cannot initialise " + quoted(typeName(*expected)) + "; write it as a float literal such as " + quoted(e.name + ".0"));
    } else {
      fail(Category::Type, e.loc, "cannot infer the type of integer literal " + quoted(e.name) + "; add a suffix such as 'i32' or use it where a type is expected");
    }
    if (!literalFits(t, e.negative, e.magnitude)) {
      fail(Category::Type, e.loc, std::string("integer literal ") + (e.negative ? "-" : "") + e.name + " does not fit in type " + quoted(typeName(t)));
    }
    e.constBits = literalBits(t, e.negative, e.magnitude);
    return t;
  }

  Type checkFloatLiteral(Expr& e, std::optional<Type> expected) {
    Type t;
    std::string text = std::string(e.negative ? "-" : "") + e.name + (e.suffix ? typeName(*e.suffix) : "");
    if (e.suffix) {
      t = *e.suffix;
    } else if (expected && isFloat(*expected)) {
      t = *expected;
    } else if (expected && *expected != Type::Void) {
      fail(Category::Type, e.loc, "float literal " + quoted(text) + " cannot initialise " + quoted(typeName(*expected)));
    } else {
      fail(Category::Type, e.loc, "cannot infer the type of float literal " + quoted(text) + "; add a suffix such as 'f32' or use it where a float type is expected");
    }
    auto bits = floatLiteralBits(t, e.negative, e.name);
    if (!bits) fail(Category::Type, e.loc, "float literal " + quoted(text) + " does not fit in type " + quoted(typeName(t)));
    e.constBits = *bits;
    return t;
  }

  int elementLocal(const std::string& name, Loc loc) {
    auto local = findLocal(name);
    bool known = local || consts_.count(name) != 0;
    if (!local) fail(known ? Category::Type : Category::Semantic, loc, quoted(name) + (known ? " is not an array" : " is not defined"));
    const ast::Local& found = localAt(*local);
    if (found.arrayLength == 0 && (found.blobBytes == 0 || !found.structName.empty())) fail(Category::Type, loc, quoted(name) + " is not an array");
    return *local;
  }

  int arrayLocal(const std::string& name, Loc loc) {
    int local = elementLocal(name, loc);
    if (localAt(local).type == Type::Void) {
      fail(Category::Type, loc, quoted(name) + " holds structs; access a field as " + quoted(name + "[i].field") + " or take an element address with '&'");
    }
    return local;
  }

  int structArrayLocal(const std::string& name, Loc loc) {
    int local = elementLocal(name, loc);
    if (localAt(local).structName.empty()) fail(Category::Type, loc, quoted(name) + " is not an array of structs");
    return local;
  }

  ExprPtr elementFieldAddress(const std::string& name, ExprPtr index, const std::string& field, Loc loc, Type& fieldType) {
    int local = structArrayLocal(name, loc);
    const ast::Local& array = localAt(local);
    checkIndex(*index, name, array.arrayLength);
    const FieldLayout& found = member(array.structName, field, loc);
    fieldType = found.type;
    ExprPtr address = makeNode(ExprKind::AddrOf, Type::Ptr, loc);
    address->name = name;
    address->local = local;
    address->offset = findStruct(array.structName, loc).size;
    address->operands.push_back(std::move(index));
    return found.offset == 0 ? std::move(address) : makeByteOffset(std::move(address), found.offset);
  }

  uint32_t elementCount(const ast::Local& array, const Expr& address) {
    if (array.type != Type::Void) return array.arrayLength;
    if (address.offset == 0 || array.blobBytes % address.offset != 0) {
      fail(Category::Semantic, address.loc, "element stride " + std::to_string(address.offset) + " does not divide the " + std::to_string(array.blobBytes) + " bytes of " + quoted(array.name));
    }
    return array.blobBytes / address.offset;
  }

  void checkIndex(Expr& index, const std::string& name, uint32_t length) {
    Type t = checkValue(index, Type::I64);
    if (!isInteger(t)) fail(Category::Type, index.loc, "array index must be an integer but found " + quoted(typeName(t)));
    if (!index.constBits) return;
    bool negative = isSigned(t) && signedValue(t, *index.constBits) < 0;
    if (negative || *index.constBits >= length) {
      std::string shown = negative ? std::to_string(signedValue(t, *index.constBits)) : std::to_string(*index.constBits);
      fail(Category::Semantic, index.loc, "index " + shown + " is out of bounds for array " + quoted(name) + " of length " + std::to_string(length));
    }
  }

  Type checkIndexExpr(Expr& e) {
    e.local = arrayLocal(e.name, e.loc);
    const ast::Local& array = localAt(e.local);
    checkIndex(*e.operands[0], e.name, array.arrayLength);
    return array.type;
  }

  void checkPointerOperand(Expr& operand) {
    Type t = checkValue(operand, Type::Ptr);
    if (t != Type::Ptr) fail(Category::Type, operand.loc, "expected 'ptr' but found " + quoted(typeName(t)));
  }

  Type checkAddressOf(Expr& e) {
    e.local = elementLocal(e.name, e.loc);
    const ast::Local& array = localAt(e.local);
    if (!array.structName.empty()) e.offset = findStruct(array.structName, e.loc).size;
    checkIndex(*e.operands[0], e.name, elementCount(array, e));
    return Type::Ptr;
  }

  Type checkPtrAdd(Expr& e) {
    checkPointerOperand(*e.operands[0]);
    Type t = checkValue(*e.operands[1], Type::I64);
    if (!isInteger(t)) fail(Category::Type, e.operands[1]->loc, "pointer offset must be an integer but found " + quoted(typeName(t)));
    if (e.structName.empty()) return Type::Ptr;
    uint32_t size = findStruct(e.structName, e.loc).size;
    ExprPtr count = std::move(e.operands[1]);
    if (count->type != Type::I64) {
      ExprPtr widened = makeNode(ExprKind::Cast, Type::I64, count->loc);
      widened->castTo = Type::I64;
      widened->operands.push_back(std::move(count));
      count = std::move(widened);
    }
    ExprPtr bytes = makeNode(ExprKind::Binary, Type::I64, count->loc);
    bytes->binary = BinaryKind::Mul;
    bytes->operands.push_back(std::move(count));
    bytes->operands.push_back(makeConstant(Type::I64, size, e.loc));
    e.operands[1] = std::move(bytes);
    e.castTo = Type::I8;
    e.structName.clear();
    return Type::Ptr;
  }

  int structLocal(const std::string& name, Loc loc) {
    auto local = findLocal(name);
    if (!local || localAt(*local).blobBytes == 0 || localAt(*local).arrayLength > 0) {
      bool known = local || consts_.count(name) != 0;
      fail(known ? Category::Type : Category::Semantic, loc, quoted(name) + (known ? " is not a struct" : " is not defined"));
    }
    return *local;
  }

  Type checkField(Expr& e) {
    Type fieldType = Type::Void;
    ExprPtr address;
    if (!e.operands.empty()) {
      address = elementFieldAddress(e.name, std::move(e.operands[0]), e.field, e.loc, fieldType);
    } else {
      int local = structLocal(e.name, e.loc);
      const FieldLayout& found = member(localAt(local).structName, e.field, e.loc);
      fieldType = found.type;
      address = makeFieldAddress(e.name, local, found.offset, e.loc);
    }
    e.kind = ExprKind::PtrLoad;
    e.castTo = fieldType;
    e.operands.clear();
    e.operands.push_back(std::move(address));
    e.name.clear();
    e.field.clear();
    return e.type = fieldType;
  }

  void resolveStructCopy(Stmt& s, int targetLocal) {
    const std::string structName = localAt(targetLocal).structName;
    const uint32_t bytes = localAt(targetLocal).blobBytes;
    if (structName.empty() || !resolveStructValue(*s.expr, structName)) {
      fail(Category::Type, s.loc, "cannot assign to " + std::string(structName.empty() ? "array " : "struct ") + quoted(s.name) + " as a whole; " +
                                      (structName.empty() ? "assign its elements" : "assign its fields or a struct value of the same type"));
    }
    s.kind = StmtKind::PtrCopy;
    s.blobBytes = bytes;
    s.index = makeFieldAddress(s.name, targetLocal, 0, s.loc);
    s.name.clear();
  }

  void resolveElementCopy(Stmt& s, int arrayLocalId) {
    const std::string structName = localAt(arrayLocalId).structName;
    const uint32_t length = localAt(arrayLocalId).arrayLength;
    checkIndex(*s.index, s.name, length);
    requireStructValue(*s.expr, structName);
    ExprPtr address = makeNode(ExprKind::AddrOf, Type::Ptr, s.loc);
    address->name = s.name;
    address->local = arrayLocalId;
    address->offset = findStruct(structName, s.loc).size;
    address->operands.push_back(std::move(s.index));
    s.kind = StmtKind::PtrCopy;
    s.blobBytes = address->offset;
    s.index = std::move(address);
    s.name.clear();
  }

  Type checkFunctionAddress(const Expr& e) {
    if (functions_.find(e.name) == functions_.end()) fail(Category::Semantic, e.loc, "undefined function " + quoted(e.name));
    return Type::Ptr;
  }

  Type checkIndirectCall(Expr& e) {
    if (e.operands.size() > kMaxIndirectArguments + 1) fail(Category::Semantic, e.loc, "indirect call has more than " + std::to_string(kMaxIndirectArguments) + " arguments");
    Expr& target = *e.operands[0];
    expectType(checkValue(target, Type::Ptr), Type::Ptr, target.loc);
    for (size_t i = 1; i < e.operands.size(); ++i) checkValue(*e.operands[i], std::nullopt);
    return e.castTo;
  }

  Type checkFieldAddress(Expr& e) {
    if (e.field.empty() && e.offset == 0 && !findLocal(e.name) && functions_.count(e.name) != 0) {
      e.kind = ExprKind::FuncAddr;
      return checkFunctionAddress(e);
    }
    e.local = structLocal(e.name, e.loc);
    const ast::Local& target = localAt(e.local);
    if (!e.field.empty()) {
      e.offset = member(target.structName, e.field, e.loc).offset;
      e.field.clear();
    }
    if (e.offset >= target.blobBytes) fail(Category::Semantic, e.loc, "offset " + std::to_string(e.offset) + " is outside struct " + quoted(e.name));
    return Type::Ptr;
  }

  Type checkSizeOf(Expr& e) {
    uint64_t size = e.structName.empty() ? byteSize(e.castTo) : findStruct(e.structName, e.loc).size;
    e.kind = ExprKind::IntLit;
    e.magnitude = size;
    e.name = std::to_string(size);
    e.suffix = Type::U64;
    e.constBits = size;
    e.structName.clear();
    return e.type = Type::U64;
  }

  Type checkIdent(Expr& e) {
    if (auto local = findLocal(e.name)) {
      const ast::Local& found = localAt(*local);
      if (found.arrayLength > 0) fail(Category::Type, e.loc, "array " + quoted(e.name) + " cannot be used as a value; index it");
      if (found.blobBytes > 0) fail(Category::Type, e.loc, "struct " + quoted(e.name) + " cannot be used as a value; access a field or take its address with '&'");
      e.local = *local;
      return found.type;
    }
    auto it = consts_.find(e.name);
    if (it == consts_.end()) fail(Category::Semantic, e.loc, "undefined variable " + quoted(e.name));
    e.constBits = it->second.bits;
    return it->second.type;
  }

  Type checkUnary(Expr& e, std::optional<Type> expected) {
    Expr& operand = *e.operands[0];
    switch (e.unary) {
      case UnaryKind::Neg: {
        Type t = checkValue(operand, expected);
        if (!isFloat(t) && !(isInteger(t) && isSigned(t))) fail(Category::Type, e.loc, "unary '-' requires a signed integer or float but found " + quoted(typeName(t)));
        return t;
      }
      case UnaryKind::Not: {
        Type t = checkValue(operand, Type::Bool);
        if (t != Type::Bool) fail(Category::Type, e.loc, "'!' requires 'bool' but found " + quoted(typeName(t)));
        return t;
      }
      case UnaryKind::BitNot: {
        Type t = checkValue(operand, expected);
        if (!isInteger(t)) fail(Category::Type, e.loc, "'~' requires an integer but found " + quoted(typeName(t)));
        return t;
      }
    }
    return Type::Void;
  }

  Type checkBinary(Expr& e, std::optional<Type> expected) {
    BinaryKind kind = e.binary;
    Expr& l = *e.operands[0];
    Expr& r = *e.operands[1];
    if (ast::isLogical(kind)) {
      Type lt = checkValue(l, Type::Bool);
      Type rt = checkValue(r, Type::Bool);
      if (lt != Type::Bool || rt != Type::Bool) {
        fail(Category::Type, e.loc, std::string("'") + ast::binaryText(kind) + "' requires 'bool' operands");
      }
      return Type::Bool;
    }
    std::optional<Type> hint = ast::isComparison(kind) ? std::nullopt : expected;
    Type lt;
    Type rt;
    if (isUntypedLiteral(l) && !isUntypedLiteral(r)) {
      rt = checkValue(r, hint);
      lt = checkValue(l, rt);
    } else {
      lt = checkValue(l, hint);
      rt = checkValue(r, lt);
    }
    if (lt != rt) {
      fail(Category::Type, e.loc, std::string("operands of '") + ast::binaryText(kind) + "' have different types " + quoted(typeName(lt)) + " and " + quoted(typeName(rt)) + "; use 'as' to convert explicitly");
    }
    bool equality = kind == BinaryKind::Eq || kind == BinaryKind::Ne;
    bool bitwise = kind == BinaryKind::BitAnd || kind == BinaryKind::BitOr || kind == BinaryKind::BitXor;
    bool shift = kind == BinaryKind::Shl || kind == BinaryKind::Shr;
    bool allowed = false;
    if (lt == Type::Bool) {
      allowed = equality || bitwise;
    } else if (lt == Type::Ptr) {
      allowed = equality;
    } else if (isFloat(lt)) {
      allowed = !bitwise && !shift;
    } else {
      allowed = isInteger(lt);
    }
    if (!allowed) {
      fail(Category::Type, e.loc, std::string("operator '") + ast::binaryText(kind) + "' is not supported for type " + quoted(typeName(lt)));
    }
    return ast::isComparison(kind) ? Type::Bool : lt;
  }

  Type checkCall(Expr& e) {
    auto it = functions_.find(e.name);
    if (it == functions_.end()) fail(Category::Semantic, e.loc, "undefined function " + quoted(e.name));
    const Signature& sig = it->second;
    size_t hidden = sig.retStruct.empty() ? 0 : 1;
    if (e.operands.size() + hidden != sig.params.size()) {
      fail(Category::Semantic, e.loc, "function " + quoted(e.name) + " expects " + std::to_string(sig.params.size() - hidden) + " argument(s) but " + std::to_string(e.operands.size()) + " were given");
    }
    for (size_t i = 0; i < e.operands.size(); ++i) {
      Expr& arg = *e.operands[i];
      const std::string& structName = sig.paramStructs[i + hidden];
      if (!structName.empty()) {
        requireStructValue(arg, structName);
      } else {
        expectType(checkValue(arg, sig.params[i + hidden]), sig.params[i + hidden], arg.loc);
      }
    }
    if (hidden != 0) {
      e.operands.insert(e.operands.begin(), declareTemporary(sig.retStruct, e.loc));
      e.structName = sig.retStruct;
    }
    return sig.ret;
  }

  Type checkCast(Expr& e) {
    Type from = checkValue(*e.operands[0], std::nullopt);
    if (e.castTo == Type::Bool && from != Type::Bool) {
      fail(Category::Type, e.loc, "cannot convert " + quoted(typeName(from)) + " to 'bool'; compare with zero instead");
    }
    if (from == Type::Bool && isFloat(e.castTo)) {
      fail(Category::Type, e.loc, "cannot convert 'bool' to " + quoted(typeName(e.castTo)) + "; convert it to an integer first");
    }
    if ((from == Type::Ptr && e.castTo != Type::U64 && e.castTo != Type::Ptr) || (e.castTo == Type::Ptr && from != Type::U64 && from != Type::Ptr)) {
      fail(Category::Type, e.loc, "'ptr' converts only to and from 'u64'; cannot convert " + quoted(typeName(from)) + " to " + quoted(typeName(e.castTo)));
    }
    return e.castTo;
  }
};

}

void analyze(ast::Module& module) { Analyzer(module).run(); }

}
