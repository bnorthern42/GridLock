/// @file CaliperQueryParser.cpp
/// @brief Implementation of LLNL `cali-query` tabular/tree output parser.

#include "CaliperQueryParser.hpp"

#include <QFileInfo>
#include <QRegularExpression>

#include <algorithm>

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
        // Trim trailing whitespace only on the indented region path column.
        while (!parts[i].isEmpty() && parts[i].back().isSpace()) parts[i].chop(1);
      } else {
        parts[i] = parts[i].trimmed();
      }
    }
    while (!parts.isEmpty() && parts.back().isEmpty()) parts.removeLast();
    return parts;
  }

  // Split on runs of 2+ spaces after any leading indentation on column 0.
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
         joined.contains(QStringLiteral("rank"));
}

}  // namespace

bool CaliperQueryParser::isCaliFilePath(const QString& filePath) {
  const QString trimmed = filePath.trimmed();
  if (trimmed.isEmpty()) return false;
  return QFileInfo(trimmed).suffix().compare(QStringLiteral("cali"), Qt::CaseInsensitive) == 0;
}

CaliperParsedReport CaliperQueryParser::parseTabularOutput(const QString& rawOutput) {
  CaliperParsedReport report;
  if (rawOutput.trimmed().isEmpty()) {
    return report;
  }

  const QStringList lines = rawOutput.split(QLatin1Char('\n'));
  QStringList metadataLines;
  bool foundHeader = false;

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
        report.headers = candidate;
        foundHeader = true;
        continue;
      }
      if (candidate.size() == 1 && (trimmed.contains(QLatin1Char('=')) || trimmed.contains(QLatin1Char(':')))) {
        metadataLines.append(trimmed);
        continue;
      }
      if (candidate.size() >= 2) {
        // Synthesize default headers when cali-query output omits a header row.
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

    QStringList cols = splitColumns(line, true);
    if (cols.size() < 2) {
      // Skip malformed single-token noise lines inside tabular body.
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

  report.metadataSummary = metadataLines.join(QStringLiteral(" | "));
  return report;
}

}  // namespace gridlock::core
