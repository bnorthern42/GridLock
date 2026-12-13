// Non-GUI C/C++ and Fortran structural code-folding range parser.
//
// Computes 1-based inclusive `[startLine, endLine]` foldable regions for C/C++
// brace blocks and `#region`/`#endregion` markers (ignoring comments, string
// and character literals, and C++11 raw strings) as well as case-insensitive
// Fortran block constructs (`program`, `module`, `subroutine`, `function`,
// `do`, `if..then`, `select case`).

#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core::utils {

// Source language classification for fold-region parsing.
enum class FoldLanguage {
  // Detect language from content or file extension.
  Auto,
  // C/C++/CUDA brace and `#region` folding.
  Cpp,
  // Case-insensitive Fortran block construct folding.
  Fortran,
  // Disable structural folding.
  PlainText,
};

// Single 1-based inclusive foldable line span (`endLine > startLine`).
struct FoldRegion {
  // 1-based header line that remains visible when collapsed.
  int startLine = 0;
  // 1-based closing line hidden when collapsed.
  int endLine = 0;
  // 0-based nesting depth of the region.
  int depth = 0;
};

// Stateless parser producing sorted foldable code regions for C/C++ and
// Fortran.
class SourceCodeFoldEngine {
 public:
  // Infers `FoldLanguage` from `filePath`'s filename extension.
  static FoldLanguage detectLanguage(const QString& filePath);

  // Computes sorted 1-based foldable regions for `text` using `language`.
  static QVector<FoldRegion> computeFoldRegions(const QString& text,
                                                FoldLanguage language = FoldLanguage::Cpp);

  // Computes sorted 1-based foldable regions for pre-split `lines` using
  // `language`.
  static QVector<FoldRegion> computeFoldRegions(const QStringList& lines,
                                                FoldLanguage language = FoldLanguage::Cpp);
};

}  // namespace gridlock::core::utils
