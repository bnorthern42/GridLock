/**
 * @file GitConflictResolver.cpp
 * @brief Implementation of Git merge conflict detection, parsing, and atomic resolution.
 */

#include "GitConflictResolver.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStringList>

#include <algorithm>

namespace gridlock::core::git {

namespace {

bool isOursMarker(const QString& line) {
  return line.startsWith(QStringLiteral("<<<<<<<"));
}

bool isBaseMarker(const QString& line) {
  return line.startsWith(QStringLiteral("|||||||"));
}

bool isSepMarker(const QString& line) {
  return line == QStringLiteral("=======") ||
         (line.startsWith(QStringLiteral("=======")) && line.trimmed() == QStringLiteral("======="));
}

bool isTheirsMarker(const QString& line) {
  return line.startsWith(QStringLiteral(">>>>>>>"));
}

QString stripCr(const QString& s) {
  return s.endsWith(QLatin1Char('\r')) ? s.left(s.size() - 1) : s;
}

QStringList splitLinesPreservingStyle(const QString& text, QString* lineEndingOut, bool* trailingNewlineOut) {
  const bool hasCrlf = text.contains(QStringLiteral("\r\n"));
  if (lineEndingOut) *lineEndingOut = hasCrlf ? QStringLiteral("\r\n") : QStringLiteral("\n");
  if (trailingNewlineOut) *trailingNewlineOut = text.endsWith(QLatin1Char('\n'));

  QString normalized = text;
  normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
  if (normalized.endsWith(QLatin1Char('\n'))) {
    normalized.chop(1);
  }
  if (normalized.isEmpty()) return {};
  return normalized.split(QLatin1Char('\n'));
}

void appendChosenBlockLines(const QStringList& lines,
                            const GitConflictBlock& blk,
                            ConflictChoice choice,
                            QStringList& out) {
  const int oursEnd = (blk.baseLine >= 0) ? blk.baseLine : blk.sepLine;
  const int oursStart = blk.startLine + 1;
  const int theirsStart = blk.sepLine + 1;
  const int theirsEnd = blk.endLine;
  const int n = static_cast<int>(lines.size());

  auto appendRange = [&](int from, int to) {
    const int clampedFrom = (std::max)(0, from);
    const int clampedTo = (std::min)(n, to);
    for (int idx = clampedFrom; idx < clampedTo; ++idx) {
      out.append(lines[idx]);
    }
  };

  switch (choice) {
    case ConflictChoice::AcceptOurs:
      appendRange(oursStart, oursEnd);
      break;
    case ConflictChoice::AcceptTheirs:
      appendRange(theirsStart, theirsEnd);
      break;
    case ConflictChoice::AcceptBoth:
      appendRange(oursStart, oursEnd);
      appendRange(theirsStart, theirsEnd);
      break;
  }
}

}  // namespace

bool GitConflictResolver::isConflictedPorcelainCode(const QString& xy) {
  if (xy.size() < 2) return false;
  const QString code = xy.left(2);
  return code == QLatin1String("UU") || code == QLatin1String("AA") ||
         code == QLatin1String("DD") || code == QLatin1String("AU") ||
         code == QLatin1String("UA") || code == QLatin1String("DU") ||
         code == QLatin1String("UD");
}

QString GitConflictResolver::resolveGitDir(const QString& repoRoot) {
  const QString clean = repoRoot.trimmed();
  if (clean.isEmpty()) return QString();
  const QString dotGit = QDir(clean).filePath(QStringLiteral(".git"));
  const QFileInfo fi(dotGit);
  if (fi.isDir()) return fi.absoluteFilePath();
  if (fi.isFile()) {
    QFile f(dotGit);
    if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
      const QString firstLine = QString::fromUtf8(f.readLine(4096)).trimmed();
      if (firstLine.startsWith(QStringLiteral("gitdir:"))) {
        const QString target = firstLine.mid(7).trimmed();
        const QFileInfo tInfo(target);
        return tInfo.isAbsolute() ? QDir::cleanPath(target)
                                  : QDir::cleanPath(QDir(clean).filePath(target));
      }
    }
  }
  return QString();
}

bool GitConflictResolver::isMergeInProgress(const QString& repoRoot) {
  const QString gitDir = resolveGitDir(repoRoot);
  if (gitDir.isEmpty()) return false;
  return QFileInfo::exists(QDir(gitDir).filePath(QStringLiteral("MERGE_HEAD")));
}

QVector<GitConflictBlock> GitConflictResolver::parseConflicts(const QString& text) {
  QVector<GitConflictBlock> out;
  QString eol;
  bool trailingNl = false;
  const QStringList lines = splitLinesPreservingStyle(text, &eol, &trailingNl);
  const int n = static_cast<int>(lines.size());

  int i = 0;
  while (i < n) {
    const QString cur = stripCr(lines[i]);
    if (!isOursMarker(cur)) {
      ++i;
      continue;
    }

    GitConflictBlock blk;
    blk.startLine = i;
    blk.oursLabel = cur.mid(7).trimmed();

    int j = i + 1;
    QStringList oursLines;
    QStringList baseLines;
    QStringList theirsLines;
    int phase = 0;  // 0 = ours, 1 = base, 2 = theirs
    bool closed = false;

    while (j < n) {
      const QString line = stripCr(lines[j]);
      if (phase == 0 && isBaseMarker(line)) {
        blk.baseLine = j;
        blk.baseLabel = line.mid(7).trimmed();
        phase = 1;
      } else if ((phase == 0 || phase == 1) && isSepMarker(line)) {
        blk.sepLine = j;
        phase = 2;
      } else if (phase == 2 && isTheirsMarker(line)) {
        blk.endLine = j;
        blk.theirsLabel = line.mid(7).trimmed();
        closed = true;
        break;
      } else if (isOursMarker(line)) {
        // Malformed nested start: abandon incomplete outer block and re-parse from j.
        break;
      } else {
        if (phase == 0) oursLines.append(line);
        else if (phase == 1) baseLines.append(line);
        else theirsLines.append(line);
      }
      ++j;
    }

    if (closed) {
      blk.oursContent = oursLines.join(QLatin1Char('\n'));
      blk.baseContent = baseLines.join(QLatin1Char('\n'));
      blk.theirsContent = theirsLines.join(QLatin1Char('\n'));
      out.push_back(std::move(blk));
      i = j + 1;
    } else {
      i = j;
    }
  }
  return out;
}

bool GitConflictResolver::hasConflictMarkers(const QString& text) {
  QString eol;
  bool trailingNl = false;
  for (const QString& raw : splitLinesPreservingStyle(text, &eol, &trailingNl)) {
    const QString line = stripCr(raw);
    if (isOursMarker(line) || isBaseMarker(line) || isSepMarker(line) || isTheirsMarker(line)) {
      return true;
    }
  }
  return false;
}

QString GitConflictResolver::resolveConflictAt(const QString& text,
                                               int conflictIndex,
                                               ConflictChoice choice) {
  const QVector<GitConflictBlock> blocks = parseConflicts(text);
  if (conflictIndex < 0 || conflictIndex >= blocks.size()) return text;

  QString eol;
  bool trailingNl = false;
  const QStringList lines = splitLinesPreservingStyle(text, &eol, &trailingNl);
  const GitConflictBlock& blk = blocks.at(conflictIndex);

  QStringList out;
  out.reserve(lines.size());
  for (int i = 0; i < blk.startLine && i < lines.size(); ++i) {
    out.append(lines[i]);
  }
  appendChosenBlockLines(lines, blk, choice, out);
  for (int i = blk.endLine + 1; i < lines.size(); ++i) {
    out.append(lines[i]);
  }

  QString joined = out.join(eol);
  if (trailingNl && !out.isEmpty()) joined.append(eol);
  return joined;
}

QString GitConflictResolver::resolveAllConflicts(const QString& text, ConflictChoice choice) {
  const QVector<GitConflictBlock> blocks = parseConflicts(text);
  if (blocks.isEmpty()) return text;

  QString eol;
  bool trailingNl = false;
  const QStringList lines = splitLinesPreservingStyle(text, &eol, &trailingNl);

  QStringList out;
  out.reserve(lines.size());
  int cursor = 0;
  for (const GitConflictBlock& blk : blocks) {
    while (cursor < blk.startLine && cursor < lines.size()) {
      out.append(lines[cursor++]);
    }
    appendChosenBlockLines(lines, blk, choice, out);
    cursor = blk.endLine + 1;
  }
  while (cursor < lines.size()) {
    out.append(lines[cursor++]);
  }

  QString joined = out.join(eol);
  if (trailingNl && !out.isEmpty()) joined.append(eol);
  return joined;
}

bool GitConflictResolver::writeResolvedFile(const QString& absPath,
                                            const QString& content,
                                            QString* errorOut) {
  const QString clean = absPath.trimmed();
  if (clean.isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("Empty target file path");
    return false;
  }
  QSaveFile out(clean);
  if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (errorOut) *errorOut = out.errorString();
    return false;
  }
  const QByteArray bytes = content.toUtf8();
  if (out.write(bytes) != bytes.size()) {
    out.cancelWriting();
    if (errorOut) *errorOut = out.errorString();
    return false;
  }
  if (!out.commit()) {
    if (errorOut) *errorOut = out.errorString();
    return false;
  }
  return true;
}

}  // namespace gridlock::core::git
