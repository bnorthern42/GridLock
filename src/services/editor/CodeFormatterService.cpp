/**
 * @file CodeFormatterService.cpp
 * @brief Implementation of `CodeFormatterService` (`clang-format` / `fprettify` + minimal line-diff).
 */

#include "CodeFormatterService.hpp"

#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QProcess>
#include <QStandardPaths>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <string_view>
#include <utility>

namespace gridlock::services::editor {

namespace {

[[nodiscard]] std::vector<std::string_view> splitLinesPreservingNewline(const std::string& text) {
  std::vector<std::string_view> lines;
  if (text.empty()) return lines;
  size_t pos = 0;
  while (pos < text.size()) {
    const size_t nl = text.find('\n', pos);
    if (nl == std::string::npos) {
      lines.emplace_back(text.data() + pos, text.size() - pos);
      break;
    }
    lines.emplace_back(text.data() + pos, (nl - pos) + 1);
    pos = nl + 1;
  }
  return lines;
}

[[nodiscard]] std::string joinLineViews(const std::vector<std::string_view>& lines,
                                        size_t begin,
                                        size_t end) {
  size_t total = 0;
  for (size_t i = begin; i < end; ++i) total += lines[i].size();
  std::string out;
  out.reserve(total);
  for (size_t i = begin; i < end; ++i) out.append(lines[i]);
  return out;
}

[[nodiscard]] QString resolveExecutable(const FormatOptions& options, const QString& defaultBin) {
  if (!options.binaryOverride.isEmpty()) {
    const QFileInfo fi(options.binaryOverride);
    if (fi.exists() && fi.isExecutable()) return fi.absoluteFilePath();
    return QStandardPaths::findExecutable(options.binaryOverride);
  }
  return QStandardPaths::findExecutable(defaultBin);
}

}  // namespace

FormatterLanguage CodeFormatterService::detectLanguage(const QString& filePath) {
  const QString ext = QFileInfo(filePath).suffix().toLower();
  if (ext == QLatin1String("f90") || ext == QLatin1String("f95") ||
      ext == QLatin1String("f03") || ext == QLatin1String("f08") ||
      ext == QLatin1String("f") || ext == QLatin1String("for") ||
      ext == QLatin1String("f77") || ext == QLatin1String("ftn")) {
    return FormatterLanguage::Fortran;
  }
  if (ext == QLatin1String("c") || ext == QLatin1String("cc") ||
      ext == QLatin1String("cpp") || ext == QLatin1String("cxx") ||
      ext == QLatin1String("c++") || ext == QLatin1String("h") ||
      ext == QLatin1String("hh") || ext == QLatin1String("hpp") ||
      ext == QLatin1String("hxx") || ext == QLatin1String("h++") ||
      ext == QLatin1String("cu") || ext == QLatin1String("cuh") ||
      ext == QLatin1String("hip") || ext == QLatin1String("m") ||
      ext == QLatin1String("mm")) {
    return FormatterLanguage::Cpp;
  }
  return FormatterLanguage::Unsupported;
}

QString CodeFormatterService::formatterBinaryName(FormatterLanguage lang) {
  switch (lang) {
    case FormatterLanguage::Cpp:
      return QStringLiteral("clang-format");
    case FormatterLanguage::Fortran:
      return QStringLiteral("fprettify");
    case FormatterLanguage::Unsupported:
      break;
  }
  return {};
}

std::vector<LineDiffHunk> CodeFormatterService::computeMinimalLineDiffEdits(
    const std::string& originalUtf8,
    const std::string& formattedUtf8) {
  if (originalUtf8 == formattedUtf8) return {};

  const auto origLines = splitLinesPreservingNewline(originalUtf8);
  const auto fmtLines = splitLinesPreservingNewline(formattedUtf8);

  const size_t n = origLines.size();
  const size_t m = fmtLines.size();

  size_t prefix = 0;
  while (prefix < n && prefix < m && origLines[prefix] == fmtLines[prefix]) {
    ++prefix;
  }

  size_t suffix = 0;
  while (suffix < (n - prefix) && suffix < (m - prefix) &&
         origLines[n - 1 - suffix] == fmtLines[m - 1 - suffix]) {
    ++suffix;
  }

  const size_t midN = n - prefix - suffix;
  const size_t midM = m - prefix - suffix;
  if (midN == 0 && midM == 0) return {};

  constexpr size_t kMaxLcsWindow = 400;
  if (midN > kMaxLcsWindow || midM > kMaxLcsWindow) {
    return {LineDiffHunk{
        .startLine = prefix,
        .removedLineCount = midN,
        .replacementUtf8 = joinLineViews(fmtLines, prefix, prefix + midM),
    }};
  }

  // Exact LCS DP over the middle window so untouched interior lines preserve their AnchorStore entries.
  const size_t cols = midM + 1;
  std::vector<uint32_t> dp((midN + 1) * cols, 0u);
  for (size_t i = midN; i > 0; --i) {
    for (size_t j = midM; j > 0; --j) {
      if (origLines[prefix + i - 1] == fmtLines[prefix + j - 1]) {
        dp[(i - 1) * cols + (j - 1)] = dp[i * cols + j] + 1u;
      } else {
        dp[(i - 1) * cols + (j - 1)] = (std::max)(dp[i * cols + (j - 1)], dp[(i - 1) * cols + j]);
      }
    }
  }

  std::vector<LineDiffHunk> hunks;
  size_t i = 0;
  size_t j = 0;
  while (i < midN || j < midM) {
    if (i < midN && j < midM && origLines[prefix + i] == fmtLines[prefix + j]) {
      ++i;
      ++j;
      continue;
    }
    const size_t hunkOrigStart = i;
    const size_t hunkFmtStart = j;
    while (i < midN || j < midM) {
      if (i < midN && j < midM && origLines[prefix + i] == fmtLines[prefix + j]) {
        break;
      }
      if (i < midN && (j == midM || dp[(i + 1) * cols + j] >= dp[i * cols + (j + 1)])) {
        ++i;
      } else {
        ++j;
      }
    }
    hunks.push_back(LineDiffHunk{
        .startLine = prefix + hunkOrigStart,
        .removedLineCount = i - hunkOrigStart,
        .replacementUtf8 = joinLineViews(fmtLines, prefix + hunkFmtStart, prefix + j),
    });
  }
  return hunks;
}

size_t CodeFormatterService::applyFormattedTextToBuffer(core::editor::BufferEngine& engine,
                                                        const std::string& formattedUtf8) {
  const std::string originalUtf8 = engine.text();
  const auto hunks = computeMinimalLineDiffEdits(originalUtf8, formattedUtf8);
  if (hunks.empty()) return 0;

  const auto origLines = splitLinesPreservingNewline(originalUtf8);
  std::vector<size_t> lineStartBytes(origLines.size() + 1, 0u);
  for (size_t idx = 0; idx < origLines.size(); ++idx) {
    lineStartBytes[idx + 1] = lineStartBytes[idx] + origLines[idx].size();
  }

  core::editor::BufferEngine::ScopedUndoGroup undoGroup(engine, /*breakPriorCoalesce=*/true);
  for (auto it = hunks.rbegin(); it != hunks.rend(); ++it) {
    const size_t startLine = (std::min)(it->startLine, origLines.size());
    const size_t endLine = (std::min)(startLine + it->removedLineCount, origLines.size());
    const size_t startByte = lineStartBytes[startLine];
    const size_t endByte = lineStartBytes[endLine];
    engine.replace_range(startByte, endByte - startByte, it->replacementUtf8);
  }
  return hunks.size();
}

FormatResult CodeFormatterService::formatSync(const FormatOptions& options) {
  FormatResult res;
  const FormatterLanguage lang = detectLanguage(options.filePath);
  if (lang == FormatterLanguage::Unsupported) {
    res.errorMessage =
        QObject::tr("Formatting is supported for C/C++ (clang-format) and Fortran (fprettify) files.");
    return res;
  }

  const QString binName = formatterBinaryName(lang);
  const QString exe = resolveExecutable(options, binName);
  if (exe.isEmpty()) {
    res.binaryMissing = true;
    res.missingBinaryName = binName;
    res.errorMessage = QObject::tr("Formatter '%1' not found in PATH.").arg(binName);
    return res;
  }

  QProcess proc;
  const QFileInfo fi(options.filePath);
  if (fi.dir().exists()) {
    proc.setWorkingDirectory(fi.absolutePath());
  }

  QStringList args;
  QByteArray stdinBytes = options.sourceText.toUtf8();
  const bool hasRange = options.startLineOneBased > 0 && options.endLineOneBased >= options.startLineOneBased;

  if (lang == FormatterLanguage::Cpp) {
    args << QStringLiteral("--style=file")
         << QStringLiteral("--fallback-style=LLVM")
         << QStringLiteral("--assume-filename=%1").arg(options.filePath);
    if (hasRange) {
      args << QStringLiteral("--lines=%1:%2")
                  .arg(options.startLineOneBased)
                  .arg(options.endLineOneBased);
    }
  } else {
    args << QStringLiteral("--silent");
    if (hasRange) {
      // fprettify formats stdin->stdout cleanly; format only the selected line slice and splice back.
      const QStringList allLines = options.sourceText.split(QLatin1Char('\n'));
      const int sIdx = std::clamp(options.startLineOneBased - 1, 0, (std::max)(0, static_cast<int>(allLines.size()) - 1));
      const int eIdx = std::clamp(options.endLineOneBased - 1, sIdx, (std::max)(0, static_cast<int>(allLines.size()) - 1));
      QStringList slice;
      for (int i = sIdx; i <= eIdx; ++i) slice.append(allLines.at(i));
      stdinBytes = slice.join(QLatin1Char('\n')).toUtf8();
    }
  }

  proc.start(exe, args, QIODevice::ReadWrite);
  if (!proc.waitForStarted(2000)) {
    res.errorMessage = QObject::tr("Failed to launch '%1': %2").arg(binName, proc.errorString());
    return res;
  }

  if (!stdinBytes.isEmpty()) {
    proc.write(stdinBytes);
  }
  proc.closeWriteChannel();

  const int waitMs = std::clamp(options.timeoutMs, 250, 30000);
  if (!proc.waitForFinished(waitMs)) {
    proc.kill();
    proc.waitForFinished(1000);
    res.errorMessage = QObject::tr("Formatter '%1' timed out after %2 ms.").arg(binName).arg(waitMs);
    return res;
  }

  if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
    const QString stderrText = QString::fromUtf8(proc.readAllStandardError()).trimmed();
    res.errorMessage = stderrText.isEmpty()
                           ? QObject::tr("Formatter '%1' exited with code %2.").arg(binName).arg(proc.exitCode())
                           : QObject::tr("Formatter '%1' failed: %2").arg(binName, stderrText);
    return res;
  }

  QString outputText = QString::fromUtf8(proc.readAllStandardOutput());
  if (lang == FormatterLanguage::Fortran && hasRange) {
    QStringList allLines = options.sourceText.split(QLatin1Char('\n'));
    const int sIdx = std::clamp(options.startLineOneBased - 1, 0, (std::max)(0, static_cast<int>(allLines.size()) - 1));
    const int eIdx = std::clamp(options.endLineOneBased - 1, sIdx, (std::max)(0, static_cast<int>(allLines.size()) - 1));
    if (outputText.endsWith(QLatin1Char('\n')) && !options.sourceText.endsWith(QLatin1Char('\n'))) {
      outputText.chop(1);
    }
    const QStringList formattedSlice = outputText.split(QLatin1Char('\n'));
    QStringList rebuilt;
    rebuilt.reserve(allLines.size() - (eIdx - sIdx + 1) + formattedSlice.size());
    for (int i = 0; i < sIdx; ++i) rebuilt.append(allLines.at(i));
    for (const QString& fl : formattedSlice) rebuilt.append(fl);
    for (int i = eIdx + 1; i < allLines.size(); ++i) rebuilt.append(allLines.at(i));
    outputText = rebuilt.join(QLatin1Char('\n'));
  }

  if (options.sourceText.contains(QStringLiteral("\r\n")) &&
      !outputText.contains(QStringLiteral("\r\n"))) {
    outputText.replace(QStringLiteral("\n"), QStringLiteral("\r\n"));
  }

  res.ok = true;
  res.formattedText = std::move(outputText);
  return res;
}

void CodeFormatterService::formatAsync(QObject* receiver,
                                       const FormatOptions& options,
                                       std::function<void(FormatResult)> callback) {
  QPointer<QObject> guarded(receiver);
  (void)QtConcurrent::run([guarded, options, cb = std::move(callback)]() mutable {
    FormatResult res = formatSync(options);
    if (!guarded || !cb) return;
    QMetaObject::invokeMethod(
        guarded.data(),
        [guarded, res = std::move(res), cb = std::move(cb)]() mutable {
          if (guarded && cb) cb(std::move(res));
        },
        Qt::QueuedConnection);
  });
}

}  // namespace gridlock::services::editor
