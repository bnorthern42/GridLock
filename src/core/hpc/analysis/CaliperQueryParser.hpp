/// @file CaliperQueryParser.hpp
/// @brief Parser for LLNL `cali-query` JSON and tabular/tree reports and `.cali` file helper.

#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core {

/// @brief Structured representation of `cali-query` stdout parsed into headers, rows, and metadata.
struct CaliperParsedReport {
  /// @brief Column headers extracted or synthesized from the `cali-query` output.
  QStringList headers;
  /// @brief Optional per-column tooltips (raw attribute name and unit), aligned to `headers.size()`.
  QStringList columnTooltips;
  /// @brief Data rows aligned to `headers.size()`.
  QVector<QStringList> rows;
  /// @brief Optional metadata/preamble summary (Caliper version, channel, rank count, etc.).
  QString metadataSummary;
  /// @brief Zero-based index of the primary Region / Path column (0 when present).
  int regionColumn = 0;
};

/// @brief Stateless parser for `cali-query` structured JSON and tabular/tree outputs.
class CaliperQueryParser {
 public:
  /// @brief Returns true when @p filePath has a `.cali` extension (case-insensitive).
  [[nodiscard]] static bool isCaliFilePath(const QString& filePath);

  /// @brief Parses `cali-query -q "FORMAT json(object)"` or `FORMAT json` output.
  ///
  /// Places the primary Region/Path column first, resolves human-readable `attribute.alias`
  /// column headers, formats numeric timings consistently, and moves constant `spot.channel`
  /// values and run globals into `metadataSummary`.
  [[nodiscard]] static CaliperParsedReport parseJsonOutput(const QString& rawJson);

  /// @brief Parses raw `cali-query` stdout (auto-detects JSON, fixed-width `-t`, or multi-space tables).
  ///
  /// Handles JSON output from `FORMAT json(object)` / `FORMAT json`, fixed-width Spot `-t`
  /// tables with single-space header gaps, and multi-space/tab-delimited `runtime-report`
  /// tables while preserving hierarchical indentation on the `Path` / `Region` column.
  [[nodiscard]] static CaliperParsedReport parseTabularOutput(const QString& rawOutput);
};

}  // namespace gridlock::core
