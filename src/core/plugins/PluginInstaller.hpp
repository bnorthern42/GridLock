/// @file PluginInstaller.hpp
/// @brief Asynchronous multi-forge Git repository clone, manifest sync, build detection, and atomic plugin installer.

#pragma once

#include "loader/PluginManager.hpp"

#include <cstdint>
#include <memory>

#include <QObject>
#include <QProcess>
#include <QQueue>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QVector>

namespace gridlock::core::plugins {

/// @brief Target Git forge preset used when resolving unprefixed `owner/repo` shorthand strings.
enum class GitForgeHost : uint8_t {
  /// @brief Resolves `<owner>/<repo>` to `https://github.com/<owner>/<repo>.git`.
  GitHub = 0,
  /// @brief Resolves `<group>[/<sub...>]/<repo>` to `https://gitlab.com/<path>.git`.
  GitLab = 1,
  /// @brief Resolves `<owner>/<repo>` to `https://codeberg.org/<owner>/<repo>.git`.
  Codeberg = 2,
  /// @brief Requires an explicit `https://`, `git@`, `file://`, or forge-prefixed URL.
  CustomUrl = 3
};

/// @brief Final outcome and parsed compiler diagnostics for an asynchronous plugin build or manifest sync run.
struct PluginBuildResult {
  /// @brief True when all requested clone, build, and install operations succeeded.
  bool success = false;
  /// @brief Canonical or absolute path to the most recently installed plugin artifact.
  QString installedPath;
  /// @brief Aggregated compiler diagnostic lines matching `warning:`.
  QStringList warnings;
  /// @brief Aggregated compiler, linker, git, or validation error lines.
  QStringList errors;
  /// @brief Complete combined stdout/stderr build transcript.
  QString fullCompilerLog;
  /// @brief Resolved 40-character HEAD commit SHA for the latest git build, if any.
  QString commitSha;
  /// @brief Number of plugin artifacts compiled or copied in this run.
  int installedCount = 0;
  /// @brief True when at least one installed binary's SHA-256 changed on disk.
  bool anyBinaryChanged = false;
};

/// @brief Target specification for re-cloning and rebuilding an installed Git-backed plugin in place.
struct PluginUpdateTarget {
  /// @brief Discovered plugin ID (`LoadedPluginInfo::id`).
  QString pluginId;
  /// @brief Canonical or forge-prefixed Git repository source.
  QString gitRepo;
  /// @brief Optional branch, tag, or commit SHA (empty resolves default HEAD).
  QString gitRef;
  /// @brief Build mode (`"auto"`, `"meson"`, `"cmake"`, `"make"`, or `"single"`).
  QString buildSystem = QStringLiteral("auto");
  /// @brief Existing scope (`UserGlobal` or `Workspace`).
  PluginScope scope = PluginScope::UserGlobal;
  /// @brief Existing destination directory containing the binary.
  QString installDir;
  /// @brief Existing `.so`, `.dylib`, or `.dll` filename to replace atomically.
  QString existingBinaryName;
  /// @brief Whether to refresh workspace SHA-256 trust when previously approved.
  bool preserveWorkspaceTrust = true;
};

/// @brief Drives shell-free `QProcess` pipelines to clone, compile, lock, and atomically install native C99 ABI and Lua-only plugins.
/// @par Pipeline & Atomicity
/// `PluginInstaller` executes one asynchronous pipeline at a time on the Qt event loop (`m_running`)
/// and queues multi-plugin manifest syncs or batch updates through `m_syncQueue`. All staging happens
/// inside an RAII `QTemporaryDir`, and installed artifacts are atomically renamed into the target
/// plugin directory so partial writes are never loaded.
class PluginInstaller : public QObject {
  Q_OBJECT

 public:
  /// @brief Constructs an idle installer owned by `parent`.
  /// @param parent Optional Qt parent object.
  explicit PluginInstaller(QObject* parent = nullptr);

  /// @brief Terminates any active build subprocess and removes temporary staging files.
  ~PluginInstaller() override;

  /// @brief Validates and normalizes forge-prefixed (`github:`, `gitlab:`, `codeberg:`), unprefixed shorthand, or full URLs.
  /// @par Security
  /// Rejects argument-injection and path-traversal inputs before any `git` invocation.
  /// @param input Raw user repository spec or URL.
  /// @param defaultForge Default Git forge preset for unprefixed shorthand.
  /// @param normalizedOut Optional output receiving the validated clone URL.
  /// @param repoSlugOut Optional output receiving the repository slug.
  /// @param errorOut Optional output receiving a validation error description.
  /// @returns True when `input` is valid and normalized cleanly.
  static bool normalizeAndValidateUrl(const QString& input,
                                      GitForgeHost defaultForge = GitForgeHost::GitHub,
                                      QString* normalizedOut = nullptr,
                                      QString* repoSlugOut = nullptr,
                                      QString* errorOut = nullptr);

  /// @brief Convenience overload resolving unprefixed shorthand against `GitForgeHost::GitHub`.
  /// @param input Raw user repository spec or URL.
  /// @param normalizedOut Output receiving the validated clone URL.
  /// @param repoSlugOut Optional output receiving the repository slug.
  /// @param errorOut Optional output receiving a validation error description.
  /// @returns True when `input` is valid and normalized cleanly.
  static bool normalizeAndValidateUrl(const QString& input,
                                      QString* normalizedOut,
                                      QString* repoSlugOut = nullptr,
                                      QString* errorOut = nullptr);

  /// @brief Backward-compatible alias forwarding to `normalizeAndValidateUrl()`.
  /// @param rawUrl Raw repository URL or shorthand.
  /// @param normalizedOut Optional output receiving the validated clone URL.
  /// @param repoSlugOut Optional output receiving the repository slug.
  /// @param errorOut Optional output receiving a validation error description.
  /// @returns True when valid.
  static bool validateGitHubUrl(const QString& rawUrl,
                                QString* normalizedOut = nullptr,
                                QString* repoSlugOut = nullptr,
                                QString* errorOut = nullptr);

  /// @brief Validates an optional git branch, tag, or commit SHA and rejects leading `-` flag injection.
  /// @param rawRef User-supplied git ref string.
  /// @param errorOut Optional output receiving a validation error description.
  /// @returns True if `rawRef` is empty or safe to pass to `git`.
  static bool validateGitRef(const QString& rawRef, QString* errorOut = nullptr);

  /// @brief Resolves the local filesystem directory containing `gridlock/plugin_api.h`.
  /// @returns Absolute path to the GridLock plugin ABI include root.
  static QString resolveGridLockIncludeDir();

  /// @brief Returns true while a clone, build, or manifest sync pipeline is executing.
  /// @returns True if an asynchronous install pipeline is running.
  bool isRunning() const noexcept { return m_running; }

  /// @brief Overrides the per-step process timeout in milliseconds (default 120000 ms).
  void setStepTimeoutMs(int timeoutMs) noexcept { m_stepTimeoutMs = timeoutMs > 0 ? timeoutMs : 120000; }

  /// @brief Starts an asynchronous clone, build, and atomic install pipeline for `repoSpec` at optional `gitRef` into `scope`.
  /// @param repoSpec Repository shorthand or URL.
  /// @param gitRef Optional branch, tag, or commit SHA.
  /// @param scope Target installation scope (`UserGlobal` or `Workspace`).
  /// @param defaultForge Default Git forge for unprefixed shorthand.
  /// @param targetDirOverride Optional destination directory override for tests.
  /// @param recordInManifest When true, updates the corresponding `plugins.toml` on success.
  /// @param buildMode Build mode (`"auto"`, `"meson"`, `"cmake"`, `"make"`, or `"single"`).
  /// @returns False if another pipeline is active or validation fails.
  bool startInstallFromGit(const QString& repoSpec,
                           const QString& gitRef,
                           PluginScope scope,
                           GitForgeHost defaultForge = GitForgeHost::GitHub,
                           const QString& targetDirOverride = QString(),
                           bool recordInManifest = true,
                           const QString& buildMode = QStringLiteral("auto"));

  /// @brief Starts an install pipeline defaulting unprefixed shorthand to `GitForgeHost::GitHub`.
  /// @param repoUrl Repository shorthand or URL.
  /// @param gitRef Optional branch, tag, or commit SHA.
  /// @param scope Target installation scope.
  /// @param targetDirOverride Optional destination directory override.
  /// @param recordInManifest When true, updates `plugins.toml` on success.
  /// @param buildMode Build mode override.
  /// @returns True if the pipeline was started.
  bool startInstallFromGitHub(const QString& repoUrl,
                              const QString& gitRef,
                              PluginScope scope,
                              const QString& targetDirOverride = QString(),
                              bool recordInManifest = true,
                              const QString& buildMode = QStringLiteral("auto"));

  /// @brief Synchronizes declared `[[plugins]]` from manifests, cloning and building missing or outdated entries.
  /// @param userManifestPath Path to user-global `plugins.toml`.
  /// @param workspaceManifestPath Path to workspace `plugins.toml` (used when `scope` is `PluginScope::Workspace`).
  /// @param scope Target scope for synchronization.
  /// @returns True if synchronization started or no work was needed.
  bool syncFromManifests(const QString& userManifestPath,
                         const QString& workspaceManifestPath,
                         PluginScope scope = PluginScope::UserGlobal);

  /// @brief Sequentially re-clones and rebuilds `targets` into their existing scopes.
  /// @param targets List of installed Git-backed plugins to update.
  /// @returns True if the update queue was started.
  bool startUpdatePlugins(const QVector<PluginUpdateTarget>& targets);

  /// @brief Compiles and atomically installs a plugin directly from local `sourceDir`.
  /// @param sourceDir Local plugin source directory.
  /// @param scope Target installation scope.
  /// @param targetDirOverride Optional destination directory override.
  /// @returns True if the build pipeline was started.
  bool startBuildFromSourceDirectory(const QString& sourceDir,
                                     PluginScope scope,
                                     const QString& targetDirOverride = QString());

  /// @brief Cancels the active subprocess and cleans up temporary staging state.
  void cancelInstall();

 signals:
  /// @brief Emitted whenever a new pipeline stage begins (for example cloning, configuring, or compiling).
  /// @param description Human-readable stage description.
  void stepStarted(const QString& description);

  /// @brief Emitted incrementally as stdout/stderr text arrives from `git` or build tools.
  /// @param textChunk Decoded output text chunk.
  void logOutputReceived(const QString& textChunk);

  /// @brief Emitted once when the single install or batch manifest sync completes, fails, or is cancelled.
  /// @param result Aggregated build status, installed path, and diagnostics.
  void installFinished(const gridlock::core::plugins::PluginBuildResult& result);

 private:
  struct BuildStep {
    QString program;
    QStringList args;
    QString workingDir;
    QString description;
  };

  struct SyncTask {
    QString rawRepo;
    QString normalizedUrl;
    QString repoSlug;
    QString gitRef;
    QString buildMode = QStringLiteral("auto");
    PluginScope scope = PluginScope::UserGlobal;
    QString targetDirOverride;
    QString manifestPathToRecord;
    QString existingBinaryName;
    bool preserveWorkspaceTrust = true;
  };

  void resetRunState(bool batchSync);
  void launchNextSyncTask();
  bool enqueueDetectedBuildSteps(const QString& rootDir, const QString& fallbackStem,
                                 const QString& buildMode, QString* errorOut);
  void launchNextStep();
  void handleProcessOutput(const QByteArray& rawBytes);
  void classifyDiagnosticLine(const QString& line);
  void finalizeInstalledArtifacts();
  void finalizeLuaPluginInstall(const QString& sourcePath, bool isSingleFile);
  void handleTaskFailure(const QString& headlineError);
  void cleanupStaging();
  QString resolveTargetInstallDir() const;
  static QString resolveScopeInstallDir(PluginScope scope, const QString& manifestPathHint = QString());

  QProcess* m_process = nullptr;
  int m_stepTimeoutMs = 120000;
  std::unique_ptr<QTemporaryDir> m_stagingDir;
  QString m_clonedRepoDir;
  QString m_activeSourceRoot;
  QString m_repoSlug;
  QString m_buildMode = QStringLiteral("auto");
  QString m_targetDirOverride;
  PluginScope m_scope = PluginScope::UserGlobal;
  SyncTask m_currentTask;
  QQueue<SyncTask> m_syncQueue;
  QQueue<BuildStep> m_pendingSteps;
  QString m_fullLog;
  QString m_partialLine;
  QStringList m_warnings;
  QStringList m_errors;
  QString m_lastInstalledPath;
  QString m_lastCommitSha;
  int m_installedCount = 0;
  bool m_running = false;
  bool m_awaitingClone = false;
  bool m_awaitingRawLuaDownload = false;
  QString m_stagedRawLuaFile;
  bool m_cancelled = false;
  bool m_destroying = false;
  bool m_isBatchSync = false;
  bool m_anySyncError = false;
  bool m_anyBinaryChanged = false;
};

}  // namespace gridlock::core::plugins

Q_DECLARE_METATYPE(gridlock::core::plugins::PluginBuildResult)
