/**
 * @file ParallelStackTrie.cpp
 * @brief Implementation of the thread-safe STAT-style prefix-trie aggregator and rank sub-group resolver.
 */

#include "ParallelStackTrie.hpp"

#include <algorithm>

#include <QFileInfo>
#include <QHash>
#include <QMutexLocker>
#include <QStringList>

namespace gridlock::core::hpc {

namespace {

bool isExitedState(const QString& state) {
    const QString up = state.trimmed().toUpper();
    return up.contains(QStringLiteral("EXIT")) || up.contains(QStringLiteral("TERMINAT"));
}

bool isStoppedState(const QString& state) {
    const QString up = state.trimmed().toUpper();
    return up.contains(QStringLiteral("STOP")) || up.contains(QStringLiteral("PAUS")) ||
           up.contains(QStringLiteral("BREAK")) || up.contains(QStringLiteral("SIGNAL"));
}

bool isDivergedOrDeadlockedState(const QString& state) {
    const QString up = state.trimmed().toUpper();
    return up.contains(QStringLiteral("DIVERG")) || up.contains(QStringLiteral("DEADLOCK")) ||
           up.contains(QStringLiteral("STALL"));
}

QString frameMergeKey(const StackFrameEntry& f, StackGroupingMode mode) {
    const QString fn = f.function.trimmed().isEmpty() ? QStringLiteral("??") : f.function.trimmed();
    if (mode == StackGroupingMode::FunctionOnly) {
        return fn;
    }
    const QString base = f.file.trimmed().isEmpty() ? QString() : QFileInfo(f.file).fileName();
    if (!base.isEmpty() && f.line > 0) {
        return QStringLiteral("%1|%2:%3").arg(fn, base).arg(f.line);
    }
    if (!base.isEmpty()) {
        return QStringLiteral("%1|%2").arg(fn, base);
    }
    return fn;
}

void sortTreeRecursive(const std::shared_ptr<ParallelStackNode>& node) {
    if (!node) return;
    std::sort(node->children.begin(), node->children.end(),
              [](const std::shared_ptr<ParallelStackNode>& a, const std::shared_ptr<ParallelStackNode>& b) {
                  if (a->ranks.size() != b->ranks.size()) return a->ranks.size() > b->ranks.size();
                  if (a->function != b->function) return a->function < b->function;
                  if (a->file != b->file) return a->file < b->file;
                  return a->line < b->line;
              });
    for (const auto& ch : node->children) {
        sortTreeRecursive(ch);
    }
}

}  // namespace

QString ParallelStackNode::formattedRankRanges() const {
    return ParallelStackTrie::formatRankRanges(ranks);
}

void ParallelStackTrie::setGroupingMode(StackGroupingMode mode) {
    QMutexLocker locker(&m_mutex);
    m_groupingMode = mode;
}

StackGroupingMode ParallelStackTrie::groupingMode() const {
    QMutexLocker locker(&m_mutex);
    return m_groupingMode;
}

void ParallelStackTrie::updateRankStack(int rank, const QVector<StackFrameEntry>& frames) {
    if (rank < 0) return;
    QMutexLocker locker(&m_mutex);
    if (frames.isEmpty()) {
        m_rankStacks.remove(rank);
    } else {
        m_rankStacks.insert(rank, frames);
    }
}

void ParallelStackTrie::removeRank(int rank) {
    QMutexLocker locker(&m_mutex);
    m_rankStacks.remove(rank);
}

void ParallelStackTrie::clear() {
    QMutexLocker locker(&m_mutex);
    m_rankStacks.clear();
}

int ParallelStackTrie::activeRankCount() const {
    QMutexLocker locker(&m_mutex);
    return m_rankStacks.size();
}

std::shared_ptr<ParallelStackNode> ParallelStackTrie::buildMergedTree(int* outTotalRanks) const {
    QMap<int, QVector<StackFrameEntry>> snapshot;
    StackGroupingMode mode = StackGroupingMode::FunctionAndLocation;
    {
        QMutexLocker locker(&m_mutex);
        snapshot = m_rankStacks;
        mode = m_groupingMode;
    }

    auto root = std::make_shared<ParallelStackNode>();
    root->key = QStringLiteral("<root>");
    root->function = QStringLiteral("<root>");

    int totalRanks = 0;
    for (auto it = snapshot.constBegin(); it != snapshot.constEnd(); ++it) {
        const int rank = it.key();
        const QVector<StackFrameEntry>& frames = it.value();
        if (frames.isEmpty()) continue;

        ++totalRanks;
        root->ranks.insert(rank);
        if (root->representativeRank < 0 || rank < root->representativeRank) {
            root->representativeRank = rank;
        }

        // Walk outermost entry frame (e.g. _start/main) down to innermost leaf frame (index 0).
        std::shared_ptr<ParallelStackNode> cursor = root;
        for (int idx = frames.size() - 1; idx >= 0; --idx) {
            const StackFrameEntry& f = frames.at(idx);
            const QString key = frameMergeKey(f, mode);

            std::shared_ptr<ParallelStackNode> child;
            for (const auto& existing : cursor->children) {
                if (existing->key == key) {
                    child = existing;
                    break;
                }
            }
            if (!child) {
                child = std::make_shared<ParallelStackNode>();
                child->key = key;
                child->function = f.function.trimmed().isEmpty() ? QStringLiteral("??") : f.function.trimmed();
                child->file = f.file;
                child->line = f.line;
                child->address = f.address;
                child->representativeRank = rank;
                child->representativeFrameLevel = f.level;
                cursor->children.push_back(child);
            } else if (rank < child->representativeRank) {
                child->representativeRank = rank;
                child->representativeFrameLevel = f.level;
                if (child->file.isEmpty() && !f.file.isEmpty()) child->file = f.file;
                if (child->line <= 0 && f.line > 0) child->line = f.line;
                if (child->address == 0 && f.address != 0) child->address = f.address;
            }
            child->ranks.insert(rank);
            cursor = child;
        }
    }

    sortTreeRecursive(root);
    if (outTotalRanks) *outTotalRanks = totalRanks;
    return root;
}

QString ParallelStackTrie::formatRankRanges(const QSet<int>& ranks) {
    if (ranks.isEmpty()) return QString();
    std::vector<int> sorted(ranks.begin(), ranks.end());
    std::sort(sorted.begin(), sorted.end());

    QStringList parts;
    int rangeStart = sorted.front();
    int rangePrev = sorted.front();
    for (size_t i = 1; i < sorted.size(); ++i) {
        const int r = sorted[i];
        if (r == rangePrev + 1) {
            rangePrev = r;
        } else {
            parts << (rangeStart == rangePrev
                          ? QString::number(rangeStart)
                          : QStringLiteral("%1-%2").arg(rangeStart).arg(rangePrev));
            rangeStart = rangePrev = r;
        }
    }
    parts << (rangeStart == rangePrev
                  ? QString::number(rangeStart)
                  : QStringLiteral("%1-%2").arg(rangeStart).arg(rangePrev));
    return parts.join(QStringLiteral(", "));
}

QSet<int> ParallelStackTrie::parseRankSubset(const QString& spec, int totalRanks) {
    QSet<int> out;
    if (totalRanks <= 0) return out;
    const QStringList tokens = spec.split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString& rawTok : tokens) {
        const QString tok = rawTok.trimmed();
        if (tok.isEmpty()) continue;
        const int dashIdx = tok.indexOf(QLatin1Char('-'));
        if (dashIdx > 0) {
            bool okA = false;
            bool okB = false;
            const int a = tok.left(dashIdx).trimmed().toInt(&okA);
            const int b = tok.mid(dashIdx + 1).trimmed().toInt(&okB);
            if (!okA || !okB) continue;
            const int lo = std::max(0, std::min(a, b));
            const int hi = std::min(totalRanks - 1, std::max(a, b));
            for (int r = lo; r <= hi; ++r) out.insert(r);
        } else {
            bool ok = false;
            const int r = tok.toInt(&ok);
            if (ok && r >= 0 && r < totalRanks) out.insert(r);
        }
    }
    return out;
}

QSet<int> RankSubGroupResolver::resolveRanks(RankSubGroupKind kind,
                                             int totalRanks,
                                             int focusedRank,
                                             const std::unordered_map<int, gridlock::RankState>& states,
                                             const QString& customSpec) {
    QSet<int> result;
    if (totalRanks <= 0) return result;

    auto isActiveRank = [&](int r) {
        const auto it = states.find(r);
        if (it == states.end()) return true;
        return !isExitedState(it->second.currentState);
    };

    switch (kind) {
        case RankSubGroupKind::AllRanks:
            for (int r = 0; r < totalRanks; ++r) {
                if (isActiveRank(r)) result.insert(r);
            }
            return result;

        case RankSubGroupKind::FocusedRank:
            if (focusedRank >= 0 && focusedRank < totalRanks && isActiveRank(focusedRank)) {
                result.insert(focusedRank);
            }
            return result;

        case RankSubGroupKind::Root:
            if (isActiveRank(0)) result.insert(0);
            return result;

        case RankSubGroupKind::Workers:
            for (int r = 1; r < totalRanks; ++r) {
                if (isActiveRank(r)) result.insert(r);
            }
            return result;

        case RankSubGroupKind::Stopped:
            for (int r = 0; r < totalRanks; ++r) {
                const auto it = states.find(r);
                if (it != states.end() && isStoppedState(it->second.currentState)) {
                    result.insert(r);
                }
            }
            return result;

        case RankSubGroupKind::Diverged: {
            // Include explicitly diverged/deadlocked ranks, plus any active rank whose PC or location differs from majority.
            auto locationKey = [](const gridlock::RankState& st) -> QString {
                const QString pc = st.registers.value(16).trimmed();
                if (!pc.isEmpty() && pc != QLatin1String("-")) return pc;
                if (!st.currentFunction.trimmed().isEmpty()) {
                    return QStringLiteral("%1:%2").arg(st.currentFunction.trimmed()).arg(st.currentLine);
                }
                return QString();
            };
            QHash<QString, int> pcHistogram;
            for (int r = 0; r < totalRanks; ++r) {
                const auto it = states.find(r);
                if (it == states.end() || isExitedState(it->second.currentState)) continue;
                if (isDivergedOrDeadlockedState(it->second.currentState)) {
                    result.insert(r);
                }
                const QString key = locationKey(it->second);
                if (!key.isEmpty()) pcHistogram[key] += 1;
            }
            QString majorityKey;
            int majorityCount = 0;
            for (auto it = pcHistogram.constBegin(); it != pcHistogram.constEnd(); ++it) {
                if (it.value() > majorityCount) {
                    majorityCount = it.value();
                    majorityKey = it.key();
                }
            }
            if (!majorityKey.isEmpty() && pcHistogram.size() > 1) {
                for (int r = 0; r < totalRanks; ++r) {
                    const auto it = states.find(r);
                    if (it == states.end() || isExitedState(it->second.currentState)) continue;
                    const QString key = locationKey(it->second);
                    if (!key.isEmpty() && key != majorityKey) result.insert(r);
                }
            }
            return result;
        }

        case RankSubGroupKind::Custom: {
            const QSet<int> parsed = ParallelStackTrie::parseRankSubset(customSpec, totalRanks);
            for (int r : parsed) {
                if (isActiveRank(r)) result.insert(r);
            }
            return result;
        }
    }
    return result;
}

QString RankSubGroupResolver::displayLabel(RankSubGroupKind kind, int focusedRank, const QString& customSpec) {
    switch (kind) {
        case RankSubGroupKind::AllRanks: return QStringLiteral("All Ranks");
        case RankSubGroupKind::FocusedRank: return QStringLiteral("Rank %1").arg(std::max(0, focusedRank));
        case RankSubGroupKind::Root: return QStringLiteral("Root (Rank 0)");
        case RankSubGroupKind::Workers: return QStringLiteral("Workers (1..N-1)");
        case RankSubGroupKind::Stopped: return QStringLiteral("Stopped");
        case RankSubGroupKind::Diverged: return QStringLiteral("Diverged");
        case RankSubGroupKind::Custom:
            return customSpec.trimmed().isEmpty()
                       ? QStringLiteral("Custom Subset...")
                       : QStringLiteral("Custom (%1)").arg(customSpec.trimmed());
    }
    return QStringLiteral("All Ranks");
}

}  // namespace gridlock::core::hpc
