/**
 * @file GitGutterWorker.cpp
 * @brief Implementation of Git diff hunk parsing, `git blame --porcelain` parsing, hunk-revert
 *        edit calculation, and non-overlapping gutter lane geometry.
 */

#include "GitGutterWorker.hpp"
#include "GitCommandSafety.hpp"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QTimeZone>

#include <algorithm>
#include <limits>

namespace gridlock::core::git {

namespace {

QString extractLastName(const QString& fullAuthor) {
  const QString trimmed = fullAuthor.trimmed();
  if (trimmed.isEmpty()) return QStringLiteral("Unknown");
  const QStringList parts = trimmed.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
  return parts.isEmpty() ? trimmed : parts.last();
}

QString formatCompactDate(qint64 epochSec) {
  if (epochSec <= 0) return QStringLiteral("--/--/--");
  const QDateTime dt = QDateTime::fromSecsSinceEpoch(epochSec, QTimeZone::utc());
  return dt.toString(QStringLiteral("MM/dd/yy"));
}

void reapProcessOnTimeout(QProcess& proc) {
  if (proc.state() != QProcess::NotRunning) {
    proc.kill();
    proc.waitForFinished(500);
  }
}

}  // namespace

GutterLaneGeometry GitGutterWorker::computeGutterLaneGeometry(
    bool blameEnabled,
    int blameCharAdvance,
    int digitAdvance,
    int digits,
    int iconLaneW,
    int rankLaneW,
    int foldLaneW) noexcept {
  GutterLaneGeometry g;
  int x = 0;

  // 1. Optional Git Blame Gutter Column (0 px when disabled)
  g.blameLeft = x;
  g.blameWidth = blameEnabled ? (std::max)(132, blameCharAdvance * 19 + 16) : 0;
  x += g.blameWidth;

  // 2. Breakpoint / Execution Lane
  g.iconLeft = x;
  g.iconWidth = (std::max)(18, iconLaneW);
  x += g.iconWidth;

  // 3. Optional MPI Rank Badge Lane
  g.rankLeft = x;
  g.rankWidth = (std::max)(0, rankLaneW);
  x += g.rankWidth;

  // 4. Line Number Lane
  g.lineNumLeft = x + 2;
  g.lineNumWidth = (std::max)(20, (std::max)(6, digitAdvance) * (std::max)(2, digits) + 4);
  x = g.lineNumLeft + g.lineNumWidth + 2;

  // 5. Fold Chevron Lane
  g.foldLeft = x;
  g.foldWidth = (std::max)(12, foldLaneW);
  x += g.foldWidth;

  // 6. Slim 3 px Git Diff Strip flush on the right edge (1 px border)
  g.diffLeft = x + 1;
  g.diffWidth = 3;
  g.totalWidth = g.diffLeft + g.diffWidth + 1;
  return g;
}

QVector<GitDiffHunk> GitGutterWorker::parseUnifiedDiffHunks(const QString& unifiedDiff) {
  QVector<GitDiffHunk> hunks;
  static const QRegularExpression hunkRe(
      QStringLiteral("^@@ -(\\d+)(?:,(\\d+))? \\+(\\d+)(?:,(\\d+))? @@"));

  const QStringList lines = unifiedDiff.split(QLatin1Char('\n'));
  GitDiffHunk* current = nullptr;

  for (const QString& raw : lines) {
    QString line = raw;
    if (line.endsWith(QLatin1Char('\r'))) line.chop(1);

    const QRegularExpressionMatch m = hunkRe.match(line);
    if (m.hasMatch()) {
      GitDiffHunk h;
      h.oldStartLine = m.captured(1).toInt();
      h.oldLineCount = m.captured(2).isEmpty() ? 1 : m.captured(2).toInt();
      h.startLine = m.captured(3).toInt();
      h.lineCount = m.captured(4).isEmpty() ? 1 : m.captured(4).toInt();
      if (h.oldLineCount == 0 && h.lineCount > 0) {
        h.kind = GitDiffKind::Added;
      } else if (h.lineCount == 0 && h.oldLineCount > 0) {
        h.kind = GitDiffKind::Deleted;
      } else {
        h.kind = GitDiffKind::Modified;
      }
      hunks.append(std::move(h));
      current = &hunks.last();
      continue;
    }

    if (!current) continue;
    if (line.startsWith(QLatin1Char('-')) && !line.startsWith(QStringLiteral("---"))) {
      current->oldLines.append(line.mid(1));
    } else if (line.startsWith(QLatin1Char('+')) && !line.startsWith(QStringLiteral("+++"))) {
      current->newLines.append(line.mid(1));
    }
  }
  return hunks;
}

AtomicRevertEdit GitGutterWorker::computeRevertHunkEdit(
    const editor::BufferEngine& engine,
    const GitDiffHunk& hunk) {
  AtomicRevertEdit out;
  const size_t totalLines = engine.line_count();
  if (totalLines == 0) return out;

  std::string oldBlock;
  for (const QString& ol : hunk.oldLines) {
    oldBlock.append(ol.toStdString());
    oldBlock.push_back('\n');
  }

  if (hunk.kind == GitDiffKind::Deleted) {
    // Re-insert deleted lines after `hunk.startLine` (0 means top of file).
    if (hunk.startLine <= 0) {
      out.startByte = 0;
    } else {
      const size_t afterLineZero =
          (std::min)(static_cast<size_t>(hunk.startLine - 1), totalLines - 1);
      const auto lr = engine.line_range(afterLineZero);
      out.startByte = lr.end_byte;
      if (out.startByte < engine.byte_length()) {
        // Include the newline after `afterLineZero` so insertion starts on the next line.
        ++out.startByte;
      } else if (!oldBlock.empty()) {
        // File had no trailing newline; prepend one.
        oldBlock.insert(oldBlock.begin(), '\n');
      }
    }
    out.deleteBytes = 0;
    out.insertText = std::move(oldBlock);
    out.valid = true;
    return out;
  }

  // Added or Modified: replace lines `[startLine, startLine + lineCount - 1]` (1-based).
  const size_t startZero =
      (std::min)(static_cast<size_t>((std::max)(0, hunk.startLine - 1)), totalLines - 1);
  const size_t endZero =
      (std::min)(startZero + static_cast<size_t>((std::max)(1, hunk.lineCount)) - 1, totalLines - 1);
  const auto startRange = engine.line_range(startZero);
  const auto endRange = engine.line_range(endZero);

  size_t endByte = endRange.end_byte;
  if (endByte < engine.byte_length()) {
    ++endByte;  // consume trailing '\n'
  } else if (!oldBlock.empty() && oldBlock.back() == '\n') {
    oldBlock.pop_back();
  }

  out.startByte = startRange.start_byte;
  out.deleteBytes = (endByte >= startRange.start_byte) ? (endByte - startRange.start_byte) : 0;
  out.insertText = std::move(oldBlock);
  out.valid = true;
  return out;
}

QHash<int, GitBlameLine> GitGutterWorker::parseBlamePorcelain(
    const QString& porcelainOutput,
    qint64 nowEpochSec) {
  QHash<int, GitBlameLine> result;
  if (porcelainOutput.isEmpty()) return result;

  struct CommitMeta {
    QString fullHash;
    QString shortHash;
    QString author;
    QString authorLastName;
    qint64 authorTime = 0;
    QString formattedDate;
    QString summary;
  };
  QHash<QString, CommitMeta> commits;

  static const QRegularExpression headerRe(
      QStringLiteral("^([0-9a-f]{40})\\s+(\\d+)\\s+(\\d+)(?:\\s+(\\d+))?$"));

  const QStringList lines = porcelainOutput.split(QLatin1Char('\n'));
  QString activeHash;
  int activeFinalLine = 0;
  qint64 minTime = (std::numeric_limits<qint64>::max)();
  qint64 maxTime = 0;

  for (const QString& raw : lines) {
    QString line = raw;
    if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
    if (line.isEmpty()) continue;

    if (line.startsWith(QLatin1Char('\t'))) {
      if (!activeHash.isEmpty() && activeFinalLine > 0) {
        const CommitMeta& meta = commits[activeHash];
        GitBlameLine bl;
        bl.lineOneBased = activeFinalLine;
        bl.fullHash = meta.fullHash;
        bl.shortHash = meta.shortHash;
        bl.author = meta.author;
        bl.authorLastName = meta.authorLastName;
        bl.authorTime = meta.authorTime;
        bl.formattedDate = meta.formattedDate;
        bl.summary = meta.summary;
        result.insert(activeFinalLine, std::move(bl));
      }
      activeFinalLine = 0;
      continue;
    }

    const QRegularExpressionMatch hm = headerRe.match(line);
    if (hm.hasMatch()) {
      activeHash = hm.captured(1);
      activeFinalLine = hm.captured(3).toInt();
      if (!commits.contains(activeHash)) {
        CommitMeta meta;
        meta.fullHash = activeHash;
        meta.shortHash = activeHash.left(7);
        commits.insert(activeHash, std::move(meta));
      }
      continue;
    }

    if (activeHash.isEmpty()) continue;
    CommitMeta& meta = commits[activeHash];
    if (line.startsWith(QStringLiteral("author "))) {
      meta.author = line.mid(7).trimmed();
      meta.authorLastName = extractLastName(meta.author);
    } else if (line.startsWith(QStringLiteral("author-time "))) {
      meta.authorTime = line.mid(12).trimmed().toLongLong();
      meta.formattedDate = formatCompactDate(meta.authorTime);
      if (meta.authorTime > 0) {
        minTime = (std::min)(minTime, meta.authorTime);
        maxTime = (std::max)(maxTime, meta.authorTime);
      }
    } else if (line.startsWith(QStringLiteral("summary "))) {
      meta.summary = line.mid(8).trimmed();
    }
  }

  if (nowEpochSec <= 0) nowEpochSec = QDateTime::currentSecsSinceEpoch();
  const qint64 span = (maxTime > minTime) ? (maxTime - minTime) : 1;
  for (auto it = result.begin(); it != result.end(); ++it) {
    if (it->authorTime <= 0) {
      it->ageBucket = 0;
    } else if (maxTime == minTime) {
      it->ageBucket = 4;
    } else {
      const double ratio = static_cast<double>(it->authorTime - minTime) / static_cast<double>(span);
      it->ageBucket = std::clamp(static_cast<int>(ratio * 4.0 + 0.5), 0, 4);
    }
  }
  return result;
}

QHash<int, GitBlameLine> GitGutterWorker::runGitBlameSync(const QString& filePath) {
  const QFileInfo fi(filePath);
  if (filePath.isEmpty() || !fi.exists()) return {};

  QProcess proc;
  proc.setWorkingDirectory(fi.absolutePath());
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  applySafeGitEnvironment(env, true);
  proc.setProcessEnvironment(env);
  proc.start(QStringLiteral("git"),
             buildHardenedGitArgs({QStringLiteral("blame"), QStringLiteral("--porcelain"),
                                   QStringLiteral("HEAD"), QStringLiteral("--"), fi.fileName()},
                                  false));
  if (!proc.waitForStarted(1500) || !proc.waitForFinished(4000)) {
    reapProcessOnTimeout(proc);
    return {};
  }
  if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) return {};
  return parseBlamePorcelain(QString::fromUtf8(proc.readAllStandardOutput()));
}

std::optional<GitBlameLine> GitGutterWorker::runGitBlameLineSync(const QString& filePath,
                                                                 int lineOneBased) {
  const QFileInfo fi(filePath);
  if (filePath.isEmpty() || !fi.exists() || lineOneBased <= 0) return std::nullopt;

  const QString lineArg = QStringLiteral("%1,%1").arg(lineOneBased);
  auto runOnce = [&](bool useHead) -> QHash<int, GitBlameLine> {
    QProcess proc;
    proc.setWorkingDirectory(fi.absolutePath());
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    applySafeGitEnvironment(env, true);
    proc.setProcessEnvironment(env);
    QStringList args{QStringLiteral("blame"), QStringLiteral("--porcelain"),
                     QStringLiteral("-L"), lineArg};
    if (useHead) args << QStringLiteral("HEAD");
    args << QStringLiteral("--") << fi.fileName();
    proc.start(QStringLiteral("git"), buildHardenedGitArgs(args, false));
    if (!proc.waitForStarted(1500) || !proc.waitForFinished(4000)) {
      reapProcessOnTimeout(proc);
      return {};
    }
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) return {};
    return parseBlamePorcelain(QString::fromUtf8(proc.readAllStandardOutput()));
  };

  QHash<int, GitBlameLine> parsed = runOnce(true);
  if (parsed.isEmpty()) parsed = runOnce(false);
  if (parsed.isEmpty()) return std::nullopt;
  if (const auto it = parsed.constFind(lineOneBased); it != parsed.constEnd()) {
    return *it;
  }
  return *parsed.constBegin();
}

bool GitGutterWorker::stageFileSync(const QString& filePath, QString* errorOut) {
  const QFileInfo fi(filePath);
  if (filePath.isEmpty() || !fi.exists()) {
    if (errorOut) *errorOut = QStringLiteral("File does not exist on disk.");
    return false;
  }
  QProcess proc;
  proc.setWorkingDirectory(fi.absolutePath());
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  applySafeGitEnvironment(env, true);
  proc.setProcessEnvironment(env);
  proc.start(QStringLiteral("git"),
             buildHardenedGitArgs({QStringLiteral("add"), QStringLiteral("--"), fi.fileName()}, false));
  if (!proc.waitForStarted(1500) || !proc.waitForFinished(4000)) {
    reapProcessOnTimeout(proc);
    if (errorOut) *errorOut = QStringLiteral("git add timed out.");
    return false;
  }
  if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
    if (errorOut) *errorOut = QString::fromUtf8(proc.readAllStandardError()).trimmed();
    return false;
  }
  return true;
}

bool GitGutterWorker::isFileInGitRepo(const QString& filePath) {
  if (filePath.trimmed().isEmpty()) return false;
  const QFileInfo fi(filePath);
  QDir dir = fi.isDir() ? QDir(fi.absoluteFilePath()) : QDir(fi.absolutePath());
  if (!dir.exists()) return false;
  for (int depth = 0; depth < 64; ++depth) {
    if (dir.exists(QStringLiteral(".git"))) return true;
    if (!dir.cdUp()) break;
  }
  return false;
}

}  // namespace gridlock::core::git
