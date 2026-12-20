/**
 * @file GitCommitGraph.cpp
 * @brief Implementation of GitCommitGraphLayout parser, lane-assignment engine, and QAbstractTableModel.
 */

#include "GitCommitGraph.hpp"

#include <QSet>

#include <algorithm>

namespace gridlock::core::git {

namespace {

constexpr QChar kFieldSep = QChar(0x1f);
constexpr QChar kRecordSep = QChar(0x1e);

struct ActiveLane {
  QString expectedSha;
  int colorIndex = 0;

  [[nodiscard]] bool isFree() const noexcept { return expectedSha.isEmpty(); }
};

int findLaneForSha(const QVector<ActiveLane>& lanes, const QString& sha, int skipLane = -1) {
  for (int i = 0; i < lanes.size(); ++i) {
    if (i == skipLane) continue;
    if (!lanes[i].isFree() && lanes[i].expectedSha == sha) return i;
  }
  return -1;
}

int allocateLane(QVector<ActiveLane>& lanes, const QString& sha, int colorIndex) {
  for (int i = 0; i < lanes.size(); ++i) {
    if (lanes[i].isFree()) {
      lanes[i].expectedSha = sha;
      lanes[i].colorIndex = colorIndex;
      return i;
    }
  }
  lanes.push_back(ActiveLane{sha, colorIndex});
  return static_cast<int>(lanes.size()) - 1;
}

void trimTrailingFreeLanes(QVector<ActiveLane>& lanes) {
  while (!lanes.isEmpty() && lanes.last().isFree()) {
    lanes.removeLast();
  }
}

}  // namespace

QString GitCommitGraphLayout::formatCompactTimestamp(const QString& isoTimestamp) {
  const QString clean = isoTimestamp.trimmed();
  // Typical `%ai` format: "2026-12-20 04:12:22 -0600" -> "2026-12-20 04:12"
  if (clean.size() >= 16 && clean.at(4) == QLatin1Char('-') && clean.at(7) == QLatin1Char('-')) {
    QString out = clean.left(16);
    out.replace(QLatin1Char('T'), QLatin1Char(' '));
    return out;
  }
  return clean;
}

QVector<GitRefBadge> GitCommitGraphLayout::parseDecorations(const QString& rawDecorations,
                                                            bool* outIsHead) {
  if (outIsHead) *outIsHead = false;
  QVector<GitRefBadge> badges;
  const QString clean = rawDecorations.trimmed();
  if (clean.isEmpty()) return badges;

  const QStringList parts = clean.split(QLatin1Char(','), Qt::SkipEmptyParts);
  for (const QString& rawPart : parts) {
    QString token = rawPart.trimmed();
    if (token.isEmpty()) continue;

    if (token == QLatin1String("HEAD")) {
      if (outIsHead) *outIsHead = true;
      badges.push_back(GitRefBadge{GitRefBadgeKind::Head, QStringLiteral("HEAD"),
                                   QStringLiteral("HEAD"), true});
      continue;
    }

    bool isHeadTarget = false;
    const QString headArrow = QStringLiteral("HEAD -> ");
    if (token.startsWith(headArrow)) {
      if (outIsHead) *outIsHead = true;
      isHeadTarget = true;
      token = token.mid(headArrow.size()).trimmed();
    }

    const QString tagPrefix = QStringLiteral("tag: ");
    if (token.startsWith(tagPrefix)) {
      const QString fullRef = token.mid(tagPrefix.size()).trimmed();
      QString label = fullRef;
      if (label.startsWith(QStringLiteral("refs/tags/"))) {
        label = label.mid(10);
      }
      if (!label.isEmpty()) {
        badges.push_back(GitRefBadge{GitRefBadgeKind::Tag, label, fullRef, false});
      }
      continue;
    }

    if (token.startsWith(QStringLiteral("refs/heads/"))) {
      const QString label = token.mid(11);
      if (!label.isEmpty()) {
        badges.push_back(GitRefBadge{GitRefBadgeKind::LocalBranch, label, token, isHeadTarget});
      }
      continue;
    }

    if (token.startsWith(QStringLiteral("refs/remotes/"))) {
      const QString label = token.mid(13);
      if (!label.isEmpty() && !label.endsWith(QStringLiteral("/HEAD"))) {
        badges.push_back(GitRefBadge{GitRefBadgeKind::RemoteBranch, label, token, false});
      }
      continue;
    }

    if (token.startsWith(QStringLiteral("refs/tags/"))) {
      const QString label = token.mid(10);
      if (!label.isEmpty()) {
        badges.push_back(GitRefBadge{GitRefBadgeKind::Tag, label, token, false});
      }
      continue;
    }

    // Fallback for short decorate output or symbolic refs.
    if (token.contains(QLatin1Char('/')) && !isHeadTarget &&
        !token.startsWith(QStringLiteral("refs/"))) {
      badges.push_back(GitRefBadge{GitRefBadgeKind::RemoteBranch, token, token, false});
    } else if (!token.startsWith(QStringLiteral("refs/"))) {
      badges.push_back(GitRefBadge{GitRefBadgeKind::LocalBranch, token, token, isHeadTarget});
    }
  }
  return badges;
}

QVector<GitCommitNode> GitCommitGraphLayout::parseLogOutput(const QString& stdoutText) {
  QVector<GitCommitNode> commits;
  const QStringList records = stdoutText.split(kRecordSep, Qt::SkipEmptyParts);
  commits.reserve(records.size());
  for (const QString& rawRec : records) {
    const QString rec = rawRec.trimmed();
    if (rec.isEmpty()) continue;
    const QStringList fields = rec.split(kFieldSep);
    if (fields.size() < 7) continue;

    GitCommitNode node;
    node.sha = fields[0].trimmed();
    node.shortSha = fields[1].trimmed();
    const QString parentsRaw = fields[2].trimmed();
    if (!parentsRaw.isEmpty()) {
      node.parentShas = parentsRaw.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    }
    node.decorations = parseDecorations(fields[3], &node.isHead);
    node.author = fields[4].trimmed();
    node.timestampIso = fields[5].trimmed();
    node.displayDate = formatCompactTimestamp(node.timestampIso);
    node.subject = fields[6].trimmed();
    if (!node.sha.isEmpty()) commits.push_back(std::move(node));
  }
  return commits;
}

QVector<GitGraphRowLayout> GitCommitGraphLayout::computeLayout(
    const QVector<GitCommitNode>& commits) {
  QVector<GitGraphRowLayout> layouts;
  layouts.reserve(commits.size());

  QVector<ActiveLane> activeLanes;
  int nextColorIndex = 0;
  int globalMaxLanes = 1;

  for (const GitCommitNode& commit : commits) {
    GitGraphRowLayout row;
    QVector<int> matchingLanes;
    for (int i = 0; i < activeLanes.size(); ++i) {
      if (!activeLanes[i].isFree()) {
        row.incomingLanes.push_back({i, activeLanes[i].colorIndex});
        if (activeLanes[i].expectedSha == commit.sha) {
          matchingLanes.push_back(i);
        }
      }
    }

    int commitLane = -1;
    int commitColor = 0;
    if (!matchingLanes.isEmpty()) {
      commitLane = matchingLanes.first();
      commitColor = activeLanes[commitLane].colorIndex;
      // Converge any duplicate lanes targeting this commit into commitLane.
      for (int k = 1; k < matchingLanes.size(); ++k) {
        const int extra = matchingLanes[k];
        row.topEdges.push_back(GitGraphEdge{extra, commitLane, activeLanes[extra].colorIndex, true});
        activeLanes[extra].expectedSha.clear();
      }
    } else {
      commitColor = nextColorIndex++;
      commitLane = allocateLane(activeLanes, commit.sha, commitColor);
    }

    row.commitLane = commitLane;
    row.commitColorIndex = commitColor;

    // Track pass-through lanes that existed before this commit and were not consumed by it.
    QSet<int> passThroughLanes;
    for (int i = 0; i < activeLanes.size(); ++i) {
      if (i != commitLane && !activeLanes[i].isFree()) {
        passThroughLanes.insert(i);
      }
    }

    // Wire commitLane to its parent commits.
    if (commit.parentShas.isEmpty()) {
      activeLanes[commitLane].expectedSha.clear();
    } else {
      const QString& firstParent = commit.parentShas.first();
      const int existingFirst = findLaneForSha(activeLanes, firstParent, commitLane);
      if (existingFirst >= 0) {
        row.bottomEdges.push_back(GitGraphEdge{commitLane, existingFirst, commitColor, false});
        activeLanes[commitLane].expectedSha.clear();
      } else {
        activeLanes[commitLane].expectedSha = firstParent;
        activeLanes[commitLane].colorIndex = commitColor;
        row.bottomEdges.push_back(GitGraphEdge{commitLane, commitLane, commitColor, false});
      }

      for (int p = 1; p < commit.parentShas.size(); ++p) {
        const QString& parentSha = commit.parentShas.at(p);
        const int existingLane = findLaneForSha(activeLanes, parentSha, -1);
        if (existingLane >= 0) {
          row.bottomEdges.push_back(
              GitGraphEdge{commitLane, existingLane, activeLanes[existingLane].colorIndex, true});
        } else {
          const int branchColor = nextColorIndex++;
          const int branchLane = allocateLane(activeLanes, parentSha, branchColor);
          row.bottomEdges.push_back(GitGraphEdge{commitLane, branchLane, branchColor, true});
        }
      }
    }

    for (const int lane : passThroughLanes) {
      if (lane >= 0 && lane < activeLanes.size() && !activeLanes[lane].isFree()) {
        row.bottomEdges.push_back(GitGraphEdge{lane, lane, activeLanes[lane].colorIndex, false});
      }
    }

    trimTrailingFreeLanes(activeLanes);
    int rowMaxLane = commitLane + 1;
    for (const auto& [lane, _] : row.incomingLanes) rowMaxLane = (std::max)(rowMaxLane, lane + 1);
    for (const auto& edge : row.topEdges) {
      rowMaxLane = (std::max)(rowMaxLane, (std::max)(edge.fromLane, edge.toLane) + 1);
    }
    for (const auto& edge : row.bottomEdges) {
      rowMaxLane = (std::max)(rowMaxLane, (std::max)(edge.fromLane, edge.toLane) + 1);
    }
    for (int i = 0; i < activeLanes.size(); ++i) {
      if (!activeLanes[i].isFree()) {
        row.outgoingLanes.push_back({i, activeLanes[i].colorIndex});
        rowMaxLane = (std::max)(rowMaxLane, i + 1);
      }
    }
    row.maxLanes = rowMaxLane;
    globalMaxLanes = (std::max)(globalMaxLanes, rowMaxLane);
    layouts.push_back(std::move(row));
  }

  for (auto& row : layouts) {
    row.maxLanes = globalMaxLanes;
  }
  return layouts;
}

GitCommitGraphModel::GitCommitGraphModel(QObject* parent) : QAbstractTableModel(parent) {}

void GitCommitGraphModel::clear() {
  beginResetModel();
  m_commits.clear();
  m_layouts.clear();
  m_maxLanes = 1;
  m_hasMore = false;
  endResetModel();
}

void GitCommitGraphModel::setCommits(QVector<GitCommitNode> commits, bool hasMore) {
  beginResetModel();
  m_commits = std::move(commits);
  m_hasMore = hasMore;
  recomputeAllLayouts();
  endResetModel();
}

void GitCommitGraphModel::appendCommits(const QVector<GitCommitNode>& extraCommits, bool hasMore) {
  if (extraCommits.isEmpty()) {
    m_hasMore = hasMore;
    return;
  }
  beginResetModel();
  QSet<QString> seen;
  seen.reserve(m_commits.size());
  for (const auto& c : m_commits) seen.insert(c.sha);
  for (const auto& c : extraCommits) {
    if (!seen.contains(c.sha)) {
      seen.insert(c.sha);
      m_commits.push_back(c);
    }
  }
  m_hasMore = hasMore;
  recomputeAllLayouts();
  endResetModel();
}

void GitCommitGraphModel::recomputeAllLayouts() {
  m_layouts = GitCommitGraphLayout::computeLayout(m_commits);
  m_maxLanes = m_layouts.isEmpty() ? 1 : m_layouts.first().maxLanes;
}

int GitCommitGraphModel::rowCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : static_cast<int>(m_commits.size());
}

int GitCommitGraphModel::columnCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : ColumnCount;
}

QVariant GitCommitGraphModel::data(const QModelIndex& index, int role) const {
  if (!index.isValid() || index.row() < 0 || index.row() >= m_commits.size()) return {};
  const GitCommitNode& c = m_commits.at(index.row());
  if (role == Qt::DisplayRole) {
    switch (index.column()) {
      case ColSha:
        return c.shortSha;
      case ColGraph:
        return QString();
      case ColMessage:
        return c.subject;
      case ColAuthor:
        return c.author;
      case ColDate:
        return c.displayDate;
      default:
        return {};
    }
  }
  if (role == Qt::ToolTipRole) {
    return QStringLiteral("%1\n%2\n%3 (%4)").arg(c.sha, c.subject, c.author, c.displayDate);
  }
  return {};
}

QVariant GitCommitGraphModel::headerData(int section,
                                         Qt::Orientation orientation,
                                         int role) const {
  if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
  switch (section) {
    case ColSha:
      return tr("SHA");
    case ColGraph:
      return tr("Graph");
    case ColMessage:
      return tr("Message");
    case ColAuthor:
      return tr("Author");
    case ColDate:
      return tr("Date");
    default:
      return {};
  }
}

const GitCommitNode* GitCommitGraphModel::commitAt(int row) const noexcept {
  if (row < 0 || row >= m_commits.size()) return nullptr;
  return &m_commits[row];
}

const GitGraphRowLayout* GitCommitGraphModel::layoutAt(int row) const noexcept {
  if (row < 0 || row >= m_layouts.size()) return nullptr;
  return &m_layouts[row];
}

}  // namespace gridlock::core::git
