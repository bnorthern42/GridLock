/**
 * @file test_code_formatter.cpp
 * @brief Focused behavioral tests for `CodeFormatterService`: minimal line-diff application,
 *        single-step undo restoration, `AnchorStore` breakpoint preservation, and missing-binary handling.
 */

#include <QtTest/QtTest>

#include "core/editor/AnchorStore.hpp"
#include "core/editor/BufferEngine.hpp"
#include "services/editor/CodeFormatterService.hpp"

using gridlock::core::editor::AnchorCategory;
using gridlock::core::editor::AnchorId;
using gridlock::core::editor::BufferEngine;
using gridlock::core::editor::Gravity;
using gridlock::services::editor::CodeFormatterService;
using gridlock::services::editor::FormatOptions;
using gridlock::services::editor::FormatterLanguage;

class TestCodeFormatter : public QObject {
  Q_OBJECT

 private slots:
  void testLanguageDetectionAndMissingBinaryHandling() {
    QCOMPARE(CodeFormatterService::detectLanguage(QStringLiteral("/tmp/main.cpp")),
             FormatterLanguage::Cpp);
    QCOMPARE(CodeFormatterService::detectLanguage(QStringLiteral("/tmp/header.hpp")),
             FormatterLanguage::Cpp);
    QCOMPARE(CodeFormatterService::detectLanguage(QStringLiteral("/tmp/stencil.f90")),
             FormatterLanguage::Fortran);
    QCOMPARE(CodeFormatterService::detectLanguage(QStringLiteral("/tmp/legacy.for")),
             FormatterLanguage::Fortran);
    QCOMPARE(CodeFormatterService::detectLanguage(QStringLiteral("/tmp/notes.md")),
             FormatterLanguage::Unsupported);

    FormatOptions cppMissing;
    cppMissing.filePath = QStringLiteral("/tmp/demo.cpp");
    cppMissing.sourceText = QStringLiteral("int main(){return 0;}\n");
    cppMissing.binaryOverride = QStringLiteral("gridlock_nonexistent_clang_format_bin");
    const auto cppRes = CodeFormatterService::formatSync(cppMissing);
    QVERIFY(!cppRes.ok);
    QVERIFY(cppRes.binaryMissing);
    QCOMPARE(cppRes.missingBinaryName, QStringLiteral("clang-format"));
    QVERIFY(cppRes.errorMessage.contains(QStringLiteral("clang-format")));

    FormatOptions fortranMissing;
    fortranMissing.filePath = QStringLiteral("/tmp/demo.f90");
    fortranMissing.sourceText = QStringLiteral("program p\nend program\n");
    fortranMissing.binaryOverride = QStringLiteral("gridlock_nonexistent_fprettify_bin");
    const auto fRes = CodeFormatterService::formatSync(fortranMissing);
    QVERIFY(!fRes.ok);
    QVERIFY(fRes.binaryMissing);
    QCOMPARE(fRes.missingBinaryName, QStringLiteral("fprettify"));
    QVERIFY(fRes.errorMessage.contains(QStringLiteral("fprettify")));
  }

  void testMinimalLineDiffSingleStepUndoAndBreakpointPreservation() {
    const std::string original =
        "#include <cstdio>\n"
        "int main(){\n"
        "int a=1;\n"
        "  // untouched interior line\n"
        "int b=2;\n"
        "  return a + b;\n"
        "}\n";

    // Formatting expands line 2 into 2 lines and reformats lines 3 and 5 while keeping line 4 & 6 intact.
    const std::string formatted =
        "#include <cstdio>\n"
        "int main()\n"
        "{\n"
        "  int a = 1;\n"
        "  // untouched interior line\n"
        "  int b = 2;\n"
        "  return a + b;\n"
        "}\n";

    // 1. Minimal line diff produces 2 separate hunks (leaving `  // untouched interior line` untouched!).
    const auto hunks = CodeFormatterService::computeMinimalLineDiffEdits(original, formatted);
    QCOMPARE(hunks.size(), size_t{2});

    // 2. Place AnchorStore breakpoints on line 1 (`#include`), line 4 (`// untouched interior line`),
    //    and line 6 (`return a + b;`).
    BufferEngine engine(original);
    const AnchorId bpTop = engine.create_anchor(
        engine.line_range(0).start_byte, Gravity::Right, AnchorCategory::Breakpoint, 1);
    const AnchorId bpMid = engine.create_anchor(
        engine.line_range(3).start_byte, Gravity::Right, AnchorCategory::Breakpoint, 2);
    const AnchorId bpBot = engine.create_anchor(
        engine.line_range(5).start_byte, Gravity::Right, AnchorCategory::Breakpoint, 3);

    const size_t applied = CodeFormatterService::applyFormattedTextToBuffer(engine, formatted);
    QCOMPARE(applied, size_t{2});
    QCOMPARE(engine.text(), formatted);

    // Verify all 3 breakpoints shifted cleanly to their exact target lines (+0, +1, +1).
    QCOMPARE(engine.offset_to_point(*engine.anchor_offset(bpTop)).line, size_t{0});
    QCOMPARE(engine.offset_to_point(*engine.anchor_offset(bpMid)).line, size_t{4});
    QCOMPARE(engine.offset_to_point(*engine.anchor_offset(bpBot)).line, size_t{6});

    // 3. Single undo restores the entire original text AND original breakpoint lines atomically!
    QVERIFY(engine.undo());
    QCOMPARE(engine.text(), original);
    QCOMPARE(engine.offset_to_point(*engine.anchor_offset(bpTop)).line, size_t{0});
    QCOMPARE(engine.offset_to_point(*engine.anchor_offset(bpMid)).line, size_t{3});
    QCOMPARE(engine.offset_to_point(*engine.anchor_offset(bpBot)).line, size_t{5});
  }
};

QTEST_MAIN(TestCodeFormatter)
#include "test_code_formatter.moc"
