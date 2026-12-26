/// @file BackendCoordinatorTypes.hpp
/// @brief Shared value types, flags, and session enums for `IBackendCoordinator`.

#pragma once

#include <cstdint>
#include <limits>
#include <utility>

#include <QFlags>
#include <QMetaType>
#include <QPoint>
#include <QString>
#include <QStringList>
#include <QStringView>
#include <QVector>

namespace gridlock::core::execution {

/// @brief Active debugger engine family.
enum class DebuggerBackendKind : uint8_t {
  /// @brief GNU Debugger driven over MI3 (`GdbRankCoordinator`).
  GdbMi3 = 0,
  /// @brief LLDB driven over Debug Adapter Protocol (`DapCoordinator`).
  LldbDap = 1,
};

}  // namespace gridlock::core::execution

/// @brief High-level lifecycle state of a debugger backend session.
enum class BackendSessionState : uint8_t {
  Disconnected = 0,
  Launching = 1,
  Queued = 2,
  Running = 3,
  Paused = 4,
  Terminating = 5,
};

/// @brief Typed inferior launch arguments, working directory, and optional environment overrides.
struct TargetExecutionContext {
  QString targetArgs;
  QString workingDir;
  QString environmentVariables;
};

/// @brief Single unwound call-stack frame for an MPI rank thread.
struct StackFrameEntry {
  /// @brief Zero-based frame depth (`0` = innermost active frame).
  int level = 0;
  /// @brief Backend-specific frame identifier (DAP `frameId` or MI `level`).
  int frameId = 0;
  /// @brief Instruction pointer or return-site virtual address.
  quint64 address = 0;
  /// @brief Demangled C/C++/Fortran function or symbol name.
  QString function;
  /// @brief Resolved DWARF source file path, if available.
  QString file;
  /// @brief 1-based DWARF source line number (`0` if unavailable).
  int line = 0;
};

/// @brief Live OS or OpenMP thread descriptor inside an MPI rank process.
struct ThreadEntry {
  /// @brief Thread name or OS target descriptor (for example `"main"`).
  QString name;
  /// @brief Operational state token (`"stopped"`, `"running"`, etc.).
  QString state;
  /// @brief Summary of the thread's top frame (`func @ file:line`).
  QString topFrameSummary;
  /// @brief Raw debugger target descriptor (for example `"Thread 0x7ffff7d2c6c0 (LWP 1094746)"`).
  QString targetId;
  /// @brief Kernel/OS thread ID (Linux LWP / TID) when known; `0` if unavailable.
  int64_t osTid = 0;
  /// @brief 1-based debugger thread identifier.
  int threadId = 1;
  /// @brief True when this thread is currently selected in the debugger.
  bool isCurrent = false;
};

/// @brief Parse a positive kernel/OS thread ID (LWP / TID) from a debugger target-id or thread descriptor.
/// @details Matches case-insensitive word-bounded `(?:LWP|TID)\s*(\d+)` in linear time,
///          rejecting `0`, negative values, trailing identifier characters, and `int64_t` overflow.
inline int64_t parseOsTidFromTargetId(QStringView raw) {
  const qsizetype n = raw.size();
  auto isWordChar = [](QChar c) -> bool { return c.isLetterOrNumber() || c == u'_'; };
  auto toUpperAscii = [](QChar c) -> char16_t {
    const char16_t u = c.unicode();
    return (u >= u'a' && u <= u'z') ? static_cast<char16_t>(u - u'a' + u'A') : u;
  };

  for (qsizetype i = 0; i + 3 < n; ++i) {
    if (i > 0 && isWordChar(raw[i - 1])) continue;
    const char16_t c0 = toUpperAscii(raw[i]);
    const char16_t c1 = toUpperAscii(raw[i + 1]);
    const char16_t c2 = toUpperAscii(raw[i + 2]);
    const bool isLwp = (c0 == u'L' && c1 == u'W' && c2 == u'P');
    const bool isTid = (c0 == u'T' && c1 == u'I' && c2 == u'D');
    if (!isLwp && !isTid) continue;

    qsizetype j = i + 3;
    while (j < n && raw[j].isSpace()) ++j;
    if (j >= n) continue;
    const qsizetype digitStart = j;
    while (j < n && raw[j].unicode() >= u'0' && raw[j].unicode() <= u'9') ++j;
    if (j == digitStart) continue;
    if (j < n && (raw[j].isLetter() || raw[j] == u'_')) continue;

    constexpr int64_t kMax = std::numeric_limits<int64_t>::max();
    int64_t value = 0;
    bool overflow = false;
    for (qsizetype k = digitStart; k < j; ++k) {
      const int digit = static_cast<int>(raw[k].unicode() - u'0');
      if (value > (kMax - digit) / 10) {
        overflow = true;
        break;
      }
      value = value * 10 + digit;
    }
    if (!overflow && value > 0) return value;
  }
  return 0;
}

/// @brief Resolve the kernel/OS thread ID for a ThreadEntry without falling back to logical threadId.
inline int64_t resolveThreadEntryOsTid(const ThreadEntry& th) {
  if (th.osTid > 0) return th.osTid;
  if (!th.targetId.isEmpty()) {
    if (const int64_t parsed = parseOsTidFromTargetId(th.targetId); parsed > 0) return parsed;
  }
  if (!th.name.isEmpty()) {
    if (const int64_t parsed = parseOsTidFromTargetId(th.name); parsed > 0) return parsed;
  }
  if (!th.topFrameSummary.isEmpty()) {
    if (const int64_t parsed = parseOsTidFromTargetId(th.topFrameSummary); parsed > 0) return parsed;
  }
  return 0;
}

/// @brief Scoped bitmask flags controlling POSIX signal handling (`stop`, `print`, `pass`).
enum class SignalDispositionFlag : uint8_t {
  None = 0,
  Stop = 1u << 0,
  Print = 1u << 1,
  Pass = 1u << 2,
  StopAndPrint = Stop | Print,
  StopPrintPass = Stop | Print | Pass,
};
Q_DECLARE_FLAGS(SignalDispositionFlags, SignalDispositionFlag)
Q_DECLARE_OPERATORS_FOR_FLAGS(SignalDispositionFlags)

/// @brief Debugger stop/print/pass disposition for a POSIX signal (`handle <SIG>`).
struct SignalDisposition {
  QString signal;
  bool stop = true;
  bool print = true;
  bool pass = false;
  QString description;

  static SignalDisposition fromFlags(QString sig, SignalDispositionFlags flags, QString desc = QString()) {
    return SignalDisposition{
        std::move(sig),
        flags.testFlag(SignalDispositionFlag::Stop),
        flags.testFlag(SignalDispositionFlag::Print),
        flags.testFlag(SignalDispositionFlag::Pass),
        std::move(desc)};
  }
};

/// @brief Active C++ exception, Linux syscall, `fork`/`exec`, or shared-library catchpoint specification.
struct CatchpointSpec {
  enum class Kind {
    CppThrow,
    CppRethrow,
    CppCatch,
    Syscall,
    Fork,
    Exec,
    LoadLib,
    UnloadLib
  };
  Kind kind = Kind::CppThrow;
  QString filter;
  int gdbId = -1;
  bool enabled = true;
};

/// @brief Snapshot descriptor for a Linux `fork` Copy-on-Write process checkpoint.
struct ProcessCheckpoint {
  int id = 0;
  int rank = 0;
  qint64 forkPid = 0;
  QString location;
  QString timestamp;
  QString note;
  bool active = false;
};

/// @brief Resolved backend breakpoint record emitted on backend breakpoint creation/modification.
struct ResolvedBreakpointInfo {
  QString requestedFile;
  QString resolvedFile;
  uint64_t resolvedAddress = 0;
  int rank = 0;
  int backendId = -1;
  int requestedLine = 0;
  int resolvedLine = 0;
  bool isAddressBreakpoint = false;
  bool isTemporary = false;
  bool isModified = false;
};

Q_DECLARE_METATYPE(BackendSessionState)
Q_DECLARE_METATYPE(TargetExecutionContext)
Q_DECLARE_METATYPE(StackFrameEntry)
Q_DECLARE_METATYPE(QVector<StackFrameEntry>)
Q_DECLARE_METATYPE(ThreadEntry)
Q_DECLARE_METATYPE(QVector<ThreadEntry>)
Q_DECLARE_METATYPE(SignalDisposition)
Q_DECLARE_METATYPE(QVector<SignalDisposition>)
Q_DECLARE_METATYPE(CatchpointSpec)
Q_DECLARE_METATYPE(QVector<CatchpointSpec>)
Q_DECLARE_METATYPE(ProcessCheckpoint)
Q_DECLARE_METATYPE(QVector<ProcessCheckpoint>)
Q_DECLARE_METATYPE(ResolvedBreakpointInfo)
