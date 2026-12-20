/**
 * @file GitPowerOpsTypes.hpp
 * @brief Data types for async GitPowerOpsService operations (bisect, worktree, reflog, stash, extras).
 */

#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>

namespace gridlock::core::git {

/** @brief Result envelope emitted by every async GitPowerOpsService operation. */
struct GitOpResult {
  uint64_t requestId = 0;
  bool ok = false;
  int exitCode = -1;
  QString op;
  QString stdoutText;
  QString stderrText;
  QString errorMessage;
};

/** @brief Live state of a `git bisect` session. */
struct GitBisectState {
  bool active = false;
  QString currentHead;
  int remainingCommits = -1;
  int stepsRemaining = -1;
  QString summary;
};

/** @brief Parsed entry from `git worktree list --porcelain`. */
struct GitWorktreeEntry {
  QString path;
  QString headHash;
  QString branch;
  bool bare = false;
  bool detached = false;
  bool locked = false;
  QString lockReason;
  bool prunable = false;
};

/** @brief Parsed entry from `git reflog`. */
struct GitReflogEntry {
  QString selector;
  QString hash;
  QString shortHash;
  QString action;
  QString subject;
  QString dateIso;
};

/** @brief Parsed entry from `git stash list`. */
struct GitStashEntry {
  QString selector;
  QString hash;
  QString branch;
  QString summary;
  QString dateIso;
};

/** @brief Commit signature verification summary parsed from `%G?` and `%GS`. */
struct GitSignatureInfo {
  QString commitHash;
  QChar statusCode = QLatin1Char('N');  ///< G, B, U, X, Y, R, E, N.
  QString signer;
  bool valid = false;
};

/** @brief Parsed entry from `git submodule status`. */
struct GitSubmoduleEntry {
  QChar statusChar = QLatin1Char(' ');  ///< ' ', '-', '+', or 'U'.
  QString commitHash;
  QString path;
  QString describe;
};

/** @brief Git LFS availability and tracked patterns in a repository. */
struct GitLfsStatus {
  bool available = false;
  QString version;
  QStringList trackedPatterns;
};

}  // namespace gridlock::core::git
