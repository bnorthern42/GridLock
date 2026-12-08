/**
 * @file RankState.hpp
 * @brief Definition of execution telemetry and state models for an individual MPI rank.
 *
 * Encapsulates the execution state, current source location, disassembly slice,
 * active register file, variable watch values, and timing telemetry for an
 * individual rank within an HPC parallel debug session.
 */

#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QMap>
#include <QString>
#include <QStringView>
#include <optional>
#include <vector>

namespace gridlock {

/**
 * @enum RankExecutionState
 * @brief Strongly typed execution state for an individual MPI rank.
 */
enum class RankExecutionState {
    Idle,
    Offline,
    Launching,
    Running,
    Stopped,
    Stepping,
    SyncFlushing,
    Finalizing,
    Diverged,
    Deadlock,
    Exited,
    Error,
    Unknown,
};

/** @brief Parses a serialized or MI/DAP rank state token into RankExecutionState if recognized. */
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

/** @brief Parses a rank state string, returning RankExecutionState::Unknown when unrecognized. */
inline RankExecutionState rankExecutionStateFromString(QStringView state) noexcept {
    return tryParseRankExecutionState(state).value_or(RankExecutionState::Unknown);
}

/** @brief Serializes a RankExecutionState to its canonical lowercase protocol token. */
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

/** @brief Returns an uppercase human-readable display badge for a RankExecutionState. */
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

/**
 * @struct RankState
 * @brief Comprehensive snapshot of execution state for a single MPI rank.
 *
 * Maintained by GdbRankCoordinator and DapCoordinator to synchronize GUI
 * elements (ServerRackView, DisassemblyView, RegisterView, SourceCodeView).
 */
struct RankState {
    /// Zero-based identifier of the MPI process rank (0 to N-1).
    int rankId = 0;

    /// Canonical strongly typed execution state for this rank.
    RankExecutionState currentState = RankExecutionState::Unknown;

    /** @brief Returns the canonical RankExecutionState of this rank. */
    RankExecutionState executionState() const noexcept { return currentState; }

    /** @brief Updates currentState from a strongly typed RankExecutionState. */
    void setExecutionState(RankExecutionState state) noexcept { currentState = state; }

    /** @brief Serializes currentState to its canonical lowercase protocol string. */
    QString stateString() const { return rankExecutionStateToString(currentState); }

    /** @brief Returns the uppercase human-readable display badge for currentState. */
    QString displayStateName() const { return toDisplayName(currentState); }

    /** @brief Returns true when this rank is stopped at a breakpoint, signal, or pause. */
    bool isStopped() const noexcept { return currentState == RankExecutionState::Stopped; }

    /** @brief Returns true when this rank is actively running. */
    bool isRunning() const noexcept { return currentState == RankExecutionState::Running; }

    /** @brief Returns true when this rank is parked waiting inside MPI_Finalize(). */
    bool isFinalizing() const noexcept { return currentState == RankExecutionState::Finalizing; }

    /** @brief Returns true when this rank has exited or terminated. */
    bool isExited() const noexcept { return currentState == RankExecutionState::Exited; }

    /** @brief Returns true when this rank is idle or not yet executing. */
    bool isIdle() const noexcept { return currentState == RankExecutionState::Idle; }

    /** @brief Returns true when this rank is flushing queued breakpoints before resuming. */
    bool isSyncFlushing() const noexcept { return currentState == RankExecutionState::SyncFlushing; }

    /** @brief Returns true when this rank has no assigned execution state yet. */
    bool isUnknown() const noexcept { return currentState == RankExecutionState::Unknown; }

    /// 1-based source line number corresponding to current program counter.
    int currentLine = 0;

    /// Absolute file system path to the active source file for this rank.
    QString currentFile;

    /// Demangled name of the currently executing function or subroutine.
    QString currentFunction;

    /// Nearest user-space caller frame (e.g. MPI_Finalize() in main) for FINALIZING ranks.
    uint64_t userAnchorAddress = 0;
    QString userAnchorFile;
    int userAnchorLine = 0;
    QString userAnchorFunction;

    /// Disassembly string representation around the active program counter.
    QString disassemblyText;

    /// Table mapping watched expression tokens to evaluated value strings.
    QHash<QString, QString> variableWatches;

    /// Map of active breakpoint numbers to symbol or address location strings.
    QHash<int, QString> breakpoints;

    /// Hardware register map (register index to hexadecimal string value).
    QMap<int, QString> registers;

    /// Monotonic wall-clock timer tracking execution duration for this rank.
    QElapsedTimer executionTimer;

    /// Accumulated runtime execution duration in milliseconds.
    qint64 totalRuntimeMs = 0;

    /// ISO timestamp string recording when the last breakpoint or event fired.
    QString lastFiredTimestamp;

    /// Count of pending unacknowledged breakpoints queued for this rank.
    int pendingBreakpoints = 0;
};

}  // namespace gridlock
