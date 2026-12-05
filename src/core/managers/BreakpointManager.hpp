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

class IBackendCoordinator;

namespace gridlock::core {

/**
 * @class BreakpointManager
 * @brief Tracks symbolic/pending function breakpoints across sessions and MPI ranks.
 */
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
                                                           bool temporary = false,
                                                           bool disabled = false,
                                                           bool pending = true);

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

  /** @brief Persists symbolic breakpoints alongside existing file:line configs for @p targetExecutable. */
  void saveToConfig(const QString& targetExecutable = QString()) const;

  /** @brief Loads symbolic breakpoints from `ConfigManager` for @p targetExecutable. */
  void loadFromConfig(const QString& targetExecutable = QString());

  /** @brief Replays all symbolic breakpoints onto @p coordinator across all configured MPI ranks. */
  void syncToCoordinator(IBackendCoordinator* coordinator) const;

 signals:
  void breakpointsChanged();

 private:
  QList<BreakpointConfig> m_symbolicBreakpoints;
};

}  // namespace gridlock::core
