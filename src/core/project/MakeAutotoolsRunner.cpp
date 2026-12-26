/**
 * @file MakeAutotoolsRunner.cpp
 * @brief Trust-gated GNU Make database introspection, Autotools lifecycle command synthesis,
 *        and `bear` / `compiledb` compilation database generation.
 */

#include "MakeAutotoolsRunner.hpp"

#include "MakeAutotoolsDetector.hpp"
#include "../managers/ConfigManager.hpp"
#include "../utils/WorkspaceSecurityGuard.hpp"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QThread>

#include <algorithm>

namespace gridlock::core {

namespace {

constexpr qint64 kMaxIntrospectionBytes = 4 * 1024 * 1024;

QString formatShellPreview(const QString& program, const QStringList& args) {
  return utils::WorkspaceSecurityGuard::formatShellCommandPreview(program, args);
}

QString probeFirstVersionLine(const QString& exePath) {
  if (exePath.isEmpty()) return {};
  QProcess proc;
  proc.start(exePath, {QStringLiteral("--version")});
  if (!proc.waitForFinished(2500)) {
    proc.kill();
    proc.waitForFinished(500);
    return {};
  }
  const QString out = QString::fromUtf8(proc.readAllStandardOutput() + proc.readAllStandardError());
  return out.section(QLatin1Char('\n'), 0, 0).trimmed();
}

int resolvedJobCount(int configuredJobs) {
  if (configuredJobs > 0) return configuredJobs;
  return (std::max)(1, QThread::idealThreadCount());
}

}  // namespace

bool MakeAutotoolsRunner::checkWorkspaceTrust(const QString& workspaceRoot, QString* errorOut) {
  const QString root = workspaceRoot.trimmed();
  if (root.isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("No active workspace directory is set.");
    return false;
  }
  if (!ConfigManager::instance().isWorkspaceTrusted(root)) {
    if (errorOut) {
      *errorOut = QStringLiteral(
                      "Workspace '%1' is untrusted. Subprocess execution (make introspection, autoreconf, "
                      "configure, config.status, bear) is blocked until you trust this workspace.")
                      .arg(root);
    }
    return false;
  }
  return true;
}

bool MakeAutotoolsRunner::bearVersionSupportsParseSh(const QString& versionText) {
  static const QRegularExpression kVerRe(QStringLiteral("\\b(\\d+)\\.(\\d+)(?:\\.(\\d+))?\\b"));
  const auto m = kVerRe.match(versionText);
  if (!m.hasMatch()) return false;
  const int major = m.captured(1).toInt();
  const int minor = m.captured(2).toInt();
  return major > 4 || (major == 4 && minor >= 2);
}

MakeAutotoolsToolAvailability MakeAutotoolsRunner::detectTools() {
  MakeAutotoolsToolAvailability t;
  t.makePath = QStandardPaths::findExecutable(QStringLiteral("make"));
  t.hasMake = !t.makePath.isEmpty();
  if (t.hasMake) t.makeVersion = probeFirstVersionLine(t.makePath);

  t.autoconfPath = QStandardPaths::findExecutable(QStringLiteral("autoconf"));
  t.hasAutoconf = !t.autoconfPath.isEmpty();
  t.automakePath = QStandardPaths::findExecutable(QStringLiteral("automake"));
  t.hasAutomake = !t.automakePath.isEmpty();
  t.autoreconfPath = QStandardPaths::findExecutable(QStringLiteral("autoreconf"));
  t.hasAutoreconf = !t.autoreconfPath.isEmpty();
  t.libtoolizePath = QStandardPaths::findExecutable(QStringLiteral("libtoolize"));
  t.hasLibtoolize = !t.libtoolizePath.isEmpty();

  t.bearPath = QStandardPaths::findExecutable(QStringLiteral("bear"));
  t.hasBear = !t.bearPath.isEmpty();
  if (t.hasBear) {
    t.bearVersion = probeFirstVersionLine(t.bearPath);
    t.bearSupportsParseSh = bearVersionSupportsParseSh(t.bearVersion);
  }

  t.compiledbPath = QStandardPaths::findExecutable(QStringLiteral("compiledb"));
  t.hasCompiledb = !t.compiledbPath.isEmpty();

  t.autotoolsLspPath = QStandardPaths::findExecutable(QStringLiteral("autotools-language-server"));
  t.hasAutotoolsLsp = !t.autotoolsLspPath.isEmpty();
  return t;
}

MakeParseResult MakeAutotoolsRunner::introspectMakeDatabase(const QString& workspaceRoot,
                                                            const QString& buildDir,
                                                            const QString& makefile,
                                                            const QStringList& extraVars,
                                                            int timeoutMs) {
  MakeParseResult res;
  res.fromIntrospection = true;

  QString trustErr;
  if (!checkWorkspaceTrust(workspaceRoot, &trustErr)) {
    res.ok = false;
    res.errorMessage = trustErr;
    return res;
  }

  const QString makeExe = QStandardPaths::findExecutable(QStringLiteral("make"));
  if (makeExe.isEmpty()) {
    res.ok = false;
    res.errorMessage = QStringLiteral("GNU Make ('make') was not found in PATH.");
    return res;
  }

  // WARNING: GNU Make still executes recipe lines starting with '+' or referencing $(MAKE)
  // during '-n' (and entire '.ONESHELL' recipes containing $(MAKE)). Always gate behind trust.
  QStringList args = {QStringLiteral("-rRp"), QStringLiteral("-n")};
  const QString workDir = buildDir.trimmed().isEmpty() ? workspaceRoot : buildDir.trimmed();
  if (!workDir.isEmpty()) {
    args << QStringLiteral("-C") << workDir;
  }
  if (!makefile.trimmed().isEmpty()) {
    args << QStringLiteral("-f") << makefile.trimmed();
  }
  for (const QString& v : extraVars) {
    if (!v.trimmed().isEmpty()) args << v.trimmed();
  }

  QProcess proc;
  proc.setWorkingDirectory(workDir);
  proc.start(makeExe, args);
  if (!proc.waitForStarted(3000)) {
    res.ok = false;
    res.errorMessage = QStringLiteral("Failed to start 'make' for database introspection.");
    return res;
  }

  QByteArray stdoutBuf;
  bool truncated = false;
  if (!proc.waitForFinished((std::max)(1000, timeoutMs))) {
    proc.kill();
    proc.waitForFinished(1000);
    res.ok = false;
    res.errorMessage = QStringLiteral("GNU Make database introspection timed out after %1 ms.").arg(timeoutMs);
    return res;
  }

  stdoutBuf = proc.readAllStandardOutput();
  if (stdoutBuf.size() > kMaxIntrospectionBytes) {
    stdoutBuf.truncate(kMaxIntrospectionBytes);
    truncated = true;
  }
  res = MakeAutotoolsDetector::parseMakeDatabaseOutput(QString::fromUtf8(stdoutBuf), workDir);
  if (truncated) {
    res.warnings.append(QStringLiteral("Make database output exceeded 4 MiB and was truncated."));
  }
  res.warnings.append(
      QStringLiteral("Note: GNU Make '-n' still executes recipe lines with '+' or $(MAKE) (and .ONESHELL recipes with $(MAKE))."));
  return res;
}

MakeUpToDateStatus MakeAutotoolsRunner::probeTargetUpToDate(const QString& workspaceRoot,
                                                            const QString& buildDir,
                                                            const QString& targetGoal,
                                                            const QString& makefile,
                                                            const QStringList& extraVars,
                                                            int timeoutMs,
                                                            QString* errorOut) {
  if (!checkWorkspaceTrust(workspaceRoot, errorOut)) {
    return MakeUpToDateStatus::Untrusted;
  }
  const QString makeExe = QStandardPaths::findExecutable(QStringLiteral("make"));
  if (makeExe.isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("GNU Make ('make') was not found in PATH.");
    return MakeUpToDateStatus::Error;
  }
  QStringList args = {QStringLiteral("-q")};
  const QString workDir = buildDir.trimmed().isEmpty() ? workspaceRoot : buildDir.trimmed();
  if (!workDir.isEmpty()) args << QStringLiteral("-C") << workDir;
  if (!makefile.trimmed().isEmpty()) args << QStringLiteral("-f") << makefile.trimmed();
  for (const QString& v : extraVars) {
    if (!v.trimmed().isEmpty()) args << v.trimmed();
  }
  if (!targetGoal.trimmed().isEmpty()) args << targetGoal.trimmed();

  QProcess proc;
  proc.setWorkingDirectory(workDir);
  proc.start(makeExe, args);
  if (!proc.waitForFinished((std::max)(1000, timeoutMs))) {
    proc.kill();
    proc.waitForFinished(500);
    if (errorOut) *errorOut = QStringLiteral("make -q timed out.");
    return MakeUpToDateStatus::Error;
  }
  if (proc.exitStatus() != QProcess::NormalExit) return MakeUpToDateStatus::Error;
  const int code = proc.exitCode();
  if (code == 0) return MakeUpToDateStatus::UpToDate;
  if (code == 1) return MakeUpToDateStatus::NeedsRebuild;
  if (errorOut) *errorOut = QString::fromUtf8(proc.readAllStandardError()).trimmed();
  return MakeUpToDateStatus::Error;
}

AutotoolsConfigureHelp MakeAutotoolsRunner::queryConfigureHelp(const QString& workspaceRoot,
                                                               const QString& configureScriptPath,
                                                               bool recursive,
                                                               int timeoutMs) {
  AutotoolsConfigureHelp res;
  QString trustErr;
  if (!checkWorkspaceTrust(workspaceRoot, &trustErr)) {
    res.ok = false;
    res.errorMessage = trustErr;
    return res;
  }
  const QFileInfo fi(configureScriptPath);
  if (!fi.exists() || !fi.isFile()) {
    res.ok = false;
    res.errorMessage = QStringLiteral("Configure script not found: %1 (run autoreconf first).").arg(configureScriptPath);
    return res;
  }

  QProcess proc;
  proc.setWorkingDirectory(fi.absolutePath());
  const QString flag = recursive ? QStringLiteral("--help=recursive") : QStringLiteral("--help=short");
  proc.start(QStringLiteral("/bin/sh"), {fi.absoluteFilePath(), flag});
  if (!proc.waitForFinished((std::max)(1000, timeoutMs))) {
    proc.kill();
    proc.waitForFinished(500);
    res.ok = false;
    res.errorMessage = QStringLiteral("configure %1 timed out.").arg(flag);
    return res;
  }
  const QString output = QString::fromUtf8(proc.readAllStandardOutput());
  if (output.trimmed().isEmpty()) {
    res.ok = false;
    res.errorMessage = QString::fromUtf8(proc.readAllStandardError()).trimmed();
    if (res.errorMessage.isEmpty()) res.errorMessage = QStringLiteral("configure %1 produced empty output.").arg(flag);
    return res;
  }
  return MakeAutotoolsDetector::parseConfigureHelp(output);
}

bool MakeAutotoolsRunner::queryConfigStatusConfig(const QString& workspaceRoot,
                                                  const QString& configStatusPath,
                                                  QString* rawOutputOut,
                                                  QStringList* parsedArgsOut,
                                                  QString* errorOut,
                                                  int timeoutMs) {
  if (!checkWorkspaceTrust(workspaceRoot, errorOut)) return false;
  const QFileInfo fi(configStatusPath);
  if (!fi.exists() || !fi.isFile()) {
    if (errorOut) *errorOut = QStringLiteral("config.status not found: %1").arg(configStatusPath);
    return false;
  }
  QProcess proc;
  proc.setWorkingDirectory(fi.absolutePath());
  proc.start(QStringLiteral("/bin/sh"), {fi.absoluteFilePath(), QStringLiteral("--config")});
  if (!proc.waitForFinished((std::max)(1000, timeoutMs))) {
    proc.kill();
    proc.waitForFinished(500);
    if (errorOut) *errorOut = QStringLiteral("config.status --config timed out.");
    return false;
  }
  if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
    if (errorOut) *errorOut = QString::fromUtf8(proc.readAllStandardError()).trimmed();
    return false;
  }
  const QString raw = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
  if (rawOutputOut) *rawOutputOut = raw;
  if (parsedArgsOut) *parsedArgsOut = MakeAutotoolsDetector::parseShellQuotedArgs(raw);
  return true;
}

BuildCommandSpec MakeAutotoolsRunner::buildMakeCommand(const MakeAutotoolsDetection& detection,
                                                       const MakeAutotoolsWorkspaceSettings& settings,
                                                       const QString& goalOverride,
                                                       const QString& workspaceRoot,
                                                       QString* errorOut) {
  BuildCommandSpec spec;
  const QString trustRoot = !workspaceRoot.trimmed().isEmpty() ? workspaceRoot.trimmed() : detection.projectRoot;
  if (!checkWorkspaceTrust(trustRoot, errorOut)) return spec;

  spec.buildSystem = BuildToolKind::Make;
  const QString buildDir = !settings.buildDirectory.trimmed().isEmpty()
                               ? (QDir::isAbsolutePath(settings.buildDirectory.trimmed())
                                      ? QDir::cleanPath(settings.buildDirectory.trimmed())
                                      : QDir::cleanPath(QDir(detection.projectRoot).filePath(settings.buildDirectory.trimmed())))
                               : (!detection.buildDirectory.isEmpty() ? detection.buildDirectory : detection.projectRoot);
  spec.workingDirectory = buildDir;
  spec.resolvedBuildDir = buildDir;
  spec.program = QStringLiteral("make");

  QStringList args;
  if (!buildDir.isEmpty()) args << QStringLiteral("-C") << buildDir;
  args << QStringLiteral("-w");  // --print-directory for reliable recursive error path attribution.
  if (!settings.makefile.trimmed().isEmpty()) {
    args << QStringLiteral("-f") << settings.makefile.trimmed();
  }
  const int jobs = resolvedJobCount(settings.jobs);
  args << QStringLiteral("-j%1").arg(jobs);
  if (settings.traceEnabled) args << QStringLiteral("--trace");
  if (settings.dryRunEnabled) args << QStringLiteral("-n");

  for (const QString& v : MakeAutotoolsDetector::splitCommandArgs(settings.extraMakeVars)) {
    args << v;
  }
  const QString goal = !goalOverride.trimmed().isEmpty() ? goalOverride.trimmed() : settings.activeGoal.trimmed();
  if (!goal.isEmpty()) args << goal;

  spec.arguments = args;
  spec.shellCommand = formatShellPreview(spec.program, spec.arguments);
  return spec;
}

BuildCommandSpec MakeAutotoolsRunner::buildAutoreconfCommand(const QString& workspaceRoot,
                                                             const MakeAutotoolsDetection& detection,
                                                             bool force,
                                                             bool symlink,
                                                             QString* errorOut) {
  BuildCommandSpec spec;
  if (!checkWorkspaceTrust(workspaceRoot, errorOut)) return spec;

  const auto tools = detectTools();
  QStringList missing;
  if (!tools.hasAutoreconf) missing << QStringLiteral("autoreconf");
  if (!tools.hasAutoconf) missing << QStringLiteral("autoconf");
  if (!detection.makefileAmPath.isEmpty() && !tools.hasAutomake) missing << QStringLiteral("automake");
  if (!missing.isEmpty()) {
    if (errorOut) {
      *errorOut = QStringLiteral("Missing Autotools tool(s) on PATH: %1. Install GNU Autoconf/Automake to run autoreconf.")
                      .arg(missing.join(QStringLiteral(", ")));
    }
    return spec;
  }

  spec.buildSystem = BuildToolKind::Make;
  spec.program = tools.autoreconfPath.isEmpty() ? QStringLiteral("autoreconf") : tools.autoreconfPath;
  spec.arguments << QStringLiteral("--install") << QStringLiteral("--verbose");
  if (force) spec.arguments << QStringLiteral("--force");
  if (symlink) spec.arguments << QStringLiteral("--symlink");
  spec.workingDirectory = detection.projectRoot;
  spec.resolvedBuildDir = detection.buildDirectory;
  spec.shellCommand = formatShellPreview(QStringLiteral("autoreconf"), spec.arguments);
  return spec;
}

BuildCommandSpec MakeAutotoolsRunner::buildConfigureCommand(const QString& workspaceRoot,
                                                            const MakeAutotoolsDetection& detection,
                                                            const MakeAutotoolsWorkspaceSettings& settings,
                                                            const QStringList& extraFlags,
                                                            QString* errorOut) {
  BuildCommandSpec spec;
  if (!checkWorkspaceTrust(workspaceRoot, errorOut)) return spec;

  const QString configurePath = !detection.configureScriptPath.isEmpty()
                                    ? detection.configureScriptPath
                                    : QDir(detection.projectRoot).filePath(QStringLiteral("configure"));
  if (!QFileInfo::exists(configurePath)) {
    if (errorOut) {
      *errorOut = QStringLiteral("Configure script not found at %1. Run 'autoreconf --install' first.")
                      .arg(configurePath);
    }
    return spec;
  }

  const QString buildDir = !settings.buildDirectory.trimmed().isEmpty()
                               ? (QDir::isAbsolutePath(settings.buildDirectory.trimmed())
                                      ? QDir::cleanPath(settings.buildDirectory.trimmed())
                                      : QDir::cleanPath(QDir(detection.projectRoot).filePath(settings.buildDirectory.trimmed())))
                               : (!detection.buildDirectory.isEmpty()
                                      ? detection.buildDirectory
                                      : QDir::cleanPath(QDir(detection.projectRoot).filePath(QStringLiteral("build"))));
  if (!QDir().mkpath(buildDir)) {
    if (errorOut) *errorOut = QStringLiteral("Failed to create build directory: %1").arg(buildDir);
    return spec;
  }

  spec.buildSystem = BuildToolKind::Make;
  spec.workingDirectory = buildDir;
  spec.resolvedBuildDir = buildDir;
  spec.program = QStringLiteral("/bin/sh");
  spec.arguments << configurePath;
  for (const QString& f : extraFlags) {
    if (!f.trimmed().isEmpty()) spec.arguments << f.trimmed();
  }
  for (const QString& f : MakeAutotoolsDetector::splitCommandArgs(settings.configureArgs)) {
    spec.arguments << f;
  }
  spec.environmentOverrides = settings.configureEnv;
  spec.shellCommand = formatShellPreview(configurePath, spec.arguments.mid(1));
  return spec;
}

BuildCommandSpec MakeAutotoolsRunner::buildConfigStatusRecheckCommand(const QString& workspaceRoot,
                                                                      const MakeAutotoolsDetection& detection,
                                                                      QString* errorOut) {
  BuildCommandSpec spec;
  if (!checkWorkspaceTrust(workspaceRoot, errorOut)) return spec;

  const QString statusPath = !detection.configStatusPath.isEmpty()
                                 ? detection.configStatusPath
                                 : QDir(detection.buildDirectory).filePath(QStringLiteral("config.status"));
  if (!QFileInfo::exists(statusPath)) {
    if (errorOut) *errorOut = QStringLiteral("config.status not found in %1. Run ./configure first.").arg(detection.buildDirectory);
    return spec;
  }

  spec.buildSystem = BuildToolKind::Make;
  spec.workingDirectory = QFileInfo(statusPath).absolutePath();
  spec.resolvedBuildDir = spec.workingDirectory;
  spec.program = QStringLiteral("/bin/sh");
  spec.arguments = {statusPath, QStringLiteral("--recheck")};
  spec.shellCommand = formatShellPreview(statusPath, {QStringLiteral("--recheck")});
  return spec;
}

BuildCommandSpec MakeAutotoolsRunner::buildCompileDbCommand(const QString& workspaceRoot,
                                                            const MakeAutotoolsDetection& detection,
                                                            const MakeAutotoolsWorkspaceSettings& settings,
                                                            const MakeAutotoolsToolAvailability& tools,
                                                            QString* outCompileDbPath,
                                                            QString* errorOut) {
  BuildCommandSpec spec;
  if (!checkWorkspaceTrust(workspaceRoot, errorOut)) return spec;

  const QString pref = settings.compileCommandsTool.trimmed().toLower();
  const bool useBear = (pref == QLatin1String("bear") && tools.hasBear) ||
                       (pref != QLatin1String("compiledb") && tools.hasBear);
  const bool useCompiledb = !useBear && tools.hasCompiledb;

  if (!useBear && !useCompiledb) {
    if (errorOut) {
      *errorOut = QStringLiteral(
          "Neither 'bear' nor 'compiledb' was found in PATH. Install 'bear' (recommended, supports MPI wrappers and "
          "ccache) or 'compiledb' to generate compile_commands.json for clangd.");
    }
    return spec;
  }

  MakeAutotoolsWorkspaceSettings buildSettings = settings;
  buildSettings.dryRunEnabled = false;
  const BuildCommandSpec makeSpec = buildMakeCommand(detection, buildSettings, QString(), workspaceRoot, errorOut);
  if (makeSpec.isEmpty()) return spec;
  const QString outDir = !makeSpec.resolvedBuildDir.isEmpty() ? makeSpec.resolvedBuildDir : detection.projectRoot;
  const QString dbPath = QDir(outDir).filePath(QStringLiteral("compile_commands.json"));
  if (outCompileDbPath) *outCompileDbPath = dbPath;

  spec.buildSystem = BuildToolKind::Make;
  spec.workingDirectory = outDir;
  spec.resolvedBuildDir = outDir;

  if (useBear) {
    if (settings.bearDryRun && tools.bearSupportsParseSh) {
      // Bear 4.2+ dry-run pipeline: `make -n ... | bear parse-sh | bear semantic --input - --output compile_commands.json`
      // Quote every token unconditionally via WorkspaceSecurityGuard::shellQuotePosix so /bin/sh cannot expand metacharacters.
      MakeAutotoolsWorkspaceSettings drySettings = buildSettings;
      drySettings.dryRunEnabled = true;
      const BuildCommandSpec dryMake = buildMakeCommand(detection, drySettings, QString(), workspaceRoot, errorOut);
      if (dryMake.isEmpty()) return spec;
      QStringList dryQuoted;
      dryQuoted.reserve(dryMake.arguments.size() + 1);
      dryQuoted.append(utils::WorkspaceSecurityGuard::shellQuotePosix(dryMake.program));
      for (const QString& a : dryMake.arguments) {
        dryQuoted.append(utils::WorkspaceSecurityGuard::shellQuotePosix(a));
      }
      const QString bearExe = tools.bearPath.isEmpty() ? QStringLiteral("bear") : tools.bearPath;
      const QString qBear = utils::WorkspaceSecurityGuard::shellQuotePosix(bearExe);
      const QString qDb = utils::WorkspaceSecurityGuard::shellQuotePosix(dbPath);
      const QString pipeCmd = QStringLiteral("%1 | %2 parse-sh | %2 semantic --input - --output %3")
                                  .arg(dryQuoted.join(QLatin1Char(' ')), qBear, qDb);
      spec.program = QStringLiteral("/bin/sh");
      spec.arguments = {QStringLiteral("-c"), pipeCmd};
      spec.shellCommand = pipeCmd;
      return spec;
    }
    spec.program = tools.bearPath.isEmpty() ? QStringLiteral("bear") : tools.bearPath;
    spec.arguments << QStringLiteral("--output") << dbPath << QStringLiteral("--") << makeSpec.program;
    spec.arguments << makeSpec.arguments;
    spec.shellCommand = formatShellPreview(QStringLiteral("bear"), spec.arguments);
    return spec;
  }

  // Fallback: compiledb
  spec.program = tools.compiledbPath.isEmpty() ? QStringLiteral("compiledb") : tools.compiledbPath;
  spec.arguments << QStringLiteral("-o") << dbPath << makeSpec.program;
  spec.arguments << makeSpec.arguments;
  spec.shellCommand = formatShellPreview(QStringLiteral("compiledb"), spec.arguments);
  return spec;
}

}  // namespace gridlock::core
