/**
 * @file SourceCodeFoldEngine.hpp
 * @brief Non-GUI C/C++ and Fortran structural code-folding range parser.
 *
 * Computes 1-based inclusive `[startLine, endLine]` foldable regions for C/C++
 * brace blocks and `#region`/`#endregion` markers (ignoring comments, string/char
 * literals, and C++11 raw strings) as well as case-insensitive Fortran block
 * constructs (`program`, `module`, `subroutine`, `function`, `do`, `if..then`,
 * `select case`).
 */

#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core::utils {

/** @brief Source language classification for fold-region parsing. */
enum class FoldLanguage {
  Auto,
  Cpp,
  Fortran,
  PlainText,
};

/** @brief Single 1-based inclusive foldable line span (`endLine > startLine`). */
struct FoldRegion {
  int startLine = 0;  ///< 1-based header line that remains visible when collapsed.
  int endLine = 0;    ///< 1-based closing line hidden when collapsed.
  int depth = 0;      ///< 0-based nesting depth of the region.
};

/**
 * @class SourceCodeFoldEngine
 * @brief Stateless parser producing sorted foldable code regions for C/C++ and Fortran.
 */
class SourceCodeFoldEngine {
 public:
  /** @brief Infers FoldLanguage from a file path extension. */
  static FoldLanguage detectLanguage(const QString& filePath);

  /** @brief Computes sorted 1-based foldable regions for @p text using @p language. */
  static QVector<FoldRegion> computeFoldRegions(const QString& text,
                                                FoldLanguage language = FoldLanguage::Cpp);

  /** @brief Computes sorted 1-based foldable regions for pre-split @p lines using @p language. */
  static QVector<FoldRegion> computeFoldRegions(const QStringList& lines,
                                                FoldLanguage language = FoldLanguage::Cpp);
};

}  // namespace gridlock::core::utils
