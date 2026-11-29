/**
 * @file MainWindowBuild.cpp
 * @brief Target discovery, build-system pre-flight compilation, workspace switching, and process attachment.
 *
 * Implements tutorial/workspace path resolution, ELF executable scanning, on-demand `-g -O0`
 * compilation, Meson/CMake/Make/SingleFileMPI build/clean/rebuild orchestration, workspace
 * root switching, and local/remote process attachment workflows.
 */

#include "MainWindow.hpp"

#include "../../core/hpc/dap/DapCoordinator.hpp"
#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../core/hpc/system/LocalSlurmBackend.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../widgets/SpackManager.hpp"
#include "../../core/plugins/PluginManager.hpp"
#include "../../core/lsp/ClangdLspClient.hpp"
#include "../EditorTabManager.hpp"
#include "../GdbConsoleWidget.hpp"
#include "../dialogs/debugger/AttachProcessDialog.hpp"
#include "../dialogs/preferences/HpcSettingsPages.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../utils/FileDialogHelper.hpp"
#include "../views/DisassemblyView.hpp"
#include "../views/MemView.hpp"
#include "../views/ServerRackView.hpp"
#include "../views/SourceCodeView.hpp"
#include "../widgets/DifferentialGrid.hpp"
#include "../widgets/HpcConsoleWidget.hpp"
#include "../widgets/MpiDiagnosticsWidget.hpp"
#include "../widgets/ProjectExplorerWidget.hpp"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDialog>
#include <QDir>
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

namespace gridlock::ui {

bool validateTargetExecutableForLaunch(const QString& targetPath, bool wasJustCompiled, QString* errorOut);

/** @brief Resolves a matching sibling C/C++ source file (`<target>.cpp`, `.c`, `.cc`, `.cxx`) for an extensionless target path. */
static QString findSiblingSourceFile(const QString& targetPath) {
    const QString trimmed = targetPath.trimmed();
    if (trimmed.isEmpty()) return QString();
    if (const QFileInfo fi(trimmed); (fi.exists() && fi.isDir()) || !fi.suffix().isEmpty()) return QString();
    for (const QString& ext : {QStringLiteral(".cpp"), QStringLiteral(".c"), QStringLiteral(".cc"), QStringLiteral(".cxx")})
        if (const QFileInfo cand(trimmed + ext); cand.exists() && cand.isFile()) return !cand.canonicalFilePath().isEmpty() ? cand.canonicalFilePath() : cand.absoluteFilePath();
    return QString();
}

/** @brief Returns true when @p extLower is a non-code data, config, or documentation extension that must skip compilation. */
static bool isNonCodeDataExtension(const QString& extLower) {
    static const QSet<QString> kDataExts = {QStringLiteral("csv"), QStringLiteral("tsv"), QStringLiteral("txt"), QStringLiteral("md"), QStringLiteral("json"), QStringLiteral("toml"), QStringLiteral("xml"), QStringLiteral("log")};
    return kDataExts.contains(extLower);
}

/** @brief Returns true when @p extLower is a single-file C/C++ source extension supported by on-demand compilation. */
static bool isCompilableCxxSource(const QString& extLower) {
    static const QSet<QString> kSrcExts = {QStringLiteral("c"), QStringLiteral("cc"), QStringLiteral("cpp"), QStringLiteral("cxx"), QStringLiteral("c++"), QStringLiteral("cp")};
    return kSrcExts.contains(extLower);
}

/** @brief Builds a cache stamp `absPath|mtimeMs|size|curFile` to skip redundant `loadBinaryTarget()` reloads. */
static QString makeBinaryStamp(const QString& binPath, const QString& curFile) {
    const QFileInfo fi(binPath);
    return QStringLiteral("%1|%2|%3|%4").arg(fi.absoluteFilePath()).arg(fi.lastModified().toMSecsSinceEpoch()).arg(fi.size()).arg(curFile);
}

/** @brief Resolves and caches the preferred MPI or GNU C/C++ compiler executable path. */
static QString resolveCompilerExecutable(bool isCFile) {
    static QString s_cCompiler, s_cxxCompiler;
    QString& cached = isCFile ? s_cCompiler : s_cxxCompiler;
    if (!cached.isEmpty() && QFileInfo(cached).isExecutable()) return cached;
    const QStringList dirs = {QStringLiteral("/usr/lib64/openmpi/bin"), QStringLiteral("/usr/lib/openmpi/bin"), QStringLiteral("/usr/lib64/mpich/bin"), QStringLiteral("/usr/lib/mpich/bin"), QStringLiteral("/usr/bin"), QStringLiteral("/usr/local/bin")};
    const QString mpi = isCFile ? QStringLiteral("mpicc") : QStringLiteral("mpicxx"), gnu = isCFile ? QStringLiteral("gcc") : QStringLiteral("g++");
    if ((cached = QStandardPaths::findExecutable(mpi)).isEmpty() && (cached = QStandardPaths::findExecutable(mpi, dirs)).isEmpty()) cached = QStandardPaths::findExecutable(gnu);
    return cached;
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
QString ensureWritableTutorialBinaryPath(const QString& sourcePath) {
    if (sourcePath.isEmpty()) return QString();
    const QFileInfo srcInfo(sourcePath);
    const QString baseName = srcInfo.completeBaseName(), companionBin = srcInfo.dir().filePath(baseName);
    if (!srcInfo.dir().exists() || !QFileInfo(srcInfo.dir().absolutePath()).isWritable()) {
        const QString cacheDir = QStringLiteral("/tmp/gridlock_tutorials"), targetBin = cacheDir + QStringLiteral("/") + baseName;
        QDir().mkpath(cacheDir);
        if (QFileInfo::exists(companionBin) && (!QFileInfo::exists(targetBin) || QFileInfo(targetBin).lastModified() < QFileInfo(companionBin).lastModified())) {
            QFile::remove(targetBin); QFile::copy(companionBin, targetBin);
            QFile::setPermissions(targetBin, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadGroup | QFile::ExeGroup | QFile::ReadOther | QFile::ExeOther);
        }
        return targetBin;
    }
    return companionBin;
}

/** @brief Resolves a relative or absolute workspace file path across current and parent directories. */
QString MainWindow::resolveWorkspacePath(const QString& rawPath) {
    for (QWidget* w : QApplication::topLevelWidgets())
        if (auto* mw = qobject_cast<MainWindow*>(w); mw && !mw->property("gl_menus_init").toBool()) {
            if (!mw->findChild<QAction*>(QStringLiteral("actionSignalsAndCatchpoints"))) mw->rebuildDynamicSourceLineMap();
            mw->setProperty("gl_menus_init", true);
        }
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

/** @brief Scans @p rootDir and common build/source subdirectories for runnable ELF binaries and C/C++ `main` sources. */
void discoverWorkspaceTargets(const QString& rootDir, QStringList* outElfs, QStringList* outMainSources) {
    static const QRegularExpression mainRe(QStringLiteral("\\bmain\\s*\\("));
    QList<QPair<QString, int>> queue = {{rootDir, 0}};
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
                if ((ext == QStringLiteral("cpp") || ext == QStringLiteral("cc") || ext == QStringLiteral("cxx") || ext == QStringLiteral("c")) && entry.size() <= 524288) {
                    QFile sf(canonFile);
                    if (sf.open(QIODevice::ReadOnly | QIODevice::Text) && QString::fromUtf8(sf.read(65536)).contains(mainRe)) {
                        seenSrcs.insert(canonFile); outMainSources->append(canonFile);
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
    if (!m_currentFile.trimmed().isEmpty()) {
        const QString resolvedCur = resolveWorkspacePath(m_currentFile), sib = findSiblingSourceFile(resolvedCur);
        return !sib.isEmpty() ? sib : resolvedCur;
    }
    if (m_targetSelector) {
        if (const QString selData = m_targetSelector->currentData().toString(); !selData.isEmpty() && selData != QStringLiteral("__open_binary__")) {
            const QString resolvedSel = resolveWorkspacePath(selData);
            if (const QString sib = findSiblingSourceFile(resolvedSel); !sib.isEmpty()) return sib;
            if (!isRunnableElfExecutable(resolvedSel)) return resolvedSel;
        }
    }
    return !m_activeWorkspaceDir.isEmpty() ? m_activeWorkspaceDir : resolveWorkspacePath(QStringLiteral("tutorial/inspection_demo.cpp"));
}

/** @brief Returns the resolved output executable binary path for the currently active target. */
QString MainWindow::activeTargetBinaryPath() const {
    if (m_targetSelector)
        if (const QString selData = m_targetSelector->currentData().toString(); !selData.isEmpty() && selData != QStringLiteral("__open_binary__"))
            if (const QString resolvedSel = resolveWorkspacePath(selData); isRunnableElfExecutable(resolvedSel)) return resolvedSel;
    const QString srcPath = activeTargetSourcePath();
    if (srcPath.isEmpty()) return m_loadedBinaryPath;
    const QFileInfo srcInfo(srcPath);
    if (srcInfo.isDir()) return !m_loadedBinaryPath.isEmpty() ? m_loadedBinaryPath : srcInfo.absoluteFilePath();
    return isCompilableCxxSource(srcInfo.suffix().toLower()) ? ensureWritableTutorialBinaryPath(srcInfo.absoluteFilePath()) : srcInfo.absoluteFilePath();
}

/** @brief Saves all modified primary and split editor tabs to disk prior to compilation. */
bool MainWindow::flushModifiedEditorsBeforeBuild() {
    if (!m_editorTabManager || !m_editorTabManager->hasModifiedTabs()) return true;
    (void)m_editorTabManager->saveAllModifiedTabs();
    if (!m_editorTabManager->hasModifiedTabs()) return true;
    const QString msg = QStringLiteral("[Build Aborted] Failed to save modified editor buffer(s) before compilation (untitled or read-only).");
    appendProgramOutput(-1, msg, true); flushProgramOutputBatch();
    if (m_gdbConsoleWidget) m_gdbConsoleWidget->appendDebuggerConsoleOutput(-1, msg, true);
    updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("BUILD ABORTED"));
    return false;
}

/** @brief Compiles the active C/C++ MPI target asynchronously with `-g -O0` and invokes @p onComplete on completion. */
void MainWindow::ensureTargetBinaryCompiledAsync(std::function<void(bool)> onComplete) {
    auto finish = [cb = std::move(onComplete)](bool ok) { if (cb) cb(ok); };
    if (!flushModifiedEditorsBeforeBuild()) { finish(false); return; }
    m_previewFixtureOnly = false; m_useRealBinaryTarget = true;
    QString srcPath = activeTargetSourcePath(), binPath = activeTargetBinaryPath();
    const QString binSibling = findSiblingSourceFile(binPath);
    if (!binSibling.isEmpty()) srcPath = binSibling;
    auto abortTarget = [this](const QString& msg, const QString& badge) {
        appendProgramOutput(-1, msg, true); flushProgramOutputBatch();
        if (m_gdbConsoleWidget) m_gdbConsoleWidget->appendDebuggerConsoleOutput(-1, msg, true);
        selectBottomToolGroup(QStringLiteral("Debug"));
        if (auto* po = findChild<QWidget*>(QStringLiteral("ProgramOutputDock")); po && m_bottomTabs) m_bottomTabs->setCurrentWidget(po);
        updateStatusTelemetry(m_currentSeekOrPc, badge); updateDebugToolbarState();
    };
    auto finalizeTarget = [this, binPath, abortTarget](bool compiled) -> bool {
        if (QString execErr; !validateTargetExecutableForLaunch(binPath, compiled, &execErr)) {
            abortTarget(QStringLiteral("[Launch Aborted] %1").arg(execErr), QStringLiteral("LAUNCH FAILED"));
            return false;
        }
        const QString absBinPath = QFileInfo(binPath).absoluteFilePath(), stamp = makeBinaryStamp(binPath, m_currentFile);
        if (compiled || !m_elfInspector || !m_elfInspector->isValid() || m_loadedBinaryPath != absBinPath || property("gl_bin_stamp").toString() != stamp) {
            if (!loadBinaryTarget(binPath)) return false;
            setProperty("gl_bin_stamp", stamp); rebuildDynamicSourceLineMap();
        } else if (m_dynamicLineToAddress.isEmpty() && !m_currentFile.isEmpty()) {
            rebuildDynamicSourceLineMap();
        }
        return true;
    };
    if (binPath.isEmpty()) { abortTarget(QStringLiteral("[Launch Aborted] No runnable target binary is selected."), QStringLiteral("LAUNCH FAILED")); finish(false); return; }
    const QFileInfo srcInfo(srcPath), binInfo(binPath);
    const QString srcExt = srcInfo.suffix().toLower();
    const bool directElfSelected = binSibling.isEmpty() && m_targetSelector && resolveWorkspacePath(m_targetSelector->currentData().toString()) == binInfo.absoluteFilePath() && isRunnableElfExecutable(binPath);
    const bool compilableSrc = !directElfSelected && !srcPath.isEmpty() && srcInfo.exists() && srcInfo.isFile() && !isNonCodeDataExtension(srcExt) && isCompilableCxxSource(srcExt);
    const bool needCompile = compilableSrc && (!binInfo.exists() || !binInfo.isFile() || binInfo.lastModified() < srcInfo.lastModified() || !binInfo.isExecutable());
    if (!needCompile) { finish(finalizeTarget(false)); return; }
    if (binInfo.exists() && binInfo.isDir()) { abortTarget(QStringLiteral("[Launch Aborted] Target is a directory: %1").arg(binInfo.absoluteFilePath()), QStringLiteral("LAUNCH FAILED")); finish(false); return; }
    const bool isCFile = srcExt == QStringLiteral("c"); const QString compiler = resolveCompilerExecutable(isCFile);
    if (compiler.isEmpty()) { abortTarget(QStringLiteral("[Build Failed] No C/C++ or MPI compiler (%1) found in PATH.").arg(isCFile ? QStringLiteral("mpicc/gcc") : QStringLiteral("mpicxx/g++")), QStringLiteral("BUILD FAILED")); finish(false); return; }

    if (m_activeCompileProcess && m_activeCompileProcess->state() != QProcess::NotRunning) {
        abortTarget(QStringLiteral("[Build Busy] A target compilation is already in progress."), QStringLiteral("COMPILING..."));
        finish(false);
        return;
    }
    auto* proc = new QProcess(this);
    m_activeCompileProcess = proc;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("PATH"), QStringLiteral("/usr/lib64/openmpi/bin:/usr/lib/openmpi/bin:/usr/lib64/mpich/bin:/usr/lib/mpich/bin:/usr/bin:/usr/local/bin:") + env.value(QStringLiteral("PATH")));
    proc->setProcessEnvironment(env);
    proc->setProcessChannelMode(QProcess::MergedChannels);

    auto diagBuf = std::make_shared<QString>();
    auto completed = std::make_shared<bool>(false);
    auto timedOut = std::make_shared<bool>(false);
    auto* timeoutTimer = new QTimer(proc);
    timeoutTimer->setSingleShot(true);
    timeoutTimer->setInterval(15000);
    const QPointer<MainWindow> self(this);

    connect(proc, &QProcess::readyReadStandardOutput, this, [self, proc, diagBuf]() {
        const QString chunk = QString::fromUtf8(proc->readAllStandardOutput());
        if (chunk.isEmpty()) return;
        diagBuf->append(chunk);
        if (self && !self->m_isShuttingDown && !self->m_isClosing) self->appendProgramOutput(-1, chunk, false);
    });
    auto settle = [self, proc, timeoutTimer, diagBuf, completed, timedOut, compiler, srcPath, binPath, abortTarget, finalizeTarget, finish](int exitCode, QProcess::ExitStatus exitStatus, bool failedToStart) mutable {
        if (*completed) return;
        *completed = true;
        timeoutTimer->stop();
        if (self && self->m_activeCompileProcess == proc) self->m_activeCompileProcess.clear();
        if (proc->bytesAvailable() > 0) diagBuf->append(QString::fromUtf8(proc->readAllStandardOutput()));
        const QString errStr = proc->errorString();
        proc->deleteLater();
        if (!self || self->m_isShuttingDown || self->m_isClosing) { finish(false); return; }
        const QString diag = diagBuf->trimmed();
        if (*timedOut || failedToStart || exitStatus != QProcess::NormalExit || exitCode != 0) {
            const int code = (*timedOut || failedToStart) ? -1 : exitCode;
            const QString detail = *timedOut ? QStringLiteral("Compiler timed out after 15 s.") : (diag.isEmpty() ? errStr : diag);
            abortTarget(QStringLiteral("[Build Failed (exit %1)] %2 -g -O0 \"%3\" -o \"%4\"\n%5").arg(code).arg(compiler, srcPath, binPath, detail), QStringLiteral("BUILD FAILED"));
            finish(false);
            return;
        }
        QFile::setPermissions(binPath, QFile::permissions(binPath) | QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadGroup | QFile::ExeGroup | QFile::ReadOther | QFile::ExeOther);
        finish(finalizeTarget(true));
    };
    connect(timeoutTimer, &QTimer::timeout, proc, [proc, timedOut, settle]() mutable {
        *timedOut = true;
        if (proc->state() != QProcess::NotRunning) proc->kill();
        settle(-1, QProcess::CrashExit, false);
    });
    connect(proc, &QProcess::errorOccurred, this, [settle](QProcess::ProcessError err) mutable {
        if (err == QProcess::FailedToStart) settle(-1, QProcess::CrashExit, true);
    });
    connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, [settle](int code, QProcess::ExitStatus st) mutable {
        settle(code, st, false);
    });
    updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("COMPILING..."));
    timeoutTimer->start();
    proc->start(compiler, {QStringLiteral("-g"), QStringLiteral("-O0"), srcPath, QStringLiteral("-o"), binPath});
}

/** @brief Compiles the active C/C++ MPI target on-demand while keeping the Qt event loop responsive. */
bool MainWindow::ensureTargetBinaryCompiled() {
    if (m_activeCompileProcess && m_activeCompileProcess->state() != QProcess::NotRunning) return false;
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
    ensureTargetBinaryCompiledAsync([state](bool ok) {
        state->result = ok;
        state->finished = true;
        if (state->loop && state->loop->isRunning()) state->loop->quit();
    });
    if (!state->finished) loop.exec();
    disconnect(destroyConn);
    if (quitConn) disconnect(quitConn);
    if (!state->finished && self && self->m_activeCompileProcess) {
        if (self->m_activeCompileProcess->state() != QProcess::NotRunning) {
            self->m_activeCompileProcess->kill();
            self->m_activeCompileProcess->waitForFinished(250);
        }
        self->m_activeCompileProcess.clear();
        return false;
    }
    return state->result;
}

/** @brief Selects an active target in `#toolbarTargetSelector` by name or path and loads its real ELF + DWARF info. */
bool MainWindow::selectTargetByName(const QString& targetName) {
    m_previewFixtureOnly = false; const QString query = targetName.trimmed();
    if (query.isEmpty() || !m_targetSelector) return false;
    int matchedIdx = -1;
    for (int i = 0; i < m_targetSelector->count(); ++i)
        if (const QString data = m_targetSelector->itemData(i).toString(); data != QStringLiteral("__open_binary__") && (m_targetSelector->itemText(i).contains(query, Qt::CaseInsensitive) || data.contains(query, Qt::CaseInsensitive))) { matchedIdx = i; break; }
    if (matchedIdx < 0) return false;
    if (m_targetSelector->currentIndex() != matchedIdx) { m_targetSelector->blockSignals(true); m_targetSelector->setCurrentIndex(matchedIdx); m_targetSelector->blockSignals(false); }
    m_targetSelector->setProperty("gl_confirmed_idx", matchedIdx);
    const QString resolvedPath = resolveWorkspacePath(m_targetSelector->itemData(matchedIdx).toString());
    m_targetSelector->setToolTip(QStringLiteral("Active Target: %1\nPath: %2").arg(m_targetSelector->itemText(matchedIdx), resolvedPath));
    if (QFileInfo(resolvedPath).isDir()) { m_currentFile.clear(); m_loadedBinaryPath.clear(); setProperty("gl_bin_stamp", QVariant()); if (m_debugSessionActive) stopTargetWorkflow(); return true; }
    if (m_disassemblyView) for (uint64_t oldBp : m_disassemblyView->bookmarkedAddresses()) m_disassemblyView->toggleBookmark(oldBp);
    if (const QString sib = findSiblingSourceFile(resolvedPath); !sib.isEmpty()) {
        m_currentFile = sib; loadSourceFile(sib); ensureTargetBinaryCompiled();
    } else if (isRunnableElfExecutable(resolvedPath)) {
        m_useRealBinaryTarget = true;
        const QString absResolved = QFileInfo(resolvedPath).absoluteFilePath(), stamp = makeBinaryStamp(resolvedPath, m_currentFile);
        if (!m_elfInspector || !m_elfInspector->isValid() || m_loadedBinaryPath != absResolved || property("gl_bin_stamp").toString() != stamp)
            if (loadBinaryTarget(resolvedPath)) setProperty("gl_bin_stamp", stamp);
    } else {
        m_currentFile = resolvedPath;
        QFile probe(resolvedPath);
        if (!(probe.open(QIODevice::ReadOnly) && probe.read(4) == QByteArrayLiteral("\x7f""ELF")) && QFileInfo(resolvedPath).isFile()) loadSourceFile(resolvedPath);
        static const QStringList kCompilableExts = {QStringLiteral("c"), QStringLiteral("cc"), QStringLiteral("cpp"), QStringLiteral("cxx"), QStringLiteral("cu"), QStringLiteral("f"), QStringLiteral("f90"), QStringLiteral("f95"), QStringLiteral("s")};
        if (kCompilableExts.contains(QFileInfo(resolvedPath).suffix().toLower())) ensureTargetBinaryCompiled();
    }
    if (SourceCodeView* sv = sourceCodeView())
        for (int bpLine : sv->breakpoints())
            if (const uint64_t addr = sourceLineToAddress(bpLine); m_disassemblyView && addr != 0ULL && !m_disassemblyView->isBookmarked(addr)) m_disassemblyView->toggleBookmark(addr);
    if (m_debugSessionActive) stopTargetWorkflow();
    return true;
}

/** @brief Atomically switches the active workspace directory, re-roots `ProjectExplorerWidget`, and discovers targets. */
bool MainWindow::switchWorkspaceDirectory(const QString& dirPath) {
    if (m_switchingWorkspace || dirPath.trimmed().isEmpty()) return false;
    const QFileInfo rawInfo(dirPath.trimmed());
    QDir dir = rawInfo.exists() ? (rawInfo.isDir() ? QDir(rawInfo.absoluteFilePath()) : rawInfo.dir())
                                : (rawInfo.fileName().endsWith(QStringLiteral(".toml"), Qt::CaseInsensitive) ? rawInfo.dir() : QDir(rawInfo.absoluteFilePath()));
    if (dir.dirName() == QStringLiteral(".gridlock")) dir.cdUp();
    if (!dir.exists()) return false;
    const QFileInfo dirInfo(dir.absolutePath());
    const QString resolvedDir = !dirInfo.canonicalFilePath().isEmpty() ? dirInfo.canonicalFilePath() : QDir::cleanPath(dirInfo.absoluteFilePath());
    if (m_editorTabManager && !m_editorTabManager->confirmCloseAllModifiedTabs()) return false;
    struct ReentrancyGuard { bool& flag; ~ReentrancyGuard() { flag = false; } } guard{m_switchingWorkspace};
    m_switchingWorkspace = true; m_sessionRestoredEmptyBps = false;
    if (!m_activeWorkspaceDir.isEmpty()) saveSession(false);
    if (m_debugSessionActive) stopTargetWorkflow();
    if (m_editorTabManager) m_editorTabManager->clearInlineVariableValues();
    clearAllInspectionDocks(m_variablesDockWidget, m_registerView, m_callStackDockWidget, m_mpiDiagnosticsWidget, networkLog(), m_memView, m_differentialGrid);
    m_cachedStackFrames.clear(); m_cachedThreads.clear(); m_selectedFrameLevel.clear();
    m_previewFixtureOnly = false; m_useRealBinaryTarget = false; m_elfInspector.reset(); m_loadedBinaryPath.clear(); setProperty("gl_bin_stamp", QVariant());
    if (m_differentialGrid) m_differentialGrid->clearWatches();
    if (m_editorTabManager && (m_currentFile.isEmpty() || !m_currentFile.startsWith(resolvedDir + QLatin1Char('/')))) { m_editorTabManager->clearAllTabs(); m_currentFile.clear(); }
    m_activeWorkspaceDir = resolvedDir; m_activeSessionFilePath = QDir(resolvedDir).filePath(QStringLiteral(".gridlock/workspace.toml"));
    gridlock::core::ClangdLspClient::instance().setWorkspaceRoot(resolvedDir);
    if (m_projectExplorerWidget && (m_projectExplorerWidget->rootPath() != resolvedDir || m_projectExplorerWidget->isSymbolsMode() || m_projectExplorerWidget->isStringsMode()))
        m_projectExplorerWidget->setRootPath(resolvedDir);
    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.setWorkspace(resolvedDir); cfg.setLastOpenDir(resolvedDir); m_persistentBreakpoints = cfg.getBreakpoints();
    if (m_pluginManager != nullptr) { m_pluginManager->discoverAndLoad(); rebuildToolsPluginsMenu(); }
    const auto loadedPs = cfg.loadProjectSettings();
    for (const auto& w : loadedPs.watchExpressions) if (m_differentialGrid) m_differentialGrid->addVariableColumn(QString::fromStdString(w));
    if (m_terminalDock) { const QString psWd = QString::fromStdString(loadedPs.workingDirectory); m_terminalDock->setWorkingDirectory((!psWd.isEmpty() && QDir(psWd).exists()) ? psWd : resolvedDir); }
    const QString folderName = QFileInfo(resolvedDir).fileName();
    setWindowTitle(QStringLiteral("GridLock - %1").arg(folderName.isEmpty() ? resolvedDir : folderName));
    QStringList elfTargets, mainSources; discoverWorkspaceTargets(resolvedDir, &elfTargets, &mainSources);
    if (m_targetSelector) {
        m_targetSelector->blockSignals(true); m_targetSelector->clear();
        for (const QString& elfPath : elfTargets) {
            const QString relDir = QDir(resolvedDir).relativeFilePath(QFileInfo(elfPath).absolutePath());
            m_targetSelector->addItem((relDir.isEmpty() || relDir == QStringLiteral(".")) ? QStringLiteral("%1 (ELF)").arg(QFileInfo(elfPath).fileName()) : QStringLiteral("%1 (%2)").arg(QFileInfo(elfPath).fileName(), relDir), elfPath);
        }
        for (const QString& srcPath : mainSources)
            m_targetSelector->addItem(elfTargets.isEmpty() ? QFileInfo(srcPath).fileName() : QStringLiteral("%1 (Source)").arg(QDir(resolvedDir).relativeFilePath(srcPath)), srcPath);
        if (m_targetSelector->count() == 0) m_targetSelector->addItem(QStringLiteral("%1 (Workspace)").arg(folderName.isEmpty() ? QStringLiteral("Workspace") : folderName), resolvedDir);
        m_targetSelector->addItem(QStringLiteral("Open ELF / Binary..."), QStringLiteral("__open_binary__"));
        m_targetSelector->setCurrentIndex(0); m_targetSelector->setProperty("gl_confirmed_idx", 0); m_targetSelector->blockSignals(false);
    }
    if (!mainSources.isEmpty() && m_currentFile.isEmpty()) loadSourceFile(mainSources.first());
    if (!elfTargets.isEmpty()) {
        m_previewFixtureOnly = false; m_useRealBinaryTarget = true;
        if (loadBinaryTarget(elfTargets.first())) setProperty("gl_bin_stamp", makeBinaryStamp(elfTargets.first(), m_currentFile));
        if (!mainSources.isEmpty() && m_elfInspector && m_elfInspector->isValid() && m_dwarfLineToAddress.isEmpty()) {
            m_elfInspector->disassembleSymbol(QStringLiteral("main"), QFileInfo(mainSources.first()).fileName(), &m_dwarfLineToAddress, &m_dwarfAddressToLine);
            rebuildDynamicSourceLineMap();
        }
    } else {
        if (m_projectExplorerWidget) { m_projectExplorerWidget->setSymbols({}); m_projectExplorerWidget->setStrings({}); }
        if (m_disassemblyView) m_disassemblyView->clear();
        if (auto* rf = DynamicAddressRibbonFilter::fromNavBar(m_addressNavBar)) rf->updateFromBinaryAndSession(nullptr, false);
    }
    if (!m_debugSessionActive && m_serverRackView) m_serverRackView->setSessionIdle(m_rankCountSpin ? m_rankCountSpin->value() : 8);
    if (m_projectExplorerWidget) m_projectExplorerWidget->setSymbolsMode(false);
    recordRecentWorkspace(resolvedDir); syncDisassemblyDecompilerVisibility(true); return true;
}

/** @brief Detects the build system ("Meson", "CMake", "Make", or "SingleFileMPI") for @p targetPath. */
QString MainWindow::detectBuildSystem(const QString& targetPath) const {
    const QString root = !m_activeWorkspaceDir.isEmpty() ? m_activeWorkspaceDir : QDir::currentPath(), resolved = targetPath.trimmed().isEmpty() ? root : resolveWorkspacePath(targetPath);
    const QFileInfo info(resolved);
    QList<QDir> dirs = {QDir(info.isDir() ? info.absoluteFilePath() : info.absolutePath())};
    if (!m_activeWorkspaceDir.isEmpty() && resolved.startsWith(m_activeWorkspaceDir)) dirs.append(QDir(m_activeWorkspaceDir));
    for (const QDir& d : dirs) {
        if (d.exists(QStringLiteral("meson.build"))) return QStringLiteral("Meson");
        if (d.exists(QStringLiteral("CMakeLists.txt"))) return QStringLiteral("CMake");
        if (d.exists(QStringLiteral("Makefile")) || d.exists(QStringLiteral("GNUmakefile"))) return QStringLiteral("Make");
    }
    return QStringLiteral("SingleFileMPI");
}

/** @brief Constructs the shell build command for a project directory or standalone source file. */
QString MainWindow::buildCommandForPath(const QString& targetPath) const {
    const QString buildSys = detectBuildSystem(targetPath), root = !m_activeWorkspaceDir.isEmpty() ? m_activeWorkspaceDir : QDir::currentPath(), resolved = targetPath.trimmed().isEmpty() ? root : resolveWorkspacePath(targetPath);
    const QFileInfo info(resolved);
    QString dirPath = info.isDir() ? info.absoluteFilePath() : info.absolutePath();
    if (!m_activeWorkspaceDir.isEmpty() && resolved.startsWith(m_activeWorkspaceDir) && !QDir(dirPath).exists(QStringLiteral("meson.build")) && !QDir(dirPath).exists(QStringLiteral("CMakeLists.txt")) && !QDir(dirPath).exists(QStringLiteral("Makefile"))) dirPath = m_activeWorkspaceDir;
    const QDir dir(dirPath);
    if (buildSys == QStringLiteral("Meson")) {
        for (const QString& b : {QStringLiteral("build_meson"), QStringLiteral("builddir"), QStringLiteral("build")})
            if (dir.exists(b + QStringLiteral("/build.ninja"))) return QStringLiteral("ninja -C \"%1/%2\"").arg(dirPath, b);
        return QStringLiteral("meson setup \"%1/builddir\" \"%1\" && ninja -C \"%1/builddir\"").arg(dirPath);
    }
    if (buildSys == QStringLiteral("CMake")) return QStringLiteral("cmake -S \"%1\" -B \"%1/%2\" -DCMAKE_BUILD_TYPE=Debug && cmake --build \"%1/%2\" -j").arg(dirPath, dir.exists(QStringLiteral("build_cmake")) ? QStringLiteral("build_cmake") : QStringLiteral("build"));
    if (buildSys == QStringLiteral("Make")) return QStringLiteral("make -C \"%1\" -j").arg(dirPath);
    QString singleSrc = !info.isDir() ? info.absoluteFilePath() : activeTargetSourcePath();
    if (const QString sib = findSiblingSourceFile(singleSrc); !sib.isEmpty()) singleSrc = sib;
    const QFileInfo srcInfo(singleSrc); const bool isC = srcInfo.suffix().compare(QStringLiteral("c"), Qt::CaseInsensitive) == 0;
    const QString resolvedCc = resolveCompilerExecutable(isC), cc = resolvedCc.isEmpty() ? (isC ? QStringLiteral("gcc") : QStringLiteral("g++")) : QFileInfo(resolvedCc).fileName();
    return QStringLiteral("%1 -g -O0 \"%2\" -o \"%3\"").arg(cc, srcInfo.absoluteFilePath(), srcInfo.dir().filePath(srcInfo.completeBaseName()));
}

/** @brief Constructs the shell clean command for a project directory or standalone source file. */
QString MainWindow::cleanCommandForPath(const QString& targetPath) const {
    const QString buildSys = detectBuildSystem(targetPath), resolvedPath = targetPath.trimmed().isEmpty() ? QDir::currentPath() : resolveWorkspacePath(targetPath);
    const QFileInfo info(resolvedPath); const QString dirPath = info.isDir() ? info.absoluteFilePath() : info.absolutePath(); const QDir dir(dirPath);
    if (buildSys == QStringLiteral("Meson")) return QStringLiteral("ninja -C \"%1/%2\" -t clean").arg(dirPath, (dir.exists(QStringLiteral("build/build.ninja")) && !dir.exists(QStringLiteral("builddir/build.ninja"))) ? QStringLiteral("build") : QStringLiteral("builddir"));
    if (buildSys == QStringLiteral("CMake")) return QStringLiteral("cmake --build \"%1/build\" --target clean").arg(dirPath);
    if (buildSys == QStringLiteral("Make")) return QStringLiteral("make clean -C \"%1\"").arg(dirPath);
    QString singleSrc = !info.isDir() ? info.absoluteFilePath() : activeTargetSourcePath();
    if (const QString sib = findSiblingSourceFile(singleSrc); !sib.isEmpty()) singleSrc = sib;
    const QFileInfo srcInfo(singleSrc); return QStringLiteral("rm -f \"%1\"").arg(srcInfo.dir().filePath(srcInfo.completeBaseName()));
}

/** @brief Switches BottomConsoleTabs to Terminal and dispatches the detected build command without competing compilations. */
bool MainWindow::buildTargetWorkflow() {
    if (!m_terminalDock || !flushModifiedEditorsBeforeBuild()) return false;
    const QString targetPath = activeTargetSourcePath(), buildSys = detectBuildSystem(targetPath), cmd = buildCommandForPath(targetPath);
    if (cmd.isEmpty()) return false;
    selectBottomToolGroup(QStringLiteral("Terminal")); if (m_bottomTabs) m_bottomTabs->setCurrentWidget(m_terminalDock);
    m_terminalDock->sendCommand(cmd);
    updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("BUILDING [%1]").arg(buildSys)); return true;
}

/** @brief Switches BottomConsoleTabs to Terminal and dispatches the detected clean command. */
bool MainWindow::cleanTargetWorkflow() {
    if (!m_terminalDock) return false;
    const QString targetPath = activeTargetSourcePath(), buildSys = detectBuildSystem(targetPath), cmd = cleanCommandForPath(targetPath);
    if (cmd.isEmpty()) return false;
    selectBottomToolGroup(QStringLiteral("Terminal")); if (m_bottomTabs) m_bottomTabs->setCurrentWidget(m_terminalDock);
    m_terminalDock->sendCommand(cmd); updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("CLEANING [%1]").arg(buildSys)); return true;
}

/** @brief Switches BottomConsoleTabs to Terminal and dispatches a chained clean && build command. */
bool MainWindow::rebuildTargetWorkflow() {
    if (!m_terminalDock || !flushModifiedEditorsBeforeBuild()) return false;
    const QString targetPath = activeTargetSourcePath(), buildSys = detectBuildSystem(targetPath), cleanCmd = cleanCommandForPath(targetPath), buildCmd = buildCommandForPath(targetPath);
    if (cleanCmd.isEmpty() || buildCmd.isEmpty()) return false;
    selectBottomToolGroup(QStringLiteral("Terminal")); if (m_bottomTabs) m_bottomTabs->setCurrentWidget(m_terminalDock);
    m_terminalDock->sendCommand(QStringLiteral("%1 && %2").arg(cleanCmd, buildCmd));
    updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("BUILDING [%1]").arg(buildSys)); return true;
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
    m_remoteDialogState = st;
}

void MainWindow::saveRemoteTargetDialogState(const RemoteTargetDialogState& state) {
    m_remoteDialogState = state;
    m_remoteDialogState.initialized = true;
    QSettings s(QStringLiteral("gridlock"), QStringLiteral("debugger"));
    s.beginGroup(QStringLiteral("RemoteTarget"));
    s.setValue(QStringLiteral("target_name"), m_remoteDialogState.targetName);
    s.setValue(QStringLiteral("endpoints"), m_remoteDialogState.endpoints);
    s.setValue(QStringLiteral("symbol_binary"), m_remoteDialogState.localSymbolBinary);
    s.setValue(QStringLiteral("gdb_binary"), m_remoteDialogState.gdbBinary);
    s.setValue(QStringLiteral("protocol_mode"), m_remoteDialogState.extendedRemote ? QStringLiteral("extended-remote") : QStringLiteral("remote"));
    s.setValue(QStringLiteral("auto_connect"), m_remoteDialogState.autoConnect);
    s.setValue(QStringLiteral("remote_tab_active"), m_remoteDialogState.remoteTabActive);
    s.beginWriteArray(QStringLiteral("path_substitutions"), static_cast<int>(m_remoteDialogState.pathSubstitutions.size()));
    for (int i = 0; i < m_remoteDialogState.pathSubstitutions.size(); ++i) {
        s.setArrayIndex(i);
        s.setValue(QStringLiteral("from"), m_remoteDialogState.pathSubstitutions[i].first);
        s.setValue(QStringLiteral("to"), m_remoteDialogState.pathSubstitutions[i].second);
    }
    s.endArray();
    s.endGroup();
    s.sync();
}

bool MainWindow::attachToProcessWorkflow(qint64 explicitPid) { return attachToRunningProcesses(explicitPid > 0 ? QList<qint64>{explicitPid} : QList<qint64>{}); }

bool MainWindow::attachToRunningProcesses(const QList<qint64>& explicitPids) {
    QList<ProcessEntry> targets;
    if (explicitPids.isEmpty()) {
        AttachProcessDialog dlg(this);
        if (dlg.exec() != QDialog::Accepted) return false;
        if (dlg.isRemoteTargetTabActive()) return attachToRemoteTargets(dlg.selectedRemoteTargets());
        targets = dlg.selectedProcesses();
    } else {
        for (int i = 0; i < explicitPids.size(); ++i) {
            if (explicitPids[i] <= 0) continue;
            ProcessEntry e; e.pid = static_cast<pid_t>(explicitPids[i]); e.mpiRank = i; e.mpiWorldSize = static_cast<int>(explicitPids.size());
            e.executablePath = QFileInfo(QStringLiteral("/proc/%1/exe").arg(e.pid)).symLinkTarget(); targets.append(e);
        }
    }
    if (targets.isEmpty()) return false;
    if (m_debugSessionActive || m_remoteAttachSession) stopTargetWorkflow();
    m_remoteAttachSession = false;
    syncCoordinatorWithConfig(); if (!m_coordinator) return false;
    const bool attached = qobject_cast<GdbRankCoordinator*>(m_coordinator) ? qobject_cast<GdbRankCoordinator*>(m_coordinator)->attachToProcesses(targets)
                        : (qobject_cast<DapCoordinator*>(m_coordinator) ? qobject_cast<DapCoordinator*>(m_coordinator)->attachToProcesses(targets) : m_coordinator->attachToProcess(static_cast<qint64>(targets.first().pid)));
    if (!attached) return false;
    const int rankCount = targets.size(); m_debugSessionActive = true; m_focusedRank = 0; m_latestStates.clear(); QList<RankState> rankStates;
    if (m_mpiDiagnosticsWidget) m_mpiDiagnosticsWidget->beginLiveSession(rankCount);
    for (int r = 0; r < rankCount; ++r) {
        RankState st; st.rankId = r; st.currentState = QStringLiteral("stopped"); m_latestStates[r] = st; rankStates.append(st);
        if (m_mpiDiagnosticsWidget) m_mpiDiagnosticsWidget->updateLiveRankRow(r, static_cast<qint64>(targets[r].pid), QStringLiteral("PAUSED"), QStringLiteral("attached"), QStringLiteral("LOCAL PID"), QStringLiteral("0x00000000"), rankCount);
    }
    if (m_serverRackView) m_serverRackView->updateRanks(rankStates);
    if (m_memView) m_memView->setSourceModeLabel(QStringLiteral("LIVE RANK 0 (PID %1)").arg(targets.first().pid));
    if (m_gdbConsoleWidget) m_gdbConsoleWidget->ensureRankCount(rankCount);
    m_coordinator->requestStackAndThreads(0); updateDebugToolbarState();
    updateStatusTelemetry(QStringLiteral("0x00000000"), QStringLiteral("ATTACHED (%1 RANK%2)").arg(rankCount).arg(rankCount > 1 ? QStringLiteral("S") : QString()));
    refreshStatusBarMemoryTelemetry(); return true;
}

bool MainWindow::attachToRemoteTargets(const QList<RemoteTargetSpec>& explicitTargets) {
    if (explicitTargets.isEmpty()) return false;
    if (m_debugSessionActive || m_remoteAttachSession) stopTargetWorkflow();
    gridlock::core::ConfigManager::instance().setDebuggerEngine(QStringLiteral("gdb")); syncCoordinatorWithConfig();
    auto* gdbCoord = qobject_cast<GdbRankCoordinator*>(m_coordinator);
    if (!gdbCoord) return false;

    if (m_editorTabManager) {
        for (int i = m_editorTabManager->count() - 1; i >= 0; --i) {
            if (m_editorTabManager->isTabModified(i)) continue;
            const QWidget* w = m_editorTabManager->widget(i);
            const QString tabPath = w ? w->property("absolutePath").toString() : QString();
            const QString title = m_editorTabManager->tabText(i);
            if (tabPath.contains(QStringLiteral("/tutorial/")) || tabPath.startsWith(QStringLiteral("tutorial/")) ||
                title.contains(QStringLiteral("Welcome"), Qt::CaseInsensitive) ||
                title.contains(QStringLiteral("Tutorial"), Qt::CaseInsensitive)) {
                emit m_editorTabManager->tabCloseRequested(i);
            }
        }
    }

    const QString symBin = explicitTargets.first().localSymbolBinary.trimmed();
    if (!symBin.isEmpty() && QFileInfo::exists(symBin)) {
        loadBinaryTarget(symBin);
        if (const QString sibSrc = findSiblingSourceFile(symBin); !sibSrc.isEmpty() && QFileInfo::exists(sibSrc)) {
            loadSourceFile(sibSrc);
        }
    } else if (symBin.isEmpty()) {
        m_useRealBinaryTarget = false;
        m_loadedBinaryPath.clear();
    }
    if (!symBin.isEmpty() && m_editorTabManager) {
        for (SourceCodeView* sv : m_editorTabManager->openViews()) {
            if (!sv || sv->currentFile().isEmpty()) continue;
            for (int bpLine : sv->breakpoints()) {
                const auto bm = sv->breakpointInfoForLine(bpLine);
                if (bm.temporary) gdbCoord->insertTemporaryBreakpoint(sv->currentFile(), bpLine, sv->breakpointCondition(bpLine), sv->breakpointRankFilterForLine(bpLine));
                else gdbCoord->setBreakpoint(sv->currentFile(), bpLine, sv->breakpointCondition(bpLine), sv->breakpointRankFilterForLine(bpLine));
                if (!bm.enabled) gdbCoord->setBreakpointEnabled(sv->currentFile(), bpLine, false);
            }
        }
    }
    if (!gdbCoord->attachToRemoteTargets(explicitTargets)) return false;

    const int rankCount = explicitTargets.size();
    m_debugSessionActive = true; m_remoteAttachSession = true; m_focusedRank = 0; m_latestStates.clear();
    QList<RankState> rankStates;
    if (m_mpiDiagnosticsWidget) m_mpiDiagnosticsWidget->beginLiveSession(rankCount);
    for (int r = 0; r < rankCount; ++r) {
        RankState st; st.rankId = r; st.currentState = QStringLiteral("stopped"); m_latestStates[r] = st; rankStates.append(st);
        if (m_mpiDiagnosticsWidget) m_mpiDiagnosticsWidget->updateLiveRankRow(r, 0, QStringLiteral("PAUSED"), QStringLiteral("remote"), explicitTargets[r].endpoint, QStringLiteral("0x00000000"), rankCount);
    }
    if (m_serverRackView) { m_serverRackView->updateRanks(rankStates); m_serverRackView->selectRank(0); }
    if (m_workspacePerspective == QStringLiteral("Source")) setWorkspacePerspective(QStringLiteral("Debug"));
    if (m_disassemblyView) {
        m_disassemblyView->setVisible(true);
        if (auto* ms = findChild<QSplitter*>(QStringLiteral("MasterHorizontalSplitter")); ms && ms->count() >= 2 && ms->sizes().value(1) == 0)
            ms->setSizes({440, 520});
    }
    if (m_memView) m_memView->setSourceModeLabel(QStringLiteral("REMOTE RANK 0 (%1)").arg(explicitTargets.first().endpoint));
    if (m_gdbConsoleWidget) m_gdbConsoleWidget->ensureRankCount(rankCount);
    updateDebugToolbarState(); syncRankCountChrome(rankCount); syncExecutionScopeUi();
    updateStatusTelemetry(QStringLiteral("0x00000000"), QStringLiteral("REMOTE (%1)").arg(explicitTargets.first().endpoint));
    refreshStatusBarMemoryTelemetry(); return true;
}

bool MainWindow::onSubmitSlurmJob(const QString& explicitBinaryPath) {
    if (m_debugSessionActive || m_remoteAttachSession) stopTargetWorkflow();
    auto& cfg = gridlock::core::ConfigManager::instance();
    const auto isSourceOrConfigFile = [](const QString& path) {
        const QString ext = QFileInfo(path).suffix().toLower();
        return isCompilableCxxSource(ext) || isNonCodeDataExtension(ext) ||
               ext == QStringLiteral("h") || ext == QStringLiteral("hpp") ||
               ext == QStringLiteral("hh") || ext == QStringLiteral("hxx") ||
               ext == QStringLiteral("sbatch") || ext == QStringLiteral("slurm") ||
               ext == QStringLiteral("sh") || ext == QStringLiteral("toml");
    };
    const auto isUsableBinary = [&](const QString& path) {
        if (path.trimmed().isEmpty() || isSourceOrConfigFile(path)) return false;
        const QFileInfo fi(path);
        return fi.exists() && fi.isFile() && fi.isExecutable();
    };

    QString binPath = explicitBinaryPath.trimmed();
    if (binPath.isEmpty()) {
        const QString srcPath = activeTargetSourcePath();
        if (!srcPath.isEmpty() && isCompilableCxxSource(QFileInfo(srcPath).suffix().toLower())) {
            if (!ensureTargetBinaryCompiled()) return false;
        }
        binPath = activeTargetBinaryPath();
        if (!isUsableBinary(binPath) && isUsableBinary(m_loadedBinaryPath)) binPath = m_loadedBinaryPath;
        if (!isUsableBinary(binPath)) {
            const QString projBin = resolveWorkspacePath(QString::fromStdString(cfg.loadProjectSettings().targetBinary));
            if (isUsableBinary(projBin)) binPath = projBin;
        }
        if (!isUsableBinary(binPath) && (!qApp || !qApp->property("gridlock_non_interactive_slurm").toBool())) {
            binPath = QFileDialog::getOpenFileName(
                this, tr("Select Compiled Target Executable for Slurm Job"),
                m_activeWorkspaceDir.isEmpty() ? QDir::currentPath() : m_activeWorkspaceDir,
                tr("Executables (*);;All Files (*)"), nullptr, QFileDialog::DontUseNativeDialog);
        }
    } else {
        binPath = QFileInfo(binPath).absoluteFilePath();
    }

    selectBottomToolGroup(QStringLiteral("MPI"));
    if (m_spackManager && m_bottomTabs) {
        m_bottomTabs->setCurrentWidget(m_spackManager);
        if (auto* hpcCon = dynamic_cast<HpcConsoleWidget*>(m_spackManager)) hpcCon->setViewMode(QStringLiteral("Raw"));
    }

    if (!isUsableBinary(binPath)) {
        const QString err = QStringLiteral("No compiled target executable is selected for Slurm submission.");
        if (m_spackManager) m_spackManager->appendMessage(err, true);
        appendProgramOutput(-1, QStringLiteral("[Slurm] %1").arg(err), true);
        flushProgramOutputBatch();
        updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("SLURM ABORTED"));
        return false;
    }

    const QFileInfo binInfo(binPath);
    const QString absBin = binInfo.absoluteFilePath();
    const auto ps = cfg.loadProjectSettings();
    const QString targetArgs = cfg.programArgs(absBin).trimmed();
    QString workDir = QString::fromStdString(ps.workingDirectory).trimmed();
    if (workDir.isEmpty()) workDir = m_activeWorkspaceDir.trimmed();
    if (workDir.isEmpty()) workDir = binInfo.absolutePath();

    const auto slurmCfg = cfg.getSlurmSettings();
    if (auto* slurmBackend = dynamic_cast<gridlock::core::LocalSlurmBackend*>(m_hpcBackend)) {
        slurmBackend->submitDebugJob(slurmCfg.scriptTemplate, absBin, targetArgs, workDir);
        updateDebugToolbarState();
        return true;
    }
    if (m_hpcBackend) {
        const QString rendered = HpcIntegrationSettingsPage::substituteTargetBinary(
            slurmCfg.scriptTemplate, absBin, targetArgs);
        m_hpcBackend->submitSlurmJob(rendered);
        return true;
    }
    return false;
}

}  // namespace gridlock::ui
