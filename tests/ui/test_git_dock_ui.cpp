/**
 * @file test_git_dock_ui.cpp
 * @brief Headless offscreen UI tests for GitDockWidget (Notes & Staging tabs) and GitBlameCommitCard note badge.
 */

#include "../../src/core/managers/ThemeManager.hpp"
#include "../../src/ui/docks/git/GitDockWidget.hpp"
#include "../../src/ui/docks/git/GitNotesTab.hpp"
#include "../../src/ui/docks/git/GitStagingTab.hpp"
#include "../../src/ui/views/editor/GitGutterPopovers.hpp"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QListWidget>
#include <QProcess>
#include <QPushButton>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QtTest>

namespace {

bool runGit(const QString& dir, const QStringList& args, QString* out = nullptr) {
  QProcess p;
  p.setWorkingDirectory(dir);
  p.start(QStringLiteral("git"), args);
  if (!p.waitForFinished(10000)) return false;
  if (out) *out = QString::fromUtf8(p.readAllStandardOutput()).trimmed();
  return p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
}

}  // namespace

class TestGitDockUi final : public QObject {
  Q_OBJECT

 private slots:
  void testEmptyStateThemeSwitchAndRealRepoTabs() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    gridlock::ui::GitDockWidget dock;
    dock.resize(900, 540);
    dock.show();
    QApplication::processEvents();

    QVERIFY(dock.contentStack() != nullptr);
    QVERIFY(dock.emptyStateView() != nullptr);
    QVERIFY(dock.tabWidget() != nullptr);
    QVERIFY(dock.notesTab() != nullptr);
    QVERIFY(dock.stagingTab() != nullptr);

    // Initially no repo is open: EmptyStateItemView must be the active page.
    QCOMPARE(dock.contentStack()->currentWidget(), static_cast<QWidget*>(dock.emptyStateView()));
    QCOMPARE(dock.emptyStateView()->count(), 0);

    // Switch light and dark themes cleanly with zero crashes (transient, never persisting).
    auto& tm = gridlock::core::ThemeManager::instance();
    const QString origTheme = tm.activeThemeId();
    tm.applyTheme(QStringLiteral("solarized_light"), false);
    QApplication::processEvents();
    tm.applyTheme(QStringLiteral("nord_dark"), false);
    QApplication::processEvents();
    if (!origTheme.isEmpty()) {
      tm.applyTheme(origTheme, false);
    }

    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) return;

    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    QVERIFY(runGit(tmp.path(), {QStringLiteral("init")}));
    QVERIFY(runGit(tmp.path(), {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("ui@gridlock.local")}));
    QVERIFY(runGit(tmp.path(), {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("UI Tester")}));
    QVERIFY(runGit(tmp.path(), {QStringLiteral("config"), QStringLiteral("commit.gpgsign"), QStringLiteral("false")}));
    {
      QFile f(QDir(tmp.path()).filePath(QStringLiteral("demo.txt")));
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write("hello\n");
      f.close();
    }
    QVERIFY(runGit(tmp.path(), {QStringLiteral("add"), QStringLiteral("demo.txt")}));
    QVERIFY(runGit(tmp.path(), {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("init")}));
    QString headHash;
    QVERIFY(runGit(tmp.path(), {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}, &headHash));
    QVERIFY(runGit(tmp.path(), {QStringLiteral("notes"), QStringLiteral("add"), QStringLiteral("-m"),
                                QStringLiteral("Reviewed and verified"), headHash}));

    // Opening a valid Git repository switches to the tabbed Notes / Staging view.
    dock.setRepositoryRoot(tmp.path());
    QCOMPARE(dock.contentStack()->currentWidget(), static_cast<QWidget*>(dock.tabWidget()));
    QCOMPARE(dock.tabWidget()->count(), 2);

    // Wait briefly for async notes list/show to populate.
    QTimer waitTimer;
    waitTimer.setSingleShot(true);
    waitTimer.start(5000);
    while (waitTimer.isActive() && dock.notesTab()->notesTable()->rowCount() == 0) {
      QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    QCOMPARE(dock.notesTab()->notesTable()->rowCount(), 1);

    // Clearing repo root returns to empty state cleanly.
    dock.setRepositoryRoot(QString());
    QCOMPARE(dock.contentStack()->currentWidget(), static_cast<QWidget*>(dock.emptyStateView()));
  }

  void testBlameCommitCardNoteBadgeAndClickSignal() {
    gridlock::ui::GitBlameCommitCard card;
    gridlock::core::git::GitBlameLine info;
    info.fullHash = QStringLiteral("0123456789abcdef0123456789abcdef01234567");
    info.shortHash = QStringLiteral("01234567");
    info.author = QStringLiteral("Grace Hopper");
    info.summary = QStringLiteral("Fix compiler pass");
    card.showCommit(info, QPoint(40, 40));
    QApplication::processEvents();

    QVERIFY(card.noteBadgeButton() != nullptr);
    QVERIFY(!card.noteBadgeButton()->isVisible());

    card.setCommitNotePreview(QStringLiteral("Benchmarked +12% throughput"));
    QApplication::processEvents();
    QVERIFY(card.noteBadgeButton()->isVisible());
    QVERIFY(card.noteBadgeButton()->toolTip().contains(QStringLiteral("Benchmarked +12% throughput")));

    QSignalSpy openSpy(&card, &gridlock::ui::GitBlameCommitCard::openCommitNoteRequested);
    card.noteBadgeButton()->click();
    QCOMPARE(openSpy.count(), 1);
    QCOMPARE(openSpy.first().at(0).toString(), info.fullHash);
  }
};

QTEST_MAIN(TestGitDockUi)
#include "test_git_dock_ui.moc"
