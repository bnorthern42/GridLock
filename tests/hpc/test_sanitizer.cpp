/**
 * @file test_sanitizer.cpp
 * @brief Implementation of GDB/MI output sanitization unit tests.
 *
 * Evaluates parser defensive bounds against malformed, overly nested, or
 * maliciously oversized debugger output records.
 */

#include "test_sanitizer.hpp"

#include <string>

#include <QtTest/QtTest>

#include "../../src/core/hpc/gdb/LanguageExpressionHelper.hpp"
#include "../../src/core/hpc/gdb/MiSanitizer.hpp"

/**
 * @brief Tests that standard GDB/MI breakpoint records pass through unmodified.
 */
void TestSanitizer::testValidPayload() {
    std::string payload = "*stopped,reason=\"breakpoint-hit\"";
    // Sanitize valid record.
    auto result = gridlock::core::MiSanitizer::sanitize(payload);

    // Verify record is preserved intact without truncation or drops.
    QCOMPARE(result.wasTruncated, false);
    QCOMPARE(result.dropped, false);
    QCOMPARE(result.depthExceeded, false);
    QCOMPARE(QString::fromStdString(result.sanitizedPayload), QString::fromStdString(payload));
}

/**
 * @brief Tests dropping of heavily nested structures exceeding recursion limit.
 */
void TestSanitizer::testDepthExceeded() {
    std::string payload = "";
    // Exceed maximum allowed nesting depth of 32 opening braces.
    for (int i = 0; i < 33; ++i) {
        payload += "{";
    }

    // Process deeply nested string.
    auto result = gridlock::core::MiSanitizer::sanitize(payload);

    // Payload should be marked as exceeding depth and dropped.
    QCOMPARE(result.depthExceeded, true);
    QCOMPARE(result.dropped, true);
}

/**
 * @brief Tests truncation of payloads that exceed MAX_PAYLOAD_BYTES.
 */
void TestSanitizer::testTruncation() {
    // Construct payload larger than max allowed bytes.
    std::string payload(gridlock::core::MiSanitizer::MAX_PAYLOAD_BYTES + 10, 'a');

    // Run sanitizer on oversized buffer.
    auto result = gridlock::core::MiSanitizer::sanitize(payload);

    // Assert payload was clipped to MAX_PAYLOAD_BYTES without being dropped.
    QCOMPARE(result.wasTruncated, true);
    QCOMPARE(result.dropped, false);
    QCOMPARE(result.sanitizedPayload.size(), gridlock::core::MiSanitizer::MAX_PAYLOAD_BYTES);
}

/**
 * @brief Tests escaping of non-printable ASCII control characters and rejection of
 *        embedded NUL bytes, shell metacharacters, and newline command injections.
 */
void TestSanitizer::testControlCharacterEscaping() {
    std::string payload = "test\x01\x02\n\r\t";

    // Run sanitizer to convert dangerous control characters to hexadecimal escapes.
    auto result = gridlock::core::MiSanitizer::sanitize(payload);

    // Assert \x01 and \x02 were converted to printable hex escape representations.
    std::string expected = "test\\x01\\x02\n\r\t";
    QCOMPARE(QString::fromStdString(result.sanitizedPayload), QString::fromStdString(expected));

    // Verify embedded NUL bytes (\0) in watch expressions or paths are rejected.
    const std::string nulInjection("watch_var\0-interpreter-exec console \"shell id\"", 46);
    const auto nulResult = gridlock::core::MiSanitizer::sanitize(nulInjection);
    QVERIFY(nulResult.dropped);

    // Verify newline command-chaining injections (\n-interpreter-exec console ...) are rejected.
    const std::string newlineInjection = "rank_buf[0]\n-interpreter-exec console \"shell uname -a\"";
    const auto newlineResult = gridlock::core::MiSanitizer::sanitize(newlineInjection);
    QVERIFY(newlineResult.dropped);

    // Verify shell metacharacters in watch expressions and binary paths are rejected.
    const auto semicolonResult = gridlock::core::MiSanitizer::sanitize("matrix[0]; rm -rf /");
    QVERIFY(semicolonResult.dropped);

    const auto subshellResult = gridlock::core::MiSanitizer::sanitize("/opt/mpi/bin/$(whoami)");
    QVERIFY(subshellResult.dropped);

    const auto backtickResult = gridlock::core::MiSanitizer::sanitize("/tmp/`id`/app");
    QVERIFY(backtickResult.dropped);
}

void TestSanitizer::testInjectionVectorsAndUserInputGuard() {
    using gridlock::core::MiSanitizer;

    // Exact MAX_PAYLOAD_BYTES passes without truncation; +1 truncates without dropping.
    const std::string exactMax(MiSanitizer::MAX_PAYLOAD_BYTES, 'x');
    const auto exactRes = MiSanitizer::sanitize(exactMax);
    QVERIFY(!exactRes.wasTruncated && !exactRes.dropped);
    QCOMPARE(exactRes.sanitizedPayload.size(), MiSanitizer::MAX_PAYLOAD_BYTES);

    // Exact MAX_MI_NESTING_DEPTH (32) passes; balanced repeated braces never exceed depth 1.
    const std::string depth32(MiSanitizer::MAX_MI_NESTING_DEPTH, '[');
    const auto depth32Res = MiSanitizer::sanitize(depth32);
    QVERIFY(!depth32Res.dropped && !depth32Res.depthExceeded);

    std::string manyBalanced;
    for (int i = 0; i < 64; ++i) manyBalanced += "{}";
    const auto balancedRes = MiSanitizer::sanitize(manyBalanced);
    QVERIFY(!balancedRes.dropped && !balancedRes.depthExceeded);

    // Extra closing delimiters must not underflow depth tracking.
    const auto unmatchedClose = MiSanitizer::sanitize("}}}]a");
    QVERIFY(!unmatchedClose.dropped && !unmatchedClose.depthExceeded);

    // Carriage-return and CRLF command chaining injections are dropped, while trailing whitespace/CRLF is allowed.
    QVERIFY(MiSanitizer::sanitize("expr\r-exec-run").dropped);
    QVERIFY(MiSanitizer::sanitize("expr\r\n   \t -gdb-exit").dropped);
    const auto trailingCrlf = MiSanitizer::sanitize("^done,value=\"42\"\r\n  \t");
    QVERIFY(!trailingCrlf.dropped);

    // Pipe and ampersand metacharacters outside quotes are dropped.
    QVERIFY(MiSanitizer::sanitize("x | cat /etc/passwd").dropped);
    QVERIFY(MiSanitizer::sanitize("x && touch /tmp/pwn").dropped);

    // Quoted metacharacters inside MI string literals pass sanitize(), including escaped inner quotes.
    const auto quotedMeta = MiSanitizer::sanitize("^done,value=\"a;b|c&d$e`f\"");
    QVERIFY(!quotedMeta.dropped);
    const auto escapedInnerQuote = MiSanitizer::sanitize("^done,value=\"hello \\\"; still quoted\"");
    QVERIFY(!escapedInnerQuote.dropped);

    // Escape-sequence breakout: escaped backslash immediately before quote closes the string,
    // exposing the trailing semicolon injection outside quotes -> MUST be dropped.
    const auto escapedBackslashBreakout = MiSanitizer::sanitize("\"hello\\\\\"; rm -rf /");
    QVERIFY(escapedBackslashBreakout.dropped);

    // Unterminated quote cannot hide a newline command injection or embedded NUL byte.
    QVERIFY(MiSanitizer::sanitize("\"unterminated\n-interpreter-exec console \"id\"").dropped);
    const std::string quotedNul("\"abc\0def\"", 9);
    QVERIFY(MiSanitizer::sanitize(quotedNul).dropped);

    // ANSI ESC (0x1B) and DEL (0x7F) are hex-escaped in sanitize().
    const auto ansiRes = MiSanitizer::sanitize(std::string("val\x1b[31m\x7f"));
    QVERIFY(!ansiRes.dropped);
    QCOMPARE(QString::fromStdString(ansiRes.sanitizedPayload),
             QStringLiteral("val\\x1b[31m\\x7f"));

    // isSafeUserInput enforces stricter rules: rejects empty, oversized, all control chars,
    // all shell metacharacters (even inside quotes), and excessive nesting.
    QVERIFY(!MiSanitizer::isSafeUserInput(""));
    QVERIFY(!MiSanitizer::isSafeUserInput(std::string(MiSanitizer::MAX_PAYLOAD_BYTES + 1, 'a')));
    QVERIFY(!MiSanitizer::isSafeUserInput("arr[0]\n"));
    QVERIFY(!MiSanitizer::isSafeUserInput("arr[0]\r"));
    QVERIFY(!MiSanitizer::isSafeUserInput("arr[0]\t"));
    QVERIFY(!MiSanitizer::isSafeUserInput("arr\x1b[0m"));
    QVERIFY(!MiSanitizer::isSafeUserInput("arr\x7f"));
    QVERIFY(!MiSanitizer::isSafeUserInput(std::string("a\0b", 3)));
    QVERIFY(!MiSanitizer::isSafeUserInput("\"a;b\""));
    QVERIFY(!MiSanitizer::isSafeUserInput("a|b"));
    QVERIFY(!MiSanitizer::isSafeUserInput("a&b"));
    QVERIFY(!MiSanitizer::isSafeUserInput("a`b`"));
    QVERIFY(!MiSanitizer::isSafeUserInput("$rax"));
    QVERIFY(!MiSanitizer::isSafeUserInput(std::string(33, '{')));

    QVERIFY(MiSanitizer::isSafeUserInput("matrix[i + 1][j]"));
    QVERIFY(MiSanitizer::isSafeUserInput("state->ranks[0].residual"));
    QVERIFY(MiSanitizer::isSafeUserInput("grid(1:16:2)"));
}

void TestSanitizer::testLanguageExpressionHelperEdgeCases() {
    using namespace gridlock;

    // File-extension and GDB `-gdb-show language` detection edge cases.
    QCOMPARE(detectSourceLanguageFromFile(QStringLiteral("  /src/KERNEL.F90  ")), SourceLanguage::Fortran);
    QCOMPARE(detectSourceLanguageFromFile(QStringLiteral("legacy.for")), SourceLanguage::Fortran);
    QCOMPARE(detectSourceLanguageFromFile(QStringLiteral("solver.c")), SourceLanguage::C);
    QCOMPARE(detectSourceLanguageFromFile(QStringLiteral("kernel.cu")), SourceLanguage::Cpp);
    QCOMPARE(detectSourceLanguageFromFile(QStringLiteral("Makefile")), SourceLanguage::Unknown);
    QCOMPARE(detectSourceLanguageFromFile(QString()), SourceLanguage::Unknown);

    QCOMPARE(detectSourceLanguageFromGdbShow(QStringLiteral("The current source language is \"auto; currently c\"."),
                                             QStringLiteral("fallback.f90")),
             SourceLanguage::C);
    QCOMPARE(detectSourceLanguageFromGdbShow(QStringLiteral("auto"), QStringLiteral("mesh.f90")),
             SourceLanguage::Fortran);
    QCOMPARE(detectSourceLanguageFromGdbShow(QStringLiteral("unknown"), QStringLiteral("mesh.cpp")),
             SourceLanguage::Cpp);
    QCOMPARE(detectSourceLanguageFromGdbShow(QStringLiteral("c++")), SourceLanguage::Cpp);
    QCOMPARE(detectSourceLanguageFromGdbShow(QStringLiteral("pascal")), SourceLanguage::Unknown);
    QVERIFY(sourceLanguageLabel(SourceLanguage::Fortran).contains(QStringLiteral("1-based")));
    QVERIFY(sourceLanguageLabel(SourceLanguage::Cpp).contains(QStringLiteral("0-based")));

    // 1D array slice formatting: empty symbol, negative offsets, non-positive counts/strides,
    // and negative Fortran lower bounds vs C/C++ formatting.
    QCOMPARE(formatArraySliceExpression(QStringLiteral("   "), 0, 4, SourceLanguage::Fortran), QString());
    QCOMPARE(formatArraySliceExpression(QString(), 0, 4, SourceLanguage::Cpp), QString());
    QCOMPARE(formatArraySliceExpression(QStringLiteral(" arr "), -5, 0, SourceLanguage::Fortran, 0, 1),
             QStringLiteral("arr(1:1)"));
    QCOMPARE(formatArraySliceExpression(QStringLiteral("arr"), 0, 4, SourceLanguage::Fortran, 1, -3),
             QStringLiteral("arr(-3:0)"));
    QCOMPARE(formatArraySliceExpression(QStringLiteral("arr"), 1, 3, SourceLanguage::Fortran, 2, -3),
             QStringLiteral("arr(-2:2:2)"));
    QCOMPARE(formatArraySliceExpression(QStringLiteral("arr"), -4, -2, SourceLanguage::Cpp, -3),
             QStringLiteral("arr[0]@1"));
    QCOMPARE(formatArraySliceExpression(QStringLiteral("arr"), 2, 4, SourceLanguage::Cpp, 3),
             QStringLiteral("arr[2:14:3]"));

    // 2D array slice formatting: negative Fortran lower bounds, C++ single-row vs multi-row, empty symbol.
    QCOMPARE(format2DArraySliceExpression(QString(), 0, 2, 0, 2, SourceLanguage::Fortran), QString());
    QCOMPARE(format2DArraySliceExpression(QStringLiteral("mat"), 0, 3, 1, 4, SourceLanguage::Fortran, -2, 0),
             QStringLiteral("mat(-2:0, 1:4)"));
    QCOMPARE(format2DArraySliceExpression(QStringLiteral("mat"), -1, 0, -2, 0, SourceLanguage::Cpp),
             QStringLiteral("mat[0][0]@1"));
    QCOMPARE(format2DArraySliceExpression(QStringLiteral("mat"), 1, 3, 2, 4, SourceLanguage::Cpp),
             QStringLiteral("mat[1:3][2:5]"));

    // Base address formatting.
    QCOMPARE(formatArrayBaseAddressExpression(QString(), SourceLanguage::Fortran), QString());
    QCOMPARE(formatArrayBaseAddressExpression(QStringLiteral("&ptr"), SourceLanguage::Cpp), QStringLiteral("&ptr"));
    QCOMPARE(formatArrayBaseAddressExpression(QStringLiteral("0x7fff0000"), SourceLanguage::Fortran),
             QStringLiteral("0x7fff0000"));
    QCOMPARE(formatArrayBaseAddressExpression(QStringLiteral("field"), SourceLanguage::Fortran),
             QStringLiteral("&(field)"));
    QCOMPARE(formatArrayBaseAddressExpression(QStringLiteral("field"), SourceLanguage::Cpp),
             QStringLiteral("&(field)[0]"));

    // Fortran array type parser: negative bounds, inverted bounds, derived types, and invalid C/scalar inputs.
    const auto negBounds = parseFortranArrayType(QStringLiteral("real(kind=8) (-5:5, -2:0)"));
    QVERIFY(negBounds.isFortranArray);
    QCOMPARE(negBounds.dims.size(), 2);
    QCOMPARE(negBounds.dims[0].lowerBound, -5);
    QCOMPARE(negBounds.dims[0].upperBound, 5);
    QCOMPARE(negBounds.dims[0].extent(), 11);
    QCOMPARE(negBounds.dims[1].extent(), 3);
    QCOMPARE(negBounds.totalElements(), static_cast<uint64_t>(33));

    const auto invertedBounds = parseFortranArrayType(QStringLiteral("integer(kind=4) (5:2)"));
    QVERIFY(invertedBounds.isFortranArray);
    QCOMPARE(invertedBounds.dims[0].extent(), 0);
    QCOMPARE(invertedBounds.totalElements(), static_cast<uint64_t>(0));

    const auto derivedType = parseFortranArrayType(QStringLiteral("type(cell_t) (4)"));
    QVERIFY(derivedType.isFortranArray);
    QCOMPARE(derivedType.totalElements(), static_cast<uint64_t>(4));

    QVERIFY(!parseFortranArrayType(QString()).isFortranArray);
    QVERIFY(!parseFortranArrayType(QStringLiteral("real(kind=8)")).isFortranArray);
    QVERIFY(!parseFortranArrayType(QStringLiteral("real(kind=8) (0)")).isFortranArray);
    QVERIFY(!parseFortranArrayType(QStringLiteral("real(kind=8) (-4)")).isFortranArray);
    QVERIFY(!parseFortranArrayType(QStringLiteral("real(kind=8) ()")).isFortranArray);
    QVERIFY(!parseFortranArrayType(QStringLiteral("double *")).isFortranArray);
    QVERIFY(!parseFortranArrayType(QStringLiteral("void compute(int)")).isFortranArray);

    // Linear index helpers: column-major vs row-major and defensive guards.
    QCOMPARE(computeColumnMajorLinearIndex({1, 2, 1}, {3, 4, 2}), static_cast<uint64_t>(1 + 2 * 3 + 1 * 12));
    QCOMPARE(computeRowMajorLinearIndex({1, 2, 1}, {3, 4, 2}), static_cast<uint64_t>(1 * 8 + 2 * 2 + 1));
    QCOMPARE(computeColumnMajorLinearIndex({1}, {3, 4}), static_cast<uint64_t>(0));
    QCOMPARE(computeRowMajorLinearIndex({}, {}), static_cast<uint64_t>(0));
    QCOMPARE(computeColumnMajorLinearIndex({-5, 1}, {0, 4}), static_cast<uint64_t>(1));

    // parseFortranSliceSuffix: clamped zero/inverted bounds, null output pointers, and invalid expressions.
    QString base;
    int off = -1, cnt = -1, str = -1, rows = -1, cols = -1, rOff = -1, cOff = -1;
    QVERIFY(parseFortranSliceSuffix(QStringLiteral("vec(0:5:0)"), &base, &off, &cnt, &str));
    QCOMPARE(base, QStringLiteral("vec"));
    QCOMPARE(off, 0);
    QCOMPARE(str, 1);
    QCOMPARE(cnt, 5);

    QVERIFY(parseFortranSliceSuffix(QStringLiteral("vec(8:3)"), &base, &off, &cnt, &str));
    QCOMPARE(off, 7);
    QCOMPARE(cnt, 1);

    QVERIFY(parseFortranSliceSuffix(QStringLiteral("mat(5:2, 4:1)"), &base, &off, &cnt, &str,
                                    &rows, &cols, &rOff, &cOff));
    QCOMPARE(rows, 1);
    QCOMPARE(cols, 1);
    QCOMPARE(cnt, 1);
    QCOMPARE(rOff, 4);
    QCOMPARE(cOff, 3);

    QVERIFY(parseFortranSliceSuffix(QStringLiteral("vec(1:4)"), nullptr, nullptr, nullptr, nullptr));

    QVERIFY(!parseFortranSliceSuffix(QString(), &base, &off, &cnt, &str));
    QVERIFY(!parseFortranSliceSuffix(QStringLiteral("vec"), &base, &off, &cnt, &str));
    QVERIFY(!parseFortranSliceSuffix(QStringLiteral("vec()"), &base, &off, &cnt, &str));
    QVERIFY(!parseFortranSliceSuffix(QStringLiteral("vec(1)"), &base, &off, &cnt, &str));
    QVERIFY(!parseFortranSliceSuffix(QStringLiteral("(1:5)"), &base, &off, &cnt, &str));
    QVERIFY(!parseFortranSliceSuffix(QStringLiteral("vec(-2:5)"), &base, &off, &cnt, &str));
    QVERIFY(!parseFortranSliceSuffix(QStringLiteral("vec(1:5:2:1)"), &base, &off, &cnt, &str));
    QVERIFY(!parseFortranSliceSuffix(QStringLiteral("vec[0:5]"), &base, &off, &cnt, &str));
    QVERIFY(!parseFortranSliceSuffix(QStringLiteral("vec(a:b)"), &base, &off, &cnt, &str));
}

int run_sanitizer(int argc, char** argv) {
  TestSanitizer tc;
  return QTest::qExec(&tc, argc, argv);
}
