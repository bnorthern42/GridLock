/**
 * @file test_syntax_highlighting.cpp
 * @brief Fast headless QTest suite verifying Fortran (free-form & fixed-form), Nix, and JSON/JSONC
 *        syntax highlighting across all registered dark and light ThemeManager palettes.
 */

#include <cmath>

#include <QColor>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>
#include <QtTest>

#include "../../src/core/managers/ThemeManager.hpp"
#include "../../src/ui/views/editor/EditorSyntaxHighlighter.hpp"

using gridlock::core::managers::ThemeManager;
using gridlock::ui::EditorSyntaxHighlighter;

namespace {

double relLuminance(const QColor& c) {
    auto lin = [](double v) { return (v <= 0.03928) ? (v / 12.92) : std::pow((v + 0.055) / 1.055, 2.4); };
    return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.0722 * lin(c.blueF());
}

double wcagContrast(const QColor& a, const QColor& b) {
    const double la = relLuminance(a);
    const double lb = relLuminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

QColor colorAtToken(const QTextDocument& doc, int blockIdx, const QString& needle) {
    const QTextBlock block = doc.findBlockByNumber(blockIdx);
    if (!block.isValid() || !block.layout()) return {};
    const int pos = block.text().indexOf(needle);
    if (pos < 0) return {};
    const auto formats = block.layout()->formats();
    for (const QTextLayout::FormatRange& range : formats) {
        if (pos >= range.start && pos < range.start + range.length) {
            if (range.format.hasProperty(QTextFormat::ForegroundBrush)) {
                return range.format.foreground().color();
            }
        }
    }
    return {};
}

}  // namespace

class TestSyntaxHighlighting : public QObject {
    Q_OBJECT

private slots:
    void testFortranFreeAndFixedFormHighlighting() {
        QCOMPARE(EditorSyntaxHighlighter::detectLanguageForFile(QStringLiteral("stencil.f90")),
                 EditorSyntaxHighlighter::LanguageMode::Fortran);
        QCOMPARE(EditorSyntaxHighlighter::detectLanguageForFile(QStringLiteral("solver.F08")),
                 EditorSyntaxHighlighter::LanguageMode::Fortran);
        QCOMPARE(EditorSyntaxHighlighter::detectLanguageForFile(QStringLiteral("legacy.f")),
                 EditorSyntaxHighlighter::LanguageMode::Fortran);
        QCOMPARE(EditorSyntaxHighlighter::detectLanguageForFile(QStringLiteral("macro.fpp")),
                 EditorSyntaxHighlighter::LanguageMode::Fortran);

        // Free-form Fortran 90/2008 with !$omp directive, types, intrinsics, logical ops, numbers, strings, ! comments.
        QTextDocument doc;
        doc.setPlainText(QStringLiteral(
            "program mpi_stencil\n"
            "  implicit none\n"
            "  !$omp parallel do default(shared)\n"
            "  real(8), parameter :: dt = 1.0d-8 ! time step\n"
            "  integer :: n = 42_int64\n"
            "  logical :: ok = .true. .and. .not. .false.\n"
            "  call mpi_allreduce(dt, n)\n"
            "  print *, 'done'\n"
            "end program mpi_stencil\n"));
        EditorSyntaxHighlighter hl(&doc);
        hl.setFilePath(QStringLiteral("stencil.f90"));

        const QColor kwColor = colorAtToken(doc, 0, QStringLiteral("program"));
        const QColor ompColor = colorAtToken(doc, 2, QStringLiteral("!$omp"));
        const QColor typeColor = colorAtToken(doc, 3, QStringLiteral("real"));
        const QColor numColor = colorAtToken(doc, 3, QStringLiteral("1.0d-8"));
        const QColor commentColor = colorAtToken(doc, 3, QStringLiteral("! time step"));
        const QColor opColor = colorAtToken(doc, 5, QStringLiteral(".true."));
        const QColor mpiColor = colorAtToken(doc, 6, QStringLiteral("mpi_allreduce"));
        const QColor strColor = colorAtToken(doc, 7, QStringLiteral("'done'"));

        QVERIFY(kwColor.isValid());
        QVERIFY(ompColor.isValid());
        QVERIFY(typeColor.isValid());
        QVERIFY(numColor.isValid());
        QVERIFY(commentColor.isValid());
        QVERIFY(opColor.isValid());
        QVERIFY(mpiColor.isValid());
        QVERIFY(strColor.isValid());
        QVERIFY(kwColor != commentColor);
        QVERIFY(strColor != numColor);
        QVERIFY(ompColor != commentColor);

        // Fixed-form Fortran (.f): column-1 'C' and '*' lines are comments; in .f90 they are code.
        QTextDocument fixedDoc;
        fixedDoc.setPlainText(QStringLiteral(
            "C     Fixed-form comment line\n"
            "*     Asterisk comment line\n"
            "      INTEGER X\n"));
        EditorSyntaxHighlighter fixedHl(&fixedDoc);
        fixedHl.setFilePath(QStringLiteral("legacy.f"));
        QCOMPARE(colorAtToken(fixedDoc, 0, QStringLiteral("Fixed-form")), commentColor);
        QCOMPARE(colorAtToken(fixedDoc, 1, QStringLiteral("Asterisk")), commentColor);
        QVERIFY(colorAtToken(fixedDoc, 2, QStringLiteral("INTEGER")).isValid());
    }

    void testNixHighlightingIncludingMultilineState() {
        QCOMPARE(EditorSyntaxHighlighter::detectLanguageForFile(QStringLiteral("flake.nix")),
                 EditorSyntaxHighlighter::LanguageMode::Nix);

        QTextDocument doc;
        doc.setPlainText(QStringLiteral(
            "{ pkgs, lib, ... }:\n"
            "let\n"
            "  /* multi-line\n"
            "     block comment */\n"
            "  src = ./src;\n"
            "  msg = \"hello ${pkgs.meson}\";\n"
            "  script = ''\n"
            "    echo ${lib.version}\n"
            "  '';\n"
            "in\n"
            "pkgs.stdenv.mkDerivation { name = \"demo\"; buildInputs = [ true 42 ]; } # tail\n"));
        EditorSyntaxHighlighter hl(&doc);
        hl.setFilePath(QStringLiteral("flake.nix"));

        const QColor kwColor = colorAtToken(doc, 1, QStringLiteral("let"));
        const QColor cmt1 = colorAtToken(doc, 2, QStringLiteral("multi-line"));
        const QColor cmt2 = colorAtToken(doc, 3, QStringLiteral("block comment"));
        const QColor pathColor = colorAtToken(doc, 4, QStringLiteral("./src"));
        const QColor strColor = colorAtToken(doc, 5, QStringLiteral("hello"));
        const QColor interpColor = colorAtToken(doc, 5, QStringLiteral("${pkgs.meson}"));
        const QColor heredocColor = colorAtToken(doc, 7, QStringLiteral("echo"));
        const QColor builtinColor = colorAtToken(doc, 10, QStringLiteral("mkDerivation"));
        const QColor numColor = colorAtToken(doc, 10, QStringLiteral("42"));
        const QColor hashComment = colorAtToken(doc, 10, QStringLiteral("# tail"));

        QVERIFY(kwColor.isValid());
        QVERIFY(cmt1.isValid());
        QCOMPARE(cmt1, cmt2);
        QVERIFY(pathColor.isValid());
        QVERIFY(strColor.isValid());
        QVERIFY(interpColor.isValid());
        QVERIFY(interpColor != strColor);
        QCOMPARE(heredocColor, strColor);
        QVERIFY(builtinColor.isValid());
        QVERIFY(numColor.isValid());
        QCOMPARE(hashComment, cmt1);
    }

    void testJsonAndJsoncHighlighting() {
        QCOMPARE(EditorSyntaxHighlighter::detectLanguageForFile(QStringLiteral("compile_commands.json")),
                 EditorSyntaxHighlighter::LanguageMode::Json);
        QCOMPARE(EditorSyntaxHighlighter::detectLanguageForFile(QStringLiteral("settings.jsonc")),
                 EditorSyntaxHighlighter::LanguageMode::Json);

        QTextDocument doc;
        doc.setPlainText(QStringLiteral(
            "{\n"
            "  // JSONC line comment\n"
            "  \"compiler\": \"/usr/bin/mpicxx\\n\\u0041\",\n"
            "  \"ranks\": -42,\n"
            "  \"tol\": 1e-9,\n"
            "  \"enabled\": true,\n"
            "  \"extra\": null\n"
            "}\n"));
        EditorSyntaxHighlighter hl(&doc);
        hl.setFilePath(QStringLiteral("settings.jsonc"));

        const QColor cmtColor = colorAtToken(doc, 1, QStringLiteral("JSONC"));
        const QColor keyColor = colorAtToken(doc, 2, QStringLiteral("\"compiler\""));
        const QColor valColor = colorAtToken(doc, 2, QStringLiteral("/usr/bin/mpicxx"));
        const QColor escColor = colorAtToken(doc, 2, QStringLiteral("\\u0041"));
        const QColor numColor = colorAtToken(doc, 3, QStringLiteral("-42"));
        const QColor sciColor = colorAtToken(doc, 4, QStringLiteral("1e-9"));
        const QColor boolColor = colorAtToken(doc, 5, QStringLiteral("true"));
        const QColor nullColor = colorAtToken(doc, 6, QStringLiteral("null"));

        QVERIFY(cmtColor.isValid());
        QVERIFY(keyColor.isValid());
        QVERIFY(valColor.isValid());
        QVERIFY(escColor.isValid());
        QVERIFY(keyColor != valColor);
        QVERIFY(escColor != valColor);
        QVERIFY(numColor.isValid());
        QCOMPARE(numColor, sciColor);
        QVERIFY(boolColor.isValid());
        QCOMPARE(boolColor, nullColor);
    }

    void testAllRegisteredDarkAndLightThemesMeetWcagContrast() {
        auto& tm = ThemeManager::instance();
        const QString prevTheme = tm.activeThemeId();
        const QStringList themes = tm.availableThemeIds();
        QVERIFY(themes.size() >= 10);

        QTextDocument doc;
        doc.setPlainText(QStringLiteral(
            "{\n"
            "  \"compiler\": \"mpicxx\",\n"
            "  \"ranks\": 4,\n"
            "  \"enabled\": true\n"
            "}\n"));
        EditorSyntaxHighlighter hl(&doc);
        hl.setFilePath(QStringLiteral("launch.json"));

        for (const QString& themeId : themes) {
            tm.applyTheme(themeId);
            hl.reloadStyle();

            const auto pal = ThemeManager::activePalette();
            const QColor bg(pal.canvasHex);
            const QColor keyC = colorAtToken(doc, 1, QStringLiteral("\"compiler\""));
            const QColor strC = colorAtToken(doc, 1, QStringLiteral("\"mpicxx\""));
            const QColor numC = colorAtToken(doc, 2, QStringLiteral("4"));
            const QColor kwC = colorAtToken(doc, 3, QStringLiteral("true"));

            QVERIFY2(keyC.isValid() && strC.isValid() && numC.isValid() && kwC.isValid(),
                     qPrintable(QStringLiteral("Missing syntax colors for theme %1").arg(themeId)));
            QVERIFY2(wcagContrast(keyC, bg) >= 4.5,
                     qPrintable(QStringLiteral("Theme %1 key contrast %.2f < 4.5").arg(themeId)));
            QVERIFY2(wcagContrast(strC, bg) >= 4.5,
                     qPrintable(QStringLiteral("Theme %1 string contrast < 4.5").arg(themeId)));
            QVERIFY2(wcagContrast(numC, bg) >= 4.5,
                     qPrintable(QStringLiteral("Theme %1 number contrast < 4.5").arg(themeId)));
            QVERIFY2(wcagContrast(kwC, bg) >= 4.5,
                     qPrintable(QStringLiteral("Theme %1 keyword contrast < 4.5").arg(themeId)));
        }

        if (!prevTheme.isEmpty()) tm.applyTheme(prevTheme);
    }

    void testAssemblyExtensionDetectionAndX86Armv8Highlighting() {
        for (const QString& path : {QStringLiteral("kernel.s"), QStringLiteral("boot.S"),
                                    QStringLiteral("simd.asm"), QStringLiteral("macros.inc")}) {
            QVERIFY2(EditorSyntaxHighlighter::detectLanguageForFile(path) !=
                         EditorSyntaxHighlighter::LanguageMode::PlainText,
                     qPrintable(QStringLiteral("%1 must not fall back to PlainText").arg(path)));
        }

        // 1. x86 / x86-64 (Intel & AT&T) + directives, labels, comments, multi-line /* ... */.
        QTextDocument x86Doc;
        x86Doc.setPlainText(QStringLiteral(
            "#include <asm/unistd.h>\n"
            ".section .text\n"
            ".globl main\n"
            "main:\n"
            "  movq $0x10, %rax ; AT&T comment\n"
            "  vmovapd zmm31, [rbp + r15*8 + 0xdeadbeef] // Intel AVX-512\n"
            "  cmovne eax, 0ffh # hash comment\n"
            "  /* multi-line start\n"
            "     still inside comment: mov rax, rbx\n"
            "  */\n"
            ".Lloop:\n"
            "  syscall\n"
            "  ret\n"
            "1:\n"
            "  dq 0x1234\n"));
        EditorSyntaxHighlighter x86Hl(&x86Doc);
        x86Hl.setFilePath(QStringLiteral("kernel.S"));

        const QColor ppColor = colorAtToken(x86Doc, 0, QStringLiteral("#include"));
        const QColor dirColor = colorAtToken(x86Doc, 1, QStringLiteral(".section"));
        const QColor lblColor = colorAtToken(x86Doc, 3, QStringLiteral("main:"));
        const QColor mnemColor = colorAtToken(x86Doc, 4, QStringLiteral("movq"));
        const QColor immAttColor = colorAtToken(x86Doc, 4, QStringLiteral("$0x10"));
        const QColor regAttColor = colorAtToken(x86Doc, 4, QStringLiteral("%rax"));
        const QColor cmtSemiColor = colorAtToken(x86Doc, 4, QStringLiteral("; AT&T"));
        const QColor avxMnemColor = colorAtToken(x86Doc, 5, QStringLiteral("vmovapd"));
        const QColor zmmColor = colorAtToken(x86Doc, 5, QStringLiteral("zmm31"));
        const QColor r15Color = colorAtToken(x86Doc, 5, QStringLiteral("r15"));
        const QColor hexColor = colorAtToken(x86Doc, 5, QStringLiteral("0xdeadbeef"));
        const QColor cmtSlashColor = colorAtToken(x86Doc, 5, QStringLiteral("// Intel"));
        const QColor hexHColor = colorAtToken(x86Doc, 6, QStringLiteral("0ffh"));
        const QColor cmtHashColor = colorAtToken(x86Doc, 6, QStringLiteral("# hash"));
        const QColor blkCmtInside = colorAtToken(x86Doc, 8, QStringLiteral("mov"));
        const QColor localLblColor = colorAtToken(x86Doc, 10, QStringLiteral(".Lloop:"));
        const QColor afterBlkMnem = colorAtToken(x86Doc, 11, QStringLiteral("syscall"));
        const QColor numLblColor = colorAtToken(x86Doc, 13, QStringLiteral("1:"));
        const QColor nasmDirColor = colorAtToken(x86Doc, 14, QStringLiteral("dq"));

        QVERIFY(ppColor.isValid() && dirColor.isValid() && lblColor.isValid());
        QVERIFY(mnemColor.isValid() && avxMnemColor == mnemColor && afterBlkMnem == mnemColor);
        QVERIFY(regAttColor.isValid() && zmmColor == regAttColor && r15Color == regAttColor);
        QVERIFY(immAttColor.isValid() && hexColor == immAttColor && hexHColor == immAttColor);
        QVERIFY(cmtSemiColor.isValid() && cmtSlashColor == cmtSemiColor && cmtHashColor == cmtSemiColor);
        QVERIFY(ppColor != cmtHashColor);
        QCOMPARE(blkCmtInside, cmtSemiColor);
        QVERIFY(afterBlkMnem != cmtSemiColor);
        QCOMPARE(localLblColor, lblColor);
        QCOMPARE(numLblColor, lblColor);
        QCOMPARE(nasmDirColor, dirColor);

        // 2. ARMv8 / AArch64 mnemonics, registers, and #-prefixed immediates.
        QTextDocument armDoc;
        armDoc.setPlainText(QStringLiteral(
            ".p2align 4\n"
            "  adrp x0, main\n"
            "  movz x30, #0x10\n"
            "  stp fp, lr, [sp, #-16]!\n"
            "  b.eq .Ldone\n"
            "  mrs x1, tpidr_el0\n"
            "  fadd v31.4s, v0.4s, v1.4s\n"
            "  cbnz wzr, .Ldone\n"));
        EditorSyntaxHighlighter armHl(&armDoc);
        armHl.setFilePath(QStringLiteral("aarch64.s"));

        const QColor armDir = colorAtToken(armDoc, 0, QStringLiteral(".p2align"));
        const QColor armAdrp = colorAtToken(armDoc, 1, QStringLiteral("adrp"));
        const QColor armX0 = colorAtToken(armDoc, 1, QStringLiteral("x0"));
        const QColor armMovz = colorAtToken(armDoc, 2, QStringLiteral("movz"));
        const QColor armImmHex = colorAtToken(armDoc, 2, QStringLiteral("#0x10"));
        const QColor armStp = colorAtToken(armDoc, 3, QStringLiteral("stp"));
        const QColor armFp = colorAtToken(armDoc, 3, QStringLiteral("fp"));
        const QColor armImmNeg = colorAtToken(armDoc, 3, QStringLiteral("#-16"));
        const QColor armBeq = colorAtToken(armDoc, 4, QStringLiteral("b.eq"));
        const QColor armTpidr = colorAtToken(armDoc, 5, QStringLiteral("tpidr_el0"));
        const QColor armFadd = colorAtToken(armDoc, 6, QStringLiteral("fadd"));
        const QColor armV31 = colorAtToken(armDoc, 6, QStringLiteral("v31"));
        const QColor armWzr = colorAtToken(armDoc, 7, QStringLiteral("wzr"));

        QVERIFY(armDir.isValid() && armAdrp.isValid() && armMovz == armAdrp && armStp == armAdrp &&
                armBeq == armAdrp && armFadd == armAdrp);
        QVERIFY(armX0.isValid() && armFp == armX0 && armTpidr == armX0 && armV31 == armX0 && armWzr == armX0);
        QVERIFY(armImmHex.isValid() && armImmNeg == armImmHex);
        QVERIFY(armImmHex != cmtHashColor);
    }
};

QTEST_MAIN(TestSyntaxHighlighting)
#include "test_syntax_highlighting.moc"
