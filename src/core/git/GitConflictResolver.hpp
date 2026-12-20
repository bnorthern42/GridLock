/**
 * @file GitConflictResolver.hpp
 * @brief Deterministic parser and resolver for Git merge conflict markers (2-way and diff3).
 */

#pragma once

#include <QString>
#include <QVector>
#include <cstdint>

namespace gridlock::core::git {

/** @brief Represents one conflict block delimited by `<<<<<<<`, optional `|||||||`, `=======`, and `>>>>>>>`. */
struct GitConflictBlock {
  int startLine = 0;
  int baseLine = -1;
  int sepLine = -1;
  int endLine = -1;
  QString oursLabel;
  QString baseLabel;
  QString theirsLabel;
  QString oursContent;
  QString baseContent;
  QString theirsContent;
};

/** @brief Resolution strategy for a single conflict block or an entire conflicted file. */
enum class ConflictChoice : uint8_t {
  AcceptOurs,
  AcceptTheirs,
  AcceptBoth,
};

/**
 * @class GitConflictResolver
 * @brief Stateless helpers for detecting unmerged porcelain codes, merge state, parsing conflict
 *        hunks (including diff3 base sections), and writing atomic resolved file contents.
 */
class GitConflictResolver {
 public:
  /** @brief Returns true if a 2-char `git status --porcelain` code represents an unmerged conflict. */
  [[nodiscard]] static bool isConflictedPorcelainCode(const QString& xy);

  /** @brief Resolves the `.git` directory for a repo or worktree without spawning git. */
  [[nodiscard]] static QString resolveGitDir(const QString& repoRoot);

  /** @brief Returns true if `<gitDir>/MERGE_HEAD` exists (a merge is currently in progress). */
  [[nodiscard]] static bool isMergeInProgress(const QString& repoRoot);

  /** @brief Extracts all well-formed conflict blocks from @p text (supports 2-way and diff3). */
  [[nodiscard]] static QVector<GitConflictBlock> parseConflicts(const QString& text);

  /** @brief Returns true if any conflict marker line (`<<<<<<<`, `=======`, `>>>>>>>`) exists in @p text. */
  [[nodiscard]] static bool hasConflictMarkers(const QString& text);

  /** @brief Resolves the conflict block at @p conflictIndex using @p choice, preserving line endings. */
  [[nodiscard]] static QString resolveConflictAt(const QString& text,
                                                 int conflictIndex,
                                                 ConflictChoice choice);

  /** @brief Resolves every conflict block in @p text using @p choice, preserving line endings. */
  [[nodiscard]] static QString resolveAllConflicts(const QString& text, ConflictChoice choice);

  /** @brief Atomically writes @p content as UTF-8 to @p absPath using QSaveFile. */
  static bool writeResolvedFile(const QString& absPath,
                                const QString& content,
                                QString* errorOut = nullptr);
};

}  // namespace gridlock::core::git
