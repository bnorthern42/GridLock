/// @file WorkspaceGitBranchProbe.hpp
/// @brief Lightweight, non-blocking workspace VCS branch probe for the bottom status bar.
/// @par Supported VCS Backends
/// Resolves active workspace repository status directly from metadata directories without blocking the
/// GUI thread, supporting Git (`.git`), Jujutsu (`.jj`), Mercurial (`.hg`), Perforce
/// (`P4CONFIG`/`.p4config`), Subversion (`.svn`), Sapling (`.sl`), Fossil (`.fslckout`/`_FOSSIL_`),
/// Pijul (`.pijul`), Plastic SCM (`.plastic`), and Darcs (`_darcs`).

#pragma once

#include <QFileSystemWatcher>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>

#include "../process/ProcessTypes.hpp"
#include "../process/TrustedProcessRunner.hpp"

#include <memory>

namespace gridlock::core::utils {

/// @brief Resolved VCS metadata snapshot for a workspace directory.
struct GitBranchSnapshot {
  /// @brief True when the workspace resides inside a recognized VCS repository.
  bool inGitRepo = false;
  /// @brief True when Git `HEAD` points directly to a commit SHA rather than a symbolic ref.
  bool detachedHead = false;
  /// @brief True when asynchronous status probing detected uncommitted working-tree edits.
  bool dirty = false;
  /// @brief Short VCS tag (`GIT`, `JJ`, `HG`, `P4`, `SVN`, `SL`, `FOSSIL`, `PIJUL`, `PLASTIC`, `DARCS`).
  QString vcsKind;
  /// @brief Active branch, bookmark, or channel name (for example `main`, `feature/x`, `@a1b2c3d`).
  QString branchName;
  /// @brief Resolved VCS metadata directory path (for example `.git`, `.hg`, `.jj`).
  QString gitDir;
  /// @brief Primary watched metadata file path (for example `.git/HEAD`, `.hg/branch`).
  QString headFilePath;
  /// @brief Optional loose ref file path watched for branch tip updates.
  QString refFilePath;
};

/// @brief Non-blocking workspace VCS branch and dirty-state monitor for the status bar.
/// @par Async Probing & Teardown
/// Resolves metadata synchronously via zero-fork directory walking (`inspectDirectory()`), debounces
/// `QFileSystemWatcher` notifications, and runs optional dirty-state CLI checks asynchronously with
/// a monotonic `m_generation` token and timeout kill guard. Terminates and reaps any in-flight
/// child `QProcess` in its destructor.
class WorkspaceGitBranchProbe : public QObject {
  Q_OBJECT

 public:
  /// @brief Constructs a disabled-until-rooted VCS probe owned by `parent`.
  /// @param parent Optional Qt parent object.
  explicit WorkspaceGitBranchProbe(QObject* parent = nullptr);

  /// @brief Terminates any active dirty-state subprocess before destruction.
  ~WorkspaceGitBranchProbe() override;

  /// @brief Synchronously resolves VCS metadata by walking upward from `startPath` (zero-fork).
  /// @param startPath Workspace directory or file path.
  /// @returns Populated `GitBranchSnapshot` (with `inGitRepo == false` outside supported VCS repos).
  static GitBranchSnapshot inspectDirectory(const QString& startPath);

  /// @brief Enables or disables VCS probing and status badge output (Preferences toggle).
  /// @param enabled True to enable probing.
  void setEnabled(bool enabled);

  /// @brief Returns true when VCS status probing is enabled.
  bool isEnabled() const noexcept { return m_enabled; }

  /// @brief Sets an optional custom VCS CLI executable path (empty = auto-detect on `PATH`).
  /// @param executablePath Custom CLI path or empty string.
  void setVcsExecutablePath(const QString& executablePath);

  /// @brief Returns the configured custom VCS CLI executable path.
  QString vcsExecutablePath() const { return m_vcsExecutablePath; }

  /// @brief Updates the active workspace root, refreshes metadata immediately, and re-arms watches.
  /// @param workspaceRoot Root workspace directory path.
  void setWorkspaceRoot(const QString& workspaceRoot);

  /// @brief Re-reads VCS metadata, updates watcher paths, and schedules an async CLI check if applicable.
  void refresh();

  /// @brief Returns the active workspace root path.
  QString workspaceRoot() const { return m_workspaceRoot; }

  /// @brief Returns true when enabled and the current workspace resides inside a supported VCS repository.
  bool isInGitRepo() const noexcept { return m_enabled && m_snapshot.inGitRepo; }

  /// @brief Returns formatted branch/bookmark display (`<branch>` or `<branch>*`), or empty when disabled/outside repo.
  QString currentBranchDisplay() const;

  /// @brief Returns full status-bar badge text (`<VCS>: <branch>`), or empty when disabled/outside repo.
  QString currentStatusBadgeText() const;

  /// @brief Returns the latest resolved `GitBranchSnapshot`.
  GitBranchSnapshot snapshot() const { return m_snapshot; }

 signals:
  /// @brief Emitted whenever the resolved branch display string or repository membership changes.
  /// @param branchDisplay Formatted branch string.
  /// @param inGitRepo True if inside a supported VCS repository.
  void branchChanged(const QString& branchDisplay, bool inGitRepo);

 private:
  void rebuildWatches();
  void startAsyncVcsCheck();
  void cancelAsyncDirtyCheck();
  void emitIfChanged(bool force = false);
  QString resolveCliExecutable(const QString& defaultBinary) const;

  bool m_enabled = true;
  QString m_vcsExecutablePath;
  QString m_workspaceRoot;
  GitBranchSnapshot m_snapshot;
  QString m_lastEmittedDisplay;
  QString m_lastEmittedKind;
  bool m_lastEmittedInRepo = false;
  bool m_hasEmittedOnce = false;
  quint64 m_generation = 0;

  QFileSystemWatcher* m_watcher = nullptr;
  QTimer* m_debounceTimer = nullptr;
  std::unique_ptr<process::TrustedProcessRunner> m_runner;
  std::shared_ptr<process::ProcessHandle> m_statusHandle;
};

}  // namespace gridlock::core::utils
