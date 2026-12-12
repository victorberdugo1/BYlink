#include <cmath>

#include "harness.h"
#include "types/types.h"

using namespace bylink;

TEST(types_wrapping_arithmetic) {
  CHECK_EQ(*evalBinary(BinOp::Add, Type::U8, 255, 1), 0u);
  CHECK_EQ(*evalBinary(BinOp::Sub, Type::U8, 0, 1), 255u);
  CHECK_EQ(signedValue(Type::I8, *evalBinary(BinOp::Add, Type::I8, 127, 1)), -128);
  CHECK_EQ(*evalBinary(BinOp::Mul, Type::U32, 0x10000, 0x10000), 0u);
}

TEST(types_division_traps) {
  CHECK(!evalBinary(BinOp::Div, Type::I32, 1, 0));
  CHECK(!evalBinary(BinOp::Rem, Type::U32, 1, 0));
  CHECK(!evalBinary(BinOp::Div, Type::I8, truncate(Type::I8, static_cast<uint64_t>(-128)), truncate(Type::I8, static_cast<uint64_t>(-1))));
  CHECK_EQ(signedValue(Type::I32, *evalBinary(BinOp::Div, Type::I32, truncate(Type::I32, static_cast<uint64_t>(-7)), 2)), -3);
  CHECK_EQ(signedValue(Type::I32, *evalBinary(BinOp::Rem, Type::I32, truncate(Type::I32, static_cast<uint64_t>(-7)), 2)), -1);
}

TEST(types_literal_ranges) {
  CHECK(literalFits(Type::I8, true, 128));
  CHECK(!literalFits(Type::I8, false, 128));
  CHECK(literalFits(Type::U8, false, 255));
  CHECK(!literalFits(Type::U8, true, 1));
  CHECK(literalFits(Type::I64, true, uint64_t{1} << 63));
  CHECK(!literalFits(Type::Bool, false, 1));
}

TEST(types_casts) {
  CHECK_EQ(evalCast(Type::I32, Type::U8, 300), 44u);
  CHECK_EQ(evalCast(Type::I32, Type::U8, truncate(Type::I32, static_cast<uint64_t>(-1))), 255u);
  CHECK_EQ(signedValue(Type::I64, evalCast(Type::I8, Type::I64, 0xFF)), -1);
  CHECK_EQ(evalCast(Type::U8, Type::I64, 0xFF), 255u);
  CHECK_EQ(evalCast(Type::Bool, Type::I32, 1), 1u);
}

TEST(types_comparison_signedness) {
  CHECK(evalCompare(CmpOp::Lt, Type::I8, 0xFF, 1));
  CHECK(!evalCompare(CmpOp::Lt, Type::U8, 0xFF, 1));
}

TEST(types_float_arithmetic_and_compare) {
  uint64_t one = floatBits(Type::F64, 1.0);
  uint64_t three = floatBits(Type::F64, 3.0);
  CHECK_EQ(floatValue(Type::F64, *evalBinary(BinOp::Div, Type::F64, one, three)), 1.0 / 3.0);
  CHECK_EQ(floatValue(Type::F32, *evalBinary(BinOp::Add, Type::F32, floatBits(Type::F32, 0.1), floatBits(Type::F32, 0.2))), 0.1f + 0.2f);
  CHECK_EQ(floatValue(Type::F64, *evalBinary(BinOp::Rem, Type::F64, floatBits(Type::F64, 7.5), floatBits(Type::F64, 2.0))), 1.5);
  CHECK(!evalBinary(BinOp::Div, Type::F64, floatBits(Type::F64, 0.0), floatBits(Type::F64, 0.0)));
  CHECK(evalBinary(BinOp::Div, Type::F64, one, floatBits(Type::F64, 0.0)).has_value());
  uint64_t nan = floatBits(Type::F64, std::nan(""));
  CHECK(!evalCompare(CmpOp::Eq, Type::F64, nan, nan));
  CHECK(evalCompare(CmpOp::Ne, Type::F64, nan, nan));
  CHECK(!evalCompare(CmpOp::Lt, Type::F64, nan, one));
  CHECK(evalCompare(CmpOp::Lt, Type::F64, one, three));
}

TEST(types_float_casts) {
  CHECK_EQ(floatValue(Type::F64, evalCast(Type::I32, Type::F64, truncate(Type::I32, static_cast<uint64_t>(-3)))), -3.0);
  CHECK_EQ(floatValue(Type::F32, evalCast(Type::F64, Type::F32, floatBits(Type::F64, 0.1))), 0.1f);
  CHECK_EQ(evalCast(Type::F64, Type::U8, floatBits(Type::F64, 300.0)), 255u);
  CHECK_EQ(evalCast(Type::F64, Type::U8, floatBits(Type::F64, -5.0)), 0u);
  CHECK_EQ(evalCast(Type::F64, Type::I32, floatBits(Type::F64, std::nan(""))), 0u);
  CHECK_EQ(signedValue(Type::I8, evalCast(Type::F64, Type::I8, floatBits(Type::F64, -1000.0))), -128);
  CHECK_EQ(signedValue(Type::I32, evalCast(Type::F64, Type::I32, floatBits(Type::F64, -2.9))), -2);
}

TEST(types_float_literals) {
  CHECK_EQ(scanDecimalNumber("1.5e3f32").length, 5u);
  CHECK(scanDecimalNumber("1.5").isFloat);
  CHECK(!scanDecimalNumber("1.x").isFloat);
  CHECK_EQ(scanDecimalNumber("1.x").length, 1u);
  CHECK_EQ(scanDecimalNumber("2e").length, 1u);
  CHECK_EQ(floatValue(Type::F64, *floatLiteralBits(Type::F64, true, "2.5")), -2.5);
  CHECK(!floatLiteralBits(Type::F32, false, "1e39"));
}

TEST(types_shifts) {
  CHECK_EQ(*evalBinary(BinOp::Shl, Type::U8, 0x81, 1), 0x02u);
  CHECK_EQ(*evalBinary(BinOp::Shr, Type::U8, 0x81, 1), 0x40u);
  CHECK_EQ(signedValue(Type::I8, *evalBinary(BinOp::Shr, Type::I8, truncate(Type::I8, static_cast<uint64_t>(-128)), 3)), -16);
  CHECK_EQ(signedValue(Type::I32, *evalBinary(BinOp::Shl, Type::I32, 1, 31)), static_cast<int64_t>(INT32_MIN));
  CHECK_EQ(*evalBinary(BinOp::Shl, Type::U64, 1, 63), 0x8000000000000000ull);
  CHECK(!evalBinary(BinOp::Shl, Type::U8, 1, 8));
  CHECK(!evalBinary(BinOp::Shr, Type::I64, 1, 64));
  CHECK(!evalBinary(BinOp::Shl, Type::I32, 1, truncate(Type::I32, static_cast<uint64_t>(-1))));
}
