#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace bylink {

inline constexpr uint32_t kMaxArrayLength = 65536;
inline constexpr uint32_t kMaxBlobBytes = 65536;
inline constexpr size_t kMaxStructFields = 256;
inline constexpr size_t kMaxStringBytes = 65536;
inline constexpr size_t kMaxStringCount = 65536;
inline constexpr size_t kMaxIndirectArguments = 255;
inline constexpr size_t kMaxStatics = 65536;
inline constexpr uint32_t kStaticFlag = 1u << 30;

inline constexpr bool isStaticId(uint32_t id) { return (id & kStaticFlag) != 0; }
inline constexpr uint32_t staticIndex(uint32_t id) { return id & ~kStaticFlag; }

enum class Type { I8, I16, I32, I64, U8, U16, U32, U64, F32, F64, Ptr, Bool, Void };
enum class BinOp { Add, Sub, Mul, Div, Rem, And, Or, Xor, Shl, Shr };
enum class CmpOp { Eq, Ne, Lt, Le, Gt, Ge };

bool isInteger(Type type);
bool isFloat(Type type);
bool isSigned(Type type);
unsigned bitWidth(Type type);
uint32_t byteSize(Type type);
const char* typeName(Type type);
std::optional<Type> typeFromName(std::string_view name);

uint64_t truncate(Type type, uint64_t bits);
int64_t signedValue(Type type, uint64_t bits);
int64_t minSigned(Type type);

bool literalFits(Type type, bool negative, uint64_t magnitude);
uint64_t literalBits(Type type, bool negative, uint64_t magnitude);

struct NumberSpan {
  size_t length = 0;
  bool isFloat = false;
};

NumberSpan scanDecimalNumber(std::string_view text);
std::optional<uint64_t> floatLiteralBits(Type type, bool negative, const std::string& text);
double floatValue(Type type, uint64_t bits);
uint64_t floatBits(Type type, double value);

std::optional<uint64_t> evalBinary(BinOp op, Type type, uint64_t a, uint64_t b);
bool evalCompare(CmpOp op, Type type, uint64_t a, uint64_t b);
uint64_t evalCast(Type from, Type to, uint64_t bits);

}
