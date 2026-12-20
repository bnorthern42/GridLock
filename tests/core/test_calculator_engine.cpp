/**
 * @file test_calculator_engine.cpp
 * @brief Dedicated unit tests for ProgrammerCalculatorDialog's CalculatorEngine.
 *
 * Covers 64-bit signed/unsigned overflow and wraparound, bit-width masking (8/16/32/64-bit),
 * bitwise operators and shifts (including shift >= width), base conversions/formatting,
 * IEEE-754/ASCII readouts, and division/modulo-by-zero and parse error paths.
 */

#include <cmath>
#include <cstdint>
#include <limits>

#include <QtTest/QtTest>

#include "ui/dialogs/calculator/CalculatorEngine.hpp"

using namespace gridlock::ui::calc_engine;

class TestCalculatorEngine : public QObject {
  Q_OBJECT

 private slots:
  void test64BitSignedAndUnsignedOverflowWraparound() {
    EvalResult res;
    QString err;

    // Unsigned 64-bit wraparound: UINT64_MAX + 1 == 0, 0 - 1 == UINT64_MAX, multiply wrap.
    QVERIFY(evaluate(QStringLiteral("0xFFFFFFFFFFFFFFFF + 1"), 0, 64, false, 0.0, false, &res, &err));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0ULL));
    QVERIFY(!res.isFloat);

    QVERIFY(evaluate(QStringLiteral("0 - 1"), 0, 64, false, 0.0, false, &res, &err));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0xFFFFFFFFFFFFFFFFULL));

    QVERIFY(evaluate(QStringLiteral("0xFFFFFFFFFFFFFFFF * 2"), 0, 64, false, 0.0, false, &res, &err));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0xFFFFFFFFFFFFFFFEULL));

    QVERIFY(evaluate(QStringLiteral("0x8000000000000000 * 2"), 0, 64, false, 0.0, false, &res, &err));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0ULL));

    // Signed 64-bit overflow wraparound: INT64_MAX + 1 -> INT64_MIN bit pattern, INT64_MIN - 1 -> INT64_MAX.
    QVERIFY(evaluate(QStringLiteral("0x7FFFFFFFFFFFFFFF + 1"), 0, 64, true, 0.0, false, &res, &err));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0x8000000000000000ULL));
    QCOMPARE(signExtend(res.intValue, 64), std::numeric_limits<int64_t>::min());

    QVERIFY(evaluate(QStringLiteral("0x8000000000000000 - 1"), 0, 64, true, 0.0, false, &res, &err));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0x7FFFFFFFFFFFFFFFULL));
    QCOMPARE(signExtend(res.intValue, 64), std::numeric_limits<int64_t>::max());

    // Unary negation and division/modulo of INT64_MIN by -1 must wrap cleanly without UB/SIGFPE.
    QVERIFY(evaluate(QStringLiteral("-0x8000000000000000"), 0, 64, true, 0.0, false, &res, &err));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0x8000000000000000ULL));

    QVERIFY(evaluate(QStringLiteral("0x8000000000000000 / -1"), 0, 64, true, 0.0, false, &res, &err));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0x8000000000000000ULL));

    QVERIFY(evaluate(QStringLiteral("0x8000000000000000 % -1"), 0, 64, true, 0.0, false, &res, &err));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0ULL));

    // Signed vs unsigned division and modulo semantics on high-bit operands.
    QVERIFY(evaluate(QStringLiteral("-7 / 2"), 0, 64, true, 0.0, false, &res, &err));
    QCOMPARE(signExtend(res.intValue, 64), static_cast<int64_t>(-3));

    QVERIFY(evaluate(QStringLiteral("-7 % 2"), 0, 64, true, 0.0, false, &res, &err));
    QCOMPARE(signExtend(res.intValue, 64), static_cast<int64_t>(-1));

    QVERIFY(evaluate(QStringLiteral("0xFFFFFFFFFFFFFFFF / 2"), 0, 64, false, 0.0, false, &res, &err));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0x7FFFFFFFFFFFFFFFULL));

    QVERIFY(evaluate(QStringLiteral("0xFFFFFFFFFFFFFFFF % 10"), 0, 64, false, 0.0, false, &res, &err));
    QCOMPARE(res.intValue, static_cast<uint64_t>(5ULL));
  }

  void testBitWidthMaskingAndSignExtension() {
    QCOMPARE(widthMask(8), static_cast<uint64_t>(0xFFULL));
    QCOMPARE(widthMask(16), static_cast<uint64_t>(0xFFFFULL));
    QCOMPARE(widthMask(32), static_cast<uint64_t>(0xFFFFFFFFULL));
    QCOMPARE(widthMask(64), static_cast<uint64_t>(0xFFFFFFFFFFFFFFFFULL));

    QCOMPARE(signExtend(0x80ULL, 8), static_cast<int64_t>(-128));
    QCOMPARE(signExtend(0x1FFULL, 8), static_cast<int64_t>(-1));
    QCOMPARE(signExtend(0x7FULL, 8), static_cast<int64_t>(127));
    QCOMPARE(signExtend(0x8000ULL, 16), static_cast<int64_t>(-32768));
    QCOMPARE(signExtend(0x7FFFULL, 16), static_cast<int64_t>(32767));
    QCOMPARE(signExtend(0x80000000ULL, 32), static_cast<int64_t>(-2147483648LL));
    QCOMPARE(signExtend(0x7FFFFFFFULL, 32), static_cast<int64_t>(2147483647LL));
    QCOMPARE(signExtend(0xFFFFFFFFFFFFFFFFULL, 64), static_cast<int64_t>(-1));

    EvalResult res;
    // 8-bit masking & wraparound.
    QVERIFY(evaluate(QStringLiteral("0xFF + 1"), 0, 8, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0ULL));
    QVERIFY(evaluate(QStringLiteral("0x1234"), 0, 8, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0x34ULL));
    QVERIFY(evaluate(QStringLiteral("0x80 / -1"), 0, 8, true, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0x80ULL));

    // 16-bit masking & wraparound.
    QVERIFY(evaluate(QStringLiteral("0xFFFF + 1"), 0, 16, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0ULL));
    QVERIFY(evaluate(QStringLiteral("~0"), 0, 16, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0xFFFFULL));

    // 32-bit masking & wraparound.
    QVERIFY(evaluate(QStringLiteral("0xFFFFFFFF + 1"), 0, 32, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0ULL));
    QVERIFY(evaluate(QStringLiteral("~0"), 0, 32, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0xFFFFFFFFULL));

    // doubleToMaskedUint64 safety on NaN, +/-Inf, out-of-range, and 2^63 signed/unsigned boundary.
    QCOMPARE(doubleToMaskedUint64(std::numeric_limits<double>::quiet_NaN(), 64, true), static_cast<uint64_t>(0ULL));
    QCOMPARE(doubleToMaskedUint64(std::numeric_limits<double>::infinity(), 64, false), static_cast<uint64_t>(0ULL));
    QCOMPARE(doubleToMaskedUint64(-std::numeric_limits<double>::infinity(), 64, true), static_cast<uint64_t>(0ULL));
    QCOMPARE(doubleToMaskedUint64(9223372036854775808.0, 64, false), static_cast<uint64_t>(0x8000000000000000ULL));
    QCOMPARE(doubleToMaskedUint64(9223372036854775808.0, 64, true), static_cast<uint64_t>(0ULL));
    QCOMPARE(doubleToMaskedUint64(-1.0, 8, true), static_cast<uint64_t>(0xFFULL));
  }

  void testBitwiseOpsShiftsRotatesAndByteSwap() {
    EvalResult res;

    // Bitwise &, |, ^, ~, ! and precedence with parentheses.
    QVERIFY(evaluate(QStringLiteral("(0xF0 & 0x3C) | (0x03 ^ 0x05)"), 0, 8, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0x36ULL));
    QVERIFY(evaluate(QStringLiteral("!0"), 0, 32, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(1ULL));
    QVERIFY(evaluate(QStringLiteral("!0x100"), 0, 8, false, 0.0, false, &res));  // 0x100 masks to 0 in 8-bit
    QCOMPARE(res.intValue, static_cast<uint64_t>(1ULL));
    QVERIFY(evaluate(QStringLiteral("!5"), 0, 32, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0ULL));

    // Left shifts: normal, shift == width, and shift > width across 8/16/32/64-bit.
    QVERIFY(evaluate(QStringLiteral("0x01 << 4"), 0, 8, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0x10ULL));
    QVERIFY(evaluate(QStringLiteral("0xFF << 8"), 0, 8, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0ULL));
    QVERIFY(evaluate(QStringLiteral("0xFFFF << 16"), 0, 16, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0ULL));
    QVERIFY(evaluate(QStringLiteral("1 << 32"), 0, 32, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0ULL));
    QVERIFY(evaluate(QStringLiteral("1 << 64"), 0, 64, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0ULL));
    QVERIFY(evaluate(QStringLiteral("0xFF << 100"), 0, 64, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0ULL));

    // Unsigned (logical) right shifts including shift >= width.
    QVERIFY(evaluate(QStringLiteral("0x80 >> 1"), 0, 8, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0x40ULL));
    QVERIFY(evaluate(QStringLiteral("0xFF >> 8"), 0, 8, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0ULL));
    QVERIFY(evaluate(QStringLiteral("0xFFFFFFFFFFFFFFFF >> 64"), 0, 64, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0ULL));
    QVERIFY(evaluate(QStringLiteral("0xFFFFFFFF >> 100"), 0, 32, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0ULL));

    // Signed (arithmetic) right shifts: sign-bit fill for negative values when shift >= width, 0 for positive.
    QVERIFY(evaluate(QStringLiteral("0x80 >> 1"), 0, 8, true, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0xC0ULL));
    QVERIFY(evaluate(QStringLiteral("0x80 >> 8"), 0, 8, true, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0xFFULL));
    QVERIFY(evaluate(QStringLiteral("0x7F >> 8"), 0, 8, true, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0ULL));
    QVERIFY(evaluate(QStringLiteral("0x8000000000000000 >> 64"), 0, 64, true, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0xFFFFFFFFFFFFFFFFULL));
    QVERIFY(evaluate(QStringLiteral("0x8000000000000000 >> 128"), 0, 64, true, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0xFFFFFFFFFFFFFFFFULL));
    QVERIFY(evaluate(QStringLiteral("0x7FFFFFFFFFFFFFFF >> 64"), 0, 64, true, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0ULL));

    // Rotate left / right (including wrap counts > width, negative counts, and width <= 0).
    QCOMPARE(rotateLeft(0x81ULL, 8, 1), static_cast<uint64_t>(0x03ULL));
    QCOMPARE(rotateLeft(0x81ULL, 8, 9), static_cast<uint64_t>(0x03ULL));
    QCOMPARE(rotateLeft(0x81ULL, 8, 8), static_cast<uint64_t>(0x81ULL));
    QCOMPARE(rotateLeft(0x03ULL, 8, -1), static_cast<uint64_t>(0x81ULL));
    QCOMPARE(rotateRight(0x03ULL, 8, 1), static_cast<uint64_t>(0x81ULL));
    QCOMPARE(rotateRight(0x8000000000000001ULL, 64, 1), static_cast<uint64_t>(0xC000000000000000ULL));
    QCOMPARE(rotateLeft(0xFFULL, 0, 3), static_cast<uint64_t>(0ULL));
    QCOMPARE(rotateRight(0xFFULL, -8, 3), static_cast<uint64_t>(0ULL));

    // Byte swap across widths.
    QCOMPARE(byteSwap(0xABULL, 8), static_cast<uint64_t>(0xABULL));
    QCOMPARE(byteSwap(0x1234ULL, 16), static_cast<uint64_t>(0x3412ULL));
    QCOMPARE(byteSwap(0x12345678ULL, 32), static_cast<uint64_t>(0x78563412ULL));
    QCOMPARE(byteSwap(0x0102030405060708ULL, 64), static_cast<uint64_t>(0x0807060504030201ULL));
  }

  void testBaseConversionsFormattingAndInputHelpers() {
    EvalResult res;
    // Expression base literals, digit separators, integer suffixes, floats, and $/ans substitution.
    QVERIFY(evaluate(QStringLiteral("0xdead_beef"), 0, 32, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0xDEADBEEFULL));
    QVERIFY(evaluate(QStringLiteral("0b1010_0101"), 0, 8, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0xA5ULL));
    QVERIFY(evaluate(QStringLiteral("0o755 + 010"), 0, 32, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(0755 + 010));
    QVERIFY(evaluate(QStringLiteral("1'000_000ULL"), 0, 64, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(1000000ULL));
    QVERIFY(evaluate(QStringLiteral("($ + ans) * 2"), 21ULL, 64, false, 0.0, false, &res));
    QCOMPARE(res.intValue, static_cast<uint64_t>(84ULL));
    QVERIFY(evaluate(QStringLiteral("2.5f + 1.5e0"), 0, 64, true, 0.0, false, &res));
    QVERIFY(res.isFloat);
    QCOMPARE(res.floatValue, 4.0);
    QVERIFY(evaluate(QStringLiteral("ans * 2"), 0, 64, true, 1.75, true, &res));
    QVERIFY(res.isFloat);
    QCOMPARE(res.floatValue, 3.5);

    // parseBaseInput across radices 16, 10, 8, 2.
    uint64_t val = 0;
    bool isEmpty = false;
    QVERIFY(parseBaseInput(QStringLiteral("0x12_AB"), 16, 16, false, &val, &isEmpty));
    QVERIFY(!isEmpty);
    QCOMPARE(val, static_cast<uint64_t>(0x12ABULL));

    QVERIFY(parseBaseInput(QStringLiteral("0x12AB"), 16, 8, false, &val, &isEmpty));
    QCOMPARE(val, static_cast<uint64_t>(0xABULL));

    QVERIFY(parseBaseInput(QStringLiteral("-1"), 10, 8, true, &val, &isEmpty));
    QCOMPARE(val, static_cast<uint64_t>(0xFFULL));

    QVERIFY(parseBaseInput(QStringLiteral("1,024"), 10, 32, false, &val, &isEmpty));
    QCOMPARE(val, static_cast<uint64_t>(1024ULL));

    QVERIFY(parseBaseInput(QStringLiteral("0o77"), 8, 16, false, &val, &isEmpty));
    QCOMPARE(val, static_cast<uint64_t>(63ULL));

    QVERIFY(parseBaseInput(QStringLiteral("0b1100 0011"), 2, 8, false, &val, &isEmpty));
    QCOMPARE(val, static_cast<uint64_t>(0xC3ULL));

    QVERIFY(parseBaseInput(QStringLiteral("   "), 16, 64, false, &val, &isEmpty));
    QVERIFY(isEmpty);
    QCOMPARE(val, static_cast<uint64_t>(0ULL));

    QVERIFY(parseBaseInput(QStringLiteral("-"), 10, 64, true, &val, &isEmpty));
    QVERIFY(isEmpty);

    QVERIFY(!parseBaseInput(QStringLiteral("0b102"), 2, 8, false, &val, &isEmpty));
    QVERIFY(!parseBaseInput(QStringLiteral("0o89"), 8, 16, false, &val, &isEmpty));
    QVERIFY(!parseBaseInput(QStringLiteral("0xGHI"), 16, 32, false, &val, &isEmpty));

    // Formatting helpers.
    QCOMPARE(formatGroupedBinary(0xA5ULL, 8), QStringLiteral("1010 0101"));
    QCOMPARE(formatValueForRadix(0xFFULL, 8, 16, false, 0.0, false), QStringLiteral("0xFF"));
    QCOMPARE(formatValueForRadix(0xFFULL, 8, 8, false, 0.0, false), QStringLiteral("0o377"));
    QCOMPARE(formatValueForRadix(0x0AULL, 8, 2, false, 0.0, false), QStringLiteral("0b1010"));
    QCOMPARE(formatValueForRadix(0xFFULL, 8, 10, true, 0.0, false), QStringLiteral("-1"));
    QCOMPARE(formatValueForRadix(0xFFULL, 8, 10, false, 0.0, false), QStringLiteral("255"));
    QCOMPARE(formatValueForRadix(0ULL, 64, 10, true, 3.25, true), QStringLiteral("3.25"));

    QCOMPARE(formatAsciiReadout(0x4142007EULL, 32), QStringLiteral("ASCII: \"AB.~\""));
    QVERIFY(formatIeee754Readout(0x3FF0000000000000ULL, 0.0, false).contains(QStringLiteral("double = 1")));
    QVERIFY(formatIeee754Readout(0ULL, 1.0, true).contains(QStringLiteral("float64 = 0x3FF0000000000000")));

    // Normalization and expression-editor helpers.
    QCOMPARE(normalizeInitialInput(QStringLiteral("ptr @ 0x7fff1234 <sym>,;")), QStringLiteral("0x7fff1234"));
    QCOMPARE(normalizeInitialInput(QStringLiteral("0x401000 <main+0>")), QStringLiteral("0x401000"));
    QString outExpr;
    QVERIFY(appendDigitToExpression(QString(), u'a', 16, &outExpr));
    QCOMPARE(outExpr, QStringLiteral("0xA"));
    QVERIFY(!appendDigitToExpression(QString(), u'2', 2, &outExpr));
    QVERIFY(appendDotToExpression(QString(), &outExpr));
    QCOMPARE(outExpr, QStringLiteral("0."));
    QVERIFY(!appendDotToExpression(QStringLiteral("3.14"), &outExpr));
    QCOMPARE(backspaceExpressionText(QStringLiteral("0xA")), QString());
    QCOMPARE(backspaceExpressionText(QStringLiteral("1 << ")), QStringLiteral("1"));
    QCOMPARE(formatInitialExpressionText(QStringLiteral("0xdead"), 0xDEADULL, false), QStringLiteral("0xDEAD"));
    QCOMPARE(formatInitialExpressionText(QStringLiteral("3.5f"), 3ULL, true), QStringLiteral("3.5"));
  }

  void testDivisionModuloByZeroAndParseErrors() {
    EvalResult res;
    QString err;

    // Integer division and modulo by zero (unsigned and signed).
    QVERIFY(!evaluate(QStringLiteral("10 / 0"), 0, 64, false, 0.0, false, &res, &err));
    QCOMPARE(err, QStringLiteral("Division by zero"));

    err.clear();
    QVERIFY(!evaluate(QStringLiteral("-10 / 0"), 0, 64, true, 0.0, false, &res, &err));
    QCOMPARE(err, QStringLiteral("Division by zero"));

    err.clear();
    QVERIFY(!evaluate(QStringLiteral("10 % 0"), 0, 64, false, 0.0, false, &res, &err));
    QCOMPARE(err, QStringLiteral("Modulo by zero"));

    err.clear();
    QVERIFY(!evaluate(QStringLiteral("-10 % 0"), 0, 64, true, 0.0, false, &res, &err));
    QCOMPARE(err, QStringLiteral("Modulo by zero"));

    // Width-masked zero divisor (0x100 masks to 0 in 8-bit width).
    err.clear();
    QVERIFY(!evaluate(QStringLiteral("10 / 0x100"), 0, 8, false, 0.0, false, &res, &err));
    QCOMPARE(err, QStringLiteral("Division by zero"));

    err.clear();
    QVERIFY(!evaluate(QStringLiteral("10 % 0x100"), 0, 8, false, 0.0, false, &res, &err));
    QCOMPARE(err, QStringLiteral("Modulo by zero"));

    // Floating-point division and modulo by zero.
    err.clear();
    QVERIFY(!evaluate(QStringLiteral("3.5 / 0.0"), 0, 64, true, 0.0, false, &res, &err));
    QCOMPARE(err, QStringLiteral("Division by zero"));

    err.clear();
    QVERIFY(!evaluate(QStringLiteral("3.5 % 0"), 0, 64, true, 0.0, false, &res, &err));
    QCOMPARE(err, QStringLiteral("Modulo by zero"));

    // Parse error diagnostics.
    err.clear();
    QVERIFY(!evaluate(QStringLiteral("   "), 0, 64, false, 0.0, false, &res, &err));
    QCOMPARE(err, QStringLiteral("Empty expression"));

    err.clear();
    QVERIFY(!evaluate(QStringLiteral("(1 + 2"), 0, 64, false, 0.0, false, &res, &err));
    QVERIFY(err.contains(QStringLiteral("Missing closing")));

    err.clear();
    QVERIFY(!evaluate(QStringLiteral("1 + 2 )"), 0, 64, false, 0.0, false, &res, &err));
    QVERIFY(err.contains(QStringLiteral("Unexpected token")));

    err.clear();
    QVERIFY(!evaluate(QStringLiteral("0xZZ"), 0, 64, false, 0.0, false, &res, &err));
    QVERIFY(err.contains(QStringLiteral("Invalid integer literal")));

    err.clear();
    QVERIFY(!evaluate(QStringLiteral("1.2.3"), 0, 64, false, 0.0, false, &res, &err));
    QVERIFY(err.contains(QStringLiteral("Invalid floating-point literal")));

    err.clear();
    QVERIFY(!evaluate(QStringLiteral("1 + "), 0, 64, false, 0.0, false, &res, &err));
    QVERIFY(err.contains(QStringLiteral("Expected number")));
  }
};

QTEST_APPLESS_MAIN(TestCalculatorEngine)
#include "test_calculator_engine.moc"
