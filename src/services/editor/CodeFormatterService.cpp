/**
 * @file CodeFormatterService.cpp
 * @brief Registry-driven implementation of `CodeFormatterService` (built-in `clang-format`,
 *        `fprettify`, `rustfmt`, `zig fmt`, `odinfmt`, plus custom `registerFormatter` entries).
 */

#include "CodeFormatterService.hpp"

#include "../../core/managers/ConfigManager.hpp"
#include "../../core/plugins/PluginIdeBridgeStores.hpp"
#include "../../core/process/TrustedProcessRunner.hpp"
#include "../../core/project/ToolchainProjectDetector.hpp"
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
#include <mutex>
#include <string_view>
#include <utility>

namespace gridlock::services::editor {

namespace {

class DescriptorCodeFormatter final : public ICodeFormatter {
 public:
  explicit DescriptorCodeFormatter(FormatterDescriptor desc) : m_desc(std::move(desc)) {
    for (QString& ext : m_desc.extensions) {
      ext = ext.trimmed().toLower();
      while (ext.startsWith(QLatin1Char('.'))) ext.remove(0, 1);
    }
  }

  const FormatterDescriptor& descriptor() const noexcept override { return m_desc; }

 private:
  FormatterDescriptor m_desc;
};

class PluginBridgedCodeFormatter final : public ICodeFormatter {
 public:
  explicit PluginBridgedCodeFormatter(core::plugins::PluginFormatterSpec spec)
      : m_spec(std::move(spec)) {
    m_desc.id = m_spec.id;
    m_desc.extensions = m_spec.extensions;
    m_desc.executable = m_spec.program;
    m_desc.inputMode = m_spec.useStdin ? FormatterInputMode::Stdin : FormatterInputMode::InPlaceFile;
    m_desc.requiresTrust = true;
    m_desc.buildArgs = [args = m_spec.args](const FormatOptions&, const QString&) { return args; };
  }

  const FormatterDescriptor& descriptor() const noexcept override { return m_desc; }

  bool isInProcess() const noexcept override {
    return m_spec.mode == core::plugins::PluginFormatterExecMode::InProcess;
  }

  FormatResult formatInProcess(const FormatOptions& options) const override {
    FormatResult res;
    if (!m_spec.inProcessFormat) {
      res.errorMessage = QObject::tr("In-process formatter '%1' has no callback.").arg(m_spec.id);
      return res;
    }
    const auto out = m_spec.inProcessFormat(options.filePath, options.sourceText, options.workspaceRoot);
    res.ok = out.ok;
    res.formattedText = out.formattedText;
    res.errorMessage = out.errorMessage;
    return res;
  }

 private:
  core::plugins::PluginFormatterSpec m_spec;
  FormatterDescriptor m_desc;
};

struct FormatterRegistryState {
  mutable std::mutex mutex;
  std::vector<std::shared_ptr<const ICodeFormatter>> formatters;

  FormatterRegistryState() { registerBuiltinsLocked(); }

  void registerBuiltinsLocked() {
    formatters.push_back(std::make_shared<DescriptorCodeFormatter>(FormatterDescriptor{
        .id = QStringLiteral("clang-format"),
        .legacyLanguage = FormatterLanguage::Cpp,
        .extensions = {QStringLiteral("c"), QStringLiteral("cc"), QStringLiteral("cpp"),
                       QStringLiteral("cxx"), QStringLiteral("c++"), QStringLiteral("h"),
                       QStringLiteral("hh"), QStringLiteral("hpp"), QStringLiteral("hxx"),
                       QStringLiteral("h++"), QStringLiteral("cu"), QStringLiteral("cuh"),
                       QStringLiteral("hip"), QStringLiteral("m"), QStringLiteral("mm")},
        .executable = QStringLiteral("clang-format"),
        .rootMarkers = {QStringLiteral(".clang-format"), QStringLiteral(".git")},
        .inputMode = FormatterInputMode::Stdin,
        .requiresTrust = false,
        .searchUserToolDirs = false,
        .spliceSelectionSlice = false,
        .resolveConfiguredBinary = {},
        .buildArgs =
            [](const FormatOptions& opts, const QString&) {
              QStringList args;
              args << QStringLiteral("--style=file")
                   << QStringLiteral("--fallback-style=LLVM")
                   << QStringLiteral("--assume-filename=%1").arg(opts.filePath);
              if (opts.startLineOneBased > 0 && opts.endLineOneBased >= opts.startLineOneBased) {
                args << QStringLiteral("--lines=%1:%2")
                            .arg(opts.startLineOneBased)
                            .arg(opts.endLineOneBased);
              }
              return args;
            },
    }));

    formatters.push_back(std::make_shared<DescriptorCodeFormatter>(FormatterDescriptor{
        .id = QStringLiteral("fprettify"),
        .legacyLanguage = FormatterLanguage::Fortran,
        .extensions = {QStringLiteral("f90"), QStringLiteral("f95"), QStringLiteral("f03"),
                       QStringLiteral("f08"), QStringLiteral("f"), QStringLiteral("for"),
                       QStringLiteral("f77"), QStringLiteral("ftn")},
        .executable = QStringLiteral("fprettify"),
        .rootMarkers = {QStringLiteral(".git")},
        .inputMode = FormatterInputMode::Stdin,
        .requiresTrust = false,
        .searchUserToolDirs = false,
        .spliceSelectionSlice = true,
        .resolveConfiguredBinary = {},
        .buildArgs =
            [](const FormatOptions&, const QString&) {
              return QStringList{QStringLiteral("--silent")};
            },
    }));

    formatters.push_back(std::make_shared<DescriptorCodeFormatter>(FormatterDescriptor{
        .id = QStringLiteral("rustfmt"),
        .legacyLanguage = FormatterLanguage::Rust,
        .extensions = {QStringLiteral("rs")},
        .executable = QStringLiteral("rustfmt"),
        .rootMarkers = {QStringLiteral("Cargo.toml"), QStringLiteral("rust-toolchain.toml"),
                        QStringLiteral(".git")},
        .inputMode = FormatterInputMode::Stdin,
        .requiresTrust = true,
        .searchUserToolDirs = true,
        .spliceSelectionSlice = false,
        .resolveConfiguredBinary =
            [](const QString&, const QString&) {
              return core::ConfigManager::instance().globalRustfmtPath();
            },
        .buildArgs =
            [](const FormatOptions& opts, const QString&) {
              return QStringList{
                  QStringLiteral("--emit=stdout"),
                  QStringLiteral("--edition=%1")
                      .arg(CodeFormatterService::discoverRustEdition(opts.filePath)),
              };
            },
    }));

    formatters.push_back(std::make_shared<DescriptorCodeFormatter>(FormatterDescriptor{
        .id = QStringLiteral("zig-fmt"),
        .legacyLanguage = FormatterLanguage::Zig,
        .extensions = {QStringLiteral("zig"), QStringLiteral("zon")},
        .executable = QStringLiteral("zig"),
        .rootMarkers = {QStringLiteral("build.zig"), QStringLiteral("build.zig.zon"),
                        QStringLiteral(".git")},
        .inputMode = FormatterInputMode::Stdin,
        .requiresTrust = true,
        .searchUserToolDirs = true,
        .spliceSelectionSlice = false,
        .resolveConfiguredBinary =
            [](const QString&, const QString& workspaceRoot) {
              if (workspaceRoot.trimmed().isEmpty()) return QString();
              const auto wsCfg = core::ToolchainProjectDetector::loadWorkspaceSettings(workspaceRoot);
              return wsCfg.zigPath.trimmed();
            },
        .buildArgs =
            [](const FormatOptions&, const QString&) {
              return QStringList{QStringLiteral("fmt"), QStringLiteral("--stdin")};
            },
    }));

    formatters.push_back(std::make_shared<DescriptorCodeFormatter>(FormatterDescriptor{
        .id = QStringLiteral("odinfmt"),
        .legacyLanguage = FormatterLanguage::Odin,
        .extensions = {QStringLiteral("odin")},
        .executable = QStringLiteral("odinfmt"),
        .rootMarkers = {QStringLiteral("ols.json"), QStringLiteral(".git")},
        .inputMode = FormatterInputMode::Stdin,
        .requiresTrust = true,
        .searchUserToolDirs = true,
        .spliceSelectionSlice = false,
        .resolveConfiguredBinary =
            [](const QString&, const QString&) {
              return core::ConfigManager::instance().globalOdinfmtPath();
            },
        .buildArgs =
            [](const FormatOptions&, const QString&) {
              return QStringList{QStringLiteral("-stdin")};
            },
    }));
  }
};

FormatterRegistryState& registryState() {
  static FormatterRegistryState state;
  return state;
}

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

[[nodiscard]] QString discoverProjectRoot(const QStringList& markers, const QString& filePath) {
  if (filePath.trimmed().isEmpty()) return {};
  const QFileInfo fi(filePath.trimmed());
  QDir dir(fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath());
  for (int depth = 0; depth < 12; ++depth) {
    for (const QString& m : markers) {
      if (!m.isEmpty() && QFileInfo::exists(dir.filePath(m))) return dir.absolutePath();
    }
    if (!dir.cdUp()) break;
  }
  return fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath();
}

}  // namespace

void CodeFormatterService::registerFormatter(FormatterDescriptor descriptor) {
  registerFormatter(std::make_shared<DescriptorCodeFormatter>(std::move(descriptor)));
}

void CodeFormatterService::registerFormatter(std::shared_ptr<const ICodeFormatter> formatter) {
  if (!formatter || formatter->descriptor().id.trimmed().isEmpty()) return;
  auto& state = registryState();
  std::scoped_lock lock(state.mutex);
  const QString id = formatter->descriptor().id.trimmed();
  state.formatters.erase(
      std::remove_if(state.formatters.begin(), state.formatters.end(),
                     [&](const auto& f) { return f && f->descriptor().id == id; }),
      state.formatters.end());
  state.formatters.push_back(std::move(formatter));
}

bool CodeFormatterService::unregisterFormatter(const QString& id) {
  if (id.trimmed().isEmpty()) return false;
  auto& state = registryState();
  std::scoped_lock lock(state.mutex);
  const size_t before = state.formatters.size();
  state.formatters.erase(
      std::remove_if(state.formatters.begin(), state.formatters.end(),
                     [&](const auto& f) { return f && f->descriptor().id == id; }),
      state.formatters.end());
  return state.formatters.size() != before;
}

std::shared_ptr<const ICodeFormatter> CodeFormatterService::findFormatterForFile(
    const QString& filePath) {
  const QString ext = QFileInfo(filePath).suffix().toLower();
  if (ext.isEmpty()) return nullptr;
  auto& state = registryState();
  std::scoped_lock lock(state.mutex);
  // Reverse search so newly registered custom/test formatters take precedence.
  for (auto it = state.formatters.rbegin(); it != state.formatters.rend(); ++it) {
    const auto& fmt = *it;
    if (!fmt) continue;
    for (const QString& rawExt : fmt->descriptor().extensions) {
      QString clean = rawExt.trimmed().toLower();
      while (clean.startsWith(QLatin1Char('.'))) clean.remove(0, 1);
      if (clean == ext) return fmt;
    }
  }
  if (auto plug = core::plugins::PluginFormatterStore::instance().findForFile(filePath); plug.has_value()) {
    return std::make_shared<PluginBridgedCodeFormatter>(std::move(*plug));
  }
  return nullptr;
}

std::shared_ptr<const ICodeFormatter> CodeFormatterService::findFormatterById(const QString& id) {
  if (id.trimmed().isEmpty()) return nullptr;
  {
    auto& state = registryState();
    std::scoped_lock lock(state.mutex);
    for (auto it = state.formatters.rbegin(); it != state.formatters.rend(); ++it) {
      if (*it && (*it)->descriptor().id == id) return *it;
    }
  }
  if (auto plug = core::plugins::PluginFormatterStore::instance().findById(id); plug.has_value()) {
    return std::make_shared<PluginBridgedCodeFormatter>(std::move(*plug));
  }
  return nullptr;
}

std::vector<std::shared_ptr<const ICodeFormatter>> CodeFormatterService::registeredFormatters() {
  std::vector<std::shared_ptr<const ICodeFormatter>> out;
  {
    auto& state = registryState();
    std::scoped_lock lock(state.mutex);
    out = state.formatters;
  }
  for (auto& spec : core::plugins::PluginFormatterStore::instance().allFormatters()) {
    out.push_back(std::make_shared<PluginBridgedCodeFormatter>(std::move(spec)));
  }
  return out;
}

bool CodeFormatterService::supportsFile(const QString& filePath) {
  return findFormatterForFile(filePath) != nullptr;
}

FormatterLanguage CodeFormatterService::detectLanguage(const QString& filePath) {
  if (const auto fmt = findFormatterForFile(filePath)) {
    return fmt->descriptor().legacyLanguage;
  }
  return FormatterLanguage::Unsupported;
}

QString CodeFormatterService::formatterBinaryName(FormatterLanguage lang) {
  if (lang == FormatterLanguage::Unsupported) return {};
  auto& state = registryState();
  std::scoped_lock lock(state.mutex);
  for (const auto& fmt : state.formatters) {
    if (fmt && fmt->descriptor().legacyLanguage == lang) {
      return fmt->descriptor().executable;
    }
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
  const auto formatter = findFormatterForFile(options.filePath);
  if (!formatter) {
    QStringList names;
    for (const auto& f : registeredFormatters()) {
      if (f && !f->descriptor().executable.isEmpty()) names.append(f->descriptor().executable);
    }
    res.errorMessage = QObject::tr(
        "No code formatter is registered for '%1' (registered formatters: %2).")
        .arg(QFileInfo(options.filePath).fileName(), names.join(QStringLiteral(", ")));
    return res;
  }

  if (formatter->isInProcess()) {
    return formatter->formatInProcess(options);
  }

  const FormatterDescriptor& desc = formatter->descriptor();
  const QString binName = desc.executable;
  const QString effectiveRoot = !options.workspaceRoot.trimmed().isEmpty()
                                    ? options.workspaceRoot.trimmed()
                                    : discoverProjectRoot(desc.rootMarkers, options.filePath);

  core::process::IProcessRunner& runner =
      options.processRunner ? *options.processRunner
                            : core::process::TrustedProcessRunner::sharedDefault();

  if (desc.requiresTrust || !options.workspaceRoot.trimmed().isEmpty()) {
    if (effectiveRoot.isEmpty() || !runner.isWorkspaceTrusted(effectiveRoot)) {
      res.trustBlocked = true;
      res.errorMessage = QObject::tr(
          "Workspace is untrusted; trust '%1' before running external formatter '%2'.")
          .arg(effectiveRoot.isEmpty() ? options.filePath : effectiveRoot, binName);
      glLogWarn("formatter", QStringLiteral("Blocked external formatter in untrusted workspace"),
                QStringLiteral("tool=%1 root=%2").arg(binName, effectiveRoot));
      return res;
    }
  }

  const QString configuredBin =
      formatter->resolveConfiguredExecutable(options.filePath, effectiveRoot);
  // When a custom/mock IProcessRunner is injected in tests, allow executing configured/symbolic binary names directly.
  const QString exe = options.processRunner
                          ? (!options.binaryOverride.trimmed().isEmpty()
                                 ? options.binaryOverride.trimmed()
                                 : (!configuredBin.isEmpty() ? configuredBin : binName))
                          : resolveExecutable(options, binName, configuredBin, desc.searchUserToolDirs);
  if (exe.isEmpty()) {
    res.binaryMissing = true;
    res.missingBinaryName = binName;
    res.errorMessage = QObject::tr("Formatter '%1' not found in PATH.").arg(binName);
    return res;
  }

  const QFileInfo fi(options.filePath);
  const bool hasRange =
      options.startLineOneBased > 0 && options.endLineOneBased >= options.startLineOneBased;
  const QStringList args = formatter->buildArguments(options, effectiveRoot);
  QByteArray stdinBytes = options.sourceText.toUtf8();

  if (desc.spliceSelectionSlice && hasRange) {
    const QStringList allLines = options.sourceText.split(QLatin1Char('\n'));
    const int sIdx = std::clamp(options.startLineOneBased - 1, 0,
                                (std::max)(0, static_cast<int>(allLines.size()) - 1));
    const int eIdx = std::clamp(options.endLineOneBased - 1, sIdx,
                                (std::max)(0, static_cast<int>(allLines.size()) - 1));
    QStringList slice;
    for (int i = sIdx; i <= eIdx; ++i) slice.append(allLines.at(i));
    stdinBytes = slice.join(QLatin1Char('\n')).toUtf8();
  }

  const int waitMs = std::clamp(options.timeoutMs, 250, 30000);
  core::process::ProcessRequest req;
  req.program = exe;
  req.args = args;
  if (fi.dir().exists()) {
    req.workingDir = fi.absolutePath();
  }
  req.workspaceRoot = effectiveRoot;
  if (desc.inputMode == FormatterInputMode::Stdin) {
    req.stdinBytes = stdinBytes;
  }
  req.trustPolicy = (desc.requiresTrust || !options.workspaceRoot.trimmed().isEmpty())
                        ? core::process::ProcessTrustPolicy::WorkspaceTrustedRequired
                        : core::process::ProcessTrustPolicy::SystemToolReadOnly;
  req.localePolicy = core::process::ProcessLocalePolicy::MachineParseUtf8;
  req.timeoutMs = waitMs;
  req.maxStdoutBytes = 16LL * 1024LL * 1024LL;

  const core::process::ProcessResult procRes = runner.runBoundedSync(req);
  if (procRes.trustBlocked) {
    res.trustBlocked = true;
    res.errorMessage = QObject::tr(
        "Workspace is untrusted; trust '%1' before running external formatter '%2'.")
        .arg(effectiveRoot.isEmpty() ? options.filePath : effectiveRoot, binName);
    return res;
  }
  if (!procRes.started) {
    res.errorMessage = QObject::tr("Failed to launch '%1': %2").arg(binName, procRes.errorString);
    return res;
  }
  if (procRes.timedOut) {
    res.errorMessage = QObject::tr("Formatter '%1' timed out after %2 ms.").arg(binName).arg(waitMs);
    return res;
  }
  if (!procRes.succeeded()) {
    const QString stderrText = QString::fromUtf8(procRes.stderrBytes).trimmed();
    res.errorMessage = stderrText.isEmpty()
                           ? QObject::tr("Formatter '%1' exited with code %2.").arg(binName).arg(procRes.exitCode)
                           : QObject::tr("Formatter '%1' failed: %2").arg(binName, stderrText);
    glLogWarn("formatter", QStringLiteral("External formatter exited with error"),
              QStringLiteral("tool=%1 code=%2 err=%3")
                  .arg(binName)
                  .arg(procRes.exitCode)
                  .arg(stderrText.left(240)));
    return res;
  }

  QString outputText = QString::fromUtf8(procRes.stdoutBytes);
  if (desc.spliceSelectionSlice && hasRange) {
    const QStringList allLines = options.sourceText.split(QLatin1Char('\n'));
    const int sIdx = std::clamp(options.startLineOneBased - 1, 0,
                                (std::max)(0, static_cast<int>(allLines.size()) - 1));
    const int eIdx = std::clamp(options.endLineOneBased - 1, sIdx,
                                (std::max)(0, static_cast<int>(allLines.size()) - 1));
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
