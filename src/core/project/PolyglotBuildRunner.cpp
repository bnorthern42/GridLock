/**
 * @file PolyglotBuildRunner.cpp
 * @brief Trust-gated tool probing, metadata/step discovery, and shell-free command synthesis
 *        for Cargo/Rust, Odin, and Zig workspaces.
 */

#include "PolyglotBuildRunner.hpp"

#include "MakeAutotoolsDetector.hpp"
#include "MakeAutotoolsRunner.hpp"
#include "PolyglotBuildDetector.hpp"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

namespace gridlock::core {

namespace {

constexpr qint64 kMaxDiscoveryBytes = 8 * 1024 * 1024;

QString quoteShellArg(const QString& arg) {
  QString escaped = arg;
  escaped.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
  return QLatin1Char('\'') + escaped + QLatin1Char('\'');
}

QString formatShellCommand(const QString& program, const QStringList& args) {
  QStringList parts;
  parts.reserve(args.size() + 1);
  parts.append(program.contains(QLatin1Char(' ')) ? quoteShellArg(program) : program);
  for (const QString& a : args) {
    const bool needsQuote = a.isEmpty() || a.contains(QLatin1Char(' ')) || a.contains(QLatin1Char('\'')) ||
                            a.contains(QLatin1Char('"')) || a.contains(QLatin1Char('$')) ||
                            a.contains(QLatin1Char(';')) || a.contains(QLatin1Char('&')) ||
                            a.contains(QLatin1Char('|')) || a.contains(QLatin1Char('(')) ||
                            a.contains(QLatin1Char(')'));
    parts.append(needsQuote ? quoteShellArg(a) : a);
  }
  return parts.join(QLatin1Char(' '));
}

QString probeFirstLine(const QString& exe, const QStringList& args, int timeoutMs = 3000) {
  if (exe.trimmed().isEmpty()) return {};
  QProcess p;
  p.setProcessChannelMode(QProcess::MergedChannels);
  p.start(exe, args);
  if (!p.waitForStarted(timeoutMs) || !p.waitForFinished(timeoutMs)) {
    p.kill();
    p.waitForFinished(500);
    return {};
  }
  const QString out = QString::fromUtf8(p.readAllStandardOutput()).trimmed();
  const int nl = out.indexOf(QLatin1Char('\n'));
  return (nl >= 0 ? out.left(nl) : out).trimmed();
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

QString defaultOdinOutputPath(const PolyglotBuildDetection& detection,
                              const PolyglotWorkspaceSettings& settings) {
  if (!settings.outputBinaryOverride.trimmed().isEmpty()) {
    const QString ov = settings.outputBinaryOverride.trimmed();
    return QDir::isAbsolutePath(ov) ? QDir::cleanPath(ov)
                                    : QDir::cleanPath(QDir(detection.projectRoot).filePath(ov));
  }
  const bool singleFile = settings.odinSingleFileMode ||
                          (!detection.singleSourceFile.isEmpty() && !QFileInfo(detection.manifestPath).isFile());
  if (singleFile) {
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

PolyglotToolAvailability PolyglotBuildRunner::detectTools(const QString& customOdinPath,
                                                          const QString& customZigPath) {
  PolyglotToolAvailability t;
  t.cargoPath = QStandardPaths::findExecutable(QStringLiteral("cargo"));
  t.hasCargo = !t.cargoPath.isEmpty();
  if (t.hasCargo) t.cargoVersion = probeFirstLine(t.cargoPath, {QStringLiteral("--version")});

  t.rustcPath = QStandardPaths::findExecutable(QStringLiteral("rustc"));
  t.hasRustc = !t.rustcPath.isEmpty();
  if (t.hasRustc) t.rustcVersion = probeFirstLine(t.rustcPath, {QStringLiteral("--version")});

  t.rustupPath = QStandardPaths::findExecutable(QStringLiteral("rustup"));
  if (t.rustupPath.isEmpty()) {
    const QString homeRustup = QDir::home().filePath(QStringLiteral(".cargo/bin/rustup"));
    if (QFileInfo(homeRustup).isExecutable()) t.rustupPath = homeRustup;
  }
  t.hasRustup = !t.rustupPath.isEmpty();
  t.systemCargoShadowsRustup = detectCargoShadowsRustup(t.cargoPath, t.rustupPath, &t.cargoShadowWarning);

  t.rustGdbPath = QStandardPaths::findExecutable(QStringLiteral("rust-gdb"));
  t.hasRustGdb = !t.rustGdbPath.isEmpty();
  t.rustLldbPath = QStandardPaths::findExecutable(QStringLiteral("rust-lldb"));
  t.hasRustLldb = !t.rustLldbPath.isEmpty();

  t.odinPath = resolveExecutable(customOdinPath, QStringLiteral("odin"));
  t.hasOdin = !t.odinPath.isEmpty() && QFileInfo(t.odinPath).isExecutable();
  if (t.hasOdin) t.odinVersion = probeFirstLine(t.odinPath, {QStringLiteral("version")});

  t.zigPath = resolveExecutable(customZigPath, QStringLiteral("zig"));
  t.hasZig = !t.zigPath.isEmpty() && QFileInfo(t.zigPath).isExecutable();
  if (t.hasZig) t.zigVersion = probeFirstLine(t.zigPath, {QStringLiteral("version")});
  return t;
}

RustupProbeResult PolyglotBuildRunner::queryRustupToolchains(const QString& workspaceRoot, int timeoutMs) {
  RustupProbeResult res;
  if (!checkWorkspaceTrust(workspaceRoot, &res.errorMessage)) return res;

  res.cargoPath = QStandardPaths::findExecutable(QStringLiteral("cargo"));
  res.rustupPath = QStandardPaths::findExecutable(QStringLiteral("rustup"));
  if (res.rustupPath.isEmpty()) {
    const QString homeRustup = QDir::home().filePath(QStringLiteral(".cargo/bin/rustup"));
    if (QFileInfo(homeRustup).isExecutable()) res.rustupPath = homeRustup;
  }
  res.hasRustup = !res.rustupPath.isEmpty();
  res.systemCargoShadowsRustup = detectCargoShadowsRustup(res.cargoPath, res.rustupPath, &res.warningMessage);
  if (!res.hasRustup) {
    res.errorMessage = QStringLiteral("rustup is not installed on PATH.");
    return res;
  }

  QProcess proc;
  proc.setWorkingDirectory(workspaceRoot);
  proc.setProcessChannelMode(QProcess::SeparateChannels);
  proc.start(res.rustupPath, {QStringLiteral("toolchain"), QStringLiteral("list")});
  if (!proc.waitForStarted(3000) || !proc.waitForFinished(timeoutMs)) {
    proc.kill();
    proc.waitForFinished(500);
    res.errorMessage = QStringLiteral("rustup toolchain list timed out or failed to start.");
    return res;
  }
  if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
    res.errorMessage = QString::fromUtf8(proc.readAllStandardError()).trimmed();
    if (res.errorMessage.isEmpty()) res.errorMessage = QStringLiteral("rustup toolchain list failed.");
    return res;
  }
  res.toolchains = PolyglotBuildDetector::parseRustupToolchainList(QString::fromUtf8(proc.readAllStandardOutput()));
  res.ok = true;
  return res;
}

CargoMetadataResult PolyglotBuildRunner::queryCargoMetadata(const QString& workspaceRoot,
                                                            const QString& projectRoot,
                                                            const QString& rustToolchain,
                                                            int timeoutMs) {
  CargoMetadataResult res;
  if (!checkWorkspaceTrust(workspaceRoot, &res.errorMessage)) return res;

  const QString cargoExe = QStandardPaths::findExecutable(QStringLiteral("cargo"));
  if (cargoExe.isEmpty()) {
    res.errorMessage = QStringLiteral("cargo executable not found on PATH.");
    return res;
  }

  QStringList args;
  const QString tc = rustToolchain.trimmed();
  if (!tc.isEmpty()) args << (QLatin1Char('+') + tc);
  args << QStringLiteral("metadata") << QStringLiteral("--format-version") << QStringLiteral("1")
       << QStringLiteral("--no-deps");

  QProcess proc;
  proc.setWorkingDirectory(projectRoot.trimmed().isEmpty() ? workspaceRoot : projectRoot);
  proc.setProcessChannelMode(QProcess::SeparateChannels);
  proc.start(cargoExe, args);
  if (!proc.waitForStarted(3000)) {
    res.errorMessage = QStringLiteral("Failed to launch cargo metadata.");
    return res;
  }
  QByteArray stdoutBuf;
  QByteArray stderrBuf;
  while (proc.state() != QProcess::NotRunning) {
    (void)proc.waitForReadyRead(250);
    stdoutBuf.append(proc.readAllStandardOutput());
    stderrBuf.append(proc.readAllStandardError());
    if (stdoutBuf.size() > kMaxDiscoveryBytes) {
      proc.kill();
      proc.waitForFinished(500);
      res.errorMessage = QStringLiteral("cargo metadata output exceeded size limit.");
      return res;
    }
    if (proc.waitForFinished(50)) break;
    timeoutMs -= 300;
    if (timeoutMs <= 0) {
      proc.kill();
      proc.waitForFinished(500);
      res.errorMessage = QStringLiteral("cargo metadata timed out.");
      return res;
    }
  }
  stdoutBuf.append(proc.readAllStandardOutput());
  stderrBuf.append(proc.readAllStandardError());
  if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
    res.errorMessage = QString::fromUtf8(stderrBuf).trimmed();
    if (res.errorMessage.isEmpty()) res.errorMessage = QStringLiteral("cargo metadata exited with an error.");
    return res;
  }
  return PolyglotBuildDetector::parseCargoMetadataJson(QString::fromUtf8(stdoutBuf));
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

  QProcess proc;
  proc.setWorkingDirectory(workDir);
  proc.setProcessChannelMode(QProcess::SeparateChannels);
  proc.start(zigExe, {QStringLiteral("build"), QStringLiteral("--list-steps")});
  if (!proc.waitForStarted(3000) || !proc.waitForFinished(timeoutMs)) {
    proc.kill();
    proc.waitForFinished(500);
    res.errorMessage = QStringLiteral("zig build --list-steps timed out or failed to start.");
    return res;
  }
  if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
    res.errorMessage = QString::fromUtf8(proc.readAllStandardError()).trimmed();
    if (res.errorMessage.isEmpty()) res.errorMessage = QStringLiteral("zig build --list-steps failed.");
    return res;
  }
  res.steps = PolyglotBuildDetector::parseZigListSteps(QString::fromUtf8(proc.readAllStandardOutput()));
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

  const QString rustupExe = QStandardPaths::findExecutable(QStringLiteral("rustup"));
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

  const QString outDir = QDir(srcFi.absolutePath()).filePath(QStringLiteral("build"));
  QString outBin;
  if (!settings.outputBinaryOverride.trimmed().isEmpty()) {
    outBin = QDir::isAbsolutePath(settings.outputBinaryOverride.trimmed())
                 ? settings.outputBinaryOverride.trimmed()
                 : QDir(srcFi.absolutePath()).filePath(settings.outputBinaryOverride.trimmed());
  } else {
    QDir().mkpath(outDir);
    outBin = QDir(outDir).filePath(srcFi.completeBaseName());
  }
  if (outBinaryPath) *outBinaryPath = QDir::cleanPath(outBin);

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

BuildCommandSpec PolyglotBuildRunner::buildOdinCommand(const QString& workspaceRoot,
                                                       const PolyglotBuildDetection& detection,
                                                       const PolyglotWorkspaceSettings& settings,
                                                       PolyglotBuildAction action,
                                                       QString* outBinaryPath,
                                                       QString* errorOut) {
  BuildCommandSpec spec;
  if (!checkWorkspaceTrust(workspaceRoot, errorOut)) return spec;

  const QString workDir = !detection.projectRoot.isEmpty() ? detection.projectRoot : workspaceRoot;
  QString odinExe = resolveExecutable(settings.odinPath, QStringLiteral("odin"));
  if (odinExe.isEmpty()) odinExe = QStringLiteral("odin");

  const QString outBin = defaultOdinOutputPath(detection, settings);
  if (outBinaryPath) *outBinaryPath = outBin;

  if (action == PolyglotBuildAction::Clean) {
    spec.buildSystem = BuildToolKind::Odin;
    spec.program = QStringLiteral("rm");
    spec.arguments = {QStringLiteral("-f"), outBin};
    spec.workingDirectory = workDir;
    spec.resolvedBuildDir = workDir;
    spec.shellCommand = formatShellCommand(spec.program, spec.arguments);
    return spec;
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

  const bool singleFile = settings.odinSingleFileMode ||
                          (!detection.singleSourceFile.isEmpty() && !QFileInfo(detection.manifestPath).isFile() &&
                           detection.manifestPath == detection.singleSourceFile);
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

  spec.buildSystem = BuildToolKind::Zig;
  spec.program = zigExe;
  spec.workingDirectory = workDir;

  const bool hasBuildZig = (detection.kind == PolyglotBuildKind::ZigBuild) &&
                           QFileInfo::exists(QDir(workDir).filePath(QStringLiteral("build.zig")));
  if (hasBuildZig) {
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
    return spec;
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
    spec.program = QStringLiteral("rm");
    spec.arguments = {QStringLiteral("-f"), outBin};
    spec.resolvedBuildDir = srcFi.absolutePath();
    spec.shellCommand = formatShellCommand(spec.program, spec.arguments);
    return spec;
  }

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

}  // namespace gridlock::core
