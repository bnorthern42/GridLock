/// @file OmpConcurrencyAnalyzer.hpp
/// @brief OpenMP barrier straggler detection and `omp_lock_t` / `omp_nest_lock_t` / `#pragma omp critical`
///        deadlock analyzer (AB-BA lock cycles and barrier-inside-critical stalls).

#pragma once

#include <cstdint>

#include <QHash>
#include <QMetaType>
#include <QString>
#include <QStringList>
#include <QVector>

#include "OmpdInspector.hpp"

namespace gridlock::core::hpc {

/// @brief Team thread still executing user code while peer threads wait at an OpenMP barrier.
struct OmpBarrierStraggler {
    /// @brief Enclosing OpenMP team identifier.
    uint64_t teamId = 0;
    /// @brief Display name of the enclosing parallel region / team.
    QString teamName;
    /// @brief Parallel nesting level (`1+`).
    int parallelLevel = 1;
    /// @brief Debugger thread ID of the straggler thread.
    int debuggerThreadId = 0;
    /// @brief OS LWP / TID of the straggler thread.
    qint64 osTid = 0;
    /// @brief Logical `omp_get_thread_num()` of the straggler thread.
    int ompThreadNum = -1;
    /// @brief Active user function where the straggler is still executing.
    QString activeFunction;
    /// @brief Active user source file path.
    QString sourceFile;
    /// @brief 1-based active user source line number.
    int sourceLine = 0;
    /// @brief Current instruction pointer address of the straggler thread.
    uint64_t pcAddress = 0;
    /// @brief Number of peer threads in this team currently stalled at a barrier.
    int waitingPeerCount = 0;
    /// @brief Total number of threads in this team.
    int teamSize = 0;
    /// @brief Barrier kind holding the waiting peer threads (for example `"Explicit Barrier (#pragma omp barrier)"`).
    QString barrierKindLabel;
};

/// @brief Classification of OpenMP concurrency deadlocks detected across team threads.
enum class OmpDeadlockKind {
    None,
    AbBaLockCycle,          ///< Circular wait over `omp_lock_t`, `omp_nest_lock_t`, or `#pragma omp critical`.
    BarrierInsideCritical   ///< Team thread reached an OpenMP barrier while owning a `#pragma omp critical` section.
};

/// @brief Concrete OpenMP deadlock diagnostic with involved threads, locks, and jump target.
struct OmpDeadlockFinding {
    /// @brief Deadlock classification (`AbBaLockCycle` or `BarrierInsideCritical`).
    OmpDeadlockKind kind = OmpDeadlockKind::None;
    /// @brief Short diagnostic headline.
    QString title;
    /// @brief Detailed human-readable cycle or barrier-in-critical explanation.
    QString summary;
    /// @brief Canonicalized debugger thread IDs participating in the stall/cycle.
    QVector<int> involvedThreadIds;
    /// @brief Canonical lock or critical region identifiers participating in the stall/cycle.
    QStringList involvedLockIds;
    /// @brief Primary debugger thread ID to focus when the user clicks Jump.
    int primaryThreadId = 0;
    /// @brief Source file of the primary thread frame.
    QString sourceFile;
    /// @brief 1-based source line of the primary thread frame.
    int sourceLine = 0;
    /// @brief Instruction pointer address of the primary thread frame.
    uint64_t pcAddress = 0;
    /// @brief Canonical deduplication signature for alert suppression.
    QString canonicalSignature;
};

/// @brief Consolidated OpenMP barrier-straggler and lock/critical deadlock report.
struct OmpConcurrencyReport {
    /// @brief Detected barrier straggler threads ordered by urgency (highest barrier-wait count first).
    QVector<OmpBarrierStraggler> stragglers;
    /// @brief Combined explicit and stack-inferred OpenMP lock/critical records.
    QVector<OmpLockRecord> locks;
    /// @brief Detected AB-BA lock cycles and barrier-inside-critical deadlocks.
    QVector<OmpDeadlockFinding> deadlocks;

    /// @brief Returns true when at least one team has barrier waiters and an active straggler thread.
    [[nodiscard]] bool hasStragglers() const noexcept { return !stragglers.isEmpty(); }

    /// @brief Returns true when at least one OpenMP lock cycle or barrier-inside-critical deadlock was detected.
    [[nodiscard]] bool hasDeadlocks() const noexcept { return !deadlocks.isEmpty(); }
};

/// @brief Stateless analyzer detecting OpenMP barrier stragglers, AB-BA lock cycles, and barrier-inside-critical stalls.
class OmpConcurrencyAnalyzer {
public:
    /// @brief Returns the human-readable label for an `OmpLockKind`.
    static QString lockKindLabel(OmpLockKind kind);

    /// @brief Parses a textual lock kind (`"lock"`, `"omp_lock_t"`, `"nest_lock"`, `"critical"`) into `OmpLockKind`.
    static OmpLockKind parseLockKind(const QString& text);

    /// @brief Classifies whether @p functionName is an OpenMP lock or critical runtime routine, setting @p outKind.
    static bool classifyLockOrCriticalSymbol(const QString& functionName,
                                             OmpLockKind* outKind = nullptr,
                                             bool* outIsEnd = nullptr);

    /// @brief Extracts inferred lock/critical wait records from per-thread unwound call stacks.
    static QVector<OmpLockRecord> extractLocksFromStacks(
        const QHash<int, QVector<StackFrameEntry>>& perThreadStacks);

    /// @brief Analyzes @p snapshot (teams, barriers, explicit locks) and optional @p extraLocks / @p perThreadStacks
    ///        for barrier stragglers, AB-BA lock cycles, and barrier-inside-critical deadlocks.
    static OmpConcurrencyReport analyze(const OmpdSnapshot& snapshot,
                                        const QVector<OmpLockRecord>& extraLocks = {},
                                        const QHash<int, QVector<StackFrameEntry>>& perThreadStacks = {});
};

}  // namespace gridlock::core::hpc

Q_DECLARE_METATYPE(gridlock::core::hpc::OmpDeadlockFinding)
