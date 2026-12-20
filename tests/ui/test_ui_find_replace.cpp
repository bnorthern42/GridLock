/**
 * @file test_ui_find_replace.cpp
 * @brief Headless QTest coverage for InlineFindBar Replace + Whole Word/Regex toggles and FindInFilesDockWidget.
 */

#include "test_ui.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QFile>
#include <QFontInfo>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QFocusEvent>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextEdit>
#include <QTextLayout>
#include <QToolButton>
#include <QTreeView>
#include <QTreeWidget>
#include <QtTest/QtTest>
#include <memory>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/ShortcutManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/utils/WorkspaceReplaceEngine.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/dialogs/search/CommandPaletteDialog.hpp"
#include "ui/docks/FindInFilesDockWidget.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/editor/EditorGutter.hpp"
#include "ui/views/disassembly/DisassemblyView.hpp"
#include "ui/views/editor/EditorBreadcrumbBar.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/views/memory/MemView.hpp"
#include "ui/views/memory/MemoryProfilerWidget.hpp"
#include "ui/views/memory/RegisterView.hpp"
#include "ui/views/mpi/ServerRackView.hpp"
#include "ui/widgets/console/GdbConsoleWidget.hpp"
#include "ui/widgets/explorer/FileIconProvider.hpp"
#include "ui/widgets/explorer/InlineFindBar.hpp"
#include "ui/widgets/explorer/ProjectExplorerWidget.hpp"
#include "ui/widgets/explorer/SpackManager.hpp"

void TestMainWindowUI::testInlineFindReplaceAndFindInFilesDockSync() {
  QTemporaryDir cfgDir;
  QTemporaryDir wsDir;
  QVERIFY(cfgDir.isValid() && wsDir.isValid());

  const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  const QString prevWorkspace = gridlock::core::ConfigManager::instance().workspacePath();
  const bool prevTestMode = QStandardPaths::isTestModeEnabled();
  struct EnvGuard {
    QByteArray cfg;
    QString ws;
    bool testMode;
    ~EnvGuard() {
      if (cfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      else qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfg);
      QStandardPaths::setTestModeEnabled(testMode);
      gridlock::core::ConfigManager::instance().setWorkspace(ws);
      gridlock::core::ThemeManager::instance().applyThemeAndFonts();
    }
  } envGuard{prevCfg, prevWorkspace, prevTestMode};

  QStandardPaths::setTestModeEnabled(true);
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
  gridlock::core::ThemeManager::instance().applyThemeAndFonts();

  const QString fileA = wsDir.filePath(QStringLiteral("src/alpha.cpp"));
  const QString fileB = wsDir.filePath(QStringLiteral("src/beta.cpp"));
  const QString excludedFile = wsDir.filePath(QStringLiteral("build/ignored.cpp"));
  QVERIFY(QDir().mkpath(wsDir.filePath(QStringLiteral("src"))));
  QVERIFY(QDir().mkpath(wsDir.filePath(QStringLiteral("build"))));
  {
    QFile fa(fileA);
    QVERIFY(fa.open(QIODevice::WriteOnly | QIODevice::Text));
    fa.write("int foo = 1;\nint foobar = 2;\nint foo_next = foo + 3;\n");
  }
  {
    QFile fb(fileB);
    QVERIFY(fb.open(QIODevice::WriteOnly | QIODevice::Text));
    fb.write("int foo = 10;\nint other = foo * 2;\n");
  }
  {
    QFile fe(excludedFile);
    QVERIFY(fe.open(QIODevice::WriteOnly | QIODevice::Text));
    fe.write("int foo = 999;\n");
  }

  auto& mw = gridlock::tests::acquireSharedMainWindow(1440, 900);
  mw.show();
  QVERIFY(QTest::qWaitForWindowExposed(&mw));
  QVERIFY(mw.switchWorkspaceDirectory(wsDir.path()));
  mw.loadSourceFile(fileA);
  QApplication::processEvents();

  auto* tabMgr = mw.editorTabManager();
  QVERIFY(tabMgr != nullptr);
  auto* sv = tabMgr->currentSourceCodeView();
  QVERIFY(sv != nullptr);
  auto* findBar = sv->findBar();
  QVERIFY(findBar != nullptr);

  // 1. InlineFindBar Whole Word (W), Regex (.*), and Replace row (Ctrl+H) with single-undo Replace All.
  sv->setFocus();
  QTest::keyClick(sv, Qt::Key_H, Qt::ControlModifier);
  QApplication::processEvents();
  QVERIFY(findBar->isVisible() && findBar->isReplaceVisible());

  auto* wholeWordBtn = findBar->findChild<QToolButton*>(QStringLiteral("inlineFindWholeWordBtn"));
  auto* regexBtn = findBar->findChild<QToolButton*>(QStringLiteral("inlineFindRegexBtn"));
  auto* replaceEdit = findBar->findChild<QLineEdit*>(QStringLiteral("inlineReplaceEdit"));
  auto* replaceBtn = findBar->findChild<QPushButton*>(QStringLiteral("inlineReplaceOneBtn"));
  auto* replaceAllBtn = findBar->findChild<QPushButton*>(QStringLiteral("inlineReplaceAllBtn"));
  QVERIFY(wholeWordBtn && regexBtn && replaceEdit && replaceBtn && replaceAllBtn);

  findBar->setSearchText(QStringLiteral("foo"));
  wholeWordBtn->setChecked(true);
  QApplication::processEvents();
  // Whole word "foo" matches line 1 ("foo") and line 3 ("foo"), NOT "foobar" or "foo_next".
  QCOMPARE(findBar->matchCount(), 2);

  replaceEdit->setText(QStringLiteral("baz"));
  replaceBtn->click();
  QApplication::processEvents();
  QVERIFY(sv->toPlainText().contains(QStringLiteral("int baz = 1;")));
  QVERIFY(sv->toPlainText().contains(QStringLiteral("int foobar = 2;")));
  QCOMPARE(findBar->matchCount(), 1);

  wholeWordBtn->setChecked(false);
  regexBtn->setChecked(true);
  findBar->setSearchText(QStringLiteral("baz|foobar"));
  replaceEdit->setText(QStringLiteral("item"));
  QApplication::processEvents();
  QCOMPARE(findBar->matchCount(), 2);
  replaceAllBtn->click();
  QApplication::processEvents();
  QVERIFY(sv->toPlainText().contains(QStringLiteral("int item = 1;")));
  QVERIFY(sv->toPlainText().contains(QStringLiteral("int item = 2;")));

  // Single undo restores both Replace All edits at once.
  sv->undo();
  QApplication::processEvents();
  QVERIFY(sv->toPlainText().contains(QStringLiteral("int baz = 1;")));
  QVERIFY(sv->toPlainText().contains(QStringLiteral("int foobar = 2;")));
  // Revert fileA cleanly so workspace search sees original contents.
  sv->undo();
  QApplication::processEvents();
  QVERIFY(tabMgr->saveAllModifiedTabs() >= 0);
  findBar->closeBar();

  // 2. FindInFilesDockWidget hosted natively in #BottomConsoleTabs (Ctrl+Shift+F / Ctrl+Shift+H)
  //    with checked-match replacement, open-buffer sync, and Search Everywhere handoff.
  QCOMPARE(gridlock::core::ShortcutManager::instance().shortcutForAction(QStringLiteral("edit.find_in_files")),
           QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F));
  QCOMPARE(gridlock::core::ShortcutManager::instance().shortcutForAction(QStringLiteral("edit.replace_in_files")),
           QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_H));

  auto* bottomTabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"));
  auto* findDock = mw.findInFilesDock();
  QVERIFY(bottomTabs != nullptr && findDock != nullptr);
  QVERIFY2(mw.findChild<QDockWidget*>(QStringLiteral("FindInFilesDockHost")) == nullptr,
           "FindInFilesDockWidget must live inside #BottomConsoleTabs without a FindInFilesDockHost QDockWidget");
  QVERIFY2(bottomTabs->indexOf(findDock) >= 0,
           "FindInFilesDockWidget must be hosted directly inside #BottomConsoleTabs");

  // Triggering Ctrl+Shift+F from MPI perspective activates Find in Files inside #BottomConsoleTabs.
  mw.setWorkspacePerspective(QStringLiteral("MPI"));
  QApplication::processEvents();
  QTest::keyClick(&mw, Qt::Key_F, Qt::ControlModifier | Qt::ShiftModifier);
  QApplication::processEvents();
  QCOMPARE(bottomTabs->currentWidget(), static_cast<QWidget*>(findDock));
  QVERIFY(findDock->isVisible());

  auto* queryEdit = findDock->findChild<QLineEdit*>(QStringLiteral("findInFilesQueryEdit"));
  auto* replEdit = findDock->findChild<QLineEdit*>(QStringLiteral("findInFilesReplaceEdit"));
  auto* incEdit = findDock->findChild<QLineEdit*>(QStringLiteral("findInFilesIncludeEdit"));
  auto* excEdit = findDock->findChild<QLineEdit*>(QStringLiteral("findInFilesExcludeEdit"));
  auto* caseBtn = findDock->findChild<QToolButton*>(QStringLiteral("findInFilesCaseBtn"));
  auto* wwBtn = findDock->findChild<QToolButton*>(QStringLiteral("findInFilesWholeWordBtn"));
  auto* findRegexBtn = findDock->findChild<QToolButton*>(QStringLiteral("findInFilesRegexBtn"));
  auto* findBtn = findDock->findChild<QPushButton*>(QStringLiteral("findInFilesSearchBtn"));
  auto* repCheckedBtn = findDock->findChild<QPushButton*>(QStringLiteral("findInFilesReplaceCheckedBtn"));
  auto* tree = findDock->findChild<QTreeWidget*>(QStringLiteral("findInFilesResultsTree"));
  QVERIFY(queryEdit && replEdit && incEdit && excEdit && caseBtn && wwBtn && findRegexBtn && findBtn && repCheckedBtn && tree);

  // 3. Search Everywhere (Text mode) -> Open in Find in Files transfers query and Aa/W/.* flags.
  mw.setWorkspacePerspective(QStringLiteral("Source"));
  QApplication::processEvents();
  mw.openSearchEverywhere(static_cast<int>(gridlock::core::utils::SearchScope::Text), QStringLiteral("foo"));
  QApplication::processEvents();
  auto* palDlg = mw.findChild<gridlock::ui::CommandPaletteDialog*>(QStringLiteral("CommandPaletteDialog"));
  QVERIFY(palDlg != nullptr && palDlg->isVisible());
  palDlg->setCaseSensitive(true);
  palDlg->setWholeWord(true);
  palDlg->setRegexEnabled(false);
  auto* openInFindBtn = palDlg->findChild<QToolButton*>(QStringLiteral("paletteOpenInFindDockBtn"));
  QVERIFY2(openInFindBtn != nullptr && openInFindBtn->isVisible(),
           "Search Everywhere Text mode must show #paletteOpenInFindDockBtn");
  openInFindBtn->click();
  QApplication::processEvents();
  QVERIFY2(!palDlg->isVisible(), "Opening in Find in Files must close the Search Everywhere popup");
  QCOMPARE(bottomTabs->currentWidget(), static_cast<QWidget*>(findDock));
  QVERIFY(findDock->isVisible());
  QCOMPARE(queryEdit->text(), QStringLiteral("foo"));
  QVERIFY(caseBtn->isChecked() && wwBtn->isChecked() && !findRegexBtn->isChecked());
  QTRY_VERIFY_WITH_TIMEOUT(tree->topLevelItemCount() >= 2, 3000);

  // Verify Alt+Return shortcut inside Search Everywhere Text mode also hands off to Find in Files.
  mw.openSearchEverywhere(static_cast<int>(gridlock::core::utils::SearchScope::Text), QStringLiteral("foobar"));
  QApplication::processEvents();
  QVERIFY(palDlg->isVisible());
  palDlg->setCaseSensitive(false);
  palDlg->setWholeWord(false);
  QTest::keyClick(palDlg->inputEdit(), Qt::Key_Return, Qt::AltModifier);
  QApplication::processEvents();
  QVERIFY(!palDlg->isVisible());
  QCOMPARE(bottomTabs->currentWidget(), static_cast<QWidget*>(findDock));
  QCOMPARE(queryEdit->text(), QStringLiteral("foobar"));
  QVERIFY(!caseBtn->isChecked() && !wwBtn->isChecked());
  QTRY_VERIFY_WITH_TIMEOUT(tree->topLevelItemCount() == 1, 3000);

  caseBtn->setChecked(false);

  // Verify unified typography: tree chrome uses uiFont(), matched code previews use codeFont().
  QVERIFY(!QFontInfo(tree->font()).fixedPitch());
  QVERIFY(std::abs(tree->font().pointSizeF() - gridlock::core::ThemeManager::uiFont().pointSizeF()) <= 0.5);

  queryEdit->setText(QStringLiteral("foo"));
  replEdit->setText(QStringLiteral("omega"));
  incEdit->setText(QStringLiteral("*.cpp"));
  excEdit->setText(QStringLiteral("!build/*"));
  wwBtn->setChecked(true);
  findBtn->click();
  QTRY_VERIFY_WITH_TIMEOUT(tree->topLevelItemCount() == 2, 3000);

  // Check that matched child rows carry codeFont().
  QTreeWidgetItem* firstFileItem = tree->topLevelItem(0);
  QVERIFY(firstFileItem && firstFileItem->childCount() >= 1);
  const QFont previewFont = firstFileItem->child(0)->font(1);
  QVERIFY(QFontInfo(previewFont).fixedPitch());

  // Uncheck the second match in beta.cpp so only checked matches are replaced.
  for (int i = 0; i < tree->topLevelItemCount(); ++i) {
    QTreeWidgetItem* fItem = tree->topLevelItem(i);
    if (fItem->text(0).contains(QStringLiteral("beta.cpp")) && fItem->childCount() >= 2) {
      fItem->child(1)->setCheckState(0, Qt::Unchecked);
    }
  }

  // Keep fileA open in EditorTabManager and fileB closed on disk; Replace Checked must sync both!
  repCheckedBtn->click();
  QTRY_VERIFY_WITH_TIMEOUT(sv->toPlainText().contains(QStringLiteral("int omega = 1;")), 3000);
  QVERIFY(sv->toPlainText().contains(QStringLiteral("int foo_next = omega + 3;")));

  QFile fbCheck(fileB);
  QVERIFY(fbCheck.open(QIODevice::ReadOnly | QIODevice::Text));
  const QString betaText = QString::fromUtf8(fbCheck.readAll());
  QVERIFY(betaText.contains(QStringLiteral("int omega = 10;")));
  QVERIFY(betaText.contains(QStringLiteral("int other = foo * 2;")));

  QFile feCheck(excludedFile);
  QVERIFY(feCheck.open(QIODevice::ReadOnly | QIODevice::Text));
  QCOMPARE(QString::fromUtf8(feCheck.readAll()), QStringLiteral("int foo = 999;\n"));

  // 3. UX-020/021/040: InlineFindBar Escape from focused toggle button, responsive options wrap,
  //    read-only Replace disabling + tooltip, and invalid regex error tooltip + border property.
  {
    gridlock::ui::SourceCodeView roView;
    roView.resize(300, 260);
    roView.setPlainText(QStringLiteral("alpha beta gamma\n"));
    roView.setReadOnly(true);
    roView.show();
    auto* roFind = roView.findBar();
    QVERIFY(roFind != nullptr);
    roFind->openReplaceAndFocus();
    QApplication::processEvents();
    QVERIFY(roFind->isVisible());
    QVERIFY(roFind->isOptionsRowWrapped());

    auto* roReplEdit = roFind->findChild<QLineEdit*>(QStringLiteral("inlineReplaceEdit"));
    auto* roReplOne = roFind->findChild<QPushButton*>(QStringLiteral("inlineReplaceOneBtn"));
    auto* roReplAll = roFind->findChild<QPushButton*>(QStringLiteral("inlineReplaceAllBtn"));
    QVERIFY(roReplEdit && roReplOne && roReplAll);
    QVERIFY(!roReplEdit->isEnabled() && !roReplOne->isEnabled() && !roReplAll->isEnabled());
    QVERIFY(roReplOne->toolTip().contains(QStringLiteral("read-only"), Qt::CaseInsensitive));

    roFind->setRegex(true);
    roFind->setSearchText(QStringLiteral("[unclosed"));
    QApplication::processEvents();
    QVERIFY(roFind->findEdit()->property("gl_invalid_regex").toBool());
    QVERIFY(!roFind->findEdit()->toolTip().isEmpty());
    QVERIFY(!roFind->regexErrorString().isEmpty());

    roView.resize(900, 260);
    QApplication::processEvents();
    QVERIFY(!roFind->isOptionsRowWrapped());

    // Pressing Escape while focus is on the Regex toggle button must close InlineFindBar.
    roFind->regexButton()->setFocus();
    QTest::keyClick(roFind->regexButton(), Qt::Key_Escape);
    QApplication::processEvents();
    QVERIFY(!roFind->isVisible());
  }

  // 4. UX-023/024: ProjectExplorerWidget Enter (activated) file opening and async file filter indexing.
  {
    gridlock::ui::ProjectExplorerWidget explorer;
    explorer.resize(320, 480);
    explorer.show();
    explorer.setRootPath(wsDir.path());
    QApplication::processEvents();

    auto* filterEdit = explorer.findChild<QLineEdit*>(QStringLiteral("explorerFilterEdit"));
    auto* treeView = explorer.findChild<QTreeView*>();
    QVERIFY(filterEdit != nullptr && treeView != nullptr);

    QSignalSpy openSpy(&explorer, &gridlock::ui::ProjectExplorerWidget::fileDoubleClicked);
    filterEdit->setText(QStringLiteral("alpha.cpp"));
    QTRY_VERIFY_WITH_TIMEOUT(treeView->model() != nullptr && treeView->model()->rowCount() >= 1 &&
                                 treeView->model()->index(0, 0).data().toString() != QStringLiteral("Indexing..."),
                             3000);

    // Locate the leaf item for alpha.cpp in the filtered model and activate via Enter/Return.
    QModelIndex targetIdx = treeView->model()->index(0, 0);
    while (treeView->model()->rowCount(targetIdx) > 0) {
      targetIdx = treeView->model()->index(0, 0, targetIdx);
    }
    QVERIFY(targetIdx.isValid());
    treeView->setCurrentIndex(targetIdx);
    treeView->setFocus();
    QTest::keyClick(treeView, Qt::Key_Return);
    QApplication::processEvents();
    QCOMPARE(openSpy.count(), 1);
    QVERIFY(openSpy.at(0).at(0).toString().endsWith(QStringLiteral("alpha.cpp")));

    // UX-042/048: Collapse-all button uses drawn vector icon + tooltip (no PUA glyph),
    // and dock header hover uses ThemePalette::hoverHex instead of hardcoded rgba(255,255,255,0.1).
    auto* collapseBtn = explorer.findChild<QPushButton*>(QStringLiteral("explorerCollapseAllBtn"));
    QVERIFY(collapseBtn != nullptr);
    QVERIFY(collapseBtn->text().isEmpty());
    QVERIFY(!collapseBtn->icon().isNull());
    QCOMPARE(collapseBtn->toolTip(), QStringLiteral("Collapse All Folders"));
    QVERIFY(!explorer.styleSheet().contains(QStringLiteral("rgba(255, 255, 255")));
    const auto activePal = gridlock::core::ThemeManager::activePalette();
    QVERIFY(explorer.styleSheet().contains(activePal.hoverHex, Qt::CaseInsensitive));
  }

  // 5. UX-043/046/047: CSV preview tab populates EditorBreadcrumbBar (not "No file open"),
  //    FileIconProvider caches colorize setting, and gutter hover on PC line uses OpenHandCursor.
  {
    const QString csvPath = wsDir.filePath(QStringLiteral("src/metrics.csv"));
    {
      QFile csvFile(csvPath);
      QVERIFY(csvFile.open(QIODevice::WriteOnly | QIODevice::Text));
      csvFile.write("rank,step,residual\n");
      const QByteArray row("0,1,0.0001234567890123456789\n");
      for (int i = 0; i < 11000; ++i) csvFile.write(row);
    }
    tabMgr->openFile(csvPath);
    QApplication::processEvents();
    QVERIFY(tabMgr->currentSourceCodeView() == nullptr);
    QVERIFY(tabMgr->breadcrumbBar() != nullptr);
    const QStringList segs = tabMgr->breadcrumbBar()->segmentTexts();
    QVERIFY2(segs.contains(QStringLiteral("metrics.csv")),
             qPrintable(segs.join(QStringLiteral(" > "))));

    gridlock::ui::FileIconProvider iconProvider;
    QVERIFY(!iconProvider.icon(QFileInfo(QStringLiteral("kernel.cu"))).isNull());
    QVERIFY(!iconProvider.icon(QFileInfo(QStringLiteral("script.py"))).isNull());
    QVERIFY(!iconProvider.icon(QFileInfo(QStringLiteral("meson.build"))).isNull());

    gridlock::ui::SourceCodeView pcView;
    pcView.resize(500, 240);
    pcView.setPlainText(QStringLiteral("line1\nline2\nline3\n"));
    pcView.setExecutionLine(2);
    pcView.setHoveredGutterLine(2);
    auto* gutter = pcView.findChild<gridlock::ui::editor::EditorGutter*>();
    QVERIFY(gutter != nullptr);
    QCOMPARE(gutter->cursor().shape(), Qt::OpenHandCursor);
  }

  // 6. UX-022/026/029/037/039: DisassemblyView Space scoping, light-theme AsmSyntaxHighlighter,
  //    empty-state placeholders, and MemView two-row themed hex toolbar + empty placeholder.
  {
    auto& tm = gridlock::core::ThemeManager::instance();
    const QString savedTheme = tm.activeThemeId();
    tm.applyTheme(QStringLiteral("daylight_light"), false);

    gridlock::ui::DisassemblyView disasm;
    disasm.resize(640, 420);
    disasm.show();
    disasm.reloadStyle();

    auto* linearEdit = disasm.findChild<QPlainTextEdit*>(QStringLiteral("cutterLinearDisasm"));
    auto* decompEdit = disasm.findChild<QPlainTextEdit*>(QStringLiteral("cutterDecompilerView"));
    auto* cfgView = disasm.findChild<QGraphicsView*>(QStringLiteral("cutterCfgGraphView"));
    auto* stepiBtn = disasm.findChild<QPushButton*>(QStringLiteral("disasmStepiBtn"));
    QVERIFY(linearEdit && decompEdit && cfgView && stepiBtn);
    QVERIFY(!linearEdit->placeholderText().isEmpty());
    QVERIFY(!decompEdit->placeholderText().isEmpty());
    QVERIFY(cfgView->scene() != nullptr && !cfgView->scene()->items().isEmpty());

    // Pressing Space while a header button has focus must trigger the button, NOT toggle CFG mode.
    QSignalSpy stepiSpy(&disasm, &gridlock::ui::DisassemblyView::stepInstructionRequested);
    QVERIFY(!disasm.isGraphMode());
    stepiBtn->setFocus();
    QTest::keyClick(stepiBtn, Qt::Key_Space);
    QApplication::processEvents();
    QCOMPARE(stepiSpy.count(), 1);
    QVERIFY(!disasm.isGraphMode());

    // Light-theme AsmSyntaxHighlighter branch/call/comment colors must pass WCAG AA (>= 4.5:1) on light canvas.
    disasm.updateDisassembly(QStringLiteral("0x00401000 <main>: jmp 0x00401010 ; branch\n0x00401010 <main+16>: call 0x00401050\n"));
    QApplication::processEvents();
    const QColor lightBg(tm.activePalette().canvasHex);
    const QTextBlock b0 = disasm.document()->findBlockByNumber(0);
    QVERIFY(b0.isValid() && b0.layout() != nullptr);
    bool checkedBranch = false;
    for (const auto& fmtRange : b0.layout()->formats()) {
      const QString slice = b0.text().mid(fmtRange.start, fmtRange.length);
      if (slice == QStringLiteral("jmp")) {
        const double ratio = gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(
            fmtRange.format.foreground().color(), lightBg);
        QVERIFY2(ratio >= 4.5, qPrintable(QStringLiteral("jmp contrast=%1").arg(ratio)));
        checkedBranch = true;
      }
    }
    QVERIFY(checkedBranch);

    gridlock::ui::MemView memView;
    memView.resize(520, 380);
    memView.show();
    memView.reloadStyle();
    auto* hexBar = memView.findChild<QWidget*>(QStringLiteral("cutterMemHexToolbar"));
    auto* row1 = memView.findChild<QWidget*>(QStringLiteral("cutterMemHexRow1"));
    auto* row2 = memView.findChild<QWidget*>(QStringLiteral("cutterMemHexRow2"));
    auto* dumpEdit = memView.findChild<QTextEdit*>(QStringLiteral("cutterHexDumpEdit"));
    QVERIFY(hexBar && row1 && row2 && dumpEdit);
    QVERIFY(hexBar->styleSheet().contains(QStringLiteral("#cutterMemHexToolbar")));
    QVERIFY(!dumpEdit->placeholderText().isEmpty());

    tm.applyTheme(savedTheme, false);
  }

  // 7. UX-030/035/036/038/044: MemoryTreemapCanvas StrongFocus keyboard nav + idle Refresh gating,
  //    ServerRackView light-theme badge polarity, RegisterView idle ABI hiding + theme refresh,
  //    and SpackManager backend button gating + placeholder.
  {
    auto& tm = gridlock::core::ThemeManager::instance();
    const QString savedTheme = tm.activeThemeId();

    gridlock::ui::MemoryProfilerWidget profiler;
    profiler.resize(560, 420);
    profiler.show();
    auto* refreshBtn = profiler.findChild<QPushButton*>(QStringLiteral("memProfileRefreshBtn"));
    auto* canvas = profiler.findChild<gridlock::ui::MemoryTreemapCanvas*>(QStringLiteral("memoryTreemapCanvas"));
    auto* row1 = profiler.findChild<QWidget*>(QStringLiteral("memProfileControlRow1"));
    auto* row2 = profiler.findChild<QWidget*>(QStringLiteral("memProfileControlRow2"));
    QVERIFY(refreshBtn && canvas && row1 && row2);
    QVERIFY(!refreshBtn->isEnabled());
    QVERIFY(!refreshBtn->toolTip().isEmpty());
    QCOMPARE(canvas->focusPolicy(), Qt::StrongFocus);

    QVector<gridlock::ui::MemoryProfileEntry> fakeEntries;
    gridlock::ui::MemoryProfileEntry e0;
    e0.name = QStringLiteral("libc.so.6"); e0.liveBytes = 4096 * 1024; e0.startAddress = 0x7f000000ULL; e0.color = QColor("#0284c7");
    gridlock::ui::MemoryProfileEntry e1;
    e1.name = QStringLiteral("libmpi.so"); e1.liveBytes = 2048 * 1024; e1.startAddress = 0x7f400000ULL; e1.color = QColor("#059669");
    fakeEntries << e0 << e1;
    canvas->setEntries(fakeEntries, e0.liveBytes + e1.liveBytes);
    QSignalSpy actSpy(canvas, &gridlock::ui::MemoryTreemapCanvas::addressActivated);
    canvas->setFocus();
    QTest::keyClick(canvas, Qt::Key_Right);
    QCOMPARE(canvas->selectedEntryIndex(), 0);
    QTest::keyClick(canvas, Qt::Key_Right);
    QCOMPARE(canvas->selectedEntryIndex(), 1);
    QTest::keyClick(canvas, Qt::Key_Return);
    QCOMPARE(actSpy.count(), 1);
    QCOMPARE(actSpy.at(0).at(0).toULongLong(), 0x7f400000ULL);

    // UX-035: Light-theme ServerRackView badge colors meet WCAG AA (>= 4.5:1) against light card fill.
    tm.applyTheme(QStringLiteral("daylight_light"), false);
    const QColor lightCard(tm.activePalette().headerHex);
    QVERIFY(gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(
                gridlock::ui::ServerRackView::badgeColorForState(QStringLiteral("running")), lightCard) >= 4.5);
    QVERIFY(gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(
                gridlock::ui::ServerRackView::badgeColorForState(QStringLiteral("stopped")), lightCard) >= 4.5);

    // UX-036: RegisterView hides ABI section when idle and refreshes SIMD tree on theme switch.
    gridlock::ui::RegisterView regView;
    regView.resize(420, 480);
    regView.show();
    auto* abiSection = regView.findChild<QWidget*>(QStringLiteral("abiArgsSection"));
    QVERIFY(abiSection != nullptr);
    QVERIFY(!abiSection->isVisible());
    regView.updateRegisters({{QStringLiteral("rdi"), QStringLiteral("0x00007fffffff1000")},
                             {QStringLiteral("rax"), QStringLiteral("0x1")}});
    QApplication::processEvents();
    QVERIFY(abiSection->isVisible());

    // UX-044: SpackManager disables fetch button when backend is null and sets console placeholder.
    gridlock::ui::SpackManager spack(nullptr);
    auto* fetchBtn = spack.findChild<QPushButton*>(QStringLiteral("spackFetchButton"));
    auto* spackConsole = spack.findChild<QPlainTextEdit*>(QStringLiteral("spackConsoleEdit"));
    QVERIFY(fetchBtn && spackConsole);
    QVERIFY(!fetchBtn->isEnabled());
    QVERIFY(!fetchBtn->toolTip().isEmpty());
    QVERIFY(!spackConsole->placeholderText().isEmpty());

    tm.applyTheme(savedTheme, false);
  }

  // 8. UX-052/066/067/082: FindInFilesDockWidget async replace + returnPressed + :disabled/error QSS + full-width globs,
  //    and GdbConsoleWidget completion popup width clamping, FocusOut dismissal, ::item:selected QSS & clear button.
  {
    const QString fileC = wsDir.filePath(QStringLiteral("src/gamma.cpp"));
    {
      QFile fc(fileC);
      QVERIFY(fc.open(QIODevice::WriteOnly | QIODevice::Text));
      fc.write("int alpha_tok = 1;\nint alpha_tok_two = alpha_tok + 2;\n");
    }

    gridlock::ui::FindInFilesDockWidget standaloneFind;
    standaloneFind.resize(520, 320);
    standaloneFind.setWorkspaceRoot(wsDir.path());
    standaloneFind.show();
    QApplication::processEvents();

    auto* qEdit = standaloneFind.findChild<QLineEdit*>(QStringLiteral("findInFilesQueryEdit"));
    auto* rEdit = standaloneFind.findChild<QLineEdit*>(QStringLiteral("findInFilesReplaceEdit"));
    auto* inc = standaloneFind.findChild<QLineEdit*>(QStringLiteral("findInFilesIncludeEdit"));
    auto* exc = standaloneFind.findChild<QLineEdit*>(QStringLiteral("findInFilesExcludeEdit"));
    auto* regexToggle = standaloneFind.findChild<QToolButton*>(QStringLiteral("findInFilesRegexBtn"));
    auto* searchBtn = standaloneFind.findChild<QPushButton*>(QStringLiteral("findInFilesSearchBtn"));
    auto* statusLbl = standaloneFind.findChild<QLabel*>(QStringLiteral("findInFilesStatusLabel"));
    auto* resTree = standaloneFind.findChild<QTreeWidget*>(QStringLiteral("findInFilesResultsTree"));
    QVERIFY(qEdit && rEdit && inc && exc && regexToggle && searchBtn && statusLbl && resTree);

    // UX-066: :disabled QSS, error-color QSS, and full-width Include/Exclude glob row spanning all columns.
    const auto activePal = gridlock::core::ThemeManager::activePalette();
    QVERIFY(standaloneFind.styleSheet().contains(QStringLiteral("QPushButton:disabled")));
    QVERIFY(standaloneFind.styleSheet().contains(QStringLiteral("statusError=\"true\"")));
    QVERIFY(standaloneFind.styleSheet().contains(activePal.errorHex, Qt::CaseInsensitive));
    QVERIFY2(exc->geometry().right() > searchBtn->geometry().left(),
             "Include/Exclude glob row must span across the full grid width");

    // Invalid regex triggers error status property (styled with pal.errorHex).
    regexToggle->setChecked(true);
    qEdit->setText(QStringLiteral("[unclosed"));
    standaloneFind.runSearch();
    QApplication::processEvents();
    QVERIFY(statusLbl->property("statusError").toBool());
    QVERIFY(statusLbl->text().contains(QStringLiteral("Invalid pattern")));

    // Valid search + returnPressed on m_replaceEdit triggers async replaceChecked().
    regexToggle->setChecked(false);
    inc->setText(QStringLiteral("gamma.cpp"));
    qEdit->setText(QStringLiteral("alpha_tok"));
    rEdit->setText(QStringLiteral("delta_tok"));
    standaloneFind.runSearch();
    QTRY_VERIFY_WITH_TIMEOUT(resTree->topLevelItemCount() == 1, 3000);
    QVERIFY(!statusLbl->property("statusError").toBool());

    QSignalSpy modSpy(&standaloneFind, &gridlock::ui::FindInFilesDockWidget::filesModified);
    rEdit->setFocus();
    QTest::keyClick(rEdit, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(modSpy.count() >= 1, 3000);
    {
      QFile fcRead(fileC);
      QVERIFY(fcRead.open(QIODevice::ReadOnly | QIODevice::Text));
      const QString updated = QString::fromUtf8(fcRead.readAll());
      QVERIFY(updated.contains(QStringLiteral("int delta_tok = 1;")));
    }

    // UX-052: replaceAll() with headless opt-out property executes asynchronously via QtConcurrent.
    qEdit->setText(QStringLiteral("delta_tok"));
    rEdit->setText(QStringLiteral("sigma_tok"));
    standaloneFind.runSearch();
    QTRY_VERIFY_WITH_TIMEOUT(resTree->topLevelItemCount() == 1, 3000);
    standaloneFind.setProperty("skipReplaceAllConfirmation", true);
    const int beforeModCount = modSpy.count();
    standaloneFind.replaceAll();
    QTRY_VERIFY_WITH_TIMEOUT(modSpy.count() > beforeModCount, 3000);
    {
      QFile fcRead(fileC);
      QVERIFY(fcRead.open(QIODevice::ReadOnly | QIODevice::Text));
      const QString updated = QString::fromUtf8(fcRead.readAll());
      QVERIFY(updated.contains(QStringLiteral("int sigma_tok = 1;")));
    }

    // UX-067 & UX-082: GdbConsoleWidget clearable filter, tooltips, ::item:selected QSS,
    // narrow-dock completion popup clamping, and FocusOut dismissal.
    gridlock::ui::GdbConsoleWidget gdbConsole;
    gdbConsole.resize(200, 260);
    gdbConsole.show();
    QApplication::processEvents();

    auto* consoleFilter = gdbConsole.findChild<QLineEdit*>(QStringLiteral("gdbConsoleFilterEdit"));
    auto* consoleCmd = gdbConsole.findChild<QLineEdit*>(QStringLiteral("gdbConsoleCommandEdit"));
    auto* consoleClear = gdbConsole.findChild<QPushButton*>(QStringLiteral("gdbConsoleClearBtn"));
    auto* consoleExec = gdbConsole.findChild<QPushButton*>(QStringLiteral("gdbConsoleExecuteBtn"));
    auto* popup = gdbConsole.findChild<QListWidget*>(QStringLiteral("GdbCompletionPopup"));
    QVERIFY(consoleFilter && consoleCmd && consoleClear && consoleExec && popup);
    QVERIFY(consoleFilter->isClearButtonEnabled());
    QVERIFY(!consoleFilter->toolTip().isEmpty());
    QVERIFY(!consoleClear->toolTip().isEmpty());
    QVERIFY(!consoleExec->toolTip().isEmpty());
    QVERIFY(popup->styleSheet().contains(QStringLiteral("::item:selected")));

    consoleCmd->setFocus();
    consoleCmd->setText(QStringLiteral("info "));
    consoleCmd->setCursorPosition(5);
    gdbConsole.onConsoleCompletionsReady(
        QStringLiteral("info "),
        {QStringLiteral("info args"), QStringLiteral("info breakpoints"), QStringLiteral("info locals")});
    QApplication::processEvents();
    QVERIFY(popup->isVisible());
    QVERIFY2(popup->width() <= (std::max)(120, gdbConsole.width() - 16),
             qPrintable(QStringLiteral("popup width=%1 console width=%2").arg(popup->width()).arg(gdbConsole.width())));

    // FocusOut from command input dismisses the completion popup.
    QFocusEvent focusOutEv(QEvent::FocusOut, Qt::OtherFocusReason);
    QApplication::sendEvent(consoleCmd, &focusOutEv);
    QApplication::processEvents();
    QVERIFY(!popup->isVisible());
  }

  // 9. Hardening Row #33: InlineFindBar invalid-regex error/recovery on QPlainTextEdit,
  //    WorkspaceReplaceEngine + FindInFilesDockWidget catastrophic-backtracking timeout guard,
  //    and large-workspace rapid search cancellation + mid-flight destructor safety.
  {
    QPlainTextEdit plainHost;
    plainHost.setPlainText(QStringLiteral("alpha_1 beta_2 alpha_3\n"));
    gridlock::ui::InlineFindBar plainFind(&plainHost);
    plainFind.openReplaceAndFocus();
    plainFind.setRegex(true);

    for (const QString& badPat : {QStringLiteral("(unclosed"), QStringLiteral("*bad"), QStringLiteral("[a-")}) {
      plainFind.setSearchText(badPat);
      QApplication::processEvents();
      QVERIFY(plainFind.findEdit()->property("gl_invalid_regex").toBool());
      QVERIFY(!plainFind.regexErrorString().isEmpty());
      QCOMPARE(plainFind.matchCount(), 0);
      QVERIFY(!plainFind.replaceCurrent());
      QCOMPARE(plainFind.replaceAll(), 0);
    }

    plainFind.setSearchText(QStringLiteral("alpha_\\d+"));
    QApplication::processEvents();
    QVERIFY(!plainFind.findEdit()->property("gl_invalid_regex").toBool());
    QVERIFY(plainFind.regexErrorString().isEmpty());
    QCOMPARE(plainFind.matchCount(), 2);

    // Catastrophic-backtracking safety/timeout guard (engine + dock UI).
    QTemporaryDir stressWs;
    QVERIFY(stressWs.isValid());
    {
      QFile evilFile(stressWs.filePath(QStringLiteral("backtrack.txt")));
      QVERIFY(evilFile.open(QIODevice::WriteOnly | QIODevice::Text));
      evilFile.write((QString(64, QLatin1Char('a')) + QStringLiteral("!\n")).toUtf8());
    }

    gridlock::core::utils::WorkspaceReplaceRequest btReq;
    btReq.workspaceRoot = stressWs.path();
    btReq.query = QStringLiteral("(a+)+$");
    btReq.options.useRegex = true;
    btReq.regexTimeout = std::chrono::milliseconds(100);
    QElapsedTimer btTimer;
    btTimer.start();
    const auto btRes = gridlock::core::utils::WorkspaceReplaceEngine::preview(btReq);
    QVERIFY2(btTimer.elapsed() < 2500,
             qPrintable(QStringLiteral("Backtracking guard took %1 ms").arg(btTimer.elapsed())));
    QVERIFY(btRes.valid);
    QVERIFY(btRes.timedOut);
    QVERIFY(!btRes.errorString.isEmpty());

    gridlock::ui::FindInFilesDockWidget stressFind;
    stressFind.setWorkspaceRoot(stressWs.path());
    auto* sqEdit = stressFind.findChild<QLineEdit*>(QStringLiteral("findInFilesQueryEdit"));
    auto* sRegexBtn = stressFind.findChild<QToolButton*>(QStringLiteral("findInFilesRegexBtn"));
    auto* sStatus = stressFind.findChild<QLabel*>(QStringLiteral("findInFilesStatusLabel"));
    auto* sRepAll = stressFind.findChild<QPushButton*>(QStringLiteral("findInFilesReplaceAllBtn"));
    auto* sTree = stressFind.findChild<QTreeWidget*>(QStringLiteral("findInFilesResultsTree"));
    QVERIFY(sqEdit && sRegexBtn && sStatus && sRepAll && sTree);

    sRegexBtn->setChecked(true);
    sqEdit->setText(QStringLiteral("(a+)+$"));
    stressFind.runSearch();
    QTRY_VERIFY_WITH_TIMEOUT(sStatus->property("statusError").toBool() &&
                                 sStatus->text().contains(QStringLiteral("timed out"), Qt::CaseInsensitive),
                             4000);
    QVERIFY(!sRepAll->isEnabled());
    QCOMPARE(sTree->topLevelItemCount(), 0);

    // Large-workspace rapid cancellation stress (220 files, 8 back-to-back searches + mid-flight destruction).
    QTemporaryDir bulkWs;
    QVERIFY(bulkWs.isValid());
    for (int i = 0; i < 220; ++i) {
      QFile f(bulkWs.filePath(QStringLiteral("mod_%1.cpp").arg(i, 3, 10, QLatin1Char('0'))));
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("int COMMON_TOKEN = 1;\nint filler_line_alpha = 2;\n");
      if (i == 219) f.write("int UNIQUE_FINAL_NEEDLE_999 = 42;\n");
    }

    sRegexBtn->setChecked(false);
    stressFind.setWorkspaceRoot(bulkWs.path());
    for (int burst = 0; burst < 7; ++burst) {
      sqEdit->setText((burst % 2 == 0) ? QStringLiteral("COMMON_TOKEN") : QStringLiteral("filler_line_alpha"));
      stressFind.runSearch();
    }
    sqEdit->setText(QStringLiteral("UNIQUE_FINAL_NEEDLE_999"));
    stressFind.runSearch();
    QTRY_VERIFY_WITH_TIMEOUT(sTree->topLevelItemCount() == 1 &&
                                 sStatus->text().contains(QStringLiteral("1 matches in 1 files")),
                             5000);
    QVERIFY(sTree->topLevelItem(0)->text(0).contains(QStringLiteral("mod_219.cpp")));

    // Destroying FindInFilesDockWidget while an async workspace scan is in-flight cancels and joins cleanly.
    auto ephemeralFind = std::make_unique<gridlock::ui::FindInFilesDockWidget>();
    ephemeralFind->setWorkspaceRoot(bulkWs.path());
    auto* eQuery = ephemeralFind->findChild<QLineEdit*>(QStringLiteral("findInFilesQueryEdit"));
    QVERIFY(eQuery != nullptr);
    eQuery->setText(QStringLiteral("COMMON_TOKEN"));
    ephemeralFind->runSearch();
    ephemeralFind.reset();
    QApplication::processEvents();
  }

  mw.hide();
}
