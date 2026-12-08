/**
 * @file ParallelStackTrie.hpp
 * @brief Thread-safe STAT-style prefix-trie parallel call-stack aggregator and dynamic rank sub-group resolver.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include <QHash>
#include <QMutex>
#include <QSet>
#include <QString>
#include <QVector>

#include "../../../RankState.hpp"
#include "../IBackendCoordinator.hpp"

namespace gridlock::core::hpc {

/** @brief Frame equivalence grouping policy for prefix-trie merging. */
enum class StackGroupingMode {
    FunctionAndLocation,  ///< Merge frames matching function symbol + source basename:line.
    FunctionOnly          ///< Merge frames matching function symbol only.
};

/** @brief Built-in and custom execution sub-group selectors for multi-rank MPI control. */
enum class RankSubGroupKind {
    AllRanks = -1,
    FocusedRank = 0,
    Root = -2,
    Workers = -3,
    Stopped = -4,
    Diverged = -5,
    Custom = -6
};

/** @brief Single node in a STAT-style merged parallel call-stack prefix trie. */
struct ParallelStackNode {
    QString key;
    QString function;
    QString file;
    int line = 0;
    uint64_t address = 0;
    QSet<int> ranks;
    int representativeRank = -1;
    int representativeFrameLevel = 0;
    std::vector<std::shared_ptr<ParallelStackNode>> children;

    /** @brief Returns the `[M/N]` rank membership ratio in `[0.0, 1.0]`. */
    double membershipRatio(int totalRanks) const {
        if (totalRanks <= 0) return 0.0;
        return static_cast<double>(ranks.size()) / static_cast<double>(totalRanks);
    }

    /** @brief Returns true when fewer than @p totalRanks ranks share this call-path node. */
    bool isDiverged(int totalRanks) const {
        return totalRanks > 1 && ranks.size() > 0 && ranks.size() < totalRanks;
    }

    /** @brief Formats `ranks` into compact sorted ranges (e.g. `"0, 2-5, 7"`). */
    QString formattedRankRanges() const;
};

/**
 * @brief Thread-safe prefix-trie aggregator merging MPI rank backtraces from entry (`main`) to leaf frames.
 */
class ParallelStackTrie {
public:
    ParallelStackTrie() = default;

    /** @brief Sets whether frames are grouped by function+location or function symbol only. */
    void setGroupingMode(StackGroupingMode mode);

    /** @brief Returns the active frame grouping mode. */
    StackGroupingMode groupingMode() const;

    /** @brief Inserts or replaces the unwound call stack for @p rank (empty stack removes @p rank). */
    void updateRankStack(int rank, const QVector<StackFrameEntry>& frames);

    /** @brief Removes @p rank from the trie (e.g. when a rank exits mid-session). */
    void removeRank(int rank);

    /** @brief Clears all stored per-rank stacks. */
    void clear();

    /** @brief Returns the number of active ranks currently represented in the aggregator. */
    int activeRankCount() const;

    /**
     * @brief Builds a fresh STAT-style prefix trie merging all active rank stacks from entry down to leaves.
     * @param outTotalRanks Optional output receiving the total number of merged ranks (`N`).
     * @return Synthetic root node whose children are the entry-point frames (e.g. `_start` / `main`).
     */
    std::shared_ptr<ParallelStackNode> buildMergedTree(int* outTotalRanks = nullptr) const;

    /** @brief Formats a set of rank IDs into compact sorted range notation (e.g. `"0, 2-5, 7"`). */
    static QString formatRankRanges(const QSet<int>& ranks);

    /** @brief Parses a user rank subset specification (e.g. `"0, 2-5, 7"`) clamped to `[0, totalRanks - 1]`. */
    static QSet<int> parseRankSubset(const QString& spec, int totalRanks);

private:
    mutable QMutex m_mutex;
    StackGroupingMode m_groupingMode = StackGroupingMode::FunctionAndLocation;
    QHash<int, QVector<StackFrameEntry>> m_rankStacks;
};

/** @brief Resolves dynamic MPI execution sub-groups into concrete zero-based rank ID sets. */
class RankSubGroupResolver {
public:
    /**
     * @brief Computes the target rank set for @p kind given cluster size, focused rank, and live rank states.
     */
    static QSet<int> resolveRanks(RankSubGroupKind kind,
                                  int totalRanks,
                                  int focusedRank,
                                  const std::unordered_map<int, gridlock::RankState>& states,
                                  const QString& customSpec = QString());

    /** @brief Returns a human-readable display label for @p kind. */
    static QString displayLabel(RankSubGroupKind kind, int focusedRank = 0, const QString& customSpec = QString());
};

}  // namespace gridlock::core::hpc
