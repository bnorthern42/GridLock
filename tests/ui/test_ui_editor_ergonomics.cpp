/**
 * @file test_ui_editor_ergonomics.cpp
 * @brief Headless QTest coverage for smart auto-indent, bracket/quote auto-close + matching highlights, and EditorBreadcrumbBar.
 */

#include "test_ui.hpp"

#include <cmath>

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFontInfo>
#include <QImage>
#include <QMenu>
#include <QPushButton>
#include <QScrollBar>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QFocusEvent>
#include <QHeaderView>
#include <QTableView>
#include <QTextCursor>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtTest/QtTest>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/editor/EditorController.hpp"
#include "ui/editor/EditorViewport.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/CsvTablePreviewWidget.hpp"
#include "ui/views/editor/EditorBreadcrumbBar.hpp"
#include "ui/views/editor/EventPointVisuals.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/widgets/editor/VimExCommandBar.hpp"

void TestMainWindowUI::testEditorAutoIndentBracketCloseAndBreadcrumbNavigation() {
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

  // 1. Smart Enter auto-indentation in C++ ({, {|}) and Fortran (subroutine, if ... then).
  {
    gridlock::ui::SourceCodeView cppEd;
    cppEd.setLanguageMode(gridlock::ui::SourceCodeView::LanguageMode::Cpp);
    cppEd.resize(640, 320);
    cppEd.show();
    cppEd.setPlainText(QStringLiteral("void f() {"));
    cppEd.setCursorByteOffset(cppEd.bufferEngine().byte_length());
    QTest::keyClick(&cppEd, Qt::Key_Return);
    QApplication::processEvents();
    QCOMPARE(cppEd.toPlainText(), QStringLiteral("void f() {\n    "));

    // Split {|} into {\n    |\n} with matching outer indentation.
    cppEd.setPlainText(QStringLiteral("    if (ok) {}"));
    cppEd.setCursorByteOffset(cppEd.bufferEngine().byte_length() - 1);
    QTest::keyClick(&cppEd, Qt::Key_Return);
    QApplication::processEvents();
    QCOMPARE(cppEd.toPlainText(), QStringLiteral("    if (ok) {\n        \n    }"));
    QCOMPARE(cppEd.cursorLineZeroBased(), 1);
    QCOMPARE(cppEd.cursorColumnZeroBased(), 8);
  }
  {
    gridlock::ui::SourceCodeView fortEd;
    fortEd.setCurrentFile(QStringLiteral("/tmp/solver.f90"));
    fortEd.resize(640, 320);
    fortEd.show();
    fortEd.setPlainText(QStringLiteral("subroutine solve(n)"));
    fortEd.setCursorByteOffset(fortEd.bufferEngine().byte_length());
    QTest::keyClick(&fortEd, Qt::Key_Return);
    QApplication::processEvents();
    QCOMPARE(fortEd.toPlainText(), QStringLiteral("subroutine solve(n)\n    "));

    fortEd.setPlainText(QStringLiteral("    if (x > 0) then"));
    fortEd.setCursorByteOffset(fortEd.bufferEngine().byte_length());
    QTest::keyClick(&fortEd, Qt::Key_Return);
    QApplication::processEvents();
    QCOMPARE(fortEd.toPlainText(), QStringLiteral("    if (x > 0) then\n        "));
  }

  // 2. Auto-close (), [], {}, "", '', skip-over closing delimiter, paired Backspace, and matching bracket highlight.
  {
    gridlock::ui::SourceCodeView ed;
    ed.setLanguageMode(gridlock::ui::SourceCodeView::LanguageMode::Cpp);
    ed.resize(640, 320);
    ed.show();
    ed.setPlainText(QString());
    QApplication::processEvents();

    auto typeChar = [&](QChar ch) {
      QKeyEvent ev(QEvent::KeyPress, ch.unicode(), Qt::NoModifier, QString(ch));
      QApplication::sendEvent(&ed, &ev);
    };

    for (const auto& pair : {std::pair{'(', ')'}, std::pair{'[', ']'}, std::pair{'{', '}'},
                             std::pair{'"', '"'}, std::pair{'\'', '\''}}) {
      ed.setPlainText(QString());
      typeChar(pair.first);
      QCOMPARE(ed.toPlainText(), QString(pair.first) + QString(pair.second));
      QCOMPARE(static_cast<int>(ed.cursorByteOffset()), 1);

      // Typing closing delimiter skips over without duplicating.
      typeChar(pair.second);
      QCOMPARE(ed.toPlainText(), QString(pair.first) + QString(pair.second));
      QCOMPARE(static_cast<int>(ed.cursorByteOffset()), 2);

      // Move back inside and press Backspace -> deletes both empty delimiters.
      ed.setCursorByteOffset(1);
      QTest::keyClick(&ed, Qt::Key_Backspace);
      QVERIFY(ed.toPlainText().isEmpty());
    }

    // Matching bracket overlay highlight & unmatched bracket flag.
    ed.setPlainText(QStringLiteral("int g() { return (1 + 2); }\nint bad = (3;"));
    ed.setCursorByteOffset(8);  // Adjacent to '{'
    QApplication::processEvents();
    QVERIFY(ed.overlaySpans().size() >= 3);  // active line + '{' + '}'

    ed.setCursorByteOffset(static_cast<size_t>(ed.toPlainText().indexOf(QStringLiteral("(3;"))));
    QApplication::processEvents();
    QVERIFY(ed.hasUnmatchedBracketAtCursor());
  }

  // 3. EditorBreadcrumbBar in MainWindow: uiFont(), zero '&' mnemonics, dynamic updates, and symbol jump popup.
  QVERIFY(QDir().mkpath(wsDir.filePath(QStringLiteral("src"))));
  const QString mainCpp = wsDir.filePath(QStringLiteral("src/solver_app.cpp"));
  const QString helperHpp = wsDir.filePath(QStringLiteral("src/solver_helper.hpp"));
  {
    QFile f1(mainCpp);
    QVERIFY(f1.open(QIODevice::WriteOnly | QIODevice::Text));
    f1.write(
        "class Solver {\n"
        "public:\n"
        "    int compute(int x) {\n"
        "        return x * 2;\n"
        "    }\n"
        "};\n"
        "int main() {\n"
        "    Solver s;\n"
        "    return s.compute(5);\n"
        "}\n");
    QFile f2(helperHpp);
    QVERIFY(f2.open(QIODevice::WriteOnly | QIODevice::Text));
    f2.write("#pragma once\ninline int helper_fn() { return 42; }\n");
  }

  auto& mw = gridlock::tests::acquireSharedMainWindow(1440, 900);
  mw.show();
  QVERIFY(QTest::qWaitForWindowExposed(&mw));
  QVERIFY(mw.switchWorkspaceDirectory(wsDir.path()));
  mw.loadSourceFile(mainCpp);
  QApplication::processEvents();

  auto* tabMgr = mw.editorTabManager();
  QVERIFY(tabMgr != nullptr);
  auto* breadcrumb = tabMgr->findChild<gridlock::ui::EditorBreadcrumbBar*>(QStringLiteral("EditorBreadcrumbBar"));
  QVERIFY(breadcrumb != nullptr && breadcrumb->isVisible());
  QVERIFY(!QFontInfo(breadcrumb->font()).fixedPitch());
  QVERIFY(std::abs(breadcrumb->font().pointSizeF() - gridlock::core::ThemeManager::uiFont().pointSizeF()) <= 0.5);

  auto* sv = tabMgr->currentSourceCodeView();
  QVERIFY(sv != nullptr);
  sv->goToLine(4);  // Inside Solver::compute
  QApplication::processEvents();

  const QStringList segTexts = breadcrumb->segmentTexts();
  QVERIFY2(segTexts.contains(QStringLiteral("solver_app.cpp")) &&
               segTexts.contains(QStringLiteral("Solver")) &&
               segTexts.contains(QStringLiteral("compute")),
           qPrintable(segTexts.join(QStringLiteral(" > "))));
  for (const QString& seg : segTexts) {
    QVERIFY2(!seg.contains(QLatin1Char('&')), qPrintable(seg));
  }

  // Click symbol segment menu -> lists symbols in active file and jumps to 'main' on trigger.
  std::unique_ptr<QMenu> symMenu(breadcrumb->createSymbolMenuForTesting());
  QVERIFY(symMenu != nullptr && !symMenu->actions().isEmpty());
  QAction* mainAct = nullptr;
  for (QAction* a : symMenu->actions()) {
    if (a && a->text().contains(QStringLiteral("main"))) {
      mainAct = a;
      break;
    }
  }
  QVERIFY(mainAct != nullptr);
  mainAct->trigger();
  QApplication::processEvents();
  QCOMPARE(sv->currentLineNumber(), 7);

  // Sibling directory menu lists solver_helper.hpp and opens it on trigger.
  std::unique_ptr<QMenu> dirMenu(breadcrumb->createSiblingFilesMenuForTesting(wsDir.filePath(QStringLiteral("src"))));
  QVERIFY(dirMenu != nullptr);
  QAction* helperAct = nullptr;
  for (QAction* a : dirMenu->actions()) {
    if (a && a->text() == QStringLiteral("solver_helper.hpp")) {
      helperAct = a;
      break;
    }
  }
  QVERIFY(helperAct != nullptr);
  helperAct->trigger();
  QApplication::processEvents();
  QVERIFY(tabMgr->activeFilePath().endsWith(QStringLiteral("solver_helper.hpp")));

  // 4. UX-019: Sticky Scroll upward caret navigation offsets scroll target by sticky_header_height_px().
  {
    std::string nestedSrc = "namespace hpc {\nclass Solver {\nvoid step() {\n";
    for (int i = 0; i < 40; ++i) nestedSrc += "  int v" + std::to_string(i) + " = " + std::to_string(i) + ";\n";
    nestedSrc += "}\n};\n}\nfor_tail_outside_scopes();\n";
    gridlock::core::editor::BufferEngine stickyBuf(nestedSrc);
    gridlock::ui::editor::EditorViewport stickyVp(&stickyBuf);
    stickyVp.set_sticky_scroll_enabled(true);
    stickyVp.resize(600, 200);
    stickyVp.show();
    QApplication::processEvents();

    const qreal lh = stickyVp.layout_cache().line_height();
    stickyVp.verticalScrollBar()->setValue(static_cast<int>(std::ceil(lh * 18.0)));
    stickyVp.viewport()->repaint();
    QVERIFY(stickyVp.sticky_header_height_px() >= static_cast<int>(lh * 2.5));

    // Move caret onto a line occluded by the pinned sticky header band -> scrolls cleanly below headers.
    const size_t occludedLine = stickyVp.first_visible_line() + 1;
    const size_t occludedByte = stickyBuf.line_range(occludedLine).start_byte;
    stickyBuf.set_cursor(occludedByte);
    stickyVp.ensure_primary_caret_visible();
    QVERIFY2(stickyVp.byte_to_cursor_rect(occludedByte).top() >= stickyVp.sticky_header_height_px(),
             qPrintable(QStringLiteral("Caret top %1 < sticky header height %2")
                            .arg(stickyVp.byte_to_cursor_rect(occludedByte).top())
                            .arg(stickyVp.sticky_header_height_px())));

    // Jump upward from unindented tail (0 sticky headers) directly into 3-deep line 15 -> clears newly pinned headers.
    stickyVp.verticalScrollBar()->setValue(stickyVp.verticalScrollBar()->maximum());
    stickyVp.viewport()->repaint();
    const size_t deepByte = stickyBuf.line_range(15).start_byte;
    stickyBuf.set_cursor(deepByte);
    stickyVp.ensure_primary_caret_visible();
    QVERIFY(stickyVp.byte_to_cursor_rect(deepByte).top() >= stickyVp.sticky_header_height_px());
  }

  // 5. UX-028: Read-only EditorController lets Tab/Shift+Tab move focus and ignores Escape with 1 cursor.
  {
    QDialog hostDlg;
    auto* lay = new QVBoxLayout(&hostDlg);
    auto* roView = new gridlock::ui::SourceCodeView(&hostDlg);
    roView->setPlainText(QStringLiteral("const int kReadOnly = 1;\nconst int kTwo = 2;\n"));
    roView->setReadOnly(true);
    auto* nextBtn = new QPushButton(QStringLiteral("Next Focus Stop"), &hostDlg);
    lay->addWidget(roView);
    lay->addWidget(nextBtn);
    hostDlg.resize(480, 240);
    hostDlg.show();
    hostDlg.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&hostDlg));
    roView->editorViewport()->setFocus();
    QApplication::processEvents();
    QCOMPARE(QApplication::focusWidget(), roView->editorViewport());

    QVERIFY(hostDlg.windowHandle() != nullptr);
    QTest::keyClick(hostDlg.windowHandle(), Qt::Key_Tab);
    QApplication::processEvents();
    QCOMPARE(QApplication::focusWidget(), nextBtn);

    QTest::keyClick(hostDlg.windowHandle(), Qt::Key_Tab, Qt::ShiftModifier);
    QApplication::processEvents();
    QCOMPARE(QApplication::focusWidget(), roView->editorViewport());

    QKeyEvent singleEsc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QVERIFY(!roView->editorController()->dispatch_key_press(&singleEsc));

    roView->bufferEngine().add_cursor(roView->bufferEngine().line_range(1).start_byte);
    QCOMPARE(roView->bufferEngine().selections().size(), size_t{2});
    QKeyEvent multiEsc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QVERIFY(roView->editorController()->dispatch_key_press(&multiEsc));
    QCOMPARE(roView->bufferEngine().selections().size(), size_t{1});
  }

  // 6. UX-025 & UX-031: Non-current-line fullWidth breakpoint tint renders & Light-theme virtual-text contrast >= 4.5:1.
  {
    gridlock::ui::SourceCodeView hlView;
    hlView.resize(400, 180);
    hlView.setPlainText(QStringLiteral("int a = 1;\nint b = 2;\nint c = 3;\nint d = 4;\nint e = 5;\n"));
    hlView.setCursorPosition(1, 0);
    hlView.toggleBreakpoint(4);
    hlView.show();
    QApplication::processEvents();
    const QImage shot = hlView.editorViewport()->viewport()->grab().toImage();
    QVERIFY(!shot.isNull());
    const qreal lh = hlView.editorViewport()->layout_cache().line_height();
    const qreal topPad = hlView.editorViewport()->top_padding_px();
    const int sampleX = hlView.editorViewport()->viewport()->width() - 18;
    const int yPlain = static_cast<int>(topPad + 2.5 * lh);
    const int yBp = static_cast<int>(topPad + 3.5 * lh);
    QVERIFY2(shot.pixel(sampleX, yBp) != shot.pixel(sampleX, yPlain),
             "Non-current-line fullWidth breakpoint highlight must paint across viewport width");

    auto& tm = gridlock::core::ThemeManager::instance();
    const QString savedTheme = tm.activeThemeId();
    tm.applyTheme(QStringLiteral("solarized_light"), false);
    hlView.reloadStyle();
    const auto& vpPal = hlView.editorViewport()->palette_colors();
    QVERIFY(gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(vpPal.virt_keyword_fg, vpPal.background) >= 4.5);
    QVERIFY(gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(vpPal.virt_error_fg, vpPal.background) >= 4.5);
    QVERIFY(gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(vpPal.virt_warning_fg, vpPal.background) >= 4.5);
    tm.applyTheme(savedTheme, false);
    hlView.reloadStyle();
  }

  // 7. UX-027: EditorBreadcrumbBar Qt::TabFocus, :focus ring, font-scaled height, tooltips, and '...' ellipsis collapse.
  {
    for (QToolButton* btn : breadcrumb->findChildren<QToolButton*>()) {
      if (btn->property("gl_breadcrumb_segment").toBool()) {
        QCOMPARE(btn->focusPolicy(), Qt::TabFocus);
        QVERIFY(!btn->toolTip().isEmpty());
      }
    }
    QVERIFY(breadcrumb->styleSheet().contains(QStringLiteral(":focus")));

    gridlock::ui::EditorBreadcrumbBar narrowBar;
    narrowBar.resize(210, 28);
    narrowBar.show();
    narrowBar.setContext(QStringLiteral("/ws"),
                         QStringLiteral("/ws/src/core/hpc/analysis/deep/Solver.cpp"),
                         QStringLiteral("Solver.cpp > Solver > compute"),
                         QStringLiteral("class Solver { void compute() {} };"));
    QVERIFY2(!narrowBar.segmentTexts().isEmpty() && narrowBar.segmentTexts().first() == QStringLiteral("..."),
             qPrintable(narrowBar.segmentTexts().join(QStringLiteral(" > "))));
    auto* ellBtn = narrowBar.findChild<QToolButton*>(QStringLiteral("editorBreadcrumbEllipsisBtn"));
    QVERIFY(ellBtn != nullptr && ellBtn->focusPolicy() == Qt::TabFocus && !ellBtn->toolTip().isEmpty());

    narrowBar.resize(960, 28);
    QApplication::processEvents();
    QVERIFY2(!narrowBar.segmentTexts().contains(QStringLiteral("...")) &&
                 narrowBar.segmentTexts().first() == QStringLiteral("src"),
             qPrintable(narrowBar.segmentTexts().join(QStringLiteral(" > "))));

    QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    const int prevUiPt = s.value(QStringLiteral("appearance/ui_font_size"), 10).toInt();
    s.setValue(QStringLiteral("appearance/ui_font_size"), 10);
    s.sync();
    gridlock::core::ThemeManager::instance().applyThemeAndFonts();
    narrowBar.reloadStyle();
    const int baseBarHeight = narrowBar.height();
    s.setValue(QStringLiteral("appearance/ui_font_size"), 18);
    s.sync();
    gridlock::core::ThemeManager::instance().applyThemeAndFonts();
    narrowBar.reloadStyle();
    QVERIFY(narrowBar.height() > baseBarHeight);
    s.setValue(QStringLiteral("appearance/ui_font_size"), prevUiPt);
    s.sync();
    gridlock::core::ThemeManager::instance().applyThemeAndFonts();
  }

  // 8. UX-032/033/034/041/045: Polarity-aware EventPointVisuals borders, font-scaled MPI rank gutter width,
  //    VimExCommandBar inline error feedback & code-font height, and CsvTablePreviewWidget row-height scaling.
  {
    auto& tm = gridlock::core::ThemeManager::instance();
    const QString savedTheme = tm.activeThemeId();
    const gridlock::core::execution::TriggerScope subsetScope =
        gridlock::core::execution::TriggerScope::rankList({0, 2});

    tm.applyTheme(QStringLiteral("gridlock_slate"), false);
    QCOMPARE(gridlock::ui::colorStyleForScope(subsetScope).border, QColor(QStringLiteral("#F8FAFC")));

    tm.applyTheme(QStringLiteral("daylight_light"), false);
    QCOMPARE(gridlock::ui::colorStyleForScope(subsetScope).border, QColor(QStringLiteral("#1E293B")));

    gridlock::ui::SourceCodeView gutterView;
    gutterView.resize(640, 260);
    gutterView.setPlainText(QStringLiteral("int a = 0;\nint b = 1;\nint c = 2;\n"));
    gutterView.show();
    gutterView.reloadStyle();
    const int widthNoRanks = gutterView.lineNumberAreaWidth();
    std::vector<gridlock::ui::editor::RankLocation> narrowRanks = {{0, 0u, true}};
    gutterView.set_rank_locations(narrowRanks);
    const int widthNarrowRank = gutterView.lineNumberAreaWidth();
    QVERIFY(widthNarrowRank > widthNoRanks);

    std::vector<gridlock::ui::editor::RankLocation> wideRanks;
    for (int r = 128; r < 144; ++r) {
      wideRanks.push_back({r, 1u, r == 128});
    }
    gutterView.set_rank_locations(wideRanks);
    const int widthWideRank = gutterView.lineNumberAreaWidth();
    QVERIFY2(widthWideRank > widthNarrowRank,
             qPrintable(QStringLiteral("wide=%1 narrow=%2").arg(widthWideRank).arg(widthNarrowRank)));

    // UX-041: Unknown Ex command stays open with inline error, clears on text edit, closes on FocusOut, and scales height.
    gutterView.setVimModeEnabled(true);
    gutterView.openExCommandBar(QStringLiteral("not_a_real_ex_cmd"));
    QVERIFY(gutterView.exCommandBar() != nullptr && gutterView.exCommandBar()->isVisible());
    gutterView.exCommandBar()->submitCurrentCommand();
    QVERIFY2(gutterView.exCommandBar()->isVisible(),
             "VimExCommandBar must remain visible to display inline error feedback");
    QVERIFY(!gutterView.exCommandBar()->errorText().isEmpty());
    gutterView.exCommandBar()->setCommandText(QStringLiteral("1"));
    QVERIFY(gutterView.exCommandBar()->errorText().isEmpty());

    QFocusEvent focusOutEv(QEvent::FocusOut, Qt::OtherFocusReason);
    QCoreApplication::sendEvent(gutterView.exCommandBar()->lineEdit(), &focusOutEv);
    QVERIFY(!gutterView.exCommandBar()->isVisible());

    QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    const int prevCodePt = s.value(QStringLiteral("appearance/code_font_size"), 11).toInt();
    s.setValue(QStringLiteral("appearance/code_font_size"), 11);
    s.sync();
    tm.applyThemeAndFonts();
    gutterView.openExCommandBar();
    const int baseExBarHeight = gutterView.exCommandBar()->height();
    gutterView.closeExCommandBar();
    s.setValue(QStringLiteral("appearance/code_font_size"), 20);
    s.sync();
    tm.applyThemeAndFonts();
    gutterView.openExCommandBar();
    QVERIFY(gutterView.exCommandBar()->height() > baseExBarHeight);
    gutterView.closeExCommandBar();
    s.setValue(QStringLiteral("appearance/code_font_size"), prevCodePt);
    s.sync();
    tm.applyTheme(savedTheme, false);
    tm.applyThemeAndFonts();

    // UX-045: CsvTablePreviewWidget row height updates dynamically on font/style changes.
    gridlock::ui::CsvTablePreviewWidget csvPreview;
    csvPreview.show();
    const int defaultRowH = csvPreview.tableView()->verticalHeader()->defaultSectionSize();
    const int prevUiPt2 = s.value(QStringLiteral("appearance/ui_font_size"), 10).toInt();
    s.setValue(QStringLiteral("appearance/ui_font_size"), 20);
    s.sync();
    tm.applyThemeAndFonts();
    QApplication::processEvents();
    const int scaledRowH = csvPreview.tableView()->verticalHeader()->defaultSectionSize();
    s.setValue(QStringLiteral("appearance/ui_font_size"), prevUiPt2);
    s.sync();
    tm.applyThemeAndFonts();
    QVERIFY2(scaledRowH > defaultRowH,
             qPrintable(QStringLiteral("scaled=%1 default=%2").arg(scaledRowH).arg(defaultRowH)));
  }

  mw.hide();
}
