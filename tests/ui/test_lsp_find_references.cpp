/**
 * @file test_lsp_find_references.cpp
 * @brief Behavioral UI tests for Find References discoverability, ILspClient dispatch,
 *        grouped plain-text results, stale/empty/unsupported handling, and jump navigation.
 */

#include <QtTest/QtTest>

#include <QAction>
#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QScopeGuard>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTreeWidget>

#include <memory>

#include "core/lsp/ILspClient.hpp"
#include "core/lsp/LspClientRegistry.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/dialogs/search/CommandPaletteDialog.hpp"
#include "ui/docks/ReferencesResultsWidget.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/EditorRefactorController.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

using gridlock::core::ILspClient;
using gridlock::core::LspClientRegistry;
using gridlock::core::LspCodeActionItem;
using gridlock::core::LspDiagnostic;
using gridlock::core::LspLocation;
using gridlock::core::LspRange;
using gridlock::core::ThemeManager;
using gridlock::ui::CommandPaletteDialog;
using gridlock::ui::EditorRefactorController;
using gridlock::ui::MainWindow;
using gridlock::ui::ReferencesResultsWidget;
using gridlock::ui::SourceCodeView;

namespace {

class MockReferencesLspClient final : public ILspClient {
  Q_OBJECT

 public:
  MockReferencesLspClient(QString id, QStringList extensions, QObject* parent = nullptr)
      : ILspClient(parent), m_id(std::move(id)), m_exts(std::move(extensions)) {}

  QString serverId() const override { return m_id; }
  bool supportsFile(const QString& filePath) const override {
    for (const QString& ext : m_exts) {
      if (filePath.endsWith(ext, Qt::CaseInsensitive)) return true;
    }
    return false;
  }
  QString fileLanguageId(const QString& filePath) const override {
    if (filePath.endsWith(QStringLiteral(".rs"), Qt::CaseInsensitive)) return QStringLiteral("rust");
    if (filePath.endsWith(QStringLiteral(".zig"), Qt::CaseInsensitive)) return QStringLiteral("zig");
    if (filePath.endsWith(QStringLiteral(".odin"), Qt::CaseInsensitive)) return QStringLiteral("odin");
    return QStringLiteral("cpp");
  }
  bool isRunning() const override { return true; }
  QJsonObject serverCapabilitiesForFile(const QString&) const override {
    return QJsonObject{{QStringLiteral("referencesProvider"), true},
                       {QStringLiteral("hoverProvider"), true}};
  }
  void setWorkspaceRoot(const QString&) override {}
  void syncDocument(const QString&, const QString&) override {}
  void closeDocument(const QString&) override {}
  int documentVersion(const QString&) const override { return 1; }
  void cancelRequestForFile(const QString&, int requestId) override {
    m_cancelledIds.append(requestId);
  }
  void shutdownClient() override {}

  int requestHoverAsync(const QString&, const QString&, int, int, const QPoint&) override {
    return 0;
  }

  int requestReferencesAsync(const QString& filePath,
                             const QString&,
                             int zeroBasedLine,
                             int utf16Col,
                             bool includeDeclaration) override {
    ++m_refsCallCount;
    m_lastFilePath = filePath;
    m_lastLine0 = zeroBasedLine;
    m_lastCol16 = utf16Col;
    m_lastIncludeDecl = includeDeclaration;
    if (m_failDispatch) return 0;
    return ++m_nextReqId;
  }

  quint64 requestCodeActionsAsync(const QString&,
                                  const QString&,
                                  const LspRange&,
                                  const QVector<LspDiagnostic>&,
                                  const QPoint&,
                                  const QStringList&) override {
    return 0;
  }
  int resolveCodeActionForFileAsync(const QString&, const LspCodeActionItem&) override { return 0; }
  int executeCommandForFileAsync(const QString&, const QString&, const QJsonArray&) override {
    return 0;
  }

  void deliverReferences(int reqId,
                         const QString& filePath,
                         const QVector<LspLocation>& locs,
                         const QString& errorMessage = QString()) {
    emit lspReferencesReady(reqId, filePath, locs, errorMessage);
  }

  QString m_id;
  QStringList m_exts;
  int m_nextReqId = 500;
  int m_refsCallCount = 0;
  QString m_lastFilePath;
  int m_lastLine0 = -1;
  int m_lastCol16 = -1;
  bool m_lastIncludeDecl = false;
  bool m_failDispatch = false;
  QVector<int> m_cancelledIds;
};

bool writeTextFile(const QString& path, const QString& content) {
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) return false;
  QTextStream out(&f);
  out << content;
  return true;
}

QStringList visibleTabTitles(QTabWidget* tabs) {
  QStringList out;
  if (!tabs) return out;
  for (int i = 0; i < tabs->count(); ++i) {
    if (tabs->isTabVisible(i)) out.append(tabs->tabText(i));
  }
  return out;
}

}  // namespace

class TestLspFindReferences : public QObject {
  Q_OBJECT

 private slots:
  void testDiscoverabilityInMenusContextMenuAndCommandPaletteAndEndToEndJump() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid());
    QVERIFY(wsDir.isValid());

    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    const auto envGuard = qScopeGuard([&]() {
      if (prevCfg.isNull()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
    });

    const QString headerPath = wsDir.path() + QStringLiteral("/math_ops.hpp");
    const QString mainPath = wsDir.path() + QStringLiteral("/hover_ref.cpp");
    QVERIFY(writeTextFile(
        headerPath,
        QStringLiteral("#pragma once\n"
                       "// Template note: <int> and <script> must stay plain text\n"
                       "template <typename T>\n"
                       "int compute_hover_sum(T a, T b);\n")));
    QVERIFY(writeTextFile(
        mainPath,
        QStringLiteral("#include \"math_ops.hpp\"\n"
                       "int compute_hover_sum(int a, int b) { return a + b; }\n"
                       "int main() {\n"
                       "  return compute_hover_sum(3, 4);\n"
                       "}\n")));

    MockReferencesLspClient mockCpp(QStringLiteral("mock_cpp_refs"),
                                    {QStringLiteral(".cpp"), QStringLiteral(".hpp")});
    LspClientRegistry::instance().registerClient(&mockCpp, /*prepend=*/true);
    const auto regGuard = qScopeGuard([&]() {
      LspClientRegistry::instance().unregisterClient(&mockCpp);
    });

    MainWindow mw;
    mw.resize(1280, 800);
    mw.show();
    QApplication::processEvents();

    // 1. Startup Build bottom rail must still have exactly 4 tabs (References is lazy).
    mw.selectBottomToolGroup(QStringLiteral("Build"));
    QApplication::processEvents();
    auto* tabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"));
    QVERIFY(tabs != nullptr);
    QCOMPARE(visibleTabTitles(tabs).size(), 4);
    QVERIFY(mw.referencesResultsWidget() == nullptr);

    // 2. Edit menu exposes actionFindReferences with Shift+F12 and accessibleName.
    auto* editFindRefsAct = mw.findChild<QAction*>(QStringLiteral("actionFindReferences"));
    QVERIFY(editFindRefsAct != nullptr);
    QCOMPARE(editFindRefsAct->shortcut(), QKeySequence(Qt::SHIFT | Qt::Key_F12));
    QCOMPARE(editFindRefsAct->property("accessibleName").toString(),
             QStringLiteral("Find References"));

    // Open hover_ref.cpp and place cursor on `compute_hover_sum` on line 4.
    mw.loadSourceFile(mainPath);
    QApplication::processEvents();
    SourceCodeView* sv = mw.sourceCodeView();
    QVERIFY(sv != nullptr);
    const int colSym = static_cast<int>(sv->lineText(4).indexOf(QStringLiteral("compute_hover_sum"))) + 2;
    sv->setCursorPosition(4, colSym);

    // 3. Refactor menu exposes `[LSP] Find References` enabled for `.cpp`.
    QMenu refactorMenu;
    EditorRefactorController::populateRefactorMenu(&refactorMenu, sv, &mw);
    QAction* refactorFindRefs =
        refactorMenu.findChild<QAction*>(QStringLiteral("refactorAction_lsp_find_references"));
    QVERIFY(refactorFindRefs != nullptr);
    QVERIFY(refactorFindRefs->isEnabled());
    QCOMPARE(refactorFindRefs->shortcut(), QKeySequence(Qt::SHIFT | Qt::Key_F12));
    QCOMPARE(refactorFindRefs->property("accessibleName").toString(),
             QStringLiteral("Find References"));

    // 4. Editor context menu exposes `Find References`.
    const QPoint editorCenter(sv->width() / 2, (std::max)(20, sv->height() / 4));
    std::unique_ptr<QMenu> ctxMenu(sv->createEditorContextMenuAt(editorCenter));
    QVERIFY(ctxMenu != nullptr);
    QAction* ctxFindRefs =
        ctxMenu->findChild<QAction*>(QStringLiteral("editorContextFindReferences"));
    QVERIFY(ctxFindRefs != nullptr);
    QCOMPARE(ctxFindRefs->shortcut(), QKeySequence(Qt::SHIFT | Qt::Key_F12));
    QCOMPARE(ctxFindRefs->property("accessibleName").toString(),
             QStringLiteral("Find References"));

    // 5. Command Palette discovers Find References cleanly.
    CommandPaletteDialog palette(&mw);
    palette.populateFromMainWindow(&mw);
    palette.openWithScope(CommandPaletteDialog::Scope::Actions, QStringLiteral("Find References"));
    QApplication::processEvents();
    auto* paletteList = palette.findChild<QListWidget*>(QStringLiteral("CommandPaletteResults"));
    QVERIFY(paletteList != nullptr);
    bool foundPaletteEntry = false;
    for (int i = 0; i < paletteList->count(); ++i) {
      if (paletteList->item(i)->text().contains(QStringLiteral("Find References"),
                                                Qt::CaseInsensitive)) {
        foundPaletteEntry = true;
        break;
      }
    }
    QVERIFY2(foundPaletteEntry, "Command Palette must list a Find References action");
    palette.hide();

    // 6. Trigger Find References via Edit menu action (end-to-end MainWindow wiring).
    editFindRefsAct->trigger();
    QApplication::processEvents();

    QCOMPARE(mockCpp.m_refsCallCount, 1);
    QCOMPARE(mockCpp.m_lastLine0, 3);  // 0-based line 3 == 1-based line 4
    QCOMPARE(mockCpp.m_lastCol16, colSym);
    QVERIFY(mockCpp.m_lastIncludeDecl);

    ReferencesResultsWidget* rw = mw.referencesResultsWidget();
    QVERIFY(rw != nullptr);
    QCOMPARE(rw->objectName(), QStringLiteral("ReferencesResultsWidget"));
    QCOMPARE(rw->accessibleName(), QStringLiteral("References"));
    QVERIFY(rw->resultsTree() != nullptr);
    QCOMPARE(rw->resultsTree()->objectName(), QStringLiteral("referencesResultsView"));
    QCOMPARE(rw->resultsTree()->accessibleName(), QStringLiteral("References Results"));
    QVERIFY(rw->headerLabel() != nullptr);
    QCOMPARE(rw->headerLabel()->objectName(), QStringLiteral("referencesHeaderLabel"));
    QCOMPARE(rw->headerLabel()->accessibleName(), QStringLiteral("References Summary"));

    // Deliver 3 matches across 2 files.
    const QVector<LspLocation> locs{
        LspLocation{headerPath, 4, 4, 21},
        LspLocation{mainPath, 2, 4, 21},
        LspLocation{mainPath, 4, 9, 26},
    };
    mockCpp.deliverReferences(mockCpp.m_nextReqId, mainPath, locs);
    QApplication::processEvents();

    QCOMPARE(rw->fileGroupCount(), 2);
    QCOMPARE(rw->totalMatchCount(), 3);
    QVERIFY(rw->headerText().contains(QStringLiteral("compute_hover_sum")));
    QVERIFY(rw->headerText().contains(QStringLiteral("3 matches")));
    QVERIFY(rw->headerText().contains(QStringLiteral("2 files")));

    // Find the child item pointing to math_ops.hpp:4:5 and verify snippet + jump navigation.
    QTreeWidgetItem* headerMatch = nullptr;
    for (int i = 0; i < rw->resultsTree()->topLevelItemCount(); ++i) {
      QTreeWidgetItem* group = rw->resultsTree()->topLevelItem(i);
      QVERIFY(group->isExpanded());
      for (int j = 0; j < group->childCount(); ++j) {
        QTreeWidgetItem* child = group->child(j);
        if (child->text(0).startsWith(QStringLiteral("math_ops.hpp:4:5"))) {
          headerMatch = child;
        }
      }
    }
    QVERIFY(headerMatch != nullptr);
    QVERIFY(headerMatch->text(0).contains(QStringLiteral("int compute_hover_sum(T a, T b);")));

    // Activate item via itemActivated -> MainWindow jumps to math_ops.hpp line 4 col 4.
    emit rw->resultsTree()->itemActivated(headerMatch, 0);
    QApplication::processEvents();
    SourceCodeView* jumpedView = mw.sourceCodeView();
    QVERIFY(jumpedView != nullptr);
    QCOMPARE(QFileInfo(jumpedView->currentFile()).canonicalFilePath(),
             QFileInfo(headerPath).canonicalFilePath());
    QCOMPARE(jumpedView->currentLineNumber(), 4);
    QCOMPARE(jumpedView->cursorColumnZeroBased(), 4);
  }

  void testStaleResponsesEmptyStateAndUnsupportedFile() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString cppPath = dir.path() + QStringLiteral("/sample.cpp");
    const QString nasmPath = dir.path() + QStringLiteral("/kernel.nasm");
    QVERIFY(writeTextFile(cppPath, QStringLiteral("int foo() { return 1; }\n")));
    QVERIFY(writeTextFile(nasmPath, QStringLiteral("global _start\n_start:\n  ret\n")));

    LspClientRegistry isolatedReg;
    MockReferencesLspClient mockCpp(QStringLiteral("mock_cpp"), {QStringLiteral(".cpp")});
    isolatedReg.registerClient(&mockCpp);

    ReferencesResultsWidget widget;
    widget.setLspRegistry(&isolatedReg);
    QSignalSpy statusSpy(&widget, &ReferencesResultsWidget::statusMessageRequested);

    // Request 1 superseded by Request 2 -> Request 1 cancelled and stale reply dropped.
    const int req1 = widget.findReferences(cppPath, QStringLiteral("int foo() { return 1; }\n"),
                                           0, 4, QStringLiteral("foo"));
    const int req2 = widget.findReferences(cppPath, QStringLiteral("int foo() { return 1; }\n"),
                                           0, 4, QStringLiteral("orphan_sym"));
    QVERIFY(req1 > 0 && req2 > req1);
    QVERIFY(mockCpp.m_cancelledIds.contains(req1));

    // Deliver stale response for req1 -> must be ignored.
    mockCpp.deliverReferences(req1, cppPath, {LspLocation{cppPath, 1, 4, 7}});
    QCOMPARE(widget.totalMatchCount(), 0);
    QCOMPARE(widget.pendingRequestId(), req2);

    // Deliver empty response for req2 -> clear empty state message in header and tree.
    mockCpp.deliverReferences(req2, cppPath, {});
    QCOMPARE(widget.totalMatchCount(), 0);
    QCOMPARE(widget.pendingRequestId(), 0);
    QVERIFY(widget.headerText().contains(QStringLiteral("No references found for 'orphan_sym'")));
    QCOMPARE(widget.resultsTree()->topLevelItemCount(), 1);
    QVERIFY(widget.resultsTree()->topLevelItem(0)->text(0).contains(
        QStringLiteral("No references found for 'orphan_sym'")));

    // Unsupported file (.nasm) -> returns 0 and emits clean status message without crashing.
    const int reqUnsupported =
        widget.findReferences(nasmPath, QStringLiteral("_start:\n"), 0, 0, QStringLiteral("_start"));
    QCOMPARE(reqUnsupported, 0);
    QVERIFY(!statusSpy.isEmpty());
    QVERIFY(widget.headerText().contains(QStringLiteral("not available"), Qt::CaseInsensitive));
  }

  void testPolyglotClientsRouteIdenticallyViaILspClient() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rsPath = dir.path() + QStringLiteral("/lib.rs");
    const QString zigPath = dir.path() + QStringLiteral("/math.zig");
    const QString odinPath = dir.path() + QStringLiteral("/calc.odin");
    QVERIFY(writeTextFile(rsPath, QStringLiteral("fn add_rs(a: i32) -> i32 { a }\n")));
    QVERIFY(writeTextFile(zigPath, QStringLiteral("pub fn add_zig(a: i32) i32 { return a; }\n")));
    QVERIFY(writeTextFile(odinPath, QStringLiteral("add_odin :: proc(a: int) -> int { return a }\n")));

    LspClientRegistry isolatedReg;
    MockReferencesLspClient mockPoly(
        QStringLiteral("mock_polyglot"),
        {QStringLiteral(".rs"), QStringLiteral(".zig"), QStringLiteral(".odin")});
    isolatedReg.registerClient(&mockPoly);

    ReferencesResultsWidget widget;
    widget.setLspRegistry(&isolatedReg);
    QSignalSpy jumpSpy(&widget, &ReferencesResultsWidget::referenceActivated);

    const QList<std::pair<QString, QString>> cases = {
        {rsPath, QStringLiteral("add_rs")},
        {zigPath, QStringLiteral("add_zig")},
        {odinPath, QStringLiteral("add_odin")},
    };
    for (const auto& [path, sym] : cases) {
      const int reqId = widget.findReferences(path, QString(), 0, 3, sym);
      QVERIFY(reqId > 0);
      mockPoly.deliverReferences(reqId, path, {LspLocation{path, 1, 3, 9}});
      QCOMPARE(widget.totalMatchCount(), 1);
      QCOMPARE(widget.fileGroupCount(), 1);
      QTreeWidgetItem* group = widget.resultsTree()->topLevelItem(0);
      QVERIFY(group != nullptr && group->childCount() == 1);
      QVERIFY(group->child(0)->text(0).contains(sym));
      emit widget.resultsTree()->itemActivated(group->child(0), 0);
    }
    QCOMPARE(jumpSpy.size(), 3);

    // Theme switching reloads styling cleanly with zero crash.
    ThemeManager::instance().applyTheme(QStringLiteral("solarized_dark"));
    widget.reloadStyle();
    QVERIFY(widget.totalMatchCount() == 1);
  }
};

QTEST_MAIN(TestLspFindReferences)
#include "test_lsp_find_references.moc"
