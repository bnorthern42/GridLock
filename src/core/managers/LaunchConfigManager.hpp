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

/**
 * @struct LaunchConfiguration
 * @brief Named Run/Debug launch profile persisted in `<workspace>/.gridlock/settings.toml`.
 */
struct LaunchConfiguration {
  QString id;
  QString name;
  QString targetBinary;
  QString programArgs;
  QString workingDirectory;
  QHash<QString, QString> environmentMap;
  int mpiRanks = 1;
  QString mpiArgs;
  bool enablePmpiQueueSidecar = false;
  QString buildProfile = QStringLiteral("Debug");

  /** @brief Serializes `environmentMap` into newline-separated `KEY=VALUE` lines. */
  QString serializedEnvironment() const;
};

/**
 * @class LaunchConfigManager
 * @brief Singleton manager reading/writing `[[launch_config]]` arrays atomically via `QSaveFile`.
 */
class LaunchConfigManager {
 public:
  static LaunchConfigManager& instance();

  /** @brief Parses newline-separated `KEY=VALUE` lines (supporting quoted values and `=` inside values). */
  static QHash<QString, QString> parseEnvironmentLines(const QString& raw);

  /** @brief Serializes @p envMap into sorted `KEY=VALUE` lines. */
  static QString serializeEnvironmentMap(const QHash<QString, QString>& envMap);

  /** @brief Loads all `[[launch_config]]` entries for @p workspacePath, migrating legacy `ProjectSettings` if empty. */
  QList<LaunchConfiguration> loadForWorkspace(const QString& workspacePath) const;

  /** @brief Persists @p configs and @p activeId atomically into `<workspacePath>/.gridlock/settings.toml`, preserving unknown TOML tables. */
  bool saveForWorkspace(const QString& workspacePath,
                        const QList<LaunchConfiguration>& configs,
                        const QString& activeId = QString()) const;

  /** @brief Returns the active launch configuration ID for @p workspacePath. */
  QString activeConfigId(const QString& workspacePath) const;

  /** @brief Sets @p configId as active for @p workspacePath and synchronizes `ConfigManager` project settings. */
  bool setActiveConfigId(const QString& workspacePath, const QString& configId) const;

  /** @brief Returns the active LaunchConfiguration for @p workspacePath (or the migrated default). */
  LaunchConfiguration activeConfig(const QString& workspacePath) const;

 private:
  LaunchConfigManager() = default;
  void syncProjectSettingsFromConfig(const QString& workspacePath,
                                     const LaunchConfiguration& cfg) const;
};

}  // namespace gridlock::core
