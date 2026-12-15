/**
 * @file CodeFormatterService.hpp
 * @brief Deterministic async C/C++ (`clang-format`) and Fortran (`fprettify`) formatter
 *        with minimal line-diff Piece Table application and `AnchorStore` preservation.
 */

#pragma once

#include <QObject>
#include <QString>

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "../../core/editor/BufferEngine.hpp"

namespace gridlock::services::editor {

enum class FormatterLanguage : int {
  Unsupported = 0,
  Cpp = 1,
  Fortran = 2,
};

struct FormatOptions {
  QString filePath;
  QString sourceText;
  QString binaryOverride;  ///< Optional explicit binary path override (primarily for tests).
  int startLineOneBased = 0;  ///< 1-based inclusive start line (0 = full document).
  int endLineOneBased = 0;    ///< 1-based inclusive end line (0 = full document).
  int timeoutMs = 5000;
};

struct FormatResult {
  QString missingBinaryName;
  QString formattedText;
  QString errorMessage;
  bool ok = false;
  bool binaryMissing = false;
};

struct LineDiffHunk {
  size_t startLine = 0;
  size_t removedLineCount = 0;
  std::string replacementUtf8;
};

/**
 * @class CodeFormatterService
 * @brief Runs `clang-format` / `fprettify` off the GUI thread with timeout protection and
 *        applies minimal line-diff hunks atomically to `BufferEngine`.
 */
class CodeFormatterService {
 public:
  /// @brief Detects whether `filePath` is formatted via `clang-format` (C/C++) or `fprettify` (Fortran).
  [[nodiscard]] static FormatterLanguage detectLanguage(const QString& filePath);

  /// @brief Returns the expected external formatter executable name (`"clang-format"` or `"fprettify"`).
  [[nodiscard]] static QString formatterBinaryName(FormatterLanguage lang);

  /// @brief Computes minimal line-level diff hunks transforming `originalUtf8` into `formattedUtf8`.
  [[nodiscard]] static std::vector<LineDiffHunk> computeMinimalLineDiffEdits(
      const std::string& originalUtf8,
      const std::string& formattedUtf8);

  /// @brief Applies `formattedUtf8` to `engine` as minimal line-diff edits inside one atomic undo group.
  /// @return Number of hunks applied (0 when `formattedUtf8` is identical to `engine.text()`).
  static size_t applyFormattedTextToBuffer(core::editor::BufferEngine& engine,
                                           const std::string& formattedUtf8);

  /// @brief Synchronously runs the appropriate formatter with timeout protection.
  [[nodiscard]] static FormatResult formatSync(const FormatOptions& options);

  /// @brief Asynchronously runs the formatter via `QtConcurrent::run` and delivers `callback` on `receiver`'s thread.
  static void formatAsync(QObject* receiver,
                          const FormatOptions& options,
                          std::function<void(FormatResult)> callback);
};

}  // namespace gridlock::services::editor
