/**
 * @file test_git_commit_graph.cpp
 * @brief Headless unit tests for GitCommitGraphLayout and GitCommitGraphModel:
 *        linear single-lane layout, branch + merge multi-lane colors/edges,
 *        decoration badge parsing, and bounded model pagination.
 */

#include "../../src/core/git/GitCommitGraph.hpp"

#include <QtTest/QtTest>

using gridlock::core::git::GitCommitGraphLayout;
using gridlock::core::git::GitCommitGraphModel;
using gridlock::core::git::GitCommitNode;
using gridlock::core::git::GitRefBadgeKind;

class TestGitCommitGraph final : public QObject {
  Q_OBJECT

 private slots:
  void testLinearHistoryStaysInSingleLaneWithMatchingColor() {
    const QString logSample = QStringLiteral(
        "cccccccccccccccccccccccccccccccccccccccc\x1f"
        "ccccccc\x1f"
        "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\x1f"
        "HEAD -> refs/heads/main\x1f"
        "Ada\x1f"
        "2026-12-20 04:12:00 -0600\x1f"
        "Third commit\x1e"
        "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\x1f"
        "bbbbbbb\x1f"
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\x1f"
        "\x1f"
        "Ada\x1f"
        "2026-12-19 10:00:00 -0600\x1f"
        "Second commit\x1e"
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\x1f"
        "aaaaaaa\x1f"
        "\x1f"
        "\x1f"
        "Ada\x1f"
        "2026-12-18 09:00:00 -0600\x1f"
        "Root commit\x1e");

    const auto commits = GitCommitGraphLayout::parseLogOutput(logSample);
    QCOMPARE(commits.size(), 3);
    QVERIFY(commits[0].isHead);
    QCOMPARE(commits[0].displayDate, QStringLiteral("2026-12-20 04:12"));

    const auto layout = GitCommitGraphLayout::computeLayout(commits);
    QCOMPARE(layout.size(), 3);
    for (int i = 0; i < layout.size(); ++i) {
      QCOMPARE(layout[i].commitLane, 0);
      QCOMPARE(layout[i].commitColorIndex, 0);
      QCOMPARE(layout[i].maxLanes, 1);
      for (const auto& edge : layout[i].bottomEdges) {
        QCOMPARE(edge.fromLane, 0);
        QCOMPARE(edge.toLane, 0);
        QCOMPARE(edge.colorIndex, 0);
      }
    }
  }

  void testBranchAndMergeProducesDistinctColorsAndValidEdges() {
    // Merge M (parents: B, F) -> F (parent: A) -> B (parent: A) -> A (root)
    const QString logSample = QStringLiteral(
        "mmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmm\x1f"
        "mmmmmmm\x1f"
        "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb ffffffffffffffffffffffffffffffffffffffff\x1f"
        "HEAD -> refs/heads/main\x1f"
        "Grace\x1f"
        "2026-12-20 05:00:00 -0600\x1f"
        "Merge feat\x1e"
        "ffffffffffffffffffffffffffffffffffffffff\x1f"
        "fffffff\x1f"
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\x1f"
        "refs/heads/feat\x1f"
        "Grace\x1f"
        "2026-12-20 04:30:00 -0600\x1f"
        "Feature work\x1e"
        "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\x1f"
        "bbbbbbb\x1f"
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\x1f"
        "\x1f"
        "Grace\x1f"
        "2026-12-20 04:00:00 -0600\x1f"
        "Main work\x1e"
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\x1f"
        "aaaaaaa\x1f"
        "\x1f"
        "tag: refs/tags/v0.1.0\x1f"
        "Grace\x1f"
        "2026-12-20 03:00:00 -0600\x1f"
        "Root\x1e");

    const auto commits = GitCommitGraphLayout::parseLogOutput(logSample);
    QCOMPARE(commits.size(), 4);
    const auto layout = GitCommitGraphLayout::computeLayout(commits);
    QCOMPARE(layout.size(), 4);

    // Must allocate at least 2 lanes and distinct colors for main vs feature branch.
    QVERIFY(layout[0].maxLanes >= 2);
    QCOMPARE(layout[0].commitLane, 0);
    QCOMPARE(layout[1].commitLane, 1);
    QVERIFY(layout[0].commitColorIndex != layout[1].commitColorIndex);

    // Merge commit must have at least one merge edge connecting lane 0 -> lane 1.
    bool sawMergeEdge = false;
    for (const auto& edge : layout[0].bottomEdges) {
      if (edge.isMerge && edge.fromLane == 0 && edge.toLane == 1) sawMergeEdge = true;
    }
    QVERIFY(sawMergeEdge);

    // Every single lane/edge index must stay strictly in bounds [0, maxLanes).
    for (const auto& row : layout) {
      QVERIFY(row.commitLane >= 0 && row.commitLane < row.maxLanes);
      for (const auto& [lane, _] : row.incomingLanes) {
        QVERIFY(lane >= 0 && lane < row.maxLanes);
      }
      for (const auto& [lane, _] : row.outgoingLanes) {
        QVERIFY(lane >= 0 && lane < row.maxLanes);
      }
      for (const auto& edge : row.topEdges) {
        QVERIFY(edge.fromLane >= 0 && edge.fromLane < row.maxLanes);
        QVERIFY(edge.toLane >= 0 && edge.toLane < row.maxLanes);
      }
      for (const auto& edge : row.bottomEdges) {
        QVERIFY(edge.fromLane >= 0 && edge.fromLane < row.maxLanes);
        QVERIFY(edge.toLane >= 0 && edge.toLane < row.maxLanes);
      }
    }
  }

  void testDecorationParserSeparatesBranchesRemotesTagsAndHead() {
    bool isHead = false;
    const auto badges = GitCommitGraphLayout::parseDecorations(
        QStringLiteral("HEAD -> refs/heads/main, refs/remotes/origin/main, refs/remotes/origin/HEAD, "
                       "tag: refs/tags/v0.18.0, refs/heads/dev"),
        &isHead);
    QVERIFY(isHead);
    QCOMPARE(badges.size(), 4);

    QCOMPARE(badges[0].kind, GitRefBadgeKind::LocalBranch);
    QCOMPARE(badges[0].label, QStringLiteral("main"));
    QVERIFY(badges[0].isHeadTarget);

    QCOMPARE(badges[1].kind, GitRefBadgeKind::RemoteBranch);
    QCOMPARE(badges[1].label, QStringLiteral("origin/main"));

    QCOMPARE(badges[2].kind, GitRefBadgeKind::Tag);
    QCOMPARE(badges[2].label, QStringLiteral("v0.18.0"));

    QCOMPARE(badges[3].kind, GitRefBadgeKind::LocalBranch);
    QCOMPARE(badges[3].label, QStringLiteral("dev"));
    QVERIFY(!badges[3].isHeadTarget);

    bool detachedHead = false;
    const auto detachedBadges =
        GitCommitGraphLayout::parseDecorations(QStringLiteral("HEAD, tag: refs/tags/rc1"), &detachedHead);
    QVERIFY(detachedHead);
    QCOMPARE(detachedBadges.size(), 2);
    QCOMPARE(detachedBadges[0].kind, GitRefBadgeKind::Head);
    QCOMPARE(detachedBadges[1].kind, GitRefBadgeKind::Tag);
  }

  void testModelPaginationAndDeduplication() {
    GitCommitGraphModel model;
    GitCommitNode c1;
    c1.sha = QStringLiteral("1111111111111111111111111111111111111111");
    c1.shortSha = QStringLiteral("1111111");
    c1.subject = QStringLiteral("First");
    c1.author = QStringLiteral("Alice");
    c1.displayDate = QStringLiteral("2026-12-20 01:00");

    GitCommitNode c2 = c1;
    c2.sha = QStringLiteral("2222222222222222222222222222222222222222");
    c2.shortSha = QStringLiteral("2222222");
    c2.subject = QStringLiteral("Second");
    c2.parentShas = {c1.sha};

    model.setCommits({c2}, true);
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(model.columnCount(), GitCommitGraphModel::ColumnCount);
    QVERIFY(model.hasMore());
    QCOMPARE(model.data(model.index(0, GitCommitGraphModel::ColSha)).toString(),
             QStringLiteral("2222222"));

    model.appendCommits({c2, c1}, false);
    QCOMPARE(model.rowCount(), 2);
    QVERIFY(!model.hasMore());
  }
};

QTEST_GUILESS_MAIN(TestGitCommitGraph)
#include "test_git_commit_graph.moc"
