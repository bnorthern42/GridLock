/**
 * @file test_syntax_highlighting.cpp
 * @brief Offscreen Qt6 tests verifying `TreeSitterService` language detection and
 *        built-in lexical fallback tokenization across C++, Fortran, Lua, and
 *        x86-64 / ARMv8 assembly without any `QSyntaxHighlighter` dependency.
 */

#include <QSignalSpy>
#include <QtTest>

#include "../../src/core/editor/BufferEngine.hpp"
#include "../../src/services/editor/TreeSitterService.hpp"
#include "../../src/ui/editor/EditorViewport.hpp"

using gridlock::core::editor::BufferEngine;
using gridlock::services::editor::EditorLanguage;
using gridlock::services::editor::HighlightSpan;
using gridlock::services::editor::TokenKind;
using gridlock::services::editor::TreeSitterService;
using gridlock::ui::editor::EditorViewport;

namespace {

bool hasTokenKind(const std::vector<HighlightSpan>& spans, TokenKind kind) {
  for (const auto& s : spans) {
    if (s.kind == kind && s.byte_len > 0) return true;
  }
  return false;
}

}  // namespace

class TestSyntaxHighlighting : public QObject {
  Q_OBJECT

 private slots:
  void testLanguageDetectionCoverage() {
    QCOMPARE(TreeSitterService::detect_from_filename("kernel.c"), EditorLanguage::C);
    QCOMPARE(TreeSitterService::detect_from_filename("api.h"), EditorLanguage::Cpp);
    QCOMPARE(TreeSitterService::detect_from_filename("solver.cpp"), EditorLanguage::Cpp);
    QCOMPARE(TreeSitterService::detect_from_filename("solver.hpp"), EditorLanguage::Cpp);
    QCOMPARE(TreeSitterService::detect_from_filename("stencil.f90"), EditorLanguage::Fortran);
    QCOMPARE(TreeSitterService::detect_from_filename("legacy.f"), EditorLanguage::Fortran);
    QCOMPARE(TreeSitterService::detect_from_filename("plugin.lua"), EditorLanguage::Lua);
    QCOMPARE(TreeSitterService::detect_from_filename("entry.s"), EditorLanguage::Assembly);
    QCOMPARE(TreeSitterService::detect_from_filename("boot.S"), EditorLanguage::Assembly);
    QCOMPARE(TreeSitterService::detect_from_filename("hotloop.asm"), EditorLanguage::Assembly);
    QCOMPARE(TreeSitterService::detect_from_filename("notes.txt"), EditorLanguage::PlainText);
  }

  void testCppLexicalFallbackTokens() {
    BufferEngine buf(
        "// solver comment\n"
        "int main() { const char* msg = \"ok\"; return 42; }\n");
    EditorViewport vp(&buf);

    TreeSitterService svc;
    QSignalSpy spy(&svc, &TreeSitterService::highlightBatchApplied);
    svc.set_language(EditorLanguage::Cpp);
    svc.attach(&buf, &vp);
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 2000);

    const auto line0 = svc.spans_for_line(0);
    const auto line1 = svc.spans_for_line(1);
    QVERIFY(hasTokenKind(line0, TokenKind::Comment));
    QVERIFY(hasTokenKind(line1, TokenKind::Keyword));
    QVERIFY(hasTokenKind(line1, TokenKind::String));
    QVERIFY(hasTokenKind(line1, TokenKind::Number));
  }

  void testFortranLexicalFallbackTokens() {
    BufferEngine buf(
        "! Fortran halo exchange\n"
        "program stencil\n"
        "  integer :: n = 128\n"
        "  print *, 'done'\n"
        "end program\n");
    EditorViewport vp(&buf);

    TreeSitterService svc;
    QSignalSpy spy(&svc, &TreeSitterService::highlightBatchApplied);
    svc.set_language(EditorLanguage::Fortran);
    svc.attach(&buf, &vp);
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 2000);

    QVERIFY(hasTokenKind(svc.spans_for_line(0), TokenKind::Comment));
    QVERIFY(hasTokenKind(svc.spans_for_line(1), TokenKind::Keyword));
    QVERIFY(hasTokenKind(svc.spans_for_line(2), TokenKind::Number));
    QVERIFY(hasTokenKind(svc.spans_for_line(3), TokenKind::String));
  }

  void testLuaLexicalFallbackTokens() {
    BufferEngine buf(
        "-- lua visualizer comment\n"
        "local tag = \"gridlock\"\n"
        "local count = 64\n"
        "return count\n");
    EditorViewport vp(&buf);

    TreeSitterService svc;
    QSignalSpy spy(&svc, &TreeSitterService::highlightBatchApplied);
    svc.set_language(EditorLanguage::Lua);
    svc.attach(&buf, &vp);
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 2000);

    QVERIFY(hasTokenKind(svc.spans_for_line(0), TokenKind::Comment));
    QVERIFY(hasTokenKind(svc.spans_for_line(1), TokenKind::Keyword));
    QVERIFY(hasTokenKind(svc.spans_for_line(1), TokenKind::String));
    QVERIFY(hasTokenKind(svc.spans_for_line(2), TokenKind::Number));
  }

  void testX86AndArmv8AssemblyLexicalFallbackTokens() {
    BufferEngine buf(
        "; x86-64 prologue\n"
        "mov %rax, $0x10 ; load imm\n"
        "add x0, x1, #42 // armv8 add\n"
        ".asciz \"hello\"\n");
    EditorViewport vp(&buf);

    TreeSitterService svc;
    QSignalSpy spy(&svc, &TreeSitterService::highlightBatchApplied);
    svc.set_language(EditorLanguage::Assembly);
    svc.attach(&buf, &vp);
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 2000);

    QVERIFY(hasTokenKind(svc.spans_for_line(0), TokenKind::Comment));
    const auto x86Line = svc.spans_for_line(1);
    QVERIFY(hasTokenKind(x86Line, TokenKind::Keyword));
    QVERIFY(hasTokenKind(x86Line, TokenKind::Register));
    QVERIFY(hasTokenKind(x86Line, TokenKind::Number));
    QVERIFY(hasTokenKind(x86Line, TokenKind::Comment));

    const auto armLine = svc.spans_for_line(2);
    QVERIFY(hasTokenKind(armLine, TokenKind::Keyword));
    QVERIFY(hasTokenKind(armLine, TokenKind::Register));
    QVERIFY(hasTokenKind(armLine, TokenKind::Number));
    QVERIFY(hasTokenKind(armLine, TokenKind::Comment));

    const auto strLine = svc.spans_for_line(3);
    QVERIFY(hasTokenKind(strLine, TokenKind::Preprocessor));
    QVERIFY(hasTokenKind(strLine, TokenKind::String));
  }
};

QTEST_MAIN(TestSyntaxHighlighting)
#include "test_syntax_highlighting.moc"
