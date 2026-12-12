#include "types/types.h"

#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <type_traits>

namespace bylink {

namespace {

struct TypeInfo {
  Type type;
  const char* name;
  unsigned width;
  bool isSigned;
  bool isInteger;
  bool isFloat;
};

constexpr std::array<TypeInfo, 13> kTypes{{
    {Type::I8, "i8", 8, true, true, false},
    {Type::I16, "i16", 16, true, true, false},
    {Type::I32, "i32", 32, true, true, false},
    {Type::I64, "i64", 64, true, true, false},
    {Type::U8, "u8", 8, false, true, false},
    {Type::U16, "u16", 16, false, true, false},
    {Type::U32, "u32", 32, false, true, false},
    {Type::U64, "u64", 64, false, true, false},
    {Type::F32, "f32", 32, false, false, true},
    {Type::F64, "f64", 64, false, false, true},
    {Type::Ptr, "ptr", 64, false, false, false},
    {Type::Bool, "bool", 1, false, false, false},
    {Type::Void, "void", 0, false, false, false},
}};

const TypeInfo& info(Type type) {
  for (const TypeInfo& entry : kTypes) {
    if (entry.type == type) return entry;
  }
  return kTypes.back();
}

uint64_t mask(Type type) {
  unsigned width = bitWidth(type);
  return width >= 64 ? ~uint64_t{0} : (uint64_t{1} << width) - 1;
}

template <typename Float>
Float decodeFloat(uint64_t bits) {
  using Raw = std::conditional_t<sizeof(Float) == 4, uint32_t, uint64_t>;
  Raw raw = static_cast<Raw>(bits);
  Float value;
  std::memcpy(&value, &raw, sizeof(value));
  return value;
}

template <typename Float>
uint64_t encodeFloat(Float value) {
  using Raw = std::conditional_t<sizeof(Float) == 4, uint32_t, uint64_t>;
  Raw raw;
  std::memcpy(&raw, &value, sizeof(raw));
  return raw;
}

template <typename Float>
std::optional<uint64_t> floatBinary(BinOp op, uint64_t a, uint64_t b) {
  Float x = decodeFloat<Float>(a);
  Float y = decodeFloat<Float>(b);
  Float result;
  switch (op) {
    case BinOp::Add: result = x + y; break;
    case BinOp::Sub: result = x - y; break;
    case BinOp::Mul: result = x * y; break;
    case BinOp::Div: result = x / y; break;
    case BinOp::Rem: result = std::fmod(x, y); break;
    default: return std::nullopt;
  }
  if (std::isnan(result)) return std::nullopt;
  return encodeFloat(result);
}

bool floatCompare(CmpOp op, double x, double y) {
  switch (op) {
    case CmpOp::Eq: return x == y;
    case CmpOp::Ne: return x != y;
    case CmpOp::Lt: return x < y;
    case CmpOp::Le: return x <= y;
    case CmpOp::Gt: return x > y;
    case CmpOp::Ge: return x >= y;
  }
  return false;
}

uint64_t saturatingToInteger(Type to, double value) {
  if (std::isnan(value)) return 0;
  unsigned width = bitWidth(to);
  if (isSigned(to)) {
    double limit = std::ldexp(1.0, static_cast<int>(width) - 1);
    if (value <= -limit) return truncate(to, static_cast<uint64_t>(minSigned(to)));
    if (value >= limit) return mask(to) >> 1;
    return truncate(to, static_cast<uint64_t>(static_cast<int64_t>(value)));
  }
  if (value <= 0) return 0;
  if (value >= std::ldexp(1.0, static_cast<int>(width))) return mask(to);
  return static_cast<uint64_t>(value);
}

uint64_t integerToFloat(Type from, Type to, uint64_t bits) {
  bool sign = isSigned(from);
  uint64_t raw = truncate(from, bits);
  if (to == Type::F32) {
    return encodeFloat(sign ? static_cast<float>(signedValue(from, raw)) : static_cast<float>(raw));
  }
  return encodeFloat(sign ? static_cast<double>(signedValue(from, raw)) : static_cast<double>(raw));
}

}

bool isInteger(Type type) { return info(type).isInteger; }
bool isFloat(Type type) { return info(type).isFloat; }
bool isSigned(Type type) { return info(type).isSigned; }
unsigned bitWidth(Type type) { return info(type).width; }
const char* typeName(Type type) { return info(type).name; }

std::optional<Type> typeFromName(std::string_view name) {
  for (const TypeInfo& entry : kTypes) {
    if (name == entry.name) return entry.type;
  }
  return std::nullopt;
}

uint32_t byteSize(Type type) {
  if (type == Type::Bool) return 1;
  if (type == Type::Ptr) return 8;
  return bitWidth(type) / 8;
}

uint64_t truncate(Type type, uint64_t bits) { return bits & mask(type); }

int64_t signedValue(Type type, uint64_t bits) {
  unsigned width = bitWidth(type);
  uint64_t value = truncate(type, bits);
  if (width < 64 && ((value >> (width - 1)) & 1) != 0) value |= ~mask(type);
  return static_cast<int64_t>(value);
}

int64_t minSigned(Type type) {
  unsigned width = bitWidth(type);
  if (width == 64) return std::numeric_limits<int64_t>::min();
  return -(int64_t{1} << (width - 1));
}

bool literalFits(Type type, bool negative, uint64_t magnitude) {
  if (!isInteger(type)) return false;
  unsigned width = bitWidth(type);
  if (isSigned(type)) {
    uint64_t limit = uint64_t{1} << (width - 1);
    return negative ? magnitude <= limit : magnitude < limit;
  }
  if (negative) return magnitude == 0;
  return magnitude <= mask(type);
}

uint64_t literalBits(Type type, bool negative, uint64_t magnitude) {
  return truncate(type, negative ? uint64_t{0} - magnitude : magnitude);
}

NumberSpan scanDecimalNumber(std::string_view text) {
  auto isDigit = [&](size_t i) { return i < text.size() && text[i] >= '0' && text[i] <= '9'; };
  NumberSpan span;
  size_t i = 0;
  while (isDigit(i)) ++i;
  span.length = i;
  if (i == 0) return span;
  if (i < text.size() && text[i] == '.' && isDigit(i + 1)) {
    ++i;
    while (isDigit(i)) ++i;
    span.length = i;
    span.isFloat = true;
  }
  if (i < text.size() && (text[i] == 'e' || text[i] == 'E')) {
    size_t j = i + 1;
    if (j < text.size() && (text[j] == '+' || text[j] == '-')) ++j;
    if (isDigit(j)) {
      while (isDigit(j)) ++j;
      span.length = j;
      span.isFloat = true;
    }
  }
  return span;
}

std::optional<uint64_t> floatLiteralBits(Type type, bool negative, const std::string& text) {
  if (!isFloat(type)) return std::nullopt;
  double value = type == Type::F32 ? static_cast<double>(std::strtof(text.c_str(), nullptr)) : std::strtod(text.c_str(), nullptr);
  if (std::isinf(value)) return std::nullopt;
  return floatBits(type, negative ? -value : value);
}

double floatValue(Type type, uint64_t bits) {
  return type == Type::F32 ? static_cast<double>(decodeFloat<float>(bits)) : decodeFloat<double>(bits);
}

uint64_t floatBits(Type type, double value) {
  return type == Type::F32 ? encodeFloat(static_cast<float>(value)) : encodeFloat(value);
}

std::optional<uint64_t> evalBinary(BinOp op, Type type, uint64_t a, uint64_t b) {
  a = truncate(type, a);
  b = truncate(type, b);
  if (isFloat(type)) return type == Type::F32 ? floatBinary<float>(op, a, b) : floatBinary<double>(op, a, b);
  switch (op) {
    case BinOp::Add: return truncate(type, a + b);
    case BinOp::Sub: return truncate(type, a - b);
    case BinOp::Mul: return truncate(type, a * b);
    case BinOp::And: return a & b;
    case BinOp::Or: return a | b;
    case BinOp::Xor: return a ^ b;
    case BinOp::Shl: return b >= bitWidth(type) ? std::nullopt : std::optional<uint64_t>(truncate(type, a << b));
    case BinOp::Shr:
      if (b >= bitWidth(type)) return std::nullopt;
      if (!isSigned(type)) return a >> b;
      return truncate(type, static_cast<uint64_t>(signedValue(type, a) >> b));
    case BinOp::Div:
    case BinOp::Rem: {
      if (b == 0) return std::nullopt;
      if (!isSigned(type)) return op == BinOp::Div ? a / b : a % b;
      int64_t x = signedValue(type, a);
      int64_t y = signedValue(type, b);
      if (y == -1 && x == minSigned(type)) return std::nullopt;
      return truncate(type, static_cast<uint64_t>(op == BinOp::Div ? x / y : x % y));
    }
  }
  return std::nullopt;
}

bool evalCompare(CmpOp op, Type type, uint64_t a, uint64_t b) {
  if (isFloat(type)) return floatCompare(op, floatValue(type, a), floatValue(type, b));
  if (isSigned(type)) {
    int64_t x = signedValue(type, a);
    int64_t y = signedValue(type, b);
    switch (op) {
      case CmpOp::Eq: return x == y;
      case CmpOp::Ne: return x != y;
      case CmpOp::Lt: return x < y;
      case CmpOp::Le: return x <= y;
      case CmpOp::Gt: return x > y;
      case CmpOp::Ge: return x >= y;
    }
  }
  uint64_t x = truncate(type, a);
  uint64_t y = truncate(type, b);
  switch (op) {
    case CmpOp::Eq: return x == y;
    case CmpOp::Ne: return x != y;
    case CmpOp::Lt: return x < y;
    case CmpOp::Le: return x <= y;
    case CmpOp::Gt: return x > y;
    case CmpOp::Ge: return x >= y;
  }
  return false;
}

uint64_t evalCast(Type from, Type to, uint64_t bits) {
  if (isFloat(from) && isFloat(to)) return floatBits(to, floatValue(from, bits));
  if (isFloat(from)) return saturatingToInteger(to, floatValue(from, bits));
  if (isFloat(to)) return integerToFloat(from, to, bits);
  uint64_t extended = isSigned(from) ? static_cast<uint64_t>(signedValue(from, bits)) : truncate(from, bits);
  return truncate(to, extended);
}

}
