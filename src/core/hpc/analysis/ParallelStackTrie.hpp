/// @file ParallelStackTrie.hpp
/// @brief Thread-safe STAT-style prefix-trie parallel call-stack aggregator and dynamic MPI rank sub-group resolver.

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

/// @brief Controls frame-equivalence merging granularity in `ParallelStackTrie`.
enum class StackGroupingMode {
    /// @brief Merge frames matching both function symbol and `basename:line`.
    FunctionAndLocation,
    /// @brief Merge frames matching function symbol only, collapsing line divergence.
    FunctionOnly
};

/// @brief Built-in and custom execution sub-group selectors for multi-rank MPI step and continue operations.
enum class RankSubGroupKind {
    /// @brief Target every configured MPI rank.
    AllRanks = -1,
    /// @brief Target only the currently focused rank.
    FocusedRank = 0,
    /// @brief Target rank 0 only.
    Root = -2,
    /// @brief Target worker ranks (`1..N-1`).
    Workers = -3,
    /// @brief Target all currently stopped ranks.
    Stopped = -4,
    /// @brief Target ranks whose call path diverged from the majority.
    Diverged = -5,
    /// @brief Target an explicit user-supplied rank range expression.
    Custom = -6
};

/// @brief Single node in a STAT-style merged parallel call-stack prefix trie.
struct ParallelStackNode {
    /// @brief Canonical equivalence key determined by `StackGroupingMode`.
    QString key;
    /// @brief Representative function symbol name.
    QString function;
    /// @brief Representative source file path (empty when sourceless).
    QString file;
    /// @brief 1-based representative source line number.
    int line = 0;
    /// @brief Representative instruction address.
    uint64_t address = 0;
    /// @brief Set of MPI rank IDs whose call stacks traverse this prefix node.
    QSet<int> ranks;
    /// @brief Lowest-ID representative rank used when clicking the node to jump focus.
    int representativeRank = -1;
    /// @brief Stack frame depth on `representativeRank` corresponding to this node.
    int representativeFrameLevel = 0;
    /// @brief Callee prefix nodes reachable from this frame.
    std::vector<std::shared_ptr<ParallelStackNode>> children;

    /// @brief Returns the `[M/N]` rank membership ratio in `[0.0, 1.0]`.
    double membershipRatio(int totalRanks) const {
        if (totalRanks <= 0) return 0.0;
        return static_cast<double>(ranks.size()) / static_cast<double>(totalRanks);
    }

    /// @brief Returns true when a strict non-empty subset of `totalRanks` shares this call-path node, indicating control-flow divergence across ranks.
    bool isDiverged(int totalRanks) const {
        return totalRanks > 1 && ranks.size() > 0 && ranks.size() < totalRanks;
    }

    /// @brief Formats `ranks` into compact sorted ranges (for example, `"0, 2-5, 7"`).
    QString formattedRankRanges() const;
};

/// @brief Thread-safe prefix-trie aggregator that merges per-rank MPI call stacks from program entry (`_start` / `main`) down to active leaf frames.
/// @par Complexity & Threading
/// All mutating and snapshot methods acquire `m_mutex`, allowing backend worker callbacks and the UI
/// call-stack dock to update and rebuild merged trees safely. `buildMergedTree()` constructs an
/// immutable `shared_ptr` tree in `O(sum of frame depths)` time so UI models can traverse it
/// without holding the lock.
class ParallelStackTrie {
public:
    /// @brief Constructs an empty parallel stack trie.
    ParallelStackTrie() = default;

    /// @brief Sets whether frames merge by function+location or function symbol only.
    void setGroupingMode(StackGroupingMode mode);

    /// @brief Returns the active frame grouping policy.
    StackGroupingMode groupingMode() const;

    /// @brief Inserts or replaces the unwound call stack for `rank`; an empty `frames` vector removes `rank` from the aggregator.
    void updateRankStack(int rank, const QVector<StackFrameEntry>& frames);

    /// @brief Removes `rank` from the aggregator (for example, after rank exit).
    void removeRank(int rank);

    /// @brief Clears all stored per-rank call stacks.
    void clear();

    /// @brief Returns the number of active ranks currently stored in the aggregator.
    int activeRankCount() const;

    /// @brief Builds a fresh STAT-style prefix trie merging all active rank stacks from entry down to leaf frames.
    /// @param outTotalRanks Optional output receiving the number of merged ranks.
    /// @returns Synthetic root node whose children are entry frames.
    std::shared_ptr<ParallelStackNode> buildMergedTree(int* outTotalRanks = nullptr) const;

    /// @brief Formats `ranks` into compact sorted range notation (for example, `"0, 2-5, 7"`).
    static QString formatRankRanges(const QSet<int>& ranks);

    /// @brief Parses a user rank-subset specification (such as `"0, 2-5, 7"`) into zero-based rank IDs clamped to `[0, totalRanks - 1]`.
    static QSet<int> parseRankSubset(const QString& spec, int totalRanks);

private:
    mutable QMutex m_mutex;
    StackGroupingMode m_groupingMode = StackGroupingMode::FunctionAndLocation;
    QHash<int, QVector<StackFrameEntry>> m_rankStacks;
};

/// @brief Resolves dynamic MPI execution sub-groups (`AllRanks`, `Stopped`, `Diverged`, `Custom`, etc.) into concrete zero-based rank ID sets.
class RankSubGroupResolver {
public:
    /// @brief Computes the target rank set for `kind` given `totalRanks`, `focusedRank`, live `states`, and optional `customSpec` range syntax.
    static QSet<int> resolveRanks(RankSubGroupKind kind,
                                  int totalRanks,
                                  int focusedRank,
                                  const std::unordered_map<int, gridlock::RankState>& states,
                                  const QString& customSpec = QString());

    /// @brief Returns a human-readable toolbar/menu label for `kind`.
    static QString displayLabel(RankSubGroupKind kind, int focusedRank = 0, const QString& customSpec = QString());
};

}  // namespace gridlock::core::hpc
