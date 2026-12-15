/**
 * @file test_git_gutter.cpp
 * @brief Focused behavioral tests for GitGutterWorker: unified diff hunk parsing, atomic hunk revert,
 *        `git blame --porcelain` parsing, and non-overlapping gutter lane geometry.
 */

#include <QtTest/QtTest>

#include <QAction>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QMenu>
#include <QProcess>
#include <QTemporaryDir>

#include <memory>

#include "core/editor/BufferEngine.hpp"
#include "core/git/GitGutterWorker.hpp"
#include "core/managers/ConfigManager.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

using namespace gridlock::core::editor;
using namespace gridlock::core::git;

class TestGitGutter : public QObject {
  Q_OBJECT

 private slots:
  void parseUnifiedDiffHunksAndRevert() {
    const QString diff = QStringLiteral(
        "@@ -2,0 +3,2 @@\n"
        "+int a = 1;\n"
        "+int b = 2;\n"
        "@@ -5,1 +7,1 @@\n"
        "-int old_x = 0;\n"
        "+int new_x = 42;\n"
        "@@ -9,2 +10,0 @@\n"
        "-// removed 1\n"
        "-// removed 2\n");

    const auto hunks = GitGutterWorker::parseUnifiedDiffHunks(diff);
    QCOMPARE(hunks.size(), 3);

    QCOMPARE(hunks[0].kind, GitDiffKind::Added);
    QCOMPARE(hunks[0].startLine, 3);
    QCOMPARE(hunks[0].lineCount, 2);
    QCOMPARE(hunks[0].newLines.size(), 2);

    QCOMPARE(hunks[1].kind, GitDiffKind::Modified);
    QCOMPARE(hunks[1].startLine, 7);
    QCOMPARE(hunks[1].oldLines, QStringList{QStringLiteral("int old_x = 0;")});

    QCOMPARE(hunks[2].kind, GitDiffKind::Deleted);
    QCOMPARE(hunks[2].startLine, 10);
    QCOMPARE(hunks[2].oldLines.size(), 2);

    // Atomic revert of Modified hunk in BufferEngine
    BufferEngine engine("line1\nline2\nint a = 1;\nint b = 2;\nline5\nline6\nint new_x = 42;\nline8\n");
    const auto rev = GitGutterWorker::computeRevertHunkEdit(engine, hunks[1]);
    QVERIFY(rev.valid);
    {
      BufferEngine::ScopedUndoGroup grp(engine, true);
      engine.replace_range(rev.startByte, rev.deleteBytes, rev.insertText);
    }
    QVERIFY(engine.text().find("int old_x = 0;") != std::string::npos);
    QVERIFY(engine.text().find("int new_x = 42;") == std::string::npos);
    QVERIFY(engine.undo());
    QVERIFY(engine.text().find("int new_x = 42;") != std::string::npos);
  }

  void parseBlamePorcelainFormattingAndAgeBuckets() {
    const QString porcelain = QStringLiteral(
        "1111111111111111111111111111111111111111 1 1 2\n"
        "author Ada Lovelace\n"
        "author-time 1700000000\n"
        "summary Initial MPI kernel\n"
        "\tint main() {\n"
        "1111111111111111111111111111111111111111 2 2\n"
        "\t  return 0;\n"
        "2222222222222222222222222222222222222222 3 3 1\n"
        "author Grace Hopper\n"
        "author-time 1735689600\n"
        "summary Optimize halo exchange\n"
        "\t}\n");

    const auto blame = GitGutterWorker::parseBlamePorcelain(porcelain, 1735689600);
    QCOMPARE(blame.size(), 3);
    QCOMPARE(blame[1].shortHash, QStringLiteral("1111111"));
    QCOMPARE(blame[1].authorLastName, QStringLiteral("Lovelace"));
    QCOMPARE(blame[1].formattedDate, QStringLiteral("11/14/23"));
    QCOMPARE(blame[1].fullHash, blame[2].fullHash);  // grouped commit
    QCOMPARE(blame[1].ageBucket, 0);                 // oldest

    QCOMPARE(blame[3].shortHash, QStringLiteral("2222222"));
    QCOMPARE(blame[3].authorLastName, QStringLiteral("Hopper"));
    QCOMPARE(blame[3].formattedDate, QStringLiteral("01/01/25"));
    QCOMPARE(blame[3].ageBucket, 4);                 // most recent
  }

  void gutterLaneGeometryNonOverlappingAndZeroWhenDisabled() {
    const auto off = GitGutterWorker::computeGutterLaneGeometry(false, 8, 8, 3, 20, 0, 14);
    QCOMPARE(off.blameWidth, 0);
    QCOMPARE(off.diffWidth, 3);
    QVERIFY(off.iconLeft >= off.blameLeft + off.blameWidth);
    QVERIFY(off.lineNumLeft >= off.rankLeft + off.rankWidth);
    QVERIFY(off.foldLeft >= off.lineNumLeft + off.lineNumWidth);
    QVERIFY(off.diffLeft >= off.foldLeft + off.foldWidth);
    QVERIFY(off.totalWidth >= off.diffLeft + off.diffWidth);

    const auto on = GitGutterWorker::computeGutterLaneGeometry(true, 8, 8, 3, 20, 32, 14);
    QVERIFY(on.blameWidth > 0);
    QVERIFY(on.totalWidth > off.totalWidth);
    QVERIFY(on.iconLeft >= on.blameLeft + on.blameWidth);
    QVERIFY(on.rankLeft >= on.iconLeft + on.iconWidth);
    QVERIFY(on.lineNumLeft >= on.rankLeft + on.rankWidth);
    QVERIFY(on.foldLeft >= on.lineNumLeft + on.lineNumWidth);
    QVERIFY(on.diffLeft >= on.foldLeft + on.foldWidth);
    QCOMPARE(on.diffWidth, 3);
  }

  void editorContextMenuGitSubmenuBlameSyncHunkEnablementAndNonRepoDisable() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().setShowGitBlameGutter(false);
    QTemporaryDir repoDir;
    QVERIFY(repoDir.isValid());
    QVERIFY(QDir(repoDir.path()).mkdir(QStringLiteral(".git")));
    const QString repoFile = QDir(repoDir.path()).filePath(QStringLiteral("kernel.cpp"));
    {
      QFile f(repoFile);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write("int a = 1;\nint b = 2;\nint c = 3;\nint d = 4;\n");
    }

    gridlock::ui::SourceCodeView view;
    view.resize(700, 400);
    view.setPlainText(QStringLiteral("int a = 1;\nint b = 2;\nint c = 3;\nint d = 4;\n"));
    view.setCurrentFile(repoFile);
    QVERIFY(view.isCurrentFileInGitRepo());

    // Seed a diff hunk covering line 3 only.
    GitDiffHunk h;
    h.kind = GitDiffKind::Modified;
    h.startLine = 3;
    h.lineCount = 1;
    h.oldLines = {QStringLiteral("int c = 0;")};
    h.newLines = {QStringLiteral("int c = 3;")};
    view.setGitDiffHunks({h});

    auto findAction = [](QMenu* menu, const char* objName) -> QAction* {
      return menu ? menu->findChild<QAction*>(QString::fromLatin1(objName)) : nullptr;
    };

    // Line 1 (clean): Git submenu present, blame unchecked, hunk diff/revert disabled, next/prev enabled.
    QPoint posLine1 = view.lineCursorRect(1).center();
    posLine1.setX((std::max)(posLine1.x(), view.lineNumberAreaWidth() + 12));
    std::unique_ptr<QMenu> menuLine1(view.createEditorContextMenuAt(posLine1));
    QVERIFY(menuLine1 != nullptr);
    QMenu* gitMenu1 = menuLine1->findChild<QMenu*>(QStringLiteral("editorGitSubmenu"));
    QVERIFY(gitMenu1 != nullptr);

    QAction* blameAct = findAction(gitMenu1, "actionGitShowBlame");
    QAction* showHunkAct1 = findAction(gitMenu1, "actionGitShowHunkDiff");
    QAction* revertHunkAct1 = findAction(gitMenu1, "actionGitRevertHunk");
    QAction* nextChangeAct1 = findAction(gitMenu1, "actionGitNextChange");
    QVERIFY(blameAct && showHunkAct1 && revertHunkAct1 && nextChangeAct1);
    QVERIFY(!blameAct->isCheckable());
    QCOMPARE(blameAct->text(), QStringLiteral("Show Git Blame"));
    QVERIFY(!view.isGitBlameGutterVisible());
    QVERIFY(!showHunkAct1->isEnabled());
    QVERIFY(!revertHunkAct1->isEnabled());
    QVERIFY(nextChangeAct1->isEnabled());

    // Toggle Show Git Blame and verify gutter geometry & dynamic label switch to "Hide Git Blame".
    blameAct->trigger();
    QVERIFY(view.isGitBlameGutterVisible());
    QVERIFY(view.gutterLaneGeometry().blameWidth > 0);

    // Line 3 (inside hunk): Show Hunk Diff & Revert Hunk enabled, blame label reads "Hide Git Blame".
    QPoint posLine3 = view.lineCursorRect(3).center();
    posLine3.setX((std::max)(posLine3.x(), view.lineNumberAreaWidth() + 12));
    std::unique_ptr<QMenu> menuLine3(view.createEditorContextMenuAt(posLine3));
    QVERIFY(menuLine3 != nullptr);
    QMenu* gitMenu3 = menuLine3->findChild<QMenu*>(QStringLiteral("editorGitSubmenu"));
    QVERIFY(gitMenu3 != nullptr);
    QAction* blameAct3 = findAction(gitMenu3, "actionGitShowBlame");
    QVERIFY(blameAct3 != nullptr);
    QVERIFY(!blameAct3->isCheckable());
    QCOMPARE(blameAct3->text(), QStringLiteral("Hide Git Blame"));
    QVERIFY(findAction(gitMenu3, "actionGitShowHunkDiff")->isEnabled());
    QVERIFY(findAction(gitMenu3, "actionGitRevertHunk")->isEnabled());

    // Gutter menu also mirrors the Git submenu with "Hide Git Blame" and toggles back to "Show Git Blame".
    std::unique_ptr<QMenu> gutterMenu(view.createBreakpointContextMenuAtLine(3));
    QVERIFY(gutterMenu != nullptr);
    QMenu* gutterGitMenu = gutterMenu->findChild<QMenu*>(QStringLiteral("editorGitSubmenu"));
    QVERIFY(gutterGitMenu != nullptr);
    QAction* gutterBlameAct = findAction(gutterGitMenu, "actionGitShowBlame");
    QVERIFY(gutterBlameAct != nullptr);
    QCOMPARE(gutterBlameAct->text(), QStringLiteral("Hide Git Blame"));
    gutterBlameAct->trigger();
    QVERIFY(!view.isGitBlameGutterVisible());
    QCOMPARE(view.gutterLaneGeometry().blameWidth, 0);

    std::unique_ptr<QMenu> menuAfterHide(view.createEditorContextMenuAt(posLine3));
    QVERIFY(menuAfterHide != nullptr);
    QMenu* gitMenuAfterHide = menuAfterHide->findChild<QMenu*>(QStringLiteral("editorGitSubmenu"));
    QVERIFY(gitMenuAfterHide != nullptr);
    QCOMPARE(findAction(gitMenuAfterHide, "actionGitShowBlame")->text(),
             QStringLiteral("Show Git Blame"));

    // Non-repo file disables Git repository actions and shows "Not in a Git repository".
    QTemporaryDir nonRepoDir;
    QVERIFY(nonRepoDir.isValid());
    const QString plainFile = QDir(nonRepoDir.path()).filePath(QStringLiteral("scratch.cpp"));
    {
      QFile f(plainFile);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write("int x = 0;\n");
    }
    view.setCurrentFile(plainFile);
    QVERIFY(!view.isCurrentFileInGitRepo());
    QPoint nonRepoPos = view.lineCursorRect(1).center();
    nonRepoPos.setX((std::max)(nonRepoPos.x(), view.lineNumberAreaWidth() + 12));
    std::unique_ptr<QMenu> nonRepoMenu(view.createEditorContextMenuAt(nonRepoPos));
    QVERIFY(nonRepoMenu != nullptr);
    QMenu* nonRepoGit = nonRepoMenu->findChild<QMenu*>(QStringLiteral("editorGitSubmenu"));
    QVERIFY(nonRepoGit != nullptr);
    QVERIFY(findAction(nonRepoGit, "actionGitNotInRepo") != nullptr);
    QVERIFY(!findAction(nonRepoGit, "actionGitShowBlame")->isEnabled());
    QVERIFY(!findAction(nonRepoGit, "actionGitCopyCommitHash")->isEnabled());
    QVERIFY(!findAction(nonRepoGit, "actionGitStageFile")->isEnabled());
  }

  void singleLineBlameResolutionAndCopyCommitHash() {
    QTemporaryDir repoDir;
    QVERIFY(repoDir.isValid());
    auto runGit = [&](const QStringList& args) -> bool {
      QProcess p;
      p.setWorkingDirectory(repoDir.path());
      p.start(QStringLiteral("git"), args);
      return p.waitForStarted(3000) && p.waitForFinished(5000) &&
             p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
    };

    QVERIFY(runGit({QStringLiteral("init")}));
    QVERIFY(runGit({QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Ada Lovelace")}));
    QVERIFY(runGit({QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("ada@example.org")}));

    const QString srcFile = QDir(repoDir.path()).filePath(QStringLiteral("stencil.cpp"));
    {
      QFile f(srcFile);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write("int main() {\n  int rank = 0;\n  return rank;\n}\n");
    }
    QVERIFY(runGit({QStringLiteral("add"), QStringLiteral("stencil.cpp")}));
    QVERIFY(runGit({QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("Initial stencil")}));

    const auto line2Info = GitGutterWorker::runGitBlameLineSync(srcFile, 2);
    QVERIFY(line2Info.has_value());
    QCOMPARE(line2Info->fullHash.size(), 40);
    QCOMPARE(line2Info->author, QStringLiteral("Ada Lovelace"));
    QCOMPARE(line2Info->summary, QStringLiteral("Initial stencil"));

    gridlock::ui::SourceCodeView view;
    view.setPlainText(QStringLiteral("int main() {\n  int rank = 0;\n  return rank;\n}\n"));
    view.setCurrentFile(srcFile);
    if (QClipboard* cb = QGuiApplication::clipboard()) cb->clear();
    view.copyLineCommitHash(2);
    QTRY_COMPARE_WITH_TIMEOUT(
        QGuiApplication::clipboard() ? QGuiApplication::clipboard()->text() : QString(),
        line2Info->fullHash, 4000);
  }

  void multiPaneGitBlameGutterSynchronizesAcrossSplits() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().setShowGitBlameGutter(false);

    gridlock::ui::SourceCodeView paneA;
    gridlock::ui::SourceCodeView paneB;
    paneA.resize(640, 360);
    paneB.resize(640, 360);
    QVERIFY(!paneA.isGitBlameGutterVisible());
    QVERIFY(!paneB.isGitBlameGutterVisible());

    // Toggling Git Blame in Pane A immediately synchronizes Pane B in lockstep.
    paneA.toggleGitBlameGutter();
    QVERIFY(paneA.isGitBlameGutterVisible());
    QVERIFY(paneB.isGitBlameGutterVisible());
    QVERIFY(paneA.gutterLaneGeometry().blameWidth > 0);
    QVERIFY(paneB.gutterLaneGeometry().blameWidth > 0);

    // A newly opened split pane inherits the active Git Blame gutter visibility immediately.
    gridlock::ui::SourceCodeView paneC;
    paneC.resize(640, 360);
    QVERIFY(paneC.isGitBlameGutterVisible());
    QVERIFY(paneC.gutterLaneGeometry().blameWidth > 0);

    // Toggling off from Pane B turns off all open panes simultaneously.
    paneB.toggleGitBlameGutter();
    QVERIFY(!paneA.isGitBlameGutterVisible());
    QVERIFY(!paneB.isGitBlameGutterVisible());
    QVERIFY(!paneC.isGitBlameGutterVisible());
    QCOMPARE(paneA.gutterLaneGeometry().blameWidth, 0);
    QCOMPARE(paneB.gutterLaneGeometry().blameWidth, 0);
  }
};

QTEST_MAIN(TestGitGutter)
#include "test_git_gutter.moc"
