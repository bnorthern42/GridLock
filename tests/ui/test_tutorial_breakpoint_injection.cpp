/**
 * @file test_tutorial_breakpoint_injection.cpp
 * @brief Headless Red-Green TDD tests verifying tutorial breakpoint injection runs AFTER
 *        setRootPath() switches ConfigManager to the tutorial directory, never leaks into
 *        the previously open workspace, preserves workspace.toml keys, and is idempotent.
 */

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include <QTreeWidget>
#include <QtTest/QtTest>

#include "core/managers/ConfigManager.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/dialogs/tutorial/TutorialDialog.hpp"
#include "ui/docks/BreakpointsDockWidget.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

namespace {

bool writeFile(const QString& path, const QByteArray& data) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  return f.write(data) == data.size();
}

QString readTextFile(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
  return QString::fromUtf8(f.readAll());
}

QByteArray makeStubLines(int count, const char* prefix) {
  QByteArray out;
  for (int i = 1; i <= count; ++i) {
    out.append(prefix);
    out.append(" line ");
    out.append(QByteArray::number(i));
    out.append('\n');
  }
  return out;
}

QSet<int> collectDockBreakpointLinesForFile(gridlock::ui::BreakpointsDockWidget* dock,
                                            const QString& fileName) {
  QSet<int> lines;
  if (!dock || !dock->breakpointsTree()) return lines;
  QTreeWidget* tree = dock->breakpointsTree();
  std::function<void(QTreeWidgetItem*)> visit = [&](QTreeWidgetItem* item) {
    if (!item) return;
    QString rowText;
    for (int c = 0; c < tree->columnCount(); ++c) {
      rowText += item->text(c) + QLatin1Char(' ');
    }
    if (rowText.contains(fileName)) {
      const QRegularExpression rx(
          QRegularExpression::escape(fileName) + QStringLiteral(":(\\d+)"));
      const auto m = rx.match(rowText);
      if (m.hasMatch()) lines.insert(m.captured(1).toInt());
    }
    for (int i = 0; i < item->childCount(); ++i) visit(item->child(i));
  };
  for (int i = 0; i < tree->topLevelItemCount(); ++i) {
    visit(tree->topLevelItem(i));
  }
  return lines;
}

}  // namespace

class TestTutorialBreakpointInjection : public QObject {
  Q_OBJECT

 private slots:
  void testTutorialLaunchInjectsIntoTutorialNotPreviousWorkspace() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QTemporaryDir tutDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid() && tutDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());
    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.setConfigDirectoryOverride(cfgDir.path());

    // 1. Seed previous workspace `ws/` with sentinel breakpoint `ws_app.cpp = [ 10 ]`.
    const QString wsAppPath = QFileInfo(wsDir.filePath(QStringLiteral("ws_app.cpp"))).absoluteFilePath();
    QVERIFY(writeFile(wsAppPath, makeStubLines(20, "// ws_app")));
    const QString wsTomlPath = wsDir.filePath(QStringLiteral(".gridlock/workspace.toml"));
    const QByteArray initialWsToml =
        QStringLiteral("[breakpoints.\"\"]\n\"%1\" = [ 10 ]\n").arg(wsAppPath).toUtf8();
    QVERIFY(writeFile(wsTomlPath, initialWsToml));

    // 2. Seed `tutorial/` directory with 175-line x86_64_asm_demo.s + 40-line deadlock_demo.c
    //    and an initial workspace.toml containing only `[workspace]\nwatchExpressions = []`.
    const QString asmPath = QFileInfo(tutDir.filePath(QStringLiteral("x86_64_asm_demo.s"))).absoluteFilePath();
    QVERIFY(writeFile(asmPath, makeStubLines(175, "# x86_64_asm_demo")));
    const QString deadlockPath = QFileInfo(tutDir.filePath(QStringLiteral("deadlock_demo.c"))).absoluteFilePath();
    QVERIFY(writeFile(deadlockPath, makeStubLines(40, "// deadlock_demo")));
    const QString tutTomlPath = tutDir.filePath(QStringLiteral(".gridlock/workspace.toml"));
    QVERIFY(writeFile(tutTomlPath, "[workspace]\nwatchExpressions = []\n"));

    gridlock::ui::MainWindow mw;
    QVERIFY(mw.switchWorkspaceDirectory(wsDir.path()));
    QCOMPARE(QFileInfo(cfg.workspacePath()).canonicalFilePath(),
             QFileInfo(wsDir.path()).canonicalFilePath());

    // 3. Launch x86_64_asm_demo.s tutorial from previous workspace `ws/`.
    mw.onTutorialLaunchRequested(asmPath);
    QApplication::processEvents();

    // Previous workspace MUST NOT receive leaked tutorial breakpoints and MUST keep ws_app.cpp:10.
    const QString wsTomlAfter = readTextFile(wsTomlPath);
    QVERIFY2(!wsTomlAfter.contains(QStringLiteral("x86_64_asm_demo.s")),
             qPrintable(QStringLiteral("Tutorial breakpoint leaked into previous workspace:\n%1").arg(wsTomlAfter)));
    QVERIFY2(wsTomlAfter.contains(QStringLiteral("ws_app.cpp")), qPrintable(wsTomlAfter));
    QVERIFY2(wsTomlAfter.contains(QStringLiteral("10")), qPrintable(wsTomlAfter));

    // Active workspace is now `tutorial/` and tutorial/.gridlock/workspace.toml has all 3 lines + watchExpressions.
    QCOMPARE(QFileInfo(cfg.workspacePath()).canonicalFilePath(),
             QFileInfo(tutDir.path()).canonicalFilePath());
    const QString tutTomlAfter = readTextFile(tutTomlPath);
    QVERIFY2(tutTomlAfter.contains(QStringLiteral("watchExpressions = []")), qPrintable(tutTomlAfter));
    QVERIFY2(tutTomlAfter.contains(QStringLiteral("x86_64_asm_demo.s")), qPrintable(tutTomlAfter));

    const QString canonAsmPath = QFileInfo(asmPath).canonicalFilePath();
    const QSet<int> expectedAsmLines{117, 157, 164};
    QCOMPARE(cfg.breakpoints().value(canonAsmPath), expectedAsmLines);

    // Editor gutter & Breakpoints dock must show ALL 3 lines (not just entry 157).
    auto* tabs = mw.editorTabManager();
    QVERIFY(tabs != nullptr);
    auto* asmView = tabs->getSourceCodeViewForFile(canonAsmPath);
    QVERIFY(asmView != nullptr);
    QCOMPARE(asmView->breakpoints(), expectedAsmLines);

    auto* bpDock = mw.findChild<gridlock::ui::BreakpointsDockWidget*>();
    QVERIFY(bpDock != nullptr);
    QCOMPARE(collectDockBreakpointLinesForFile(bpDock, QStringLiteral("x86_64_asm_demo.s")),
             expectedAsmLines);

    // 4. Relaunching the same tutorial must be idempotent (zero duplicate entries).
    mw.onTutorialLaunchRequested(asmPath);
    QApplication::processEvents();
    QCOMPARE(cfg.breakpoints().value(canonAsmPath), expectedAsmLines);
    QCOMPARE(asmView->breakpoints(), expectedAsmLines);
    QCOMPARE(collectDockBreakpointLinesForFile(bpDock, QStringLiteral("x86_64_asm_demo.s")),
             expectedAsmLines);

    // 5. Launching a second tutorial demo (deadlock_demo.c -> {25, 28}) follows the exact same path.
    mw.onTutorialLaunchRequested(deadlockPath);
    QApplication::processEvents();
    const QString canonDeadlockPath = QFileInfo(deadlockPath).canonicalFilePath();
    const QSet<int> expectedDeadlockLines{25, 28};
    QCOMPARE(cfg.breakpoints().value(canonDeadlockPath), expectedDeadlockLines);
    auto* deadlockView = tabs->getSourceCodeViewForFile(canonDeadlockPath);
    QVERIFY(deadlockView != nullptr);
    QCOMPARE(deadlockView->breakpoints(), expectedDeadlockLines);
    QCOMPARE(collectDockBreakpointLinesForFile(bpDock, QStringLiteral("deadlock_demo.c")),
             expectedDeadlockLines);
    QVERIFY(!readTextFile(wsTomlPath).contains(QStringLiteral("deadlock_demo.c")));
    mw.close();
  }

  void testTutorialDialogOnLaunchClickedDoesNotWriteToPreviousWorkspace() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QTemporaryDir fakeRepo;
    QVERIFY(cfgDir.isValid() && wsDir.isValid() && fakeRepo.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());
    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.setConfigDirectoryOverride(cfgDir.path());

    const QString wsAppPath = QFileInfo(wsDir.filePath(QStringLiteral("ws_app.cpp"))).absoluteFilePath();
    QVERIFY(writeFile(wsAppPath, "// ws\n"));
    const QString wsTomlPath = wsDir.filePath(QStringLiteral(".gridlock/workspace.toml"));
    const QByteArray initialWsToml =
        QStringLiteral("[breakpoints.\"\"]\n\"%1\" = [ 10 ]\n").arg(wsAppPath).toUtf8();
    QVERIFY(writeFile(wsTomlPath, initialWsToml));
    cfg.setWorkspace(wsDir.path());

    // Create a local tutorial/deadlock_demo.c under CWD so TutorialDialog::onLaunchClicked() resolves it.
    QVERIFY(writeFile(fakeRepo.filePath(QStringLiteral("tutorial/deadlock_demo.c")), "// deadlock\n"));
    const QString prevCwd = QDir::currentPath();
    QVERIFY(QDir::setCurrent(fakeRepo.path()));
    auto restoreCwd = qScopeGuard([prevCwd]() { (void)QDir::setCurrent(prevCwd); });

    gridlock::ui::TutorialDialog dialog;
    QSignalSpy launchSpy(&dialog, &gridlock::ui::TutorialDialog::launchTutorialRequested);
    QVERIFY(dialog.tutorialList() != nullptr);
    QVERIFY(dialog.launchButton() != nullptr);
    dialog.tutorialList()->setCurrentRow(0);  // deadlock_demo.c
    dialog.launchButton()->click();

    QCOMPARE(launchSpy.count(), 1);
    const QString wsTomlAfter = readTextFile(wsTomlPath);
    QCOMPARE(wsTomlAfter, QString::fromUtf8(initialWsToml));
  }

  void testExecTutorialDialogHiddenMainWindowCancelAndDeferredLaunch() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().setConfigDirectoryOverride(cfgDir.path());

    gridlock::ui::MainWindow mw;
    QVERIFY(!mw.isVisible());

    // Schedule rejecting the modal TutorialDialog from inside its event loop and confirm
    // it has no hidden parent widget (avoiding Wayland transient-parent crashes).
    bool sawDialog = false;
    bool hadNullParent = false;
    QTimer::singleShot(50, &mw, [&]() {
      for (QWidget* w : QApplication::topLevelWidgets()) {
        if (auto* dlg = qobject_cast<gridlock::ui::TutorialDialog*>(w); dlg && dlg->isVisible()) {
          sawDialog = true;
          hadNullParent = (dlg->parentWidget() == nullptr);
          dlg->reject();
          break;
        }
      }
    });
    QVERIFY(!mw.execTutorialDialog());
    QVERIFY(sawDialog);
    QVERIFY2(hadNullParent,
             "TutorialDialog in --tutorial-mode must not attach to an unmapped/hidden MainWindow");
    mw.close();
  }
};

QTEST_MAIN(TestTutorialBreakpointInjection)
#include "test_tutorial_breakpoint_injection.moc"
