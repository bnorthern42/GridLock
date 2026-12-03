/**
 * @file WorkspaceGitBranchProbe.hpp
 * @brief Lightweight, non-blocking workspace VCS branch probe for the bottom status bar.
 *
 * Resolves active workspace repository status directly from metadata directories without
 * blocking the GUI thread, supporting Git (`.git`), Jujutsu (`.jj`), Mercurial (`.hg`),
 * Perforce (`P4CONFIG`/`.p4config`), Subversion (`.svn`), Sapling (`.sl`), Fossil
 * (`.fslckout`/`_FOSSIL_`), Pijul (`.pijul`), Plastic SCM (`.plastic`), and Darcs (`_darcs`).
 * Supports Preferences toggle (`setEnabled`) and optional custom VCS CLI path (`setVcsExecutablePath`).
 */

#pragma once

#include <QFileSystemWatcher>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QString>
#include <QTimer>

namespace gridlock::core::utils {

/**
 * @struct GitBranchSnapshot
 * @brief Snapshot of resolved VCS repository metadata for a workspace path.
 */
struct GitBranchSnapshot {
    bool inGitRepo = false; ///< True when inside any supported VCS repository (Git, jj, hg, p4, svn, sl, fossil, pijul, cm, darcs).
    bool detachedHead = false;
    bool dirty = false;
    QString vcsKind;      ///< Short VCS tag: `GIT`, `JJ`, `HG`, `P4`, `SVN`, `SL`, `FOSSIL`, `PIJUL`, `PLASTIC`, `DARCS`.
    QString branchName;   ///< Active branch/bookmark/channel name (`main`, `feature/x`, `@a1b2c3d`, `default`, etc.).
    QString gitDir;       ///< Resolved VCS metadata directory path (e.g. `.git`, `.hg`, `.jj`).
    QString headFilePath; ///< Resolved primary watched metadata file (e.g. `.git/HEAD`, `.hg/branch`).
    QString refFilePath;  ///< Optional loose ref file path (e.g. `.git/refs/heads/...`).
};

/**
 * @class WorkspaceGitBranchProbe
 * @brief Watches the active workspace's VCS metadata and emits branch updates non-blockingly.
 */
class WorkspaceGitBranchProbe : public QObject {
    Q_OBJECT

public:
    explicit WorkspaceGitBranchProbe(QObject* parent = nullptr);
    ~WorkspaceGitBranchProbe() override;

    /**
     * @brief Synchronously resolves VCS metadata by walking upward from @p startPath (zero-fork).
     * @param startPath Workspace directory or file path.
     * @return Populated GitBranchSnapshot (with `inGitRepo == false` outside supported VCS repos).
     */
    static GitBranchSnapshot inspectDirectory(const QString& startPath);

    /** @brief Enables or disables VCS probing and status badge output (Preferences toggle). */
    void setEnabled(bool enabled);

    /** @brief Returns true when VCS status probing is enabled. */
    bool isEnabled() const noexcept { return m_enabled; }

    /** @brief Sets an optional custom VCS CLI executable path (empty = auto-detect on PATH). */
    void setVcsExecutablePath(const QString& executablePath);

    /** @brief Returns the configured custom VCS CLI executable path. */
    QString vcsExecutablePath() const { return m_vcsExecutablePath; }

    /** @brief Updates the active workspace root, refreshes metadata immediately, and re-arms watches. */
    void setWorkspaceRoot(const QString& workspaceRoot);

    /** @brief Re-reads VCS metadata, updates watcher paths, and schedules an async CLI check if applicable. */
    void refresh();

    /** @brief Returns the active workspace root path. */
    QString workspaceRoot() const { return m_workspaceRoot; }

    /** @brief Returns true when enabled and the current workspace resides inside a supported VCS repository. */
    bool isInGitRepo() const noexcept { return m_enabled && m_snapshot.inGitRepo; }

    /** @brief Returns formatted branch/bookmark display (`<branch>` or `<branch>*`), or empty when disabled/outside repo. */
    QString currentBranchDisplay() const;

    /** @brief Returns full status-bar badge text (`<VCS>: <branch>`), or empty when disabled/outside repo. */
    QString currentStatusBadgeText() const;

    /** @brief Returns the latest resolved GitBranchSnapshot. */
    GitBranchSnapshot snapshot() const { return m_snapshot; }

signals:
    /** @brief Emitted whenever the resolved branch display string or repository membership changes. */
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
    QTimer* m_procTimeoutTimer = nullptr;
    QPointer<QProcess> m_statusProc;
};

}  // namespace gridlock::core::utils
