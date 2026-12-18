/**
 * @file CaliperProfileModel.cpp
 * @brief Aggregate/trace `.cali` JSON & table parsing, flamegraph tree layout, and multi-run comparison.
 */

#include "CaliperProfileModel.hpp"

#include "../../../core/hpc/analysis/CaliperQueryParser.hpp"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <functional>

namespace gridlock::ui {

namespace {

bool readDoubleField(const QJsonObject& obj, const QStringList& keys, double* outVal) {
  for (const QString& k : keys) {
    if (!obj.contains(k)) continue;
    const QJsonValue v = obj.value(k);
    if (v.isDouble()) {
      const double d = v.toDouble();
      if (std::isfinite(d)) {
        if (outVal) *outVal = d;
        return true;
      }
    } else if (v.isString()) {
      bool ok = false;
      const double d = v.toString().trimmed().toDouble(&ok);
      if (ok && std::isfinite(d)) {
        if (outVal) *outVal = d;
        return true;
      }
    }
  }
  return false;
}

bool readDoubleContaining(const QJsonObject& obj, const QString& needle, double* outVal,
                          QString* matchedKey = nullptr) {
  for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
    if (!it.key().contains(needle, Qt::CaseInsensitive)) continue;
    const QJsonValue v = it.value();
    double d = 0.0;
    bool ok = false;
    if (v.isDouble()) {
      d = v.toDouble();
      ok = std::isfinite(d);
    } else if (v.isString()) {
      d = v.toString().trimmed().toDouble(&ok);
      ok = ok && std::isfinite(d);
    }
    if (ok) {
      if (outVal) *outVal = d;
      if (matchedKey) *matchedKey = it.key();
      return true;
    }
  }
  return false;
}

QString jsonValueToString(const QJsonValue& v) {
  if (v.isString()) return v.toString();
  if (v.isBool()) return v.toBool() ? QStringLiteral("true") : QStringLiteral("false");
  if (v.isDouble()) return QString::number(v.toDouble(), 'g', 10);
  if (v.isArray()) {
    QStringList parts;
    for (const auto& item : v.toArray()) parts.append(jsonValueToString(item));
    return parts.join(QStringLiteral("/"));
  }
  return {};
}

QString extractPathFromRecord(const QJsonObject& rec) {
  static const QStringList kPathKeys = {
      QStringLiteral("path"), QStringLiteral("region"), QStringLiteral("annotation"),
      QStringLiteral("function"), QStringLiteral("loop"), QStringLiteral("mpi.function")};
  for (const QString& k : kPathKeys) {
    if (!rec.contains(k)) continue;
    QString val = jsonValueToString(rec.value(k)).trimmed();
    if (!val.isEmpty()) return val;
  }
  for (auto it = rec.constBegin(); it != rec.constEnd(); ++it) {
    if (it.key().startsWith(QStringLiteral("event.begin#")) ||
        it.key().startsWith(QStringLiteral("event.end#"))) {
      const QString val = jsonValueToString(it.value()).trimmed();
      if (!val.isEmpty()) return val;
    }
  }
  return {};
}

QString extractLaneFromRecord(const QJsonObject& rec) {
  QString rankStr;
  if (rec.contains(QStringLiteral("mpi.rank"))) {
    rankStr = QStringLiteral("Rank %1").arg(jsonValueToString(rec.value(QStringLiteral("mpi.rank"))));
  }
  QString threadStr;
  static const QStringList kThreadKeys = {
      QStringLiteral("omp.thread.id"), QStringLiteral("pthread.id"), QStringLiteral("thread.id")};
  for (const QString& tk : kThreadKeys) {
    if (rec.contains(tk)) {
      threadStr = QStringLiteral("Thread %1").arg(jsonValueToString(rec.value(tk)));
      break;
    }
  }
  if (!rankStr.isEmpty() && !threadStr.isEmpty()) return rankStr + QStringLiteral(" / ") + threadStr;
  if (!rankStr.isEmpty()) return rankStr;
  if (!threadStr.isEmpty()) return threadStr;
  return QStringLiteral("Process 0");
}

void computeMissingExclusiveTimes(QVector<CaliperSpan>& spans) {
  // Group direct children inclusive times by parentPath to derive exclusiveMs when not provided.
  QMap<QString, double> childSumByParent;
  for (const auto& sp : spans) {
    const QString parent = CaliperProfileModel::parentPathOf(sp.path);
    if (!parent.isEmpty()) {
      childSumByParent[parent] += sp.inclusiveMs;
    }
  }
  for (auto& sp : spans) {
    if (sp.exclusiveMs <= 0.0 && sp.inclusiveMs > 0.0) {
      const double childSum = childSumByParent.value(sp.path, 0.0);
      sp.exclusiveMs = (std::max)(0.0, sp.inclusiveMs - childSum);
    }
  }
}

}  // namespace

QString CaliperProfileModel::leafName(const QString& path) {
  const QString cleaned = path.trimmed();
  const int slash = static_cast<int>(cleaned.lastIndexOf(QLatin1Char('/')));
  return (slash >= 0 && slash + 1 < cleaned.size()) ? cleaned.mid(slash + 1) : cleaned;
}

QString CaliperProfileModel::parentPathOf(const QString& path) {
  const QString cleaned = path.trimmed();
  const int slash = static_cast<int>(cleaned.lastIndexOf(QLatin1Char('/')));
  return (slash > 0) ? cleaned.left(slash) : QString();
}

CaliperRun CaliperProfileModel::parseFromRawOutput(const QString& rawOutput,
                                                   const QString& filePath,
                                                   const QString& label) {
  CaliperRun run;
  run.filePath = filePath;
  run.label = !label.trimmed().isEmpty()
                  ? label.trimmed()
                  : (!filePath.trimmed().isEmpty() ? QFileInfo(filePath).fileName()
                                                   : QStringLiteral("Caliper Run"));

  const QString trimmed = rawOutput.trimmed();
  if (trimmed.isEmpty()) return run;

  // Attempt structured JSON parsing first (`FORMAT json(object)` or `FORMAT json`).
  QJsonParseError jsonErr;
  const QJsonDocument doc = QJsonDocument::fromJson(trimmed.toUtf8(), &jsonErr);
  if (jsonErr.error == QJsonParseError::NoError && (doc.isObject() || doc.isArray())) {
    QJsonArray records;
    if (doc.isObject()) {
      const QJsonObject root = doc.object();
      if (root.contains(QStringLiteral("globals")) && root.value(QStringLiteral("globals")).isObject()) {
        const QJsonObject globals = root.value(QStringLiteral("globals")).toObject();
        for (auto it = globals.constBegin(); it != globals.constEnd(); ++it) {
          const QString v = jsonValueToString(it.value()).trimmed();
          if (!v.isEmpty()) run.metadata.insert(it.key(), v);
        }
      }
      if (root.contains(QStringLiteral("records")) && root.value(QStringLiteral("records")).isArray()) {
        records = root.value(QStringLiteral("records")).toArray();
      }
    } else if (doc.isArray()) {
      records = doc.array();
    }

    bool anyTimestamps = false;
    double maxEndUs = 0.0;
    double minStartUs = 0.0;
    bool haveStart = false;

    for (const QJsonValue& rv : records) {
      if (!rv.isObject()) continue;
      const QJsonObject rec = rv.toObject();
      QString path = extractPathFromRecord(rec);
      if (path.isEmpty()) path = QStringLiteral("(root)");

      CaliperSpan sp;
      sp.path = path;
      sp.name = leafName(path);
      sp.depth = static_cast<int>(path.count(QLatin1Char('/')));
      sp.lane = extractLaneFromRecord(rec);

      for (auto it = rec.constBegin(); it != rec.constEnd(); ++it) {
        sp.attributes.insert(it.key(), jsonValueToString(it.value()));
      }

      // Check for timestamped trace fields (`time.offset` + `time.duration` or `time.duration.ns`).
      double offsetVal = 0.0;
      const bool hasOffset = readDoubleField(
          rec,
          {QStringLiteral("time.offset"), QStringLiteral("time.offset.us"),
           QStringLiteral("time.offset.ns"), QStringLiteral("time.timestamp")},
          &offsetVal);
      double durVal = 0.0;
      QString durKey;
      bool hasDur = readDoubleField(
          rec,
          {QStringLiteral("time.duration.us"), QStringLiteral("time.duration.ns"),
           QStringLiteral("time.duration"),
           QStringLiteral("avg#inclusive#sum#time.duration"),
           QStringLiteral("sum#inclusive#sum#time.duration"),
           QStringLiteral("max#inclusive#sum#time.duration"),
           QStringLiteral("avg#scale#sum#time.duration.ns"),
           QStringLiteral("sum#scale#sum#time.duration.ns")},
          &durVal);
      if (!hasDur) {
        hasDur = readDoubleContaining(rec, QStringLiteral("inclusive#sum#time.duration"), &durVal, &durKey) ||
                 readDoubleContaining(rec, QStringLiteral("time.duration"), &durVal, &durKey);
      }

      // Convert seconds -> ms (Caliper `time.duration` and `scale#sum#time.duration.ns` are in seconds;
      // raw `time.duration.ns` without `scale#` is in nanoseconds; `time.duration.us` is microseconds).
      double inclusiveMs = 0.0;
      if (hasDur) {
        if (rec.contains(QStringLiteral("time.duration.us"))) {
          inclusiveMs = durVal / 1000.0;
        } else if (rec.contains(QStringLiteral("time.duration.ns")) &&
                   !durKey.contains(QStringLiteral("scale#"))) {
          inclusiveMs = durVal / 1e6;
        } else {
          inclusiveMs = durVal * 1000.0;
        }
      }
      sp.inclusiveMs = (std::max)(0.0, inclusiveMs);

      double exclSec = 0.0;
      if (readDoubleField(rec,
                          {QStringLiteral("avg#scale#sum#time.duration.ns"),
                           QStringLiteral("sum#scale#sum#time.duration.ns")},
                          &exclSec)) {
        sp.exclusiveMs = (std::max)(0.0, exclSec * 1000.0);
      }

      double cntVal = 0.0;
      if (readDoubleField(rec,
                          {QStringLiteral("avg#sum#rc.count"), QStringLiteral("sum#rc.count"),
                           QStringLiteral("count")},
                          &cntVal) &&
          cntVal >= 1.0) {
        sp.count = static_cast<uint64_t>(std::llround(cntVal));
      }

      if (hasOffset) {
        anyTimestamps = true;
        double startUs = offsetVal;
        if (rec.contains(QStringLiteral("time.offset.ns"))) {
          startUs = offsetVal / 1000.0;
        } else if (rec.contains(QStringLiteral("time.offset")) &&
                   !rec.contains(QStringLiteral("time.offset.us"))) {
          startUs = offsetVal * 1e6;
        }
        const double durUs = (std::max)(1.0, sp.inclusiveMs * 1000.0);
        sp.startUs = startUs;
        sp.endUs = startUs + durUs;
        if (!haveStart) {
          minStartUs = sp.startUs;
          haveStart = true;
        } else {
          minStartUs = (std::min)(minStartUs, sp.startUs);
        }
        maxEndUs = (std::max)(maxEndUs, sp.endUs);
      }

      run.spans.append(std::move(sp));
    }

    run.hasTimestamps = anyTimestamps;
    if (anyTimestamps && haveStart) {
      for (auto& sp : run.spans) {
        sp.startUs = (std::max)(0.0, sp.startUs - minStartUs);
        sp.endUs = (std::max)(sp.startUs, sp.endUs - minStartUs);
      }
      run.totalDurationMs = (std::max)(0.001, (maxEndUs - minStartUs) / 1000.0);
    } else {
      computeMissingExclusiveTimes(run.spans);
      double topSum = 0.0;
      for (const auto& sp : run.spans) {
        if (parentPathOf(sp.path).isEmpty()) topSum += sp.inclusiveMs;
      }
      if (topSum <= 0.0) {
        for (const auto& sp : run.spans) topSum = (std::max)(topSum, sp.inclusiveMs);
      }
      run.totalDurationMs = topSum;
    }

    if (!run.spans.isEmpty()) return run;
  }

  // Fallback to tabular `cali-query` parser (`-t` / `runtime-report`).
  const auto parsed = core::CaliperQueryParser::parseTabularOutput(rawOutput);
  if (parsed.headers.isEmpty() || parsed.rows.isEmpty()) return run;
  if (!parsed.metadataSummary.isEmpty()) {
    run.metadata.insert(QStringLiteral("summary"), parsed.metadataSummary);
  }

  const int regionCol = std::clamp(parsed.regionColumn, 0, static_cast<int>(parsed.headers.size()) - 1);
  int timeCol = -1;
  for (int c = 0; c < parsed.headers.size(); ++c) {
    if (c == regionCol) continue;
    const QString h = parsed.headers[c].toLower();
    if (h.contains(QStringLiteral("avg")) || h.contains(QStringLiteral("total")) ||
        h.contains(QStringLiteral("time"))) {
      timeCol = c;
      break;
    }
  }
  if (timeCol < 0 && parsed.headers.size() > 1) timeCol = (regionCol == 0) ? 1 : 0;

  for (const auto& row : parsed.rows) {
    if (regionCol >= row.size()) continue;
    QString path = row[regionCol].trimmed();
    if (path.isEmpty()) continue;
    CaliperSpan sp;
    sp.path = path;
    sp.name = leafName(path);
    sp.depth = static_cast<int>(path.count(QLatin1Char('/')));
    sp.lane = QStringLiteral("All Ranks");
    for (int c = 0; c < parsed.headers.size() && c < row.size(); ++c) {
      sp.attributes.insert(parsed.headers[c], row[c].trimmed());
    }
    if (timeCol >= 0 && timeCol < row.size()) {
      bool ok = false;
      const double sec = row[timeCol].trimmed().toDouble(&ok);
      if (ok && std::isfinite(sec)) sp.inclusiveMs = (std::max)(0.0, sec * 1000.0);
    }
    run.spans.append(std::move(sp));
  }

  computeMissingExclusiveTimes(run.spans);
  double topSum = 0.0;
  for (const auto& sp : run.spans) {
    if (parentPathOf(sp.path).isEmpty()) topSum += sp.inclusiveMs;
  }
  run.totalDurationMs = topSum;
  return run;
}

QVector<CaliperFlameFrame> CaliperProfileModel::buildFlamegraphFrames(
    const CaliperRun& run,
    const QString& zoomRootPath,
    const QMap<QString, double>* deltaPctByPath) {
  QVector<CaliperFlameFrame> frames;
  if (run.spans.isEmpty()) return frames;

  // Aggregate spans by normalized path.
  struct AggNode {
    QString path;
    QString name;
    QString parentPath;
    double inclusiveMs = 0.0;
    double exclusiveMs = 0.0;
    uint64_t count = 0;
    QMap<QString, QString> attributes;
    QStringList children;
  };

  QMap<QString, AggNode> nodes;
  for (const auto& sp : run.spans) {
    auto& n = nodes[sp.path];
    if (n.path.isEmpty()) {
      n.path = sp.path;
      n.name = sp.name.isEmpty() ? leafName(sp.path) : sp.name;
      n.parentPath = parentPathOf(sp.path);
      n.attributes = sp.attributes;
    }
    n.inclusiveMs += sp.inclusiveMs;
    n.exclusiveMs += sp.exclusiveMs;
    n.count += std::max<uint64_t>(1, sp.count);
  }

  // Ensure intermediate ancestors exist so no child is orphaned.
  const QStringList initialKeys = nodes.keys();
  for (const QString& p : initialKeys) {
    QString cur = parentPathOf(p);
    while (!cur.isEmpty()) {
      if (!nodes.contains(cur)) {
        AggNode synth;
        synth.path = cur;
        synth.name = leafName(cur);
        synth.parentPath = parentPathOf(cur);
        synth.count = 1;
        nodes.insert(cur, std::move(synth));
      }
      cur = parentPathOf(cur);
    }
  }

  // Link parents to children.
  QStringList rootPaths;
  for (auto it = nodes.begin(); it != nodes.end(); ++it) {
    if (it->parentPath.isEmpty() || !nodes.contains(it->parentPath)) {
      rootPaths.append(it.key());
    } else {
      nodes[it->parentPath].children.append(it.key());
    }
  }

  // Propagate child inclusive sums upward if any synthetic parent had 0 duration,
  // and recompute exclusiveMs safely.
  std::function<double(const QString&)> finalizeNode = [&](const QString& path) -> double {
    auto& n = nodes[path];
    std::sort(n.children.begin(), n.children.end(), [&](const QString& a, const QString& b) {
      return nodes[a].inclusiveMs > nodes[b].inclusiveMs;
    });
    double childSum = 0.0;
    for (const QString& ch : n.children) childSum += finalizeNode(ch);
    if (n.inclusiveMs < childSum) n.inclusiveMs = childSum;
    n.exclusiveMs = (std::max)(0.0, n.inclusiveMs - childSum);
    return n.inclusiveMs;
  };
  std::sort(rootPaths.begin(), rootPaths.end(), [&](const QString& a, const QString& b) {
    return nodes[a].inclusiveMs > nodes[b].inclusiveMs;
  });
  double globalTotalMs = 0.0;
  for (const QString& r : rootPaths) globalTotalMs += finalizeNode(r);
  if (globalTotalMs <= 0.0) globalTotalMs = 1.0;

  const QString zoomKey = zoomRootPath.trimmed();
  const bool zoomed = !zoomKey.isEmpty() && nodes.contains(zoomKey);
  const double rootSpanMs =
      zoomed ? (std::max)(1e-9, nodes[zoomKey].inclusiveMs) : globalTotalMs;

  std::function<void(const QString&, int, double, double)> layoutSubtree =
      [&](const QString& path, int depth, double startFrac, double parentMs) {
        const auto& n = nodes[path];
        const double widthFrac = std::clamp(n.inclusiveMs / rootSpanMs, 0.0, 1.0);
        if (widthFrac <= 1e-6) return;

        CaliperFlameFrame f;
        f.path = n.path;
        f.name = n.name;
        f.parentPath = n.parentPath;
        f.depth = depth;
        f.startFrac = startFrac;
        f.widthFrac = widthFrac;
        f.inclusiveMs = n.inclusiveMs;
        f.exclusiveMs = n.exclusiveMs;
        f.pctOfParent = (parentMs > 0.0) ? std::clamp((n.inclusiveMs / parentMs) * 100.0, 0.0, 100.0) : 100.0;
        f.pctOfTotal = std::clamp((n.inclusiveMs / globalTotalMs) * 100.0, 0.0, 100.0);
        f.count = n.count;
        f.attributes = n.attributes;
        if (deltaPctByPath && deltaPctByPath->contains(n.path)) {
          f.deltaPct = deltaPctByPath->value(n.path);
        }
        frames.append(std::move(f));

        double cursor = startFrac;
        for (const QString& ch : n.children) {
          const double chWidth = std::clamp(nodes[ch].inclusiveMs / rootSpanMs, 0.0, 1.0);
          layoutSubtree(ch, depth + 1, cursor, n.inclusiveMs);
          cursor += chWidth;
        }
      };

  if (zoomed) {
    layoutSubtree(zoomKey, 0, 0.0, nodes[zoomKey].inclusiveMs);
  } else {
    // Synthetic "All" root frame at depth 0 if multiple top-level roots exist.
    double cursor = 0.0;
    const int baseDepth = (rootPaths.size() > 1) ? 1 : 0;
    if (rootPaths.size() > 1) {
      CaliperFlameFrame allFrame;
      allFrame.path = QStringLiteral("All");
      allFrame.name = QStringLiteral("All");
      allFrame.depth = 0;
      allFrame.startFrac = 0.0;
      allFrame.widthFrac = 1.0;
      allFrame.inclusiveMs = globalTotalMs;
      allFrame.exclusiveMs = 0.0;
      allFrame.pctOfParent = 100.0;
      allFrame.pctOfTotal = 100.0;
      frames.append(std::move(allFrame));
    }
    for (const QString& r : rootPaths) {
      const double rw = std::clamp(nodes[r].inclusiveMs / rootSpanMs, 0.0, 1.0);
      layoutSubtree(r, baseDepth, cursor, globalTotalMs);
      cursor += rw;
    }
  }
  return frames;
}

QVector<CaliperComparisonRow> CaliperProfileModel::buildComparisonRows(
    const QVector<CaliperRun>& runs) {
  QVector<CaliperComparisonRow> rows;
  if (runs.isEmpty()) return rows;

  QVector<QMap<QString, double>> perRunMap(runs.size());
  QSet<QString> allPaths;
  for (int i = 0; i < runs.size(); ++i) {
    for (const auto& sp : runs[i].spans) {
      perRunMap[i][sp.path] += sp.inclusiveMs;
      allPaths.insert(sp.path);
    }
  }

  for (const QString& path : allPaths) {
    CaliperComparisonRow row;
    row.path = path;
    row.name = leafName(path);
    row.runInclusiveMs.resize(runs.size());
    for (int i = 0; i < runs.size(); ++i) {
      row.runInclusiveMs[i] = perRunMap[i].value(path, 0.0);
    }
    row.presentInBaseline = perRunMap[0].contains(path);
    row.baselineMs = row.runInclusiveMs[0];
    if (runs.size() >= 2) {
      row.presentInCompare = perRunMap[1].contains(path);
      row.compareMs = row.runInclusiveMs[1];
      row.deltaMs = row.compareMs - row.baselineMs;
      if (row.baselineMs > 1e-9) {
        row.deltaPct = (row.deltaMs / row.baselineMs) * 100.0;
      } else if (row.compareMs > 1e-9) {
        row.deltaPct = 100.0;
      } else {
        row.deltaPct = 0.0;
      }
    }
    rows.append(std::move(row));
  }

  std::sort(rows.begin(), rows.end(), [](const CaliperComparisonRow& a, const CaliperComparisonRow& b) {
    const double aMax = (std::max)(a.baselineMs, a.compareMs);
    const double bMax = (std::max)(b.baselineMs, b.compareMs);
    return aMax > bMax;
  });
  return rows;
}

PlotDataset CaliperProfileModel::buildComparisonPlotDataset(const QVector<CaliperRun>& runs,
                                                            int maxRegions) {
  PlotDataset ds;
  ds.source = PlotSourceKind::Caliper;
  ds.recommendedChartType = PlotChartType::Bar;
  ds.title = QStringLiteral("Caliper Run Comparison");
  ds.xAxisLabel = QStringLiteral("Region");
  ds.yAxisLabel = QStringLiteral("Inclusive Time (ms)");
  ds.unit = QStringLiteral("ms");

  const auto rows = buildComparisonRows(runs);
  if (rows.isEmpty() || runs.isEmpty()) return ds;

  const int limit = std::clamp(maxRegions, 1, static_cast<int>(rows.size()));
  QStringList cats;
  cats.reserve(limit);
  for (int i = 0; i < limit; ++i) cats.append(rows[i].path);

  for (int r = 0; r < runs.size(); ++r) {
    PlotSeries s;
    s.name = runs[r].label.isEmpty() ? QStringLiteral("Run %1").arg(r + 1) : runs[r].label;
    s.unit = QStringLiteral("ms");
    s.categories = cats;
    s.xValues.reserve(limit);
    s.yValues.reserve(limit);
    for (int i = 0; i < limit; ++i) {
      s.xValues.append(static_cast<double>(i));
      s.yValues.append(r < rows[i].runInclusiveMs.size() ? rows[i].runInclusiveMs[r] : 0.0);
    }
    ds.series.append(std::move(s));
  }
  return ds;
}

}  // namespace gridlock::ui
