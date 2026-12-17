/// @file CaliperQueryParser.hpp
/// @brief Parser for LLNL `cali-query` tabular/tree reports and `.cali` file extension helper.

#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core {

/// @brief Structured representation of `cali-query` stdout parsed into headers, rows, and metadata.
struct CaliperParsedReport {
  /// @brief Column headers extracted or synthesized from the `cali-query` table.
  QStringList headers;
  /// @brief Data rows aligned to `headers.size()`.
  QVector<QStringList> rows;
  /// @brief Optional metadata/preamble lines printed before the tabular section.
  QString metadataSummary;
};

/// @brief Stateless parser for `cali-query` tabular and hierarchical tree outputs.
class CaliperQueryParser {
 public:
  /// @brief Returns true when @p filePath has a `.cali` extension (case-insensitive).
  [[nodiscard]] static bool isCaliFilePath(const QString& filePath);

  /// @brief Parses raw `cali-query` text output into headers, rows, and metadata.
  ///
  /// Handles multi-space or tab-delimited columns, preserves hierarchical indentation
  /// on the `Path` / `Region` column, and ignores blank or divider lines (`---`, `===`).
  [[nodiscard]] static CaliperParsedReport parseTabularOutput(const QString& rawOutput);
};

}  // namespace gridlock::core
