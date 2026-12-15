/**
 * @file GitGutterWorker.hpp
 * @brief Async Git diff hunk parser, `git blame --porcelain` parser, atomic hunk-revert edit builder,
 *        and deterministic non-overlapping gutter lane geometry.
 */

#pragma once

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "../editor/BufferEngine.hpp"

namespace gridlock::core::git {

enum class GitDiffKind : uint8_t {
  Added = 0,
  Modified = 1,
  Deleted = 2,
};

struct GitDiffHunk {
  GitDiffKind kind = GitDiffKind::Modified;
  int startLine = 1;     ///< 1-based new-file start line.
  int lineCount = 0;     ///< Number of new-file lines covered by this hunk.
  int oldStartLine = 1;  ///< 1-based old-file (`HEAD`) start line.
  int oldLineCount = 0;  ///< Number of old-file lines replaced/deleted.
  QStringList oldLines;  ///< Original `HEAD` lines (without leading `-`).
  QStringList newLines;  ///< Current buffer lines (without leading `+`).
};

struct GitBlameLine {
  int lineOneBased = 1;
  QString fullHash;
  QString shortHash;
  QString author;
  QString authorLastName;
  qint64 authorTime = 0;
  QString formattedDate;  ///< Compact `MM/DD/YY` date.
  QString summary;
  int ageBucket = 0;  ///< 0 (oldest/muted) .. 4 (most recent/accent).
};

struct AtomicRevertEdit {
  size_t startByte = 0;
  size_t deleteBytes = 0;
  std::string insertText;
  bool valid = false;
};

struct GutterLaneGeometry {
  int blameLeft = 0;
  int blameWidth = 0;
  int iconLeft = 0;
  int iconWidth = 0;
  int rankLeft = 0;
  int rankWidth = 0;
  int lineNumLeft = 0;
  int lineNumWidth = 0;
  int foldLeft = 0;
  int foldWidth = 0;
  int diffLeft = 0;
  int diffWidth = 3;
  int totalWidth = 0;
};

class GitGutterWorker {
 public:
  /// @brief Computes deterministic non-overlapping horizontal gutter lanes from left to right.
  [[nodiscard]] static GutterLaneGeometry computeGutterLaneGeometry(
      bool blameEnabled,
      int blameCharAdvance,
      int digitAdvance,
      int digits,
      int iconLaneW,
      int rankLaneW,
      int foldLaneW) noexcept;

  /// @brief Parses `git diff -U0` unified diff output into structured hunks with original `HEAD` lines.
  [[nodiscard]] static QVector<GitDiffHunk> parseUnifiedDiffHunks(const QString& unifiedDiff);

  /// @brief Computes the exact byte-range replacement to atomically revert `hunk` in `engine`.
  [[nodiscard]] static AtomicRevertEdit computeRevertHunkEdit(
      const editor::BufferEngine& engine,
      const GitDiffHunk& hunk);

  /// @brief Parses `git blame --porcelain` output into per-line commit metadata with recency buckets.
  [[nodiscard]] static QHash<int, GitBlameLine> parseBlamePorcelain(
      const QString& porcelainOutput,
      qint64 nowEpochSec = 0);

  /// @brief Runs `git blame --porcelain HEAD -- <file>` synchronously (call from worker thread).
  [[nodiscard]] static QHash<int, GitBlameLine> runGitBlameSync(const QString& filePath);

  /// @brief Resolves single-line blame metadata via `git blame --porcelain -L <line>,<line>` (call from worker thread).
  [[nodiscard]] static std::optional<GitBlameLine> runGitBlameLineSync(const QString& filePath,
                                                                       int lineOneBased);

  /// @brief Stages `filePath` via `git add -- <file>` synchronously (call from worker thread).
  [[nodiscard]] static bool stageFileSync(const QString& filePath, QString* errorOut = nullptr);

  /// @brief Fast non-process check whether `filePath` resides inside a Git repository (`.git` dir or file).
  [[nodiscard]] static bool isFileInGitRepo(const QString& filePath);
};

}  // namespace gridlock::core::git
