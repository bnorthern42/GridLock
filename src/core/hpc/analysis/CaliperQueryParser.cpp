/// @file CaliperQueryParser.cpp
/// @brief Implementation of LLNL `cali-query` JSON and tabular/tree output parser.

#include "CaliperQueryParser.hpp"

#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <limits>

namespace gridlock::core {

namespace {

bool isDividerLine(const QString& trimmed) {
  if (trimmed.isEmpty()) return true;
  for (QChar ch : trimmed) {
    if (ch != QLatin1Char('-') && ch != QLatin1Char('=') &&
        ch != QLatin1Char('+') && ch != QLatin1Char('|') && !ch.isSpace()) {
      return false;
    }
  }
  return true;
}

QStringList splitColumns(const QString& line, bool preserveLeadingIndent) {
  if (line.contains(QLatin1Char('\t'))) {
    QStringList parts = line.split(QLatin1Char('\t'));
    for (int i = 0; i < parts.size(); ++i) {
      if (i == 0 && preserveLeadingIndent) {
        while (!parts[i].isEmpty() && parts[i].back().isSpace()) parts[i].chop(1);
      } else {
        parts[i] = parts[i].trimmed();
      }
    }
    while (!parts.isEmpty() && parts.back().isEmpty()) parts.removeLast();
    return parts;
  }

  int firstNonSpace = 0;
  while (firstNonSpace < line.size() && line[firstNonSpace].isSpace()) {
    ++firstNonSpace;
  }
  if (firstNonSpace >= line.size()) return {};

  const QString leading = preserveLeadingIndent ? line.left(firstNonSpace) : QString();
  const QString rest = line.mid(firstNonSpace);
  static const QRegularExpression kMultiSpaceRx(QStringLiteral("\\s{2,}"));
  QStringList cols = rest.split(kMultiSpaceRx, Qt::SkipEmptyParts);
  for (QString& c : cols) c = c.trimmed();
  if (!cols.isEmpty() && !leading.isEmpty()) {
    cols[0].prepend(leading);
  }
  return cols;
}

bool looksLikeHeaderRow(const QStringList& cols) {
  if (cols.size() < 2) return false;
  const QString joined = cols.join(QLatin1Char(' ')).toLower();
  return joined.contains(QStringLiteral("path")) ||
         joined.contains(QStringLiteral("region")) ||
         joined.contains(QStringLiteral("time")) ||
         joined.contains(QStringLiteral("inclusive")) ||
         joined.contains(QStringLiteral("exclusive")) ||
         joined.contains(QStringLiteral("rank")) ||
         joined.contains(QStringLiteral("spot.channel"));
}

bool isIgnoredJsonAttribute(const QString& key) {
  return key.startsWith(QLatin1String("avg.sum#")) ||
         key.startsWith(QLatin1String("avg.count#")) ||
         key == QLatin1String("cali.attribute.name") ||
         key == QLatin1String("attribute.alias") ||
         key == QLatin1String("attribute.unit");
}

int jsonColumnPriority(const QString& key, const QString& regionKey) {
  if (key == regionKey) return 0;
  if (key == QLatin1String("avg#inclusive#sum#time.duration")) return 10;
  if (key == QLatin1String("min#inclusive#sum#time.duration")) return 11;
  if (key == QLatin1String("max#inclusive#sum#time.duration")) return 12;
  if (key == QLatin1String("sum#inclusive#sum#time.duration")) return 13;
  if (key.contains(QLatin1String("percent"), Qt::CaseInsensitive)) return 15;
  if (key == QLatin1String("avg#scale#sum#time.duration.ns")) return 20;
  if (key == QLatin1String("min#scale#sum#time.duration.ns")) return 21;
  if (key == QLatin1String("max#scale#sum#time.duration.ns")) return 22;
  if (key == QLatin1String("sum#scale#sum#time.duration.ns")) return 23;
  if (key == QLatin1String("sum#sum#rc.count")) return 30;
  if (key == QLatin1String("avg#sum#rc.count")) return 31;
  if (key == QLatin1String("min#sum#rc.count")) return 32;
  if (key == QLatin1String("max#sum#rc.count")) return 33;
  if (key == QLatin1String("min#min#aggregate.slot")) return 90;
  if (key == QLatin1String("spot.channel")) return 95;
  return 50;
}

QString defaultAliasForKey(const QString& key, const QString& regionKey) {
  if (key == regionKey && (key == QLatin1String("path") || key == QLatin1String("region"))) {
    return QStringLiteral("Region");
  }
  if (key == QLatin1String("min#inclusive#sum#time.duration")) return QStringLiteral("Min time/rank");
  if (key == QLatin1String("max#inclusive#sum#time.duration")) return QStringLiteral("Max time/rank");
  if (key == QLatin1String("avg#inclusive#sum#time.duration")) return QStringLiteral("Avg time/rank");
  if (key == QLatin1String("sum#inclusive#sum#time.duration")) return QStringLiteral("Total time");
  if (key == QLatin1String("min#scale#sum#time.duration.ns")) return QStringLiteral("Min time/rank (exc)");
  if (key == QLatin1String("max#scale#sum#time.duration.ns")) return QStringLiteral("Max time/rank (exc)");
  if (key == QLatin1String("avg#scale#sum#time.duration.ns")) return QStringLiteral("Avg time/rank (exc)");
  if (key == QLatin1String("sum#scale#sum#time.duration.ns")) return QStringLiteral("Total time (exc)");
  if (key == QLatin1String("min#sum#rc.count")) return QStringLiteral("Calls/rank (min)");
  if (key == QLatin1String("avg#sum#rc.count")) return QStringLiteral("Calls/rank (avg)");
  if (key == QLatin1String("max#sum#rc.count")) return QStringLiteral("Calls/rank (max)");
  if (key == QLatin1String("sum#sum#rc.count")) return QStringLiteral("Calls (total)");
  if (key == QLatin1String("min#min#aggregate.slot")) return QStringLiteral("Node order");
  return key;
}

QString formatJsonCellValue(const QJsonValue& val, const QString& attrType, const QString& attrUnit) {
  if (val.isUndefined() || val.isNull()) return {};
  if (val.isString()) return val.toString();
  if (val.isBool()) return val.toBool() ? QStringLiteral("true") : QStringLiteral("false");
  if (val.isDouble()) {
    const double d = val.toDouble();
    const bool isIntType = (attrType == QLatin1String("int") || attrType == QLatin1String("uint") ||
                            attrUnit == QLatin1String("count"));
    if (isIntType || (attrType != QLatin1String("double") && attrUnit != QLatin1String("sec") &&
                      std::fabs(d - std::round(d)) < 1e-12 && std::fabs(d) < 9e15)) {
      return QString::number(static_cast<qint64>(std::llround(d)));
    }
    return QString::number(d, 'f', 6);
  }
  return QString::fromUtf8(QJsonDocument(val.toObject()).toJson(QJsonDocument::Compact));
}

struct HeaderSpan {
  QString title;
  int start = 0;
  int end = 0;
};

// Matches real `cali-query -t` headers where multi-word column aliases are separated by a single space.
QVector<HeaderSpan> parseFixedWidthCaliHeader(const QString& headerLine) {
  static const QStringList kKnownPhrases = {
      QStringLiteral("Min time/rank (exc)"),
      QStringLiteral("Max time/rank (exc)"),
      QStringLiteral("Avg time/rank (exc)"),
      QStringLiteral("Total time (exc)"),
      QStringLiteral("Calls/rank (min)"),
      QStringLiteral("Calls/rank (avg)"),
      QStringLiteral("Calls/rank (max)"),
      QStringLiteral("Calls (total)"),
      QStringLiteral("Min time/rank"),
      QStringLiteral("Max time/rank"),
      QStringLiteral("Avg time/rank"),
      QStringLiteral("Total time"),
      QStringLiteral("Node order"),
      QStringLiteral("Inclusive time"),
      QStringLiteral("Exclusive time"),
      QStringLiteral("Time %"),
      QStringLiteral("spot.channel"),
      QStringLiteral("region"),
      QStringLiteral("Path"),
  };

  QVector<HeaderSpan> spans;
  int pos = 0;
  const int n = headerLine.size();
  while (pos < n) {
    while (pos < n && headerLine[pos].isSpace()) ++pos;
    if (pos >= n) break;

    bool matchedKnown = false;
    for (const QString& phrase : kKnownPhrases) {
      if (pos + phrase.size() <= n &&
          headerLine.mid(pos, phrase.size()).compare(phrase, Qt::CaseInsensitive) == 0) {
        const int after = pos + phrase.size();
        if (after == n || headerLine[after].isSpace()) {
          spans.push_back({headerLine.mid(pos, phrase.size()), pos, after});
          pos = after;
          matchedKnown = true;
          break;
        }
      }
    }
    if (matchedKnown) continue;

    // Fallback: consume until next run of 2+ spaces or next known phrase boundary.
    int end = pos;
    while (end < n) {
      if (headerLine[end].isSpace()) {
        if (end + 1 >= n || headerLine[end + 1].isSpace()) break;
        bool nextIsKnown = false;
        for (const QString& phrase : kKnownPhrases) {
          if (end + 1 + phrase.size() <= n &&
              headerLine.mid(end + 1, phrase.size()).compare(phrase, Qt::CaseInsensitive) == 0) {
            const int after = end + 1 + phrase.size();
            if (after == n || headerLine[after].isSpace()) {
              nextIsKnown = true;
              break;
            }
          }
        }
        if (nextIsKnown) break;
      }
      ++end;
    }
    spans.push_back({headerLine.mid(pos, end - pos).trimmed(), pos, end});
    pos = end;
  }
  return spans;
}

QStringList sliceFixedWidthRow(const QString& line, const QVector<HeaderSpan>& spans) {
  QStringList row;
  row.reserve(spans.size());
  const int len = line.size();
  for (int i = 0; i < spans.size(); ++i) {
    int colStart = spans[i].start;
    int colEnd = (i + 1 < spans.size()) ? spans[i + 1].start : len;
    if (colStart >= len) {
      row.append(QString());
      continue;
    }
    // Snap colStart right if a previous column's token bled across the nominal boundary.
    if (i > 0 && colStart > 0 && !line[colStart].isSpace() && !line[colStart - 1].isSpace()) {
      while (colStart < len && !line[colStart].isSpace()) ++colStart;
    }
    // Snap colEnd right if a token in this column crosses the nominal end boundary.
    int actualEnd = (std::min)(colEnd, len);
    if (i + 1 < spans.size() && actualEnd > colStart && actualEnd < len &&
        !line[actualEnd - 1].isSpace() && !line[actualEnd].isSpace()) {
      while (actualEnd < len && !line[actualEnd].isSpace()) ++actualEnd;
    }
    row.append(line.mid(colStart, (std::max)(0, actualEnd - colStart)).trimmed());
  }
  return row;
}

void normalizeSpotTabularReport(CaliperParsedReport& report, QStringList& metadataLines) {
  int regionIdx = -1;
  int spotChannelIdx = -1;
  for (int i = 0; i < report.headers.size(); ++i) {
    const QString low = report.headers[i].trimmed().toLower();
    if (regionIdx < 0 && (low == QLatin1String("region") || low == QLatin1String("path"))) {
      regionIdx = i;
    }
    if (spotChannelIdx < 0 && low == QLatin1String("spot.channel")) {
      spotChannelIdx = i;
    }
  }
  if (regionIdx <= 0 && spotChannelIdx < 0) return;

  bool dropConstantChannel = false;
  QString constantChannel;
  if (spotChannelIdx >= 0 && !report.rows.isEmpty()) {
    QSet<QString> channels;
    for (const auto& r : report.rows) {
      if (spotChannelIdx < r.size() && !r[spotChannelIdx].trimmed().isEmpty()) {
        channels.insert(r[spotChannelIdx].trimmed());
      }
    }
    if (channels.size() == 1) {
      dropConstantChannel = true;
      constantChannel = *channels.begin();
      metadataLines.append(QStringLiteral("channel=%1").arg(constantChannel));
    }
  }

  QVector<int> order;
  order.reserve(report.headers.size());
  if (regionIdx >= 0) order.append(regionIdx);
  for (int i = 0; i < report.headers.size(); ++i) {
    if (i == regionIdx) continue;
    if (dropConstantChannel && i == spotChannelIdx) continue;
    order.append(i);
  }

  QStringList newHeaders;
  newHeaders.reserve(order.size());
  for (int idx : order) {
    QString h = report.headers[idx];
    if (idx == regionIdx && h.compare(QStringLiteral("region"), Qt::CaseInsensitive) == 0) {
      h = QStringLiteral("Region");
    }
    newHeaders.append(h);
  }

  QVector<QStringList> newRows;
  newRows.reserve(report.rows.size());
  for (const auto& r : report.rows) {
    QStringList nr;
    nr.reserve(order.size());
    for (int pos = 0; pos < order.size(); ++pos) {
      const int idx = order[pos];
      QString cell = (idx < r.size()) ? r[idx] : QString();
      if (pos == 0 && regionIdx >= 0 && cell.trimmed().isEmpty()) {
        cell = QStringLiteral("(uninstrumented)");
      }
      nr.append(cell);
    }
    newRows.append(nr);
  }

  report.headers = std::move(newHeaders);
  report.rows = std::move(newRows);
  report.regionColumn = 0;
}

}  // namespace

bool CaliperQueryParser::isCaliFilePath(const QString& filePath) {
  const QString trimmed = filePath.trimmed();
  if (trimmed.isEmpty()) return false;
  return QFileInfo(trimmed).suffix().compare(QStringLiteral("cali"), Qt::CaseInsensitive) == 0;
}

CaliperParsedReport CaliperQueryParser::parseJsonOutput(const QString& rawJson) {
  CaliperParsedReport report;
  const QByteArray bytes = rawJson.trimmed().toUtf8();
  if (bytes.isEmpty()) return report;

  QJsonParseError err;
  const QJsonDocument doc = QJsonDocument::fromJson(bytes, &err);
  if (err.error != QJsonParseError::NoError) return report;

  QJsonArray records;
  QJsonObject globals;
  QJsonObject attributes;
  if (doc.isObject()) {
    const QJsonObject root = doc.object();
    if (root.contains(QStringLiteral("records")) && root.value(QStringLiteral("records")).isArray()) {
      records = root.value(QStringLiteral("records")).toArray();
      globals = root.value(QStringLiteral("globals")).toObject();
      attributes = root.value(QStringLiteral("attributes")).toObject();
    } else {
      return report;
    }
  } else if (doc.isArray()) {
    records = doc.array();
  } else {
    return report;
  }

  if (records.isEmpty()) return report;

  QVector<QJsonObject> recObjs;
  recObjs.reserve(records.size());
  QSet<QString> keySet;
  QSet<QString> spotChannels;
  for (const QJsonValue& v : records) {
    if (!v.isObject()) continue;
    const QJsonObject obj = v.toObject();
    recObjs.append(obj);
    for (auto it = obj.begin(); it != obj.end(); ++it) {
      if (isIgnoredJsonAttribute(it.key())) continue;
      keySet.insert(it.key());
      if (it.key() == QLatin1String("spot.channel") && !it.value().toString().trimmed().isEmpty()) {
        spotChannels.insert(it.value().toString().trimmed());
      }
    }
  }
  if (recObjs.isEmpty()) return report;

  // Sort by Node order (`min#min#aggregate.slot`) ascending when present to preserve call hierarchy.
  const QString kNodeOrderKey = QStringLiteral("min#min#aggregate.slot");
  if (keySet.contains(kNodeOrderKey)) {
    std::stable_sort(recObjs.begin(), recObjs.end(), [&](const QJsonObject& a, const QJsonObject& b) {
      const double av = a.contains(kNodeOrderKey) ? a.value(kNodeOrderKey).toDouble()
                                                  : std::numeric_limits<double>::max();
      const double bv = b.contains(kNodeOrderKey) ? b.value(kNodeOrderKey).toDouble()
                                                  : std::numeric_limits<double>::max();
      return av < bv;
    });
  }

  static const QStringList kRegionCandidates = {
      QStringLiteral("path"),          QStringLiteral("region"),
      QStringLiteral("loop"),          QStringLiteral("function"),
      QStringLiteral("mpi.function"),  QStringLiteral("caliper.region"),
      QStringLiteral("event.end#region"), QStringLiteral("event.begin#region"),
  };
  QString regionKey;
  for (const QString& cand : kRegionCandidates) {
    if (keySet.contains(cand)) {
      regionKey = cand;
      break;
    }
  }

  QStringList metadataParts;
  if (const QString ver = globals.value(QStringLiteral("cali.caliper.version")).toString().trimmed();
      !ver.isEmpty()) {
    metadataParts.append(QStringLiteral("Caliper %1").arg(ver));
  }
  const QString spotChannelGlobal = globals.value(QStringLiteral("spot.channels")).toString().trimmed();
  const QString caliChannelGlobal = globals.value(QStringLiteral("cali.channel")).toString().trimmed();
  if (spotChannels.size() == 1) {
    metadataParts.append(QStringLiteral("channel=%1").arg(*spotChannels.begin()));
    keySet.remove(QStringLiteral("spot.channel"));
  } else if (!spotChannelGlobal.isEmpty()) {
    metadataParts.append(QStringLiteral("channel=%1").arg(spotChannelGlobal));
  } else if (!caliChannelGlobal.isEmpty()) {
    metadataParts.append(QStringLiteral("channel=%1").arg(caliChannelGlobal));
  }
  if (const QJsonValue ranksVal = globals.value(QStringLiteral("mpi.world.size")); !ranksVal.isUndefined() && !ranksVal.isNull()) {
    const QString ranksStr = ranksVal.isString() ? ranksVal.toString() : QString::number(ranksVal.toInt());
    if (!ranksStr.trimmed().isEmpty()) {
      metadataParts.append(QStringLiteral("ranks=%1").arg(ranksStr.trimmed()));
    }
  }
  if (const QJsonValue threadsVal = globals.value(QStringLiteral("omp.num.threads"));
      !threadsVal.isUndefined() && !threadsVal.isNull()) {
    const QString tStr = threadsVal.isString() ? threadsVal.toString() : QString::number(threadsVal.toInt());
    if (!tStr.trimmed().isEmpty()) {
      metadataParts.append(QStringLiteral("threads=%1").arg(tStr.trimmed()));
    }
  }

  QStringList orderedKeys(keySet.begin(), keySet.end());
  std::sort(orderedKeys.begin(), orderedKeys.end(), [&](const QString& a, const QString& b) {
    const int pa = jsonColumnPriority(a, regionKey);
    const int pb = jsonColumnPriority(b, regionKey);
    if (pa != pb) return pa < pb;
    return a.compare(b, Qt::CaseInsensitive) < 0;
  });

  QStringList attrTypes;
  QStringList attrUnits;
  report.headers.reserve(orderedKeys.size());
  report.columnTooltips.reserve(orderedKeys.size());
  attrTypes.reserve(orderedKeys.size());
  attrUnits.reserve(orderedKeys.size());

  for (const QString& key : orderedKeys) {
    const QJsonObject meta = attributes.value(key).toObject();
    const QString alias = meta.value(QStringLiteral("attribute.alias")).toString().trimmed();
    const QString unit = meta.value(QStringLiteral("attribute.unit")).toString().trimmed();
    const QString type = meta.value(QStringLiteral("cali.attribute.type")).toString().trimmed();

    const QString header = !alias.isEmpty() ? alias : defaultAliasForKey(key, regionKey);
    report.headers.append(header);
    QString tip = key;
    if (!unit.isEmpty()) tip += QStringLiteral(" (%1)").arg(unit);
    report.columnTooltips.append(tip);
    attrTypes.append(type);
    attrUnits.append(unit);
  }

  report.regionColumn = (!regionKey.isEmpty() && !orderedKeys.isEmpty() && orderedKeys[0] == regionKey) ? 0 : 0;
  report.rows.reserve(recObjs.size());

  for (const QJsonObject& obj : recObjs) {
    QStringList row;
    row.reserve(orderedKeys.size());
    for (int c = 0; c < orderedKeys.size(); ++c) {
      const QString& key = orderedKeys[c];
      QString cell = formatJsonCellValue(obj.value(key), attrTypes[c], attrUnits[c]);
      if (key == regionKey && cell.trimmed().isEmpty()) {
        cell = QStringLiteral("(uninstrumented)");
      }
      row.append(cell);
    }
    report.rows.append(row);
  }

  report.metadataSummary = metadataParts.join(QStringLiteral(" | "));
  return report;
}

CaliperParsedReport CaliperQueryParser::parseTabularOutput(const QString& rawOutput) {
  const QString trimmedAll = rawOutput.trimmed();
  if (trimmedAll.isEmpty()) {
    return {};
  }
  if (trimmedAll.startsWith(QLatin1Char('{')) || trimmedAll.startsWith(QLatin1Char('['))) {
    CaliperParsedReport jsonReport = parseJsonOutput(trimmedAll);
    if (!jsonReport.headers.isEmpty() && !jsonReport.rows.isEmpty()) {
      return jsonReport;
    }
  }

  CaliperParsedReport report;
  const QStringList lines = rawOutput.split(QLatin1Char('\n'));
  QStringList metadataLines;
  bool foundHeader = false;
  bool useFixedWidth = false;
  QVector<HeaderSpan> fixedSpans;

  for (QString line : lines) {
    if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
    const QString trimmed = line.trimmed();
    if (isDividerLine(trimmed)) {
      continue;
    }
    if (trimmed.startsWith(QLatin1Char('#'))) {
      metadataLines.append(trimmed.mid(1).trimmed());
      continue;
    }

    if (!foundHeader) {
      const QStringList candidate = splitColumns(line, false);
      if (looksLikeHeaderRow(candidate)) {
        const QVector<HeaderSpan> spans = parseFixedWidthCaliHeader(line);
        if (spans.size() > candidate.size() && spans.size() >= 3) {
          useFixedWidth = true;
          fixedSpans = spans;
          for (const auto& sp : spans) report.headers.append(sp.title);
        } else {
          report.headers = candidate;
        }
        foundHeader = true;
        continue;
      }
      if (candidate.size() == 1 &&
          (trimmed.contains(QLatin1Char('=')) || trimmed.contains(QLatin1Char(':')))) {
        metadataLines.append(trimmed);
        continue;
      }
      if (candidate.size() >= 2) {
        report.headers.append(QStringLiteral("Region Path"));
        for (int c = 1; c < candidate.size(); ++c) {
          report.headers.append(QStringLiteral("Metric %1").arg(c));
        }
        foundHeader = true;
        QStringList row = splitColumns(line, true);
        row.resize(report.headers.size());
        report.rows.append(row);
      }
      continue;
    }

    QStringList cols = useFixedWidth ? sliceFixedWidthRow(line, fixedSpans) : splitColumns(line, true);
    int nonEmptyCount = 0;
    for (const QString& cell : cols) {
      if (!cell.trimmed().isEmpty()) ++nonEmptyCount;
    }
    if (nonEmptyCount < 2) {
      continue;
    }
    if (cols.size() > report.headers.size()) {
      while (report.headers.size() < cols.size()) {
        report.headers.append(QStringLiteral("Col %1").arg(report.headers.size() + 1));
      }
      for (QStringList& existing : report.rows) {
        while (existing.size() < report.headers.size()) existing.append(QString());
      }
    }
    while (cols.size() < report.headers.size()) {
      cols.append(QString());
    }
    report.rows.append(cols);
  }

  if (useFixedWidth) {
    normalizeSpotTabularReport(report, metadataLines);
  }

  report.metadataSummary = metadataLines.join(QStringLiteral(" | "));
  return report;
}

}  // namespace gridlock::core
