/// @file SourceCodeFoldEngine.hpp
/// @brief Non-GUI C/C++ and Fortran structural code-folding range parser.

#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core::utils {

/// @brief Source language classification for fold-region parsing.
enum class FoldLanguage {
  /// @brief Detect language from content or file extension.
  Auto,
  /// @brief C/C++/CUDA brace and `#region` folding.
  Cpp,
  /// @brief Case-insensitive Fortran block construct folding.
  Fortran,
  /// @brief Disable structural folding.
  PlainText,
};

/// @brief Single 1-based inclusive foldable line span (`endLine > startLine`).
struct FoldRegion {
  /// @brief 1-based header line that remains visible when collapsed.
  int startLine = 0;
  /// @brief 1-based closing line hidden when collapsed.
  int endLine = 0;
  /// @brief 0-based nesting depth of the region.
  int depth = 0;
};

/// @brief Stateless parser producing sorted foldable code regions for C/C++ and Fortran.
/// @par Supported Syntax
/// Computes 1-based inclusive `[startLine, endLine]` foldable regions for C/C++ brace blocks and
/// `#region`/`#endregion` markers (ignoring comments, string/character literals, and C++11 raw
/// strings) as well as case-insensitive Fortran block constructs (`program`, `module`,
/// `subroutine`, `function`, `do`, `if..then`, `select case`).
class SourceCodeFoldEngine {
 public:
  /// @brief Infers `FoldLanguage` from `filePath`'s filename extension.
  /// @param filePath Source file path or URI.
  /// @returns Inferred `FoldLanguage`.
  static FoldLanguage detectLanguage(const QString& filePath);

  /// @brief Computes sorted 1-based foldable regions for `text` using `language`.
  /// @param text Full source text.
  /// @param language Language syntax rules to apply.
  /// @returns Sorted vector of `FoldRegion` spans.
  static QVector<FoldRegion> computeFoldRegions(const QString& text,
                                                FoldLanguage language = FoldLanguage::Cpp);

  /// @brief Computes sorted 1-based foldable regions for pre-split `lines` using `language`.
  /// @param lines Pre-split source lines.
  /// @param language Language syntax rules to apply.
  /// @returns Sorted vector of `FoldRegion` spans.
  static QVector<FoldRegion> computeFoldRegions(const QStringList& lines,
                                                FoldLanguage language = FoldLanguage::Cpp);
};

}  // namespace gridlock::core::utils
