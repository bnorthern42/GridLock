/**
 * @file LaunchConfigManager.hpp
 * @brief Per-workspace named Run/Debug launch configuration manager (`[[launch_config]]` in settings.toml).
 *
 * Manages multiple named `LaunchConfiguration` profiles (binary, args, working directory,
 * `KEY=VALUE` environment variables, MPI ranks, MPI flags, and build profile), migrates
 * legacy single-target `ProjectSettings` automatically, and keeps `ConfigManager::loadProjectSettings()`
 * synchronized with the active configuration.
 */

#pragma once

#include <QList>
#include <QHash>
#include <QString>

namespace gridlock::core {

// Named Run/Debug launch profile persisted under `[[launch_config]]` in `.gridlock/settings.toml`.
struct LaunchConfiguration {
  // Stable unique identifier within the workspace (UUID or slug).
  QString id;
  // Human-readable profile label shown in the toolbar launch selector.
  QString name;
  // Target executable path (absolute or relative to the workspace root).
  QString targetBinary;
  // Command-line arguments forwarded to the target executable.
  QString programArgs;
  // Working directory used when launching the target (defaults to workspace root if empty).
  QString workingDirectory;
  // Target process environment variable overrides (`KEY -> VALUE`).
  QHash<QString, QString> environmentMap;
  // Number of MPI ranks launched by this profile (`>= 1`).
  int mpiRanks = 1;
  // Extra CLI flags forwarded to the MPI launcher (`mpiexec`/`mpirun`).
  QString mpiArgs;
  // Preloads `libgridlock_pmpi.so` for MPI message-queue inspection when true.
  bool enablePmpiQueueSidecar = false;
  // Active build profile (`Debug`, `Release`, `RelWithDebInfo`, or `Sanitizers`).
  QString buildProfile = QStringLiteral("Debug");

  // Serializes `environmentMap` into sorted newline-separated `KEY=VALUE` lines.
  QString serializedEnvironment() const;
};

// Singleton manager reading and writing workspace `[[launch_config]]` TOML profiles.
// Saves atomically via `QSaveFile` while preserving unknown TOML tables in
// `.gridlock/settings.toml`, migrates legacy single-target `ProjectSettings`
// automatically on first load, and keeps `ConfigManager::loadProjectSettings()`
// synchronized with the active configuration.
class LaunchConfigManager {
 public:
  // Returns the process-wide `LaunchConfigManager` singleton instance.
  static LaunchConfigManager& instance();

  // Parses newline-separated `KEY=VALUE` lines, preserving quoted values and embedded `=`.
  static QHash<QString, QString> parseEnvironmentLines(const QString& raw);

  // Serializes `envMap` into deterministically sorted `KEY=VALUE` lines.
  static QString serializeEnvironmentMap(const QHash<QString, QString>& envMap);

  // Loads all launch profiles for `workspacePath`, migrating legacy settings if absent.
  QList<LaunchConfiguration> loadForWorkspace(const QString& workspacePath) const;

  // Atomically persists `configs` and `activeId` to `.gridlock/settings.toml`, preserving unknown tables.
  bool saveForWorkspace(const QString& workspacePath,
                        const QList<LaunchConfiguration>& configs,
                        const QString& activeId = QString()) const;

  // Returns the persisted active launch profile ID for `workspacePath` (empty if unset).
  QString activeConfigId(const QString& workspacePath) const;

  // Activates `configId` for `workspacePath` and mirrors it into `ConfigManager` project settings.
  bool setActiveConfigId(const QString& workspacePath, const QString& configId) const;

  // Returns the active `LaunchConfiguration` for `workspacePath`, or a migrated default.
  LaunchConfiguration activeConfig(const QString& workspacePath) const;

 private:
  LaunchConfigManager() = default;
  void syncProjectSettingsFromConfig(const QString& workspacePath,
                                     const LaunchConfiguration& cfg) const;
};

}  // namespace gridlock::core
