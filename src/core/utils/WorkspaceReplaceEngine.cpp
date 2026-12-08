/**
 * @file WorkspaceReplaceEngine.cpp
 * @brief Implementation of cancellable multi-file search/replace with glob filtering and QSaveFile writes.
 */

#include "WorkspaceReplaceEngine.hpp"

#include <algorithm>

#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QRegularExpression>

#include "SafeFileLoader.hpp"

namespace gridlock::core::utils {
namespace {

struct GlobFilter {
  QVector<QRegularExpression> includeExprs;
  QVector<QRegularExpression> excludeExprs;
  QVector<bool> includeHasSlash;
  QVector<bool> excludeHasSlash;

  static void parsePatterns(const QString& raw,
                            QVector<QRegularExpression>& posExprs,
                            QVector<bool>& posHasSlash,
                            QVector<QRegularExpression>& negExprs,
                            QVector<bool>& negHasSlash,
                            bool defaultExclude) {
    const QStringList tokens = raw.split(QRegularExpression(QStringLiteral("[,;]")), Qt::SkipEmptyParts);
    for (QString tok : tokens) {
      tok = tok.trimmed();
      if (tok.isEmpty()) continue;
      bool isNeg = defaultExclude;
      if (tok.startsWith(QLatin1Char('!'))) {
        isNeg = true;
        tok = tok.mid(1).trimmed();
      }
      if (tok.isEmpty()) continue;
      const bool hasSlash = tok.contains(QLatin1Char('/'));
      const QRegularExpression re(
          QRegularExpression::wildcardToRegularExpression(tok),
          QRegularExpression::CaseInsensitiveOption);
      if (!re.isValid()) continue;
      if (isNeg) {
        negExprs.append(re);
        negHasSlash.append(hasSlash);
      } else {
        posExprs.append(re);
        posHasSlash.append(hasSlash);
      }
    }
  }

  static bool matchesAny(const QVector<QRegularExpression>& exprs,
                         const QVector<bool>& hasSlashFlags,
                         const QString& relPath,
                         const QString& fileName) {
    for (int i = 0; i < exprs.size(); ++i) {
      const QString& target = hasSlashFlags[i] ? relPath : fileName;
      if (exprs[i].match(target).hasMatch()) return true;
    }
    return false;
  }

  bool accepts(const QString& relPath) const {
    const QString normRel = QDir::fromNativeSeparators(relPath);
    if (normRel.startsWith(QStringLiteral(".git/")) || normRel == QStringLiteral(".git")) {
      return false;
    }
    const QString fileName = QFileInfo(normRel).fileName();
    if (!excludeExprs.isEmpty() && matchesAny(excludeExprs, excludeHasSlash, normRel, fileName)) {
      return false;
    }
    if (!includeExprs.isEmpty()) {
      return matchesAny(includeExprs, includeHasSlash, normRel, fileName);
    }
    return true;
  }
};

GlobFilter buildGlobFilter(const QString& includeGlobs, const QString& excludeGlobs) {
  GlobFilter filter;
  GlobFilter::parsePatterns(includeGlobs, filter.includeExprs, filter.includeHasSlash,
                            filter.excludeExprs, filter.excludeHasSlash, false);
  GlobFilter::parsePatterns(excludeGlobs, filter.excludeExprs, filter.excludeHasSlash,
                            filter.excludeExprs, filter.excludeHasSlash, true);
  return filter;
}

bool hasNestedQuantifierRisk(const QString& pattern) {
  static const QRegularExpression kNestedQuant(
      QStringLiteral("\\([^()]*[+*][^()]*\\)[+*]|\\([^()]*\\{[0-9,]+\\}[^()]*\\)[+*]"));
  return kNestedQuant.match(pattern).hasMatch();
}

QRegularExpression compileSearchRegex(const QString& query,
                                      const SearchMatchOptions& options,
                                      QString* errorOut,
                                      bool* okOut = nullptr) {
  if (okOut) *okOut = false;
  if (query.isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("Search query cannot be empty.");
    return {};
  }

  QString pattern = options.useRegex ? query : QRegularExpression::escape(query);
  if (options.useRegex) {
    const QRegularExpression rawCheck(query);
    if (!rawCheck.isValid()) {
      if (errorOut) *errorOut = rawCheck.errorString();
      return {};
    }
  }
  if (options.wholeWord) {
    pattern = QStringLiteral("\\b(?:") + pattern + QStringLiteral(")\\b");
  }
  if (options.useRegex) {
    pattern = QStringLiteral("(*LIMIT_MATCH=50000)(*LIMIT_DEPTH=256)") + pattern;
  }

  QRegularExpression::PatternOptions patOpts = QRegularExpression::MultilineOption;
  if (!options.caseSensitive) patOpts |= QRegularExpression::CaseInsensitiveOption;
  QRegularExpression re(pattern, patOpts);
  if (!re.isValid()) {
    if (errorOut) *errorOut = re.errorString();
    return {};
  }
  if (okOut) *okOut = true;
  return re;
}

QVector<int> buildLineStarts(const QString& text) {
  QVector<int> starts;
  starts.append(0);
  for (int i = 0; i < text.size(); ++i) {
    if (text.at(i) == QLatin1Char('\n')) {
      starts.append(i + 1);
    }
  }
  return starts;
}

int lineIndexForOffset(const QVector<int>& lineStarts, int offset) {
  auto it = std::upper_bound(lineStarts.cbegin(), lineStarts.cend(), offset);
  return (std::max)(0, static_cast<int>(it - lineStarts.cbegin()) - 1);
}

QString extractLineText(const QString& text, const QVector<int>& lineStarts, int lineIdx) {
  if (lineIdx < 0 || lineIdx >= lineStarts.size()) return {};
  const int start = lineStarts[lineIdx];
  int end = (lineIdx + 1 < lineStarts.size()) ? (lineStarts[lineIdx + 1] - 1) : text.size();
  while (end > start && (text.at(end - 1) == QLatin1Char('\r') || text.at(end - 1) == QLatin1Char('\n'))) {
    --end;
  }
  return text.mid(start, end - start);
}

}  // namespace

bool WorkspaceReplaceEngine::validateQuery(const QString& query,
                                           const SearchMatchOptions& options,
                                           QString* errorOut) {
  bool ok = false;
  (void)compileSearchRegex(query, options, errorOut, &ok);
  return ok;
}

QString WorkspaceReplaceEngine::expandReplacement(const QString& replacement,
                                                  const QRegularExpressionMatch& match,
                                                  bool useRegex) {
  if (!useRegex) return replacement;
  QString out;
  out.reserve(replacement.size() + 16);
  for (int i = 0; i < replacement.size(); ++i) {
    const char16_t ch = replacement.at(i).unicode();
    if ((ch == u'$' || ch == u'\\') && i + 1 < replacement.size()) {
      const char16_t next = replacement.at(i + 1).unicode();
      if (next == ch) {
        out.append(QChar(ch));
        ++i;
        continue;
      }
      if (ch == u'\\' && next == u'n') {
        out.append(QLatin1Char('\n'));
        ++i;
        continue;
      }
      if (ch == u'\\' && next == u't') {
        out.append(QLatin1Char('\t'));
        ++i;
        continue;
      }
      if (QChar::isDigit(next)) {
        const int maxGroup = match.lastCapturedIndex();
        qint64 group = 0;
        int j = i + 1;
        while (j < replacement.size() && replacement.at(j).isDigit()) {
          const int digit = replacement.at(j).digitValue();
          if (group <= maxGroup) {
            group = group * 10 + digit;
          }
          ++j;
        }
        if (group <= maxGroup) {
          out.append(match.captured(static_cast<int>(group)));
        }
        i = j - 1;
        continue;
      }
    }
    out.append(QChar(ch));
  }
  return out;
}

WorkspaceReplaceResult WorkspaceReplaceEngine::preview(const WorkspaceReplaceRequest& request,
                                                       const std::atomic<uint64_t>* generation,
                                                       uint64_t expectedGeneration) {
  WorkspaceReplaceResult res;
  QString err;
  bool regexOk = false;
  const QRegularExpression re = compileSearchRegex(request.query, request.options, &err, &regexOk);
  if (!regexOk || !re.isValid()) {
    res.valid = false;
    res.errorString = err;
    return res;
  }
  res.valid = true;

  const QDir rootDir(request.workspaceRoot);
  if (request.workspaceRoot.trimmed().isEmpty() || !rootDir.exists()) {
    return res;
  }

  const GlobFilter filter = buildGlobFilter(request.includeGlobs, request.excludeGlobs);
  QStringList relPaths;
  QDirIterator it(rootDir.absolutePath(), QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
  while (it.hasNext()) {
    if (SearchEverywhereEngine::isCancelled(generation, expectedGeneration)) {
      res.cancelled = true;
      return res;
    }
    const QString absPath = it.next();
    const QString relPath = rootDir.relativeFilePath(absPath);
    if (!filter.accepts(relPath)) continue;
    relPaths.append(relPath);
    if (relPaths.size() >= request.maxFiles) break;
  }
  std::sort(relPaths.begin(), relPaths.end());

  const bool riskyRegex = request.options.useRegex && hasNestedQuantifierRisk(request.query);
  QElapsedTimer regexTimer;
  regexTimer.start();

  for (const QString& relPath : relPaths) {
    if (SearchEverywhereEngine::isCancelled(generation, expectedGeneration)) {
      res.cancelled = true;
      return res;
    }
    const qint64 regexBudgetMs = static_cast<qint64>(request.regexTimeout / std::chrono::milliseconds(1));
    if (request.options.useRegex && regexBudgetMs > 0 && regexTimer.elapsed() >= regexBudgetMs) {
      res.timedOut = true;
      res.errorString = QStringLiteral("Regex search timed out after %1 ms.").arg(regexTimer.elapsed());
      return res;
    }
    if (res.totalMatchCount >= request.maxTotalMatches) break;

    const QString absPath = rootDir.filePath(relPath);
    SafeFileLoadOptions loadOpts;
    loadOpts.maxBytes = request.maxFileSizeBytes;
    loadOpts.allowBinary = false;
    loadOpts.allowInvalidUtf8 = false;
    const auto loaded = SafeFileLoader::inspectAndRead(absPath, loadOpts);
    if (!loaded.isOk() || loaded.hasInvalidUtf8) continue;

    const QString& text = loaded.text;
    QVector<int> lineStarts;
    QVector<WorkspaceReplaceMatch> fileMatches;
    auto mit = re.globalMatch(text);
    while (mit.hasNext()) {
      if (request.options.useRegex && regexBudgetMs > 0 && regexTimer.elapsed() >= regexBudgetMs) {
        res.timedOut = true;
        res.errorString = QStringLiteral("Regex search timed out after %1 ms.").arg(regexTimer.elapsed());
        return res;
      }
      const QRegularExpressionMatch m = mit.next();
      if (m.capturedLength() == 0) continue;
      if (lineStarts.isEmpty()) lineStarts = buildLineStarts(text);
      const int offset = static_cast<int>(m.capturedStart());
      const int lineIdx = lineIndexForOffset(lineStarts, offset);

      WorkspaceReplaceMatch hit;
      hit.lineNumber = lineIdx + 1;
      hit.column = offset - lineStarts[lineIdx];
      hit.startOffset = offset;
      hit.length = static_cast<int>(m.capturedLength());
      hit.lineText = extractLineText(text, lineStarts, lineIdx).trimmed();
      hit.matchedText = m.captured(0);
      hit.replacementPreview = expandReplacement(request.replacement, m, request.options.useRegex);
      hit.checked = true;
      fileMatches.append(std::move(hit));
      ++res.totalMatchCount;
      if (res.totalMatchCount >= request.maxTotalMatches) break;
    }
    if (riskyRegex && fileMatches.isEmpty() && text.size() >= 24) {
      res.timedOut = true;
      res.errorString = QStringLiteral(
          "Regex search aborted: backtracking step limit reached (possible catastrophic backtracking).");
      return res;
    }

    if (!fileMatches.isEmpty()) {
      res.files.append(WorkspaceReplaceFileResult{absPath, relPath, std::move(fileMatches)});
    }
  }
  return res;
}

WorkspaceReplaceResult WorkspaceReplaceEngine::apply(const WorkspaceReplaceRequest& request,
                                                     const WorkspaceReplaceResult& previewResult,
                                                     const std::atomic<uint64_t>* generation,
                                                     uint64_t expectedGeneration) {
  WorkspaceReplaceResult out;
  QString err;
  bool regexOk = false;
  const QRegularExpression re = compileSearchRegex(request.query, request.options, &err, &regexOk);
  if (!regexOk || !re.isValid()) {
    out.valid = false;
    out.errorString = err;
    return out;
  }
  out.valid = true;

  for (const WorkspaceReplaceFileResult& fileEntry : previewResult.files) {
    if (SearchEverywhereEngine::isCancelled(generation, expectedGeneration)) {
      out.cancelled = true;
      return out;
    }

    QVector<WorkspaceReplaceMatch> selected;
    selected.reserve(fileEntry.matches.size());
    for (const WorkspaceReplaceMatch& m : fileEntry.matches) {
      if (m.checked && m.length > 0 && m.startOffset >= 0) selected.append(m);
    }
    if (selected.isEmpty()) continue;

    std::sort(selected.begin(), selected.end(), [](const WorkspaceReplaceMatch& a, const WorkspaceReplaceMatch& b) {
      return a.startOffset < b.startOffset;
    });

    SafeFileLoadOptions loadOpts;
    loadOpts.maxBytes = request.maxFileSizeBytes;
    loadOpts.allowBinary = false;
    loadOpts.allowInvalidUtf8 = false;
    const auto loaded = SafeFileLoader::inspectAndRead(fileEntry.absPath, loadOpts);
    if (!loaded.isOk() || loaded.hasInvalidUtf8) {
      out.valid = false;
      out.errorString = QStringLiteral("Unable to read '%1': %2")
                            .arg(fileEntry.absPath,
                                 loaded.errorMessage.isEmpty() ? QStringLiteral("invalid UTF-8")
                                                               : loaded.errorMessage);
      return out;
    }

    const QString& text = loaded.text;
    QString updated;
    updated.reserve(text.size());

    int cursor = 0;
    int fileReplaced = 0;
    for (const WorkspaceReplaceMatch& m : selected) {
      if (m.startOffset < cursor || m.length < 0 || m.length > text.size() ||
          m.startOffset > text.size() - m.length) {
        out.valid = false;
        out.errorString = QStringLiteral("Stale file conflict in '%1': span out of range since preview.").arg(fileEntry.absPath);
        return out;
      }
      const QStringView currentSpan = QStringView(text).sliced(m.startOffset, m.length);
      if (!m.matchedText.isEmpty() && currentSpan != m.matchedText) {
        out.valid = false;
        out.errorString = QStringLiteral("Stale file conflict in '%1': file content changed since preview.").arg(fileEntry.absPath);
        return out;
      }
      updated.append(QStringView(text).sliced(cursor, m.startOffset - cursor));
      if (request.options.useRegex) {
        const QRegularExpressionMatch liveMatch = re.match(text, m.startOffset);
        if (!liveMatch.hasMatch() || liveMatch.capturedStart() != m.startOffset ||
            liveMatch.capturedLength() != m.length) {
          out.valid = false;
          out.errorString = QStringLiteral("Stale file conflict in '%1': regex match changed since preview.").arg(fileEntry.absPath);
          return out;
        }
        updated.append(expandReplacement(request.replacement, liveMatch, true));
      } else {
        updated.append(request.replacement);
      }
      cursor = m.startOffset + m.length;
      ++fileReplaced;
    }
    if (fileReplaced == 0) continue;
    updated.append(QStringView(text).sliced(cursor));

    SafeFileWriteOptions writeOpts;
    writeOpts.preserveUtf8Bom = loaded.hasBom;
    const auto writeRes = SafeFileLoader::writeTextAtomicChecked(fileEntry.absPath, updated, writeOpts);
    if (!writeRes.isOk()) {
      out.valid = false;
      out.errorString = writeRes.errorMessage;
      return out;
    }

    out.replacedMatchCount += fileReplaced;
    out.modifiedFiles.append(fileEntry.absPath);
  }
  return out;
}

}  // namespace gridlock::core::utils
