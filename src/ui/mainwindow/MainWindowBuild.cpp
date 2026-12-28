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
#include "DockOwnershipGuard.hpp"

#include "../../core/FileColorHighlightService.hpp"
#include "../../core/hpc/dap/DapCoordinator.hpp"
#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../core/hpc/system/LocalSlurmBackend.hpp"
#include "../../core/managers/ConfigAutoReloader.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/LaunchConfigManager.hpp"
#include "../../core/managers/LaunchConfigTemplates.hpp"
#include "../../core/mpi/MpiDeterministicReplay.hpp"
#include "../../core/project/BuildProfileManager.hpp"
#include "../../core/project/providers/BuildSystemRegistry.hpp"
#include "../../core/utils/WorkspaceGitBranchProbe.hpp"
#include "../docks/BuildDiagnosticsDockWidget.hpp"
#include "../docks/FindInFilesDockWidget.hpp"
#include "../docks/git/GitDockWidget.hpp"
#include "../docks/SymbolsDockWidget.hpp"
#include "../widgets/explorer/SpackManager.hpp"
#include "../../core/plugins/loader/PluginManager.hpp"
#include "../../core/lsp/ClangdLspClient.hpp"
#include "../../core/lsp/LspClientRegistry.hpp"
#include "../EditorTabManager.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"
#include "../dialogs/debugger/AttachProcessDialog.hpp"
#include "../dialogs/preferences/HpcSettingsPages.hpp"
#include "../dialogs/project/LaunchConfigDialog.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../../core/project/ProjectBuildFileResolver.hpp"
#include "../../core/project/providers/BuildSystemRegistry.hpp"
#include "../utils/FileDialogHelper.hpp"

#include <QDragEnterEvent>
#include <QDropEvent>
#include <QGuiApplication>
#include <QMessageBox>
#include <QMimeData>
#include <QUrl>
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
#include <QStatusBar>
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

/** @brief Returns true when @p extLower is a single-file C/C++/Fortran/Assembly source extension supported by on-demand compilation. */
static bool isCompilableCxxSource(const QString& extLower) {
    return gridlock::core::BuildProfileManager::isCompilableSourceExt(extLower);
}

static bool isFortranSourceExt(const QString& extLower) {
    return gridlock::core::BuildProfileManager::isFortranSourceExt(extLower);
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
    QStringList candidateSubs = gridlock::core::BuildSystemRegistry::instance().allOutputBinaryDirs();
    if (!candidateSubs.contains(QStringLiteral("src"))) candidateSubs.append(QStringLiteral("src"));
    for (const QString& sub : candidateSubs)
        if (const QString cand = QDir(rootDir).filePath(sub); QDir(cand).exists()) queue.append({cand, 1});
    QSet<QString> visitedDirs, seenElfs, seenSrcs;
    while (!queue.isEmpty()) {
        const auto [curPath, depth] = queue.takeFirst();
        const QFileInfo curInfo(curPath);
        const QString canonDir = !curInfo.canonicalFilePath().isEmpty() ? curInfo.canonicalFilePath() : curInfo.absoluteFilePath();
        if (visitedDirs.contains(canonDir)) continue;
        visitedDirs.insert(canonDir);
        const QDir dir(canonDir);
        const bool inBuildSubtree =
            canonDir != rootDir &&
            gridlock::core::BuildSystemRegistry::instance().isIgnoredBuildDirName(QFileInfo(canonDir).fileName());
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
    return isCompilableCxxSource(srcInfo.suffix().toLower())
               ? MainWindowBuildLauncher::ensureWritableTutorialBinaryPath(srcInfo.absoluteFilePath())
               : srcInfo.absoluteFilePath();
}

bool MainWindow::flushModifiedEditorsBeforeBuild() {
    return m_state->buildLauncher->flushModifiedEditorsBeforeBuild();
}

void MainWindow::ensureTargetBinaryCompiledAsync(std::function<void(bool)> onComplete) {
    m_state->buildLauncher->ensureTargetBinaryCompiledAsync(std::move(onComplete));
}

bool MainWindow::ensureTargetBinaryCompiled() {
    return m_state->buildLauncher->ensureTargetBinaryCompiled();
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
        const QString absResolved = QFileInfo(resolvedPath).absoluteFilePath();
        const QString stamp = MainWindowBuildLauncher::makeBinaryStamp(resolvedPath, m_state->debug.currentFile);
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
    refreshWorkspaceTrustAction();
    gridlock::core::LspClientRegistry::instance().setWorkspaceRootAll(resolvedDir);
    if (m_state->chrome.projectExplorerWidget && (m_state->chrome.projectExplorerWidget->rootPath() != resolvedDir || m_state->chrome.projectExplorerWidget->isSymbolsMode() || m_state->chrome.projectExplorerWidget->isStringsMode()))
        m_state->chrome.projectExplorerWidget->setRootPath(resolvedDir);
    gridlock::core::FileColorHighlightService::instance().setProjectRoot(resolvedDir);
    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.setWorkspace(resolvedDir); cfg.setLastOpenDir(resolvedDir); loadBreakpointMetadataFromConfig();
    if (m_state->chrome.configAutoReloader) m_state->chrome.configAutoReloader->refreshWatchedPaths();
    if (m_state->debug.pluginManager != nullptr) { m_state->debug.pluginManager->discoverAndLoad(); rebuildToolsPluginsMenu(); }
    const auto loadedPs = cfg.loadProjectSettings();
    if (m_state->chrome.mpiDiagnosticsWidget) {
        m_state->chrome.mpiDiagnosticsWidget->setReplayMode(
            gridlock::core::mpi::MpiDeterministicReplay::modeFromString(loadedPs.mpiReplayMode));
    }
    for (const auto& w : loadedPs.watchExpressions) if (m_state->chrome.differentialGrid) m_state->chrome.differentialGrid->addVariableColumn(QString::fromStdString(w));
    if (m_state->chrome.terminalDock) { const QString psWd = QString::fromStdString(loadedPs.workingDirectory); m_state->chrome.terminalDock->setWorkingDirectory((!psWd.isEmpty() && QDir(psWd).exists()) ? psWd : resolvedDir); }
    const QString folderName = QFileInfo(resolvedDir).fileName();
    const QString wsLabel = folderName.isEmpty() ? resolvedDir : folderName;
    setWindowTitle(tr("GridLock - %1").arg(wsLabel));
    if (m_state->chrome.dockOwnershipGuard) {
        m_state->chrome.dockOwnershipGuard->setOwnerProjectLabel(wsLabel);
    }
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
        if (loadBinaryTarget(elfTargets.first())) setProperty("gl_bin_stamp", MainWindowBuildLauncher::makeBinaryStamp(elfTargets.first(), m_state->debug.currentFile));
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

bool MainWindow::openProjectFromBuildFile(const QString& buildFilePath, QString* errorOut) {
    const auto res = gridlock::core::ProjectBuildFileResolver::resolveProjectFromBuildFile(buildFilePath);
    if (!res.ok) {
        if (errorOut) *errorOut = res.errorMessage;
        if (statusBar()) statusBar()->showMessage(res.errorMessage, 5000);
        return false;
    }
    bool openedInNewWindow = false;
    bool canceled = false;
    if (!openWorkspaceWithWindowChoice(res.projectRoot, res.buildFilePath, &openedInNewWindow, &canceled)) {
        if (canceled) {
            if (errorOut) errorOut->clear();
            return false;
        }
        const QString err = tr("Unable to open workspace directory: %1").arg(res.projectRoot);
        if (errorOut) *errorOut = err;
        if (statusBar()) statusBar()->showMessage(err, 5000);
        return false;
    }
    if (openedInNewWindow) {
        return true;
    }
    loadSourceFile(res.buildFilePath);
    if (statusBar()) {
        const QString projName = QFileInfo(res.projectRoot).fileName();
        QString providerLabel;
        if (!res.matchedProviderId.isEmpty()) {
            if (auto p = gridlock::core::BuildSystemRegistry::instance().providerById(res.matchedProviderId)) {
                providerLabel = p->displayName();
            } else {
                providerLabel = res.matchedProviderId;
            }
        }
        statusBar()->showMessage(
            providerLabel.isEmpty()
                ? tr("Opened project '%1'").arg(projName.isEmpty() ? res.projectRoot : projName)
                : tr("Opened project '%1' (%2)").arg(projName.isEmpty() ? res.projectRoot : projName, providerLabel),
            5000);
    }
    return true;
}

void MainWindow::openProjectFromBuildFileDialog() {
    QString startDir = m_state->debug.activeWorkspaceDir;
    if (!startDir.isEmpty()) {
        QDir parent(startDir);
        if (parent.cdUp() && parent.exists()) startDir = parent.absolutePath();
    }
    if (startDir.isEmpty() || !QDir(startDir).exists()) {
        startDir = gridlock::core::ConfigManager::instance().lastOpenDir();
    }
    const QString picked = FileDialogHelper::getOpenFileName(
        this, tr("Open Project (Build File)"), startDir,
        gridlock::core::ProjectBuildFileResolver::buildProjectFileNameFilter());
    if (picked.isEmpty()) return;
    QString err;
    if (!openProjectFromBuildFile(picked, &err) && !err.isEmpty() &&
        QGuiApplication::platformName() != QLatin1String("offscreen")) {
        QMessageBox::warning(this, tr("Open Project Failed"), err);
    }
}

bool MainWindow::handleDroppedLocalFiles(const QStringList& localPaths) {
    bool handled = false;
    for (const QString& rawPath : localPaths) {
        const QString trimmed = rawPath.trimmed();
        if (trimmed.isEmpty()) continue;
        const QFileInfo fi(trimmed);
        if (!fi.exists()) continue;
        if (fi.isDir()) {
            handled = openWorkspaceWithWindowChoice(fi.absoluteFilePath()) || handled;
            continue;
        }
        if (!fi.isFile()) continue;
        const QString canonFile = !fi.canonicalFilePath().isEmpty()
                                      ? QDir::cleanPath(fi.canonicalFilePath())
                                      : QDir::cleanPath(fi.absoluteFilePath());
        const QString activeWs = activeWorkspaceDirectory();
        const bool inActiveWs = !activeWs.isEmpty() &&
                                (canonFile.startsWith(activeWs + QLatin1Char('/')) ||
                                 QDir::cleanPath(QFileInfo(canonFile).absolutePath()) == activeWs);
        if (!inActiveWs && activeWs.isEmpty() &&
            gridlock::core::ProjectBuildFileResolver::isKnownBuildFileName(canonFile)) {
            handled = openProjectFromBuildFile(canonFile) || handled;
        } else {
            loadSourceFile(canonFile);
            handled = true;
        }
    }
    return handled;
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (event && event->mimeData() && event->mimeData()->hasUrls()) {
        for (const QUrl& url : event->mimeData()->urls()) {
            if (url.isLocalFile()) {
                event->acceptProposedAction();
                return;
            }
        }
    }
    QMainWindow::dragEnterEvent(event);
}

void MainWindow::dropEvent(QDropEvent* event) {
    if (event && event->mimeData() && event->mimeData()->hasUrls()) {
        QStringList localPaths;
        for (const QUrl& url : event->mimeData()->urls()) {
            if (url.isLocalFile()) localPaths.append(url.toLocalFile());
        }
        if (!localPaths.isEmpty() && handleDroppedLocalFiles(localPaths)) {
            event->acceptProposedAction();
            return;
        }
    }
    QMainWindow::dropEvent(event);
}

QString MainWindow::detectBuildSystem(const QString& targetPath) const {
    return m_state->buildLauncher->detectBuildSystem(targetPath);
}

QString MainWindow::buildCommandForPath(const QString& targetPath) const {
    return m_state->buildLauncher->buildCommandForPath(targetPath);
}

QString MainWindow::cleanCommandForPath(const QString& targetPath) const {
    return m_state->buildLauncher->cleanCommandForPath(targetPath);
}

bool MainWindow::buildTargetWorkflow() {
    return m_state->buildLauncher->buildTargetWorkflow();
}

bool MainWindow::cleanTargetWorkflow() {
    return m_state->buildLauncher->cleanTargetWorkflow();
}

bool MainWindow::rebuildTargetWorkflow() {
    return m_state->buildLauncher->rebuildTargetWorkflow();
}

bool MainWindow::reconfigureTargetWorkflow() {
    return m_state->buildLauncher->reconfigureTargetWorkflow();
}

void MainWindow::loadRemoteTargetDialogState() {
    QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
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
    QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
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

void MainWindow::openUnifiedLaunchConfigurationsDialog(const QString& initialProviderId,
                                                       const QString& targetPath,
                                                       bool nonModal) {
    const QString wsRoot = !m_state->debug.activeWorkspaceDir.trimmed().isEmpty()
                               ? m_state->debug.activeWorkspaceDir
                               : (!gridlock::core::ConfigManager::instance().workspacePath().trimmed().isEmpty()
                                      ? gridlock::core::ConfigManager::instance().workspacePath()
                                      : QDir::currentPath());
    const QString effTarget = !targetPath.trimmed().isEmpty() ? targetPath.trimmed() : activeTargetSourcePath();
    auto* dlg = new LaunchConfigDialog(wsRoot, this, initialProviderId, effTarget);
    connect(dlg, &LaunchConfigDialog::jumpToFileLineRequested, this, [this](const QString& filePath, int line) {
        (void)openFileAtLine(filePath, line, 1);
    });
    connect(dlg, &LaunchConfigDialog::runBuildCommandRequested, this,
            [this, wsRoot, dlgGuard = QPointer<LaunchConfigDialog>(dlg)](
                const gridlock::core::BuildCommandSpec& spec, const QString& statusLabel,
                const QString& auxiliaryPath, bool isCompileDbDir) {
                if (!m_state->chrome.buildDiagnosticsDock) return;
                activateBottomTab(m_state->chrome.buildDiagnosticsDock);
                auto conn = std::make_shared<QMetaObject::Connection>();
                *conn = connect(m_state->chrome.buildDiagnosticsDock, &BuildDiagnosticsDockWidget::buildFinished,
                                this, [this, wsRoot, dlgGuard, auxiliaryPath, isCompileDbDir, conn](
                                          bool ok, int, const gridlock::core::BuildCommandSpec&) {
                                    if (*conn) QObject::disconnect(*conn);
                                    if (ok && isCompileDbDir && !auxiliaryPath.isEmpty()) {
                                        auto& lsp = gridlock::core::ClangdLspClient::instance();
                                        lsp.setCompileCommandsDir(auxiliaryPath);
                                        if (lsp.isRunning()) {
                                            (void)lsp.restart();
                                        } else if (!m_state->debug.activeWorkspaceDir.isEmpty()) {
                                            (void)lsp.start(m_state->debug.activeWorkspaceDir);
                                        }
                                        if (statusBar()) {
                                            statusBar()->showMessage(
                                                tr("Updated compile_commands.json in %1 and reloaded clangd.")
                                                    .arg(auxiliaryPath),
                                                5000);
                                        }
                                    } else if (ok && !isCompileDbDir && m_state->chrome.buildDiagnosticsDock) {
                                        QString builtBin;
                                        const QStringList cargoBins =
                                            m_state->chrome.buildDiagnosticsDock->lastBuiltExecutables();
                                        if (!cargoBins.isEmpty()) builtBin = cargoBins.last();
                                        else if (!auxiliaryPath.isEmpty()) builtBin = auxiliaryPath;
                                        if (!builtBin.isEmpty() && isRunnableElfExecutable(builtBin) &&
                                            m_state->chrome.targetSelector) {
                                            const QString absBin = QFileInfo(builtBin).absoluteFilePath();
                                            int idx = m_state->chrome.targetSelector->findData(absBin);
                                            if (idx < 0) {
                                                const QString relDir =
                                                    QDir(wsRoot).relativeFilePath(QFileInfo(absBin).absolutePath());
                                                const QString label =
                                                    (relDir.isEmpty() || relDir == QLatin1String("."))
                                                        ? QStringLiteral("%1 (ELF)").arg(QFileInfo(absBin).fileName())
                                                        : QStringLiteral("%1 (%2)").arg(QFileInfo(absBin).fileName(), relDir);
                                                const int insertAt = (std::max)(0, m_state->chrome.targetSelector->count() - 1);
                                                m_state->chrome.targetSelector->insertItem(insertAt, label, absBin);
                                            }
                                            (void)selectTargetByName(absBin);
                                            if (statusBar()) {
                                                statusBar()->showMessage(
                                                    tr("Built and selected executable target: %1").arg(absBin), 5000);
                                            }
                                        }
                                    }
                                    if (dlgGuard) dlgGuard->refreshProviderState();
                                });
                m_state->chrome.buildDiagnosticsDock->startBuildCommand(spec, statusLabel);
                updateDebugToolbarState();
                updateStatusTelemetry(m_state->debug.currentSeekOrPc, statusLabel);
            });

    auto applyAcceptedConfig = [this, wsRoot](LaunchDialogAction action) {
        refreshLaunchConfigSelector();
        const auto active = gridlock::core::LaunchConfigManager::instance().activeConfig(wsRoot);
        if (m_state->chrome.rankCountSpin && active.mpiRanks > 0) {
            m_state->chrome.rankCountSpin->setValue(active.mpiRanks);
        }
        if (!active.targetBinary.isEmpty()) (void)selectTargetByName(active.targetBinary);
        if (m_state->chrome.mpiDiagnosticsWidget) {
            m_state->chrome.mpiDiagnosticsWidget->setReplayMode(
                gridlock::core::mpi::MpiDeterministicReplay::modeFromString(active.mpiReplayMode));
        }
        syncCoordinatorWithConfig();
        markSessionDirty();
        if (action == LaunchDialogAction::Run) {
            (void)runTargetWithoutDebuggerWorkflow();
        } else if (action == LaunchDialogAction::Debug) {
            runTargetRequested();
        } else if (action == LaunchDialogAction::BuildOnly) {
            (void)buildTargetWorkflow();
        }
    };

    if (nonModal) {
        dlg->setAttribute(Qt::WA_DeleteOnClose, true);
        connect(dlg, &QDialog::accepted, this, [dlg, applyAcceptedConfig]() {
            applyAcceptedConfig(dlg->requestedAction());
        });
        dlg->show();
        dlg->raise();
        dlg->activateWindow();
    } else {
        const int res = dlg->exec();
        const LaunchDialogAction action = dlg->requestedAction();
        delete dlg;
        if (res == QDialog::Accepted) {
            applyAcceptedConfig(action);
        }
    }
}

void MainWindow::openMakeAutotoolsDialog(const QString& targetPath) {
    const QString wsRoot = !m_state->debug.activeWorkspaceDir.trimmed().isEmpty()
                               ? m_state->debug.activeWorkspaceDir
                               : (!gridlock::core::ConfigManager::instance().workspacePath().trimmed().isEmpty()
                                      ? gridlock::core::ConfigManager::instance().workspacePath()
                                      : QDir::currentPath());
    const QString providerId = gridlock::core::detectPreferredProviderForWorkspace(
        wsRoot, targetPath, QStringLiteral("make_autotools"));
    openUnifiedLaunchConfigurationsDialog(providerId, targetPath, true);
}

void MainWindow::openRustOdinZigDialog(const QString& targetPath) {
    const QString wsRoot = !m_state->debug.activeWorkspaceDir.trimmed().isEmpty()
                               ? m_state->debug.activeWorkspaceDir
                               : (!gridlock::core::ConfigManager::instance().workspacePath().trimmed().isEmpty()
                                      ? gridlock::core::ConfigManager::instance().workspacePath()
                                      : QDir::currentPath());
    const QString effTarget = !targetPath.trimmed().isEmpty() ? targetPath.trimmed() : activeTargetSourcePath();
    const QString providerId = gridlock::core::detectPreferredProviderForWorkspace(
        wsRoot, effTarget, QStringLiteral("toolchain"));
    openUnifiedLaunchConfigurationsDialog(providerId, effTarget, true);
}

void MainWindow::refreshWorkspaceTrustAction() {
    QAction* act = m_state->chrome.trustWorkspaceAction;
    if (!act) return;
    const QString wsRoot = m_state->debug.activeWorkspaceDir.trimmed();
    if (wsRoot.isEmpty() || !QFileInfo(wsRoot).isDir()) {
        act->setEnabled(false);
        act->setText(tr("&Trust Workspace..."));
        act->setProperty("accessibleName", tr("Trust Workspace"));
        const QString tip = tr("Open a workspace folder first to manage workspace trust.");
        act->setToolTip(tip);
        act->setStatusTip(tip);
        return;
    }
    const bool trusted = gridlock::core::ConfigManager::instance().isWorkspaceTrusted(wsRoot);
    act->setEnabled(true);
    if (trusted) {
        act->setText(tr("Manage Workspace &Trust..."));
        act->setProperty("accessibleName", tr("Manage Workspace Trust"));
        const QString tip = tr("Workspace %1 is trusted. Review or revoke workspace trust.").arg(wsRoot);
        act->setToolTip(tip);
        act->setStatusTip(tip);
    } else {
        act->setText(tr("&Trust Workspace..."));
        act->setProperty("accessibleName", tr("Trust Workspace"));
        const QString tip =
            tr("Review and grant trust for %1 to enable LSP servers, formatters, builds, debugger init scripts, and workspace plugins.")
                .arg(wsRoot);
        act->setToolTip(tip);
        act->setStatusTip(tip);
    }
}

void MainWindow::openWorkspaceTrustDialog() {
    const QString wsRoot = m_state->debug.activeWorkspaceDir.trimmed();
    if (wsRoot.isEmpty() || !QFileInfo(wsRoot).isDir()) {
        refreshWorkspaceTrustAction();
        return;
    }
    const QFileInfo fi(wsRoot);
    const QString cleanRoot = !fi.canonicalFilePath().isEmpty()
                                  ? fi.canonicalFilePath()
                                  : QDir::cleanPath(fi.absoluteFilePath());
    auto& cfg = gridlock::core::ConfigManager::instance();
    const bool trusted = cfg.isWorkspaceTrusted(cleanRoot);

    QMessageBox box(this);
    box.setObjectName(QStringLiteral("WorkspaceTrustConfirmDialog"));
    if (!trusted) {
        box.setIcon(QMessageBox::Question);
        box.setWindowTitle(tr("Trust Workspace"));
        box.setText(tr("Do you trust the workspace at:\n%1").arg(cleanRoot));
        box.setInformativeText(tr(
            "Trusting this workspace persists it in global config.toml and enables:\n"
            "  - Language servers (LSP: clangd, fortls, rust-analyzer, zls, ols)\n"
            "  - External code formatters\n"
            "  - Build systems, tool probes, and custom build scripts\n"
            "  - Project-local debugger init scripts (.gdbinit / .lldbinit)\n"
            "  - Workspace-local pinned plugins\n\n"
            "Only trust workspaces from authors you trust."));
        QPushButton* trustBtn = box.addButton(tr("Trust Workspace"), QMessageBox::AcceptRole);
        trustBtn->setObjectName(QStringLiteral("workspaceTrustConfirmBtn"));
        QPushButton* cancelBtn = box.addButton(QMessageBox::Cancel);
        cancelBtn->setObjectName(QStringLiteral("workspaceTrustCancelBtn"));
        box.setDefaultButton(cancelBtn);
        box.exec();
        if (box.clickedButton() == trustBtn) {
            cfg.trustWorkspace(cleanRoot);
        }
        return;
    }

    QString matchedTrustedRoot = cleanRoot;
    for (const QString& entry : cfg.trustedWorkspaces()) {
        if (cleanRoot == entry || cleanRoot.startsWith(entry + QLatin1Char('/'))) {
            matchedTrustedRoot = entry;
            break;
        }
    }
    const bool inherited = (matchedTrustedRoot != cleanRoot);
    box.setIcon(QMessageBox::Information);
    box.setWindowTitle(tr("Manage Workspace Trust"));
    box.setText(inherited
                    ? tr("Workspace %1 is currently trusted via parent folder:\n%2")
                          .arg(cleanRoot, matchedTrustedRoot)
                    : tr("Workspace is currently trusted:\n%1").arg(cleanRoot));
    box.setInformativeText(tr(
        "Revoking trust immediately re-enables untrusted-workspace guardrails: "
        "stopping workspace LSP servers, blocking external formatters, build commands, "
        "project-local .gdbinit/.lldbinit scripts, and restoring untrusted banners."));
    QPushButton* revokeBtn = box.addButton(tr("Revoke Trust"), QMessageBox::DestructiveRole);
    revokeBtn->setObjectName(QStringLiteral("workspaceTrustRevokeBtn"));
    QPushButton* keepBtn = box.addButton(tr("Keep Trusted"), QMessageBox::RejectRole);
    keepBtn->setObjectName(QStringLiteral("workspaceTrustKeepBtn"));
    box.setDefaultButton(keepBtn);
    box.exec();
    if (box.clickedButton() == revokeBtn) {
        cfg.revokeWorkspaceTrust(matchedTrustedRoot);
    }
}

void MainWindow::onWorkspaceTrustStateChanged(const QString& canonicalRoot, bool trusted) {
    if (m_state->debug.isShuttingDown || m_state->debug.isClosing) return;
    refreshWorkspaceTrustAction();
    refreshVcsMenuActionStates();

    const QString activeWs = m_state->debug.activeWorkspaceDir.trimmed();
    if (!activeWs.isEmpty()) {
        if (trusted) {
            gridlock::core::LspClientRegistry::instance().setWorkspaceRootAll(activeWs);
            if (m_state->debug.pluginManager != nullptr) {
                (void)m_state->debug.pluginManager->discoverAndLoad();
                rebuildToolsPluginsMenu();
            }
        } else {
            gridlock::core::LspClientRegistry::instance().shutdownAll();
            if (m_state->debug.pluginManager != nullptr) {
                rebuildToolsPluginsMenu();
            }
        }
    }
    if (statusBar()) {
        const QString displayRoot = !canonicalRoot.isEmpty() ? canonicalRoot : activeWs;
        statusBar()->showMessage(
            trusted ? tr("Workspace trusted: %1").arg(displayRoot)
                    : tr("Workspace trust revoked: %1").arg(displayRoot),
            4000);
    }
}

}  // namespace gridlock::ui
