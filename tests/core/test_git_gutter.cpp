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
#include <QMouseEvent>
#include <QTemporaryDir>

#include <memory>

#include "core/editor/BufferEngine.hpp"
#include "core/git/GitGutterWorker.hpp"
#include "core/managers/ConfigManager.hpp"
#include "ui/dialogs/preferences/EditingBehaviorPages.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/widgets/editor/VimExCommandBar.hpp"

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

  void resizableDynamicGutterDragFloorResetAndPersistence() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.loadConfig();
    cfg.setShowGitBlameGutter(false);
    cfg.setUserGutterWidthPx(0);

    gridlock::ui::SourceCodeView view;
    view.resize(900, 500);
    view.show();

    // 1. Dynamic width grows cleanly when line count crosses 99 -> 100 -> 1000+.
    QString lines50;
    for (int i = 0; i < 50; ++i) lines50 += QStringLiteral("int x%1 = %1;\n").arg(i);
    view.setPlainText(lines50);
    const int w50 = view.computeDynamicGutterWidth();

    QString lines150 = lines50;
    for (int i = 50; i < 150; ++i) lines150 += QStringLiteral("int x%1 = %1;\n").arg(i);
    view.setPlainText(lines150);
    const int w150 = view.computeDynamicGutterWidth();
    QVERIFY2(w150 > w50, qPrintable(QStringLiteral("Expected w150 (%1) > w50 (%2)").arg(w150).arg(w50)));

    QString lines1500 = lines150;
    for (int i = 150; i < 1500; ++i) lines1500 += QStringLiteral("int x%1 = %1;\n").arg(i);
    view.setPlainText(lines1500);
    const int w1500 = view.computeDynamicGutterWidth();
    QVERIFY2(w1500 > w150, qPrintable(QStringLiteral("Expected w1500 (%1) > w150 (%2)").arg(w1500).arg(w150)));
    QCOMPARE(view.lineNumberAreaWidth(), w1500);

    // 2. Dragging the right edge widens the gutter, shows SizeHorCursor, respects floor/cap,
    //    and does NOT toggle a breakpoint on the line under the drag.
    auto* gutter = view.findChild<gridlock::ui::LineNumberArea*>();
    QVERIFY(gutter != nullptr);
    QVERIFY(view.breakpoints().isEmpty());

    const int startW = view.lineNumberAreaWidth();
    const QPoint edgeLocal(startW - 2, 20);
    const QPoint edgeGlobal = gutter->mapToGlobal(edgeLocal);

    QMouseEvent hoverEv(QEvent::MouseMove, QPointF(edgeLocal), QPointF(edgeGlobal),
                        Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    view.lineNumberAreaMouseMoveEvent(&hoverEv);
    QCOMPARE(gutter->cursor().shape(), Qt::SizeHorCursor);

    QMouseEvent pressEv(QEvent::MouseButtonPress, QPointF(edgeLocal), QPointF(edgeGlobal),
                        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    view.lineNumberAreaMousePressEvent(&pressEv);
    QVERIFY(gutter->isResizingGutter());

    // Drag right by +80 px -> widens cleanly.
    const QPoint dragRightGlobal = edgeGlobal + QPoint(80, 0);
    QMouseEvent dragRightEv(QEvent::MouseMove, QPointF(edgeLocal + QPoint(80, 0)),
                            QPointF(dragRightGlobal), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    view.lineNumberAreaMouseMoveEvent(&dragRightEv);
    QCOMPARE(view.lineNumberAreaWidth(), startW + 80);

    // Drag far left -> clamped at dynamic minimum floor.
    const QPoint dragLeftGlobal = edgeGlobal - QPoint(300, 0);
    QMouseEvent dragLeftEv(QEvent::MouseMove, QPointF(QPoint(0, 20)), QPointF(dragLeftGlobal),
                           Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    view.lineNumberAreaMouseMoveEvent(&dragLeftEv);
    QCOMPARE(view.lineNumberAreaWidth(), view.computeDynamicGutterWidth());

    // Drag far right -> clamped at min(editorWidth * 0.45, 420) = 405 for 900px editor.
    const QPoint dragHugeGlobal = edgeGlobal + QPoint(600, 0);
    QMouseEvent dragHugeEv(QEvent::MouseMove, QPointF(edgeLocal + QPoint(600, 0)),
                           QPointF(dragHugeGlobal), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    view.lineNumberAreaMouseMoveEvent(&dragHugeEv);
    QCOMPARE(view.lineNumberAreaWidth(), 405);

    // Settle at +60 px and release -> persists to ConfigManager TOML without toggling a breakpoint.
    const QPoint finalGlobal = edgeGlobal + QPoint(60, 0);
    QMouseEvent dragSettleEv(QEvent::MouseMove, QPointF(edgeLocal + QPoint(60, 0)),
                             QPointF(finalGlobal), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    view.lineNumberAreaMouseMoveEvent(&dragSettleEv);
    QMouseEvent releaseEv(QEvent::MouseButtonRelease, QPointF(edgeLocal + QPoint(60, 0)),
                          QPointF(finalGlobal), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    view.lineNumberAreaMouseReleaseEvent(&releaseEv);
    QVERIFY(!gutter->isResizingGutter());
    QVERIFY(view.breakpoints().isEmpty());
    QCOMPARE(view.lineNumberAreaWidth(), startW + 60);

    // 3. Dynamic expansion still works above user width when Git Blame is enabled.
    const int beforeBlameW = view.lineNumberAreaWidth();
    view.setGitBlameGutterEnabled(true);
    QVERIFY(view.computeDynamicGutterWidth() > beforeBlameW);
    QCOMPARE(view.lineNumberAreaWidth(), view.computeDynamicGutterWidth());
    view.setGitBlameGutterEnabled(false);
    QCOMPARE(view.lineNumberAreaWidth(), startW + 60);

    // 4. ConfigManager TOML round-trip persistence.
    cfg.loadConfig();
    QCOMPARE(cfg.userGutterWidthPx(), startW + 60);

    gridlock::ui::SourceCodeView restoredView;
    restoredView.resize(900, 500);
    restoredView.setPlainText(lines1500);
    QCOMPARE(restoredView.userGutterWidth(), startW + 60);
    QCOMPARE(restoredView.lineNumberAreaWidth(), startW + 60);

    // 5. Double-click on the resize edge resets to dynamic auto-fit width.
    const int curW = view.lineNumberAreaWidth();
    const QPoint dblLocal(curW - 2, 20);
    QMouseEvent dblEv(QEvent::MouseButtonDblClick, QPointF(dblLocal),
                      QPointF(gutter->mapToGlobal(dblLocal)), Qt::LeftButton, Qt::LeftButton,
                      Qt::NoModifier);
    view.lineNumberAreaMouseDoubleClickEvent(&dblEv);
    QCOMPARE(view.userGutterWidth(), 0);
    QCOMPARE(view.lineNumberAreaWidth(), view.computeDynamicGutterWidth());
    cfg.loadConfig();
    QCOMPARE(cfg.userGutterWidthPx(), 0);

    if (prevCfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
  }

  void relativeLineNumbersPreferencesGutterAndVimSetCommands() {
    // 1. Pure gutter label helper: absolute on cursor line, |line - cursorLine| elsewhere.
    QCOMPARE(gridlock::ui::formatGutterLineNumber(10, 10, true), QStringLiteral("10"));
    QCOMPARE(gridlock::ui::formatGutterLineNumber(7, 10, true), QStringLiteral("3"));
    QCOMPARE(gridlock::ui::formatGutterLineNumber(15, 10, true), QStringLiteral("5"));
    QCOMPARE(gridlock::ui::formatGutterLineNumber(7, 10, false), QStringLiteral("7"));
    QCOMPARE(gridlock::ui::formatGutterLineNumber(15, 10, false), QStringLiteral("15"));

    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.loadConfig();
    cfg.setRelativeLineNumbersEnabled(false);
    QVERIFY(!cfg.relativeLineNumbersEnabled());

    // 2. ConfigManager TOML round-trip persistence.
    cfg.setRelativeLineNumbersEnabled(true);
    cfg.loadConfig();
    QVERIFY(cfg.relativeLineNumbersEnabled());
    cfg.setRelativeLineNumbersEnabled(false);
    cfg.loadConfig();
    QVERIFY(!cfg.relativeLineNumbersEnabled());

    // 3. Live sync across open editors & Preferences > Editing checkbox.
    gridlock::ui::SourceCodeView viewA;
    gridlock::ui::SourceCodeView viewB;
    gridlock::ui::EditingSettingsPage editPage;
    viewA.resize(700, 400);
    viewA.setPlainText(QStringLiteral("line1\nline2\nline3\nline4\nline5\n"));
    viewA.show();

    QVERIFY(!viewA.relativeLineNumbers());
    QVERIFY(!viewB.relativeLineNumbers());
    QVERIFY(!editPage.relativeLineNumbers());

    // 4. Cursor movement triggers a gutter repaint when relative line numbers are active.
    auto* gutterA = viewA.findChild<gridlock::ui::LineNumberArea*>();
    QVERIFY(gutterA != nullptr);
    struct PaintCounter : public QObject {
      int paints = 0;
      bool eventFilter(QObject*, QEvent* ev) override {
        if (ev && (ev->type() == QEvent::Paint || ev->type() == QEvent::UpdateRequest)) ++paints;
        return false;
      }
    } paintCounter;
    gutterA->installEventFilter(&paintCounter);

    // 5. Vim Ex :set commands (enable, disable, toggle, compound, query).
    QVERIFY(viewA.executeExCommand(QStringLiteral("set rnu")));
    QVERIFY(viewA.relativeLineNumbers());
    QVERIFY(viewB.relativeLineNumbers());
    QVERIFY(editPage.relativeLineNumbers());
    QVERIFY(cfg.relativeLineNumbersEnabled());

    paintCounter.paints = 0;
    viewA.goToLine(4);
    QCoreApplication::processEvents();
    QVERIFY2(paintCounter.paints > 0, "Expected cursor move to trigger gutter repaint in relative mode");

    QVERIFY(viewA.executeExCommand(QStringLiteral("set rnu?")));
    QVERIFY(viewA.exCommandBar() != nullptr);
    QCOMPARE(viewA.exCommandBar()->infoText(), QStringLiteral("relativenumber"));

    QVERIFY(viewA.executeExCommand(QStringLiteral("set nornu")));
    QVERIFY(!viewA.relativeLineNumbers());
    QVERIFY(!viewB.relativeLineNumbers());
    QVERIFY(!editPage.relativeLineNumbers());

    QVERIFY(viewA.executeExCommand(QStringLiteral("set relativenumber?")));
    QCOMPARE(viewA.exCommandBar()->infoText(), QStringLiteral("norelativenumber"));

    QVERIFY(viewA.executeExCommand(QStringLiteral("set relativenumber")));
    QVERIFY(viewA.relativeLineNumbers());

    QVERIFY(viewA.executeExCommand(QStringLiteral("set norelativenumber")));
    QVERIFY(!viewA.relativeLineNumbers());

    QVERIFY(viewA.executeExCommand(QStringLiteral("set rnu!")));
    QVERIFY(viewA.relativeLineNumbers());

    QVERIFY(viewA.executeExCommand(QStringLiteral("set invrnu")));
    QVERIFY(!viewA.relativeLineNumbers());

    QVERIFY(viewA.executeExCommand(QStringLiteral("set invrelativenumber")));
    QVERIFY(viewA.relativeLineNumbers());

    QVERIFY(viewA.executeExCommand(QStringLiteral("set relativenumber!")));
    QVERIFY(!viewA.relativeLineNumbers());

    // Compound :set arguments (`:set nu rnu` and `:set number nornu`).
    QVERIFY(viewA.executeExCommand(QStringLiteral("set nu rnu")));
    QVERIFY(viewA.relativeLineNumbers());
    QVERIFY(viewA.executeExCommand(QStringLiteral("set number nornu")));
    QVERIFY(!viewA.relativeLineNumbers());

    // Unknown :set option still returns false cleanly.
    QVERIFY(!viewA.executeExCommand(QStringLiteral("set unknownoptionxyz")));

    // Persist clean false state and restore env.
    cfg.setRelativeLineNumbersEnabled(false);
    if (prevCfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
  }

  void testGutterRightClickOpensMenuWithoutTogglingBreakpoint() {
    gridlock::ui::SourceCodeView view;
    view.setPlainText(QStringLiteral("int a = 1;\nint b = 2;\nint c = 3;\nint d = 4;\nreturn a + b;\n"));
    view.resize(600, 260);
    view.show();
    QCoreApplication::processEvents();
    QVERIFY(view.breakpoints().isEmpty());

    const QPointF clickPos(6.0, 22.0);
    bool menuOpened = false;
    bool hasExecCenter = false;
    bool hasCondBp = false;
    QTimer::singleShot(30, &view, [&]() {
      if (auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
        menuOpened = true;
        for (QAction* act : menu->actions()) {
          if (!act) continue;
          if (act->text().contains(QStringLiteral("Execution Control Center"))) hasExecCenter = true;
          if (act->text().contains(QStringLiteral("Conditional Breakpoint"))) hasCondBp = true;
        }
        menu->close();
      }
    });

    QMouseEvent rightEv(QEvent::MouseButtonPress, clickPos, view.mapToGlobal(clickPos.toPoint()),
                        Qt::RightButton, Qt::RightButton, Qt::NoModifier);
    view.lineNumberAreaMousePressEvent(&rightEv);
    QCoreApplication::processEvents();

    QVERIFY2(menuOpened, "Right-clicking the gutter must open the gutter context menu");
    QVERIFY(hasExecCenter);
    QVERIFY(hasCondBp);
    QVERIFY2(view.breakpoints().isEmpty(), "Right-clicking the gutter must not toggle or create a breakpoint");

    QMouseEvent leftEv(QEvent::MouseButtonPress, clickPos, view.mapToGlobal(clickPos.toPoint()),
                       Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    view.lineNumberAreaMousePressEvent(&leftEv);
    QCoreApplication::processEvents();
    QCOMPARE(view.breakpoints().size(), 1);

    QMouseEvent leftEv2(QEvent::MouseButtonPress, clickPos, view.mapToGlobal(clickPos.toPoint()),
                        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    view.lineNumberAreaMousePressEvent(&leftEv2);
    QCoreApplication::processEvents();
    QVERIFY(view.breakpoints().isEmpty());
  }
};

QTEST_MAIN(TestGitGutter)
#include "test_git_gutter.moc"
