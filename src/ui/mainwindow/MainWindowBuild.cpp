/**
 * @file MainWindowBuild.cpp
 * @brief Target discovery, build-system pre-flight compilation, workspace switching, and process attachment.
 *
 * Implements tutorial/workspace path resolution, ELF executable scanning, on-demand `-g -O0`
 * compilation, Meson/CMake/Make/SingleFileMPI build/clean/rebuild orchestration, workspace
 * root switching, and local/remote process attachment workflows.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"

#include "../../core/hpc/dap/DapCoordinator.hpp"
#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../core/hpc/system/LocalSlurmBackend.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/project/BuildProfileManager.hpp"
#include "../../core/utils/WorkspaceGitBranchProbe.hpp"
#include "../docks/BuildDiagnosticsDockWidget.hpp"
#include "../docks/FindInFilesDockWidget.hpp"
#include "../docks/git/GitDockWidget.hpp"
#include "../docks/SymbolsDockWidget.hpp"
#include "../widgets/explorer/SpackManager.hpp"
#include "../../core/plugins/loader/PluginManager.hpp"
#include "../../core/lsp/ClangdLspClient.hpp"
#include "../../core/lsp/FortlsLspClient.hpp"
#include "../EditorTabManager.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"
#include "../dialogs/debugger/AttachProcessDialog.hpp"
#include "../dialogs/preferences/HpcSettingsPages.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../utils/FileDialogHelper.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../widgets/mpi/DifferentialGrid.hpp"
#include "../widgets/console/HpcConsoleWidget.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QDirIterator>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QTimer>
#include <QSet>
#include <QSettings>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QTabWidget>

#if defined(__unix__) || defined(__APPLE__)
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <utility>
#endif

namespace gridlock::ui {

bool validateTargetExecutableForLaunch(const QString& targetPath, bool wasJustCompiled, QString* errorOut);

/** @brief Resolves a matching sibling C/C++ source file (`<target>.cpp`, `.c`, `.cc`, `.cxx`) for an extensionless target path. */
QString findSiblingSourceFile(const QString& targetPath) {
    const QString trimmed = targetPath.trimmed();
    if (trimmed.isEmpty()) return QString();
    if (const QFileInfo fi(trimmed); (fi.exists() && fi.isDir()) || !fi.suffix().isEmpty()) return QString();
    for (const QString& ext : {QStringLiteral(".cpp"), QStringLiteral(".c"), QStringLiteral(".cc"),
                               QStringLiteral(".cxx"), QStringLiteral(".f90"), QStringLiteral(".F90"),
                               QStringLiteral(".s"), QStringLiteral(".S"), QStringLiteral(".asm")})
        if (const QFileInfo cand(trimmed + ext); cand.exists() && cand.isFile()) return !cand.canonicalFilePath().isEmpty() ? cand.canonicalFilePath() : cand.absoluteFilePath();
    return QString();
}

/** @brief Returns true when @p extLower is a non-code data, config, or documentation extension that must skip compilation. */
static bool isNonCodeDataExtension(const QString& extLower) {
    static const QSet<QString> kDataExts = {QStringLiteral("csv"), QStringLiteral("tsv"), QStringLiteral("txt"), QStringLiteral("md"), QStringLiteral("json"), QStringLiteral("toml"), QStringLiteral("xml"), QStringLiteral("log")};
    return kDataExts.contains(extLower);
}

/** @brief Returns true when @p extLower is a single-file C/C++/Fortran/Assembly source extension supported by on-demand compilation. */
static bool isCompilableCxxSource(const QString& extLower) {
    return gridlock::core::BuildProfileManager::isCompilableSourceExt(extLower);
}

static bool isFortranSourceExt(const QString& extLower) {
    return gridlock::core::BuildProfileManager::isFortranSourceExt(extLower);
}

/** @brief Builds a cache stamp `absPath|mtimeMs|size|curFile` to skip redundant `loadBinaryTarget()` reloads. */
static QString makeBinaryStamp(const QString& binPath, const QString& curFile) {
    const QFileInfo fi(binPath);
    return QStringLiteral("%1|%2|%3|%4").arg(fi.absoluteFilePath()).arg(fi.lastModified().toMSecsSinceEpoch()).arg(fi.size()).arg(curFile);
}

/** @brief Resolves a tutorial target name or relative path across local and AppImage share directories. */
QString resolveTutorialTarget(const QString& target) {
    QString rel = target.trimmed();
    if (rel.isEmpty()) return QString();
    if (!rel.endsWith(QStringLiteral(".cpp")) && !rel.contains(QLatin1Char('/'))) rel = QStringLiteral("tutorial/") + rel + QStringLiteral(".cpp");
    else if (!rel.startsWith(QStringLiteral("tutorial/")) && !rel.startsWith(QLatin1Char('/'))) rel = QStringLiteral("tutorial/") + rel;
    auto canonOrAbs = [](const QString& p) { const QFileInfo fi(p); return !fi.canonicalFilePath().isEmpty() ? fi.canonicalFilePath() : fi.absoluteFilePath(); };
    for (const QString& cand : {rel, rel + QStringLiteral(".cpp"), QStringLiteral("../") + rel, QStringLiteral("../") + rel + QStringLiteral(".cpp")})
        if (QFileInfo::exists(cand)) return canonOrAbs(cand);
    const QString envAppDir = qEnvironmentVariable("APPDIR");
    if (!envAppDir.isEmpty()) {
        if (const QString s = envAppDir + QStringLiteral("/usr/share/gridlock/") + rel; QFileInfo::exists(s)) return canonOrAbs(s);
        if (const QString d = envAppDir + QStringLiteral("/") + rel; QFileInfo::exists(d)) return canonOrAbs(d);
    }
    const QString appDirPath = QCoreApplication::applicationDirPath(), shareCand = appDirPath + QStringLiteral("/../share/gridlock/") + rel;
    if (QFileInfo::exists(shareCand)) return canonOrAbs(shareCand);
    if (const QString localCand = appDirPath + QStringLiteral("/") + rel; QFileInfo::exists(localCand)) return canonOrAbs(localCand);
    return !envAppDir.isEmpty() ? (envAppDir + QStringLiteral("/usr/share/gridlock/") + rel) : shareCand;
}

/** @brief Ensures a writable execution path for tutorial targets in read-only AppImage environments. */
QString MainWindow::ensureWritableTutorialBinaryPath(const QString& sourcePath) {
    if (sourcePath.isEmpty()) return QString();
    const QFileInfo srcInfo(sourcePath);
    const QString baseName = srcInfo.completeBaseName(), companionBin = srcInfo.dir().filePath(baseName);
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
            (!QFileInfo::exists(targetBin) || QFileInfo(targetBin).lastModified() < QFileInfo(companionBin).lastModified())) {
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

/** @brief Resolves a relative or absolute workspace file path across current and parent directories. */
QString MainWindow::resolveWorkspacePath(const QString& rawPath) {
    const QString trimmed = rawPath.trimmed();
    if (trimmed.isEmpty()) return QString();
    if (QFileInfo::exists(trimmed)) { const QFileInfo fi(trimmed); return !fi.canonicalFilePath().isEmpty() ? fi.canonicalFilePath() : fi.absoluteFilePath(); }
    const QString parentCandidate = QStringLiteral("../") + trimmed;
    if (QFileInfo::exists(parentCandidate)) { const QFileInfo fi(parentCandidate); return !fi.canonicalFilePath().isEmpty() ? fi.canonicalFilePath() : fi.absoluteFilePath(); }
    if (QFileInfo(trimmed).suffix().isEmpty() && (!findSiblingSourceFile(trimmed).isEmpty() || !findSiblingSourceFile(parentCandidate).isEmpty()))
        return QFileInfo(!findSiblingSourceFile(trimmed).isEmpty() ? trimmed : parentCandidate).absoluteFilePath();
    return QFileInfo(trimmed).absoluteFilePath();
}

/** @brief Checks whether @p filePath is a runnable 64/32-bit ELF `ET_EXEC`/`ET_DYN` binary. */
bool isRunnableElfExecutable(const QString& filePath) {
    const QFileInfo fi(filePath);
    if (!fi.exists() || !fi.isFile() || !fi.isExecutable() || fi.size() < 64) return false;
    const QString abs = fi.absoluteFilePath(), name = fi.fileName();
    if (abs.contains(QStringLiteral("/CMakeFiles/")) || abs.contains(QStringLiteral("/meson-private/")) || abs.contains(QStringLiteral(".p/")) || abs.contains(QStringLiteral(".dir/"))) return false;
    if (name.endsWith(QStringLiteral(".so")) || name.contains(QStringLiteral(".so.")) || name.endsWith(QStringLiteral(".o")) || name.endsWith(QStringLiteral(".a")) ||
        name.endsWith(QStringLiteral(".lo")) || name.contains(QStringLiteral("sanitycheck"), Qt::CaseInsensitive) || name.contains(QStringLiteral("CompilerId"), Qt::CaseInsensitive)) return false;
    QFile f(abs);
    if (!f.open(QIODevice::ReadOnly)) return false;
    const QByteArray hdr = f.read(20);
    if (hdr.size() < 20 || hdr[0] != '\x7f' || hdr[1] != 'E' || hdr[2] != 'L' || hdr[3] != 'F') return false;
    const auto eType = static_cast<uint16_t>(static_cast<uint8_t>(hdr[16]) | (static_cast<uint16_t>(static_cast<uint8_t>(hdr[17])) << 8U));
    return eType == 2U || eType == 3U;
}

/** @brief Scans @p rootDir and common build/source subdirectories for runnable ELF binaries and C/C++/Fortran entry sources. */
void discoverWorkspaceTargets(const QString& rootDir, QStringList* outElfs, QStringList* outMainSources) {
    static const QRegularExpression mainRe(QStringLiteral("\\bmain\\s*\\("));
    static const QRegularExpression fortranProgRe(QStringLiteral("^\\s*program\\s+[A-Za-z_][A-Za-z0-9_]*"),
                                                  QRegularExpression::CaseInsensitiveOption | QRegularExpression::MultilineOption);
    const QString cleanRoot = QDir::cleanPath(rootDir);
    if (cleanRoot == QDir::cleanPath(QDir::tempPath()) || cleanRoot == QStringLiteral("/tmp")) {
        return;
    }
    QList<std::pair<QString, int>> queue = {{rootDir, 0}};
    for (const QString& sub : {QStringLiteral("build_meson"), QStringLiteral("build_cmake"), QStringLiteral("builddir"), QStringLiteral("build"), QStringLiteral("bin"), QStringLiteral("src")})
        if (const QString cand = QDir(rootDir).filePath(sub); QDir(cand).exists()) queue.append({cand, 1});
    QSet<QString> visitedDirs, seenElfs, seenSrcs;
    while (!queue.isEmpty()) {
        const auto [curPath, depth] = queue.takeFirst();
        const QFileInfo curInfo(curPath);
        const QString canonDir = !curInfo.canonicalFilePath().isEmpty() ? curInfo.canonicalFilePath() : curInfo.absoluteFilePath();
        if (visitedDirs.contains(canonDir)) continue;
        visitedDirs.insert(canonDir);
        const QDir dir(canonDir);
        const bool inBuildSubtree = canonDir != rootDir && QFileInfo(canonDir).fileName().startsWith(QStringLiteral("build"), Qt::CaseInsensitive);
        for (const QFileInfo& entry : dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot, QDir::Name)) {
            const QString canonFile = !entry.canonicalFilePath().isEmpty() ? entry.canonicalFilePath() : entry.absoluteFilePath();
            if (outElfs && !seenElfs.contains(canonFile) && isRunnableElfExecutable(canonFile)) {
                seenElfs.insert(canonFile); outElfs->append(canonFile);
            } else if (outMainSources && !inBuildSubtree && !seenSrcs.contains(canonFile)) {
                const QString ext = entry.suffix().toLower();
                const bool isCxx = (ext == QStringLiteral("cpp") || ext == QStringLiteral("cc") || ext == QStringLiteral("cxx") || ext == QStringLiteral("c"));
                const bool isFort = isFortranSourceExt(ext);
                if ((isCxx || isFort) && entry.size() <= 524288) {
                    QFile sf(canonFile);
                    if (sf.open(QIODevice::ReadOnly | QIODevice::Text)) {
                        const QString head = QString::fromUtf8(sf.read(65536));
                        if ((isCxx && head.contains(mainRe)) || (isFort && head.contains(fortranProgRe))) {
                            seenSrcs.insert(canonFile); outMainSources->append(canonFile);
                        }
                    }
                }
            }
        }
        if (depth >= 4) continue;
        for (const QFileInfo& subDir : dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
            const QString dn = subDir.fileName();
            if (dn.startsWith(QLatin1Char('.')) || dn == QStringLiteral("CMakeFiles") || dn == QStringLiteral("meson-private") ||
                dn == QStringLiteral("Testing") || dn.endsWith(QStringLiteral(".p")) || dn.endsWith(QStringLiteral(".dir"))) continue;
            queue.append({subDir.absoluteFilePath(), depth + 1});
        }
    }
}

/** @brief Returns the resolved source file path for the currently active target. */
QString MainWindow::activeTargetSourcePath() const {
    const QString trimmedCur = m_state->debug.currentFile.trimmed();
    const bool isVirtualOrScript = trimmedCur.startsWith(QStringLiteral("playground://")) ||
                                   trimmedCur.startsWith(QStringLiteral("gridlock://")) ||
                                   trimmedCur.endsWith(QStringLiteral(".lua"), Qt::CaseInsensitive);
    if (!trimmedCur.isEmpty() && !isVirtualOrScript) {
        const QString resolvedCur = resolveWorkspacePath(trimmedCur), sib = findSiblingSourceFile(resolvedCur);
        return !sib.isEmpty() ? sib : resolvedCur;
    }
    if (m_state->chrome.targetSelector) {
        if (const QString selData = m_state->chrome.targetSelector->currentData().toString(); !selData.isEmpty() && selData != QStringLiteral("__open_binary__")) {
            const QString resolvedSel = resolveWorkspacePath(selData);
            if (const QString sib = findSiblingSourceFile(resolvedSel); !sib.isEmpty()) return sib;
            if (!isRunnableElfExecutable(resolvedSel)) return resolvedSel;
        }
    }
    return !m_state->debug.activeWorkspaceDir.isEmpty() ? m_state->debug.activeWorkspaceDir : resolveWorkspacePath(QStringLiteral("tutorial/inspection_demo.cpp"));
}

/** @brief Returns the resolved output executable binary path for the currently active target. */
QString MainWindow::activeTargetBinaryPath() const {
    if (m_state->chrome.targetSelector)
        if (const QString selData = m_state->chrome.targetSelector->currentData().toString(); !selData.isEmpty() && selData != QStringLiteral("__open_binary__"))
            if (const QString resolvedSel = resolveWorkspacePath(selData); isRunnableElfExecutable(resolvedSel)) return resolvedSel;
    const QString srcPath = activeTargetSourcePath();
    if (srcPath.isEmpty()) return m_state->debug.loadedBinaryPath;
    const QFileInfo srcInfo(srcPath);
    if (srcInfo.isDir()) return !m_state->debug.loadedBinaryPath.isEmpty() ? m_state->debug.loadedBinaryPath : srcInfo.absoluteFilePath();
    return isCompilableCxxSource(srcInfo.suffix().toLower()) ? ensureWritableTutorialBinaryPath(srcInfo.absoluteFilePath()) : srcInfo.absoluteFilePath();
}

/** @brief Saves all modified primary and split editor tabs to disk prior to compilation. */
bool MainWindow::flushModifiedEditorsBeforeBuild() {
    if (!m_state->chrome.editorTabManager || !m_state->chrome.editorTabManager->hasModifiedDiskTabs()) return true;
    (void)m_state->chrome.editorTabManager->saveAllModifiedTabs();
    if (!m_state->chrome.editorTabManager->hasModifiedDiskTabs()) return true;
    const QString msg = QStringLiteral("[Build Aborted] Failed to save modified editor buffer(s) before compilation (untitled or read-only).");
    appendProgramOutput(-1, msg, true); flushProgramOutputBatch();
    if (m_state->chrome.gdbConsoleWidget) m_state->chrome.gdbConsoleWidget->appendDebuggerConsoleOutput(-1, msg, true);
    updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("BUILD ABORTED"));
    return false;
}

/** @brief Compiles the active C/C++ MPI target asynchronously via BuildDiagnosticsDockWidget and invokes @p onComplete on finish. */
void MainWindow::ensureTargetBinaryCompiledAsync(std::function<void(bool)> onComplete) {
    auto finish = [cb = std::move(onComplete)](bool ok) { if (cb) cb(ok); };
    if (!flushModifiedEditorsBeforeBuild()) { finish(false); return; }
    m_state->debug.previewFixtureOnly = false; m_state->debug.useRealBinaryTarget = true;
    QString srcPath = activeTargetSourcePath(), binPath = activeTargetBinaryPath();
    const QString binSibling = findSiblingSourceFile(binPath);
    if (!binSibling.isEmpty()) srcPath = binSibling;
    auto abortLaunch = [this](const QString& msg, const QString& badge) {
        appendProgramOutput(-1, msg, true); flushProgramOutputBatch();
        if (m_state->chrome.gdbConsoleWidget) m_state->chrome.gdbConsoleWidget->appendDebuggerConsoleOutput(-1, msg, true);
        if (auto* po = findChild<QWidget*>(QStringLiteral("ProgramOutputDock"))) activateBottomTab(po);
        updateStatusTelemetry(m_state->debug.currentSeekOrPc, badge); updateDebugToolbarState();
    };
    auto abortBuild = [this](const QString& msg, const QString& badge) {
        appendProgramOutput(-1, msg, true); flushProgramOutputBatch();
        if (m_state->chrome.gdbConsoleWidget) m_state->chrome.gdbConsoleWidget->appendDebuggerConsoleOutput(-1, msg, true);
        if (m_state->chrome.buildDiagnosticsDock) activateBottomTab(m_state->chrome.buildDiagnosticsDock);
        updateStatusTelemetry(m_state->debug.currentSeekOrPc, badge); updateDebugToolbarState();
    };
    auto finalizeTarget = [this, binPath, abortLaunch](bool compiled) -> bool {
        if (QString execErr; !validateTargetExecutableForLaunch(binPath, compiled, &execErr)) {
            abortLaunch(QStringLiteral("[Launch Aborted] %1").arg(execErr), QStringLiteral("LAUNCH FAILED"));
            return false;
        }
        const QString absBinPath = QFileInfo(binPath).absoluteFilePath(), stamp = makeBinaryStamp(binPath, m_state->debug.currentFile);
        if (compiled || !m_state->debug.elfInspector || !m_state->debug.elfInspector->isValid() || m_state->debug.loadedBinaryPath != absBinPath || property("gl_bin_stamp").toString() != stamp) {
            if (!loadBinaryTarget(binPath)) return false;
            setProperty("gl_bin_stamp", stamp); rebuildDynamicSourceLineMap();
        } else if (m_state->debug.dynamicLineToAddress.empty() && !m_state->debug.currentFile.isEmpty()) {
            rebuildDynamicSourceLineMap();
        }
        return true;
    };
    if (binPath.isEmpty()) { abortLaunch(QStringLiteral("[Launch Aborted] No runnable target binary is selected."), QStringLiteral("LAUNCH FAILED")); finish(false); return; }
    const QFileInfo srcInfo(srcPath), binInfo(binPath);
    const QString srcExt = srcInfo.suffix().toLower();
    const bool directElfSelected = binSibling.isEmpty() && m_state->chrome.targetSelector && resolveWorkspacePath(m_state->chrome.targetSelector->currentData().toString()) == binInfo.absoluteFilePath() && isRunnableElfExecutable(binPath);
    const bool compilableSrc = !directElfSelected && !srcPath.isEmpty() && srcInfo.exists() && srcInfo.isFile() && !isNonCodeDataExtension(srcExt) && isCompilableCxxSource(srcExt);

    // Check if an active Meson/CMake/Make project build should run before launching (missing or stale binary).
    const QString wsRoot = !m_state->debug.activeWorkspaceDir.trimmed().isEmpty()
                               ? m_state->debug.activeWorkspaceDir
                               : gridlock::core::ConfigManager::instance().workspacePath();
    const auto projSettings = gridlock::core::ConfigManager::instance().loadProjectSettings();
    const QString buildProbe = !srcPath.isEmpty() ? srcPath : binPath;
    const auto detectedSys = !wsRoot.trimmed().isEmpty()
                                 ? gridlock::core::BuildProfileManager::detectBuildSystem(buildProbe, wsRoot)
                                 : gridlock::core::BuildToolKind::SingleFileMPI;
    const bool isProjectBuildSys = (detectedSys == gridlock::core::BuildToolKind::Meson ||
                                    detectedSys == gridlock::core::BuildToolKind::CMake ||
                                    detectedSys == gridlock::core::BuildToolKind::Make);
    const QString wsClean = wsRoot.trimmed().isEmpty() ? QString() : QDir(wsRoot).absolutePath();
    const bool binInsideWs = !wsClean.isEmpty() && binInfo.absoluteFilePath().startsWith(wsClean + QLatin1Char('/'));
    const bool useProjectBuild = isProjectBuildSys && binInsideWs && binSibling.isEmpty();

    auto hasNewerProjectSource = [](const QString& rootDir, const QDateTime& binMtime) -> bool {
        if (rootDir.isEmpty() || !binMtime.isValid()) return true;
        static const QSet<QString> kSkipDirs = {
            QStringLiteral(".git"), QStringLiteral(".gridlock"), QStringLiteral("external"),
            QStringLiteral("subprojects"), QStringLiteral("node_modules"), QStringLiteral("graphify-out")};
        static const QSet<QString> kSrcExts = {
            QStringLiteral("c"), QStringLiteral("cc"), QStringLiteral("cpp"), QStringLiteral("cxx"),
            QStringLiteral("h"), QStringLiteral("hh"), QStringLiteral("hpp"), QStringLiteral("hxx"),
            QStringLiteral("f"), QStringLiteral("f90"), QStringLiteral("f95"), QStringLiteral("f03"),
            QStringLiteral("s"), QStringLiteral("asm"), QStringLiteral("cu")};
        QStringList queue{rootDir};
        int inspected = 0;
        while (!queue.isEmpty() && inspected < 2000) {
            const QDir dir(queue.takeFirst());
            const auto entries = dir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
            for (const QFileInfo& fi : entries) {
                if (fi.isDir()) {
                    const QString dn = fi.fileName();
                    if (!kSkipDirs.contains(dn) && !dn.startsWith(QStringLiteral("build"))) queue.append(fi.absoluteFilePath());
                    continue;
                }
                ++inspected;
                const QString ext = fi.suffix().toLower();
                const QString fn = fi.fileName();
                if ((kSrcExts.contains(ext) || fn == QLatin1String("meson.build") ||
                     fn == QLatin1String("CMakeLists.txt") || fn == QLatin1String("Makefile")) &&
                    fi.lastModified() > binMtime) {
                    return true;
                }
            }
        }
        return false;
    };

    const bool needProjectBuild = useProjectBuild &&
                                  (!binInfo.exists() || !binInfo.isFile() || !binInfo.isExecutable() ||
                                   hasNewerProjectSource(wsClean, binInfo.lastModified()));
    const bool needCompile = !needProjectBuild && compilableSrc &&
                             (!binInfo.exists() || !binInfo.isFile() || binInfo.lastModified() < srcInfo.lastModified() || !binInfo.isExecutable());
    if (!needProjectBuild && !needCompile) { finish(finalizeTarget(false)); return; }
    if (binInfo.exists() && binInfo.isDir()) { abortLaunch(QStringLiteral("[Launch Aborted] Target is a directory: %1").arg(binInfo.absoluteFilePath()), QStringLiteral("LAUNCH FAILED")); finish(false); return; }

    if (!m_state->chrome.buildDiagnosticsDock) {
        abortBuild(QStringLiteral("[Build Failed] Build diagnostics runner is unavailable."), QStringLiteral("BUILD FAILED"));
        finish(false);
        return;
    }
    if (m_state->chrome.buildDiagnosticsDock->isBuildRunning()) {
        abortBuild(QStringLiteral("[Build Busy] A target compilation is already in progress."), QStringLiteral("COMPILING..."));
        finish(false);
        return;
    }

    gridlock::core::BuildCommandSpec spec;
    QString buildLabel = QStringLiteral("COMPILING...");
    QString compiler = QStringLiteral("build");
    int timeoutMs = 15000;
    if (needProjectBuild) {
        const QString profName = m_state->chrome.buildDiagnosticsDock->selectedProfile().isEmpty()
                                     ? projSettings.buildProfile
                                     : m_state->chrome.buildDiagnosticsDock->selectedProfile();
        const auto prof = gridlock::core::BuildProfileManager::profileFromString(profName);
        spec = gridlock::core::BuildProfileManager::buildCommand(buildProbe, wsClean, prof, projSettings.buildDirectory);
        if (spec.program.isEmpty() && spec.shellCommand.isEmpty()) {
            finish(finalizeTarget(false));
            return;
        }
        compiler = spec.program.isEmpty() ? gridlock::core::BuildProfileManager::buildSystemName(spec.buildSystem) : spec.program;
        buildLabel = QStringLiteral("BUILDING [%1]").arg(gridlock::core::BuildProfileManager::buildSystemName(spec.buildSystem));
        timeoutMs = 60000;
    } else {
        const bool isAsmFile = gridlock::core::BuildProfileManager::isAssemblySourceExt(srcExt);
        const bool isCFile = srcExt == QStringLiteral("c"), isFort = isFortranSourceExt(srcExt);
        const bool asmUsesMpi = isAsmFile && gridlock::core::BuildProfileManager::assemblySourceUsesMpi(srcPath);
        const bool asmStartOnly = isAsmFile && gridlock::core::BuildProfileManager::assemblySourceDefinesStartWithoutMain(srcPath);
        using SrcLang = gridlock::core::BuildProfileManager::SourceLanguage;
        compiler = gridlock::core::BuildProfileManager::resolveCompilerExecutable(
            isAsmFile ? (asmUsesMpi ? SrcLang::C : SrcLang::Assembly)
                      : (isFort ? SrcLang::Fortran : (isCFile ? SrcLang::C : SrcLang::Cxx)));
        if (compiler.isEmpty()) {
            const QString expectedCc = isAsmFile
                                           ? (asmUsesMpi ? QStringLiteral("mpicc/gcc") : QStringLiteral("gcc/clang"))
                                           : (isFort ? QStringLiteral("mpifort/gfortran")
                                                     : (isCFile ? QStringLiteral("mpicc/gcc") : QStringLiteral("mpicxx/g++")));
            const QString errMsg = QStringLiteral("[Build Failed] No compiler (%1) found in PATH.").arg(expectedCc);
            if (m_state->chrome.buildDiagnosticsDock) m_state->chrome.buildDiagnosticsDock->showStatusDiagnostic(QStringLiteral("Compiler Missing"), errMsg, srcPath);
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
        const QString flagsSummary = spec.arguments.join(QLatin1Char(' '));
        spec.arguments << srcPath << QStringLiteral("-o") << binPath;
        spec.workingDirectory = srcInfo.absolutePath();
        spec.shellCommand = QStringLiteral("%1 %2 \"%3\" -o \"%4\"").arg(compiler, flagsSummary, srcPath, binPath);
    }

    auto completed = std::make_shared<bool>(false);
    auto timedOut = std::make_shared<bool>(false);
    auto connPtr = std::make_shared<QMetaObject::Connection>();
    auto* timeoutTimer = new QTimer(this);
    timeoutTimer->setSingleShot(true);
    timeoutTimer->setInterval(timeoutMs);
    const QPointer<MainWindow> self(this);

    auto settle = [self, timeoutTimer, connPtr, completed, timedOut, compiler, srcPath, binPath, abortBuild, finalizeTarget, finish](bool ok, int exitCode) mutable {
        if (*completed) return;
        *completed = true;
        if (*connPtr) QObject::disconnect(*connPtr);
        timeoutTimer->stop();
        timeoutTimer->deleteLater();
        if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing) { finish(false); return; }
        if (*timedOut || !ok) {
            const int code = *timedOut ? -1 : exitCode;
            const QString diag = self->m_state->chrome.buildDiagnosticsDock ? self->m_state->chrome.buildDiagnosticsDock->rawLogText().trimmed() : QString();
            const QString detail = *timedOut ? QStringLiteral("Build timed out.") : diag;
            abortBuild(QStringLiteral("[Build Failed (exit %1)] %2 \"%3\" -> \"%4\"\n%5").arg(code).arg(compiler, srcPath, binPath, detail), QStringLiteral("BUILD FAILED"));
            finish(false);
            return;
        }
        if (QFileInfo::exists(binPath)) {
            QFile::setPermissions(binPath, QFile::permissions(binPath) | QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadGroup | QFile::ExeGroup | QFile::ReadOther | QFile::ExeOther);
        }
        finish(finalizeTarget(true));
    };

    *connPtr = connect(m_state->chrome.buildDiagnosticsDock, &BuildDiagnosticsDockWidget::buildFinished, this,
                       [settle](bool ok, int exitCode, const gridlock::core::BuildCommandSpec&) mutable {
                           settle(ok, exitCode);
                       });
    connect(timeoutTimer, &QTimer::timeout, this, [self, timedOut, settle]() mutable {
        *timedOut = true;
        if (self && self->m_state->chrome.buildDiagnosticsDock) self->m_state->chrome.buildDiagnosticsDock->cancelBuild();
        settle(false, -1);
    });

    activateBottomTab(m_state->chrome.buildDiagnosticsDock);
    updateStatusTelemetry(m_state->debug.currentSeekOrPc, buildLabel);
    timeoutTimer->start();
    m_state->chrome.buildDiagnosticsDock->startBuildCommand(spec, buildLabel);
    updateDebugToolbarState();
}

/** @brief Compiles the active C/C++ MPI target on-demand while keeping the Qt event loop responsive. */
bool MainWindow::ensureTargetBinaryCompiled() {
    if (m_state->chrome.buildDiagnosticsDock && m_state->chrome.buildDiagnosticsDock->isBuildRunning()) return false;
    struct SyncCompileState {
        bool finished = false;
        bool result = false;
        QPointer<QEventLoop> loop;
    };
    auto state = std::make_shared<SyncCompileState>();
    QEventLoop loop;
    state->loop = &loop;
    QMetaObject::Connection destroyConn = connect(this, &QObject::destroyed, &loop, &QEventLoop::quit);
    QMetaObject::Connection quitConn =
        qApp ? connect(qApp, &QCoreApplication::aboutToQuit, &loop, &QEventLoop::quit) : QMetaObject::Connection{};
    const QPointer<MainWindow> self(this);
    m_state->debug.activeCompileLoop = &loop;
    ensureTargetBinaryCompiledAsync([state](bool ok) {
        state->result = ok;
        state->finished = true;
        if (state->loop && state->loop->isRunning()) state->loop->quit();
    });
    if (!state->finished) loop.exec();
    if (self && self->m_state->debug.activeCompileLoop == &loop) self->m_state->debug.activeCompileLoop.clear();
    if (self && !self->m_state->debug.isShuttingDown && !self->m_state->debug.isClosing) self->updateDebugToolbarState();
    disconnect(destroyConn);
    if (quitConn) disconnect(quitConn);
    if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing) {
        if (self && !state->finished && self->m_state->chrome.buildDiagnosticsDock) self->m_state->chrome.buildDiagnosticsDock->cancelBuild();
        return false;
    }
    if (!state->finished && self->m_state->chrome.buildDiagnosticsDock) {
        self->m_state->chrome.buildDiagnosticsDock->cancelBuild();
        return false;
    }
    return state->result;
}

/** @brief Selects an active target in `#toolbarTargetSelector` by name or path and loads its real ELF + DWARF info. */
bool MainWindow::selectTargetByName(const QString& targetName) {
    m_state->debug.previewFixtureOnly = false; const QString query = targetName.trimmed();
    if (query.isEmpty() || !m_state->chrome.targetSelector) return false;
    int matchedIdx = -1;
    for (int i = 0; i < m_state->chrome.targetSelector->count(); ++i) {
        const QString data = m_state->chrome.targetSelector->itemData(i).toString();
        if (data == QStringLiteral("__open_binary__")) continue;
        if (data == query || m_state->chrome.targetSelector->itemText(i).compare(query, Qt::CaseInsensitive) == 0 ||
            QFileInfo(data).fileName().compare(query, Qt::CaseInsensitive) == 0) {
            matchedIdx = i;
            break;
        }
    }
    if (matchedIdx < 0) {
        for (int i = 0; i < m_state->chrome.targetSelector->count(); ++i) {
            if (const QString data = m_state->chrome.targetSelector->itemData(i).toString();
                data != QStringLiteral("__open_binary__") &&
                (m_state->chrome.targetSelector->itemText(i).contains(query, Qt::CaseInsensitive) || data.contains(query, Qt::CaseInsensitive))) {
                matchedIdx = i;
                break;
            }
        }
    }
    if (matchedIdx < 0) return false;
    if (m_state->chrome.targetSelector->currentIndex() != matchedIdx) { m_state->chrome.targetSelector->blockSignals(true); m_state->chrome.targetSelector->setCurrentIndex(matchedIdx); m_state->chrome.targetSelector->blockSignals(false); }
    m_state->chrome.targetSelector->setProperty("gl_confirmed_idx", matchedIdx);
    const QString resolvedPath = resolveWorkspacePath(m_state->chrome.targetSelector->itemData(matchedIdx).toString());
    m_state->chrome.targetSelector->setToolTip(tr("Active Target: %1\nPath: %2").arg(m_state->chrome.targetSelector->itemText(matchedIdx), resolvedPath));
    if (QFileInfo(resolvedPath).isDir()) { m_state->debug.currentFile.clear(); m_state->debug.loadedBinaryPath.clear(); setProperty("gl_bin_stamp", QVariant()); if (m_state->debug.debugSessionActive) stopTargetWorkflow(); return true; }
    if (m_state->chrome.disassemblyView) for (uint64_t oldBp : m_state->chrome.disassemblyView->bookmarkedAddresses()) m_state->chrome.disassemblyView->toggleBookmark(oldBp);
    const QPointer<MainWindow> selfGuard(this);
    if (const QString sib = findSiblingSourceFile(resolvedPath); !sib.isEmpty()) {
        m_state->debug.currentFile = sib; loadSourceFile(sib); ensureTargetBinaryCompiled();
        if (!selfGuard || selfGuard->m_state->debug.isShuttingDown || selfGuard->m_state->debug.isClosing) return false;
    } else if (isRunnableElfExecutable(resolvedPath)) {
        m_state->debug.useRealBinaryTarget = true;
        const QString absResolved = QFileInfo(resolvedPath).absoluteFilePath(), stamp = makeBinaryStamp(resolvedPath, m_state->debug.currentFile);
        if (!m_state->debug.elfInspector || !m_state->debug.elfInspector->isValid() || m_state->debug.loadedBinaryPath != absResolved || property("gl_bin_stamp").toString() != stamp)
            if (loadBinaryTarget(resolvedPath)) setProperty("gl_bin_stamp", stamp);
    } else {
        m_state->debug.currentFile = resolvedPath;
        QFile probe(resolvedPath);
        if (!(probe.open(QIODevice::ReadOnly) && probe.read(4) == QByteArrayLiteral("\x7f""ELF")) && QFileInfo(resolvedPath).isFile()) loadSourceFile(resolvedPath);
        static const QStringList kCompilableExts = {QStringLiteral("c"), QStringLiteral("cc"), QStringLiteral("cpp"), QStringLiteral("cxx"), QStringLiteral("cu"), QStringLiteral("f"), QStringLiteral("f90"), QStringLiteral("f95"), QStringLiteral("s"), QStringLiteral("asm")};
        if (kCompilableExts.contains(QFileInfo(resolvedPath).suffix().toLower())) {
            ensureTargetBinaryCompiled();
            if (!selfGuard || selfGuard->m_state->debug.isShuttingDown || selfGuard->m_state->debug.isClosing) return false;
        }
    }
    if (SourceCodeView* sv = sourceCodeView())
        for (int bpLine : sv->breakpoints())
            if (const uint64_t addr = sourceLineToAddress(bpLine); m_state->chrome.disassemblyView && addr != 0ULL && !m_state->chrome.disassemblyView->isBookmarked(addr)) m_state->chrome.disassemblyView->toggleBookmark(addr);
    if (m_state->debug.debugSessionActive) stopTargetWorkflow();
    return true;
}

/** @brief Atomically switches the active workspace directory, re-roots `ProjectExplorerWidget`, and discovers targets. */
bool MainWindow::switchWorkspaceDirectory(const QString& dirPath) {
    if (m_state->debug.switchingWorkspace || dirPath.trimmed().isEmpty()) return false;
    const QFileInfo rawInfo(dirPath.trimmed());
    QDir dir = rawInfo.exists() ? (rawInfo.isDir() ? QDir(rawInfo.absoluteFilePath()) : rawInfo.dir())
                                : (rawInfo.fileName().endsWith(QStringLiteral(".toml"), Qt::CaseInsensitive) ? rawInfo.dir() : QDir(rawInfo.absoluteFilePath()));
    if (dir.dirName() == QStringLiteral(".gridlock")) dir.cdUp();
    if (!dir.exists()) return false;
    const QFileInfo dirInfo(dir.absolutePath());
    const QString resolvedDir = !dirInfo.canonicalFilePath().isEmpty() ? dirInfo.canonicalFilePath() : QDir::cleanPath(dirInfo.absoluteFilePath());
    if (m_state->chrome.editorTabManager && !m_state->chrome.editorTabManager->confirmCloseAllModifiedTabs()) return false;
    struct ReentrancyGuard { bool& flag; ~ReentrancyGuard() { flag = false; } } guard{m_state->debug.switchingWorkspace};
    m_state->debug.switchingWorkspace = true; m_state->debug.sessionRestoredEmptyBps = false;
    if (!m_state->debug.activeWorkspaceDir.isEmpty()) {
        const QString outSession = !m_state->debug.activeSessionFilePath.isEmpty()
                                       ? m_state->debug.activeSessionFilePath
                                       : QDir(m_state->debug.activeWorkspaceDir).filePath(QStringLiteral(".gridlock/workspace.toml"));
        const QFileInfo outInfo(outSession);
        if (!outInfo.exists() || outInfo.isWritable()) saveSession(false);
    }
    if (m_state->debug.debugSessionActive) stopTargetWorkflow();
    if (m_state->chrome.editorTabManager) m_state->chrome.editorTabManager->clearInlineVariableValues();
    clearAllInspectionDocks(m_state->chrome.variablesDockWidget, m_state->chrome.registerView, m_state->chrome.callStackDockWidget, m_state->chrome.mpiDiagnosticsWidget, networkLog(), m_state->chrome.memView, m_state->chrome.differentialGrid);
    m_state->debug.cachedStackFrames.clear(); m_state->debug.cachedThreads.clear(); m_state->debug.selectedFrameLevel.clear();
    m_state->debug.previewFixtureOnly = false; m_state->debug.useRealBinaryTarget = false; setElfInspector(nullptr); m_state->debug.loadedBinaryPath.clear(); setProperty("gl_bin_stamp", QVariant());
    if (m_state->chrome.differentialGrid) m_state->chrome.differentialGrid->clearWatches();
    if (m_state->chrome.editorTabManager && (m_state->debug.currentFile.isEmpty() || !m_state->debug.currentFile.startsWith(resolvedDir + QLatin1Char('/')))) { m_state->chrome.editorTabManager->clearAllTabs(); m_state->debug.currentFile.clear(); }
    m_state->debug.activeWorkspaceDir = resolvedDir; m_state->debug.activeSessionFilePath = QDir(resolvedDir).filePath(QStringLiteral(".gridlock/workspace.toml"));
    syncVcsStatusConfig();
    if (m_state->chrome.gitBranchProbe) m_state->chrome.gitBranchProbe->setWorkspaceRoot(m_state->debug.activeWorkspaceDir);
    if (m_state->chrome.findInFilesDock) m_state->chrome.findInFilesDock->setWorkspaceRoot(resolvedDir);
    if (m_state->chrome.gitDockWidget) m_state->chrome.gitDockWidget->setRepositoryRoot(resolvedDir);
    refreshVcsMenuActionStates();
    gridlock::core::ClangdLspClient::instance().setWorkspaceRoot(resolvedDir);
    gridlock::core::FortlsLspClient::instance().setWorkspaceRoot(resolvedDir);
    if (m_state->chrome.projectExplorerWidget && (m_state->chrome.projectExplorerWidget->rootPath() != resolvedDir || m_state->chrome.projectExplorerWidget->isSymbolsMode() || m_state->chrome.projectExplorerWidget->isStringsMode()))
        m_state->chrome.projectExplorerWidget->setRootPath(resolvedDir);
    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.setWorkspace(resolvedDir); cfg.setLastOpenDir(resolvedDir); loadBreakpointMetadataFromConfig();
    if (m_state->debug.pluginManager != nullptr) { m_state->debug.pluginManager->discoverAndLoad(); rebuildToolsPluginsMenu(); }
    const auto loadedPs = cfg.loadProjectSettings();
    for (const auto& w : loadedPs.watchExpressions) if (m_state->chrome.differentialGrid) m_state->chrome.differentialGrid->addVariableColumn(QString::fromStdString(w));
    if (m_state->chrome.terminalDock) { const QString psWd = QString::fromStdString(loadedPs.workingDirectory); m_state->chrome.terminalDock->setWorkingDirectory((!psWd.isEmpty() && QDir(psWd).exists()) ? psWd : resolvedDir); }
    const QString folderName = QFileInfo(resolvedDir).fileName();
    setWindowTitle(tr("GridLock - %1").arg(folderName.isEmpty() ? resolvedDir : folderName));
    QStringList elfTargets, mainSources; discoverWorkspaceTargets(resolvedDir, &elfTargets, &mainSources);
    if (m_state->chrome.targetSelector) {
        m_state->chrome.targetSelector->blockSignals(true); m_state->chrome.targetSelector->clear();
        for (const QString& elfPath : elfTargets) {
            const QString relDir = QDir(resolvedDir).relativeFilePath(QFileInfo(elfPath).absolutePath());
            m_state->chrome.targetSelector->addItem((relDir.isEmpty() || relDir == QStringLiteral(".")) ? QStringLiteral("%1 (ELF)").arg(QFileInfo(elfPath).fileName()) : QStringLiteral("%1 (%2)").arg(QFileInfo(elfPath).fileName(), relDir), elfPath);
        }
        for (const QString& srcPath : mainSources)
            m_state->chrome.targetSelector->addItem(elfTargets.isEmpty() ? QFileInfo(srcPath).fileName() : QStringLiteral("%1 (Source)").arg(QDir(resolvedDir).relativeFilePath(srcPath)), srcPath);
        if (m_state->chrome.targetSelector->count() == 0) m_state->chrome.targetSelector->addItem(QStringLiteral("%1 (Workspace)").arg(folderName.isEmpty() ? QStringLiteral("Workspace") : folderName), resolvedDir);
        m_state->chrome.targetSelector->addItem(QStringLiteral("Open ELF / Binary..."), QStringLiteral("__open_binary__"));
        m_state->chrome.targetSelector->setCurrentIndex(0); m_state->chrome.targetSelector->setProperty("gl_confirmed_idx", 0); m_state->chrome.targetSelector->blockSignals(false);
    }
    if (!mainSources.isEmpty() && m_state->debug.currentFile.isEmpty()) loadSourceFile(mainSources.first());
    if (!elfTargets.isEmpty()) {
        m_state->debug.previewFixtureOnly = false; m_state->debug.useRealBinaryTarget = true;
        if (loadBinaryTarget(elfTargets.first())) setProperty("gl_bin_stamp", makeBinaryStamp(elfTargets.first(), m_state->debug.currentFile));
        if (!mainSources.isEmpty() && m_state->debug.elfInspector && m_state->debug.elfInspector->isValid() && m_state->debug.dwarfLineToAddress.empty()) {
            m_state->debug.elfInspector->disassembleSymbol(QStringLiteral("main"), QFileInfo(mainSources.first()).fileName(), &m_state->debug.dwarfLineToAddress, &m_state->debug.dwarfAddressToLine);
            rebuildDynamicSourceLineMap();
        }
    } else {
        if (m_state->chrome.symbolsDockWidget) { m_state->chrome.symbolsDockWidget->setSymbols({}); m_state->chrome.symbolsDockWidget->setStrings({}); }
        if (m_state->chrome.projectExplorerWidget) { m_state->chrome.projectExplorerWidget->setSymbols({}); m_state->chrome.projectExplorerWidget->setStrings({}); }
        if (m_state->chrome.disassemblyView) m_state->chrome.disassemblyView->clear();
        if (auto* rf = DynamicAddressRibbonFilter::fromNavBar(m_state->chrome.addressNavBar)) rf->updateFromBinaryAndSession(nullptr, false);
    }
    if (!m_state->debug.debugSessionActive && m_state->chrome.serverRackView) m_state->chrome.serverRackView->setSessionIdle(m_state->chrome.rankCountSpin ? m_state->chrome.rankCountSpin->value() : 8);
    if (m_state->chrome.projectExplorerWidget) m_state->chrome.projectExplorerWidget->setSymbolsMode(false);
    refreshLaunchConfigSelector();
    if (m_state->chrome.buildDiagnosticsDock) {
        m_state->chrome.buildDiagnosticsDock->setSelectedProfile(loadedPs.buildProfile);
        m_state->chrome.buildDiagnosticsDock->setWorkspaceContext(resolvedDir, loadedPs.buildDirectory);
    }
    recordRecentWorkspace(resolvedDir); syncDisassemblyDecompilerVisibility(true); m_state->debug.sessionDirty = false; return true;
}

/** @brief Detects the build system ("Meson", "CMake", "Make", or "SingleFileMPI") for @p targetPath. */
QString MainWindow::detectBuildSystem(const QString& targetPath) const {
    const QString root = !m_state->debug.activeWorkspaceDir.isEmpty() ? m_state->debug.activeWorkspaceDir : QDir::currentPath();
    const QString resolved = targetPath.trimmed().isEmpty() ? root : resolveWorkspacePath(targetPath);
    return gridlock::core::BuildProfileManager::buildSystemName(
        gridlock::core::BuildProfileManager::detectBuildSystem(resolved, m_state->debug.activeWorkspaceDir));
}

/** @brief Constructs the shell build command for a project directory or standalone source file. */
QString MainWindow::buildCommandForPath(const QString& targetPath) const {
    const auto ps = gridlock::core::ConfigManager::instance().loadProjectSettings();
    const auto prof = gridlock::core::BuildProfileManager::profileFromString(ps.buildProfile);
    const QString root = !m_state->debug.activeWorkspaceDir.isEmpty() ? m_state->debug.activeWorkspaceDir : QDir::currentPath();
    const QString resolved = targetPath.trimmed().isEmpty() ? root : resolveWorkspacePath(targetPath);
    return gridlock::core::BuildProfileManager::buildCommand(resolved, m_state->debug.activeWorkspaceDir, prof, ps.buildDirectory).shellCommand;
}

/** @brief Constructs the shell clean command for a project directory or standalone source file. */
QString MainWindow::cleanCommandForPath(const QString& targetPath) const {
    const auto ps = gridlock::core::ConfigManager::instance().loadProjectSettings();
    const QString root = !m_state->debug.activeWorkspaceDir.isEmpty() ? m_state->debug.activeWorkspaceDir : QDir::currentPath();
    const QString resolved = targetPath.trimmed().isEmpty() ? root : resolveWorkspacePath(targetPath);
    return gridlock::core::BuildProfileManager::cleanCommand(resolved, m_state->debug.activeWorkspaceDir, ps.buildDirectory).shellCommand;
}

void MainWindow::pushBuildDiagnosticsToEditors(const QVector<gridlock::core::CompilerDiagnostic>& diagnostics) {
    if (!m_state->chrome.editorTabManager) return;
    for (SourceCodeView* sv : m_state->chrome.editorTabManager->openViews()) {
        if (!sv || sv->currentFile().isEmpty()) continue;
        const QString curCanon = QFileInfo::exists(sv->currentFile()) ? QFileInfo(sv->currentFile()).canonicalFilePath() : QFileInfo(sv->currentFile()).absoluteFilePath();
        QVector<gridlock::core::utils::LspDiagnostic> mapped;
        for (const auto& d : diagnostics) {
            const QString diagCanon = QFileInfo::exists(d.filePath) ? QFileInfo(d.filePath).canonicalFilePath() : QFileInfo(d.filePath).absoluteFilePath();
            if (diagCanon == curCanon) {
                gridlock::core::utils::LspDiagnostic ld;
                ld.line = (std::max)(1, d.line);
                ld.column = (std::max)(0, d.column - 1);
                ld.endColumn = ld.column + 1;
                ld.severity = (d.severity == gridlock::core::DiagnosticSeverity::Warning) ? 2 : (d.severity == gridlock::core::DiagnosticSeverity::Note ? 3 : 1);
                ld.message = d.message;
                mapped.append(ld);
            }
        }
        sv->setBuildDiagnostics(mapped);
    }
}

/** @brief Switches BottomConsoleTabs to Build and dispatches the detected build command asynchronously. */
bool MainWindow::buildTargetWorkflow() {
    if (!m_state->chrome.buildDiagnosticsDock || !flushModifiedEditorsBeforeBuild()) return false;
    const auto ps = gridlock::core::ConfigManager::instance().loadProjectSettings();
    const auto prof = gridlock::core::BuildProfileManager::profileFromString(m_state->chrome.buildDiagnosticsDock->selectedProfile().isEmpty() ? ps.buildProfile : m_state->chrome.buildDiagnosticsDock->selectedProfile());
    const QString resolved = resolveWorkspacePath(activeTargetSourcePath());
    const auto spec = gridlock::core::BuildProfileManager::buildCommand(resolved, m_state->debug.activeWorkspaceDir, prof, ps.buildDirectory);
    if (spec.shellCommand.isEmpty() && spec.program.isEmpty()) return false;
    const QString sysName = gridlock::core::BuildProfileManager::buildSystemName(spec.buildSystem);
    activateBottomTab(m_state->chrome.buildDiagnosticsDock);
    m_state->chrome.buildDiagnosticsDock->startBuildCommand(spec, QStringLiteral("BUILDING [%1]").arg(sysName));
    updateDebugToolbarState();
    updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("BUILDING [%1]").arg(sysName));
    return true;
}

/** @brief Switches BottomConsoleTabs to Build and dispatches the detected clean command asynchronously. */
bool MainWindow::cleanTargetWorkflow() {
    if (!m_state->chrome.buildDiagnosticsDock) return false;
    const auto ps = gridlock::core::ConfigManager::instance().loadProjectSettings();
    const QString resolved = resolveWorkspacePath(activeTargetSourcePath());
    const auto spec = gridlock::core::BuildProfileManager::cleanCommand(resolved, m_state->debug.activeWorkspaceDir, ps.buildDirectory);
    if (spec.shellCommand.isEmpty() && spec.program.isEmpty()) return false;
    const QString sysName = gridlock::core::BuildProfileManager::buildSystemName(spec.buildSystem);
    activateBottomTab(m_state->chrome.buildDiagnosticsDock);
    m_state->chrome.buildDiagnosticsDock->startBuildCommand(spec, QStringLiteral("CLEANING [%1]").arg(sysName));
    updateDebugToolbarState();
    updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("CLEANING [%1]").arg(sysName));
    return true;
}

/** @brief Switches BottomConsoleTabs to Build and dispatches a chained clean && build command asynchronously. */
bool MainWindow::rebuildTargetWorkflow() {
    if (!m_state->chrome.buildDiagnosticsDock || !flushModifiedEditorsBeforeBuild()) return false;
    const auto ps = gridlock::core::ConfigManager::instance().loadProjectSettings();
    const auto prof = gridlock::core::BuildProfileManager::profileFromString(m_state->chrome.buildDiagnosticsDock->selectedProfile().isEmpty() ? ps.buildProfile : m_state->chrome.buildDiagnosticsDock->selectedProfile());
    const QString resolved = resolveWorkspacePath(activeTargetSourcePath());
    const auto cleanSpec = gridlock::core::BuildProfileManager::cleanCommand(resolved, m_state->debug.activeWorkspaceDir, ps.buildDirectory);
    const auto buildSpec = gridlock::core::BuildProfileManager::buildCommand(resolved, m_state->debug.activeWorkspaceDir, prof, ps.buildDirectory);
    if (cleanSpec.shellCommand.isEmpty() || buildSpec.shellCommand.isEmpty()) return false;
    gridlock::core::BuildCommandSpec chained = buildSpec;
    chained.program = QStringLiteral("/bin/sh");
    chained.shellCommand = QStringLiteral("%1 && %2").arg(cleanSpec.shellCommand, buildSpec.shellCommand);
    chained.arguments = {QStringLiteral("-c"), chained.shellCommand};
    const QString sysName = gridlock::core::BuildProfileManager::buildSystemName(buildSpec.buildSystem);
    activateBottomTab(m_state->chrome.buildDiagnosticsDock);
    m_state->chrome.buildDiagnosticsDock->startBuildCommand(chained, QStringLiteral("REBUILDING [%1]").arg(sysName));
    updateDebugToolbarState();
    updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("BUILDING [%1]").arg(sysName));
    return true;
}

/** @brief Reconfigures (or initially sets up) the active Meson/CMake build directory using the selected build profile. */
bool MainWindow::reconfigureTargetWorkflow() {
    if (!m_state->chrome.buildDiagnosticsDock || !flushModifiedEditorsBeforeBuild()) return false;
    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString wsRoot = !m_state->debug.activeWorkspaceDir.trimmed().isEmpty()
                               ? m_state->debug.activeWorkspaceDir
                               : (!cfg.workspacePath().trimmed().isEmpty() ? cfg.workspacePath() : QDir::currentPath());
    const auto ps = cfg.loadProjectSettings();
    if (m_state->chrome.buildDiagnosticsDock->selectedProfile().isEmpty() && !ps.buildProfile.isEmpty()) {
        m_state->chrome.buildDiagnosticsDock->setSelectedProfile(ps.buildProfile);
    }
    m_state->chrome.buildDiagnosticsDock->setWorkspaceContext(wsRoot, ps.buildDirectory);
    activateBottomTab(m_state->chrome.buildDiagnosticsDock);
    const QString probe = (!m_state->debug.currentFile.trimmed().isEmpty()) ? resolveWorkspacePath(m_state->debug.currentFile) : wsRoot;
    const auto kind = gridlock::core::BuildProfileManager::detectBuildSystem(probe, wsRoot);
    const QString sysName = gridlock::core::BuildProfileManager::buildSystemName(kind);
    const bool ok = m_state->chrome.buildDiagnosticsDock->reconfigureProject(probe);
    if (ok) updateDebugToolbarState();
    updateStatusTelemetry(m_state->debug.currentSeekOrPc,
                          ok ? QStringLiteral("RECONFIGURING [%1]").arg(sysName)
                             : QStringLiteral("RECONFIGURE UNAVAILABLE"));
    return ok;
}

void MainWindow::loadRemoteTargetDialogState() {
    QSettings s(QStringLiteral("gridlock"), QStringLiteral("debugger"));
    s.beginGroup(QStringLiteral("RemoteTarget"));
    if (!s.contains(QStringLiteral("endpoints")) && s.childKeys().isEmpty()) { s.endGroup(); return; }
    RemoteTargetDialogState st;
    st.targetName = s.value(QStringLiteral("target_name"), QString()).toString();
    st.endpoints = s.value(QStringLiteral("endpoints"), QStringLiteral("localhost:1234")).toString();
    st.localSymbolBinary = s.value(QStringLiteral("symbol_binary"), QString()).toString();
    st.gdbBinary = s.value(QStringLiteral("gdb_binary"), QStringLiteral("gdb")).toString();
    const QString proto = s.value(QStringLiteral("protocol_mode"), QStringLiteral("remote")).toString().trimmed().toLower();
    st.extendedRemote = (proto == QStringLiteral("extended-remote") || proto == QStringLiteral("true") || proto == QStringLiteral("1"));
    st.autoConnect = s.value(QStringLiteral("auto_connect"), false).toBool();
    st.remoteTabActive = s.value(QStringLiteral("remote_tab_active"), false).toBool();
    const int subCount = s.beginReadArray(QStringLiteral("path_substitutions"));
    for (int i = 0; i < subCount; ++i) {
        s.setArrayIndex(i);
        const QString f = s.value(QStringLiteral("from")).toString().trimmed(), t = s.value(QStringLiteral("to")).toString().trimmed();
        if (!f.isEmpty() && !t.isEmpty()) st.pathSubstitutions.append({f, t});
    }
    s.endArray();
    st.initialized = true;
    s.endGroup();
    m_state->dialogs.remoteDialogState = st;
}

void MainWindow::saveRemoteTargetDialogState(const RemoteTargetDialogState& state) {
    m_state->dialogs.remoteDialogState = state;
    m_state->dialogs.remoteDialogState.initialized = true;
    QSettings s(QStringLiteral("gridlock"), QStringLiteral("debugger"));
    s.beginGroup(QStringLiteral("RemoteTarget"));
    s.setValue(QStringLiteral("target_name"), m_state->dialogs.remoteDialogState.targetName);
    s.setValue(QStringLiteral("endpoints"), m_state->dialogs.remoteDialogState.endpoints);
    s.setValue(QStringLiteral("symbol_binary"), m_state->dialogs.remoteDialogState.localSymbolBinary);
    s.setValue(QStringLiteral("gdb_binary"), m_state->dialogs.remoteDialogState.gdbBinary);
    s.setValue(QStringLiteral("protocol_mode"), m_state->dialogs.remoteDialogState.extendedRemote ? QStringLiteral("extended-remote") : QStringLiteral("remote"));
    s.setValue(QStringLiteral("auto_connect"), m_state->dialogs.remoteDialogState.autoConnect);
    s.setValue(QStringLiteral("remote_tab_active"), m_state->dialogs.remoteDialogState.remoteTabActive);
    s.beginWriteArray(QStringLiteral("path_substitutions"), static_cast<int>(m_state->dialogs.remoteDialogState.pathSubstitutions.size()));
    for (int i = 0; i < m_state->dialogs.remoteDialogState.pathSubstitutions.size(); ++i) {
        s.setArrayIndex(i);
        s.setValue(QStringLiteral("from"), m_state->dialogs.remoteDialogState.pathSubstitutions[i].first);
        s.setValue(QStringLiteral("to"), m_state->dialogs.remoteDialogState.pathSubstitutions[i].second);
    }
    s.endArray();
    s.endGroup();
    s.sync();
}

}  // namespace gridlock::ui
