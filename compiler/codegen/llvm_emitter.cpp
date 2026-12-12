#include "codegen/llvm_emitter.h"

#include <cstdio>
#include <set>
#include <sstream>
#include <unordered_map>

namespace bylink {

namespace {

using ir::Instr;
using ir::Opcode;
using ir::Value;

std::string llvmType(Type type) {
  if (type == Type::Void) return "void";
  if (type == Type::F32) return "float";
  if (type == Type::F64) return "double";
  if (type == Type::Ptr) return "ptr";
  return "i" + std::to_string(bitWidth(type));
}

std::string floatConstText(const Value& v) {
  char buffer[24];
  std::snprintf(buffer, sizeof(buffer), "0x%016llX", static_cast<unsigned long long>(floatBits(Type::F64, floatValue(v.type, v.bits))));
  return buffer;
}

const char* extensionAttribute(Type type) {
  switch (type) {
    case Type::I8:
    case Type::I16: return "signext";
    case Type::U8:
    case Type::U16:
    case Type::Bool: return "zeroext";
    default: return "";
  }
}

std::string abiReturn(Type type) {
  std::string attribute = extensionAttribute(type);
  return (attribute.empty() ? "" : attribute + " ") + llvmType(type);
}

std::string abiParameter(Type type) {
  std::string attribute = extensionAttribute(type);
  return llvmType(type) + (attribute.empty() ? "" : " " + attribute);
}

std::string externDeclaration(const ir::Function& fn) {
  std::string out = "declare " + abiReturn(fn.ret) + " @" + fn.name + "(";
  for (size_t i = 0; i < fn.params.size(); ++i) out += (i != 0 ? ", " : "") + abiParameter(fn.params[i]);
  return out + ")";
}

std::string constText(const Value& v) {
  if (v.type == Type::Bool) return v.bits != 0 ? "true" : "false";
  if (isFloat(v.type)) return floatConstText(v);
  if (v.type == Type::Ptr) return "null";
  return std::to_string(signedValue(v.type, v.bits));
}

std::string llvmString(const std::string& text) {
  static const char* hex = "0123456789ABCDEF";
  std::string out;
  for (unsigned char c : text) {
    if (c < 0x20 || c > 0x7E || c == '"' || c == '\\') {
      out += '\\';
      out += hex[c >> 4];
      out += hex[c & 15];
    } else {
      out += static_cast<char>(c);
    }
  }
  return out;
}

std::string functionName(const ir::Module& module, const std::string& name) {
  if (name == "main") return "@main";
  const ir::Function* fn = module.find(name);
  if (fn && fn->isExtern()) return "@" + name;
  return "@\"" + module.name + "." + name + "\"";
}

const char* binaryMnemonic(BinOp op, Type type) {
  bool sign = isSigned(type);
  if (isFloat(type)) {
    switch (op) {
      case BinOp::Add: return "fadd";
      case BinOp::Sub: return "fsub";
      case BinOp::Mul: return "fmul";
      case BinOp::Div: return "fdiv";
      case BinOp::Rem: return "frem";
      default: return "?";
    }
  }
  switch (op) {
    case BinOp::Add: return "add";
    case BinOp::Sub: return "sub";
    case BinOp::Mul: return "mul";
    case BinOp::Div: return sign ? "sdiv" : "udiv";
    case BinOp::Rem: return sign ? "srem" : "urem";
    case BinOp::And: return "and";
    case BinOp::Or: return "or";
    case BinOp::Xor: return "xor";
    case BinOp::Shl: return "shl";
    case BinOp::Shr: return sign ? "ashr" : "lshr";
  }
  return "?";
}

std::string predicate(CmpOp op, Type type) {
  bool sign = isSigned(type);
  if (isFloat(type)) {
    switch (op) {
      case CmpOp::Eq: return "oeq";
      case CmpOp::Ne: return "une";
      case CmpOp::Lt: return "olt";
      case CmpOp::Le: return "ole";
      case CmpOp::Gt: return "ogt";
      case CmpOp::Ge: return "oge";
    }
  }
  switch (op) {
    case CmpOp::Eq: return "eq";
    case CmpOp::Ne: return "ne";
    case CmpOp::Lt: return sign ? "slt" : "ult";
    case CmpOp::Le: return sign ? "sle" : "ule";
    case CmpOp::Gt: return sign ? "sgt" : "ugt";
    case CmpOp::Ge: return sign ? "sge" : "uge";
  }
  return "?";
}

std::string slotType(const ir::Slot& slot) {
  if (slot.isScalar()) return llvmType(slot.type);
  return "[" + std::to_string(slot.length) + " x " + (slot.isBlob() ? "i8" : llvmType(slot.type)) + "]";
}

std::string slotReference(uint32_t id) {
  return isStaticId(id) ? "@g." + std::to_string(staticIndex(id)) : "%s" + std::to_string(id);
}

class FunctionEmitter {
 public:
  FunctionEmitter(const ir::Module& module, const ir::Function& fn, std::ostringstream& out, bool tuned)
      : module_(module), fn_(fn), out_(out), tuned_(tuned) {}

  const std::set<std::string>& declarations() const { return declarations_; }

  void run() {
    bool isMain = fn_.name == "main";
    out_ << "define " << (isMain ? "" : "internal ") << llvmType(fn_.ret) << " " << functionName(module_, fn_.name) << "(";
    for (size_t i = 0; i < fn_.params.size(); ++i) {
      if (i != 0) out_ << ", ";
      out_ << llvmType(fn_.params[i]) << " %r" << i;
    }
    out_ << ")" << (tuned_ ? " #0" : "") << " {\n";
    for (size_t b = 0; b < fn_.blocks.size(); ++b) {
      out_ << "bb" << b << ":\n";
      if (b == 0) {
        for (size_t s = 0; s < fn_.slots.size(); ++s) out_ << "  %s" << s << " = alloca " << slotType(fn_.slots[s]) << (fn_.slots[s].isBlob() ? ", align 8" : "") << "\n";
      }
      for (const Instr& in : fn_.blocks[b].instrs) emit(in);
    }
    out_ << "}\n\n";
  }

 private:
  const ir::Module& module_;
  const ir::Function& fn_;
  std::ostringstream& out_;
  bool tuned_;
  std::unordered_map<uint32_t, std::string> alias_;
  uint32_t labelCounter_ = 0;
  uint32_t tempCounter_ = 0;
  std::set<std::string> declarations_;

  std::string text(const Value& v) const {
    if (v.isConst) return constText(v);
    auto it = alias_.find(v.reg);
    return it != alias_.end() ? it->second : "%r" + std::to_string(v.reg);
  }

  std::string temp() { return "%t" + std::to_string(tempCounter_++); }

  void emit(const Instr& in) {
    switch (in.op) {
      case Opcode::Binary: emitBinary(in); break;
      case Opcode::Compare:
        out_ << "  %r" << *in.dst << " = " << (isFloat(in.type) ? "fcmp " : "icmp ") << predicate(in.cmp, in.type) << " " << llvmType(in.type) << " "
             << text(in.operands[0]) << ", " << text(in.operands[1]) << "\n";
        break;
      case Opcode::Cast: emitCast(in); break;
      case Opcode::Load:
        out_ << "  %r" << *in.dst << " = load " << llvmType(in.type) << ", ptr " << slotReference(in.slot) << "\n";
        break;
      case Opcode::Store:
        out_ << "  store " << llvmType(in.type) << " " << text(in.operands[0]) << ", ptr " << slotReference(in.slot) << "\n";
        break;
      case Opcode::LoadElem: {
        std::string pointer = elementPointer(in);
        out_ << "  %r" << *in.dst << " = load " << llvmType(in.type) << ", ptr " << pointer << "\n";
        break;
      }
      case Opcode::StoreElem: {
        std::string pointer = elementPointer(in);
        out_ << "  store " << llvmType(in.type) << " " << text(in.operands[1]) << ", ptr " << pointer << "\n";
        break;
      }
      case Opcode::ElemAddr: alias_[*in.dst] = elementPointer(in); break;
      case Opcode::PtrLoad: {
        std::string pointer = text(in.operands[0]);
        guardNull(pointer);
        out_ << "  %r" << *in.dst << " = load " << llvmType(in.type) << ", ptr " << pointer << ", align 1\n";
        break;
      }
      case Opcode::PtrStore: {
        std::string pointer = text(in.operands[0]);
        guardNull(pointer);
        out_ << "  store " << llvmType(in.type) << " " << text(in.operands[1]) << ", ptr " << pointer << ", align 1\n";
        break;
      }
      case Opcode::MemCopy: {
        std::string destination = text(in.operands[0]);
        std::string source = text(in.operands[1]);
        guardNull(destination);
        guardNull(source);
        declarations_.insert("declare void @llvm.memmove.p0.p0.i64(ptr, ptr, i64, i1)");
        out_ << "  call void @llvm.memmove.p0.p0.i64(ptr " << destination << ", ptr " << source << ", i64 " << in.offset << ", i1 false)\n";
        break;
      }
      case Opcode::StrAddr: alias_[*in.dst] = "@str." + std::to_string(in.stringIndex); break;
      case Opcode::OffAddr:
        out_ << "  %r" << *in.dst << " = getelementptr inbounds i8, ptr " << slotReference(in.slot) << ", i64 " << in.offset << "\n";
        break;
      case Opcode::PtrAdd: {
        std::string offset = wideIndex(in.operands[1]);
        out_ << "  %r" << *in.dst << " = getelementptr " << llvmType(in.type) << ", ptr " << text(in.operands[0]) << ", i64 " << offset << "\n";
        break;
      }
      case Opcode::Zero: out_ << "  store " << slotType(*module_.slotAt(fn_, in.slot)) << " zeroinitializer, ptr " << slotReference(in.slot) << "\n"; break;
      case Opcode::Call: emitCall(in); break;
      case Opcode::FuncAddr: alias_[*in.dst] = functionName(module_, in.callee); break;
      case Opcode::CallPtr: emitIndirectCall(in); break;
      case Opcode::Br: out_ << "  br label %bb" << in.target0 << "\n"; break;
      case Opcode::CondBr:
        out_ << "  br i1 " << text(in.operands[0]) << ", label %bb" << in.target0 << ", label %bb" << in.target1 << "\n";
        break;
      case Opcode::Ret:
        if (in.operands.empty()) {
          out_ << "  ret void\n";
        } else {
          out_ << "  ret " << llvmType(in.type) << " " << text(in.operands[0]) << "\n";
        }
        break;
    }
  }

  std::string wideIndex(const Value& index) {
    if (bitWidth(index.type) == 64) return text(index);
    std::string wide = temp();
    out_ << "  " << wide << " = " << (isSigned(index.type) ? "sext " : "zext ") << llvmType(index.type) << " " << text(index) << " to i64\n";
    return wide;
  }

  void emitGuard(const std::string& condition) {
    declarations_.insert("declare void @llvm.trap()");
    uint32_t id = labelCounter_++;
    out_ << "  br i1 " << condition << ", label %trap" << id << ", label %ok" << id << "\n";
    out_ << "trap" << id << ":\n  call void @llvm.trap()\n  unreachable\n";
    out_ << "ok" << id << ":\n";
  }

  void guardNull(const std::string& pointer) {
    std::string isNull = temp();
    out_ << "  " << isNull << " = icmp eq ptr " << pointer << ", null\n";
    emitGuard(isNull);
  }

  std::string elementPointer(const Instr& in) {
    const ir::Slot& slot = *module_.slotAt(fn_, in.slot);
    std::string index = wideIndex(in.operands[0]);
    std::string outOfRange = temp();
    out_ << "  " << outOfRange << " = icmp uge i64 " << index << ", " << (slot.isBlob() ? slot.length / in.offset : slot.length) << "\n";
    emitGuard(outOfRange);
    if (slot.isBlob()) {
      std::string scaled = temp();
      out_ << "  " << scaled << " = mul nuw i64 " << index << ", " << in.offset << "\n";
      index = scaled;
    }
    std::string pointer = temp();
    out_ << "  " << pointer << " = getelementptr inbounds " << slotType(slot) << ", ptr " << slotReference(in.slot) << ", i64 0, i64 " << index << "\n";
    return pointer;
  }

  void emitBinary(const Instr& in) {
    std::string type = llvmType(in.type);
    std::string a = text(in.operands[0]);
    std::string b = text(in.operands[1]);
    if ((in.bin == BinOp::Div || in.bin == BinOp::Rem) && !isFloat(in.type)) emitDivisionGuard(in, type, a, b);
    if (in.bin == BinOp::Shl || in.bin == BinOp::Shr) emitShiftGuard(in, type, b);
    out_ << "  %r" << *in.dst << " = " << binaryMnemonic(in.bin, in.type) << " " << type << " " << a << ", " << b << "\n";
  }

  void emitShiftGuard(const Instr& in, const std::string& type, const std::string& count) {
    std::string tooLarge = temp();
    out_ << "  " << tooLarge << " = icmp uge " << type << " " << count << ", " << bitWidth(in.type) << "\n";
    emitGuard(tooLarge);
  }

  void emitDivisionGuard(const Instr& in, const std::string& type, const std::string& a, const std::string& b) {
    declarations_.insert("declare void @llvm.trap()");
    uint32_t id = labelCounter_++;
    std::string bad = temp();
    std::string zero = temp();
    out_ << "  " << zero << " = icmp eq " << type << " " << b << ", 0\n";
    if (isSigned(in.type)) {
      std::string isMin = temp();
      std::string isMinusOne = temp();
      std::string overflow = temp();
      out_ << "  " << isMin << " = icmp eq " << type << " " << a << ", " << minSigned(in.type) << "\n";
      out_ << "  " << isMinusOne << " = icmp eq " << type << " " << b << ", -1\n";
      out_ << "  " << overflow << " = and i1 " << isMin << ", " << isMinusOne << "\n";
      out_ << "  " << bad << " = or i1 " << zero << ", " << overflow << "\n";
    } else {
      out_ << "  " << bad << " = or i1 " << zero << ", false\n";
    }
    out_ << "  br i1 " << bad << ", label %trap" << id << ", label %ok" << id << "\n";
    out_ << "trap" << id << ":\n  call void @llvm.trap()\n  unreachable\n";
    out_ << "ok" << id << ":\n";
  }

  void emitFloatCast(const Instr& in) {
    const Value& operand = in.operands[0];
    std::string from = llvmType(in.fromType);
    std::string to = llvmType(in.type);
    if (in.fromType == in.type) {
      alias_[*in.dst] = text(operand);
    } else if (isFloat(in.fromType) && isFloat(in.type)) {
      out_ << "  %r" << *in.dst << " = " << (in.type == Type::F64 ? "fpext " : "fptrunc ") << from << " " << text(operand) << " to " << to << "\n";
    } else if (isFloat(in.type)) {
      out_ << "  %r" << *in.dst << " = " << (isSigned(in.fromType) ? "sitofp " : "uitofp ") << from << " " << text(operand) << " to " << to << "\n";
    } else {
      std::string name = std::string("llvm.") + (isSigned(in.type) ? "fptosi" : "fptoui") + ".sat." + to + "." + from;
      declarations_.insert("declare " + to + " @" + name + "(" + from + ")");
      out_ << "  %r" << *in.dst << " = call " << to << " @" << name << "(" << from << " " << text(operand) << ")\n";
    }
  }

  void emitPointerCast(const Instr& in) {
    const Value& operand = in.operands[0];
    if (in.fromType == in.type) {
      alias_[*in.dst] = text(operand);
    } else if (in.type == Type::Ptr) {
      out_ << "  %r" << *in.dst << " = inttoptr i64 " << text(operand) << " to ptr\n";
    } else {
      out_ << "  %r" << *in.dst << " = ptrtoint ptr " << text(operand) << " to i64\n";
    }
  }

  void emitCast(const Instr& in) {
    if (in.fromType == Type::Ptr || in.type == Type::Ptr) {
      emitPointerCast(in);
      return;
    }
    if (isFloat(in.fromType) || isFloat(in.type)) {
      emitFloatCast(in);
      return;
    }
    unsigned from = bitWidth(in.fromType);
    unsigned to = bitWidth(in.type);
    const Value& operand = in.operands[0];
    if (from == to) {
      alias_[*in.dst] = text(operand);
      return;
    }
    const char* op = to < from ? "trunc" : (isSigned(in.fromType) ? "sext" : "zext");
    out_ << "  %r" << *in.dst << " = " << op << " " << llvmType(in.fromType) << " " << text(operand) << " to "
         << llvmType(in.type) << "\n";
  }

  void emitIndirectCall(const Instr& in) {
    std::string target = text(in.operands[0]);
    guardNull(target);
    out_ << "  ";
    if (in.dst) out_ << "%r" << *in.dst << " = ";
    out_ << "call " << abiReturn(in.type) << " " << target << "(";
    for (size_t i = 1; i < in.operands.size(); ++i) {
      if (i != 1) out_ << ", ";
      out_ << abiParameter(in.operands[i].type) << " " << text(in.operands[i]);
    }
    out_ << ")\n";
  }

  void emitCall(const Instr& in) {
    out_ << "  ";
    if (in.dst) out_ << "%r" << *in.dst << " = ";
    bool external = module_.find(in.callee)->isExtern();
    out_ << "call " << (external ? abiReturn(in.type) : llvmType(in.type)) << " " << functionName(module_, in.callee) << "(";
    for (size_t i = 0; i < in.operands.size(); ++i) {
      if (i != 0) out_ << ", ";
      out_ << (external ? abiParameter(in.operands[i].type) : llvmType(in.operands[i].type)) << " " << text(in.operands[i]);
    }
    out_ << ")\n";
  }
};

}

std::string emitLLVM(const ir::Module& module, const std::string& sourceName, const TargetConfig& config) {
  bool tuned = !config.cpu.empty() || !config.features.empty();
  std::ostringstream body;
  std::set<std::string> declarations;
  for (const ir::Function& fn : module.functions) {
    if (fn.isExtern()) {
      declarations.insert(externDeclaration(fn));
      continue;
    }
    FunctionEmitter emitter(module, fn, body, tuned);
    emitter.run();
    declarations.insert(emitter.declarations().begin(), emitter.declarations().end());
  }
  std::ostringstream out;
  out << "source_filename = \"" << llvmString(sourceName) << "\"\n";
  out << "target triple = \"" << config.target.llvmTriple << "\"\n\n";
  for (size_t i = 0; i < module.strings.size(); ++i) {
    out << "@str." << i << " = private unnamed_addr constant [" << module.strings[i].size() + 1 << " x i8] c\"" << llvmString(module.strings[i]) << "\\00\"\n";
  }
  if (!module.strings.empty()) out << "\n";
  for (size_t i = 0; i < module.statics.size(); ++i) {
    out << "@g." << i << " = internal global " << slotType(module.statics[i]) << " zeroinitializer" << (module.statics[i].isBlob() ? ", align 8" : "") << "\n";
  }
  if (!module.statics.empty()) out << "\n";
  out << body.str();
  for (const std::string& declaration : declarations) out << declaration << "\n";
  if (tuned) {
    out << "\nattributes #0 = {";
    if (!config.cpu.empty()) out << " \"target-cpu\"=\"" << config.cpu << "\"";
    if (!config.features.empty()) out << " \"target-features\"=\"" << featureString(config.features) << "\"";
    out << " }\n";
  }
  return out.str();
}

}
