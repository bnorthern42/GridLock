// Asynchronous multi-forge Git repository clone, manifest sync, build
// detection, and atomic plugin installer.
//
// Supports GitHub, GitLab (including nested subgroups), Codeberg, Gitea, and
// custom self-hosted `https://` or `git@` Git repositories (plus `file://` in
// tests), clones into isolated temporary staging directories without shell
// interpolation, builds via Meson, CMake, Make, or direct C99/C++23
// compilation (or copies Lua-only plugins without a compiler), updates
// `plugins.toml` and `plugins-lock.toml`, and runs manifest sync.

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

// Target Git forge preset used when resolving unprefixed `owner/repo`
// shorthand strings.
enum class GitForgeHost : uint8_t {
  // Resolves `<owner>/<repo>` to `https://github.com/<owner>/<repo>.git`.
  GitHub = 0,
  // Resolves `<group>[/<sub...>]/<repo>` to `https://gitlab.com/<path>.git`.
  GitLab = 1,
  // Resolves `<owner>/<repo>` to `https://codeberg.org/<owner>/<repo>.git`.
  Codeberg = 2,
  // Requires an explicit `https://`, `git@`, `file://`, or forge-prefixed URL.
  CustomUrl = 3
};

// Final outcome and parsed compiler diagnostics for an asynchronous plugin
// build or manifest sync run.
struct PluginBuildResult {
  // True when all requested clone, build, and install operations succeeded.
  bool success = false;
  // Canonical or absolute path to the most recently installed plugin artifact.
  QString installedPath;
  // Aggregated compiler diagnostic lines matching `warning:`.
  QStringList warnings;
  // Aggregated compiler, linker, git, or validation error lines.
  QStringList errors;
  // Complete combined stdout/stderr build transcript.
  QString fullCompilerLog;
  // Resolved 40-character HEAD commit SHA for the latest git build, if any.
  QString commitSha;
  // Number of plugin artifacts compiled or copied in this run.
  int installedCount = 0;
  // True when at least one installed binary's SHA-256 changed on disk.
  bool anyBinaryChanged = false;
};

// Target specification for re-cloning and rebuilding an installed Git-backed
// plugin in place.
struct PluginUpdateTarget {
  // Discovered plugin ID (`LoadedPluginInfo::id`).
  QString pluginId;
  // Canonical or forge-prefixed Git repository source.
  QString gitRepo;
  // Optional branch, tag, or commit SHA (empty resolves default HEAD).
  QString gitRef;
  // Build mode (`"auto"`, `"meson"`, `"cmake"`, `"make"`, or `"single"`).
  QString buildSystem = QStringLiteral("auto");
  // Existing scope (`UserGlobal` or `Workspace`).
  PluginScope scope = PluginScope::UserGlobal;
  // Existing destination directory containing the binary.
  QString installDir;
  // Existing `.so`, `.dylib`, or `.dll` filename to replace atomically.
  QString existingBinaryName;
  // Whether to refresh workspace SHA-256 trust when previously approved.
  bool preserveWorkspaceTrust = true;
};

// Drives shell-free `QProcess` pipelines to clone, compile, lock, and
// atomically install native C99 ABI and Lua-only plugins.
//
// `PluginInstaller` executes one asynchronous pipeline at a time on the Qt
// event loop (`m_running`) and queues multi-plugin manifest syncs or batch
// updates through `m_syncQueue`. All staging happens inside an RAII
// `QTemporaryDir`, and installed artifacts are atomically renamed into the
// target plugin directory so partial writes are never loaded.
class PluginInstaller : public QObject {
  Q_OBJECT

 public:
  // Constructs an idle installer owned by `parent`.
  explicit PluginInstaller(QObject* parent = nullptr);

  // Terminates any active build subprocess and removes temporary staging files.
  ~PluginInstaller() override;

  // Validates and normalizes forge-prefixed (`github:`, `gitlab:`,
  // `codeberg:`), unprefixed shorthand, or full `https://`/`git@` URLs.
  //
  // Rejects argument-injection and path-traversal inputs, populating
  // `normalizedOut`, `repoSlugOut`, and `errorOut` when non-null.
  static bool normalizeAndValidateUrl(const QString& input,
                                      GitForgeHost defaultForge = GitForgeHost::GitHub,
                                      QString* normalizedOut = nullptr,
                                      QString* repoSlugOut = nullptr,
                                      QString* errorOut = nullptr);

  // Convenience overload resolving unprefixed shorthand against
  // `GitForgeHost::GitHub`.
  static bool normalizeAndValidateUrl(const QString& input,
                                      QString* normalizedOut,
                                      QString* repoSlugOut = nullptr,
                                      QString* errorOut = nullptr);

  // Backward-compatible alias forwarding to `normalizeAndValidateUrl()`.
  static bool validateGitHubUrl(const QString& rawUrl,
                                QString* normalizedOut = nullptr,
                                QString* repoSlugOut = nullptr,
                                QString* errorOut = nullptr);

  // Validates an optional git branch, tag, or commit SHA and rejects leading
  // `-` flag injection.
  static bool validateGitRef(const QString& rawRef, QString* errorOut = nullptr);

  // Resolves the local filesystem directory containing `gridlock/plugin_api.h`.
  static QString resolveGridLockIncludeDir();

  // Returns true while a clone, build, or manifest sync pipeline is executing.
  bool isRunning() const noexcept { return m_running; }

  // Starts an asynchronous clone, build, and atomic install pipeline for
  // `repoSpec` at optional `gitRef` into `scope`.
  //
  // When `recordInManifest` is true, updates the corresponding `plugins.toml`
  // on success. Returns false if another pipeline is active or validation
  // fails.
  bool startInstallFromGit(const QString& repoSpec,
                           const QString& gitRef,
                           PluginScope scope,
                           GitForgeHost defaultForge = GitForgeHost::GitHub,
                           const QString& targetDirOverride = QString(),
                           bool recordInManifest = true,
                           const QString& buildMode = QStringLiteral("auto"));

  // Starts an install pipeline defaulting unprefixed shorthand to
  // `GitForgeHost::GitHub`.
  bool startInstallFromGitHub(const QString& repoUrl,
                              const QString& gitRef,
                              PluginScope scope,
                              const QString& targetDirOverride = QString(),
                              bool recordInManifest = true,
                              const QString& buildMode = QStringLiteral("auto"));

  // Synchronizes declared `[[plugins]]` from `userManifestPath` (and
  // `workspaceManifestPath` when `scope` is `PluginScope::Workspace`), cloning
  // and building missing or outdated entries.
  bool syncFromManifests(const QString& userManifestPath,
                         const QString& workspaceManifestPath,
                         PluginScope scope = PluginScope::UserGlobal);

  // Sequentially re-clones and rebuilds `targets` into their existing scopes.
  bool startUpdatePlugins(const QVector<PluginUpdateTarget>& targets);

  // Compiles and atomically installs a plugin directly from local `sourceDir`.
  bool startBuildFromSourceDirectory(const QString& sourceDir,
                                     PluginScope scope,
                                     const QString& targetDirOverride = QString());

  // Cancels the active subprocess and cleans up temporary staging state.
  void cancelInstall();

 signals:
  // Emitted whenever a new pipeline stage begins (for example cloning,
  // configuring, or compiling).
  void stepStarted(const QString& description);

  // Emitted incrementally as stdout/stderr text arrives from `git` or build
  // tools.
  void logOutputReceived(const QString& textChunk);

  // Emitted once when the single install or batch manifest sync completes,
  // fails, or is cancelled.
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
