/**
 * @file CaliperProfileModel.hpp
 * @brief Data model, aggregate/trace parsers, flamegraph layout, and multi-run comparison for Caliper profiles.
 */

#pragma once

#include "../../dialogs/plotter/TimingPlotDataset.hpp"

#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <optional>

namespace gridlock::ui {

/// @brief One Caliper region record (aggregate summary or timestamped trace span).
struct CaliperSpan {
  QString path;
  QString name;
  QString lane;
  int depth = 0;
  double startUs = 0.0;
  double endUs = 0.0;
  double inclusiveMs = 0.0;
  double exclusiveMs = 0.0;
  uint64_t count = 1;
  QMap<QString, QString> attributes;
};

/// @brief Complete parsed `.cali` profiling run (aggregate or timestamped trace).
struct CaliperRun {
  QString filePath;
  QString label;
  QMap<QString, QString> metadata;
  bool hasTimestamps = false;
  QVector<CaliperSpan> spans;
  double totalDurationMs = 0.0;

  [[nodiscard]] bool isEmpty() const noexcept { return spans.isEmpty(); }
};

/// @brief Laid-out rectangle frame for `CaliperFlamegraphWidget` (Flamegraph or Icicle).
struct CaliperFlameFrame {
  QString path;
  QString name;
  QString parentPath;
  int depth = 0;
  double startFrac = 0.0;
  double widthFrac = 0.0;
  double inclusiveMs = 0.0;
  double exclusiveMs = 0.0;
  double pctOfParent = 100.0;
  double pctOfTotal = 100.0;
  uint64_t count = 1;
  std::optional<double> deltaPct;
  QMap<QString, QString> attributes;
};

/// @brief Cross-run region comparison row with baseline vs compare delta metrics.
struct CaliperComparisonRow {
  QString path;
  QString name;
  QVector<double> runInclusiveMs;
  double baselineMs = 0.0;
  double compareMs = 0.0;
  double deltaMs = 0.0;
  double deltaPct = 0.0;
  bool presentInBaseline = false;
  bool presentInCompare = false;
};

/// @brief Stateless parser and layout engine for Caliper aggregate & trace profiles.
class CaliperProfileModel {
 public:
  /// @brief Parses raw `cali-query` JSON or tabular output into a `CaliperRun`.
  [[nodiscard]] static CaliperRun parseFromRawOutput(
      const QString& rawOutput,
      const QString& filePath = QString(),
      const QString& label = QString());

  /// @brief Builds normalized `[0..1]` Flamegraph / Icicle frames from @p run, optionally zoomed to @p zoomRootPath.
  [[nodiscard]] static QVector<CaliperFlameFrame> buildFlamegraphFrames(
      const CaliperRun& run,
      const QString& zoomRootPath = QString(),
      const QMap<QString, double>* deltaPctByPath = nullptr);

  /// @brief Computes cross-run region comparison rows and deltas across 2+ loaded runs.
  [[nodiscard]] static QVector<CaliperComparisonRow> buildComparisonRows(
      const QVector<CaliperRun>& runs);

  /// @brief Builds a `PlotDataset` comparing top regions across loaded runs (for stacked/grouped chart & CSV export).
  [[nodiscard]] static PlotDataset buildComparisonPlotDataset(
      const QVector<CaliperRun>& runs,
      int maxRegions = 8);

  /// @brief Returns leaf region name from a `/` delimited Caliper path.
  [[nodiscard]] static QString leafName(const QString& path);

  /// @brief Returns parent path (empty for top-level roots).
  [[nodiscard]] static QString parentPathOf(const QString& path);
};

}  // namespace gridlock::ui
