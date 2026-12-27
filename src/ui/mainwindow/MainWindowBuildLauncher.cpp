/**
 * @file MainWindowBuildLauncher.cpp
 * @brief Implementation of build, clean, rebuild, reconfigure, and on-demand target compilation workflows.
 */

#include "MainWindowBuildLauncher.hpp"

#include "MainWindow.hpp"
#include "MainWindowState.hpp"

#include "../../core/binary/ElfBinaryInspector.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/project/BuildProfileManager.hpp"
#include "../../core/project/ToolchainProjectDetector.hpp"
#include "../../core/project/providers/BuildSystemRegistry.hpp"
#include "../../core/utils/WorkspaceSecurityGuard.hpp"
#include "../EditorTabManager.hpp"
#include "../docks/BuildDiagnosticsDockWidget.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"

#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QSet>
#include <QStandardPaths>
#include <QTimer>
#include <algorithm>
#include <memory>
#include <utility>

#if defined(__unix__) || defined(__APPLE__)
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace gridlock::ui {

bool validateTargetExecutableForLaunch(const QString& targetPath, bool wasJustCompiled, QString* errorOut);
QString findSiblingSourceFile(const QString& targetPath);

namespace {

bool isNonCodeDataExtension(const QString& extLower) {
  static const QSet<QString> kDataExts = {
      QStringLiteral("csv"), QStringLiteral("tsv"), QStringLiteral("txt"),  QStringLiteral("md"),
      QStringLiteral("json"), QStringLiteral("toml"), QStringLiteral("xml"), QStringLiteral("log")};
  return kDataExts.contains(extLower);
}

bool isCompilableCxxSource(const QString& extLower) {
  return gridlock::core::BuildProfileManager::isCompilableSourceExt(extLower);
}

bool isFortranSourceExt(const QString& extLower) {
  return gridlock::core::BuildProfileManager::isFortranSourceExt(extLower);
}

}  // namespace

QString MainWindowBuildLauncher::ensureWritableTutorialBinaryPath(const QString& sourcePath) {
  if (sourcePath.isEmpty()) return QString();
  const QFileInfo srcInfo(sourcePath);
  const QString baseName = srcInfo.completeBaseName();
  const QString companionBin = srcInfo.dir().filePath(baseName);
  if (!srcInfo.dir().exists() || !QFileInfo(srcInfo.dir().absolutePath()).isWritable()) {
    QString cacheBase = QStandardPaths::writableLocation(QStandardPaths::CacheLocation).trimmed();
    if (cacheBase.isEmpty()) {
      cacheBase = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
                      .filePath(QStringLiteral("gridlock_cache_%1").arg(static_cast<qulonglong>(::getuid())));
    }
    const QString cacheDir = QDir(cacheBase).filePath(QStringLiteral("tutorials"));
    if (!QDir().mkpath(cacheDir)) return QString();
#if defined(__unix__) || defined(__APPLE__)
    if (::chmod(QFile::encodeName(cacheDir).constData(), 0700) != 0) return QString();
#endif
    const QString targetBin = QDir(cacheDir).filePath(baseName);
    if (QFileInfo::exists(companionBin) &&
        (!QFileInfo::exists(targetBin) ||
         QFileInfo(targetBin).lastModified() < QFileInfo(companionBin).lastModified())) {
      if (QFileInfo::exists(targetBin) && !QFile::remove(targetBin)) return QString();
      if (!QFile::copy(companionBin, targetBin)) return QString();
      if (!QFile::setPermissions(targetBin,
                                 QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner)) {
        (void)QFile::remove(targetBin);
        return QString();
      }
    }
    return targetBin;
  }
  return companionBin;
}

QString MainWindowBuildLauncher::makeBinaryStamp(const QString& binPath, const QString& curFile) {
  const QFileInfo fi(binPath);
  return QStringLiteral("%1|%2|%3|%4")
      .arg(fi.absoluteFilePath())
      .arg(fi.lastModified().toMSecsSinceEpoch())
      .arg(fi.size())
      .arg(curFile);
}

bool MainWindowBuildLauncher::flushModifiedEditorsBeforeBuild() {
  if (!m_state.chrome.editorTabManager || !m_state.chrome.editorTabManager->hasModifiedDiskTabs()) return true;
  (void)m_state.chrome.editorTabManager->saveAllModifiedTabs();
  if (!m_state.chrome.editorTabManager->hasModifiedDiskTabs()) return true;
  const QString msg = QStringLiteral(
      "[Build Aborted] Failed to save modified editor buffer(s) before compilation (untitled or read-only).");
  m_mw.appendProgramOutput(-1, msg, true);
  m_mw.flushProgramOutputBatch();
  if (m_state.chrome.gdbConsoleWidget) {
    m_state.chrome.gdbConsoleWidget->appendDebuggerConsoleOutput(-1, msg, true);
  }
  m_mw.updateStatusTelemetry(m_state.debug.currentSeekOrPc, QStringLiteral("BUILD ABORTED"));
  return false;
}

void MainWindowBuildLauncher::ensureTargetBinaryCompiledAsync(std::function<void(bool)> onComplete) {
  auto finish = [cb = std::move(onComplete)](bool ok) {
    if (cb) cb(ok);
  };
  if (!flushModifiedEditorsBeforeBuild()) {
    finish(false);
    return;
  }
  m_state.debug.previewFixtureOnly = false;
  m_state.debug.useRealBinaryTarget = true;
  QString srcPath = m_mw.activeTargetSourcePath();
  QString binPath = m_mw.activeTargetBinaryPath();
  const QString binSibling = findSiblingSourceFile(binPath);
  if (!binSibling.isEmpty()) srcPath = binSibling;

  auto abortLaunch = [this](const QString& msg, const QString& badge) {
    m_mw.appendProgramOutput(-1, msg, true);
    m_mw.flushProgramOutputBatch();
    if (m_state.chrome.gdbConsoleWidget) {
      m_state.chrome.gdbConsoleWidget->appendDebuggerConsoleOutput(-1, msg, true);
    }
    if (auto* po = m_mw.findChild<QWidget*>(QStringLiteral("ProgramOutputDock"))) {
      m_mw.activateBottomTab(po);
    }
    m_mw.updateStatusTelemetry(m_state.debug.currentSeekOrPc, badge);
    m_mw.updateDebugToolbarState();
  };
  auto abortBuild = [this](const QString& msg, const QString& badge) {
    m_mw.appendProgramOutput(-1, msg, true);
    m_mw.flushProgramOutputBatch();
    if (m_state.chrome.gdbConsoleWidget) {
      m_state.chrome.gdbConsoleWidget->appendDebuggerConsoleOutput(-1, msg, true);
    }
    if (m_state.chrome.buildDiagnosticsDock) {
      m_mw.activateBottomTab(m_state.chrome.buildDiagnosticsDock);
    }
    m_mw.updateStatusTelemetry(m_state.debug.currentSeekOrPc, badge);
    m_mw.updateDebugToolbarState();
  };
  auto finalizeTarget = [this, binPath, abortLaunch](bool compiled) -> bool {
    if (QString execErr; !validateTargetExecutableForLaunch(binPath, compiled, &execErr)) {
      abortLaunch(QStringLiteral("[Launch Aborted] %1").arg(execErr), QStringLiteral("LAUNCH FAILED"));
      return false;
    }
    const QString absBinPath = QFileInfo(binPath).absoluteFilePath();
    const QString stamp = makeBinaryStamp(binPath, m_state.debug.currentFile);
    if (compiled || !m_state.debug.elfInspector || !m_state.debug.elfInspector->isValid() ||
        m_state.debug.loadedBinaryPath != absBinPath || m_mw.property("gl_bin_stamp").toString() != stamp) {
      if (!m_mw.loadBinaryTarget(binPath)) return false;
      m_mw.setProperty("gl_bin_stamp", stamp);
      m_mw.rebuildDynamicSourceLineMap();
    } else if (m_state.debug.dynamicLineToAddress.empty() && !m_state.debug.currentFile.isEmpty()) {
      m_mw.rebuildDynamicSourceLineMap();
    }
    return true;
  };

  if (binPath.isEmpty()) {
    abortLaunch(QStringLiteral("[Launch Aborted] No runnable target binary is selected."),
                QStringLiteral("LAUNCH FAILED"));
    finish(false);
    return;
  }
  const QFileInfo srcInfo(srcPath);
  const QFileInfo binInfo(binPath);
  const QString srcExt = srcInfo.suffix().toLower();
  const bool directElfSelected =
      binSibling.isEmpty() && m_state.chrome.targetSelector &&
      MainWindow::resolveWorkspacePath(m_state.chrome.targetSelector->currentData().toString()) ==
          binInfo.absoluteFilePath() &&
      isRunnableElfExecutable(binPath);
  const bool compilableSrc = !directElfSelected && !srcPath.isEmpty() && srcInfo.exists() && srcInfo.isFile() &&
                             !isNonCodeDataExtension(srcExt) && isCompilableCxxSource(srcExt);

  // Check if an active Meson/CMake/Make project build should run before launching (missing or stale binary).
  const QString wsRoot = !m_state.debug.activeWorkspaceDir.trimmed().isEmpty()
                             ? m_state.debug.activeWorkspaceDir
                             : gridlock::core::ConfigManager::instance().workspacePath();
  const auto projSettings = gridlock::core::ConfigManager::instance().loadProjectSettings();
  const QString buildProbe = !srcPath.isEmpty() ? srcPath : binPath;
  const auto& buildReg = gridlock::core::BuildSystemRegistry::instance();
  const QString wsBuildOverride =
      wsRoot.trimmed().isEmpty()
          ? QString()
          : gridlock::core::ToolchainProjectDetector::loadWorkspaceSettings(wsRoot.trimmed()).buildSystemOverride;
  const auto detectedMatch =
      !wsRoot.trimmed().isEmpty() ? buildReg.detectBest(buildProbe, wsRoot, wsBuildOverride)
                                  : gridlock::core::BuildDetectionMatch{};
  const auto detectedProvider =
      detectedMatch.matched ? buildReg.providerById(detectedMatch.providerId) : nullptr;
  const bool isProjectBuildSys = (detectedProvider != nullptr && detectedProvider->isProjectBuildSystem());
  const QString wsClean = wsRoot.trimmed().isEmpty() ? QString() : QDir(wsRoot).absolutePath();
  const bool binInsideWs = !wsClean.isEmpty() && binInfo.absoluteFilePath().startsWith(wsClean + QLatin1Char('/'));
  const bool useProjectBuild = isProjectBuildSys && binInsideWs && binSibling.isEmpty();

  auto hasNewerProjectSource = [](const QString& rootDir, const QDateTime& binMtime) -> bool {
    if (rootDir.isEmpty() || !binMtime.isValid()) return true;
    static const QSet<QString> kSkipDirs = {
        QStringLiteral(".git"), QStringLiteral(".gridlock"), QStringLiteral("external"),
        QStringLiteral("subprojects"), QStringLiteral("node_modules"), QStringLiteral("graphify-out")};
    static const QSet<QString> kSrcExts = {
        QStringLiteral("c"),    QStringLiteral("cc"),   QStringLiteral("cpp"), QStringLiteral("cxx"),
        QStringLiteral("h"),    QStringLiteral("hh"),   QStringLiteral("hpp"), QStringLiteral("hxx"),
        QStringLiteral("f"),    QStringLiteral("f90"),  QStringLiteral("f95"), QStringLiteral("f03"),
        QStringLiteral("s"),    QStringLiteral("asm"),  QStringLiteral("cu"),  QStringLiteral("rs"),
        QStringLiteral("odin"), QStringLiteral("zig")};
    const auto& reg = gridlock::core::BuildSystemRegistry::instance();
    const QStringList markers = reg.allManifestMarkers();
    const QSet<QString> manifestNames(markers.cbegin(), markers.cend());
    QStringList queue{rootDir};
    int inspected = 0;
    while (!queue.isEmpty() && inspected < 2000) {
      const QDir dir(queue.takeFirst());
      const auto entries = dir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
      for (const QFileInfo& fi : entries) {
        if (fi.isDir()) {
          const QString dn = fi.fileName();
          if (!kSkipDirs.contains(dn) && !reg.isIgnoredBuildDirName(dn)) {
            queue.append(fi.absoluteFilePath());
          }
          continue;
        }
        ++inspected;
        const QString ext = fi.suffix().toLower();
        const QString fn = fi.fileName();
        if ((kSrcExts.contains(ext) || manifestNames.contains(fn)) && fi.lastModified() > binMtime) {
          return true;
        }
      }
    }
    return false;
  };

  const bool needProjectBuild =
      useProjectBuild && (!binInfo.exists() || !binInfo.isFile() || !binInfo.isExecutable() ||
                          hasNewerProjectSource(wsClean, binInfo.lastModified()));
  const bool needCompile = !needProjectBuild && compilableSrc &&
                           (!binInfo.exists() || !binInfo.isFile() ||
                            binInfo.lastModified() < srcInfo.lastModified() || !binInfo.isExecutable());
  if (!needProjectBuild && !needCompile) {
    finish(finalizeTarget(false));
    return;
  }
  if (binInfo.exists() && binInfo.isDir()) {
    abortLaunch(QStringLiteral("[Launch Aborted] Target is a directory: %1").arg(binInfo.absoluteFilePath()),
                QStringLiteral("LAUNCH FAILED"));
    finish(false);
    return;
  }

  if (!m_state.chrome.buildDiagnosticsDock) {
    abortBuild(QStringLiteral("[Build Failed] Build diagnostics runner is unavailable."),
               QStringLiteral("BUILD FAILED"));
    finish(false);
    return;
  }
  if (m_state.chrome.buildDiagnosticsDock->isBuildRunning()) {
    abortBuild(QStringLiteral("[Build Busy] A target compilation is already in progress."),
               QStringLiteral("COMPILING..."));
    finish(false);
    return;
  }

  const QString trustRoot = !wsClean.isEmpty()
                                ? wsClean
                                : (!srcInfo.absolutePath().isEmpty() ? srcInfo.absolutePath() : binInfo.absolutePath());
  QString trustErr;
  if (!gridlock::core::BuildProfileManager::checkWorkspaceTrust(trustRoot, &trustErr)) {
    m_state.chrome.buildDiagnosticsDock->showStatusDiagnostic(QStringLiteral("Workspace Untrusted"), trustErr,
                                                              buildProbe);
    abortBuild(QStringLiteral("[Build Blocked] %1").arg(trustErr), QStringLiteral("WORKSPACE UNTRUSTED"));
    finish(false);
    return;
  }

  gridlock::core::BuildCommandSpec spec;
  QString buildLabel = QStringLiteral("COMPILING...");
  QString compiler = QStringLiteral("build");
  int timeoutMs = 15000;
  if (needProjectBuild) {
    const QString profName = m_state.chrome.buildDiagnosticsDock->selectedProfile().isEmpty()
                                 ? projSettings.buildProfile
                                 : m_state.chrome.buildDiagnosticsDock->selectedProfile();
    const auto prof = gridlock::core::BuildProfileManager::profileFromString(profName);
    QString buildErr;
    spec = gridlock::core::BuildProfileManager::buildCommand(buildProbe, wsClean, prof, projSettings.buildDirectory,
                                                             &buildErr);
    if (spec.isEmpty()) {
      if (!buildErr.isEmpty()) {
        m_state.chrome.buildDiagnosticsDock->showStatusDiagnostic(QStringLiteral("Build Blocked"), buildErr,
                                                                  buildProbe);
        abortBuild(QStringLiteral("[Build Blocked] %1").arg(buildErr), QStringLiteral("BUILD BLOCKED"));
        finish(false);
        return;
      }
      finish(finalizeTarget(false));
      return;
    }
    compiler = spec.program.isEmpty() ? gridlock::core::BuildProfileManager::buildSystemName(spec.buildSystem)
                                      : spec.program;
    buildLabel = QStringLiteral("BUILDING [%1]").arg(
        gridlock::core::BuildProfileManager::buildSystemName(spec.buildSystem));
    timeoutMs = 60000;
  } else {
    const bool isAsmFile = gridlock::core::BuildProfileManager::isAssemblySourceExt(srcExt);
    const bool isCFile = srcExt == QStringLiteral("c");
    const bool isFort = isFortranSourceExt(srcExt);
    const bool asmUsesMpi = isAsmFile && gridlock::core::BuildProfileManager::assemblySourceUsesMpi(srcPath);
    const bool asmStartOnly =
        isAsmFile && gridlock::core::BuildProfileManager::assemblySourceDefinesStartWithoutMain(srcPath);
    using SrcLang = gridlock::core::BuildProfileManager::SourceLanguage;
    compiler = gridlock::core::BuildProfileManager::resolveCompilerExecutable(
        isAsmFile ? (asmUsesMpi ? SrcLang::C : SrcLang::Assembly)
                  : (isFort ? SrcLang::Fortran : (isCFile ? SrcLang::C : SrcLang::Cxx)));
    if (compiler.isEmpty()) {
      const QString expectedCc =
          isAsmFile ? (asmUsesMpi ? QStringLiteral("mpicc/gcc") : QStringLiteral("gcc/clang"))
                    : (isFort ? QStringLiteral("mpifort/gfortran")
                              : (isCFile ? QStringLiteral("mpicc/gcc") : QStringLiteral("mpicxx/g++")));
      const QString errMsg = QStringLiteral("[Build Failed] No compiler (%1) found in PATH.").arg(expectedCc);
      if (m_state.chrome.buildDiagnosticsDock) {
        m_state.chrome.buildDiagnosticsDock->showStatusDiagnostic(QStringLiteral("Compiler Missing"), errMsg, srcPath);
      }
      abortBuild(errMsg, QStringLiteral("BUILD FAILED"));
      finish(false);
      return;
    }
    const bool useOpenMp = !isAsmFile && gridlock::core::BuildProfileManager::sourceFileUsesOpenMp(srcPath);
    spec.buildSystem = gridlock::core::BuildToolKind::SingleFileMPI;
    spec.program = compiler;
    if (isAsmFile) {
      spec.arguments = {QStringLiteral("-g")};
      if (!asmUsesMpi) spec.arguments << QStringLiteral("-no-pie");
      if (asmStartOnly) spec.arguments << QStringLiteral("-nostartfiles");
      if (srcExt == QStringLiteral("asm")) spec.arguments << QStringLiteral("-x") << QStringLiteral("assembler-with-cpp");
    } else {
      spec.arguments = {QStringLiteral("-g"), QStringLiteral("-O0")};
      if (useOpenMp) spec.arguments << QStringLiteral("-fopenmp");
    }
    spec.arguments << srcPath << QStringLiteral("-o") << binPath;
    spec.workingDirectory = srcInfo.absolutePath();
    spec.shellCommand =
        gridlock::core::utils::WorkspaceSecurityGuard::formatShellCommandPreview(compiler, spec.arguments);
  }

  auto completed = std::make_shared<bool>(false);
  auto timedOut = std::make_shared<bool>(false);
  auto connPtr = std::make_shared<QMetaObject::Connection>();
  auto* timeoutTimer = new QTimer(&m_mw);
  timeoutTimer->setSingleShot(true);
  timeoutTimer->setInterval(timeoutMs);
  const QPointer<MainWindow> self(&m_mw);

  auto settle = [self, timeoutTimer, connPtr, completed, timedOut, compiler, srcPath, binPath, abortBuild,
                 finalizeTarget, finish](bool ok, int exitCode) mutable {
    if (*completed) return;
    *completed = true;
    if (*connPtr) QObject::disconnect(*connPtr);
    timeoutTimer->stop();
    timeoutTimer->deleteLater();
    if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing) {
      finish(false);
      return;
    }
    if (*timedOut || !ok) {
      const int code = *timedOut ? -1 : exitCode;
      const QString diag = self->m_state->chrome.buildDiagnosticsDock
                               ? self->m_state->chrome.buildDiagnosticsDock->rawLogText().trimmed()
                               : QString();
      const QString detail = *timedOut ? QStringLiteral("Build timed out.") : diag;
      abortBuild(QStringLiteral("[Build Failed (exit %1)] %2 \"%3\" -> \"%4\"\n%5")
                     .arg(code)
                     .arg(compiler, srcPath, binPath, detail),
                 QStringLiteral("BUILD FAILED"));
      finish(false);
      return;
    }
    if (QFileInfo::exists(binPath)) {
      QFile::setPermissions(binPath, QFile::permissions(binPath) | QFile::ReadOwner | QFile::WriteOwner |
                                         QFile::ExeOwner | QFile::ReadGroup | QFile::ExeGroup | QFile::ReadOther |
                                         QFile::ExeOther);
    }
    finish(finalizeTarget(true));
  };

  *connPtr = QObject::connect(m_state.chrome.buildDiagnosticsDock, &BuildDiagnosticsDockWidget::buildFinished, &m_mw,
                              [settle](bool ok, int exitCode, const gridlock::core::BuildCommandSpec&) mutable {
                                settle(ok, exitCode);
                              });
  QObject::connect(timeoutTimer, &QTimer::timeout, &m_mw, [self, timedOut, settle]() mutable {
    *timedOut = true;
    if (self && self->m_state->chrome.buildDiagnosticsDock) {
      self->m_state->chrome.buildDiagnosticsDock->cancelBuild();
    }
    settle(false, -1);
  });

  m_mw.activateBottomTab(m_state.chrome.buildDiagnosticsDock);
  m_mw.updateStatusTelemetry(m_state.debug.currentSeekOrPc, buildLabel);
  timeoutTimer->start();
  m_state.chrome.buildDiagnosticsDock->startBuildCommand(spec, buildLabel);
  m_mw.updateDebugToolbarState();
}

bool MainWindowBuildLauncher::ensureTargetBinaryCompiled() {
  if (m_state.chrome.buildDiagnosticsDock && m_state.chrome.buildDiagnosticsDock->isBuildRunning()) return false;
  struct SyncCompileState {
    bool finished = false;
    bool result = false;
    QPointer<QEventLoop> loop;
  };
  auto state = std::make_shared<SyncCompileState>();
  QEventLoop loop;
  state->loop = &loop;
  QMetaObject::Connection destroyConn = QObject::connect(&m_mw, &QObject::destroyed, &loop, &QEventLoop::quit);
  QMetaObject::Connection quitConn =
      qApp ? QObject::connect(qApp, &QCoreApplication::aboutToQuit, &loop, &QEventLoop::quit)
           : QMetaObject::Connection{};
  const QPointer<MainWindow> self(&m_mw);
  m_state.debug.activeCompileLoop = &loop;
  ensureTargetBinaryCompiledAsync([state](bool ok) {
    state->result = ok;
    state->finished = true;
    if (state->loop && state->loop->isRunning()) state->loop->quit();
  });
  if (!state->finished) loop.exec();
  if (self && self->m_state->debug.activeCompileLoop == &loop) self->m_state->debug.activeCompileLoop.clear();
  if (self && !self->m_state->debug.isShuttingDown && !self->m_state->debug.isClosing) {
    self->updateDebugToolbarState();
  }
  QObject::disconnect(destroyConn);
  if (quitConn) QObject::disconnect(quitConn);
  if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing) {
    if (self && !state->finished && self->m_state->chrome.buildDiagnosticsDock) {
      self->m_state->chrome.buildDiagnosticsDock->cancelBuild();
    }
    return false;
  }
  if (!state->finished && self->m_state->chrome.buildDiagnosticsDock) {
    self->m_state->chrome.buildDiagnosticsDock->cancelBuild();
    return false;
  }
  return state->result;
}

QString MainWindowBuildLauncher::detectBuildSystem(const QString& targetPath) const {
  const QString root =
      !m_state.debug.activeWorkspaceDir.isEmpty() ? m_state.debug.activeWorkspaceDir : QDir::currentPath();
  const QString resolved = targetPath.trimmed().isEmpty() ? root : MainWindow::resolveWorkspacePath(targetPath);
  const QString wsRoot = m_state.debug.activeWorkspaceDir.trimmed();
  const QString overrideId =
      wsRoot.isEmpty() ? QString() : gridlock::core::ToolchainProjectDetector::loadWorkspaceSettings(wsRoot).buildSystemOverride;
  const auto match = gridlock::core::BuildSystemRegistry::instance().detectBest(resolved, wsRoot, overrideId);
  if (match.matched && !match.displayName.isEmpty()) return match.displayName;
  return gridlock::core::BuildProfileManager::buildSystemName(
      match.matched ? match.toolKind : gridlock::core::BuildToolKind::SingleFileMPI);
}

QString MainWindowBuildLauncher::buildCommandForPath(const QString& targetPath) const {
  const auto ps = gridlock::core::ConfigManager::instance().loadProjectSettings();
  const auto prof = gridlock::core::BuildProfileManager::profileFromString(ps.buildProfile);
  const QString root =
      !m_state.debug.activeWorkspaceDir.isEmpty() ? m_state.debug.activeWorkspaceDir : QDir::currentPath();
  const QString resolved = targetPath.trimmed().isEmpty() ? root : MainWindow::resolveWorkspacePath(targetPath);
  return gridlock::core::BuildProfileManager::buildCommand(resolved, m_state.debug.activeWorkspaceDir, prof,
                                                           ps.buildDirectory)
      .shellCommand;
}

QString MainWindowBuildLauncher::cleanCommandForPath(const QString& targetPath) const {
  const auto ps = gridlock::core::ConfigManager::instance().loadProjectSettings();
  const QString root =
      !m_state.debug.activeWorkspaceDir.isEmpty() ? m_state.debug.activeWorkspaceDir : QDir::currentPath();
  const QString resolved = targetPath.trimmed().isEmpty() ? root : MainWindow::resolveWorkspacePath(targetPath);
  return gridlock::core::BuildProfileManager::cleanCommand(resolved, m_state.debug.activeWorkspaceDir,
                                                           ps.buildDirectory)
      .shellCommand;
}

void MainWindowBuildLauncher::pushBuildDiagnosticsToEditors(
    const QVector<gridlock::core::CompilerDiagnostic>& diagnostics) {
  if (!m_state.chrome.editorTabManager) return;
  for (SourceCodeView* sv : m_state.chrome.editorTabManager->openViews()) {
    if (!sv || sv->currentFile().isEmpty()) continue;
    const QString curCanon = QFileInfo::exists(sv->currentFile()) ? QFileInfo(sv->currentFile()).canonicalFilePath()
                                                                  : QFileInfo(sv->currentFile()).absoluteFilePath();
    QVector<gridlock::core::utils::LspDiagnostic> mapped;
    for (const auto& d : diagnostics) {
      const QString diagCanon =
          QFileInfo::exists(d.filePath) ? QFileInfo(d.filePath).canonicalFilePath()
                                        : QFileInfo(d.filePath).absoluteFilePath();
      if (diagCanon == curCanon) {
        gridlock::core::utils::LspDiagnostic ld;
        ld.line = (std::max)(1, d.line);
        ld.column = (std::max)(0, d.column - 1);
        ld.endColumn = ld.column + 1;
        ld.severity = (d.severity == gridlock::core::DiagnosticSeverity::Warning)
                          ? 2
                          : (d.severity == gridlock::core::DiagnosticSeverity::Note ? 3 : 1);
        ld.message = d.message;
        mapped.append(ld);
      }
    }
    sv->setBuildDiagnostics(mapped);
  }
}

bool MainWindowBuildLauncher::buildTargetWorkflow() {
  if (!m_state.chrome.buildDiagnosticsDock || !flushModifiedEditorsBeforeBuild()) return false;
  const auto ps = gridlock::core::ConfigManager::instance().loadProjectSettings();
  const auto prof = gridlock::core::BuildProfileManager::profileFromString(
      m_state.chrome.buildDiagnosticsDock->selectedProfile().isEmpty()
          ? ps.buildProfile
          : m_state.chrome.buildDiagnosticsDock->selectedProfile());
  const QString resolved = MainWindow::resolveWorkspacePath(m_mw.activeTargetSourcePath());
  QString err;
  const auto spec = gridlock::core::BuildProfileManager::buildCommand(resolved, m_state.debug.activeWorkspaceDir, prof,
                                                                      ps.buildDirectory, &err);
  if (spec.isEmpty()) {
    if (!err.isEmpty()) {
      m_mw.activateBottomTab(m_state.chrome.buildDiagnosticsDock);
      m_state.chrome.buildDiagnosticsDock->showStatusDiagnostic(
          err.contains(QStringLiteral("untrusted"), Qt::CaseInsensitive) ? QStringLiteral("Workspace Untrusted")
                                                                         : QStringLiteral("Build Blocked"),
          err, resolved);
    }
    return false;
  }
  const QString sysName = gridlock::core::BuildProfileManager::buildSystemName(spec.buildSystem);
  m_mw.activateBottomTab(m_state.chrome.buildDiagnosticsDock);
  m_state.chrome.buildDiagnosticsDock->startBuildCommand(spec, QStringLiteral("BUILDING [%1]").arg(sysName));
  m_mw.updateDebugToolbarState();
  m_mw.updateStatusTelemetry(m_state.debug.currentSeekOrPc, QStringLiteral("BUILDING [%1]").arg(sysName));
  return true;
}

bool MainWindowBuildLauncher::cleanTargetWorkflow() {
  if (!m_state.chrome.buildDiagnosticsDock) return false;
  const auto ps = gridlock::core::ConfigManager::instance().loadProjectSettings();
  const QString resolved = MainWindow::resolveWorkspacePath(m_mw.activeTargetSourcePath());
  QString err;
  const auto spec = gridlock::core::BuildProfileManager::cleanCommand(resolved, m_state.debug.activeWorkspaceDir,
                                                                      ps.buildDirectory, &err);
  if (spec.isEmpty()) {
    if (!err.isEmpty()) {
      m_mw.activateBottomTab(m_state.chrome.buildDiagnosticsDock);
      m_state.chrome.buildDiagnosticsDock->showStatusDiagnostic(
          err.contains(QStringLiteral("untrusted"), Qt::CaseInsensitive) ? QStringLiteral("Workspace Untrusted")
                                                                         : QStringLiteral("Clean Blocked"),
          err, resolved);
    }
    return false;
  }
  const QString sysName = gridlock::core::BuildProfileManager::buildSystemName(spec.buildSystem);
  m_mw.activateBottomTab(m_state.chrome.buildDiagnosticsDock);
  m_state.chrome.buildDiagnosticsDock->startBuildCommand(spec, QStringLiteral("CLEANING [%1]").arg(sysName));
  m_mw.updateDebugToolbarState();
  m_mw.updateStatusTelemetry(m_state.debug.currentSeekOrPc, QStringLiteral("CLEANING [%1]").arg(sysName));
  return true;
}

bool MainWindowBuildLauncher::rebuildTargetWorkflow() {
  if (!m_state.chrome.buildDiagnosticsDock || !flushModifiedEditorsBeforeBuild()) return false;
  const auto ps = gridlock::core::ConfigManager::instance().loadProjectSettings();
  const auto prof = gridlock::core::BuildProfileManager::profileFromString(
      m_state.chrome.buildDiagnosticsDock->selectedProfile().isEmpty()
          ? ps.buildProfile
          : m_state.chrome.buildDiagnosticsDock->selectedProfile());
  const QString resolved = MainWindow::resolveWorkspacePath(m_mw.activeTargetSourcePath());
  QString err;
  const auto cleanSpec = gridlock::core::BuildProfileManager::cleanCommand(resolved, m_state.debug.activeWorkspaceDir,
                                                                           ps.buildDirectory, &err);
  if (cleanSpec.isEmpty()) {
    if (!err.isEmpty()) {
      m_mw.activateBottomTab(m_state.chrome.buildDiagnosticsDock);
      m_state.chrome.buildDiagnosticsDock->showStatusDiagnostic(
          err.contains(QStringLiteral("untrusted"), Qt::CaseInsensitive) ? QStringLiteral("Workspace Untrusted")
                                                                         : QStringLiteral("Rebuild Blocked"),
          err, resolved);
    }
    return false;
  }
  const auto buildSpec = gridlock::core::BuildProfileManager::buildCommand(resolved, m_state.debug.activeWorkspaceDir,
                                                                           prof, ps.buildDirectory, &err);
  if (buildSpec.isEmpty()) {
    if (!err.isEmpty()) {
      m_mw.activateBottomTab(m_state.chrome.buildDiagnosticsDock);
      m_state.chrome.buildDiagnosticsDock->showStatusDiagnostic(
          err.contains(QStringLiteral("untrusted"), Qt::CaseInsensitive) ? QStringLiteral("Workspace Untrusted")
                                                                         : QStringLiteral("Rebuild Blocked"),
          err, resolved);
    }
    return false;
  }
  const QString sysName = gridlock::core::BuildProfileManager::buildSystemName(buildSpec.buildSystem);
  m_mw.activateBottomTab(m_state.chrome.buildDiagnosticsDock);
  m_state.chrome.buildDiagnosticsDock->startBuildQueue({cleanSpec, buildSpec},
                                                       QStringLiteral("REBUILDING [%1]").arg(sysName));
  m_mw.updateDebugToolbarState();
  m_mw.updateStatusTelemetry(m_state.debug.currentSeekOrPc, QStringLiteral("BUILDING [%1]").arg(sysName));
  return true;
}

bool MainWindowBuildLauncher::reconfigureTargetWorkflow() {
  if (!m_state.chrome.buildDiagnosticsDock || !flushModifiedEditorsBeforeBuild()) return false;
  auto& cfg = gridlock::core::ConfigManager::instance();
  const QString wsRoot = !m_state.debug.activeWorkspaceDir.trimmed().isEmpty()
                             ? m_state.debug.activeWorkspaceDir
                             : (!cfg.workspacePath().trimmed().isEmpty() ? cfg.workspacePath() : QDir::currentPath());
  const auto ps = cfg.loadProjectSettings();
  if (m_state.chrome.buildDiagnosticsDock->selectedProfile().isEmpty() && !ps.buildProfile.isEmpty()) {
    m_state.chrome.buildDiagnosticsDock->setSelectedProfile(ps.buildProfile);
  }
  m_state.chrome.buildDiagnosticsDock->setWorkspaceContext(wsRoot, ps.buildDirectory);
  m_mw.activateBottomTab(m_state.chrome.buildDiagnosticsDock);
  const QString probe = (!m_state.debug.currentFile.trimmed().isEmpty())
                            ? MainWindow::resolveWorkspacePath(m_state.debug.currentFile)
                            : wsRoot;
  const QString overrideId = gridlock::core::ToolchainProjectDetector::loadWorkspaceSettings(wsRoot).buildSystemOverride;
  const auto match = gridlock::core::BuildSystemRegistry::instance().detectBest(probe, wsRoot, overrideId);
  const QString sysName =
      (match.matched && !match.displayName.isEmpty())
          ? match.displayName
          : gridlock::core::BuildProfileManager::buildSystemName(
                match.matched ? match.toolKind : gridlock::core::BuildToolKind::SingleFileMPI);
  const bool ok = m_state.chrome.buildDiagnosticsDock->reconfigureProject(probe);
  if (ok) m_mw.updateDebugToolbarState();
  m_mw.updateStatusTelemetry(m_state.debug.currentSeekOrPc,
                             ok ? QStringLiteral("RECONFIGURING [%1]").arg(sysName)
                                : QStringLiteral("RECONFIGURE UNAVAILABLE"));
  return ok;
}

}  // namespace gridlock::ui
