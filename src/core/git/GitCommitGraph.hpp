/**
 * @file GitCommitGraph.hpp
 * @brief Commit graph data structures, decoration parser, deterministic lane-layout engine,
 *        and virtualized Qt6 QAbstractTableModel for GridLock's Git Commit Graph view.
 */

#pragma once

#include <QAbstractTableModel>
#include <QString>
#include <QStringList>
#include <QVector>

#include <utility>

namespace gridlock::core::git {

enum class GitRefBadgeKind { Head, LocalBranch, RemoteBranch, Tag };

/** @brief Parsed ref pill badge (HEAD, local branch, remote tracking branch, or tag). */
struct GitRefBadge {
  GitRefBadgeKind kind = GitRefBadgeKind::LocalBranch;
  QString label;
  QString fullRef;
  bool isHeadTarget = false;
};

/** @brief Single commit node parsed from `git log --topo-order --all --parents --decorate=full`. */
struct GitCommitNode {
  QString sha;
  QString shortSha;
  QStringList parentShas;
  QVector<GitRefBadge> decorations;
  bool isHead = false;
  QString subject;
  QString author;
  QString timestampIso;
  QString displayDate;
};

/** @brief Directed edge connecting a lane on one row to a lane on the adjacent row. */
struct GitGraphEdge {
  int fromLane = 0;
  int toLane = 0;
  int colorIndex = 0;
  bool isMerge = false;
};

/** @brief Per-row computed graph geometry for custom QPainter lane rendering. */
struct GitGraphRowLayout {
  int commitLane = 0;
  int commitColorIndex = 0;
  int maxLanes = 1;
  QVector<std::pair<int, int>> incomingLanes;  // (laneIndex, colorIndex)
  QVector<std::pair<int, int>> outgoingLanes;  // (laneIndex, colorIndex)
  QVector<GitGraphEdge> topEdges;              // converging lanes above -> commitLane
  QVector<GitGraphEdge> bottomEdges;           // commitLane -> parent lanes & pass-throughs
};

/**
 * @class GitCommitGraphLayout
 * @brief Pure, deterministic parser and multi-lane graph layout engine.
 */
class GitCommitGraphLayout {
 public:
  /** @brief Parses `--decorate=full` `%D` text into typed ref badges. */
  [[nodiscard]] static QVector<GitRefBadge> parseDecorations(const QString& rawDecorations,
                                                             bool* outIsHead = nullptr);

  /** @brief Parses bounded `%H%x1f%h%x1f%P%x1f%D%x1f%an%x1f%ai%x1f%s%x1e` git log output. */
  [[nodiscard]] static QVector<GitCommitNode> parseLogOutput(const QString& stdoutText);

  /** @brief Formats an ISO-8601 `%ai` timestamp into compact `YYYY-MM-DD HH:MM`. */
  [[nodiscard]] static QString formatCompactTimestamp(const QString& isoTimestamp);

  /** @brief Assigns lanes, color indices, and branch/merge edges deterministically for all rows. */
  [[nodiscard]] static QVector<GitGraphRowLayout> computeLayout(
      const QVector<GitCommitNode>& commits);
};

/**
 * @class GitCommitGraphModel
 * @brief Virtualized QAbstractTableModel exposing SHA, Graph, Message, Author, and Date columns.
 */
class GitCommitGraphModel final : public QAbstractTableModel {
  Q_OBJECT

 public:
  enum Column {
    ColSha = 0,
    ColGraph = 1,
    ColMessage = 2,
    ColAuthor = 3,
    ColDate = 4,
    ColumnCount = 5
  };

  explicit GitCommitGraphModel(QObject* parent = nullptr);
  ~GitCommitGraphModel() override = default;

  void clear();
  void setCommits(QVector<GitCommitNode> commits, bool hasMore);
  void appendCommits(const QVector<GitCommitNode>& extraCommits, bool hasMore);

  [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
  [[nodiscard]] int columnCount(const QModelIndex& parent = QModelIndex()) const override;
  [[nodiscard]] QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
  [[nodiscard]] QVariant headerData(int section,
                                    Qt::Orientation orientation,
                                    int role = Qt::DisplayRole) const override;

  [[nodiscard]] const GitCommitNode* commitAt(int row) const noexcept;
  [[nodiscard]] const GitGraphRowLayout* layoutAt(int row) const noexcept;
  [[nodiscard]] int maxLanes() const noexcept { return m_maxLanes; }
  [[nodiscard]] bool hasMore() const noexcept { return m_hasMore; }
  [[nodiscard]] int totalCommits() const noexcept { return static_cast<int>(m_commits.size()); }

 private:
  void recomputeAllLayouts();

  QVector<GitCommitNode> m_commits;
  QVector<GitGraphRowLayout> m_layouts;
  int m_maxLanes = 1;
  bool m_hasMore = false;
};

}  // namespace gridlock::core::git
