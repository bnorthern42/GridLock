/**
 * @file BreakpointManager.hpp
 * @brief Centralized manager for symbolic function breakpoints (`symbol` + `pending`),
 *        persistence via `ConfigManager`, and multi-rank GDB/MI synchronization.
 */

#pragma once

#include "ConfigManager.hpp"

#include <QList>
#include <QObject>
#include <QString>
#include <QVector>

class IBackendCoordinator;

namespace gridlock::core {

// Timestamped per-rank tracepoint or logpoint sample captured without halting execution.
struct TraceTelemetryRecord {
  // Capture timestamp in milliseconds since Unix epoch.
  qint64 timestampMs = 0;
  // 0-based MPI rank that triggered the logpoint/tracepoint.
  int rank = 0;
  // Source location (`file:line`) or symbol target where the hit occurred.
  QString target;
  // Formatted log message payload after expression interpolation.
  QString message;
};

// Bitmask flags translated into GDB/MI `-break-insert` options (`-t`, `-d`, `-f`).
enum class BreakInsertFlag : uint8_t {
  // Standard persistent enabled breakpoint.
  None = 0,
  // One-shot temporary breakpoint (`-t`) removed automatically after first hit.
  Temporary = 1u << 0,
  // Created in disabled state (`-d`) until explicitly armed.
  Disabled = 1u << 1,
  // Pending shared-library resolution (`-f`) for symbols loaded after startup.
  Pending = 1u << 2,
};
Q_DECLARE_FLAGS(BreakInsertFlags, BreakInsertFlag)
Q_DECLARE_OPERATORS_FOR_FLAGS(BreakInsertFlags)

// Singleton manager for symbolic/pending function breakpoints, non-stopping logpoints,
// and tracepoint telemetry across MPI debug sessions.
// Persists entries via `ConfigManager` alongside file:line breakpoints and replays
// them to active `IBackendCoordinator` instances on session launch. Must be accessed
// on the GUI thread.
class BreakpointManager : public QObject {
  Q_OBJECT

 public:
  explicit BreakpointManager(QObject* parent = nullptr);
  ~BreakpointManager() override = default;

  /** @brief Returns the shared process-wide BreakpointManager instance. */
  static BreakpointManager& instance();

  /** @brief Formats a GDB/MI `-break-insert -f '<escaped_symbol>'` command string. */
  [[nodiscard]] static QString formatSymbolicBreakInsertMi(const QString& symbol,
                                                           const QString& condition = QString(),
                                                           int ignoreCount = 0,
                                                           BreakInsertFlags flags = BreakInsertFlag::Pending);

  /** @brief Adds or updates a symbolic function breakpoint (no file/line required). */
  bool addSymbolicBreakpoint(const QString& symbol,
                             int rankFilter = -1,
                             const QString& condition = QString(),
                             bool pending = true);

  /** @brief Removes a symbolic function breakpoint by exact symbol name. */
  bool removeSymbolicBreakpoint(const QString& symbol);

  /** @brief Enables or disables a symbolic function breakpoint without deleting it. */
  bool setSymbolicBreakpointEnabled(const QString& symbol, bool enabled);

  /** @brief Clears all in-memory symbolic breakpoints. */
  void clearSymbolicBreakpoints();

  /** @brief Returns all currently registered symbolic breakpoints. */
  [[nodiscard]] const QList<BreakpointConfig>& symbolicBreakpoints() const noexcept { return m_symbolicBreakpoints; }

  /** @brief Adds or updates a non-stopping logpoint/tracepoint on a file:line or symbol. */
  bool addLogpoint(const QString& targetOrFile,
                   int line,
                   const QString& logTemplate,
                   int rankFilter = -1,
                   const QString& condition = QString(),
                   bool autoContinue = true);

  /** @brief Removes a logpoint matching `targetOrFile` and `line`. */
  bool removeLogpoint(const QString& targetOrFile, int line);

  /** @brief Clears all in-memory logpoints. */
  void clearLogpoints();

  /** @brief Returns all currently registered logpoints. */
  [[nodiscard]] const QList<BreakpointConfig>& logpoints() const noexcept { return m_logpoints; }

  /** @brief Formats a human-readable display label (`[log]` prefix for logpoints). */
  [[nodiscard]] static QString formatDisplayLabel(const BreakpointConfig& bc);

  /** @brief Appends a timestamped rank telemetry record from a tracepoint/logpoint hit. */
  void recordTraceTelemetry(int rank, const QString& target, const QString& message,
                            bool syncExecutionControl = true);

  /** @brief Returns recorded tracepoint/logpoint telemetry entries. */
  [[nodiscard]] const QVector<TraceTelemetryRecord>& traceTelemetry() const noexcept { return m_traceTelemetry; }

  /** @brief Clears recorded tracepoint/logpoint telemetry. */
  void clearTraceTelemetry();

  /** @brief Persists symbolic breakpoints and logpoints alongside existing file:line configs for @p targetExecutable. */
  void saveToConfig(const QString& targetExecutable = QString()) const;

  /** @brief Loads symbolic breakpoints and logpoints from `ConfigManager` for @p targetExecutable. */
  void loadFromConfig(const QString& targetExecutable = QString());

  /** @brief Replays all symbolic breakpoints and logpoints onto @p coordinator across all configured MPI ranks. */
  void syncToCoordinator(IBackendCoordinator* coordinator) const;

 signals:
  void breakpointsChanged();
  void traceTelemetryRecorded(const gridlock::core::TraceTelemetryRecord& rec);

 private:
  QList<BreakpointConfig> m_symbolicBreakpoints;
  QList<BreakpointConfig> m_logpoints;
  QVector<TraceTelemetryRecord> m_traceTelemetry;
};

}  // namespace gridlock::core
