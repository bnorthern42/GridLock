/**
 * @file LaunchConfigManager.hpp
 * @brief Per-workspace named Run/Debug launch configuration manager (`[[launch_config]]` in `settings.toml`).
 *
 * Manages multiple named @ref LaunchConfiguration profiles (binary, args, working directory,
 * `KEY=VALUE` environment variables, MPI ranks, MPI flags, and build profile), migrates
 * legacy single-target @ref ProjectSettings automatically, and keeps
 * `ConfigManager::loadProjectSettings()` synchronized with the active configuration.
 */

#pragma once

#include "../execution/ExecutionTargetTypes.hpp"
#include "LaunchConfigParallel.hpp"

#include <QHash>
#include <QList>
#include <QProcessEnvironment>
#include <QString>
#include <QVector>

namespace gridlock::core {

/// @brief Ordered pre-launch step executed before running or debugging a configuration.
struct LaunchBeforeStep {
  /// @brief Canonical step kind (`"build"`, `"configure"`, `"test"`, `"check"`, `"compile_db"`, `"clean"`).
  QString kind = QStringLiteral("build");
  /// @brief Human-readable step label displayed in the Before Launch pipeline table.
  QString label = QStringLiteral("Build");
  /// @brief Optional step argument, goal, or target override.
  QString argument;
  /// @brief True when the step is active; false skips the step while preserving order.
  bool enabled = true;
};

/// @brief Named Run/Debug launch profile persisted under `[[launch_config]]` in `.gridlock/settings.toml`.
struct LaunchConfiguration {
  /// @brief Stable unique identifier within the workspace (UUID or slug).
  QString id;
  /// @brief Human-readable profile label shown in the toolbar launch selector.
  QString name;
  /// @brief Build/launch provider identifier (`"native"`, `"cmake"`, `"meson"`, `"cargo"`, `"odin"`, `"zig"`, `"make"`, `"autotools"`, `"fpm"`, `"generic_script"`, `"attach_remote"`, or a plugin provider ID).
  QString providerId = QStringLiteral("native");
  /// @brief Target executable path (absolute or relative to the workspace root).
  QString targetBinary;
  /// @brief Provider-specific build target, step, package, or Make goal.
  QString buildTarget;
  /// @brief Provider-specific extra build arguments.
  QString extraBuildArgs;
  /// @brief Command-line arguments forwarded to the target executable.
  QString programArgs;
  /// @brief Working directory used when launching the target (defaults to workspace root if empty).
  QString workingDirectory;
  /// @brief Target process environment variable overrides (`KEY -> VALUE`).
  QHash<QString, QString> environmentMap;
  /// @brief Per-configuration provider-specific settings (`KEY -> VALUE`).
  QHash<QString, QString> providerOptions;
  /// @brief Ordered pre-launch pipeline steps (defaults to a single enabled `"build"` step for compiled targets).
  QVector<LaunchBeforeStep> beforeLaunchSteps;
  /// @brief Number of MPI ranks launched by this profile (`>= 1`).
  int mpiRanks = 1;
  /// @brief Extra CLI flags forwarded to the MPI launcher (`mpiexec`/`mpirun`).
  QString mpiArgs;
  /// @brief Preloads `libgridlock_pmpi.so` for MPI message-queue inspection when true.
  bool enablePmpiQueueSidecar = false;
  /// @brief Preloads `libgridlock_pthread.so` for OS-thread and lock contention tracing when true.
  bool enablePthreadTracing = false;
  /// @brief Deterministic MPI wildcard record/replay mode (`"off"`, `"record"`, `"replay"`).
  QString mpiReplayMode = QStringLiteral("off");
  /// @brief Active build profile (`Debug`, `Release`, `RelWithDebInfo`, `Sanitizers`, or `FP-Trap`).
  QString buildProfile = QStringLiteral("Debug");
  /// @brief Execution target configuration (`local`, `container`, `lxd_lxc`, `remote`, or custom).
  execution::ExecutionTargetConfig executionTarget;
  /// @brief Parallel runtime template settings (`MPI`, `OpenMP`, `Hybrid MPI + OpenMP`, `Pthreads`).
  ParallelRuntimeConfig parallel;

  /// @brief Serializes `environmentMap` into sorted newline-separated `KEY=VALUE` lines.
  QString serializedEnvironment() const;
};

/// @brief Singleton manager reading and writing workspace `[[launch_config]]` TOML profiles.
///
/// @par Persistence & Migration
/// Saves atomically via `QSaveFile` while preserving unknown TOML tables in
/// `.gridlock/settings.toml`, migrates legacy single-target `ProjectSettings`
/// automatically on first load, and keeps `ConfigManager::loadProjectSettings()`
/// synchronized with the active configuration.
class LaunchConfigManager {
 public:
  /// @brief Returns the process-wide @ref LaunchConfigManager singleton instance.
  static LaunchConfigManager& instance();

  /// @brief Parses newline-separated `KEY=VALUE` lines, preserving quoted values and embedded `=`.
  static QHash<QString, QString> parseEnvironmentLines(const QString& raw);

  /// @brief Serializes @p envMap into deterministically sorted `KEY=VALUE` lines.
  static QString serializeEnvironmentMap(const QHash<QString, QString>& envMap);

  /// @brief Applies workspace `environmentVariables` onto @p baseEnv only when @p workspaceTrusted is true.
  static QProcessEnvironment buildEffectiveProcessEnvironment(
      const QProcessEnvironment& baseEnv,
      const QString& rawWorkspaceEnv,
      bool workspaceTrusted,
      bool* outBlockedUntrustedEnv = nullptr);

  /// @brief Returns default `before_launch` steps for @p providerId (`Build` for compiled targets, empty for attach/remote).
  [[nodiscard]] static QVector<LaunchBeforeStep> defaultBeforeLaunchStepsForProvider(const QString& providerId);

  /// @brief Loads all launch profiles for @p workspacePath, migrating legacy settings if absent.
  QList<LaunchConfiguration> loadForWorkspace(const QString& workspacePath) const;

  /// @brief Atomically persists @p configs and @p activeId to `.gridlock/settings.toml`, preserving unknown tables.
  bool saveForWorkspace(const QString& workspacePath,
                        const QList<LaunchConfiguration>& configs,
                        const QString& activeId = QString()) const;

  /// @brief Returns the persisted active launch profile ID for @p workspacePath (empty if unset).
  QString activeConfigId(const QString& workspacePath) const;

  /// @brief Activates @p configId for @p workspacePath and mirrors it into @ref ConfigManager project settings.
  bool setActiveConfigId(const QString& workspacePath, const QString& configId) const;

  /// @brief Returns the active @ref LaunchConfiguration for @p workspacePath, or a migrated default.
  LaunchConfiguration activeConfig(const QString& workspacePath) const;

 private:
  LaunchConfigManager() = default;
  void syncProjectSettingsFromConfig(const QString& workspacePath,
                                     const LaunchConfiguration& cfg) const;
};

}  // namespace gridlock::core
