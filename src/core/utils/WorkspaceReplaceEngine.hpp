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

/**
 * @struct WorkspaceReplaceMatch
 * @brief Single match location and replacement preview within a workspace file.
 */
struct WorkspaceReplaceMatch {
  int lineNumber = 1;
  int column = 0;
  int startOffset = 0;
  int length = 0;
  QString lineText;
  QString matchedText;
  QString replacementPreview;
  bool checked = true;
};

/**
 * @struct WorkspaceReplaceFileResult
 * @brief Grouped matches belonging to a single workspace file.
 */
struct WorkspaceReplaceFileResult {
  QString absPath;
  QString relPath;
  QVector<WorkspaceReplaceMatch> matches;
};

/**
 * @struct WorkspaceReplaceRequest
 * @brief Parameters controlling multi-file search, glob filtering, and replacement.
 */
struct WorkspaceReplaceRequest {
  QString workspaceRoot;
  QString query;
  QString replacement;
  QString includeGlobs;
  QString excludeGlobs;
  SearchMatchOptions options;
  int maxFiles = 2000;
  int maxTotalMatches = 10000;
  qint64 maxFileSizeBytes = 2 * 1024 * 1024;
  std::chrono::milliseconds regexTimeout = std::chrono::milliseconds(250);
};

/**
 * @struct WorkspaceReplaceResult
 * @brief Result returned by dry-run `preview()` or atomic `apply()`.
 */
struct WorkspaceReplaceResult {
  bool valid = false;
  bool cancelled = false;
  bool timedOut = false;
  QString errorString;
  int totalMatchCount = 0;
  int replacedMatchCount = 0;
  QVector<WorkspaceReplaceFileResult> files;
  QStringList modifiedFiles;
};

/**
 * @class WorkspaceReplaceEngine
 * @brief Thread-safe, cancellable workspace search and atomic replace engine.
 */
class WorkspaceReplaceEngine {
 public:
  /** @brief Validates @p query with @p options and returns an error string if invalid. */
  static bool validateQuery(const QString& query,
                            const SearchMatchOptions& options,
                            QString* errorOut = nullptr);

  /** @brief Expands `$1`/`\1` capture groups for regex mode or returns literal @p replacement. */
  static QString expandReplacement(const QString& replacement,
                                   const QRegularExpressionMatch& match,
                                   bool useRegex);

  /** @brief Performs a non-mutating dry-run workspace search and replacement preview. */
  static WorkspaceReplaceResult preview(
      const WorkspaceReplaceRequest& request,
      const std::atomic<uint64_t>* generation = nullptr,
      uint64_t expectedGeneration = 0);

  /** @brief Atomically commits all checked matches in @p previewResult via `QSaveFile`. */
  static WorkspaceReplaceResult apply(
      const WorkspaceReplaceRequest& request,
      const WorkspaceReplaceResult& previewResult,
      const std::atomic<uint64_t>* generation = nullptr,
      uint64_t expectedGeneration = 0);
};

}  // namespace gridlock::core::utils
