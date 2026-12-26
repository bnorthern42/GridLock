/**
 * @file CodeFormatterService.cpp
 * @brief Implementation of `CodeFormatterService` (`clang-format` / `fprettify` + minimal line-diff).
 */

#include "CodeFormatterService.hpp"

#include "../../core/managers/ConfigManager.hpp"
#include "../../core/project/PolyglotBuildDetector.hpp"
#include "../../core/utils/ErrorLog.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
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

[[nodiscard]] QString resolveExecutable(const FormatOptions& options,
                                        const QString& defaultBin,
                                        const QString& configuredBin,
                                        bool searchUserToolDirs) {
  const QString chosen = !options.binaryOverride.trimmed().isEmpty()
                             ? options.binaryOverride.trimmed()
                             : (!configuredBin.trimmed().isEmpty() ? configuredBin.trimmed() : defaultBin);
  if (chosen.contains(QLatin1Char('/'))) {
    const QFileInfo fi(chosen);
    return (fi.exists() && fi.isFile() && fi.isExecutable()) ? fi.absoluteFilePath() : QString();
  }
  QString resolved = QStandardPaths::findExecutable(chosen);
  if (resolved.isEmpty() && searchUserToolDirs) {
    const QStringList extraDirs = {
        QDir::homePath() + QStringLiteral("/.cargo/bin"),
        QDir::homePath() + QStringLiteral("/.local/bin"),
        QStringLiteral("/usr/local/bin"),
        QStringLiteral("/usr/bin"),
    };
    resolved = QStandardPaths::findExecutable(chosen, extraDirs);
  }
  return resolved;
}

[[nodiscard]] QString parseEditionFromCargoToml(const QString& cargoTomlPath, bool* outUsesWorkspace) {
  QFile f(cargoTomlPath);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
  const QStringList lines = QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'));

  static const QRegularExpression kEditionValRe(
      QStringLiteral(R"(^\s*edition\s*=\s*["'](\d{4})["'])"));
  static const QRegularExpression kEditionWsRe(
      QStringLiteral(R"(^\s*edition\.workspace\s*=\s*true\b)"));
  static const QRegularExpression kEditionInlineWsRe(
      QStringLiteral(R"(^\s*edition\s*=\s*\{[^}]*\bworkspace\s*=\s*true\b)"));

  QString section;
  QString packageEdition;
  QString workspaceEdition;
  bool usesWs = false;
  for (const QString& rawLine : lines) {
    const QString line = rawLine.section(QLatin1Char('#'), 0, 0).trimmed();
    if (line.isEmpty()) continue;
    if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']'))) {
      section = line.mid(1, line.size() - 2).trimmed();
      continue;
    }
    if (section == QLatin1String("package")) {
      if (const auto m = kEditionValRe.match(line); m.hasMatch()) {
        packageEdition = m.captured(1);
      } else if (kEditionWsRe.match(line).hasMatch() || kEditionInlineWsRe.match(line).hasMatch()) {
        usesWs = true;
      }
    } else if (section == QLatin1String("workspace.package")) {
      if (const auto m = kEditionValRe.match(line); m.hasMatch()) {
        workspaceEdition = m.captured(1);
      }
    }
  }
  if (outUsesWorkspace) *outUsesWorkspace = usesWs;
  if (!packageEdition.isEmpty()) return packageEdition;
  if (!workspaceEdition.isEmpty()) return workspaceEdition;
  return {};
}

[[nodiscard]] QString discoverProjectRootForFormatter(FormatterLanguage lang, const QString& filePath) {
  if (filePath.trimmed().isEmpty()) return {};
  const QFileInfo fi(filePath.trimmed());
  QDir dir(fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath());
  QStringList markers;
  if (lang == FormatterLanguage::Rust) {
    markers = {QStringLiteral("Cargo.toml"), QStringLiteral("rust-toolchain.toml"), QStringLiteral(".git")};
  } else if (lang == FormatterLanguage::Zig) {
    markers = {QStringLiteral("build.zig"), QStringLiteral("build.zig.zon"), QStringLiteral(".git")};
  } else if (lang == FormatterLanguage::Odin) {
    markers = {QStringLiteral("ols.json"), QStringLiteral(".git")};
  }
  for (int depth = 0; depth < 12; ++depth) {
    for (const QString& m : markers) {
      if (QFileInfo::exists(dir.filePath(m))) return dir.absolutePath();
    }
    if (!dir.cdUp()) break;
  }
  return fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath();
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
  if (ext == QLatin1String("rs")) {
    return FormatterLanguage::Rust;
  }
  if (ext == QLatin1String("zig") || ext == QLatin1String("zon")) {
    return FormatterLanguage::Zig;
  }
  if (ext == QLatin1String("odin")) {
    return FormatterLanguage::Odin;
  }
  return FormatterLanguage::Unsupported;
}

QString CodeFormatterService::formatterBinaryName(FormatterLanguage lang) {
  switch (lang) {
    case FormatterLanguage::Cpp:
      return QStringLiteral("clang-format");
    case FormatterLanguage::Fortran:
      return QStringLiteral("fprettify");
    case FormatterLanguage::Rust:
      return QStringLiteral("rustfmt");
    case FormatterLanguage::Zig:
      return QStringLiteral("zig");
    case FormatterLanguage::Odin:
      return QStringLiteral("odinfmt");
    case FormatterLanguage::Unsupported:
      break;
  }
  return {};
}

QString CodeFormatterService::discoverRustEdition(const QString& filePath) {
  if (filePath.trimmed().isEmpty()) return QStringLiteral("2021");
  const QFileInfo fi(filePath.trimmed());
  QDir dir(fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath());
  bool pendingWorkspaceInheritance = false;
  for (int depth = 0; depth < 12; ++depth) {
    const QString cargoPath = dir.filePath(QStringLiteral("Cargo.toml"));
    if (QFileInfo::exists(cargoPath) && QFileInfo(cargoPath).isFile()) {
      bool usesWs = false;
      const QString found = parseEditionFromCargoToml(cargoPath, &usesWs);
      if (!found.isEmpty()) return found;
      if (usesWs) pendingWorkspaceInheritance = true;
      else if (!pendingWorkspaceInheritance) break;
    }
    if (!dir.cdUp()) break;
  }
  return QStringLiteral("2021");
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
    res.errorMessage = QObject::tr(
        "Formatting is supported for C/C++ (clang-format), Fortran (fprettify), "
        "Rust (rustfmt), Zig (zig fmt), and Odin (odinfmt) files.");
    return res;
  }

  const bool isPolyglot = (lang == FormatterLanguage::Rust || lang == FormatterLanguage::Zig ||
                           lang == FormatterLanguage::Odin);
  const QString binName = formatterBinaryName(lang);
  const QString effectiveRoot = !options.workspaceRoot.trimmed().isEmpty()
                                    ? options.workspaceRoot.trimmed()
                                    : discoverProjectRootForFormatter(lang, options.filePath);

  // Enforce workspace trust for external polyglot formatters (and whenever workspaceRoot is supplied).
  if (isPolyglot || !options.workspaceRoot.trimmed().isEmpty()) {
    if (effectiveRoot.isEmpty() || !core::ConfigManager::instance().isWorkspaceTrusted(effectiveRoot)) {
      res.trustBlocked = true;
      res.errorMessage = QObject::tr(
          "Workspace is untrusted; trust '%1' before running external formatter '%2'.")
          .arg(effectiveRoot.isEmpty() ? options.filePath : effectiveRoot, binName);
      glLogWarn("formatter", QStringLiteral("Blocked external formatter in untrusted workspace"),
                QStringLiteral("tool=%1 root=%2").arg(binName, effectiveRoot));
      return res;
    }
  }

  QString configuredBin;
  if (lang == FormatterLanguage::Rust) {
    configuredBin = core::ConfigManager::instance().globalRustfmtPath();
  } else if (lang == FormatterLanguage::Zig && !effectiveRoot.isEmpty()) {
    const auto wsCfg = core::PolyglotBuildDetector::loadWorkspaceSettings(effectiveRoot);
    if (!wsCfg.zigPath.trimmed().isEmpty()) configuredBin = wsCfg.zigPath.trimmed();
  } else if (lang == FormatterLanguage::Odin) {
    configuredBin = core::ConfigManager::instance().globalOdinfmtPath();
  }

  const QString exe = resolveExecutable(options, binName, configuredBin, isPolyglot);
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
  } else if (lang == FormatterLanguage::Fortran) {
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
  } else if (lang == FormatterLanguage::Rust) {
    args << QStringLiteral("--emit=stdout")
         << QStringLiteral("--edition=%1").arg(discoverRustEdition(options.filePath));
  } else if (lang == FormatterLanguage::Zig) {
    args << QStringLiteral("fmt") << QStringLiteral("--stdin");
  } else if (lang == FormatterLanguage::Odin) {
    args << QStringLiteral("-stdin");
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
    glLogWarn("formatter", QStringLiteral("External formatter exited with error"),
              QStringLiteral("tool=%1 code=%2 err=%3")
                  .arg(binName)
                  .arg(proc.exitCode())
                  .arg(stderrText.left(240)));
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
