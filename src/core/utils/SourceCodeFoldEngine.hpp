/// @file SourceCodeFoldEngine.hpp
/// @brief Non-GUI C/C++ and Fortran structural, preprocessor, and comment code-folding range parser.

#pragma once

#include <QJsonValue>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>

namespace gridlock::core::utils {

/// @brief Source language classification for fold-region parsing.
enum class FoldLanguage : uint8_t {
  /// @brief Detect language from content or file extension.
  Auto = 0,
  /// @brief C/C++/CUDA brace, `#if`/`#endif`, `#region`, and multi-line comment folding.
  Cpp = 1,
  /// @brief Case-insensitive Fortran block construct, preprocessor, and comment folding.
  Fortran = 2,
  /// @brief Disable structural folding.
  PlainText = 3,
};

/// @brief Semantic classification of a foldable span.
enum class FoldRegionKind : uint8_t {
  Block = 0,
  Function = 1,
  ClassOrStruct = 2,
  Namespace = 3,
  ControlFlow = 4,
  Comment = 5,
  Region = 6,
  Preprocessor = 7,
  Imports = 8,
};

/// @brief Single 1-based inclusive foldable line span (`endLine > startLine`).
struct FoldRegion {
  /// @brief 1-based header line that remains visible when collapsed.
  int startLine = 0;
  /// @brief 1-based closing line hidden when collapsed.
  int endLine = 0;
  /// @brief 0-based nesting depth of the region.
  int depth = 0;
  /// @brief Syntactic/semantic kind of the foldable region.
  FoldRegionKind kind = FoldRegionKind::Block;

  bool operator==(const FoldRegion&) const noexcept = default;
};

/// @brief Stateless parser producing sorted foldable code regions for C/C++ and Fortran.
class SourceCodeFoldEngine {
 public:
  /// @brief Infers `FoldLanguage` from `filePath`'s filename extension.
  static FoldLanguage detectLanguage(const QString& filePath);

  /// @brief Computes sorted 1-based foldable regions for `text` using `language`.
  static QVector<FoldRegion> computeFoldRegions(const QString& text,
                                                FoldLanguage language = FoldLanguage::Cpp);

  /// @brief Computes sorted 1-based foldable regions for pre-split `lines` using `language`.
  static QVector<FoldRegion> computeFoldRegions(const QStringList& lines,
                                                FoldLanguage language = FoldLanguage::Cpp);

  /// @brief Parses an LSP `textDocument/foldingRange` JSON array result into 1-based `FoldRegion`s.
  static QVector<FoldRegion> parseLspFoldingRangesJson(const QJsonValue& result);

  /// @brief Merges `lspFallback` ranges into `primary` for start lines not already covered.
  static QVector<FoldRegion> mergeLspFoldingRanges(QVector<FoldRegion> primary,
                                                   const QVector<FoldRegion>& lspFallback);
};

}  // namespace gridlock::core::utils
