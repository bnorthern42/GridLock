// Execution telemetry and state models for an individual MPI rank.
//
// Encapsulates the canonical `RankExecutionState`, active source/disassembly
// location, `MPI_Finalize()` user-frame anchor, register and watch snapshots,
// and timing telemetry synchronized between debugger coordinators and UI views.

#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QString>
#include <QStringView>
#include <optional>
#include <vector>

namespace gridlock {

// Strongly typed execution state for an individual MPI rank.
//
// Ranks that enter `MPI_Finalize()` before peer ranks transition to
// `Finalizing` instead of `Stopped` so UI views can anchor back to the user
// call site rather than displaying sourceless `libmpi` disassembly.
enum class RankExecutionState {
    // Session configured but process has not started.
    Idle,
    // Rank process disconnected or unreachable.
    Offline,
    // Launcher or GDB/DAP startup is in progress.
    Launching,
    // Rank is executing freely.
    Running,
    // Rank is halted at a breakpoint, signal, step completion, or pause.
    Stopped,
    // Rank is mid-step awaiting the next `*stopped` or DAP `stopped` event.
    Stepping,
    // Rank is temporarily paused while flushing queued breakpoints before
    // automatically resuming.
    SyncFlushing,
    // Rank reached `MPI_Finalize()` while other ranks remain active.
    Finalizing,
    // Rank stopped at a different program location or collective than peers.
    Diverged,
    // Wait-for graph cycle or collective mismatch identified a deadlock.
    Deadlock,
    // Rank process exited or terminated.
    Exited,
    // Unrecoverable launcher, attach, or protocol error on this rank.
    Error,
    // Initial sentinel before any state transition has been observed.
    Unknown,
};

// Parses a case-insensitive serialized or MI/DAP state token into
// `RankExecutionState`, returning `std::nullopt` when unrecognized.
inline std::optional<RankExecutionState> tryParseRankExecutionState(QStringView state) noexcept {
    if (state.compare(u"stopped", Qt::CaseInsensitive) == 0 ||
        state.compare(u"paused", Qt::CaseInsensitive) == 0) {
        return RankExecutionState::Stopped;
    }
    if (state.compare(u"running", Qt::CaseInsensitive) == 0) return RankExecutionState::Running;
    if (state.compare(u"exited", Qt::CaseInsensitive) == 0 ||
        state.compare(u"terminated", Qt::CaseInsensitive) == 0) {
        return RankExecutionState::Exited;
    }
    if (state.compare(u"idle", Qt::CaseInsensitive) == 0) return RankExecutionState::Idle;
    if (state.compare(u"offline", Qt::CaseInsensitive) == 0) return RankExecutionState::Offline;
    if (state.compare(u"launching", Qt::CaseInsensitive) == 0) return RankExecutionState::Launching;
    if (state.compare(u"stepping", Qt::CaseInsensitive) == 0 ||
        state.compare(u"stepped", Qt::CaseInsensitive) == 0) {
        return RankExecutionState::Stepping;
    }
    if (state.compare(u"sync_flushing", Qt::CaseInsensitive) == 0) return RankExecutionState::SyncFlushing;
    if (state.compare(u"finalizing", Qt::CaseInsensitive) == 0) return RankExecutionState::Finalizing;
    if (state.compare(u"diverged", Qt::CaseInsensitive) == 0) return RankExecutionState::Diverged;
    if (state.compare(u"deadlock", Qt::CaseInsensitive) == 0 ||
        state.compare(u"deadlocked", Qt::CaseInsensitive) == 0) {
        return RankExecutionState::Deadlock;
    }
    if (state.compare(u"error", Qt::CaseInsensitive) == 0) return RankExecutionState::Error;
    if (state.compare(u"unknown", Qt::CaseInsensitive) == 0) return RankExecutionState::Unknown;
    return std::nullopt;
}

// Parses `state` into `RankExecutionState`, defaulting to
// `RankExecutionState::Unknown` when unrecognized.
inline RankExecutionState rankExecutionStateFromString(QStringView state) noexcept {
    return tryParseRankExecutionState(state).value_or(RankExecutionState::Unknown);
}

// Serializes `state` to its canonical lowercase protocol token.
inline QString rankExecutionStateToString(RankExecutionState state) {
    switch (state) {
        case RankExecutionState::Idle:         return QStringLiteral("idle");
        case RankExecutionState::Offline:      return QStringLiteral("offline");
        case RankExecutionState::Launching:    return QStringLiteral("launching");
        case RankExecutionState::Running:      return QStringLiteral("running");
        case RankExecutionState::Stopped:      return QStringLiteral("stopped");
        case RankExecutionState::Stepping:     return QStringLiteral("stepping");
        case RankExecutionState::SyncFlushing: return QStringLiteral("sync_flushing");
        case RankExecutionState::Finalizing:   return QStringLiteral("finalizing");
        case RankExecutionState::Diverged:     return QStringLiteral("diverged");
        case RankExecutionState::Deadlock:     return QStringLiteral("deadlock");
        case RankExecutionState::Exited:       return QStringLiteral("exited");
        case RankExecutionState::Error:        return QStringLiteral("error");
        case RankExecutionState::Unknown:      return QStringLiteral("unknown");
    }
    return QStringLiteral("unknown");
}

// Returns an uppercase human-readable display badge for `state`.
inline QString toDisplayName(RankExecutionState state) {
    switch (state) {
        case RankExecutionState::Idle:         return QStringLiteral("IDLE");
        case RankExecutionState::Offline:      return QStringLiteral("OFFLINE");
        case RankExecutionState::Launching:    return QStringLiteral("LAUNCHING");
        case RankExecutionState::Running:      return QStringLiteral("RUNNING");
        case RankExecutionState::Stopped:      return QStringLiteral("STOPPED");
        case RankExecutionState::Stepping:     return QStringLiteral("STEPPING");
        case RankExecutionState::SyncFlushing: return QStringLiteral("FLUSHING");
        case RankExecutionState::Finalizing:   return QStringLiteral("FINALIZING");
        case RankExecutionState::Diverged:     return QStringLiteral("DIVERGED");
        case RankExecutionState::Deadlock:     return QStringLiteral("DEADLOCK");
        case RankExecutionState::Exited:       return QStringLiteral("EXITED");
        case RankExecutionState::Error:        return QStringLiteral("ERROR");
        case RankExecutionState::Unknown:      return QStringLiteral("UNKNOWN");
    }
    return QStringLiteral("UNKNOWN");
}

// Comprehensive snapshot of execution state, source location, registers, and
// telemetry for a single MPI rank.
//
// Maintained on the Qt GUI thread by `GdbRankCoordinator` and `DapCoordinator`
// to drive `ServerRackView`, `DisassemblyView`, `RegisterView`, and
// `SourceCodeView`.
struct RankState {
    // Zero-based MPI process rank (`0..N-1`).
    int rankId = 0;
    // Canonical strongly typed execution state for this rank.
    RankExecutionState currentState = RankExecutionState::Unknown;

    // Returns the canonical `RankExecutionState`.
    RankExecutionState executionState() const noexcept { return currentState; }
    // Updates `currentState` to `state`.
    void setExecutionState(RankExecutionState state) noexcept { currentState = state; }
    // Serializes `currentState` to its canonical lowercase protocol string.
    QString stateString() const { return rankExecutionStateToString(currentState); }
    // Returns the uppercase display badge for `currentState`.
    QString displayStateName() const { return toDisplayName(currentState); }

    // Returns true when halted at a breakpoint, signal, or pause.
    bool isStopped() const noexcept { return currentState == RankExecutionState::Stopped; }
    // Returns true when executing freely.
    bool isRunning() const noexcept { return currentState == RankExecutionState::Running; }
    // Returns true when parked inside `MPI_Finalize()`.
    bool isFinalizing() const noexcept { return currentState == RankExecutionState::Finalizing; }
    // Returns true when the process has exited or terminated.
    bool isExited() const noexcept { return currentState == RankExecutionState::Exited; }
    // Returns true when idle or not yet executing.
    bool isIdle() const noexcept { return currentState == RankExecutionState::Idle; }
    // Returns true while flushing queued breakpoints before auto-resuming.
    bool isSyncFlushing() const noexcept { return currentState == RankExecutionState::SyncFlushing; }
    // Returns true when no state transition has been observed yet.
    bool isUnknown() const noexcept { return currentState == RankExecutionState::Unknown; }

    // 1-based source line corresponding to the active program counter.
    int currentLine = 0;
    // Absolute filesystem path of the active source file.
    QString currentFile;
    // Demangled name of the active function or subroutine.
    QString currentFunction;

    // Virtual address of the nearest user-space caller frame (for example
    // `MPI_Finalize()` in `main`) for `Finalizing` ranks.
    uint64_t userAnchorAddress = 0;
    // Source file path of the nearest user-space caller frame.
    QString userAnchorFile;
    // 1-based source line of the nearest user-space caller frame.
    int userAnchorLine = 0;
    // Demangled function name of the nearest user-space caller frame.
    QString userAnchorFunction;

    // Disassembly text cached around the active program counter.
    QString disassemblyText;
    // Map of watched expression strings to last evaluated values.
    QHash<QString, QString> variableWatches;
    // Map of backend breakpoint numbers to symbol or address strings.
    QHash<int, QString> breakpoints;
    // Map of register indices to hexadecimal value strings.
    QHash<int, QString> registers;
    // Monotonic timer measuring active execution duration.
    QElapsedTimer executionTimer;
    // Accumulated runtime execution duration in milliseconds.
    qint64 totalRuntimeMs = 0;
    // ISO-8601 timestamp recorded when the last stop or event fired.
    QString lastFiredTimestamp;
    // Count of pending unacknowledged breakpoints queued for this rank.
    int pendingBreakpoints = 0;
};

}  // namespace gridlock
