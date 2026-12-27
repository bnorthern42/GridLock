/**
 * @file OdinBuildRunner.cpp
 * @brief Odin compiler identity verification (`odin version`) and trust-gated command synthesis.
 */

#include "ToolchainBuildRunner.hpp"
#include "ToolchainRunnerCommon.hpp"

#include "MakeAutotoolsDetector.hpp"

#include <QDir>
#include <QFileInfo>
#include <QMap>
#include <QRegularExpression>

namespace gridlock::core {

using toolchain_runner_detail::formatShellCommand;
using toolchain_runner_detail::makeSafeCleanFileSpec;
using toolchain_runner_detail::probeToolFirstLine;
using toolchain_runner_detail::resolveExecutable;

namespace {

bool isStandaloneOdinDetection(const ToolchainProjectDetection& detection,
                               const ToolchainWorkspaceSettings& settings) {
  if (settings.odinSingleFileMode) return true;
  if (detection.singleSourceFile.isEmpty()) return false;
  const bool hasOlsJson = !detection.odin.olsJsonPath.isEmpty() && QFileInfo(detection.odin.olsJsonPath).isFile();
  if (hasOlsJson) return false;
  return detection.manifestPath.isEmpty() || detection.manifestPath == detection.singleSourceFile ||
         !QFileInfo(detection.manifestPath).isFile();
}

QString defaultOdinOutputPath(const ToolchainProjectDetection& detection,
                              const ToolchainWorkspaceSettings& settings) {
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

}  // namespace

bool ToolchainBuildRunner::isValidOdinVersionOutput(const QString& output) {
  static const QRegularExpression kOdinVerRe(
      QStringLiteral("^(?:.*[/\\\\])?odin(?:\\.exe)?\\s+version\\s+"
                     "(?:dev-\\d{4}-\\d{2}(?:[:.\\-+][A-Za-z0-9_.\\-]+)?|"
                     "\\d+\\.\\d+(?:\\.\\d+)?(?:[:.\\-+][A-Za-z0-9_.\\-]+)?)(?:\\s|$)"),
      QRegularExpression::CaseInsensitiveOption);
  return kOdinVerRe.match(output.trimmed()).hasMatch();
}

BuildCommandSpec ToolchainBuildRunner::buildOdinCommand(const QString& workspaceRoot,
                                                        const ToolchainProjectDetection& detection,
                                                        const ToolchainWorkspaceSettings& settings,
                                                        ToolchainBuildAction action,
                                                        QString* outBinaryPath,
                                                        QString* errorOut) {
  BuildCommandSpec spec;
  if (!checkWorkspaceTrust(workspaceRoot, errorOut)) return spec;

  const QString workDir = !detection.projectRoot.isEmpty() ? detection.projectRoot : workspaceRoot;
  const QString outBin = defaultOdinOutputPath(detection, settings);
  if (outBinaryPath) *outBinaryPath = outBin;

  if (action == ToolchainBuildAction::Clean) {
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
  if (action == ToolchainBuildAction::Check) subcmd = QStringLiteral("check");
  else if (action == ToolchainBuildAction::Test || action == ToolchainBuildAction::TestNoRun) {
    subcmd = (action == ToolchainBuildAction::TestNoRun) ? QStringLiteral("build") : QStringLiteral("test");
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

  if (action == ToolchainBuildAction::Build || action == ToolchainBuildAction::TestNoRun) {
    const QString mode = (action == ToolchainBuildAction::TestNoRun)
                             ? QStringLiteral("test")
                             : (settings.odinBuildMode.trimmed().isEmpty() ? QStringLiteral("exe")
                                                                           : settings.odinBuildMode.trimmed());
    spec.arguments << QStringLiteral("-build-mode:%1").arg(mode);
    spec.arguments << QStringLiteral("-out:%1").arg(outBin);
  } else if (action == ToolchainBuildAction::Test) {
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

}  // namespace gridlock::core
