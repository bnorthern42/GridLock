/**
 * @file test_source_code_view_cutover.cpp
 * @brief Offscreen Qt6 cutover tests verifying `SourceCodeView` runs on `BufferEngine`,
 *        `EditorViewport`, `EditorController`, `EditorGutter`, and `TreeSitterService`
 *        with zero `QPlainTextEdit` inheritance (Milestone 3B-1).
 */

#include "core/execution_control/EventPointRegistry.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/lsp/ClangdLspClient.hpp"
#include "core/lsp/GpuSdkDetector.hpp"
#include "core/lsp/WorkspaceEditApplier.hpp"
#include "core/managers/ConfigManager.hpp"
#include "ui/dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/CodeDiagnosticsPanel.hpp"
#include "ui/views/editor/LspCodeActionPopup.hpp"
#include "ui/views/editor/LspDiagnosticHoverCard.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/widgets/explorer/InlineFindBar.hpp"

#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTextDocument>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QtTest/QtTest>

#include <optional>
#include <type_traits>

namespace {

using gridlock::ui::SourceCodeView;
using gridlock::ui::editor::EditorViewport;
using gridlock::ui::editor::RankLocation;

class SourceCodeViewCutoverTests : public QObject {
  Q_OBJECT

 private slots:
  void testFileLoadMultiCursorCtrlDDirtyStateAndUndoRedo() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString cppPath = tmpDir.filePath(QStringLiteral("kernel.cpp"));
    {
      QFile f(cppPath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write(
          "#include <cstddef>\n"
          "int step_val = 1;\n"
          "int next_val = step_val + 2;\n");
    }

    SourceCodeView view;
    view.resize(720, 420);
    view.show();

    // Verify QPlainTextEdit and QTextDocument mirror are retired from SourceCodeView!
    QVERIFY2(qobject_cast<QPlainTextEdit*>(&view) == nullptr,
             "SourceCodeView must no longer inherit QPlainTextEdit");
    QVERIFY2(view.findChildren<QTextDocument*>().isEmpty(),
             "SourceCodeView must not own a QTextDocument mirror");
    QVERIFY(view.findChild<EditorViewport*>() != nullptr);

    QFile rf(cppPath);
    QVERIFY(rf.open(QIODevice::ReadOnly | QIODevice::Text));
    view.setCurrentFile(cppPath);
    view.setSourceCode(QString::fromUtf8(rf.readAll()));
    QVERIFY(!view.isModified());

    QSignalSpy modSpy(&view, &SourceCodeView::modificationStateChanged);

    // Place cursor on first "step_val" (line 2), press Ctrl+D twice to select both occurrences,
    // and type "rank_id" simultaneously across both carets!
    view.goToLine(2);
    QTest::keyClick(&view, Qt::Key_Right, Qt::ControlModifier);  // after "int"
    QTest::keyClick(&view, Qt::Key_Right);                       // on "step_val"
    QTest::keyClick(&view, Qt::Key_D, Qt::ControlModifier);
    QTest::keyClick(&view, Qt::Key_D, Qt::ControlModifier);
    QTest::keyClicks(&view, QStringLiteral("rank_id"));

    QVERIFY(view.isModified());
    QVERIFY(modSpy.count() >= 1);
    QVERIFY(view.toPlainText().contains(QStringLiteral("int rank_id = 1;")));
    QVERIFY(view.toPlainText().contains(QStringLiteral("int next_val = rank_id + 2;")));

    // Undo restores "step_val" at both locations; Redo re-applies "rank_id"!
    QTest::keyClick(&view, Qt::Key_Z, Qt::ControlModifier);
    QVERIFY(view.toPlainText().contains(QStringLiteral("int step_val = 1;")));
    QVERIFY(view.toPlainText().contains(QStringLiteral("int next_val = step_val + 2;")));

    QTest::keyClick(&view, Qt::Key_Y, Qt::ControlModifier);
    QVERIFY(view.toPlainText().contains(QStringLiteral("int rank_id = 1;")));
    QVERIFY(view.toPlainText().contains(QStringLiteral("int next_val = rank_id + 2;")));
  }

  void testLargeBuffer50kLinesMultiCursorUndoRedoAndNoShadowDoc() {
    constexpr int kLines = 55000;
    QString bigBuf;
    bigBuf.reserve(kLines * 34);
    for (int i = 1; i <= kLines; ++i) {
      if (i == 25000 || i == 25001) {
        bigBuf += QStringLiteral("double target_sym = %1.0;\n").arg(i);
      } else {
        bigBuf += QStringLiteral("int row_%1 = %1;\n").arg(i);
      }
    }

    SourceCodeView view;
    view.resize(760, 440);
    view.setCurrentFile(QStringLiteral("/tmp/large_55k.cpp"));
    view.setSourceCode(bigBuf);
    view.show();

    // Native LineWrapMode enum (zero QPlainTextEdit dependency) and zero QTextDocument mirror.
    view.setLineWrapMode(SourceCodeView::NoWrap);
    QCOMPARE(view.lineWrapMode(), SourceCodeView::NoWrap);
    QVERIFY2(view.findChildren<QTextDocument*>().isEmpty(),
             "SourceCodeView must hold zero QTextDocument shadow mirrors");
    QVERIFY(view.lineCount() >= kLines);

    // Jump to line 25000, multi-cursor select both "target_sym" occurrences via Ctrl+D,
    // replace with "edited_sym", then verify Undo/Redo.
    view.goToLine(25000);
    QCOMPARE(view.currentLineNumber(), 25000);
    QTest::keyClick(&view, Qt::Key_Right, Qt::ControlModifier);  // after "double"
    QTest::keyClick(&view, Qt::Key_Right);                       // on "target_sym"
    QTest::keyClick(&view, Qt::Key_D, Qt::ControlModifier);
    QTest::keyClick(&view, Qt::Key_D, Qt::ControlModifier);
    QTest::keyClicks(&view, QStringLiteral("edited_sym"));

    QVERIFY(view.isModified());
    QCOMPARE(QString::fromStdString(view.bufferEngine().line_text(24999)),
             QStringLiteral("double edited_sym = 25000.0;"));
    QCOMPARE(QString::fromStdString(view.bufferEngine().line_text(25000)),
             QStringLiteral("double edited_sym = 25001.0;"));
    QVERIFY(view.findChildren<QTextDocument*>().isEmpty());

    QTest::keyClick(&view, Qt::Key_Z, Qt::ControlModifier);
    QCOMPARE(QString::fromStdString(view.bufferEngine().line_text(24999)),
             QStringLiteral("double target_sym = 25000.0;"));
    QCOMPARE(QString::fromStdString(view.bufferEngine().line_text(25000)),
             QStringLiteral("double target_sym = 25001.0;"));

    QTest::keyClick(&view, Qt::Key_Y, Qt::ControlModifier);
    QCOMPARE(QString::fromStdString(view.bufferEngine().line_text(24999)),
             QStringLiteral("double edited_sym = 25000.0;"));
    QCOMPARE(QString::fromStdString(view.bufferEngine().line_text(25000)),
             QStringLiteral("double edited_sym = 25001.0;"));
  }

  void testUnifiedAnchorStoreShiftsDiagnosticsGitDiffBreakpointsAndRankPcOnEditAndUndo() {
    QString code;
    for (int i = 1; i <= 12; ++i) {
      code += QStringLiteral("int v%1 = %1;\n").arg(i);
    }
    SourceCodeView view;
    view.resize(720, 420);
    view.setCurrentFile(QStringLiteral("/tmp/unified_anchors.cpp"));
    view.setSourceCode(code);
    view.show();

    view.toggleBreakpoint(5);
    view.set_rank_locations({RankLocation{0, 5, true}});  // 0-based line 5 -> 1-based line 6
    gridlock::core::utils::LspDiagnostic diag;
    diag.line = 7;
    diag.column = 4;
    diag.endColumn = 6;
    diag.severity = 1;
    diag.message = QStringLiteral("unused v7");
    view.setDiagnostics({diag});
    view.setGitLineStates({{8, SourceCodeView::GitLineState::Modified}});

    // Insert 2 lines at line 2 -> all 4 SourceCodeView marker kinds shift by +2!
    const size_t pos = view.bufferEngine().line_range(1).start_byte;
    view.bufferEngine().set_cursor(pos);
    view.bufferEngine().insert_text("// a\n// b\n");

    QVERIFY(view.hasBreakpoint(7));
    QCOMPARE(view.rank_locations().front().line, size_t{7});
    QCOMPARE(view.diagnostics().front().line, 9);
    QCOMPARE(view.gitLineState(10), SourceCodeView::GitLineState::Modified);
    QCOMPARE(view.gitLineState(8), SourceCodeView::GitLineState::Unchanged);

    // Undo restores all 4 marker kinds to their exact original lines!
    QVERIFY(view.bufferEngine().undo());
    QVERIFY(view.hasBreakpoint(5));
    QCOMPARE(view.rank_locations().front().line, size_t{5});
    QCOMPARE(view.diagnostics().front().line, 7);
    QCOMPARE(view.gitLineState(8), SourceCodeView::GitLineState::Modified);
  }

  void testInlineFindBarPieceTableFindAllSelectAllAndAtomicReplaceAll() {
    SourceCodeView view;
    view.resize(760, 440);
    view.setCurrentFile(QStringLiteral("/tmp/find_pt.cpp"));
    // Include 2-byte UTF-8 'φ' so byte offsets differ from UTF-16 code units.
    const std::string src =
        "// φ flux_0\n"
        "double flux_1 = flux_2 + 1.0;\n";
    view.setSourceCode(QString::fromUtf8(src.data(), static_cast<qsizetype>(src.size())));
    view.show();

    // 1. Literal findAll returns exact UTF-8 byte spans on PieceTable.
    const auto litMatches = gridlock::ui::InlineFindBar::findAll(
        view.bufferEngine().piece_table(), QStringLiteral("flux_"), true, false, false);
    QCOMPARE(litMatches.size(), size_t{3});
    // "// φ " is 3 + 2 + 1 = 6 UTF-8 bytes -> "flux_" starts at byte 6.
    QCOMPARE(litMatches[0].first, size_t{6});
    QCOMPARE(litMatches[0].second, size_t{11});

    // 2. Regex findAll returns exact UTF-8 byte spans for flux_\d+.
    const auto reMatches = gridlock::ui::InlineFindBar::findAll(
        view.bufferEngine().piece_table(), QStringLiteral("flux_\\d+"), true, false, true);
    QCOMPARE(reMatches.size(), size_t{3});
    QCOMPARE(view.bufferEngine().slice(reMatches[0].first, reMatches[0].second - reMatches[0].first),
             std::string("flux_0"));
    QCOMPARE(view.bufferEngine().slice(reMatches[1].first, reMatches[1].second - reMatches[1].first),
             std::string("flux_1"));
    QCOMPARE(view.bufferEngine().slice(reMatches[2].first, reMatches[2].second - reMatches[2].first),
             std::string("flux_2"));

    // 3. selectAllMatches populates SelectionSet with all 3 match ranges in one step.
    auto* fb = view.findBar();
    QVERIFY(fb != nullptr);
    fb->openReplaceAndFocus();
    fb->setRegex(true);
    fb->setSearchText(QStringLiteral("flux_\\d+"));
    QCOMPARE(fb->selectAllMatches(), 3);
    QCOMPARE(view.bufferEngine().selections().size(), size_t{3});
    QCOMPARE(view.bufferEngine().selections().ranges()[0].start_byte(), reMatches[0].first);
    QCOMPARE(view.bufferEngine().selections().ranges()[2].end_byte(), reMatches[2].second);

    // 4. replaceAll executes as a single atomic EditHistory transaction: 1 Undo reverts all 3!
    fb->replaceEdit()->setText(QStringLiteral("phi"));
    QCOMPARE(fb->replaceAll(), 3);
    QCOMPARE(view.bufferEngine().text(), std::string("// φ phi\ndouble phi = phi + 1.0;\n"));
    QVERIFY(view.bufferEngine().undo());
    QCOMPARE(view.bufferEngine().text(), src);
  }

  void testGutterDiagnosticClickTogglesBreakpointWithoutCodeActionPopup() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString cppPath = tmpDir.filePath(QStringLiteral("gutter_bp_diag.cpp"));
    const QString src = QStringLiteral(
        "int main(int argc, char** argv) { ();\n"
        "  std::vector<int> values;\n"
        "  return 0;\n"
        "}\n");
    {
      QFile f(cppPath);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write(src.toUtf8());
    }

    SourceCodeView view;
    view.resize(760, 320);
    view.setCurrentFile(cppPath);
    view.setSourceCode(src);
    view.setDiagnostics({
        gridlock::core::utils::LspDiagnostic{
            1, 35, 36, 1, QStringLiteral("expected expression")},
        gridlock::core::utils::LspDiagnostic{
            2, 2, 13, 1, QStringLiteral("no template named 'vector' in namespace 'std'")},
    });

    // Gutter stays exclusively for debugging/structure (never renders LSP lightbulbs).
    QVERIFY(!view.hasCodeActionLightbulbAtLine(1));
    QVERIFY(!view.hasCodeActionLightbulbAtLine(2));

    // Left-clicking the gutter on a line with an active LSP diagnostic must toggle a breakpoint
    // directly without opening LspCodeActionPopup.
    view.show();
    QCoreApplication::processEvents();
    QWidget* gutter = view.editorGutter();
    QVERIFY(gutter != nullptr);
    QVERIFY(!view.hasBreakpoint(1));
    const int clickY = view.lineCursorRect(1).center().y();
    QMouseEvent gutterClick(QEvent::MouseButtonPress, QPointF(8, clickY),
                            gutter->mapToGlobal(QPoint(8, clickY)),
                            Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(gutter, &gutterClick);
    QCoreApplication::processEvents();
    QVERIFY(view.hasBreakpoint(1));
    QVERIFY(!view.codeActionPopup() || !view.codeActionPopup()->isVisible());

    // Hover card still supports token-anchored Quick Fix / Refactor triggers.
    view.showDiagnosticHoverCardAtLine(1, QPoint(180, 180));
    auto* card = view.diagnosticHoverCard();
    QVERIFY(card != nullptr);
    QVERIFY(card->isVisible());
    card->updateActionAvailability(0, 0);
    QVERIFY(!card->quickFixButton()->isEnabled());
    QVERIFY(!card->refactorButton()->isEnabled());
    view.dismissDiagnosticHoverCard();
  }

  void testCodeDiagnosticsPanelAggregationFilteringCloseAndNavigation() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString cppPath = tmpDir.filePath(QStringLiteral("solver.cpp"));
    const QString f90Path = tmpDir.filePath(QStringLiteral("kernel.f90"));
    {
      QFile f1(cppPath);
      QVERIFY(f1.open(QIODevice::WriteOnly));
      f1.write("int main() {\n  std::vector<int> v;\n  return 0;\n}\n");
      QFile f2(f90Path);
      QVERIFY(f2.open(QIODevice::WriteOnly));
      f2.write("program kernel\n  x = 1\nend program\n");
    }

    gridlock::ui::CodeDiagnosticsPanel panel;
    QSignalSpy countsSpy(&panel, &gridlock::ui::CodeDiagnosticsPanel::countsChanged);
    QSignalSpy navSpy(&panel, &gridlock::ui::CodeDiagnosticsPanel::diagnosticActivated);

    panel.setDiagnosticsForFile(
        QStringLiteral("clangd"), cppPath,
        {
            gridlock::core::LspDiagnostic{
                2, 2, 13, 1, QStringLiteral("no template named 'vector' in namespace 'std'")},
            gridlock::core::LspDiagnostic{
                1, 13, 17, 2, QStringLiteral("unused parameter 'argc'")},
        });
    panel.setDiagnosticsForFile(
        QStringLiteral("fortls"), f90Path,
        {
            gridlock::core::LspDiagnostic{2, 2, 3, 3, QStringLiteral("implicit variable hint")},
        });

    QCOMPARE(panel.errorCount(), 1);
    QCOMPARE(panel.warningCount(), 1);
    QCOMPARE(panel.infoHintCount(), 1);
    QCOMPARE(panel.totalCount(), 3);
    QVERIFY(countsSpy.count() >= 2);
    QCOMPARE(panel.visibleDiagnosticRowCount(), 3);

    panel.setSeverityFilter(gridlock::ui::CodeDiagnosticsPanel::SeverityFilter::Errors);
    QCOMPARE(panel.visibleDiagnosticRowCount(), 1);
    panel.setSeverityFilter(gridlock::ui::CodeDiagnosticsPanel::SeverityFilter::Warnings);
    QCOMPARE(panel.visibleDiagnosticRowCount(), 1);
    panel.setSeverityFilter(gridlock::ui::CodeDiagnosticsPanel::SeverityFilter::InfoAndHints);
    QCOMPARE(panel.visibleDiagnosticRowCount(), 1);
    panel.setSeverityFilter(gridlock::ui::CodeDiagnosticsPanel::SeverityFilter::All);
    QCOMPARE(panel.visibleDiagnosticRowCount(), 3);

    auto* filterEdit = panel.findChild<QLineEdit*>(QStringLiteral("codeDiagFilterInput"));
    QVERIFY(filterEdit != nullptr);
    filterEdit->setText(QStringLiteral("vector"));
    QCOMPARE(panel.visibleDiagnosticRowCount(), 1);
    filterEdit->clear();
    QCOMPARE(panel.visibleDiagnosticRowCount(), 3);

    QTreeWidget* tree = panel.treeWidget();
    QVERIFY(tree != nullptr);
    QTreeWidgetItem* firstFileItem = tree->topLevelItem(0);
    QVERIFY(firstFileItem != nullptr && firstFileItem->childCount() >= 1);
    QTreeWidgetItem* diagRow = firstFileItem->child(0);
    auto* quickFixBtn = qobject_cast<QPushButton*>(tree->itemWidget(diagRow, 4));
    QVERIFY(quickFixBtn != nullptr);
    QVERIFY(quickFixBtn->focusPolicy() != Qt::NoFocus);
    emit tree->itemActivated(diagRow, 0);
    QCOMPARE(navSpy.count(), 1);
    QCOMPARE(navSpy.first().at(0).toString(), QFileInfo(f90Path).canonicalFilePath());
    QCOMPARE(navSpy.first().at(1).toInt(), 2);
    QCOMPARE(navSpy.first().at(2).toInt(), 2);

    // Clearing stale diagnostics when a file closes updates counts cleanly.
    panel.clearDiagnosticsForFile(f90Path);
    QCOMPARE(panel.infoHintCount(), 0);
    QCOMPARE(panel.totalCount(), 2);
    panel.clearAll();
    QCOMPARE(panel.totalCount(), 0);
    QCOMPARE(panel.visibleDiagnosticRowCount(), 0);
  }

  void testQuickFixRowButtonsFixAllBottomToTopAndImmediateDidChangeRefresh() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString cppPath = tmpDir.filePath(QStringLiteral("multi_fix.cpp"));
    const QString initialSrc = QStringLiteral(
        "int main() {\n"
        "  int a = 1\n"
        "  int b = 2\n"
        "  return a + b;\n"
        "}\n");
    {
      QFile f(cppPath);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write(initialSrc.toUtf8());
    }
    const QString canonPath = QFileInfo(cppPath).canonicalFilePath();
    const QString fileUri = QUrl::fromLocalFile(canonPath).toString();

    SourceCodeView view;
    view.resize(760, 320);
    view.setCurrentFile(cppPath);
    view.setSourceCode(initialSrc);

    gridlock::ui::CodeDiagnosticsPanel panel;
    QVERIFY(panel.fixAllButton() != nullptr);
    QVERIFY(!panel.fixAllButton()->isEnabled());

    panel.setDiagnosticsForFile(
        QStringLiteral("clangd"), cppPath,
        {
            gridlock::core::LspDiagnostic{2, 11, 11, 1, QStringLiteral("expected ';' (fix available)")},
            gridlock::core::LspDiagnostic{3, 11, 11, 1, QStringLiteral("expected ';' (fix available)")},
        });
    QVERIFY(panel.fixAllButton()->isEnabled());

    // 1. Real QPushButton attached via setItemWidget in Quick Fix column fits button label and emits fixDiagnosticRequested.
    QTreeWidget* tree = panel.treeWidget();
    QVERIFY(tree != nullptr);
    QVERIFY(tree->columnWidth(4) >= tree->fontMetrics().horizontalAdvance(QStringLiteral("Quick Fix")) + 16);
    QTreeWidgetItem* fileItem = tree->topLevelItem(0);
    QVERIFY(fileItem != nullptr && fileItem->childCount() == 2);
    auto* rowFixBtn = qobject_cast<QPushButton*>(tree->itemWidget(fileItem->child(0), 4));
    QVERIFY(rowFixBtn != nullptr);
    QCOMPARE(rowFixBtn->text(), QStringLiteral("Quick Fix"));

    QSignalSpy fixReqSpy(&panel, &gridlock::ui::CodeDiagnosticsPanel::fixDiagnosticRequested);
    rowFixBtn->click();
    QCOMPARE(fixReqSpy.count(), 1);
    QCOMPARE(fixReqSpy.first().at(0).toString(), canonPath);
    QCOMPARE(fixReqSpy.first().at(1).toInt(), 2);
    QCOMPARE(fixReqSpy.first().at(2).toInt(), 11);

    // 2. Fix All applies preferred quick fixes in bottom-to-top order and reverts in 1 atomic undo step.
    QVector<int> resolvedLines;
    panel.setFixAllActionResolver(
        [&resolvedLines, canonPath, fileUri](const QString&,
                                             const QString&,
                                             const gridlock::core::LspRange& range,
                                             const QVector<gridlock::core::LspDiagnostic>&) {
          resolvedLines.append(range.start.line + 1);
          gridlock::core::LspCodeActionItem item;
          item.title = QStringLiteral("Insert ';'");
          item.kind = QStringLiteral("quickfix");
          item.category = gridlock::core::LspCodeActionCategory::QuickFix;
          item.isPreferred = true;
          item.hasEdit = true;
          gridlock::core::LspTextDocumentEdit docEdit;
          docEdit.uri = fileUri;
          docEdit.filePath = canonPath;
          docEdit.edits.append(gridlock::core::LspTextEdit{
              .newText = QStringLiteral(";"),
              .range = gridlock::core::LspRange{{range.start.line, 11}, {range.start.line, 11}},
          });
          item.edit.documentEdits.append(std::move(docEdit));
          return QVector<gridlock::core::LspCodeActionItem>{item};
        });

    QSignalSpy statusSpy(&panel, &gridlock::ui::CodeDiagnosticsPanel::statusMessageRequested);
    panel.fixAllButton()->click();
    QCOMPARE(resolvedLines, (QVector<int>{3, 2}));  // Bottom-to-top order!
    QCOMPARE(view.toPlainText(),
             QStringLiteral("int main() {\n  int a = 1;\n  int b = 2;\n  return a + b;\n}\n"));
    QCOMPARE(statusSpy.count(), 1);
    QVERIFY(statusSpy.first().at(0).toString().contains(QStringLiteral("Applied 2 quick fix")));

    // Single undo reverts all Fix All edits atomically.
    QVERIFY(view.bufferEngine().undo());
    QCOMPARE(view.toPlainText(), initialSrc);

    // 3. Applying a WorkspaceEdit flushes textDocument/didChange immediately, and empty publishDiagnostics clears panel.
    auto& clangd = gridlock::core::ClangdLspClient::instance();
    struct CaptureGuard {
      gridlock::core::ClangdLspClient& c;
      ~CaptureGuard() { c.setOutboundCaptureEnabledForTest(false); }
    } guard{clangd};
    clangd.setOutboundCaptureEnabledForTest(true);
    (void)clangd.takeCapturedOutboundMessagesForTest();

    gridlock::core::LspCodeActionItem singleFix;
    singleFix.title = QStringLiteral("Insert ';'");
    singleFix.kind = QStringLiteral("quickfix");
    singleFix.category = gridlock::core::LspCodeActionCategory::QuickFix;
    singleFix.hasEdit = true;
    gridlock::core::LspTextDocumentEdit oneDocEdit;
    oneDocEdit.uri = fileUri;
    oneDocEdit.filePath = canonPath;
    oneDocEdit.edits.append(gridlock::core::LspTextEdit{
        .newText = QStringLiteral(";"),
        .range = gridlock::core::LspRange{{1, 11}, {1, 11}},
    });
    singleFix.edit.documentEdits.append(std::move(oneDocEdit));
    QVERIFY(view.applyCodeAction(singleFix));

    const QVector<QJsonObject> outbound = clangd.takeCapturedOutboundMessagesForTest();
    bool sawSync = false;
    for (const QJsonObject& msg : outbound) {
      const QString m = msg.value(QStringLiteral("method")).toString();
      if (m == QStringLiteral("textDocument/didChange") || m == QStringLiteral("textDocument/didOpen")) {
        sawSync = true;
        break;
      }
    }
    QVERIFY2(sawSync, "Applying a WorkspaceEdit must immediately flush didChange/didOpen to clangd");

    // Empty publishDiagnostics clears resolved diagnostics and disables Fix All immediately.
    clangd.processRawOutput(gridlock::core::ClangdLspClient::encodeLspMessage(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("method"), QStringLiteral("textDocument/publishDiagnostics")},
        {QStringLiteral("params"), QJsonObject{
                                       {QStringLiteral("uri"), fileUri},
                                       {QStringLiteral("diagnostics"), QJsonArray{}},
                                   }},
    }));
    QCOMPARE(panel.totalCount(), 0);
    QCOMPARE(panel.visibleDiagnosticRowCount(), 0);
    QVERIFY(!panel.fixAllButton()->isEnabled());
  }

  void testPolyglotLspRoutingSkipsClangdForNonCppFiles() {
    using gridlock::core::ClangdLspClient;

    // 1. Supported C/C++/ObjC extensions map to exact clangd language IDs; CUDA requires SDK/config.
    QCOMPARE(ClangdLspClient::languageIdForFile(QStringLiteral("/tmp/app.c")), QStringLiteral("c"));
    QCOMPARE(ClangdLspClient::languageIdForFile(QStringLiteral("/tmp/app.cpp")), QStringLiteral("cpp"));
    QCOMPARE(ClangdLspClient::languageIdForFile(QStringLiteral("/tmp/app.h")), QStringLiteral("cpp"));
    QCOMPARE(ClangdLspClient::languageIdForFile(QStringLiteral("/tmp/app.hpp")), QStringLiteral("cpp"));
    QCOMPARE(ClangdLspClient::languageIdForFile(QStringLiteral("/tmp/bridge.mm")), QStringLiteral("objective-cpp"));
    {
      QTemporaryDir fakeCuda;
      QVERIFY(fakeCuda.isValid());
      QDir().mkpath(fakeCuda.filePath(QStringLiteral("include")));
      QDir().mkpath(fakeCuda.filePath(QStringLiteral("nvvm/libdevice")));
      { QFile f(fakeCuda.filePath(QStringLiteral("include/cuda_runtime.h"))); QVERIFY(f.open(QIODevice::WriteOnly)); }
      { QFile f(fakeCuda.filePath(QStringLiteral("nvvm/libdevice/libdevice.10.bc"))); QVERIFY(f.open(QIODevice::WriteOnly)); }
      gridlock::core::GpuSdkProbeOptions opts;
      opts.envLookup = [](const QString&) { return QString(); };
      opts.findExecutable = [](const QString&) { return QString(); };
      opts.cudaCandidateDirs = QStringList{fakeCuda.path()};
      opts.hipCandidateDirs = QStringList{};
      gridlock::core::GpuSdkDetector::setProbeOptionsForTesting(opts);
      const auto resetGpuProbe = qScopeGuard([]() {
        gridlock::core::GpuSdkDetector::setProbeOptionsForTesting(std::nullopt);
        gridlock::core::GpuSdkDetector::invalidateCache();
      });
      QCOMPARE(ClangdLspClient::languageIdForFile(QStringLiteral("/tmp/kernel.cu")), QStringLiteral("cuda"));
    }
    QVERIFY(ClangdLspClient::isSupportedFile(QStringLiteral("/tmp/app.c")));
    QVERIFY(ClangdLspClient::isSupportedFile(QStringLiteral("/tmp/app.hpp")));

    // 2. Non-C/C++ polyglot files must NEVER map to clangd.
    const QStringList unsupported = {
        QStringLiteral("/tmp/main.odin"), QStringLiteral("/tmp/main.zig"),
        QStringLiteral("/tmp/build.zon"), QStringLiteral("/tmp/lib.rs"),
        QStringLiteral("/tmp/tool.py"),   QStringLiteral("/tmp/init.lua"),
        QStringLiteral("/tmp/README.md"), QStringLiteral("/tmp/config.toml"),
        QStringLiteral("/tmp/boot.s"),    QStringLiteral("/tmp/boot.S"),
        QStringLiteral("/tmp/boot.asm"),  QStringLiteral("/tmp/kernel.nasm"),
        QStringLiteral("/tmp/KERNEL.NASM"), QStringLiteral("/tmp/macros.inc"),
        QStringLiteral("/tmp/solver.f90"),
        QStringLiteral("/tmp/data.json"), QStringLiteral("/tmp/ci.yaml"),
    };
    for (const QString& p : unsupported) {
      QVERIFY2(!ClangdLspClient::isSupportedFile(p), qPrintable(QStringLiteral("Unexpected clangd support for: ") + p));
      QCOMPARE(ClangdLspClient::languageIdForFile(p), QString());
    }

    // 3. SourceCodeView::syncLspDocument + ClangdLspClient::syncDocument emit didOpen with exact languageId
    //    for C/C++ files and emit zero clangd messages for polyglot files.
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    auto& clangd = ClangdLspClient::instance();
    struct CaptureGuard {
      ClangdLspClient& c;
      ~CaptureGuard() { c.setOutboundCaptureEnabledForTest(false); }
    } guard{clangd};
    clangd.setOutboundCaptureEnabledForTest(true);
    (void)clangd.takeCapturedOutboundMessagesForTest();

    auto writeTmp = [&](const QString& name, const QByteArray& body) {
      const QString full = tmpDir.filePath(name);
      QFile f(full);
      if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(body);
        f.close();
      }
      return full;
    };

    SourceCodeView view;
    for (const QString& name : {QStringLiteral("main.odin"), QStringLiteral("main.zig"), QStringLiteral("lib.rs"),
                                QStringLiteral("tool.py"), QStringLiteral("init.lua"), QStringLiteral("notes.md"),
                                QStringLiteral("settings.toml"), QStringLiteral("kernel.s"),
                                QStringLiteral("kernel.nasm"), QStringLiteral("macros.inc")}) {
      const QString p = writeTmp(name, "sample content\n");
      view.setCurrentFile(p);
      view.setSourceCode(QStringLiteral("sample content\n"));
      clangd.syncDocument(p, QStringLiteral("sample content\n"));
    }
    const QVector<QJsonObject> polyglotOutbound = clangd.takeCapturedOutboundMessagesForTest();
    QVERIFY2(polyglotOutbound.isEmpty(), "Polyglot non-C/C++ files must not send any messages to clangd");

    const QString cPath = writeTmp(QStringLiteral("unit.c"), "int main(void) { return 0; }\n");
    const QString cppPath = writeTmp(QStringLiteral("unit.cpp"), "int main() { return 0; }\n");
    clangd.syncDocument(cPath, QStringLiteral("int main(void) { return 0; }\n"));
    clangd.syncDocument(cppPath, QStringLiteral("int main() { return 0; }\n"));
    const QVector<QJsonObject> cOutbound = clangd.takeCapturedOutboundMessagesForTest();
    QString cLangId;
    QString cppLangId;
    for (const QJsonObject& msg : cOutbound) {
      if (msg.value(QStringLiteral("method")).toString() != QLatin1String("textDocument/didOpen")) continue;
      const QJsonObject td = msg.value(QStringLiteral("params")).toObject().value(QStringLiteral("textDocument")).toObject();
      const QString uri = td.value(QStringLiteral("uri")).toString();
      if (uri.endsWith(QLatin1String("/unit.c"))) cLangId = td.value(QStringLiteral("languageId")).toString();
      if (uri.endsWith(QLatin1String("/unit.cpp"))) cppLangId = td.value(QStringLiteral("languageId")).toString();
    }
    QCOMPARE(cLangId, QStringLiteral("c"));
    QCOMPARE(cppLangId, QStringLiteral("cpp"));
    clangd.closeDocument(cPath);
    clangd.closeDocument(cppPath);
  }

  void testConditionalBreakpointDialogNoDuplicateInsertAndSignals() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString srcPath = tmpDir.filePath(QStringLiteral("bp_edge.cpp"));
    const QString code = QStringLiteral(
        "int main() {\n"
        "  int sum = 0;\n"
        "  for (int i = 0; i < 10; ++i) {\n"
        "    sum += i;\n"
        "  }\n"
        "  int done = sum;\n"
        "  return done;\n"
        "}\n");
    {
      QFile f(srcPath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write(code.toUtf8());
    }

    SourceCodeView view;
    view.resize(760, 320);
    view.setCurrentFile(srcPath);
    view.setSourceCode(code);
    view.show();
    QApplication::processEvents();

    // Wire a mock GdbRankCoordinator identically to MainWindowWorkspace/MainWindowRankSync.
    gridlock::GdbRankCoordinator coord;
    coord.initializeMockSession(1);
    coord.processGdbOutput(
        0, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={func=\"main\",file=\"bp_edge.cpp\",line=\"2\"}\n"));
    QStringList sentCmds;
    QObject::connect(&coord, &gridlock::GdbRankCoordinator::commandSentToGdb, &coord,
                     [&](int, const QString& cmd) { sentCmds.append(cmd); });
    QObject::connect(&view, &SourceCodeView::rankBreakpointChanged, &coord,
                     [&](const QString& f, int ln, bool, int rf, const QString&) {
                       coord.setPendingBreakpointRankFilter(
                           QFileInfo(f).absoluteFilePath(), ln, rf < 0 ? -1 : rf);
                     });
    QObject::connect(&view, &SourceCodeView::breakpointToggled, &coord,
                     [&](const QString& f, int ln, bool isSet, const QString& cond) {
                       coord.broadcastBreakpoint(QFileInfo(f).absoluteFilePath(), ln, isSet, cond);
                     });

    auto findOpenBpDialog = []() -> gridlock::ui::ConditionalBreakpointDialog* {
      for (QWidget* w : QApplication::topLevelWidgets()) {
        if (auto* d = qobject_cast<gridlock::ui::ConditionalBreakpointDialog*>(w); d && d->isVisible()) {
          return d;
        }
      }
      return nullptr;
    };

    auto countBreakInserts = [&sentCmds]() {
      int n = 0;
      for (const QString& cmd : sentCmds) {
        if (cmd.contains(QLatin1String("-break-insert"))) ++n;
      }
      return n;
    };

    QSignalSpy bpSpy(&view, &SourceCodeView::breakpointToggled);
    QSignalSpy rankSpy(&view, &SourceCodeView::rankBreakpointChanged);

    // Case A: No existing BP on line 4, accept with condition "i == 5" -> 0 unconditional, 1 conditional BP.
    QTimer::singleShot(0, &view, [&]() {
      auto* dlg = findOpenBpDialog();
      if (!dlg) return;
      if (auto* edit = dlg->findChild<QLineEdit*>(QStringLiteral("breakpointConditionEdit"))) {
        edit->setText(QStringLiteral("i == 5"));
      }
      if (auto* doneBtn = dlg->findChild<QPushButton*>(QStringLiteral("doneBreakpointBtn"))) {
        doneBtn->click();
      }
    });
    view.openConditionalBreakpointDialogAtLine(4);
    QCOMPARE(bpSpy.count(), 1);
    QCOMPARE(bpSpy.first().at(0).toString(), srcPath);
    QCOMPARE(bpSpy.first().at(1).toInt(), 4);
    QCOMPARE(bpSpy.first().at(2).toBool(), true);
    QCOMPARE(bpSpy.first().at(3).toString(), QStringLiteral("i == 5"));
    QCOMPARE(rankSpy.count(), 1);
    QVERIFY(view.hasBreakpoint(4));
    QCOMPARE(view.breakpointCondition(4), QStringLiteral("i == 5"));
    QCOMPARE(countBreakInserts(), 1);
    QVERIFY(sentCmds.join(QLatin1Char('\n')).contains(QStringLiteral("-c \"i == 5\"")));

    // Case B: Existing BP on line 4, update condition to "i == 9" -> 1 update emission, no extra insert.
    bpSpy.clear();
    rankSpy.clear();
    sentCmds.clear();
    QTimer::singleShot(0, &view, [&]() {
      auto* dlg = findOpenBpDialog();
      if (!dlg) return;
      if (auto* edit = dlg->findChild<QLineEdit*>(QStringLiteral("breakpointConditionEdit"))) {
        edit->setText(QStringLiteral("i == 9"));
      }
      if (auto* doneBtn = dlg->findChild<QPushButton*>(QStringLiteral("doneBreakpointBtn"))) {
        doneBtn->click();
      }
    });
    view.openConditionalBreakpointDialogAtLine(4);
    QCOMPARE(bpSpy.count(), 1);
    QCOMPARE(bpSpy.first().at(2).toBool(), true);
    QCOMPARE(bpSpy.first().at(3).toString(), QStringLiteral("i == 9"));
    QCOMPARE(rankSpy.count(), 1);
    QCOMPARE(view.breakpointCondition(4), QStringLiteral("i == 9"));
    QCOMPARE(countBreakInserts(), 1);

    // Case C: No existing BP on line 6, cancel via Escape -> 0 emissions, no BP added.
    bpSpy.clear();
    rankSpy.clear();
    sentCmds.clear();
    bool closedByEsc = false;
    QTimer::singleShot(0, &view, [&]() {
      auto* dlg = findOpenBpDialog();
      if (!dlg) return;
      if (auto* edit = dlg->findChild<QLineEdit*>(QStringLiteral("breakpointConditionEdit"))) {
        edit->setFocus();
        QApplication::processEvents();
        QTest::keyClick(edit, Qt::Key_Escape);
        QApplication::processEvents();
      }
      closedByEsc = !dlg->isVisible();
      if (!closedByEsc) dlg->reject();
    });
    view.openConditionalBreakpointDialogAtLine(6);
    QVERIFY(closedByEsc);
    QCOMPARE(bpSpy.count(), 0);
    QCOMPARE(rankSpy.count(), 0);
    QVERIFY(!view.hasBreakpoint(6));
    QCOMPARE(countBreakInserts(), 0);

    // Case D: No existing BP on line 6, press F9 inside m_conditionEdit -> closes cleanly, 0 emissions.
    bpSpy.clear();
    rankSpy.clear();
    sentCmds.clear();
    bool closedByF9Empty = false;
    QTimer::singleShot(0, &view, [&]() {
      auto* dlg = findOpenBpDialog();
      if (!dlg) return;
      if (auto* edit = dlg->findChild<QLineEdit*>(QStringLiteral("breakpointConditionEdit"))) {
        edit->setFocus();
        QApplication::processEvents();
        QTest::keyClick(edit, Qt::Key_F9);
        QApplication::processEvents();
      }
      closedByF9Empty = !dlg->isVisible();
      if (!closedByF9Empty) dlg->reject();
    });
    view.openConditionalBreakpointDialogAtLine(6);
    QVERIFY(closedByF9Empty);
    QCOMPARE(bpSpy.count(), 0);
    QCOMPARE(rankSpy.count(), 0);
    QVERIFY(!view.hasBreakpoint(6));

    // Case E: Existing BP on line 4, press F9 inside m_conditionEdit -> removes BP and closes dialog.
    bpSpy.clear();
    rankSpy.clear();
    sentCmds.clear();
    bool closedByF9Existing = false;
    QTimer::singleShot(0, &view, [&]() {
      auto* dlg = findOpenBpDialog();
      if (!dlg) return;
      if (auto* edit = dlg->findChild<QLineEdit*>(QStringLiteral("breakpointConditionEdit"))) {
        edit->setFocus();
        QApplication::processEvents();
        QTest::keyClick(edit, Qt::Key_F9);
        QApplication::processEvents();
      }
      closedByF9Existing = !dlg->isVisible();
      if (!closedByF9Existing) dlg->reject();
    });
    view.openConditionalBreakpointDialogAtLine(4);
    QVERIFY(closedByF9Existing);
    QCOMPARE(bpSpy.count(), 1);
    QCOMPARE(bpSpy.first().at(2).toBool(), false);
    QVERIFY(!view.hasBreakpoint(4));

    // Case F: Sibling openLogpointEditorAtLine on line 7 with no existing BP -> 1 insert, no duplicate.
    bpSpy.clear();
    rankSpy.clear();
    sentCmds.clear();
    QTimer::singleShot(0, &view, [&]() {
      auto* dlg = findOpenBpDialog();
      if (!dlg) return;
      if (auto* doneBtn = dlg->findChild<QPushButton*>(QStringLiteral("doneBreakpointBtn"))) {
        doneBtn->click();
      }
    });
    view.openLogpointEditorAtLine(7);
    QCOMPARE(bpSpy.count(), 1);
    QCOMPARE(bpSpy.first().at(1).toInt(), 7);
    QCOMPARE(bpSpy.first().at(2).toBool(), true);
    QCOMPARE(countBreakInserts(), 1);
    QVERIFY(view.hasBreakpoint(7));
  }

  void testMainWindowConditionalBpSingleBreakInsertOkReturnAndPreLaunch() {
    QTemporaryDir isoCfg, wsDir;
    QVERIFY(isoCfg.isValid() && wsDir.isValid());
    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString prevCfgDir = cfg.hasConfigDirectoryOverride() ? cfg.configDirectory() : QString();
    const QString prevEngine = cfg.debuggerEngine();
    cfg.setConfigDirectoryOverride(isoCfg.path());
    cfg.setDebuggerEngine(QStringLiteral("gdb"));
    gridlock::core::execution::EventPointRegistry::instance().clear();
    const auto cleanup = qScopeGuard([&]() {
      gridlock::core::execution::EventPointRegistry::instance().clear();
      cfg.setDebuggerEngine(prevEngine);
      cfg.setConfigDirectoryOverride(prevCfgDir);
    });

    const QString srcPath = wsDir.filePath(QStringLiteral("p647_bp.cpp"));
    const QString code = QStringLiteral(
        "int main() {\n  int step = 0;\n  for (int i = 0; i < 4; ++i) {\n"
        "    step += 1;\n    step += 2;\n  }\n  return step;\n}\n");
    { QFile f(srcPath); QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate)); f.write(code.toUtf8()); }
    const QString canonSrc = QFileInfo(srcPath).canonicalFilePath();

    gridlock::GdbRankCoordinator coord;
    coord.initializeMockSession(1);
    coord.processGdbOutput(
        0, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={func=\"main\",file=\"p647_bp.cpp\",line=\"2\"}\n"));
    gridlock::ui::MainWindow mw;
    mw.setCoordinator(&coord);
    mw.loadSourceFile(canonSrc);
    QApplication::processEvents();
    SourceCodeView* sv = mw.sourceCodeView();
    QVERIFY(sv != nullptr);

    QStringList sentCmds;
    QObject::connect(&coord, &gridlock::GdbRankCoordinator::commandSentToGdb, &coord,
                     [&](int, const QString& cmd) { sentCmds.append(cmd); });
    auto findOpenBpDialog = []() -> gridlock::ui::ConditionalBreakpointDialog* {
      for (QWidget* w : QApplication::topLevelWidgets()) {
        if (auto* d = qobject_cast<gridlock::ui::ConditionalBreakpointDialog*>(w); d && d->isVisible()) return d;
      }
      return nullptr;
    };
    auto breakInsertCmds = [&sentCmds]() {
      QStringList out;
      for (const QString& c : sentCmds) if (c.contains(QLatin1String("-break-insert"))) out.append(c.trimmed());
      return out;
    };

    // 1. Mid-session fresh line 4 accepted via Done/OK button -> exactly 1 -break-insert -c "step == 2".
    sentCmds.clear();
    QTimer::singleShot(0, sv, [&]() {
      if (auto* dlg = findOpenBpDialog()) {
        if (auto* edit = dlg->findChild<QLineEdit*>(QStringLiteral("breakpointConditionEdit"))) edit->setText(QStringLiteral("step == 2"));
        if (auto* doneBtn = dlg->findChild<QPushButton*>(QStringLiteral("doneBreakpointBtn"))) doneBtn->click();
      }
    });
    sv->openConditionalBreakpointDialogAtLine(4);
    QCOMPARE(breakInsertCmds().size(), 1);
    QVERIFY(breakInsertCmds().first().contains(QStringLiteral("-c \"step == 2\"")));
    QVERIFY(!breakInsertCmds().first().contains(QStringLiteral("-f ")));

    coord.processGdbOutput(
        0, QStringLiteral("^done,bkpt={number=\"2\",type=\"breakpoint\",disp=\"keep\",enabled=\"y\","
                          "addr=\"0x0000000000401140\",func=\"main\",file=\"p647_bp.cpp\","
                          "fullname=\"%1\",line=\"4\",original-location=\"%1:4\"}\n").arg(canonSrc));

    // 2. Mid-session fresh line 5 accepted via Return key in m_conditionEdit -> 1 -break-insert -c "step == 3".
    sentCmds.clear();
    QTimer::singleShot(0, sv, [&]() {
      if (auto* dlg = findOpenBpDialog()) {
        if (auto* edit = dlg->findChild<QLineEdit*>(QStringLiteral("breakpointConditionEdit"))) {
          edit->setFocus(); edit->setText(QStringLiteral("step == 3")); QTest::keyClick(edit, Qt::Key_Return);
        }
      }
    });
    sv->openConditionalBreakpointDialogAtLine(5);
    QCOMPARE(breakInsertCmds().size(), 1);
    QVERIFY(breakInsertCmds().first().contains(QStringLiteral("-c \"step == 3\"")));

    // 3. Updating existing conditional BP on line 4 -> deletes #2 and emits 1 new -break-insert.
    sentCmds.clear();
    QTimer::singleShot(0, sv, [&]() {
      if (auto* dlg = findOpenBpDialog()) {
        if (auto* edit = dlg->findChild<QLineEdit*>(QStringLiteral("breakpointConditionEdit"))) edit->setText(QStringLiteral("step == 7"));
        if (auto* doneBtn = dlg->findChild<QPushButton*>(QStringLiteral("doneBreakpointBtn"))) doneBtn->click();
      }
    });
    sv->openConditionalBreakpointDialogAtLine(4);
    QCOMPARE(breakInsertCmds().size(), 1);
    QVERIFY(breakInsertCmds().first().contains(QStringLiteral("-c \"step == 7\"")));
    QVERIFY(sentCmds.join(QLatin1Char('\n')).contains(QStringLiteral("-break-delete 2")));

    // 4. Pre-launch / attach coordinator sync (open views + syncRegisteredEventPointsToCoordinator) -> 1 insert per line.
    gridlock::GdbRankCoordinator attachCoord;
    attachCoord.initializeMockSession(1);
    attachCoord.processGdbOutput(
        0, QStringLiteral("*stopped,reason=\"signal-received\",frame={func=\"main\",file=\"p647_bp.cpp\",line=\"2\"}\n"));
    QStringList attachCmds;
    QObject::connect(&attachCoord, &gridlock::GdbRankCoordinator::commandSentToGdb, &attachCoord,
                     [&](int, const QString& cmd) { if (cmd.contains(QLatin1String("-break-insert"))) attachCmds.append(cmd.trimmed()); });
    mw.setCoordinator(&attachCoord);
    for (int bpLine : sv->breakpoints())
      attachCoord.setBreakpoint(canonSrc, bpLine, sv->breakpointCondition(bpLine), sv->breakpointRankFilterForLine(bpLine));
    mw.syncRegisteredEventPointsToCoordinator();
    QCOMPARE(attachCmds.size(), 2);
    mw.setCoordinator(nullptr);
  }
};

}  // namespace

QTEST_MAIN(SourceCodeViewCutoverTests)
#include "test_source_code_view_cutover.moc"
