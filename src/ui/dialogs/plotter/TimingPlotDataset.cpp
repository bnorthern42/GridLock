/**
 * @file TimingPlotDataset.cpp
 * @brief Data conversions (Timepoints & Caliper) and CSV export for `PlotDataset`.
 */

#include "TimingPlotDataset.hpp"

#include <QFile>
#include <QMap>
#include <QSaveFile>
#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <limits>

namespace gridlock::ui {

namespace {

QString escapeCsvField(const QString& value) {
  if (!value.contains(QLatin1Char(',')) && !value.contains(QLatin1Char('"')) &&
      !value.contains(QLatin1Char('\n')) && !value.contains(QLatin1Char('\r'))) {
    return value;
  }
  QString escaped = value;
  escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
  return QLatin1Char('"') + escaped + QLatin1Char('"');
}

QString formatCsvNumber(double v) {
  if (!std::isfinite(v)) return {};
  return QString::number(v, 'g', 10);
}

bool parseNumericCell(const QString& raw, double* outVal) {
  QString s = raw.trimmed();
  if (s.isEmpty() || s == QLatin1String("-") || s == QLatin1String("N/A")) return false;
  if (s.endsWith(QLatin1Char('%'))) s.chop(1);
  if (s.endsWith(QStringLiteral("ms"), Qt::CaseInsensitive)) s.chop(2);
  else if (s.endsWith(QStringLiteral("us"), Qt::CaseInsensitive)) s.chop(2);
  else if (s.endsWith(QStringLiteral("ns"), Qt::CaseInsensitive)) s.chop(2);
  else if (s.endsWith(QLatin1Char('s'), Qt::CaseInsensitive)) s.chop(1);
  bool ok = false;
  const double v = s.trimmed().toDouble(&ok);
  if (!ok || !std::isfinite(v)) return false;
  if (outVal) *outVal = v;
  return true;
}

QString detectUnitFromHeaders(const QStringList& headers, const QStringList& tooltips) {
  for (int i = 0; i < headers.size(); ++i) {
    const QString h = headers[i].toLower();
    const QString t = (i < tooltips.size()) ? tooltips[i].toLower() : QString();
    if (h.contains(QStringLiteral("ms")) || t.contains(QStringLiteral("(ms)"))) {
      return QStringLiteral("ms");
    }
    if (h.contains(QStringLiteral("time")) || t.contains(QStringLiteral("sec")) ||
        t.contains(QStringLiteral("(s)"))) {
      return QStringLiteral("s");
    }
    if (h.contains(QLatin1Char('%')) || h.contains(QStringLiteral("percent"))) {
      return QStringLiteral("%");
    }
  }
  return QStringLiteral("s");
}

bool rowMatchesFilter(const QStringList& row, const QString& needle) {
  if (needle.isEmpty()) return true;
  for (const QString& cell : row) {
    if (cell.contains(needle, Qt::CaseInsensitive)) return true;
  }
  return false;
}

}  // namespace

bool PlotDataset::isEmpty() const noexcept {
  for (const auto& s : series) {
    if (!s.isEmpty()) return false;
  }
  return true;
}

bool PlotDataset::isCategorical() const noexcept {
  for (const auto& s : series) {
    if (!s.categories.isEmpty()) return true;
  }
  return false;
}

int PlotDataset::totalPointCount() const noexcept {
  int total = 0;
  for (const auto& s : series) total += s.pointCount();
  return total;
}

void PlotDataset::computeYBounds(double& outMinY, double& outMaxY) const noexcept {
  double lo = std::numeric_limits<double>::infinity();
  double hi = -std::numeric_limits<double>::infinity();
  for (const auto& s : series) {
    for (double y : s.yValues) {
      if (!std::isfinite(y)) continue;
      lo = (std::min)(lo, y);
      hi = (std::max)(hi, y);
    }
  }
  if (!std::isfinite(lo) || !std::isfinite(hi)) {
    outMinY = 0.0;
    outMaxY = 1.0;
    return;
  }
  if (lo == hi) {
    if (lo == 0.0) {
      outMinY = 0.0;
      outMaxY = 1.0;
    } else if (lo > 0.0) {
      outMinY = 0.0;
      outMaxY = lo * 1.2;
    } else {
      outMinY = lo * 1.2;
      outMaxY = 0.0;
    }
    return;
  }
  outMinY = lo;
  outMaxY = hi;
}

void PlotDataset::computeXBounds(double& outMinX, double& outMaxX) const noexcept {
  double lo = std::numeric_limits<double>::infinity();
  double hi = -std::numeric_limits<double>::infinity();
  for (const auto& s : series) {
    const int n = s.pointCount();
    for (int i = 0; i < n; ++i) {
      const double x = (i < s.xValues.size()) ? s.xValues[i] : static_cast<double>(i);
      if (!std::isfinite(x)) continue;
      lo = (std::min)(lo, x);
      hi = (std::max)(hi, x);
    }
  }
  if (!std::isfinite(lo) || !std::isfinite(hi)) {
    outMinX = 0.0;
    outMaxX = 1.0;
    return;
  }
  if (lo == hi) {
    outMinX = lo - 0.5;
    outMaxX = hi + 0.5;
    return;
  }
  outMinX = lo;
  outMaxX = hi;
}

QString PlotDataset::toCsv() const {
  QString out;
  QTextStream ts(&out);
  if (series.isEmpty()) return out;

  const bool categorical = isCategorical();
  const QString xHeader =
      xAxisLabel.trimmed().isEmpty() ? (categorical ? QStringLiteral("Category") : QStringLiteral("X"))
                                     : xAxisLabel.trimmed();

  // Header row: X/Category followed by each series name (with unit when available).
  QStringList headers;
  headers.append(escapeCsvField(xHeader));
  int maxRows = 0;
  for (const auto& s : series) {
    QString col = s.name.trimmed().isEmpty() ? QStringLiteral("Series") : s.name.trimmed();
    const QString u = !s.unit.isEmpty() ? s.unit : unit;
    if (!u.isEmpty() && !col.contains(u, Qt::CaseInsensitive)) {
      col += QStringLiteral(" (%1)").arg(u);
    }
    headers.append(escapeCsvField(col));
    maxRows = (std::max)(maxRows, s.pointCount());
  }
  ts << headers.join(QLatin1Char(',')) << '\n';

  // Build rows aligned by index across series.
  const QStringList& primaryCats = series.first().categories;
  for (int row = 0; row < maxRows; ++row) {
    QStringList cols;
    if (categorical && row < primaryCats.size()) {
      cols.append(escapeCsvField(primaryCats[row]));
    } else if (row < series.first().xValues.size()) {
      cols.append(formatCsvNumber(series.first().xValues[row]));
    } else {
      cols.append(QString::number(row + 1));
    }
    for (const auto& s : series) {
      if (row < s.yValues.size()) {
        cols.append(formatCsvNumber(s.yValues[row]));
      } else {
        cols.append(QString());
      }
    }
    ts << cols.join(QLatin1Char(',')) << '\n';
  }
  return out;
}

bool PlotDataset::exportCsv(const QString& filePath, QString* errorOut) const {
  if (filePath.trimmed().isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("Export path is empty.");
    return false;
  }
  QSaveFile file(filePath);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
    if (errorOut) *errorOut = file.errorString();
    return false;
  }
  const QByteArray bytes = toCsv().toUtf8();
  if (file.write(bytes) != bytes.size() || !file.commit()) {
    if (errorOut) *errorOut = file.errorString();
    return false;
  }
  return true;
}

PlotDataset PlotDataset::fromTimepoints(
    const QVector<core::execution::TimepointHitEntry>& hits,
    const core::execution::TimepointSummary* summary,
    const QString& title) {
  PlotDataset ds;
  ds.source = PlotSourceKind::Timepoints;
  ds.unit = QStringLiteral("ms");
  ds.title = !title.trimmed().isEmpty()
                 ? title.trimmed()
                 : (summary && !summary->displayCode.isEmpty()
                        ? QStringLiteral("Timepoint %1 Timing").arg(summary->displayCode)
                        : QStringLiteral("Timepoint Execution Timings"));

  if (summary && !summary->startTarget.isEmpty() && !summary->endTarget.isEmpty()) {
    ds.subtitle = QStringLiteral("%1 -> %2").arg(summary->startTarget, summary->endTarget);
  }

  // Group completed interval hits by (displayCode, rank).
  QMap<QString, QVector<double>> groupedIntervals;
  for (const auto& h : hits) {
    if (h.isLogOnly || !std::isfinite(h.elapsedMs)) continue;
    const QString key = h.displayCode.isEmpty()
                            ? QStringLiteral("Rank %1").arg(h.rank)
                            : QStringLiteral("%1 (Rank %2)").arg(h.displayCode).arg(h.rank);
    groupedIntervals[key].append(h.elapsedMs);
  }

  if (!groupedIntervals.isEmpty()) {
    ds.recommendedChartType = PlotChartType::Line;
    ds.xAxisLabel = QStringLiteral("Hit #");
    ds.yAxisLabel = QStringLiteral("Elapsed Time (ms)");
    for (auto it = groupedIntervals.cbegin(); it != groupedIntervals.cend(); ++it) {
      PlotSeries s;
      s.name = it.key();
      s.unit = QStringLiteral("ms");
      s.xValues.reserve(it.value().size());
      s.yValues.reserve(it.value().size());
      for (int i = 0; i < it.value().size(); ++i) {
        s.xValues.append(static_cast<double>(i + 1));
        s.yValues.append(it.value()[i]);
      }
      ds.series.append(std::move(s));
    }
    return ds;
  }

  // Fallback to per-rank summary statistics (Min / Avg / Max bars per rank).
  if (summary && !summary->perRank.isEmpty()) {
    ds.recommendedChartType = PlotChartType::Bar;
    ds.xAxisLabel = QStringLiteral("MPI Rank");
    ds.yAxisLabel = QStringLiteral("Duration (ms)");

    QStringList rankCats;
    PlotSeries minS;
    minS.name = QStringLiteral("Min");
    minS.unit = QStringLiteral("ms");
    PlotSeries avgS;
    avgS.name = QStringLiteral("Avg");
    avgS.unit = QStringLiteral("ms");
    PlotSeries maxS;
    maxS.name = QStringLiteral("Max");
    maxS.unit = QStringLiteral("ms");

    for (int i = 0; i < summary->perRank.size(); ++i) {
      const auto& r = summary->perRank[i];
      if (r.sampleCount == 0) continue;
      rankCats.append(QStringLiteral("Rank %1").arg(r.rank));
      const double x = static_cast<double>(minS.yValues.size());
      minS.xValues.append(x);
      minS.yValues.append(r.minMs);
      avgS.xValues.append(x);
      avgS.yValues.append(r.avgMs);
      maxS.xValues.append(x);
      maxS.yValues.append(r.maxMs);
    }
    if (!rankCats.isEmpty()) {
      minS.categories = rankCats;
      avgS.categories = rankCats;
      maxS.categories = rankCats;
      ds.series.append(std::move(minS));
      ds.series.append(std::move(avgS));
      ds.series.append(std::move(maxS));
    }
  }
  return ds;
}

PlotDataset PlotDataset::fromCaliperReport(const core::CaliperParsedReport& report,
                                           const QString& title,
                                           const QString& filterText) {
  PlotDataset ds;
  ds.source = PlotSourceKind::Caliper;
  ds.recommendedChartType = PlotChartType::Bar;
  ds.title = !title.trimmed().isEmpty() ? title.trimmed() : QStringLiteral("Caliper Region Timings");
  ds.subtitle = report.metadataSummary;
  ds.xAxisLabel = QStringLiteral("Region");
  ds.unit = detectUnitFromHeaders(report.headers, report.columnTooltips);
  ds.yAxisLabel = ds.unit.isEmpty() ? QStringLiteral("Value")
                                    : QStringLiteral("Time (%1)").arg(ds.unit);

  if (report.headers.isEmpty() || report.rows.isEmpty()) return ds;

  const int colCount = static_cast<int>(report.headers.size());
  const int regionCol =
      (report.regionColumn >= 0 && report.regionColumn < colCount) ? report.regionColumn : 0;
  const QString needle = filterText.trimmed();

  // Filter matching rows first.
  QVector<QStringList> filteredRows;
  for (const auto& row : report.rows) {
    if (rowMatchesFilter(row, needle)) filteredRows.append(row);
  }
  if (filteredRows.isEmpty()) return ds;

  // Identify numeric columns (excluding the region column and non-numeric text columns).
  QVector<int> numericCols;
  for (int c = 0; c < colCount; ++c) {
    if (c == regionCol) continue;
    int validCount = 0;
    for (const auto& row : filteredRows) {
      if (c < row.size() && parseNumericCell(row[c], nullptr)) ++validCount;
    }
    if (validCount > 0) numericCols.append(c);
  }
  if (numericCols.isEmpty()) return ds;

  // Prefer timing columns if there are many numeric columns (cap at 5 series for legibility).
  QVector<int> selectedCols;
  for (int c : numericCols) {
    const QString h = report.headers[c].toLower();
    if (h.contains(QStringLiteral("time")) || h.contains(QStringLiteral("avg")) ||
        h.contains(QStringLiteral("min")) || h.contains(QStringLiteral("max")) ||
        h.contains(QStringLiteral("total"))) {
      selectedCols.append(c);
    }
  }
  if (selectedCols.isEmpty()) selectedCols = numericCols;
  if (selectedCols.size() > 5) selectedCols.resize(5);

  QStringList categories;
  categories.reserve(filteredRows.size());
  for (int r = 0; r < filteredRows.size(); ++r) {
    QString cat = (regionCol < filteredRows[r].size()) ? filteredRows[r][regionCol].trimmed() : QString();
    if (cat.isEmpty()) cat = QStringLiteral("Row %1").arg(r + 1);
    categories.append(cat);
  }

  for (int c : selectedCols) {
    PlotSeries s;
    s.name = report.headers[c].trimmed();
    s.categories = categories;
    s.unit = (s.name.contains(QLatin1Char('%')) || s.name.contains(QStringLiteral("percent"), Qt::CaseInsensitive))
                 ? QStringLiteral("%")
                 : ds.unit;
    s.xValues.reserve(filteredRows.size());
    s.yValues.reserve(filteredRows.size());
    for (int r = 0; r < filteredRows.size(); ++r) {
      double val = 0.0;
      if (c < filteredRows[r].size()) (void)parseNumericCell(filteredRows[r][c], &val);
      s.xValues.append(static_cast<double>(r));
      s.yValues.append(val);
    }
    ds.series.append(std::move(s));
  }
  return ds;
}

}  // namespace gridlock::ui
