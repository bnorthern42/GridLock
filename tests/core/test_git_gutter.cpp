/**
 * @file test_git_gutter.cpp
 * @brief Focused behavioral tests for GitGutterWorker: unified diff hunk parsing, atomic hunk revert,
 *        `git blame --porcelain` parsing, and non-overlapping gutter lane geometry.
 */

#include <QtTest/QtTest>

#include "core/editor/BufferEngine.hpp"
#include "core/git/GitGutterWorker.hpp"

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
};

QTEST_MAIN(TestGitGutter)
#include "test_git_gutter.moc"
