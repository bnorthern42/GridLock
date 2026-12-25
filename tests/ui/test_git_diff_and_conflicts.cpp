/**
 * @file test_git_diff_and_conflicts.cpp
 * @brief Headless unit and UI tests for GitDiffHighlighter, Open-in-Editor, and Merge Conflict Resolution.
 */

#include "core/git/GitConflictResolver.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/docks/git/GitBisectTab.hpp"
#include "ui/docks/git/GitBranchesTagsRemotesTab.hpp"
#include "ui/docks/git/GitCommitGraphView.hpp"
#include "ui/docks/git/GitCommitInspectorWidget.hpp"
#include "ui/docks/git/GitConflictResolverDialog.hpp"
#include "ui/docks/git/GitDiffHighlighter.hpp"
#include "ui/docks/git/GitDockWidget.hpp"
#include "ui/docks/git/GitHistoryBisectTab.hpp"
#include "ui/docks/git/GitNotesTab.hpp"
#include "ui/docks/git/GitPatchEmailDialog.hpp"
#include "ui/docks/git/GitPlumbingInspectorDialog.hpp"
#include "ui/docks/git/GitStagingTab.hpp"
#include "ui/docks/git/GitStashesTab.hpp"
#include "ui/docks/git/GitWorktreesMaintenanceTab.hpp"
#include "ui/mainwindow/MainWindow.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QScrollBar>
#include <QSignalSpy>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QTabBar>
#include <QTabWidget>
#include <QTableView>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest/QtTest>

#include <algorithm>
#include <chrono>

namespace {

bool runGit(const QString& dir, const QStringList& args, QString* out = nullptr, int* exitCodeOut = nullptr) {
  QProcess p;
  p.setWorkingDirectory(dir);
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
  p.setProcessEnvironment(env);
  p.start(QStringLiteral("git"), args);
  if (!p.waitForFinished(10000)) return false;
  if (out) *out = QString::fromUtf8(p.readAllStandardOutput());
  if (exitCodeOut) *exitCodeOut = p.exitCode();
  return p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
}

bool writeTextFile(const QString& path, const QString& text) {
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  f.write(text.toUtf8());
  f.close();
  return true;
}

QString readTextFile(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return {};
  return QString::fromUtf8(f.readAll());
}

bool waitUntil(const std::function<bool()>& pred,
               std::chrono::milliseconds timeout = std::chrono::milliseconds(4000)) {
  QDeadlineTimer timer(timeout);
  while (!timer.hasExpired()) {
    if (pred()) return true;
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
  }
  return pred();
}

}  // namespace

class TestGitDiffAndConflicts : public QObject {
  Q_OBJECT

 private slots:
  void testDiffHighlighterClassifiesAndThemesDarkAndLight() {
    using gridlock::ui::GitDiffHighlighter;
    using gridlock::ui::GitDiffLineKind;

    int state = 0;
    QCOMPARE(GitDiffHighlighter::classifyLine(QStringLiteral("diff --git a/a.cpp b/a.cpp"), 0, &state),
             GitDiffLineKind::MetaHeader);
    QCOMPARE(GitDiffHighlighter::classifyLine(QStringLiteral("index 111..222 100644"), 0, &state),
             GitDiffLineKind::MetaHeader);
    QCOMPARE(GitDiffHighlighter::classifyLine(QStringLiteral("--- a/a.cpp"), 0, &state),
             GitDiffLineKind::FileHeader);
    QCOMPARE(GitDiffHighlighter::classifyLine(QStringLiteral("+++ b/a.cpp"), 0, &state),
             GitDiffLineKind::FileHeader);
    QCOMPARE(GitDiffHighlighter::classifyLine(QStringLiteral("@@ -1,3 +1,4 @@ int main()"), 0, &state),
             GitDiffLineKind::HunkHeader);
    QCOMPARE(GitDiffHighlighter::classifyLine(QStringLiteral("+  return 1;"), 0, &state),
             GitDiffLineKind::Added);
    QCOMPARE(GitDiffHighlighter::classifyLine(QStringLiteral("-  return 0;"), 0, &state),
             GitDiffLineKind::Removed);
    QCOMPARE(GitDiffHighlighter::classifyLine(QStringLiteral("   int x = 0;"), 0, &state),
             GitDiffLineKind::Context);

    // Stateful diff3 conflict block progression.
    int s = 0;
    QCOMPARE(GitDiffHighlighter::classifyLine(QStringLiteral("<<<<<<< HEAD"), s, &s),
             GitDiffLineKind::ConflictOursMarker);
    QCOMPARE(s, 1);
    QCOMPARE(GitDiffHighlighter::classifyLine(QStringLiteral("ours line"), s, &s),
             GitDiffLineKind::ConflictOursBody);
    QCOMPARE(GitDiffHighlighter::classifyLine(QStringLiteral("||||||| base"), s, &s),
             GitDiffLineKind::ConflictBaseMarker);
    QCOMPARE(s, 2);
    QCOMPARE(GitDiffHighlighter::classifyLine(QStringLiteral("base line"), s, &s),
             GitDiffLineKind::ConflictBaseBody);
    QCOMPARE(GitDiffHighlighter::classifyLine(QStringLiteral("======="), s, &s),
             GitDiffLineKind::ConflictSepMarker);
    QCOMPARE(s, 3);
    QCOMPARE(GitDiffHighlighter::classifyLine(QStringLiteral("theirs line"), s, &s),
             GitDiffLineKind::ConflictTheirsBody);
    QCOMPARE(GitDiffHighlighter::classifyLine(QStringLiteral(">>>>>>> feature"), s, &s),
             GitDiffLineKind::ConflictTheirsMarker);
    QCOMPARE(s, 0);

    QPlainTextEdit edit;
    auto* hl = new GitDiffHighlighter(edit.document());
    edit.setPlainText(QStringLiteral(
        "diff --git a/a.cpp b/a.cpp\n"
        "--- a/a.cpp\n"
        "+++ b/a.cpp\n"
        "@@ -1,2 +1,2 @@\n"
        "-old\n"
        "+new\n"
        "<<<<<<< HEAD\n"
        "ours\n"
        "=======\n"
        "theirs\n"
        ">>>>>>> feature\n"));

    auto verifyPaletteFormats = [&]() {
      const auto pal = gridlock::core::ThemeManager::activePalette();
      const QColor baseBg(pal.inputHex.isEmpty() ? pal.canvasHex : pal.inputHex);
      auto blend = [&](const QColor& tint) {
        const qreal a = tint.alphaF();
        return QColor(qRound(tint.red() * a + baseBg.red() * (1.0 - a)),
                      qRound(tint.green() * a + baseBg.green() * (1.0 - a)),
                      qRound(tint.blue() * a + baseBg.blue() * (1.0 - a)));
      };
      const QTextCharFormat addF = hl->formatForKind(GitDiffLineKind::Added);
      const QTextCharFormat delF = hl->formatForKind(GitDiffLineKind::Removed);
      const QTextCharFormat hunkF = hl->formatForKind(GitDiffLineKind::HunkHeader);
      const QTextCharFormat metaF = hl->formatForKind(GitDiffLineKind::MetaHeader);
      const QTextCharFormat oursF = hl->formatForKind(GitDiffLineKind::ConflictOursMarker);
      const QTextCharFormat sepF = hl->formatForKind(GitDiffLineKind::ConflictSepMarker);
      const QTextCharFormat theirsF = hl->formatForKind(GitDiffLineKind::ConflictTheirsMarker);
      QVERIFY(addF.foreground().color() != delF.foreground().color());
      QVERIFY(hunkF.foreground().color() != addF.foreground().color());
      QVERIFY(metaF.foreground().color() != addF.foreground().color());
      QVERIFY(oursF.background().color() != theirsF.background().color());
      QVERIFY(oursF.background().color() != sepF.background().color());
      QVERIFY(oursF.background().color().alpha() > 0);
      QVERIFY(theirsF.background().color().alpha() > 0);
      // WCAG AA contrast (>= 4.5:1) for diff foregrounds over their tinted backgrounds.
      QVERIFY(gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(
                  addF.foreground().color(), blend(addF.background().color())) >= 4.5);
      QVERIFY(gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(
                  delF.foreground().color(), blend(delF.background().color())) >= 4.5);
      QVERIFY(gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(
                  hunkF.foreground().color(), blend(hunkF.background().color())) >= 4.5);
    };

    auto& tm = gridlock::core::ThemeManager::instance();
    tm.applyTheme(QStringLiteral("nord_dark"));
    hl->reloadStyle();
    verifyPaletteFormats();

    tm.applyTheme(QStringLiteral("solarized_light"));
    hl->reloadStyle();
    verifyPaletteFormats();

    // Verify all Git diff/output viewers instantiate a GitDiffHighlighter on their document.
    gridlock::ui::GitStagingTab staging;
    QVERIFY(staging.hunkPreview()->document()->findChild<GitDiffHighlighter*>() != nullptr);

    gridlock::ui::GitCommitInspectorWidget inspector;
    auto* inspHl = inspector.diffView()->document()->findChild<GitDiffHighlighter*>();
    QVERIFY(inspHl != nullptr);
    QVERIFY(!inspHl->paintDiffBackgrounds());

    gridlock::ui::GitPatchEmailDialog patchDlg(QString(), 0);
    QVERIFY(patchDlg.previewPane()->document()->findChild<GitDiffHighlighter*>() != nullptr);

    gridlock::ui::GitPlumbingInspectorDialog plumbingDlg(QString(), 0);
    QVERIFY(plumbingDlg.outputView()->document()->findChild<GitDiffHighlighter*>() != nullptr);
  }

  void testConflictResolverUnit2WayAndDiff3() {
    using gridlock::core::git::ConflictChoice;
    using gridlock::core::git::GitConflictResolver;

    QVERIFY(GitConflictResolver::isConflictedPorcelainCode(QStringLiteral("UU")));
    QVERIFY(GitConflictResolver::isConflictedPorcelainCode(QStringLiteral("AA")));
    QVERIFY(GitConflictResolver::isConflictedPorcelainCode(QStringLiteral("DD")));
    QVERIFY(GitConflictResolver::isConflictedPorcelainCode(QStringLiteral("AU")));
    QVERIFY(GitConflictResolver::isConflictedPorcelainCode(QStringLiteral("UA")));
    QVERIFY(GitConflictResolver::isConflictedPorcelainCode(QStringLiteral("DU")));
    QVERIFY(GitConflictResolver::isConflictedPorcelainCode(QStringLiteral("UD")));
    QVERIFY(!GitConflictResolver::isConflictedPorcelainCode(QStringLiteral("M ")));
    QVERIFY(!GitConflictResolver::isConflictedPorcelainCode(QStringLiteral(" M")));
    QVERIFY(!GitConflictResolver::isConflictedPorcelainCode(QStringLiteral("??")));

    // 2-way conflict with two blocks.
    const QString twoWay = QStringLiteral(
        "top\n"
        "<<<<<<< HEAD\n"
        "ours1\n"
        "=======\n"
        "theirs1\n"
        ">>>>>>> feature\n"
        "middle\n"
        "<<<<<<< HEAD\n"
        "ours2\n"
        "=======\n"
        "theirs2\n"
        ">>>>>>> feature\n"
        "bottom\n");
    const auto blocks = GitConflictResolver::parseConflicts(twoWay);
    QCOMPARE(blocks.size(), 2);
    QCOMPARE(blocks[0].oursLabel, QStringLiteral("HEAD"));
    QCOMPARE(blocks[0].theirsLabel, QStringLiteral("feature"));
    QCOMPARE(blocks[0].oursContent, QStringLiteral("ours1"));
    QCOMPARE(blocks[0].theirsContent, QStringLiteral("theirs1"));
    QCOMPARE(blocks[1].oursContent, QStringLiteral("ours2"));
    QCOMPARE(blocks[1].theirsContent, QStringLiteral("theirs2"));

    // Resolve single block leaves second block untouched.
    const QString partial = GitConflictResolver::resolveConflictAt(twoWay, 0, ConflictChoice::AcceptOurs);
    QCOMPARE(GitConflictResolver::parseConflicts(partial).size(), 1);
    QVERIFY(partial.contains(QStringLiteral("ours1\nmiddle\n")));
    QVERIFY(GitConflictResolver::hasConflictMarkers(partial));

    // Resolve all blocks with Ours, Theirs, and Both.
    const QString allOurs = GitConflictResolver::resolveAllConflicts(twoWay, ConflictChoice::AcceptOurs);
    QVERIFY(!GitConflictResolver::hasConflictMarkers(allOurs));
    QCOMPARE(allOurs, QStringLiteral("top\nours1\nmiddle\nours2\nbottom\n"));

    const QString allTheirs = GitConflictResolver::resolveAllConflicts(twoWay, ConflictChoice::AcceptTheirs);
    QVERIFY(!GitConflictResolver::hasConflictMarkers(allTheirs));
    QCOMPARE(allTheirs, QStringLiteral("top\ntheirs1\nmiddle\ntheirs2\nbottom\n"));

    const QString allBoth = GitConflictResolver::resolveAllConflicts(twoWay, ConflictChoice::AcceptBoth);
    QVERIFY(!GitConflictResolver::hasConflictMarkers(allBoth));
    QCOMPARE(allBoth, QStringLiteral("top\nours1\ntheirs1\nmiddle\nours2\ntheirs2\nbottom\n"));

    // diff3 conflict with ||||||| base section.
    const QString diff3 = QStringLiteral(
        "hdr\n"
        "<<<<<<< HEAD\n"
        "int x = 2;\n"
        "||||||| parent\n"
        "int x = 1;\n"
        "=======\n"
        "int x = 3;\n"
        ">>>>>>> branch\n"
        "end\n");
    const auto d3Blocks = GitConflictResolver::parseConflicts(diff3);
    QCOMPARE(d3Blocks.size(), 1);
    QVERIFY(d3Blocks[0].baseLine > d3Blocks[0].startLine);
    QCOMPARE(d3Blocks[0].baseLabel, QStringLiteral("parent"));
    QCOMPARE(d3Blocks[0].baseContent, QStringLiteral("int x = 1;"));
    QCOMPARE(GitConflictResolver::resolveAllConflicts(diff3, ConflictChoice::AcceptOurs),
             QStringLiteral("hdr\nint x = 2;\nend\n"));
    QCOMPARE(GitConflictResolver::resolveAllConflicts(diff3, ConflictChoice::AcceptTheirs),
             QStringLiteral("hdr\nint x = 3;\nend\n"));
    QCOMPARE(GitConflictResolver::resolveAllConflicts(diff3, ConflictChoice::AcceptBoth),
             QStringLiteral("hdr\nint x = 2;\nint x = 3;\nend\n"));

    // Blank line inside ours side is preserved verbatim; stray ======= marker is detected.
    const QString blankSide = QStringLiteral(
        "a\n"
        "<<<<<<< HEAD\n"
        "\n"
        "=======\n"
        "b\n"
        ">>>>>>> feat\n"
        "c\n");
    QCOMPARE(GitConflictResolver::resolveConflictAt(blankSide, 0, ConflictChoice::AcceptOurs),
             QStringLiteral("a\n\nc\n"));
    QCOMPARE(GitConflictResolver::resolveAllConflicts(blankSide, ConflictChoice::AcceptOurs),
             QStringLiteral("a\n\nc\n"));
    QVERIFY(GitConflictResolver::hasConflictMarkers(QStringLiteral("foo\n=======\nbar\n")));
  }

  void testOpenInEditorFromStagingAndCommitInspector() {
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
      QSKIP("git executable not available");
    }
    QTemporaryDir repoDir;
    QVERIFY(repoDir.isValid());
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("init")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("t@gridlock.local")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Tester")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("commit.gpgsign"), QStringLiteral("false")}));

    const QString keptPath = QDir(repoDir.path()).filePath(QStringLiteral("kept.cpp"));
    const QString deletedPath = QDir(repoDir.path()).filePath(QStringLiteral("deleted.cpp"));
    QVERIFY(writeTextFile(keptPath, QStringLiteral("int kept() { return 1; }\n")));
    QVERIFY(writeTextFile(deletedPath, QStringLiteral("int gone() { return 0; }\n")));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("add"), QStringLiteral("kept.cpp"), QStringLiteral("deleted.cpp")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("initial")}));

    // Commit 2 modifies kept.cpp and deletes deleted.cpp.
    QVERIFY(writeTextFile(keptPath, QStringLiteral("int kept() { return 2; }\n")));
    QVERIFY(QFile::remove(deletedPath));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("add"), QStringLiteral("-A")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("modify and delete")}));

    QString headSha;
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}, &headSha));
    headSha = headSha.trimmed();

    // Create a working-tree modification on kept.cpp and a deleted tracked file to test Staging tab.
    const QString wtDeleted = QDir(repoDir.path()).filePath(QStringLiteral("wt_removed.cpp"));
    QVERIFY(writeTextFile(wtDeleted, QStringLiteral("int removed() { return 0; }\n")));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("add"), QStringLiteral("wt_removed.cpp")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("add wt_removed")}));
    QVERIFY(QFile::remove(wtDeleted));
    QVERIFY(writeTextFile(keptPath, QStringLiteral("int kept() { return 3; }\n")));

    // 1. Test GitStagingTab activation emits openFileRequested for existing file and skips deleted.
    gridlock::ui::GitStagingTab staging;
    staging.setRepositoryRoot(repoDir.path(), true);
    QVERIFY(waitUntil([&]() { return staging.filesTable()->rowCount() >= 2; }));

    QSignalSpy stagingSpy(&staging, &gridlock::ui::GitStagingTab::openFileRequested);
    int keptRow = -1;
    int delRow = -1;
    for (int r = 0; r < staging.filesTable()->rowCount(); ++r) {
      const QString rel = staging.filesTable()->item(r, 2)->data(Qt::UserRole).toString();
      if (rel == QLatin1String("kept.cpp")) keptRow = r;
      if (rel == QLatin1String("wt_removed.cpp")) delRow = r;
    }
    QVERIFY(keptRow >= 0);
    QVERIFY(delRow >= 0);

    staging.filesTable()->setCurrentCell(keptRow, 2);
    emit staging.filesTable()->cellActivated(keptRow, 2);
    QCOMPARE(stagingSpy.size(), 1);
    QCOMPARE(QFileInfo(stagingSpy.first().at(0).toString()).canonicalFilePath(),
             QFileInfo(keptPath).canonicalFilePath());

    staging.filesTable()->setCurrentCell(delRow, 2);
    emit staging.filesTable()->cellActivated(delRow, 2);
    QCOMPARE(stagingSpy.size(), 1);

    // 2. Test GitCommitInspectorWidget activation emits openFileRequested for existing file and skips deleted.
    gridlock::ui::GitCommitInspectorWidget inspector;
    inspector.inspectCommit(repoDir.path(), headSha, headSha.left(8), QStringLiteral("modify and delete"));
    QVERIFY(waitUntil([&]() { return inspector.filesList()->count() >= 3; }));

    QSignalSpy inspSpy(&inspector, &gridlock::ui::GitCommitInspectorWidget::openFileRequested);
    int inspKeptRow = -1;
    int inspDelRow = -1;
    for (int r = 1; r < inspector.filesList()->count(); ++r) {
      const QString txt = inspector.filesList()->item(r)->text();
      if (txt == QLatin1String("kept.cpp")) inspKeptRow = r;
      if (txt == QLatin1String("deleted.cpp")) inspDelRow = r;
    }
    QVERIFY(inspKeptRow >= 1);
    QVERIFY(inspDelRow >= 1);

    emit inspector.filesList()->itemActivated(inspector.filesList()->item(0));
    QCOMPARE(inspSpy.size(), 0);

    emit inspector.filesList()->itemActivated(inspector.filesList()->item(inspKeptRow));
    QCOMPARE(inspSpy.size(), 1);
    QCOMPARE(QFileInfo(inspSpy.first().at(0).toString()).canonicalFilePath(),
             QFileInfo(keptPath).canonicalFilePath());

    emit inspector.filesList()->itemActivated(inspector.filesList()->item(inspDelRow));
    QCOMPARE(inspSpy.size(), 1);
  }

  void testRealGitMergeConflictDetectionAndResolverDialog() {
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
      QSKIP("git executable not available");
    }
    QTemporaryDir repoDir;
    QVERIFY(repoDir.isValid());
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("main")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("t@gridlock.local")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Tester")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("commit.gpgsign"), QStringLiteral("false")}));

    const QString conflictPath = QDir(repoDir.path()).filePath(QStringLiteral("conflict.txt"));
    QVERIFY(writeTextFile(conflictPath, QStringLiteral("header\nbase line\nfooter\n")));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("add"), QStringLiteral("conflict.txt")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("base")}));

    // Create diverging feature branch.
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("checkout"), QStringLiteral("-b"), QStringLiteral("feature")}));
    QVERIFY(writeTextFile(conflictPath, QStringLiteral("header\nfeature value\nfooter\n")));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("add"), QStringLiteral("conflict.txt")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("feature change")}));

    // Diverge on main and trigger a real merge conflict.
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("checkout"), QStringLiteral("main")}));
    QVERIFY(writeTextFile(conflictPath, QStringLiteral("header\nmain value\nfooter\n")));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("add"), QStringLiteral("conflict.txt")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("main change")}));

    int mergeExit = 0;
    const bool mergedCleanly = runGit(repoDir.path(), {QStringLiteral("merge"), QStringLiteral("feature")}, nullptr, &mergeExit);
    QVERIFY(!mergedCleanly);
    QVERIFY(mergeExit != 0);
    QVERIFY(gridlock::core::git::GitConflictResolver::isMergeInProgress(repoDir.path()));

    // 1. GitStagingTab detects UU conflict and shows merge banner.
    gridlock::ui::GitStagingTab staging;
    staging.setRepositoryRoot(repoDir.path(), true);
    QVERIFY(waitUntil([&]() { return staging.conflictCount() == 1; }));
    QCOMPARE(staging.firstConflictedFilePath(), QStringLiteral("conflict.txt"));
    QVERIFY(staging.mergeBanner() != nullptr);
    QVERIFY(!staging.mergeBanner()->isHidden());

    // 2. GitConflictResolverDialog loads conflict, emits openFileRequested, resolves, and stages.
    gridlock::ui::GitConflictResolverDialog dlg(repoDir.path(), QStringLiteral("conflict.txt"));
    QCOMPARE(dlg.conflictCount(), 1);
    QCOMPARE(dlg.activeConflictIndex(), 0);
    QVERIFY(dlg.editorView()->toPlainText().contains(QStringLiteral("<<<<<<<")));
    QVERIFY(!dlg.editorView()->extraSelections().isEmpty());
    // Single-conflict file disables prev/next navigation with explanatory tooltips.
    auto* prevBtn = dlg.findChild<QPushButton*>(QStringLiteral("gitConflictPrevBtn"));
    QVERIFY(prevBtn && !prevBtn->isEnabled() && !prevBtn->toolTip().isEmpty());

    QSignalSpy openSpy(&dlg, &gridlock::ui::GitConflictResolverDialog::openFileRequested);
    auto* openBtn = dlg.findChild<QPushButton*>(QStringLiteral("gitConflictOpenEditorBtn"));
    QVERIFY(openBtn != nullptr);
    openBtn->click();
    QCOMPARE(openSpy.size(), 1);
    QCOMPARE(QFileInfo(openSpy.first().at(0).toString()).canonicalFilePath(),
             QFileInfo(conflictPath).canonicalFilePath());

    dlg.applyChoiceToAll(gridlock::core::git::ConflictChoice::AcceptBoth);
    QCOMPARE(dlg.conflictCount(), 0);
    QVERIFY(!gridlock::core::git::GitConflictResolver::hasConflictMarkers(dlg.editorView()->toPlainText()));
    QVERIFY(dlg.editorView()->toPlainText().contains(QStringLiteral("main value")));
    QVERIFY(dlg.editorView()->toPlainText().contains(QStringLiteral("feature value")));

    QSignalSpy stagedSpy(&dlg, &gridlock::ui::GitConflictResolverDialog::fileResolvedAndStaged);
    auto* stageBtn = dlg.findChild<QPushButton*>(QStringLiteral("gitConflictMarkResolvedBtn"));
    QVERIFY(stageBtn != nullptr);
    stageBtn->click();
    QVERIFY(waitUntil([&]() { return stagedSpy.size() == 1; }));

    const QString diskContent = readTextFile(conflictPath);
    QVERIFY(!gridlock::core::git::GitConflictResolver::hasConflictMarkers(diskContent));
    QVERIFY(diskContent.contains(QStringLiteral("main value")));
    QVERIFY(diskContent.contains(QStringLiteral("feature value")));

    QString porcelain;
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("status"), QStringLiteral("--porcelain=v1")}, &porcelain));
    QVERIFY2(!porcelain.contains(QStringLiteral("UU ")), qPrintable(porcelain));
    QVERIFY2(porcelain.contains(QStringLiteral("M  conflict.txt")), qPrintable(porcelain));
  }

  void testRefreshStatusPreservesFileSelectionAndScrollAcrossRowShift() {
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
      QSKIP("git executable not available");
    }
    QTemporaryDir repoDir;
    QVERIFY(repoDir.isValid());
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("init")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("t@gridlock.local")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Tester")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("commit.gpgsign"), QStringLiteral("false")}));

    QString baseLines;
    for (int i = 1; i <= 60; ++i) {
      baseLines += QStringLiteral("int line_%1 = %1;\n").arg(i);
    }
    const QString aPath = QDir(repoDir.path()).filePath(QStringLiteral("a_inserted.cpp"));
    const QString bPath = QDir(repoDir.path()).filePath(QStringLiteral("b_middle.cpp"));
    const QString cPath = QDir(repoDir.path()).filePath(QStringLiteral("c_tail.cpp"));
    QVERIFY(writeTextFile(aPath, QStringLiteral("int a_val = 0;\n")));
    QVERIFY(writeTextFile(bPath, baseLines));
    QVERIFY(writeTextFile(cPath, QStringLiteral("int c_val = 1;\n")));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("add"), QStringLiteral("a_inserted.cpp"),
                                    QStringLiteral("b_middle.cpp"), QStringLiteral("c_tail.cpp")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("initial")}));

    auto makeModifiedB = [](const QString& tag) {
      QString text;
      for (int i = 1; i <= 60; ++i) {
        text += QStringLiteral("int line_%1 = %2; // %3\n").arg(i).arg(i + 1000).arg(tag);
      }
      return text;
    };
    QVERIFY(writeTextFile(bPath, makeModifiedB(QStringLiteral("B_ORIG"))));
    QVERIFY(writeTextFile(cPath, QStringLiteral("int c_val = 2;\n")));

    gridlock::ui::GitStagingTab staging;
    staging.resize(900, 420);
    staging.show();
    staging.setRepositoryRoot(repoDir.path(), true);
    QVERIFY(waitUntil([&]() { return staging.filesTable()->rowCount() == 2; }));

    auto findRowByRelPath = [&](const QString& relPath) {
      for (int r = 0; r < staging.filesTable()->rowCount(); ++r) {
        if (staging.filesTable()->item(r, 2)->data(Qt::UserRole).toString() == relPath) {
          return r;
        }
      }
      return -1;
    };

    const int origBRow = findRowByRelPath(QStringLiteral("b_middle.cpp"));
    QCOMPARE(origBRow, 0);
    staging.filesTable()->setCurrentCell(origBRow, 2);
    emit staging.filesTable()->cellClicked(origBRow, 2);
    QVERIFY(waitUntil([&]() {
      return staging.hunkPreview()->toPlainText().contains(QStringLiteral("B_ORIG"));
    }));

    QScrollBar* sb = staging.hunkPreview()->verticalScrollBar();
    QVERIFY(sb != nullptr);
    QVERIFY(waitUntil([&]() { return sb->maximum() > 10; }));
    const int desiredScroll = (std::min)(15, sb->maximum());
    sb->setValue(desiredScroll);
    QCOMPARE(sb->value(), desiredScroll);

    // Watch for any spurious empty selection signal during table rebuild.
    bool sawEmptySelection = false;
    QSignalSpy selChangedSpy(staging.filesTable(), &QTableWidget::itemSelectionChanged);
    connect(staging.filesTable(), &QTableWidget::itemSelectionChanged, this, [&]() {
      if (staging.filesTable()->selectedItems().isEmpty()) sawEmptySelection = true;
    });
    if (auto* selModel = staging.filesTable()->selectionModel()) {
      connect(selModel, &QItemSelectionModel::selectionChanged, this, [&]() {
        if (selModel->selectedRows().isEmpty()) sawEmptySelection = true;
      });
    }

    // Modify tracked a_inserted.cpp (sorts above b_middle.cpp) and update b_middle.cpp.
    QVERIFY(writeTextFile(aPath, QStringLiteral("int a_val = 1;\n")));
    QVERIFY(writeTextFile(bPath, makeModifiedB(QStringLiteral("B_SHIFTED_SENTINEL"))));

    staging.refreshAll();
    QVERIFY(waitUntil([&]() {
      return staging.filesTable()->rowCount() == 3 &&
             staging.hunkPreview()->toPlainText().contains(QStringLiteral("B_SHIFTED_SENTINEL"));
    }));

    const int shiftedBRow = findRowByRelPath(QStringLiteral("b_middle.cpp"));
    QCOMPARE(shiftedBRow, 1);
    QCOMPARE(staging.filesTable()->currentRow(), shiftedBRow);
    QVERIFY(!staging.filesTable()->selectedItems().isEmpty());
    QCOMPARE(staging.filesTable()->item(staging.filesTable()->currentRow(), 2)->data(Qt::UserRole).toString(),
             QStringLiteral("b_middle.cpp"));
    QVERIFY2(!sawEmptySelection, "Mid-rebuild empty selection must not be emitted");
    QCOMPARE(selChangedSpy.count(), 0);
    QCOMPARE(sb->value(), desiredScroll);
  }

  void testRefreshStatusPreservesSelectionOnHunkStageAndClampsScroll() {
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
      QSKIP("git executable not available");
    }
    QTemporaryDir repoDir;
    QVERIFY(repoDir.isValid());
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("init")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("t@gridlock.local")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Tester")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("commit.gpgsign"), QStringLiteral("false")}));

    QStringList lines;
    for (int i = 1; i <= 90; ++i) {
      lines << QStringLiteral("line %1 original").arg(i);
    }
    const QString hunksPath = QDir(repoDir.path()).filePath(QStringLiteral("hunks.txt"));
    QVERIFY(writeTextFile(hunksPath, lines.join(QLatin1Char('\n')) + QLatin1Char('\n')));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("add"), QStringLiteral("hunks.txt")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("base")}));

    // Create two separated hunks: small hunk at line 2, long scrollable hunk at lines 35..85.
    QStringList modLines = lines;
    modLines[1] = QStringLiteral("line 2 HUNK_ONE_MARKER");
    for (int i = 34; i < 85; ++i) {
      modLines[i] = QStringLiteral("line %1 HUNK_TWO_LONG_MARKER").arg(i + 1);
    }
    QVERIFY(writeTextFile(hunksPath, modLines.join(QLatin1Char('\n')) + QLatin1Char('\n')));

    gridlock::ui::GitStagingTab staging;
    staging.resize(900, 420);
    staging.show();
    staging.setRepositoryRoot(repoDir.path(), true);
    QVERIFY(waitUntil([&]() { return staging.filesTable()->rowCount() == 1; }));

    auto* hunkCombo = staging.findChild<QComboBox*>(QStringLiteral("gitHunkSelector"));
    auto* stageHunkBtn = staging.findChild<QPushButton*>(QStringLiteral("gitStageHunkBtn"));
    QVERIFY(hunkCombo != nullptr);
    QVERIFY(stageHunkBtn != nullptr);

    staging.filesTable()->setCurrentCell(0, 2);
    emit staging.filesTable()->cellClicked(0, 2);
    QVERIFY(waitUntil([&]() {
      return hunkCombo->count() == 2 &&
             staging.hunkPreview()->toPlainText().contains(QStringLiteral("HUNK_ONE_MARKER"));
    }));

    // Stage hunk 1; selection must remain on hunks.txt and preview must show remaining hunk 2.
    stageHunkBtn->click();
    QVERIFY(waitUntil([&]() {
      return hunkCombo->count() == 1 &&
             staging.hunkPreview()->toPlainText().contains(QStringLiteral("HUNK_TWO_LONG_MARKER"));
    }));
    QCOMPARE(staging.filesTable()->currentRow(), 0);
    QCOMPARE(staging.filesTable()->item(0, 2)->data(Qt::UserRole).toString(),
             QStringLiteral("hunks.txt"));

    // Scroll to the bottom of the long remaining hunk, then shorten the diff and refresh.
    QScrollBar* sb = staging.hunkPreview()->verticalScrollBar();
    QVERIFY(sb != nullptr);
    QVERIFY(waitUntil([&]() { return sb->maximum() >= 15; }));
    const int tallMax = sb->maximum();
    sb->setValue(tallMax);
    QCOMPARE(sb->value(), tallMax);

    // Replace the 51-line second hunk with a short 2-line change so the new diff has a smaller max.
    QStringList shortLines = lines;
    shortLines[1] = QStringLiteral("line 2 HUNK_ONE_MARKER");
    shortLines[40] = QStringLiteral("line 41 SHORTENED_HUNK_SENTINEL");
    shortLines[41] = QStringLiteral("line 42 SHORTENED_HUNK_SENTINEL");
    QVERIFY(writeTextFile(hunksPath, shortLines.join(QLatin1Char('\n')) + QLatin1Char('\n')));

    staging.refreshAll();
    QVERIFY(waitUntil([&]() {
      return staging.hunkPreview()->toPlainText().contains(QStringLiteral("SHORTENED_HUNK_SENTINEL"));
    }));
    QCOMPARE(staging.filesTable()->currentRow(), 0);
    QVERIFY(sb->maximum() < tallMax);
    QCOMPARE(sb->value(), sb->maximum());
  }

  void testRefreshStatusHandlesVanishedSelectionCleanly() {
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
      QSKIP("git executable not available");
    }
    QTemporaryDir repoDir;
    QVERIFY(repoDir.isValid());
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("init")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("t@gridlock.local")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Tester")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("commit.gpgsign"), QStringLiteral("false")}));

    const QString alphaPath = QDir(repoDir.path()).filePath(QStringLiteral("alpha.cpp"));
    const QString betaPath = QDir(repoDir.path()).filePath(QStringLiteral("beta.cpp"));
    QVERIFY(writeTextFile(alphaPath, QStringLiteral("int alpha() { return 1; }\n")));
    QVERIFY(writeTextFile(betaPath, QStringLiteral("int beta() { return 1; }\n")));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("add"), QStringLiteral("alpha.cpp"), QStringLiteral("beta.cpp")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("init")}));

    QVERIFY(writeTextFile(alphaPath, QStringLiteral("int alpha() { return 2; } // ALPHA_MARKER\n")));
    QVERIFY(writeTextFile(betaPath, QStringLiteral("int beta() { return 2; } // BETA_MARKER\n")));

    gridlock::ui::GitStagingTab staging;
    staging.resize(900, 420);
    staging.show();
    staging.setRepositoryRoot(repoDir.path(), true);
    QVERIFY(waitUntil([&]() { return staging.filesTable()->rowCount() == 2; }));

    // Select beta.cpp (row 1) and verify its diff is shown.
    QCOMPARE(staging.filesTable()->item(1, 2)->data(Qt::UserRole).toString(),
             QStringLiteral("beta.cpp"));
    staging.filesTable()->setCurrentCell(1, 2);
    emit staging.filesTable()->cellClicked(1, 2);
    QVERIFY(waitUntil([&]() {
      return staging.hunkPreview()->toPlainText().contains(QStringLiteral("BETA_MARKER"));
    }));

    // Revert beta.cpp so it disappears while alpha.cpp remains: clamps to surviving row 0.
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("checkout"), QStringLiteral("--"), QStringLiteral("beta.cpp")}));
    staging.refreshAll();
    QVERIFY(waitUntil([&]() {
      return staging.filesTable()->rowCount() == 1 &&
             staging.hunkPreview()->toPlainText().contains(QStringLiteral("ALPHA_MARKER"));
    }));
    QCOMPARE(staging.filesTable()->currentRow(), 0);
    QCOMPARE(staging.filesTable()->item(0, 2)->data(Qt::UserRole).toString(),
             QStringLiteral("alpha.cpp"));
    QVERIFY(!staging.hunkPreview()->toPlainText().contains(QStringLiteral("BETA_MARKER")));

    // Revert alpha.cpp so the table becomes completely empty: selection and preview clear cleanly.
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("checkout"), QStringLiteral("--"), QStringLiteral("alpha.cpp")}));
    staging.refreshAll();
    QVERIFY(waitUntil([&]() { return staging.filesTable()->rowCount() == 0; }));
    QCOMPARE(staging.filesTable()->currentRow(), -1);
    QVERIFY(staging.filesTable()->selectedItems().isEmpty());
    QVERIFY(staging.hunkPreview()->toPlainText().isEmpty());
  }

  void testDockedGitTabsLayoutInvariantsAt1080pAnd720p() {
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
      QSKIP("git executable not available");
    }
    QTemporaryDir cfgDir;
    QTemporaryDir repoDir;
    QVERIFY(cfgDir.isValid() && repoDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    QVERIFY(runGit(repoDir.path(), {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("main")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("t@gridlock.local")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Tester")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("commit.gpgsign"), QStringLiteral("false")}));

    const QString fPath = QDir(repoDir.path()).filePath(QStringLiteral("main.cpp"));
    QVERIFY(writeTextFile(fPath, QStringLiteral("int main() {\n  return 0;\n}\n")));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("add"), QStringLiteral("main.cpp")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("initial commit")}));
    QVERIFY(writeTextFile(fPath, QStringLiteral("int main() {\n  return 42;\n}\n")));

    gridlock::ui::MainWindow mw;
    mw.show();
    QApplication::processEvents();
    (void)mw.switchWorkspaceDirectory(repoDir.path());
    mw.openGitDock(gridlock::ui::GitDockWidget::TabChanges);
    QApplication::processEvents();

    auto* gitDock = mw.gitDockWidget();
    QVERIFY(gitDock != nullptr);
    QTabWidget* tabs = gitDock->tabWidget();
    QVERIFY(tabs != nullptr);
    QCOMPARE(tabs->count(), 8);
    QCOMPARE(tabs->tabText(0), QStringLiteral("Changes"));
    QCOMPARE(tabs->tabText(1), QStringLiteral("Stashes"));
    QCOMPARE(tabs->tabText(2), QStringLiteral("Graph"));
    QCOMPARE(tabs->tabText(3), QStringLiteral("Reflog"));
    QCOMPARE(tabs->tabText(4), QStringLiteral("Bisect"));
    QCOMPARE(tabs->tabText(5), QStringLiteral("Branches"));
    QCOMPARE(tabs->tabText(6), QStringLiteral("Worktrees"));
    QCOMPARE(tabs->tabText(7), QStringLiteral("Notes"));

    // Right corner widget holds only the single compact More dropdown (not two wide text buttons).
    QWidget* rightCorner = tabs->cornerWidget(Qt::TopRightCorner);
    QVERIFY(rightCorner != nullptr);
    QVERIFY(rightCorner->findChildren<QPushButton*>().isEmpty());
    QVERIFY(gitDock->moreButton() != nullptr);
    QVERIFY(gitDock->moreMenu() != nullptr);
    QVERIFY(gitDock->moreMenu()->findChild<QAction*>(QStringLiteral("gitDockMorePatchEmailAction")) != nullptr);
    QVERIFY(gitDock->moreMenu()->findChild<QAction*>(QStringLiteral("gitDockMorePlumbingAction")) != nullptr);
    QVERIFY(gitDock->moreMenu()->findChild<QAction*>(QStringLiteral("gitDockMoreRunCommandAction")) != nullptr);
    // VCS menu still exposes Patches & Email and Plumbing actions.
    QVERIFY(mw.findChild<QAction*>(QStringLiteral("actionVcsPatchOps")) != nullptr);
    QVERIFY(mw.findChild<QAction*>(QStringLiteral("actionVcsPlumbingCommand")) != nullptr);

    // Graph view has no permanent Bisect toolbar and hides the active chip when bisect is inactive.
    auto* graphView = gitDock->graphView();
    QVERIFY(graphView != nullptr);
    QVERIFY(graphView->findChild<QFrame*>(QStringLiteral("gitBisectBar")) == nullptr);
    QVERIFY(graphView->findChild<QTabWidget*>() == nullptr);
    QVERIFY(graphView->bisectActiveChip() != nullptr);
    QVERIFY(graphView->bisectActiveChip()->isHidden());

    auto mappedRect = [](QWidget* w, QWidget* root) {
      return QRect(w->mapTo(root, QPoint(0, 0)), w->size());
    };
    auto assertNoVerticalOverlap = [&](QWidget* root, QWidget* a, QWidget* b, const char* msg) {
      QVERIFY2(a && b && a->isVisibleTo(root) && b->isVisibleTo(root), msg);
      const QRect ra = mappedRect(a, root);
      const QRect rb = mappedRect(b, root);
      QVERIFY2(!ra.intersects(rb),
               qPrintable(QStringLiteral("%1: rects overlap (%2,%3 %4x%5) vs (%6,%7 %8x%9)")
                              .arg(QString::fromLatin1(msg))
                              .arg(ra.x()).arg(ra.y()).arg(ra.width()).arg(ra.height())
                              .arg(rb.x()).arg(rb.y()).arg(rb.width()).arg(rb.height())));
    };
    auto assertReadableControls = [&](QWidget* page, bool checkBoundsAndPairs = false) {
      QVector<QWidget*> interactive;
      const QRect pageBounds(QPoint(0, 0), page->size());
      for (QWidget* child : page->findChildren<QWidget*>()) {
        if (!child || !child->isVisibleTo(page)) continue;
        const bool isInteractive = qobject_cast<QPushButton*>(child) || qobject_cast<QComboBox*>(child) ||
                                   qobject_cast<QSpinBox*>(child) || qobject_cast<QLineEdit*>(child) ||
                                   qobject_cast<QCheckBox*>(child);
        const bool isCtrl = isInteractive || qobject_cast<QLabel*>(child);
        if (!isCtrl) continue;
        if (child->objectName().isEmpty() && qobject_cast<QLineEdit*>(child)) continue;
        const int fmH = child->fontMetrics().height();
        QVERIFY2(child->height() >= fmH,
                 qPrintable(QStringLiteral("Control %1 height %2 < fontMetrics().height() %3")
                                .arg(child->objectName()).arg(child->height()).arg(fmH)));
        if (checkBoundsAndPairs && isInteractive) {
          const QRect cr = mappedRect(child, page);
          QVERIFY2(pageBounds.contains(cr),
                   qPrintable(QStringLiteral("Control %1 clipped outside %2: (%3,%4 %5x%6) vs %7x%8")
                                  .arg(child->objectName(), page->objectName())
                                  .arg(cr.x()).arg(cr.y()).arg(cr.width()).arg(cr.height())
                                  .arg(pageBounds.width()).arg(pageBounds.height())));
          interactive.push_back(child);
        }
      }
      if (checkBoundsAndPairs) {
        for (int i = 0; i < interactive.size(); ++i) {
          for (int j = i + 1; j < interactive.size(); ++j) {
            if (interactive[i]->isAncestorOf(interactive[j]) || interactive[j]->isAncestorOf(interactive[i])) continue;
            const QRect ri = mappedRect(interactive[i], page);
            const QRect rj = mappedRect(interactive[j], page);
            QVERIFY2(!ri.intersects(rj),
                     qPrintable(QStringLiteral("Controls %1 and %2 overlap in %3")
                                    .arg(interactive[i]->objectName(), interactive[j]->objectName(), page->objectName())));
          }
        }
      }
    };

    for (const QSize& winSize : {QSize(1920, 1080), QSize(1280, 720)}) {
      mw.resize(winSize);
      QApplication::processEvents();
      const bool is1080p = (winSize == QSize(1920, 1080));

      // 1. Changes tab
      gitDock->openChangesTab();
      QApplication::processEvents();
      auto* changes = gitDock->stagingTab();
      auto* filesBar = changes->findChild<QWidget*>(QStringLiteral("gitStagingFilesActionBar"));
      auto* commitBar = changes->findChild<QWidget*>(QStringLiteral("gitStagingCommitBar"));
      auto* hunkBar = changes->findChild<QWidget*>(QStringLiteral("gitStagingHunkBar"));
      assertNoVerticalOverlap(changes, filesBar, changes->filesTable(), "Changes filesBar vs filesTable");
      assertNoVerticalOverlap(changes, changes->filesTable(), commitBar, "Changes filesTable vs commitBar");
      assertNoVerticalOverlap(changes, hunkBar, changes->hunkPreview(), "Changes hunkBar vs hunkPreview");
      assertReadableControls(changes);
      QVERIFY(changes->filesTable()->height() >= 3 * changes->filesTable()->fontMetrics().height());
      QVERIFY(changes->hunkPreview()->height() >= 3 * changes->hunkPreview()->fontMetrics().height());

      // 2. Stashes tab (single compact toolbar, full-height table + patch preview)
      gitDock->openStashesTab();
      QApplication::processEvents();
      auto* stashes = gitDock->stashesTab();
      assertNoVerticalOverlap(stashes, stashes->toolbar(), stashes->stashesTable(), "Stashes toolbar vs table");
      assertReadableControls(stashes, true);
      QVERIFY(stashes->stashesTable()->height() >= 2 * stashes->stashesTable()->fontMetrics().height());
      if (is1080p) QVERIFY(stashes->stashesTable()->height() * 100 >= stashes->height() * 60);

      // 3. Graph tab (side-by-side horizontal splitter at docked wide resolutions)
      gitDock->openGraphTab();
      QApplication::processEvents();
      QCOMPARE(graphView->splitter()->orientation(), Qt::Horizontal);
      auto* insp = graphView->inspector();
      auto* diffBar = insp->findChild<QWidget*>(QStringLiteral("gitDiffControlsBar"));
      assertNoVerticalOverlap(graphView, graphView->headerBar(), graphView->tableView(), "Graph header vs table");
      assertNoVerticalOverlap(insp, insp->summaryBar(), insp->filesList(), "Inspector summary vs files");
      assertNoVerticalOverlap(insp, diffBar, insp->diffView(), "Inspector diffBar vs diffView");
      assertReadableControls(graphView);
      QVERIFY(graphView->tableView()->height() >= 3 * graphView->tableView()->fontMetrics().height());
      QVERIFY(insp->diffView()->height() >= 3 * insp->diffView()->fontMetrics().height());

      // 4. Reflog & 5. Bisect tabs
      gitDock->openReflogTab();
      QApplication::processEvents();
      auto* reflog = gitDock->reflogTab();
      assertNoVerticalOverlap(reflog, reflog->reflogHeaderBar(), reflog->reflogTable(), "Reflog bar vs table");
      assertNoVerticalOverlap(reflog, reflog->historyHeaderBar(), reflog->historyTable(), "History bar vs table");
      assertReadableControls(reflog);

      gitDock->openBisectTab();
      QApplication::processEvents();
      auto* bisect = gitDock->bisectTab();
      assertNoVerticalOverlap(bisect, bisect->bisectBar(), bisect->logView(), "Bisect bar vs logView");
      assertReadableControls(bisect);

      // 6. Branches tab (horizontal split: full-height Branches vs Tags/Remotes/Inspect switcher)
      gitDock->openBranchesTab();
      QApplication::processEvents();
      auto* branches = gitDock->branchesTab();
      assertNoVerticalOverlap(branches, branches->topBar(), branches->branchesBar(), "Branches topBar vs branchesBar");
      assertNoVerticalOverlap(branches, branches->branchesBar(), branches->branchesTable(), "Branches bar vs table");
      for (int secIdx = 0; secIdx < 3; ++secIdx) {
        branches->selectSecondaryPage(secIdx);
        QApplication::processEvents();
        assertReadableControls(branches, true);
      }
      QVERIFY(branches->branchesTable()->height() >= 2 * branches->branchesTable()->fontMetrics().height());
      if (is1080p) QVERIFY(branches->branchesTable()->height() * 100 >= branches->height() * 60);

      // 7. Worktrees & 8. Notes tabs
      gitDock->openWorktreesTab();
      QApplication::processEvents();
      auto* worktrees = gitDock->worktreesTab();
      assertNoVerticalOverlap(worktrees, worktrees->worktreesBar(), worktrees->worktreesTable(), "Worktrees bar vs table");
      for (int rIdx = 0; rIdx < 2; ++rIdx) {
        worktrees->selectRightPage(rIdx);
        QApplication::processEvents();
        assertReadableControls(worktrees, true);
      }
      QVERIFY(worktrees->worktreesTable()->height() >= 2 * worktrees->worktreesTable()->fontMetrics().height());
      if (is1080p) QVERIFY(worktrees->worktreesTable()->height() * 100 >= worktrees->height() * 60);

      gitDock->openNotesTab();
      QApplication::processEvents();
      auto* notes = gitDock->notesTab();
      assertNoVerticalOverlap(notes, notes->listBar(), notes->notesTable(), "Notes listBar vs table");
      assertNoVerticalOverlap(notes, notes->editorBar(), notes->noteEditor(), "Notes editorBar vs editor");
      assertReadableControls(notes, true);
      QVERIFY(notes->noteEditor()->height() >= 3 * notes->noteEditor()->fontMetrics().height());
      if (is1080p) QVERIFY(notes->noteEditor()->height() * 100 >= notes->height() * 60);

      qInfo().noquote() << QStringLiteral(
          "DOCKED_%1_METRICS: tabH=%2 stashes(tableH=%3) branches(tableH=%4) worktrees(tableH=%5) notes(listH=%6 editorH=%7)")
          .arg(is1080p ? QStringLiteral("1080P") : QStringLiteral("720P")).arg(notes->height())
          .arg(stashes->stashesTable()->height()).arg(branches->branchesTable()->height())
          .arg(worktrees->worktreesTable()->height()).arg(notes->notesTable()->height())
          .arg(notes->noteEditor()->height());
    }

    // Verify Bisect active chip appears in Graph only when bisect is active and jumps to Bisect tab.
    graphView->setBisectActive(true, QStringLiteral("Bisect active (~3 steps left)"));
    QVERIFY(!graphView->bisectActiveChip()->isHidden());
    gitDock->openGraphTab();
    QCOMPARE(tabs->currentIndex(), static_cast<int>(gridlock::ui::GitDockWidget::TabGraph));
    graphView->bisectActiveChip()->click();
    QCOMPARE(tabs->currentIndex(), static_cast<int>(gridlock::ui::GitDockWidget::TabBisect));
    graphView->setBisectActive(false);
    QVERIFY(graphView->bisectActiveChip()->isHidden());
  }
};

QTEST_MAIN(TestGitDiffAndConflicts)
#include "test_git_diff_and_conflicts.moc"
