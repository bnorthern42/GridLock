/**
 * @file test_ui_editor_ergonomics.cpp
 * @brief Headless QTest coverage for smart auto-indent, bracket/quote auto-close + matching highlights, and EditorBreadcrumbBar.
 */

#include "test_ui.hpp"

#include <cmath>

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFontInfo>
#include <QMenu>
#include <QPushButton>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextCursor>
#include <QToolButton>
#include <QtTest/QtTest>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/EditorBreadcrumbBar.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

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
    QTextCursor cur = cppEd.textCursor();
    cur.movePosition(QTextCursor::End);
    cppEd.setTextCursor(cur);
    QTest::keyClick(&cppEd, Qt::Key_Return);
    QApplication::processEvents();
    QCOMPARE(cppEd.toPlainText(), QStringLiteral("void f() {\n    "));

    // Split {|} into {\n    |\n} with matching outer indentation.
    cppEd.setPlainText(QStringLiteral("    if (ok) {}"));
    cur = cppEd.textCursor();
    cur.movePosition(QTextCursor::End);
    cur.movePosition(QTextCursor::Left);
    cppEd.setTextCursor(cur);
    QTest::keyClick(&cppEd, Qt::Key_Return);
    QApplication::processEvents();
    QCOMPARE(cppEd.toPlainText(), QStringLiteral("    if (ok) {\n        \n    }"));
    QCOMPARE(cppEd.textCursor().blockNumber(), 1);
    QCOMPARE(cppEd.textCursor().positionInBlock(), 8);
  }
  {
    gridlock::ui::SourceCodeView fortEd;
    fortEd.setCurrentFile(QStringLiteral("/tmp/solver.f90"));
    fortEd.resize(640, 320);
    fortEd.show();
    fortEd.setPlainText(QStringLiteral("subroutine solve(n)"));
    QTextCursor cur = fortEd.textCursor();
    cur.movePosition(QTextCursor::End);
    fortEd.setTextCursor(cur);
    QTest::keyClick(&fortEd, Qt::Key_Return);
    QApplication::processEvents();
    QCOMPARE(fortEd.toPlainText(), QStringLiteral("subroutine solve(n)\n    "));

    fortEd.setPlainText(QStringLiteral("    if (x > 0) then"));
    cur = fortEd.textCursor();
    cur.movePosition(QTextCursor::End);
    fortEd.setTextCursor(cur);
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
      QCOMPARE(ed.textCursor().position(), 1);

      // Typing closing delimiter skips over without duplicating.
      typeChar(pair.second);
      QCOMPARE(ed.toPlainText(), QString(pair.first) + QString(pair.second));
      QCOMPARE(ed.textCursor().position(), 2);

      // Move back inside and press Backspace -> deletes both empty delimiters.
      QTextCursor c = ed.textCursor();
      c.setPosition(1);
      ed.setTextCursor(c);
      QTest::keyClick(&ed, Qt::Key_Backspace);
      QVERIFY(ed.toPlainText().isEmpty());
    }

    // Matching bracket ExtraSelection highlight & unmatched bracket flag.
    ed.setPlainText(QStringLiteral("int g() { return (1 + 2); }\nint bad = (3;"));
    QTextCursor c = ed.textCursor();
    c.setPosition(8);  // Adjacent to '{'
    ed.setTextCursor(c);
    QApplication::processEvents();
    QVERIFY(ed.extraSelections().size() >= 3);  // active line + '{' + '}'

    c.setPosition(ed.toPlainText().indexOf(QStringLiteral("(3;")));
    ed.setTextCursor(c);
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
  QCOMPARE(sv->getCurrentLineNumber(), 7);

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

  mw.hide();
}
