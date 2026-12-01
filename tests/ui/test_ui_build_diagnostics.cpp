/**
 * @file test_ui_build_diagnostics.cpp
 * @brief Headless QTest coverage for BuildDiagnosticsDockWidget, build profiles, jump-to-source, and editor squiggles.
 */

#include "test_ui.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>

#include "core/managers/ConfigManager.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/docks/BuildDiagnosticsDockWidget.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

void TestMainWindowUI::testBuildDiagnosticsDockJumpAndSquiggles() {
  QTemporaryDir wsDir;
  QVERIFY(wsDir.isValid());
  const QString srcPath = wsDir.filePath(QStringLiteral("broken_diag.cpp"));
  {
    QFile f(srcPath);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write(
        "#include <cstdio>\n"
        "int main() {\n"
        "  int unused_var = 42;\n"
        "  std::printf(\"hi\")\n"
        "  return 0;\n"
        "}\n");
  }

  gridlock::ui::MainWindow mw;
  mw.resize(1280, 800);
  mw.show();
  QApplication::processEvents();

  QVERIFY(mw.switchWorkspaceDirectory(wsDir.path()));
  mw.loadSourceFile(srcPath);
  QApplication::processEvents();

  auto* buildDock = mw.findChild<gridlock::ui::BuildDiagnosticsDockWidget*>(QStringLiteral("BuildDiagnosticsDock"));
  QVERIFY(buildDock);
  auto* profileCombo = buildDock->findChild<QComboBox*>(QStringLiteral("buildProfileCombo"));
  auto* buildBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildDockBuildBtn"));
  auto* rebuildBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildDockRebuildBtn"));
  auto* reconfBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildDockReconfigureBtn"));
  auto* cleanBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildDockCleanBtn"));
  auto* cancelBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildDockCancelBtn"));
  auto* errFilterBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildFilterErrorsBtn"));
  auto* warnFilterBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildFilterWarningsBtn"));
  auto* allFilterBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildFilterAllBtn"));
  auto* textFilterEdit = buildDock->findChild<QLineEdit*>(QStringLiteral("buildFilterEdit"));
  auto* diagTable = buildDock->findChild<QTableWidget*>(QStringLiteral("buildDiagnosticsTable"));
  QVERIFY(profileCombo && buildBtn && rebuildBtn && reconfBtn && cleanBtn && cancelBtn &&
          errFilterBtn && warnFilterBtn && allFilterBtn && textFilterEdit && diagTable);

  // Trigger non-blocking build on the broken source file.
  QVERIFY(mw.buildTargetWorkflow());
  QTRY_VERIFY_WITH_TIMEOUT(!buildDock->isBuildRunning() && diagTable->rowCount() > 0, 10000);
  QVERIFY(buildDock->errorCount() >= 1);

  // Open editor view must have received diagnostic squiggles.
  auto* sv = mw.sourceCodeView();
  QVERIFY(sv);
  QVERIFY(!sv->diagnostics().isEmpty());

  // Filtering by Errors / All / text updates visible row count cleanly.
  errFilterBtn->click();
  QApplication::processEvents();
  const int errRows = diagTable->rowCount();
  QVERIFY(errRows >= 1 && errRows == buildDock->errorCount());
  allFilterBtn->click();
  QApplication::processEvents();
  QVERIFY(diagTable->rowCount() >= errRows);

  // Activating a diagnostic row jumps the editor cursor to the diagnostic's line.
  const int targetLine = diagTable->item(0, 2)->text().toInt();
  QVERIFY(targetLine > 0);
  {
    QTextCursor top(sv->document());
    top.movePosition(QTextCursor::Start);
    sv->setTextCursor(top);
  }
  emit diagTable->cellActivated(0, 0);
  QApplication::processEvents();
  QCOMPARE(sv->textCursor().blockNumber() + 1, targetLine);
}
