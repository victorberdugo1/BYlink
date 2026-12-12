#include "ir/ir.h"

#include <cmath>
#include <cstdio>
#include <sstream>

#include "common/version.h"

namespace bylink::ir {

namespace {

const char* binName(BinOp op) {
  switch (op) {
    case BinOp::Add: return "add";
    case BinOp::Sub: return "sub";
    case BinOp::Mul: return "mul";
    case BinOp::Div: return "div";
    case BinOp::Rem: return "rem";
    case BinOp::And: return "and";
    case BinOp::Or: return "or";
    case BinOp::Xor: return "xor";
    case BinOp::Shl: return "shl";
    case BinOp::Shr: return "shr";
  }
  return "?";
}

const char* cmpName(CmpOp op) {
  switch (op) {
    case CmpOp::Eq: return "eq";
    case CmpOp::Ne: return "ne";
    case CmpOp::Lt: return "lt";
    case CmpOp::Le: return "le";
    case CmpOp::Gt: return "gt";
    case CmpOp::Ge: return "ge";
  }
  return "?";
}

std::string floatText(const Value& v) {
  double value = floatValue(v.type, v.bits);
  if (std::isnan(value)) return "nan";
  if (std::isinf(value)) return value < 0 ? "-inf" : "inf";
  char buffer[40];
  std::snprintf(buffer, sizeof(buffer), v.type == Type::F32 ? "%.9g" : "%.17g", value);
  return buffer;
}

std::string valueText(const Value& v) {
  if (!v.isConst) return "%" + std::to_string(v.reg);
  if (v.type == Type::Bool) return v.bits != 0 ? "true" : "false";
  if (isFloat(v.type)) return floatText(v);
  if (v.type == Type::Ptr) return "null";
  if (isSigned(v.type)) return std::to_string(signedValue(v.type, v.bits));
  return std::to_string(v.bits);
}

std::string operandList(const Instr& in) {
  std::string out;
  for (size_t i = 0; i < in.operands.size(); ++i) {
    if (i != 0) out += ", ";
    out += valueText(in.operands[i]);
  }
  return out;
}

std::string stringText(const std::string& text) {
  static const char* hex = "0123456789ABCDEF";
  std::string out = "\"";
  for (unsigned char c : text) {
    if (c < 0x20 || c > 0x7E || c == '"' || c == '\\') {
      out += "\\x";
      out += hex[c >> 4];
      out += hex[c & 15];
    } else {
      out += static_cast<char>(c);
    }
  }
  return out + "\"";
}

std::string instrText(const Instr& in) {
  std::ostringstream out;
  if (in.dst) out << "%" << *in.dst << " = ";
  switch (in.op) {
    case Opcode::Binary: out << binName(in.bin) << " " << typeName(in.type) << " " << operandList(in); break;
    case Opcode::Compare: out << "cmp " << cmpName(in.cmp) << " " << typeName(in.type) << " " << operandList(in); break;
    case Opcode::Cast: out << "cast " << typeName(in.fromType) << " " << operandList(in) << " to " << typeName(in.type); break;
    case Opcode::Load: out << "load " << typeName(in.type) << " " << slotName(in.slot); break;
    case Opcode::Store: out << "store " << typeName(in.type) << " " << operandList(in) << ", " << slotName(in.slot); break;
    case Opcode::LoadElem: out << "loadelem " << typeName(in.type) << " " << slotName(in.slot) << "[" << valueText(in.operands[0]) << "]"; break;
    case Opcode::StoreElem:
      out << "storeelem " << typeName(in.type) << " " << slotName(in.slot) << "[" << valueText(in.operands[0]) << "], " << valueText(in.operands[1]);
      break;
    case Opcode::Zero: out << "zero " << slotName(in.slot); break;
    case Opcode::ElemAddr:
      out << "elemaddr " << typeName(in.type) << " " << slotName(in.slot) << "[" << valueText(in.operands[0]) << "]";
      if (in.offset > 0) out << " stride " << in.offset;
      break;
    case Opcode::PtrLoad: out << "ptrload " << typeName(in.type) << " " << operandList(in); break;
    case Opcode::PtrStore: out << "ptrstore " << typeName(in.type) << " " << operandList(in); break;
    case Opcode::StrAddr: out << "straddr #" << in.stringIndex; break;
    case Opcode::OffAddr: out << "offaddr " << slotName(in.slot) << "+" << in.offset; break;
    case Opcode::PtrAdd: out << "ptradd " << typeName(in.type) << " " << operandList(in); break;
    case Opcode::MemCopy: out << "memcopy " << in.offset << " " << operandList(in); break;
    case Opcode::FuncAddr: out << "funcaddr @" << in.callee; break;
    case Opcode::CallPtr: {
      out << "callptr " << typeName(in.type) << " " << valueText(in.operands[0]) << "(";
      for (size_t i = 1; i < in.operands.size(); ++i) {
        if (i != 1) out << ", ";
        out << typeName(in.operands[i].type) << " " << valueText(in.operands[i]);
      }
      out << ")";
      break;
    }
    case Opcode::Call: {
      out << "call " << typeName(in.type) << " @" << in.callee << "(";
      for (size_t i = 0; i < in.operands.size(); ++i) {
        if (i != 0) out << ", ";
        out << typeName(in.operands[i].type) << " " << valueText(in.operands[i]);
      }
      out << ")";
      break;
    }
    case Opcode::Br: out << "br bb" << in.target0; break;
    case Opcode::CondBr: out << "condbr " << operandList(in) << ", bb" << in.target0 << ", bb" << in.target1; break;
    case Opcode::Ret:
      out << "ret " << typeName(in.type);
      if (!in.operands.empty()) out << " " << operandList(in);
      break;
  }
  return out.str();
}

}

const Slot* Module::slotAt(const Function& function, uint32_t id) const {
  if (isStaticId(id)) return staticIndex(id) < statics.size() ? &statics[staticIndex(id)] : nullptr;
  return id < function.slots.size() ? &function.slots[id] : nullptr;
}

std::string slotName(uint32_t id) { return isStaticId(id) ? "$g" + std::to_string(staticIndex(id)) : "$" + std::to_string(id); }

const Function* Module::find(const std::string& functionName) const {
  for (const Function& f : functions) {
    if (f.name == functionName) return &f;
  }
  return nullptr;
}

bool isTerminator(Opcode op) { return op == Opcode::Br || op == Opcode::CondBr || op == Opcode::Ret; }

std::string print(const Module& module) {
  std::ostringstream out;
  out << "byir " << kIRVersion << "\nmodule " << module.name << "\n";
  for (size_t i = 0; i < module.strings.size(); ++i) out << "string #" << i << " " << stringText(module.strings[i]) << "\n";
  for (size_t i = 0; i < module.statics.size(); ++i) {
    out << "static $g" << i << ": " << typeName(module.statics[i].type);
    if (!module.statics[i].isScalar()) out << "[" << module.statics[i].length << "]";
    out << "\n";
  }
  for (const Function& f : module.functions) {
    out << (f.isExtern() ? "\nextern @" : "\nfunc @") << f.name << "(";
    for (size_t i = 0; i < f.params.size(); ++i) {
      if (i != 0) out << ", ";
      out << typeName(f.params[i]) << " %" << i;
    }
    out << ") -> " << typeName(f.ret);
    if (f.isExtern()) {
      out << "\n";
      continue;
    }
    out << " {\n";
    for (size_t i = 0; i < f.slots.size(); ++i) {
      out << "  slot $" << i << ": " << typeName(f.slots[i].type);
      if (!f.slots[i].isScalar()) out << "[" << f.slots[i].length << "]";
      out << "\n";
    }
    for (size_t b = 0; b < f.blocks.size(); ++b) {
      out << "bb" << b << ":\n";
      for (const Instr& in : f.blocks[b].instrs) out << "  " << instrText(in) << "\n";
    }
    out << "}\n";
  }
  return out.str();
}

}
