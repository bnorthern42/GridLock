/**
 * @file GitRepoLocator.hpp
 * @brief Shared non-blocking Git repository detection, `.git/info/exclude` resolution,
 *        and `git clone` destination safety validation.
 */

#pragma once

#include <QString>

namespace gridlock::core::git {

/** @brief Resolved Git repository metadata discovered by walking upward from a path. */
struct GitRepoInfo {
  bool valid = false;
  QString workTreeRoot;    ///< Top-level working tree directory containing `.git`.
  QString gitDir;          ///< Resolved `.git` directory (follows `gitdir:` file for worktrees/submodules).
  QString commonGitDir;    ///< Resolved common Git directory (follows `commondir` for linked worktrees).
  QString infoExcludePath; ///< Resolved `<commonGitDir>/info/exclude` file path.
};

/** @brief Result of validating a proposed `git clone` destination directory. */
struct CloneDestinationCheck {
  bool hasConflict = false;
  bool insideExistingRepo = false;
  bool targetNonEmpty = false;
  QString existingRepoRoot;
  QString targetPath;
  QString reason;
};

/**
 * @class GitRepoLocator
 * @brief Stateless filesystem helper unifying Git repository discovery across Preferences,
 *        `File`/`VCS` Init Repository gating, Git dock state, and Clone Repository validation.
 */
class GitRepoLocator {
 public:
  /**
   * @brief Walks upward from @p startPath (directory or file) to locate an enclosing `.git`
   *        directory or `.git` file (`gitdir: <path>`) and resolves `info/exclude`.
   */
  [[nodiscard]] static GitRepoInfo locate(const QString& startPath);

  /** @brief Returns true when @p path is at or inside a Git repository worktree. */
  [[nodiscard]] static bool isInsideRepository(const QString& path);

  /** @brief Returns the enclosing repository worktree root, or empty string if none. */
  [[nodiscard]] static QString findWorkTreeRoot(const QString& path);

  /** @brief Returns the resolved `<commonGitDir>/info/exclude` path, or empty string if none. */
  [[nodiscard]] static QString resolveInfoExcludePath(const QString& path);

  /**
   * @brief Checks whether cloning into @p destPath would nest inside an existing Git repository
   *        or collide with a non-empty directory / existing file.
   */
  [[nodiscard]] static CloneDestinationCheck checkCloneDestination(
      const QString& destPath, const QString& repoUrl = QString());
};

}  // namespace gridlock::core::git
