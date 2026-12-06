/**
 * @file test_split_syntax_highlighting.cpp
 * @brief Offscreen Qt6 regression tests ensuring per-buffer syntax highlighting in
 *        `TreeSitterService` and `EditorViewport::layout_cache()` is strictly isolated across
 *        split panes, focus switches, font/tab-width updates, and unsupported (`PlainText`) files.
 */

#include "core/managers/ThemeManager.hpp"
#include "services/editor/TreeSitterService.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/editor/EditorViewport.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

#include <QApplication>
#include <QFile>
#include <QFont>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <array>
#include <string>

namespace {

using gridlock::services::editor::EditorLanguage;
using gridlock::ui::EditorTabManager;
using gridlock::ui::SourceCodeView;

const char* kInspectionDemoCpp =
    "#include <mpi.h>\n"
    "// rank entry point\n"
    "int launch_rank(size_t count) {\n"
    "  const char* tag = \"grid\";\n"
    "  return 42;\n"
    "}\n";

const char* kGitModulesContent =
    "[submodule \"external/Qt-Advanced-Stylesheets\"]\n"
    "\tpath = external/Qt-Advanced-Stylesheets\n"
    "\turl = https://github.com/githubuser0xFFFF/Qt-Advanced-Stylesheets.git\n";

bool writeTextFile(const QString& path, const char* content) {
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) return false;
  return f.write(content) >= 0;
}

std::array<qsizetype, 5> snapshotCppFormatCounts(const SourceCodeView* view) {
  std::array<qsizetype, 5> counts{};
  if (!view || !view->editorViewport()) return counts;
  const auto& cache = view->editorViewport()->layout_cache();
  for (size_t ln = 0; ln < counts.size(); ++ln) {
    counts[ln] = cache.line_formats(ln).size();
  }
  return counts;
}

class SplitSyntaxHighlightingTests : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase() {
    // Apply the real application stylesheet so QTabWidget::setStyleSheet() re-polishes
    // descendant SourceCodeViews exactly as in a live GridLock session.
    qApp->setStyleSheet(QStringLiteral("QWidget { font-family: 'Sans Serif'; font-size: 10pt; }"));
  }

  void testSplitWithUnsupportedFilePreservesCppHighlighting() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString cppPath = tmpDir.filePath(QStringLiteral("inspection_demo.cpp"));
    const QString gitModulesPath = tmpDir.filePath(QStringLiteral(".gitmodules"));
    QVERIFY(writeTextFile(cppPath, kInspectionDemoCpp));
    QVERIFY(writeTextFile(gitModulesPath, kGitModulesContent));

    EditorTabManager mgr;
    mgr.resize(1280, 720);
    mgr.show();
    QVERIFY(QTest::qWaitForWindowExposed(&mgr));

    SourceCodeView* cppView = mgr.openFile(cppPath);
    QVERIFY(cppView != nullptr);
    QVERIFY(cppView->treeSitterService() != nullptr);
    QVERIFY(cppView->editorViewport() != nullptr);
    QCOMPARE(cppView->treeSitterService()->language(), EditorLanguage::Cpp);

    QTRY_VERIFY_WITH_TIMEOUT(
        cppView->treeSitterService()->last_applied_revision() == cppView->bufferEngine().revision() &&
            !cppView->editorViewport()->layout_cache().line_formats(0).isEmpty() &&
            !cppView->editorViewport()->layout_cache().line_formats(2).isEmpty() &&
            !cppView->editorViewport()->layout_cache().line_formats(3).isEmpty() &&
            !cppView->editorViewport()->layout_cache().line_formats(4).isEmpty(),
        2500);

    const auto baselineFormats = snapshotCppFormatCounts(cppView);
    for (size_t ln = 0; ln < baselineFormats.size(); ++ln) {
      QVERIFY2(baselineFormats[ln] > 0,
               qPrintable(QStringLiteral("Expected baseline C++ formats on line %1").arg(ln)));
    }

    // Open an unsupported extension (.gitmodules -> PlainText) in the adjacent split pane.
    SourceCodeView* gitView = mgr.openFileInSplit(gitModulesPath, Qt::Horizontal);
    QVERIFY(gitView != nullptr);
    QVERIFY(gitView->treeSitterService() != nullptr);
    QCOMPARE(gitView->treeSitterService()->language(), EditorLanguage::PlainText);

    QTRY_COMPARE_WITH_TIMEOUT(gitView->treeSitterService()->last_applied_revision(),
                              gitView->bufferEngine().revision(), 2500);
    QCoreApplication::processEvents();

    // Primary C++ buffer must retain 100% of its highlight spans in both service and layout cache.
    QCOMPARE(cppView->treeSitterService()->language(), EditorLanguage::Cpp);
    QCOMPARE(snapshotCppFormatCounts(cppView), baselineFormats);

    // Switch focus back and forth between the two split panes and edit .gitmodules.
    cppView->setFocus();
    QCoreApplication::processEvents();
    QCOMPARE(snapshotCppFormatCounts(cppView), baselineFormats);

    gitView->setFocus();
    QCoreApplication::processEvents();
    gitView->bufferEngine().set_cursor(gitView->bufferEngine().byte_length());
    gitView->bufferEngine().insert_text("# extra comment\n");
    QTRY_COMPARE_WITH_TIMEOUT(gitView->treeSitterService()->last_applied_revision(),
                              gitView->bufferEngine().revision(), 2500);
    QCoreApplication::processEvents();

    QCOMPARE(cppView->treeSitterService()->language(), EditorLanguage::Cpp);
    QCOMPARE(snapshotCppFormatCounts(cppView), baselineFormats);
    QVERIFY(gitView->editorViewport()->layout_cache().line_formats(0).isEmpty());
  }

  void testSplitSameBufferPreservesBothPanesHighlighting() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString cppPath = tmpDir.filePath(QStringLiteral("inspection_demo.cpp"));
    QVERIFY(writeTextFile(cppPath, kInspectionDemoCpp));

    EditorTabManager mgr;
    mgr.resize(1280, 720);
    mgr.show();
    QVERIFY(QTest::qWaitForWindowExposed(&mgr));

    SourceCodeView* primaryView = mgr.openFile(cppPath);
    QVERIFY(primaryView != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(
        primaryView->treeSitterService()->last_applied_revision() ==
                primaryView->bufferEngine().revision() &&
            !primaryView->editorViewport()->layout_cache().line_formats(2).isEmpty(),
        2500);
    const auto baselineFormats = snapshotCppFormatCounts(primaryView);

    mgr.splitEditor(Qt::Horizontal);
    SourceCodeView* secondaryView = mgr.secondaryEditorView();
    QVERIFY(secondaryView != nullptr);
    QVERIFY(secondaryView != primaryView);
    QCOMPARE(secondaryView->treeSitterService()->language(), EditorLanguage::Cpp);

    QTRY_VERIFY_WITH_TIMEOUT(
        secondaryView->treeSitterService()->last_applied_revision() ==
                secondaryView->bufferEngine().revision() &&
            !secondaryView->editorViewport()->layout_cache().line_formats(2).isEmpty(),
        2500);
    QCoreApplication::processEvents();

    QCOMPARE(snapshotCppFormatCounts(primaryView), baselineFormats);
    QCOMPARE(snapshotCppFormatCounts(secondaryView), baselineFormats);

    // Toggle focus between panes; neither pane may lose its cached syntax formats.
    primaryView->setFocus();
    QCoreApplication::processEvents();
    secondaryView->setFocus();
    QCoreApplication::processEvents();

    QCOMPARE(snapshotCppFormatCounts(primaryView), baselineFormats);
    QCOMPARE(snapshotCppFormatCounts(secondaryView), baselineFormats);
  }

  void testFontAndTabWidthChangesPreserveHighlightFormats() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString cppPath = tmpDir.filePath(QStringLiteral("inspection_demo.cpp"));
    QVERIFY(writeTextFile(cppPath, kInspectionDemoCpp));

    EditorTabManager mgr;
    mgr.resize(1280, 720);
    mgr.show();
    QVERIFY(QTest::qWaitForWindowExposed(&mgr));

    SourceCodeView* cppView = mgr.openFile(cppPath);
    QVERIFY(cppView != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(
        cppView->treeSitterService()->last_applied_revision() == cppView->bufferEngine().revision() &&
            !cppView->editorViewport()->layout_cache().line_formats(2).isEmpty(),
        2500);
    const auto baselineFormats = snapshotCppFormatCounts(cppView);

    QFont biggerFont = cppView->font();
    biggerFont.setPointSize(biggerFont.pointSize() + 2);
    cppView->setFont(biggerFont);
    cppView->setTabWidth(8);
    QCoreApplication::processEvents();

    QCOMPARE(snapshotCppFormatCounts(cppView), baselineFormats);
  }
};

}  // namespace

QTEST_MAIN(SplitSyntaxHighlightingTests)
#include "test_split_syntax_highlighting.moc"
