/**
 * @file WorkspaceGitBranchProbe.cpp
 * @brief Implementation of lightweight, non-blocking multi-VCS workspace status probing.
 */

#include "WorkspaceGitBranchProbe.hpp"
#include "../git/GitCommandSafety.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

namespace gridlock::core::utils {
namespace {

bool isHexCommitHash(const QString& s) {
    if (s.size() < 7 || s.size() > 64) return false;
    for (qsizetype i = 0; i < s.size(); ++i) {
        const char16_t u = s.at(i).unicode();
        const bool ok = (u >= u'0' && u <= u'9') || (u >= u'a' && u <= u'f') || (u >= u'A' && u <= u'F');
        if (!ok) return false;
    }
    return true;
}

QString readFirstTrimmedLine(const QString& filePath) {
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return QString();
    return QString::fromUtf8(f.readLine(4096)).trimmed();
}

QString resolveGitDirFromEntry(const QString& gitEntryPath) {
    const QFileInfo fi(gitEntryPath);
    if (fi.isDir()) {
        return fi.canonicalFilePath().isEmpty() ? fi.absoluteFilePath() : fi.canonicalFilePath();
    }
    if (!fi.isFile()) return QString();

    const QString firstLine = readFirstTrimmedLine(fi.absoluteFilePath());
    static const QString kPrefix = QStringLiteral("gitdir:");
    if (!firstLine.startsWith(kPrefix, Qt::CaseInsensitive)) return QString();

    const QString rawTarget = firstLine.mid(kPrefix.size()).trimmed();
    if (rawTarget.isEmpty()) return QString();
    const QDir baseDir = fi.dir();
    const QString resolved = QFileInfo(rawTarget).isAbsolute()
                                 ? rawTarget
                                 : baseDir.absoluteFilePath(rawTarget);
    const QFileInfo targetInfo(resolved);
    if (!targetInfo.exists() || !targetInfo.isDir()) return QString();
    return targetInfo.canonicalFilePath().isEmpty() ? targetInfo.absoluteFilePath()
                                                    : targetInfo.canonicalFilePath();
}

GitBranchSnapshot parseGitDir(const QString& gitDir) {
    GitBranchSnapshot snap;
    const QString headPath = QDir(gitDir).filePath(QStringLiteral("HEAD"));
    const QString headLine = readFirstTrimmedLine(headPath);
    if (headLine.isEmpty()) return snap;

    snap.inGitRepo = true;
    snap.vcsKind = QStringLiteral("GIT");
    snap.gitDir = gitDir;
    snap.headFilePath = headPath;

    static const QString kRefPrefix = QStringLiteral("ref:");
    if (headLine.startsWith(kRefPrefix, Qt::CaseInsensitive)) {
        const QString refRel = headLine.mid(kRefPrefix.size()).trimmed();
        static const QString kHeadsPrefix = QStringLiteral("refs/heads/");
        static const QString kRefsPrefix = QStringLiteral("refs/");
        if (refRel.startsWith(kHeadsPrefix)) snap.branchName = refRel.mid(kHeadsPrefix.size());
        else if (refRel.startsWith(kRefsPrefix)) snap.branchName = refRel.mid(kRefsPrefix.size());
        else snap.branchName = refRel;
        snap.detachedHead = false;
        const QString directRef = QDir(gitDir).filePath(refRel);
        if (QFileInfo::exists(directRef)) snap.refFilePath = directRef;
    } else if (isHexCommitHash(headLine)) {
        snap.detachedHead = true;
        snap.branchName = QStringLiteral("@%1").arg(headLine.left(7));
    } else {
        snap.inGitRepo = false;
    }
    return snap;
}

QString readP4ClientFromConfig(const QString& p4ConfigPath) {
    QFile f(p4ConfigPath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return QString();
    while (!f.atEnd()) {
        const QString line = QString::fromUtf8(f.readLine(1024)).trimmed();
        if (line.startsWith(QStringLiteral("P4CLIENT="), Qt::CaseInsensitive)) {
            return line.mid(9).trimmed();
        }
    }
    return QString();
}

}  // namespace

WorkspaceGitBranchProbe::WorkspaceGitBranchProbe(QObject* parent) : QObject(parent) {
    m_watcher = new QFileSystemWatcher(this);
    m_debounceTimer = new QTimer(this);
    m_debounceTimer->setSingleShot(true);
    m_debounceTimer->setInterval(40);
    m_procTimeoutTimer = new QTimer(this);
    m_procTimeoutTimer->setSingleShot(true);
    m_procTimeoutTimer->setInterval(1500);

    connect(m_watcher, &QFileSystemWatcher::fileChanged, this, [this](const QString&) {
        if (m_debounceTimer) m_debounceTimer->start();
    });
    connect(m_watcher, &QFileSystemWatcher::directoryChanged, this, [this](const QString&) {
        if (m_debounceTimer) m_debounceTimer->start();
    });
    connect(m_debounceTimer, &QTimer::timeout, this, &WorkspaceGitBranchProbe::refresh);
    connect(m_procTimeoutTimer, &QTimer::timeout, this, &WorkspaceGitBranchProbe::cancelAsyncDirtyCheck);
}

WorkspaceGitBranchProbe::~WorkspaceGitBranchProbe() {
    cancelAsyncDirtyCheck();
}

GitBranchSnapshot WorkspaceGitBranchProbe::inspectDirectory(const QString& startPath) {
    GitBranchSnapshot snap;
    const QString trimmed = startPath.trimmed();
    if (trimmed.isEmpty()) return snap;

    const QFileInfo startInfo(trimmed);
    if (!startInfo.exists()) return snap;

    const QString p4ConfigName = qEnvironmentVariable("P4CONFIG", QStringLiteral(".p4config"));
    QDir cursor(startInfo.isDir() ? startInfo.absoluteFilePath() : startInfo.absolutePath());

    for (int depth = 0; depth < 64; ++depth) {
        // 1. Git (`.git` dir or worktree/submodule `gitdir:` file)
        if (const QString p = cursor.filePath(QStringLiteral(".git")); QFileInfo::exists(p)) {
            if (const QString gd = resolveGitDirFromEntry(p); !gd.isEmpty()) {
                return parseGitDir(gd);
            }
        }
        // 2. Jujutsu (`.jj/`)
        if (const QString p = cursor.filePath(QStringLiteral(".jj")); QFileInfo(p).isDir()) {
            snap.inGitRepo = true;
            snap.vcsKind = QStringLiteral("JJ");
            snap.gitDir = p;
            snap.branchName = QStringLiteral("workspace");
            return snap;
        }
        // 3. Mercurial (`.hg/`)
        if (const QString p = cursor.filePath(QStringLiteral(".hg")); QFileInfo(p).isDir()) {
            snap.inGitRepo = true;
            snap.vcsKind = QStringLiteral("HG");
            snap.gitDir = p;
            snap.headFilePath = QDir(p).filePath(QStringLiteral("branch"));
            const QString br = readFirstTrimmedLine(snap.headFilePath);
            snap.branchName = br.isEmpty() ? QStringLiteral("default") : br;
            return snap;
        }
        // 4. Sapling (`.sl/`)
        if (const QString p = cursor.filePath(QStringLiteral(".sl")); QFileInfo(p).isDir()) {
            snap.inGitRepo = true;
            snap.vcsKind = QStringLiteral("SL");
            snap.gitDir = p;
            snap.headFilePath = QDir(p).filePath(QStringLiteral("bookmarks.current"));
            const QString bm = readFirstTrimmedLine(snap.headFilePath);
            snap.branchName = bm.isEmpty() ? QStringLiteral("main") : bm;
            return snap;
        }
        // 5. Subversion (`.svn/`)
        if (const QString p = cursor.filePath(QStringLiteral(".svn")); QFileInfo(p).isDir()) {
            snap.inGitRepo = true;
            snap.vcsKind = QStringLiteral("SVN");
            snap.gitDir = p;
            snap.branchName = QStringLiteral("working-copy");
            return snap;
        }
        // 6. Fossil (`.fslckout` / `_FOSSIL_`)
        for (const QString& fname : {QStringLiteral(".fslckout"), QStringLiteral("_FOSSIL_")}) {
            if (const QString p = cursor.filePath(fname); QFileInfo(p).isFile()) {
                snap.inGitRepo = true;
                snap.vcsKind = QStringLiteral("FOSSIL");
                snap.gitDir = cursor.absolutePath();
                snap.headFilePath = p;
                snap.branchName = QStringLiteral("checkout");
                return snap;
            }
        }
        // 7. Pijul (`.pijul/`)
        if (const QString p = cursor.filePath(QStringLiteral(".pijul")); QFileInfo(p).isDir()) {
            snap.inGitRepo = true;
            snap.vcsKind = QStringLiteral("PIJUL");
            snap.gitDir = p;
            snap.headFilePath = QDir(p).filePath(QStringLiteral("config"));
            snap.branchName = QStringLiteral("main");
            return snap;
        }
        // 8. Plastic SCM (`.plastic/`)
        if (const QString p = cursor.filePath(QStringLiteral(".plastic")); QFileInfo(p).isDir()) {
            snap.inGitRepo = true;
            snap.vcsKind = QStringLiteral("PLASTIC");
            snap.gitDir = p;
            snap.branchName = QStringLiteral("workspace");
            return snap;
        }
        // 9. Perforce P4 (`.p4config` / `$P4CONFIG`)
        if (!p4ConfigName.isEmpty()) {
            if (const QString p = cursor.filePath(p4ConfigName); QFileInfo(p).isFile()) {
                snap.inGitRepo = true;
                snap.vcsKind = QStringLiteral("P4");
                snap.gitDir = cursor.absolutePath();
                snap.headFilePath = p;
                const QString client = readP4ClientFromConfig(p);
                snap.branchName = client.isEmpty() ? QStringLiteral("workspace") : client;
                return snap;
            }
        }
        // 10. Darcs (`_darcs/`)
        if (const QString p = cursor.filePath(QStringLiteral("_darcs")); QFileInfo(p).isDir()) {
            snap.inGitRepo = true;
            snap.vcsKind = QStringLiteral("DARCS");
            snap.gitDir = p;
            snap.branchName = QStringLiteral("repo");
            return snap;
        }
        if (!cursor.cdUp()) break;
    }
    return snap;
}

void WorkspaceGitBranchProbe::setEnabled(bool enabled) {
    if (m_enabled == enabled) return;
    m_enabled = enabled;
    if (!m_enabled) {
        cancelAsyncDirtyCheck();
        if (m_watcher) {
            if (!m_watcher->files().isEmpty()) m_watcher->removePaths(m_watcher->files());
            if (!m_watcher->directories().isEmpty()) m_watcher->removePaths(m_watcher->directories());
        }
        emitIfChanged(true);
        return;
    }
    refresh();
}

void WorkspaceGitBranchProbe::setVcsExecutablePath(const QString& executablePath) {
    const QString cleaned = executablePath.trimmed();
    if (m_vcsExecutablePath == cleaned) return;
    m_vcsExecutablePath = cleaned;
    if (m_enabled && !m_workspaceRoot.isEmpty()) {
        refresh();
    }
}

void WorkspaceGitBranchProbe::setWorkspaceRoot(const QString& workspaceRoot) {
    const QString cleaned = workspaceRoot.trimmed();
    const bool rootChanged = (m_workspaceRoot != cleaned);
    m_workspaceRoot = cleaned;
    if (rootChanged) cancelAsyncDirtyCheck();
    refresh();
}

void WorkspaceGitBranchProbe::refresh() {
    ++m_generation;
    cancelAsyncDirtyCheck();
    if (!m_enabled) {
        m_snapshot = GitBranchSnapshot{};
        rebuildWatches();
        emitIfChanged(false);
        return;
    }
    m_snapshot = inspectDirectory(m_workspaceRoot);
    rebuildWatches();
    emitIfChanged(false);
    if (m_snapshot.inGitRepo) {
        startAsyncVcsCheck();
    }
}

QString WorkspaceGitBranchProbe::currentBranchDisplay() const {
    if (!m_enabled || !m_snapshot.inGitRepo || m_snapshot.branchName.isEmpty()) return QString();
    return m_snapshot.dirty ? (m_snapshot.branchName + QLatin1Char('*')) : m_snapshot.branchName;
}

QString WorkspaceGitBranchProbe::currentStatusBadgeText() const {
    const QString disp = currentBranchDisplay();
    if (disp.isEmpty()) return QString();
    const QString kind = m_snapshot.vcsKind.isEmpty() ? QStringLiteral("GIT") : m_snapshot.vcsKind;
    return QStringLiteral("%1: %2").arg(kind, disp);
}

void WorkspaceGitBranchProbe::rebuildWatches() {
    if (!m_watcher) return;
    if (!m_watcher->files().isEmpty()) m_watcher->removePaths(m_watcher->files());
    if (!m_watcher->directories().isEmpty()) m_watcher->removePaths(m_watcher->directories());
    if (!m_enabled || !m_snapshot.inGitRepo) return;

    if (!m_snapshot.headFilePath.isEmpty() && QFileInfo::exists(m_snapshot.headFilePath)) {
        m_watcher->addPath(m_snapshot.headFilePath);
    }
    if (!m_snapshot.gitDir.isEmpty() && QFileInfo::exists(m_snapshot.gitDir)) {
        m_watcher->addPath(m_snapshot.gitDir);
    }
    if (!m_snapshot.refFilePath.isEmpty() && QFileInfo::exists(m_snapshot.refFilePath)) {
        m_watcher->addPath(m_snapshot.refFilePath);
    }
}

QString WorkspaceGitBranchProbe::resolveCliExecutable(const QString& defaultBinary) const {
    if (!m_vcsExecutablePath.isEmpty()) {
        const QFileInfo fi(m_vcsExecutablePath);
        if (fi.exists() && fi.isExecutable()) return fi.absoluteFilePath();
        return QStandardPaths::findExecutable(m_vcsExecutablePath);
    }
    return QStandardPaths::findExecutable(defaultBinary);
}

void WorkspaceGitBranchProbe::startAsyncVcsCheck() {
    if (!m_enabled || !m_snapshot.inGitRepo || m_workspaceRoot.isEmpty()) return;

    QString defaultBin;
    QStringList args;
    const QString kind = m_snapshot.vcsKind;
    if (kind == QLatin1String("GIT")) {
        defaultBin = QStringLiteral("git");
        args = git::buildHardenedGitArgs(
            {QStringLiteral("--no-optional-locks"), QStringLiteral("status"),
             QStringLiteral("--porcelain"), QStringLiteral("-uno"), QStringLiteral("--branch")},
            false);
    } else if (kind == QLatin1String("JJ")) {
        defaultBin = QStringLiteral("jj");
        args = {QStringLiteral("log"), QStringLiteral("-r"), QStringLiteral("@"), QStringLiteral("--no-graph"),
                QStringLiteral("-T"), QStringLiteral("bookmarks ++ \" \" ++ change_id.short()")};
    } else if (kind == QLatin1String("SVN")) {
        defaultBin = QStringLiteral("svn");
        args = {QStringLiteral("info"), QStringLiteral("--show-item"), QStringLiteral("relative-url")};
    } else if (kind == QLatin1String("FOSSIL")) {
        defaultBin = QStringLiteral("fossil");
        args = {QStringLiteral("branch"), QStringLiteral("current")};
    } else {
        return;
    }

    const QString exe = resolveCliExecutable(defaultBin);
    if (exe.isEmpty()) return;

    const quint64 gen = m_generation;
    auto* proc = new QProcess(this);
    m_statusProc = proc;
    proc->setWorkingDirectory(m_workspaceRoot);
    if (kind == QLatin1String("GIT")) {
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        git::applySafeGitEnvironment(env, true);
        proc->setProcessEnvironment(env);
    }
    connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this, proc, gen, kind](int exitCode, QProcess::ExitStatus exitStatus) {
                if (m_procTimeoutTimer && m_statusProc == proc) m_procTimeoutTimer->stop();
                const QByteArray out = proc->readAllStandardOutput();
                proc->deleteLater();
                if (m_statusProc == proc) m_statusProc.clear();
                if (gen != m_generation || !m_enabled || !m_snapshot.inGitRepo) return;
                if (exitStatus != QProcess::NormalExit || exitCode != 0) return;

                if (kind == QLatin1String("GIT")) {
                    bool dirty = false;
                    for (const QByteArray& rawLine : out.split('\n')) {
                        if (rawLine.isEmpty() || rawLine.startsWith("##")) continue;
                        dirty = true;
                        break;
                    }
                    if (m_snapshot.dirty != dirty) {
                        m_snapshot.dirty = dirty;
                        emitIfChanged(false);
                    }
                } else {
                    const QString refined = QString::fromUtf8(out).trimmed().section(QLatin1Char('\n'), 0, 0).trimmed();
                    if (!refined.isEmpty() && m_snapshot.branchName != refined) {
                        m_snapshot.branchName = refined;
                        emitIfChanged(false);
                    }
                }
            });
    connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError) {
        if (m_procTimeoutTimer && m_statusProc == proc) m_procTimeoutTimer->stop();
        if (m_statusProc == proc) m_statusProc.clear();
        if (proc->state() == QProcess::NotRunning) proc->deleteLater();
    });
    if (m_procTimeoutTimer) m_procTimeoutTimer->start();
    proc->start(exe, args);
}

void WorkspaceGitBranchProbe::cancelAsyncDirtyCheck() {
    if (m_procTimeoutTimer) m_procTimeoutTimer->stop();
    if (m_statusProc) {
        QProcess* p = m_statusProc.data();
        m_statusProc.clear();
        p->disconnect(this);
        if (p->state() != QProcess::NotRunning) {
            if (QCoreApplication::closingDown()) {
                p->kill();
                p->waitForFinished(500);
                delete p;
            } else {
                p->setParent(nullptr);
                connect(p, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), p, &QObject::deleteLater);
                connect(p, &QProcess::errorOccurred, p, [p](QProcess::ProcessError) {
                    if (p->state() == QProcess::NotRunning) p->deleteLater();
                });
                p->kill();
            }
        } else {
            p->deleteLater();
        }
    }
}

void WorkspaceGitBranchProbe::emitIfChanged(bool force) {
    const QString disp = currentBranchDisplay();
    const bool inRepo = isInGitRepo() && !disp.isEmpty();
    const QString kind = m_snapshot.vcsKind;
    if (!force && m_hasEmittedOnce && disp == m_lastEmittedDisplay &&
        kind == m_lastEmittedKind && inRepo == m_lastEmittedInRepo) {
        return;
    }
    m_hasEmittedOnce = true;
    m_lastEmittedDisplay = disp;
    m_lastEmittedKind = kind;
    m_lastEmittedInRepo = inRepo;
    emit branchChanged(disp, inRepo);
}

}  // namespace gridlock::core::utils
