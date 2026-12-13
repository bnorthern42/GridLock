/// @file WorkspaceReplaceEngine.hpp
/// @brief Cancellable multi-file workspace search/replace engine with glob filtering, regex capture expansion, dry-run previews, and atomic `QSaveFile` commits.

#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <chrono>
#include <cstdint>

#include "SearchEverywhereEngine.hpp"

namespace gridlock::core::utils {

/// @brief Single match location and replacement preview within a workspace file.
struct WorkspaceReplaceMatch {
  /// @brief 1-based line number of the match.
  int lineNumber = 1;
  /// @brief 0-based UTF-16 column offset within `lineText`.
  int column = 0;
  /// @brief 0-based character offset from the start of the file buffer.
  int startOffset = 0;
  /// @brief Matched span length in UTF-16 code units.
  int length = 0;
  /// @brief Full source line text containing the match.
  QString lineText;
  /// @brief Exact matched substring.
  QString matchedText;
  /// @brief Evaluated replacement preview (including expanded regex capture groups).
  QString replacementPreview;
  /// @brief Whether this match is selected for inclusion in `WorkspaceReplaceEngine::apply()`.
  bool checked = true;
};

/// @brief Grouped search/replace matches belonging to a single workspace file.
struct WorkspaceReplaceFileResult {
  /// @brief Canonical absolute filesystem path.
  QString absPath;
  /// @brief Workspace-relative display path.
  QString relPath;
  /// @brief Ordered matches found in this file.
  QVector<WorkspaceReplaceMatch> matches;
};

/// @brief Parameters governing multi-file search, glob filtering, bounds, and replacement.
struct WorkspaceReplaceRequest {
  /// @brief Root directory searched recursively (skips ignored VCS/build directories).
  QString workspaceRoot;
  /// @brief Search pattern (literal substring or regular expression per `options`).
  QString query;
  /// @brief Replacement text (supports `$1`/`\1` capture expansion in regex mode).
  QString replacement;
  /// @brief Comma-separated inclusion glob patterns (empty matches all text files).
  QString includeGlobs;
  /// @brief Comma-separated exclusion glob patterns.
  QString excludeGlobs;
  /// @brief Case sensitivity, whole-word, and regex mode flags.
  SearchMatchOptions options;
  /// @brief Hard cap on scanned files per search pass.
  int maxFiles = 2000;
  /// @brief Hard cap on collected match entries per search pass.
  int maxTotalMatches = 10000;
  /// @brief Maximum individual file size read into memory (bytes; larger files skipped).
  qint64 maxFileSizeBytes = 2 * 1024 * 1024;
  /// @brief Per-file regex match budget guarding against catastrophic backtracking.
  std::chrono::milliseconds regexTimeout = std::chrono::milliseconds(250);
};

/// @brief Aggregate outcome returned by `preview()` or `apply()`.
struct WorkspaceReplaceResult {
  /// @brief True when the query compiled and the operation completed without fatal I/O errors.
  bool valid = false;
  /// @brief True when aborted early because `*generation != expectedGeneration`.
  bool cancelled = false;
  /// @brief True when one or more files exceeded `regexTimeout`.
  bool timedOut = false;
  /// @brief Diagnostic error message on validation or read/write failure.
  QString errorString;
  /// @brief Total matches discovered across all scanned files.
  int totalMatchCount = 0;
  /// @brief Count of matches actually written by `apply()`.
  int replacedMatchCount = 0;
  /// @brief Per-file match groups populated by `preview()`.
  QVector<WorkspaceReplaceFileResult> files;
  /// @brief Absolute paths successfully modified on disk by `apply()` (including partial runs).
  QStringList modifiedFiles;
};

/// @brief Thread-safe, cancellable multi-file workspace search and atomic replace engine.
/// @par Execution Model
/// Designed for background `QtConcurrent::run` execution: polls an optional atomic `generation`
/// counter between files for cooperative cancellation, enforces regex timeouts and file-size bounds,
/// fails cleanly on read errors without silent skips, and commits each file atomically via `QSaveFile`.
class WorkspaceReplaceEngine {
 public:
  /// @brief Validates `query` under `options`, writing any regex error string into `errorOut`.
  /// @param query Search pattern string.
  /// @param options Case, whole-word, and regex options.
  /// @param errorOut Optional output receiving the regex compilation error.
  /// @returns True if `query` is valid.
  static bool validateQuery(const QString& query,
                            const SearchMatchOptions& options,
                            QString* errorOut = nullptr);

  /// @brief Expands `$1`/`\1` capture references when `useRegex` is true, or returns literal `replacement`.
  /// @param replacement Replacement template string.
  /// @param match Regex match object providing captured groups.
  /// @param useRegex Whether to expand capture group references.
  /// @returns Expanded replacement string.
  static QString expandReplacement(const QString& replacement,
                                   const QRegularExpressionMatch& match,
                                   bool useRegex);

  /// @brief Scans `request.workspaceRoot` without modifying disk and returns match previews.
  /// @param request Search/replace parameters and bounds.
  /// @param generation Optional atomic generation counter for cooperative cancellation.
  /// @param expectedGeneration Expected generation token.
  /// @returns Preview results grouped by file.
  static WorkspaceReplaceResult preview(
      const WorkspaceReplaceRequest& request,
      const std::atomic<uint64_t>* generation = nullptr,
      uint64_t expectedGeneration = 0);

  /// @brief Atomically commits all checked matches in `previewResult` via `QSaveFile`.
  /// @param request Search/replace parameters.
  /// @param previewResult Previously computed preview containing checked match selections.
  /// @param generation Optional atomic generation counter for cooperative cancellation.
  /// @param expectedGeneration Expected generation token.
  /// @returns Apply result containing modified file paths and replacement count.
  static WorkspaceReplaceResult apply(
      const WorkspaceReplaceRequest& request,
      const WorkspaceReplaceResult& previewResult,
      const std::atomic<uint64_t>* generation = nullptr,
      uint64_t expectedGeneration = 0);
};

}  // namespace gridlock::core::utils
