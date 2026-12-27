/**
 * @file PolyglotBuildRunner.cpp
 * @brief Trust-gated tool probing, metadata/step discovery, and shell-free command synthesis
 *        for Cargo/Rust, Odin, and Zig workspaces.
 */

#include "PolyglotBuildRunner.hpp"

#include "MakeAutotoolsDetector.hpp"
#include "MakeAutotoolsRunner.hpp"
#include "PolyglotBuildDetector.hpp"
#include "../managers/ConfigManager.hpp"
#include "../process/TrustedProcessRunner.hpp"
#include "../utils/WorkspaceSecurityGuard.hpp"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>

namespace gridlock::core {

namespace {

constexpr qint64 kMaxDiscoveryBytes = 8 * 1024 * 1024;
constexpr int kToolProbeTimeoutMs = 1500;

QString formatShellCommand(const QString& program, const QStringList& args) {
  return utils::WorkspaceSecurityGuard::formatShellCommandPreview(program, args);
}

QString probeToolFirstLine(const QString& exe, const QStringList& args, bool* exitOkOut = nullptr,
                           int timeoutMs = kToolProbeTimeoutMs) {
  if (exitOkOut) *exitOkOut = false;
  if (exe.trimmed().isEmpty()) return {};
  process::ProcessRequest req;
  req.program = exe;
  req.args = args;
  req.trustPolicy = process::ProcessTrustPolicy::SystemToolReadOnly;
  req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
  req.timeoutMs = timeoutMs;
  req.maxStdoutBytes = 1024LL * 1024LL;
  req.mergeStderrIntoStdout = true;
  const process::ProcessResult res = process::TrustedProcessRunner::sharedDefault().runBoundedSync(req);
  if (!res.started || res.timedOut) return {};
  if (exitOkOut) *exitOkOut = res.succeeded();
  const QString out = QString::fromUtf8(res.stdoutBytes).trimmed();
  const int nl = out.indexOf(QLatin1Char('\n'));
  return (nl >= 0 ? out.left(nl) : out).trimmed();
}

QString resolveRustupExecutable() {
  QString rustupExe = QStandardPaths::findExecutable(QStringLiteral("rustup"));
  if (rustupExe.isEmpty()) {
    const QString homeRustup = QDir::home().filePath(QStringLiteral(".cargo/bin/rustup"));
    if (QFileInfo(homeRustup).isExecutable()) rustupExe = homeRustup;
  }
  return rustupExe;
}

QString resolveExecutable(const QString& customPath, const QString& defaultName) {
  const QString trimmed = customPath.trimmed();
  if (!trimmed.isEmpty()) {
    const QFileInfo fi(trimmed);
    if (fi.exists() && fi.isExecutable()) return fi.absoluteFilePath();
    const QString found = QStandardPaths::findExecutable(trimmed);
    if (!found.isEmpty()) return found;
    return trimmed;
  }
  return QStandardPaths::findExecutable(defaultName);
}

bool isStandaloneOdinDetection(const PolyglotBuildDetection& detection,
                               const PolyglotWorkspaceSettings& settings) {
  if (settings.odinSingleFileMode) return true;
  if (detection.singleSourceFile.isEmpty()) return false;
  const bool hasOlsJson = !detection.odin.olsJsonPath.isEmpty() && QFileInfo(detection.odin.olsJsonPath).isFile();
  if (hasOlsJson) return false;
  return detection.manifestPath.isEmpty() || detection.manifestPath == detection.singleSourceFile ||
         !QFileInfo(detection.manifestPath).isFile();
}

QString defaultOdinOutputPath(const PolyglotBuildDetection& detection,
                              const PolyglotWorkspaceSettings& settings) {
  if (!settings.outputBinaryOverride.trimmed().isEmpty()) {
    const QString ov = settings.outputBinaryOverride.trimmed();
    return QDir::isAbsolutePath(ov) ? QDir::cleanPath(ov)
                                    : QDir::cleanPath(QDir(detection.projectRoot).filePath(ov));
  }
  if (isStandaloneOdinDetection(detection, settings)) {
    const QString src = !settings.odinSingleFile.trimmed().isEmpty() ? settings.odinSingleFile.trimmed()
                                                                     : detection.singleSourceFile;
    const QFileInfo fi(src);
    if (!fi.completeBaseName().isEmpty()) {
      return QDir(fi.absolutePath()).filePath(fi.completeBaseName());
    }
  }
  const QString dirName = QFileInfo(detection.projectRoot).fileName();
  const QString base = dirName.isEmpty() ? QStringLiteral("app") : dirName;
  return QDir(detection.projectRoot).filePath(base);
}

QString defaultRustcStandaloneOutputPath(const QFileInfo& srcFi, const PolyglotWorkspaceSettings& settings,
                                         bool createBuildDir) {
  if (!settings.outputBinaryOverride.trimmed().isEmpty()) {
    const QString ov = settings.outputBinaryOverride.trimmed();
    return QDir::cleanPath(QDir::isAbsolutePath(ov) ? ov : QDir(srcFi.absolutePath()).filePath(ov));
  }
  const QString outDir = QDir(srcFi.absolutePath()).filePath(QStringLiteral("build"));
  if (createBuildDir) (void)QDir().mkpath(outDir);
  return QDir::cleanPath(QDir(outDir).filePath(srcFi.completeBaseName()));
}

BuildCommandSpec makeSafeCleanFileSpec(BuildToolKind kind, const QString& workspaceRoot, const QString& workDir,
                                       const QString& candidatePath, QString* errorOut) {
  BuildCommandSpec spec;
  QString validatedPath;
  if (!utils::WorkspaceSecurityGuard::validatePathWithinWorkspace(candidatePath, workspaceRoot, &validatedPath,
                                                                  errorOut, false)) {
    return spec;
  }
  spec.buildSystem = kind;
  spec.workingDirectory = workDir;
  spec.resolvedBuildDir = workDir;
  spec.fileToRemove = validatedPath;
  spec.workspaceRoot = workspaceRoot;
  spec.shellCommand = QStringLiteral("remove %1").arg(utils::WorkspaceSecurityGuard::shellQuotePosix(validatedPath));
  return spec;
}

}  // namespace

bool PolyglotBuildRunner::checkWorkspaceTrust(const QString& workspaceRoot, QString* errorOut) {
  return MakeAutotoolsRunner::checkWorkspaceTrust(workspaceRoot, errorOut);
}

bool PolyglotBuildRunner::detectCargoShadowsRustup(const QString& cargoPath,
                                                   const QString& rustupPath,
                                                   QString* warningOut) {
  if (rustupPath.trimmed().isEmpty() || cargoPath.trimmed().isEmpty()) return false;
  const QFileInfo cargoFi(cargoPath);
  const QFileInfo rustupFi(rustupPath);
  const QString cargoDir = QDir::cleanPath(cargoFi.absolutePath());
  const QString rustupDir = QDir::cleanPath(rustupFi.absolutePath());
  if (cargoDir == rustupDir) return false;
  const QString cargoCanon = cargoFi.canonicalFilePath();
  const QString rustupCanon = rustupFi.canonicalFilePath();
  if (!cargoCanon.isEmpty() && cargoCanon == rustupCanon) return false;
  // If rustup exists in another directory (e.g. ~/.cargo/bin) while cargo resolves to /usr/bin/cargo,
  // `cargo +<toolchain>` fails with "error: no such command: +...".
  if (QFileInfo::exists(QDir(rustupDir).filePath(QStringLiteral("cargo")))) {
    if (warningOut) {
      *warningOut = QStringLiteral(
                        "System cargo (%1) precedes rustup's proxy (%2) on PATH; "
                        "'cargo +<toolchain>' may fail with 'no such command: +...'. "
                        "Prepend %3 to PATH or leave toolchain as default.")
                        .arg(cargoPath, QDir(rustupDir).filePath(QStringLiteral("cargo")), rustupDir);
    }
    return true;
  }
  return false;
}

bool PolyglotBuildRunner::isValidOdinVersionOutput(const QString& output) {
  static const QRegularExpression kOdinVerRe(
      QStringLiteral("^(?:.*[/\\\\])?odin(?:\\.exe)?\\s+version\\s+"
                     "(?:dev-\\d{4}-\\d{2}(?:[:.\\-+][A-Za-z0-9_.\\-]+)?|"
                     "\\d+\\.\\d+(?:\\.\\d+)?(?:[:.\\-+][A-Za-z0-9_.\\-]+)?)(?:\\s|$)"),
      QRegularExpression::CaseInsensitiveOption);
  return kOdinVerRe.match(output.trimmed()).hasMatch();
}

PolyglotToolAvailability PolyglotBuildRunner::detectTools(const QString& customOdinPath,
                                                          const QString& customZigPath,
                                                          bool allowCustomToolPaths) {
  PolyglotToolAvailability t;
  t.cargoPath = QStandardPaths::findExecutable(QStringLiteral("cargo"));
  t.hasCargo = !t.cargoPath.isEmpty();
  if (t.hasCargo) {
    bool ok = false;
    const QString ver = probeToolFirstLine(t.cargoPath, {QStringLiteral("--version")}, &ok);
    if (ok) t.cargoVersion = ver;
  }

  t.rustcPath = QStandardPaths::findExecutable(QStringLiteral("rustc"));
  t.hasRustc = !t.rustcPath.isEmpty();
  if (t.hasRustc) {
    bool ok = false;
    const QString ver = probeToolFirstLine(t.rustcPath, {QStringLiteral("--version")}, &ok);
    if (ok) t.rustcVersion = ver;
  }

  t.rustupPath = resolveRustupExecutable();
  t.hasRustup = !t.rustupPath.isEmpty();
  t.systemCargoShadowsRustup = detectCargoShadowsRustup(t.cargoPath, t.rustupPath, &t.cargoShadowWarning);

  t.rustGdbPath = QStandardPaths::findExecutable(QStringLiteral("rust-gdb"));
  t.hasRustGdb = !t.rustGdbPath.isEmpty();
  t.rustLldbPath = QStandardPaths::findExecutable(QStringLiteral("rust-lldb"));
  t.hasRustLldb = !t.rustLldbPath.isEmpty();

  const QString customOdinTrim = customOdinPath.trimmed();
  if (!customOdinTrim.isEmpty() && !allowCustomToolPaths) {
    t.odinPath = customOdinTrim;
    t.hasOdin = false;
    t.customOdinPathDeferred = true;
  } else {
    t.odinPath = resolveExecutable(customOdinTrim, QStringLiteral("odin"));
    if (!t.odinPath.isEmpty() && QFileInfo(t.odinPath).isExecutable()) {
      bool exitOk = false;
      const QString ver = probeToolFirstLine(t.odinPath, {QStringLiteral("version")}, &exitOk);
      if (exitOk && isValidOdinVersionOutput(ver)) {
        t.hasOdin = true;
        t.odinVersion = ver;
      } else {
        t.hasOdin = false;
        t.odinRejected = true;
        t.odinRejectionReason =
            QStringLiteral("Executable '%1' does not identify as the Odin programming language compiler "
                           "(expected 'odin version ...').")
                .arg(t.odinPath);
      }
    }
  }

  const QString customZigTrim = customZigPath.trimmed();
  if (!customZigTrim.isEmpty() && !allowCustomToolPaths) {
    t.zigPath = customZigTrim;
    t.hasZig = false;
    t.customZigPathDeferred = true;
  } else {
    t.zigPath = resolveExecutable(customZigTrim, QStringLiteral("zig"));
    if (!t.zigPath.isEmpty() && QFileInfo(t.zigPath).isExecutable()) {
      bool exitOk = false;
      const QString ver = probeToolFirstLine(t.zigPath, {QStringLiteral("version")}, &exitOk);
      if (exitOk && !ver.isEmpty()) {
        t.hasZig = true;
        t.zigVersion = ver;
      }
    }
  }
  return t;
}

RustupProbeResult PolyglotBuildRunner::queryRustupToolchains(const QString& workspaceRoot, int timeoutMs) {
  RustupProbeResult res;
  if (!checkWorkspaceTrust(workspaceRoot, &res.errorMessage)) return res;

  res.cargoPath = QStandardPaths::findExecutable(QStringLiteral("cargo"));
  res.rustupPath = resolveRustupExecutable();
  res.hasRustup = !res.rustupPath.isEmpty();
  res.systemCargoShadowsRustup = detectCargoShadowsRustup(res.cargoPath, res.rustupPath, &res.warningMessage);
  if (!res.hasRustup) {
    res.errorMessage = QStringLiteral("rustup is not installed on PATH.");
    return res;
  }

  process::ProcessRequest req;
  req.program = res.rustupPath;
  req.args = {QStringLiteral("toolchain"), QStringLiteral("list")};
  req.workingDir = workspaceRoot;
  req.workspaceRoot = workspaceRoot;
  req.trustPolicy = process::ProcessTrustPolicy::WorkspaceTrustedRequired;
  req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
  req.timeoutMs = timeoutMs;
  const process::ProcessResult procRes = process::TrustedProcessRunner::sharedDefault().runBoundedSync(req);
  if (!procRes.started || procRes.timedOut) {
    res.errorMessage = QStringLiteral("rustup toolchain list timed out or failed to start.");
    return res;
  }
  if (!procRes.succeeded()) {
    res.errorMessage = QString::fromUtf8(procRes.stderrBytes).trimmed();
    if (res.errorMessage.isEmpty()) res.errorMessage = QStringLiteral("rustup toolchain list failed.");
    return res;
  }
  res.toolchains = PolyglotBuildDetector::parseRustupToolchainList(QString::fromUtf8(procRes.stdoutBytes));
  res.ok = true;
  return res;
}

CargoMetadataResult PolyglotBuildRunner::queryCargoMetadata(const QString& workspaceRoot,
                                                            const QString& projectRoot,
                                                            const QString& rustToolchain,
                                                            int timeoutMs) {
  CargoMetadataResult res;
  if (!checkWorkspaceTrust(workspaceRoot, &res.errorMessage)) return res;

  QString cargoExe = QStandardPaths::findExecutable(QStringLiteral("cargo"));
  const QString rustupExe = resolveRustupExecutable();
  const bool shadows = detectCargoShadowsRustup(cargoExe, rustupExe, nullptr);
  if (cargoExe.isEmpty() && !rustupExe.isEmpty()) {
    const QString homeCargo = QDir(QFileInfo(rustupExe).absolutePath()).filePath(QStringLiteral("cargo"));
    if (QFileInfo(homeCargo).isExecutable()) cargoExe = homeCargo;
  }
  if (cargoExe.isEmpty()) {
    res.errorMessage = QStringLiteral("cargo executable not found on PATH.");
    return res;
  }

  QStringList args;
  QMap<QString, QString> extraEnv;
  const QString tc = rustToolchain.trimmed();
  if (!tc.isEmpty()) {
    if (shadows) {
      const QString proxyCargo = QDir(QFileInfo(rustupExe).absolutePath()).filePath(QStringLiteral("cargo"));
      if (QFileInfo(proxyCargo).isExecutable()) {
        cargoExe = proxyCargo;
        args << (QLatin1Char('+') + tc);
      } else {
        extraEnv.insert(QStringLiteral("RUSTUP_TOOLCHAIN"), tc);
      }
    } else {
      args << (QLatin1Char('+') + tc);
    }
  }
  args << QStringLiteral("metadata") << QStringLiteral("--format-version") << QStringLiteral("1")
       << QStringLiteral("--no-deps");

  process::ProcessRequest req;
  req.program = cargoExe;
  req.args = args;
  req.workingDir = projectRoot.trimmed().isEmpty() ? workspaceRoot : projectRoot;
  req.workspaceRoot = workspaceRoot;
  req.extraEnv = extraEnv;
  req.trustPolicy = process::ProcessTrustPolicy::WorkspaceTrustedRequired;
  req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
  req.timeoutMs = timeoutMs;
  req.maxStdoutBytes = kMaxDiscoveryBytes;
  const process::ProcessResult procRes = process::TrustedProcessRunner::sharedDefault().runBoundedSync(req);
  if (!procRes.started) {
    res.errorMessage = QStringLiteral("Failed to launch cargo metadata.");
    return res;
  }
  if (procRes.truncated) {
    res.errorMessage = QStringLiteral("cargo metadata output exceeded size limit.");
    return res;
  }
  if (procRes.timedOut) {
    res.errorMessage = QStringLiteral("cargo metadata timed out.");
    return res;
  }
  if (!procRes.succeeded()) {
    res.errorMessage = QString::fromUtf8(procRes.stderrBytes).trimmed();
    if (res.errorMessage.isEmpty()) res.errorMessage = QStringLiteral("cargo metadata exited with an error.");
    return res;
  }
  return PolyglotBuildDetector::parseCargoMetadataJson(QString::fromUtf8(procRes.stdoutBytes));
}

ZigStepsResult PolyglotBuildRunner::queryZigBuildSteps(const QString& workspaceRoot,
                                                       const QString& projectRoot,
                                                       const QString& customZigPath,
                                                       int timeoutMs) {
  ZigStepsResult res;
  if (!checkWorkspaceTrust(workspaceRoot, &res.errorMessage)) return res;

  const QString workDir = projectRoot.trimmed().isEmpty() ? workspaceRoot : projectRoot;
  if (!QFileInfo::exists(QDir(workDir).filePath(QStringLiteral("build.zig")))) {
    res.errorMessage = QStringLiteral("No build.zig found in %1.").arg(workDir);
    return res;
  }
  const QString zigExe = resolveExecutable(customZigPath, QStringLiteral("zig"));
  if (zigExe.isEmpty() || !QFileInfo(zigExe).isExecutable()) {
    res.errorMessage = QStringLiteral("zig executable not found.");
    return res;
  }

  process::ProcessRequest req;
  req.program = zigExe;
  req.args = {QStringLiteral("build"), QStringLiteral("--list-steps")};
  req.workingDir = workDir;
  req.workspaceRoot = workspaceRoot;
  req.trustPolicy = process::ProcessTrustPolicy::WorkspaceTrustedRequired;
  req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
  req.timeoutMs = timeoutMs;
  req.maxStdoutBytes = kMaxDiscoveryBytes;
  const process::ProcessResult procRes = process::TrustedProcessRunner::sharedDefault().runBoundedSync(req);
  if (!procRes.started || procRes.timedOut) {
    res.errorMessage = QStringLiteral("zig build --list-steps timed out or failed to start.");
    return res;
  }
  if (!procRes.succeeded()) {
    res.errorMessage = QString::fromUtf8(procRes.stderrBytes).trimmed();
    if (res.errorMessage.isEmpty()) res.errorMessage = QStringLiteral("zig build --list-steps failed.");
    return res;
  }
  res.steps = PolyglotBuildDetector::parseZigListSteps(QString::fromUtf8(procRes.stdoutBytes));
  res.ok = true;
  return res;
}

BuildCommandSpec PolyglotBuildRunner::buildCargoCommand(const QString& workspaceRoot,
                                                        const PolyglotBuildDetection& detection,
                                                        const PolyglotWorkspaceSettings& settings,
                                                        PolyglotBuildAction action,
                                                        QString* errorOut) {
  BuildCommandSpec spec;
  if (!checkWorkspaceTrust(workspaceRoot, errorOut)) return spec;

  const QString workDir = !detection.projectRoot.isEmpty() ? detection.projectRoot : workspaceRoot;
  QString cargoExe = QStandardPaths::findExecutable(QStringLiteral("cargo"));
  if (cargoExe.isEmpty()) cargoExe = QStringLiteral("cargo");

  const QString rustupExe = resolveRustupExecutable();
  if (cargoExe == QLatin1String("cargo") && !rustupExe.isEmpty()) {
    const QString homeCargo = QDir(QFileInfo(rustupExe).absolutePath()).filePath(QStringLiteral("cargo"));
    if (QFileInfo(homeCargo).isExecutable()) cargoExe = homeCargo;
  }
  const bool shadows = detectCargoShadowsRustup(cargoExe, rustupExe, nullptr);
  const QString tc = settings.rustToolchain.trimmed();

  spec.buildSystem = BuildToolKind::Cargo;
  spec.program = cargoExe;
  spec.workingDirectory = workDir;
  spec.resolvedBuildDir = QDir(workDir).filePath(QStringLiteral("target"));

  if (!tc.isEmpty()) {
    if (shadows) {
      // Avoid `no such command: +...` if system cargo precedes rustup proxy; if ~/.cargo/bin/cargo exists, prefer it.
      const QString proxyCargo = QDir(QFileInfo(rustupExe).absolutePath()).filePath(QStringLiteral("cargo"));
      if (QFileInfo(proxyCargo).isExecutable()) {
        spec.program = proxyCargo;
        spec.arguments << (QLatin1Char('+') + tc);
      } else {
        spec.environmentOverrides.insert(QStringLiteral("RUSTUP_TOOLCHAIN"), tc);
      }
    } else {
      spec.arguments << (QLatin1Char('+') + tc);
    }
  }

  switch (action) {
    case PolyglotBuildAction::Clean:
      spec.arguments << QStringLiteral("clean");
      if (!settings.cargoPackage.trimmed().isEmpty()) {
        spec.arguments << QStringLiteral("--package") << settings.cargoPackage.trimmed();
      }
      spec.shellCommand = formatShellCommand(spec.program, spec.arguments);
      return spec;
    case PolyglotBuildAction::Check:
      spec.arguments << QStringLiteral("check");
      break;
    case PolyglotBuildAction::TestNoRun:
      spec.arguments << QStringLiteral("test") << QStringLiteral("--no-run");
      break;
    case PolyglotBuildAction::Test:
      spec.arguments << QStringLiteral("test");
      break;
    case PolyglotBuildAction::Build:
    default:
      spec.arguments << QStringLiteral("build");
      break;
  }

  spec.arguments << QStringLiteral("--message-format=json-render-diagnostics");

  if (!settings.cargoPackage.trimmed().isEmpty()) {
    spec.arguments << QStringLiteral("--package") << settings.cargoPackage.trimmed();
  }
  if (!settings.cargoBin.trimmed().isEmpty() && action != PolyglotBuildAction::Test) {
    spec.arguments << QStringLiteral("--bin") << settings.cargoBin.trimmed();
  }
  const QString prof = settings.cargoProfile.trimmed();
  if (prof == QLatin1String("release")) {
    spec.arguments << QStringLiteral("--release");
  } else if (!prof.isEmpty() && prof != QLatin1String("dev") && prof != QLatin1String("debug")) {
    spec.arguments << QStringLiteral("--profile") << prof;
  }
  if (settings.cargoNoDefaultFeatures) {
    spec.arguments << QStringLiteral("--no-default-features");
  }
  if (!settings.cargoFeatures.trimmed().isEmpty()) {
    spec.arguments << QStringLiteral("--features") << settings.cargoFeatures.trimmed();
  }
  if (!settings.cargoTargetTriple.trimmed().isEmpty()) {
    spec.arguments << QStringLiteral("--target") << settings.cargoTargetTriple.trimmed();
  }
  for (const QString& extra : MakeAutotoolsDetector::splitCommandArgs(settings.cargoExtraArgs)) {
    spec.arguments << extra;
  }

  spec.shellCommand = formatShellCommand(spec.program, spec.arguments);
  return spec;
}

BuildCommandSpec PolyglotBuildRunner::buildRustcStandaloneCommand(const QString& workspaceRoot,
                                                                  const QString& sourceFile,
                                                                  const PolyglotWorkspaceSettings& settings,
                                                                  QString* outBinaryPath,
                                                                  QString* errorOut) {
  BuildCommandSpec spec;
  if (!checkWorkspaceTrust(workspaceRoot, errorOut)) return spec;

  const QFileInfo srcFi(sourceFile.trimmed());
  if (!srcFi.exists() || !srcFi.isFile()) {
    if (errorOut) *errorOut = QStringLiteral("Standalone Rust source file not found: %1").arg(sourceFile);
    return spec;
  }
  QString rustcExe = QStandardPaths::findExecutable(QStringLiteral("rustc"));
  if (rustcExe.isEmpty()) rustcExe = QStringLiteral("rustc");

  const QString outBin = defaultRustcStandaloneOutputPath(srcFi, settings, true);
  if (outBinaryPath) *outBinaryPath = outBin;

  spec.buildSystem = BuildToolKind::Cargo;
  spec.program = rustcExe;
  spec.workingDirectory = srcFi.absolutePath();
  spec.resolvedBuildDir = QFileInfo(outBin).absolutePath();
  if (!settings.rustToolchain.trimmed().isEmpty()) {
    spec.environmentOverrides.insert(QStringLiteral("RUSTUP_TOOLCHAIN"), settings.rustToolchain.trimmed());
  }
  spec.arguments << QStringLiteral("-g");
  if (settings.cargoProfile.trimmed() == QLatin1String("release")) {
    spec.arguments << QStringLiteral("-O");
  }
  if (!settings.cargoTargetTriple.trimmed().isEmpty()) {
    spec.arguments << QStringLiteral("--target") << settings.cargoTargetTriple.trimmed();
  }
  for (const QString& extra : MakeAutotoolsDetector::splitCommandArgs(settings.cargoExtraArgs)) {
    spec.arguments << extra;
  }
  spec.arguments << srcFi.absoluteFilePath() << QStringLiteral("-o") << outBin;
  spec.shellCommand = formatShellCommand(spec.program, spec.arguments);
  return spec;
}

BuildCommandSpec PolyglotBuildRunner::buildRustcStandaloneCleanCommand(const QString& workspaceRoot,
                                                                       const QString& sourceFile,
                                                                       const PolyglotWorkspaceSettings& settings,
                                                                       QString* outBinaryPath,
                                                                       QString* errorOut) {
  BuildCommandSpec spec;
  if (!checkWorkspaceTrust(workspaceRoot, errorOut)) return spec;

  const QFileInfo srcFi(sourceFile.trimmed());
  if (!srcFi.exists() || !srcFi.isFile()) {
    if (errorOut) *errorOut = QStringLiteral("Standalone Rust source file not found: %1").arg(sourceFile);
    return spec;
  }
  const QString outBin = defaultRustcStandaloneOutputPath(srcFi, settings, false);
  if (outBinaryPath) *outBinaryPath = outBin;
  return makeSafeCleanFileSpec(BuildToolKind::Cargo, workspaceRoot, srcFi.absolutePath(), outBin, errorOut);
}

BuildCommandSpec PolyglotBuildRunner::buildOdinCommand(const QString& workspaceRoot,
                                                       const PolyglotBuildDetection& detection,
                                                       const PolyglotWorkspaceSettings& settings,
                                                       PolyglotBuildAction action,
                                                       QString* outBinaryPath,
                                                       QString* errorOut) {
  BuildCommandSpec spec;
  if (!checkWorkspaceTrust(workspaceRoot, errorOut)) return spec;

  const QString workDir = !detection.projectRoot.isEmpty() ? detection.projectRoot : workspaceRoot;
  const QString outBin = defaultOdinOutputPath(detection, settings);
  if (outBinaryPath) *outBinaryPath = outBin;

  if (action == PolyglotBuildAction::Clean) {
    return makeSafeCleanFileSpec(BuildToolKind::Odin, workspaceRoot, workDir, outBin, errorOut);
  }

  QString odinExe = resolveExecutable(settings.odinPath, QStringLiteral("odin"));
  if (odinExe.isEmpty()) {
    odinExe = QStringLiteral("odin");
  } else if (QFileInfo(odinExe).exists() && QFileInfo(odinExe).isExecutable()) {
    bool exitOk = false;
    const QString ver = probeToolFirstLine(odinExe, {QStringLiteral("version")}, &exitOk);
    if (!exitOk || !isValidOdinVersionOutput(ver)) {
      if (errorOut) {
        *errorOut = QStringLiteral("Refused '%1': executable does not identify as the Odin compiler "
                                   "(expected 'odin version ...').")
                        .arg(odinExe);
      }
      return spec;
    }
  }

  spec.buildSystem = BuildToolKind::Odin;
  spec.program = odinExe;
  spec.workingDirectory = workDir;
  spec.resolvedBuildDir = workDir;

  QString subcmd = QStringLiteral("build");
  if (action == PolyglotBuildAction::Check) subcmd = QStringLiteral("check");
  else if (action == PolyglotBuildAction::Test || action == PolyglotBuildAction::TestNoRun) {
    subcmd = (action == PolyglotBuildAction::TestNoRun) ? QStringLiteral("build") : QStringLiteral("test");
  }
  spec.arguments << subcmd;

  const bool singleFile = isStandaloneOdinDetection(detection, settings);
  if (singleFile) {
    const QString file = !settings.odinSingleFile.trimmed().isEmpty() ? settings.odinSingleFile.trimmed()
                                                                      : detection.singleSourceFile;
    spec.arguments << (file.isEmpty() ? QStringLiteral(".") : file);
    if (!file.isEmpty()) spec.arguments << QStringLiteral("-file");
  } else {
    spec.arguments << QStringLiteral(".");
  }

  // Optimization & Debug preset (`-debug -o:none` for GDB debug builds).
  if (settings.odinDebugPreset) {
    spec.arguments << QStringLiteral("-debug");
    const QString opt = settings.odinOptMode.trimmed().isEmpty() ? QStringLiteral("none")
                                                                 : settings.odinOptMode.trimmed();
    spec.arguments << QStringLiteral("-o:%1").arg(opt);
  } else if (!settings.odinOptMode.trimmed().isEmpty()) {
    spec.arguments << QStringLiteral("-o:%1").arg(settings.odinOptMode.trimmed());
  }

  if (action == PolyglotBuildAction::Build || action == PolyglotBuildAction::TestNoRun) {
    const QString mode = (action == PolyglotBuildAction::TestNoRun)
                             ? QStringLiteral("test")
                             : (settings.odinBuildMode.trimmed().isEmpty() ? QStringLiteral("exe")
                                                                           : settings.odinBuildMode.trimmed());
    spec.arguments << QStringLiteral("-build-mode:%1").arg(mode);
    spec.arguments << QStringLiteral("-out:%1").arg(outBin);
  } else if (action == PolyglotBuildAction::Test) {
    spec.arguments << QStringLiteral("-out:%1").arg(outBin);
    if (settings.odinKeepTestExecutable) {
      spec.arguments << QStringLiteral("-keep-executable");
    }
  }

  // Collections seeded from ols.json plus optional user overrides.
  QMap<QString, QString> collections;
  for (const auto& c : detection.odin.collections) {
    if (!c.name.isEmpty() && !c.path.isEmpty()) collections.insert(c.name, c.path);
  }
  for (const QString& tok : MakeAutotoolsDetector::splitCommandArgs(settings.odinExtraCollections)) {
    const int eq = tok.indexOf(QLatin1Char('='));
    if (eq > 0 && eq + 1 < tok.size()) {
      collections.insert(tok.left(eq).trimmed(), tok.mid(eq + 1).trimmed());
    }
  }
  for (auto it = collections.constBegin(); it != collections.constEnd(); ++it) {
    spec.arguments << QStringLiteral("-collection:%1=%2").arg(it.key(), it.value());
  }

  if (settings.odinVet) spec.arguments << QStringLiteral("-vet");
  if (settings.odinStrictStyle) spec.arguments << QStringLiteral("-strict-style");
  if (settings.odinJsonErrors) spec.arguments << QStringLiteral("-json-errors");

  for (const QString& extra : MakeAutotoolsDetector::splitCommandArgs(settings.odinExtraArgs)) {
    spec.arguments << extra;
  }

  spec.shellCommand = formatShellCommand(spec.program, spec.arguments);
  return spec;
}

BuildCommandSpec PolyglotBuildRunner::buildZigCommand(const QString& workspaceRoot,
                                                      const PolyglotBuildDetection& detection,
                                                      const PolyglotWorkspaceSettings& settings,
                                                      PolyglotBuildAction action,
                                                      QString* outBinaryPath,
                                                      QString* errorOut) {
  BuildCommandSpec spec;
  if (!checkWorkspaceTrust(workspaceRoot, errorOut)) return spec;

  const QString workDir = !detection.projectRoot.isEmpty() ? detection.projectRoot : workspaceRoot;
  QString zigExe = resolveExecutable(settings.zigPath, QStringLiteral("zig"));
  if (zigExe.isEmpty()) zigExe = QStringLiteral("zig");

  const QString opt = settings.zigOptimize.trimmed().isEmpty() ? QStringLiteral("Debug")
                                                               : settings.zigOptimize.trimmed();

  const bool hasBuildZig = (detection.kind == PolyglotBuildKind::ZigBuild) &&
                           QFileInfo::exists(QDir(workDir).filePath(QStringLiteral("build.zig")));
  if (hasBuildZig) {
    spec.buildSystem = BuildToolKind::Zig;
    spec.program = zigExe;
    spec.workingDirectory = workDir;
    spec.resolvedBuildDir = QDir(workDir).filePath(QStringLiteral("zig-out"));
    if (action == PolyglotBuildAction::Clean) {
      spec.arguments << QStringLiteral("build") << QStringLiteral("uninstall");
      spec.shellCommand = formatShellCommand(spec.program, spec.arguments);
      return spec;
    }
    spec.arguments << QStringLiteral("build");
    if (action == PolyglotBuildAction::Test) {
      spec.arguments << QStringLiteral("test");
    } else if (!settings.zigStep.trimmed().isEmpty() && settings.zigStep.trimmed() != QLatin1String("install")) {
      spec.arguments << settings.zigStep.trimmed();
    }
    spec.arguments << QStringLiteral("-Doptimize=%1").arg(opt);
    if (!settings.zigTargetTriple.trimmed().isEmpty()) {
      spec.arguments << QStringLiteral("-Dtarget=%1").arg(settings.zigTargetTriple.trimmed());
    }
    for (const QString& extra : MakeAutotoolsDetector::splitCommandArgs(settings.zigExtraArgs)) {
      spec.arguments << extra;
    }
    spec.shellCommand = formatShellCommand(spec.program, spec.arguments);
    return spec;
  }

  // Standalone single-file fallback (`zig build-exe <file> -O <opt>`).
  const QFileInfo srcFi(detection.singleSourceFile.trimmed());
  if (!srcFi.exists() || !srcFi.isFile()) {
    if (errorOut) *errorOut = QStringLiteral("No build.zig or standalone .zig file found in %1.").arg(workDir);
    return {};
  }
  QString outBin;
  if (!settings.outputBinaryOverride.trimmed().isEmpty()) {
    outBin = QDir::isAbsolutePath(settings.outputBinaryOverride.trimmed())
                 ? settings.outputBinaryOverride.trimmed()
                 : QDir(srcFi.absolutePath()).filePath(settings.outputBinaryOverride.trimmed());
  } else {
    outBin = QDir(srcFi.absolutePath()).filePath(srcFi.completeBaseName());
  }
  if (outBinaryPath) *outBinaryPath = QDir::cleanPath(outBin);

  if (action == PolyglotBuildAction::Clean) {
    return makeSafeCleanFileSpec(BuildToolKind::Zig, workspaceRoot, srcFi.absolutePath(), outBin, errorOut);
  }

  spec.buildSystem = BuildToolKind::Zig;
  spec.program = zigExe;
  spec.workingDirectory = workDir;
  spec.resolvedBuildDir = QFileInfo(outBin).absolutePath();
  spec.arguments << ((action == PolyglotBuildAction::Test) ? QStringLiteral("test") : QStringLiteral("build-exe"))
                 << srcFi.absoluteFilePath() << QStringLiteral("-O") << opt;
  if (!settings.zigTargetTriple.trimmed().isEmpty()) {
    spec.arguments << QStringLiteral("-target") << settings.zigTargetTriple.trimmed();
  }
  if (action != PolyglotBuildAction::Test) {
    spec.arguments << QStringLiteral("-femit-bin=%1").arg(outBin);
  }
  for (const QString& extra : MakeAutotoolsDetector::splitCommandArgs(settings.zigExtraArgs)) {
    spec.arguments << extra;
  }
  spec.shellCommand = formatShellCommand(spec.program, spec.arguments);
  return spec;
}

QString PolyglotBuildRunner::resolveRustDebuggerPath(const PolyglotWorkspaceSettings& settings, bool preferLldb) {
  if (preferLldb) {
    if (!settings.rustLldbPath.trimmed().isEmpty()) return settings.rustLldbPath.trimmed();
    return QStandardPaths::findExecutable(QStringLiteral("rust-lldb"));
  }
  if (!settings.rustGdbPath.trimmed().isEmpty()) return settings.rustGdbPath.trimmed();
  return QStandardPaths::findExecutable(QStringLiteral("rust-gdb"));
}

QString PolyglotBuildRunner::resolveTrustedRustDebuggerPath(const QString& workspaceRoot,
                                                            bool preferLldb,
                                                            const QString& targetBinary) {
  QString root = workspaceRoot.trimmed();
  auto hasCargoToml = [](const QString& dirPath) -> bool {
    return !dirPath.isEmpty() && QFileInfo::exists(QDir(dirPath).filePath(QStringLiteral("Cargo.toml")));
  };
  bool isRustProject = hasCargoToml(root);
  if (!isRustProject && !targetBinary.trimmed().isEmpty()) {
    QDir probe(QFileInfo(targetBinary.trimmed()).absolutePath());
    for (int depth = 0; depth < 6; ++depth) {
      if (hasCargoToml(probe.absolutePath())) {
        if (root.isEmpty()) root = probe.absolutePath();
        isRustProject = true;
        break;
      }
      if (!probe.cdUp()) break;
    }
  }
  if (!isRustProject || root.isEmpty()) return {};
  if (!ConfigManager::instance().isWorkspaceTrusted(root)) return {};

  const PolyglotWorkspaceSettings settings = PolyglotBuildDetector::loadWorkspaceSettings(root);
  QString candidate;
  if (preferLldb) {
    // Only honor an explicit user-configured rust_lldb_path for DAP; never auto-substitute CLI rust-lldb.
    if (settings.rustLldbPath.trimmed().isEmpty()) return {};
    candidate = resolveRustDebuggerPath(settings, true);
  } else {
    candidate = resolveRustDebuggerPath(settings, false);
  }
  candidate = candidate.trimmed();
  if (candidate.isEmpty()) return {};
  if (candidate.contains(QLatin1Char('/'))) {
    const QFileInfo fi(candidate);
    return (fi.exists() && fi.isFile() && fi.isExecutable()) ? fi.absoluteFilePath() : QString();
  }
  return QStandardPaths::findExecutable(candidate);
}

}  // namespace gridlock::core
