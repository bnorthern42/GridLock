/**
 * @file test_code_folding.cpp
 * @brief Headless core unit tests for C/C++ and Fortran fold-region detection in SourceCodeFoldEngine.
 */

#include <QObject>
#include <QtTest/QtTest>

#include "core/utils/SourceCodeFoldEngine.hpp"

using gridlock::core::utils::FoldLanguage;
using gridlock::core::utils::FoldRegion;
using gridlock::core::utils::SourceCodeFoldEngine;

class TestCodeFolding : public QObject {
  Q_OBJECT

 private slots:
  void testCppAndFortranFoldRanges();
};

namespace {

bool hasRegion(const QVector<FoldRegion>& regions, int startLine, int endLine) {
  for (const FoldRegion& r : regions) {
    if (r.startLine == startLine && r.endLine == endLine) return true;
  }
  return false;
}

}  // namespace

void TestCodeFolding::testCppAndFortranFoldRanges() {
  // 1. C/C++ brace blocks, #region/#endregion, raw strings, string/char literals, and comments.
  const QString cppSrc = QStringLiteral(
      "namespace solver {\n"                              // 1
      "// comment with fake brace {\n"                    // 2
      "/* block comment\n"                                // 3
      "   with fake { and } braces */\n"                  // 4
      "#region Halo Exchange\n"                           // 5
      "class Grid {\n"                                    // 6
      "public:\n"                                         // 7
      "  void step(int n) {\n"                            // 8
      "    const char* s = \"not a brace { }\";\n"        // 9
      "    const char c = '{';\n"                         // 10
      "    const char* raw = R\"delim(\n"                 // 11
      "      } fake raw brace {\n"                        // 12
      "    )delim\";\n"                                   // 13
      "    #pragma omp parallel for\n"                    // 14
      "    for (int i = 0; i < n; ++i) {\n"               // 15
      "      if (i > 0) {\n"                              // 16
      "        ++n;\n"                                    // 17
      "      }\n"                                         // 18
      "    }\n"                                           // 19
      "  }\n"                                             // 20
      "};\n"                                              // 21
      "#endregion\n"                                      // 22
      "} // namespace solver\n");                         // 23

  const QVector<FoldRegion> cppRegions =
      SourceCodeFoldEngine::computeFoldRegions(cppSrc, FoldLanguage::Cpp);
  QVERIFY2(hasRegion(cppRegions, 1, 23), "Missing namespace fold [1, 23]");
  QVERIFY2(hasRegion(cppRegions, 5, 22), "Missing #region/#endregion fold [5, 22]");
  QVERIFY2(hasRegion(cppRegions, 6, 21), "Missing class fold [6, 21]");
  QVERIFY2(hasRegion(cppRegions, 8, 20), "Missing function fold [8, 20]");
  QVERIFY2(hasRegion(cppRegions, 15, 19), "Missing for-loop fold [15, 19]");
  QVERIFY2(hasRegion(cppRegions, 16, 18), "Missing if-block fold [16, 18]");
  // Fake braces inside comments/strings/raw strings must not create bogus fold starts.
  for (const FoldRegion& r : cppRegions) {
    QVERIFY2(r.startLine != 2 && r.startLine != 4 && r.startLine != 9 &&
                 r.startLine != 10 && r.startLine != 12,
             qPrintable(QStringLiteral("Spurious fold at line %1").arg(r.startLine)));
  }

  // 2. Fortran case-insensitive block constructs ignoring '!' comments and string literals.
  const QString fortranSrc = QStringLiteral(
      "MODULE stencil_mod\n"                              // 1
      "  IMPLICIT NONE\n"                                 // 2
      "  ! do not fold this comment or if (x) then\n"     // 3
      "CONTAINS\n"                                        // 4
      "  Subroutine relax(n, a)\n"                        // 5
      "    integer, intent(in) :: n\n"                    // 6
      "    real, intent(inout) :: a(:)\n"                 // 7
      "    character(len=32) :: msg = 'if (x) then do'\n" // 8
      "    integer :: i\n"                                // 9
      "    DO i = 1, n\n"                                 // 10
      "      If (a(i) > 0.0) Then\n"                      // 11
      "        select case (i)\n"                         // 12
      "        case (1)\n"                                // 13
      "          a(i) = 1.0\n"                            // 14
      "        end select\n"                              // 15
      "      END IF\n"                                    // 16
      "    end do\n"                                      // 17
      "  End Subroutine relax\n"                          // 18
      "end module stencil_mod\n");                        // 19

  const QVector<FoldRegion> fortRegions =
      SourceCodeFoldEngine::computeFoldRegions(fortranSrc, FoldLanguage::Fortran);
  QVERIFY2(hasRegion(fortRegions, 1, 19), "Missing Fortran MODULE fold [1, 19]");
  QVERIFY2(hasRegion(fortRegions, 5, 18), "Missing Fortran Subroutine fold [5, 18]");
  QVERIFY2(hasRegion(fortRegions, 10, 17), "Missing Fortran DO fold [10, 17]");
  QVERIFY2(hasRegion(fortRegions, 11, 16), "Missing Fortran IF..THEN fold [11, 16]");
  QVERIFY2(hasRegion(fortRegions, 12, 15), "Missing Fortran SELECT CASE fold [12, 15]");
  for (const FoldRegion& r : fortRegions) {
    QVERIFY2(r.startLine != 3 && r.startLine != 8,
             qPrintable(QStringLiteral("Spurious Fortran fold at line %1").arg(r.startLine)));
  }

  // Language auto-detection by extension.
  QCOMPARE(SourceCodeFoldEngine::detectLanguage(QStringLiteral("solver.cpp")), FoldLanguage::Cpp);
  QCOMPARE(SourceCodeFoldEngine::detectLanguage(QStringLiteral("stencil.f90")), FoldLanguage::Fortran);
  QCOMPARE(SourceCodeFoldEngine::detectLanguage(QStringLiteral("notes.txt")), FoldLanguage::PlainText);
}

QTEST_MAIN(TestCodeFolding)
#include "test_code_folding.moc"
