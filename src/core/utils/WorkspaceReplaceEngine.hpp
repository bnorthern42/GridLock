/**
 * @file WorkspaceReplaceEngine.hpp
 * @brief Cancellable multi-file workspace search/replace engine with glob filtering,
 *        regex capture expansion, dry-run previews, and atomic QSaveFile commits.
 */

#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <chrono>
#include <cstdint>

#include "SearchEverywhereEngine.hpp"

namespace gridlock::core::utils {

// Single match location and replacement preview within a workspace file.
struct WorkspaceReplaceMatch {
  // 1-based line number of the match.
  int lineNumber = 1;
  // 0-based UTF-16 column offset within `lineText`.
  int column = 0;
  // 0-based character offset from the start of the file buffer.
  int startOffset = 0;
  // Matched span length in UTF-16 code units.
  int length = 0;
  // Full source line text containing the match.
  QString lineText;
  // Exact matched substring.
  QString matchedText;
  // Evaluated replacement preview (including expanded regex capture groups).
  QString replacementPreview;
  // Whether this match is selected for inclusion in `WorkspaceReplaceEngine::apply`.
  bool checked = true;
};

// Grouped search/replace matches belonging to a single workspace file.
struct WorkspaceReplaceFileResult {
  // Canonical absolute filesystem path.
  QString absPath;
  // Workspace-relative display path.
  QString relPath;
  // Ordered matches found in this file.
  QVector<WorkspaceReplaceMatch> matches;
};

// Parameters governing multi-file search, glob filtering, bounds, and replacement.
struct WorkspaceReplaceRequest {
  // Root directory searched recursively (skips ignored VCS/build directories).
  QString workspaceRoot;
  // Search pattern (literal substring or regular expression per `options`).
  QString query;
  // Replacement text (supports `$1`/`\1` capture expansion in regex mode).
  QString replacement;
  // Comma-separated inclusion glob patterns (empty matches all text files).
  QString includeGlobs;
  // Comma-separated exclusion glob patterns.
  QString excludeGlobs;
  // Case sensitivity, whole-word, and regex mode flags.
  SearchMatchOptions options;
  // Hard cap on scanned files per search pass.
  int maxFiles = 2000;
  // Hard cap on collected match entries per search pass.
  int maxTotalMatches = 10000;
  // Maximum individual file size read into memory (bytes; larger files skipped).
  qint64 maxFileSizeBytes = 2 * 1024 * 1024;
  // Per-file regex match budget guarding against catastrophic backtracking.
  std::chrono::milliseconds regexTimeout = std::chrono::milliseconds(250);
};

// Aggregate outcome returned by `preview` or `apply`.
struct WorkspaceReplaceResult {
  // True when the query compiled and the operation completed without fatal I/O errors.
  bool valid = false;
  // True when aborted early because `*generation != expectedGeneration`.
  bool cancelled = false;
  // True when one or more files exceeded `regexTimeout`.
  bool timedOut = false;
  // Diagnostic error message on validation or read/write failure.
  QString errorString;
  // Total matches discovered across all scanned files.
  int totalMatchCount = 0;
  // Count of matches actually written by `apply`.
  int replacedMatchCount = 0;
  // Per-file match groups populated by `preview`.
  QVector<WorkspaceReplaceFileResult> files;
  // Absolute paths successfully modified on disk by `apply` (including partial runs).
  QStringList modifiedFiles;
};

// Thread-safe, cancellable multi-file workspace search and atomic replace engine.
// Designed for background `QtConcurrent::run` execution: polls an optional atomic
// `generation` counter between files for cooperative cancellation, enforces regex
// timeouts and file-size bounds, fails cleanly on read errors without silent skips,
// and commits each file atomically via `QSaveFile`.
class WorkspaceReplaceEngine {
 public:
  // Validates `query` under `options`, writing any regex error string into `errorOut`.
  static bool validateQuery(const QString& query,
                            const SearchMatchOptions& options,
                            QString* errorOut = nullptr);

  // Expands `$1`/`\1` capture references when `useRegex` is true, or returns literal `replacement`.
  static QString expandReplacement(const QString& replacement,
                                   const QRegularExpressionMatch& match,
                                   bool useRegex);

  // Scans `request.workspaceRoot` without modifying disk and returns match previews.
  static WorkspaceReplaceResult preview(
      const WorkspaceReplaceRequest& request,
      const std::atomic<uint64_t>* generation = nullptr,
      uint64_t expectedGeneration = 0);

  // Atomically commits all checked matches in `previewResult` via `QSaveFile`.
  static WorkspaceReplaceResult apply(
      const WorkspaceReplaceRequest& request,
      const WorkspaceReplaceResult& previewResult,
      const std::atomic<uint64_t>* generation = nullptr,
      uint64_t expectedGeneration = 0);
};

}  // namespace gridlock::core::utils
