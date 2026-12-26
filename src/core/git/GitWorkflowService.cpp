/**
 * @file GitWorkflowService.cpp
 * @brief Async runner, parsers, snapshotting, branching, and merging for GitWorkflowService.
 */

#include "GitWorkflowService.hpp"
#include "GitCommandSafety.hpp"
#include "GitProcessTeardown.hpp"
#include "../managers/ConfigManager.hpp"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QTimer>

#include <memory>

namespace gridlock::core::git {

namespace {

constexpr QChar kFieldSep = QChar(0x1f);

bool hasControlChars(const QString& s) {
  for (const QChar c : s) {
    if (c.unicode() < 0x20 || c.unicode() == 0x7f) return true;
  }
  return false;
}

}  // namespace

GitWorkflowService::GitWorkflowService(QObject* parent) : QObject(parent) {}

GitWorkflowService::~GitWorkflowService() {
  ++m_generation;
  m_activeProcesses.clear();
  stopAndReapChildGitProcesses(this);
}

void GitWorkflowService::cancelAll() {
  ++m_generation;
  const auto active = m_activeProcesses.values();
  m_activeProcesses.clear();
  for (const QPointer<QProcess>& proc : active) {
    cancelGitProcessAsync(proc.data());
  }
}

void GitWorkflowService::cancelRequest(uint64_t requestId) {
  const auto it = m_activeProcesses.find(requestId);
  if (it == m_activeProcesses.end()) return;
  QPointer<QProcess> proc = it.value();
  m_activeProcesses.erase(it);
  cancelGitProcessAsync(proc.data());
}

bool GitWorkflowService::isSafeRefName(const QString& ref) {
  const QString clean = ref.trimmed();
  if (clean.isEmpty() || clean.startsWith(QLatin1Char('-')) || clean.contains(QLatin1Char(' ')) ||
      hasControlChars(clean)) {
    return false;
  }
  static const QRegularExpression kRe(QStringLiteral(R"(^[A-Za-z0-9._/@^~{}:+-]+$)"));
  return kRe.match(clean).hasMatch();
}

bool GitWorkflowService::isSafeRemoteName(const QString& name) {
  const QString clean = name.trimmed();
  if (clean.isEmpty() || clean.startsWith(QLatin1Char('-')) || hasControlChars(clean)) return false;
  static const QRegularExpression kRe(QStringLiteral(R"(^[A-Za-z0-9._-]+$)"));
  return kRe.match(clean).hasMatch();
}

QVector<GitBranchEntry> GitWorkflowService::parseBranchOutput(const QString& stdoutText) {
  QVector<GitBranchEntry> out;
  for (const QString& line : stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    const QStringList parts = line.split(kFieldSep);
    if (parts.size() < 6) continue;
    GitBranchEntry e;
    e.current = (parts[0].trimmed() == QLatin1String("*"));
    e.name = parts[1].trimmed();
    e.shortHash = parts[2].trimmed();
    e.upstream = parts[3].trimmed();
    e.isRemote = parts[4].trimmed().startsWith(QStringLiteral("refs/remotes/"));
    e.subject = parts[5].trimmed();
    if (!e.name.isEmpty()) out.push_back(std::move(e));
  }
  return out;
}

QVector<GitTagEntry> GitWorkflowService::parseTagOutput(const QString& stdoutText) {
  QVector<GitTagEntry> out;
  for (const QString& line : stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    const QStringList parts = line.split(kFieldSep);
    if (parts.size() < 4) continue;
    GitTagEntry t;
    t.name = parts[0].trimmed();
    t.shortHash = parts[1].trimmed();
    t.dateIso = parts[2].trimmed();
    t.subject = parts[3].trimmed();
    if (!t.name.isEmpty()) out.push_back(std::move(t));
  }
  return out;
}

QVector<GitRemoteEntry> GitWorkflowService::parseRemoteOutput(const QString& stdoutText) {
  QVector<GitRemoteEntry> out;
  QHash<QString, int> idxByName;
  static const QRegularExpression kRe(QStringLiteral(R"(^(\S+)\s+(.+)\s+\((fetch|push)\)$)"));
  for (const QString& raw : stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    const auto m = kRe.match(raw.trimmed());
    if (!m.hasMatch()) continue;
    const QString name = m.captured(1);
    const QString url = m.captured(2).trimmed();
    const QString kind = m.captured(3);
    int idx = idxByName.value(name, -1);
    if (idx < 0) {
      idx = out.size();
      idxByName.insert(name, idx);
      out.push_back(GitRemoteEntry{name, QString(), QString()});
    }
    if (kind == QLatin1String("fetch")) out[idx].fetchUrl = url;
    else out[idx].pushUrl = url;
  }
  return out;
}

QVector<GitShortlogEntry> GitWorkflowService::parseShortlogOutput(const QString& stdoutText) {
  QVector<GitShortlogEntry> out;
  static const QRegularExpression kRe(QStringLiteral(R"(^\s*(\d+)\s+(.+)$)"));
  for (const QString& raw : stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    const auto m = kRe.match(raw);
    if (!m.hasMatch()) continue;
    out.push_back(GitShortlogEntry{m.captured(1).toInt(), m.captured(2).trimmed()});
  }
  return out;
}

QVector<GitGrepMatch> GitWorkflowService::parseGrepOutput(const QString& stdoutText) {
  QVector<GitGrepMatch> out;
  for (const QString& raw : stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    const qsizetype firstColon = raw.indexOf(QLatin1Char(':'));
    if (firstColon <= 0) continue;
    const qsizetype secondColon = raw.indexOf(QLatin1Char(':'), firstColon + 1);
    if (secondColon <= firstColon + 1) continue;
    bool ok = false;
    const int lineNum = raw.mid(firstColon + 1, secondColon - firstColon - 1).toInt(&ok);
    if (!ok) continue;
    out.push_back(GitGrepMatch{raw.left(firstColon), lineNum, raw.mid(secondColon + 1)});
  }
  return out;
}

uint64_t GitWorkflowService::failAsync(const QString& op,
                                       const QString& errorMessage,
                                       CompletionHandler handler) {
  const uint64_t reqId = ++m_nextRequestId;
  const uint64_t gen = m_generation;
  QTimer::singleShot(0, this, [this, reqId, gen, op, errorMessage, handler = std::move(handler)]() mutable {
    if (gen != m_generation) return;
    GitWorkflowOpResult res;
    res.requestId = reqId;
    res.ok = false;
    res.exitCode = -1;
    res.op = op;
    res.errorMessage = errorMessage;
    if (handler) handler(res);
    emit operationFinished(reqId, op, res);
  });
  return reqId;
}

uint64_t GitWorkflowService::launchGit(const QString& repoRoot,
                                       const QString& op,
                                       const QStringList& args,
                                       CompletionHandler handler,
                                       const QMap<QString, QString>& extraEnv) {
  const QString cleanRoot = repoRoot.trimmed();
  if (cleanRoot.isEmpty() || !QFileInfo(cleanRoot).isDir()) {
    return failAsync(op, tr("Repository directory does not exist: %1").arg(cleanRoot), std::move(handler));
  }
  const uint64_t reqId = ++m_nextRequestId;
  const uint64_t gen = m_generation;

  auto* proc = new QProcess(this);
  proc->setWorkingDirectory(cleanRoot);
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  applySafeGitEnvironment(env, true);
  for (auto it = extraEnv.cbegin(); it != extraEnv.cend(); ++it) {
    env.insert(it.key(), it.value());
  }
  proc->setProcessEnvironment(env);

  auto* timer = new QTimer(proc);
  timer->setSingleShot(true);
  timer->setInterval(m_timeoutMs);

  struct State {
    bool completed = false;
    bool timedOut = false;
    CompletionHandler handler;
  };
  auto state = std::make_shared<State>();
  state->handler = std::move(handler);
  m_activeProcesses.insert(reqId, proc);

  auto finalize = [this, proc, timer, state, reqId, gen, op](bool ok, int exitCode, const QString& errOverride) {
    if (state->completed) return;
    state->completed = true;
    timer->stop();
    const bool stillTracked = (m_activeProcesses.remove(reqId) > 0);
    constexpr qsizetype kMaxOutBytes = 2 * 1024 * 1024;
    QByteArray rawOut = proc ? proc->readAllStandardOutput() : QByteArray();
    if (rawOut.size() > kMaxOutBytes) rawOut.truncate(kMaxOutBytes);
    const QString outStr = QString::fromUtf8(rawOut);
    const QString errStr = proc ? QString::fromUtf8(proc->readAllStandardError()).trimmed() : QString();
    if (proc) terminateGitProcessSafely(proc);
    if (!stillTracked || gen != m_generation) return;

    GitWorkflowOpResult res;
    res.requestId = reqId;
    res.ok = ok;
    res.exitCode = exitCode;
    res.op = op;
    res.stdoutText = outStr;
    res.stderrText = errStr;
    if (!ok) {
      res.errorMessage = !errOverride.isEmpty()
                             ? errOverride
                             : (!res.stderrText.isEmpty()
                                    ? res.stderrText
                                    : tr("git %1 failed with exit code %2").arg(op).arg(exitCode));
    }
    if (state->handler) state->handler(res);
    emit operationFinished(reqId, op, res);
  };

  connect(timer, &QTimer::timeout, proc, [state, finalize, op]() {
    if (state->completed) return;
    state->timedOut = true;
    finalize(false, -1, tr("git %1 timed out").arg(op));
  });
  connect(proc, &QProcess::errorOccurred, this, [proc, state, finalize, op](QProcess::ProcessError err) {
    if (state->completed || state->timedOut) return;
    if (err == QProcess::FailedToStart) {
      finalize(false, -1, tr("Failed to start git for %1: %2").arg(op, proc->errorString()));
    }
  });
  connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          [state, finalize](int exitCode, QProcess::ExitStatus status) {
            if (state->completed) return;
            finalize(status == QProcess::NormalExit && exitCode == 0, exitCode, QString());
          });

  const bool trustedWrite = ConfigManager::instance().isWorkspaceTrusted(cleanRoot) &&
                            isGitTrustedWriteSubcommand(args);
  timer->start();
  proc->start(m_gitExecutable, buildHardenedGitArgs(args, trustedWrite));
  return reqId;
}

// --- 1. Snapshotting ---

uint64_t GitWorkflowService::stagePaths(const QString& repoRoot, const QStringList& paths) {
  if (paths.isEmpty()) return failAsync(QStringLiteral("add"), tr("No paths specified for git add."));
  QStringList args = {QStringLiteral("add"), QStringLiteral("--")};
  args.append(paths);
  return launchGit(repoRoot, QStringLiteral("add"), args);
}

uint64_t GitWorkflowService::removePaths(const QString& repoRoot,
                                         const QStringList& paths,
                                         bool cachedOnly,
                                         bool force) {
  if (paths.isEmpty()) return failAsync(QStringLiteral("rm"), tr("No paths specified for git rm."));
  QStringList args = {QStringLiteral("rm")};
  if (cachedOnly) args << QStringLiteral("--cached");
  if (force) args << QStringLiteral("-f");
  args << QStringLiteral("--");
  args.append(paths);
  return launchGit(repoRoot, QStringLiteral("rm"), args);
}

uint64_t GitWorkflowService::movePath(const QString& repoRoot,
                                      const QString& sourcePath,
                                      const QString& destPath,
                                      bool force) {
  if (sourcePath.trimmed().isEmpty() || destPath.trimmed().isEmpty()) {
    return failAsync(QStringLiteral("mv"), tr("Source and destination paths are required for git mv."));
  }
  QStringList args = {QStringLiteral("mv")};
  if (force) args << QStringLiteral("-f");
  args << QStringLiteral("--") << sourcePath.trimmed() << destPath.trimmed();
  return launchGit(repoRoot, QStringLiteral("mv"), args);
}

uint64_t GitWorkflowService::restorePaths(const QString& repoRoot,
                                          const QStringList& paths,
                                          bool staged,
                                          bool worktree,
                                          const QString& sourceRef) {
  if (paths.isEmpty()) return failAsync(QStringLiteral("restore"), tr("No paths specified for git restore."));
  if (!staged && !worktree) worktree = true;
  QStringList args = {QStringLiteral("restore")};
  if (staged) args << QStringLiteral("--staged");
  if (worktree) args << QStringLiteral("--worktree");
  const QString cleanSource = sourceRef.trimmed();
  if (!cleanSource.isEmpty()) {
    if (!isSafeRefName(cleanSource)) {
      return failAsync(QStringLiteral("restore"), tr("Invalid source ref: %1").arg(cleanSource));
    }
    args << QStringLiteral("--source") << cleanSource;
  }
  args << QStringLiteral("--");
  args.append(paths);
  return launchGit(repoRoot, QStringLiteral("restore"), args);
}

uint64_t GitWorkflowService::resetToRef(const QString& repoRoot,
                                        const QString& targetRef,
                                        GitResetMode mode) {
  const QString cleanRef = targetRef.trimmed().isEmpty() ? QStringLiteral("HEAD") : targetRef.trimmed();
  if (!isSafeRefName(cleanRef)) {
    return failAsync(QStringLiteral("reset"), tr("Invalid reset target ref: %1").arg(cleanRef));
  }
  QString modeFlag = QStringLiteral("--mixed");
  if (mode == GitResetMode::Soft) modeFlag = QStringLiteral("--soft");
  else if (mode == GitResetMode::Hard) modeFlag = QStringLiteral("--hard");
  return launchGit(repoRoot, QStringLiteral("reset"), {QStringLiteral("reset"), modeFlag, cleanRef});
}

// --- 2. Branching & Merging ---

uint64_t GitWorkflowService::listBranches(const QString& repoRoot, bool includeRemotes) {
  QStringList args = {
      QStringLiteral("for-each-ref"),
      QStringLiteral("--sort=-HEAD"),
      QStringLiteral("--sort=refname"),
      QStringLiteral("--format=%(HEAD)%1%(refname:short)%1%(objectname:short)%1%(upstream:short)%1%(refname)%1%(contents:subject)")
          .arg(kFieldSep),
      QStringLiteral("refs/heads"),
  };
  if (includeRemotes) args << QStringLiteral("refs/remotes");
  return launchGit(repoRoot, QStringLiteral("branch-list"), args,
                   [this](GitWorkflowOpResult& res) {
                     const auto list = res.ok ? parseBranchOutput(res.stdoutText) : QVector<GitBranchEntry>{};
                     emit branchesListed(res.requestId, list, res);
                   });
}

uint64_t GitWorkflowService::createBranch(const QString& repoRoot,
                                          const QString& branchName,
                                          const QString& startPoint) {
  const QString clean = branchName.trimmed();
  if (!isSafeRefName(clean)) {
    return failAsync(QStringLiteral("branch-create"), tr("Invalid branch name: %1").arg(clean));
  }
  QStringList args = {QStringLiteral("branch"), QStringLiteral("--"), clean};
  if (!startPoint.trimmed().isEmpty()) {
    if (!isSafeRefName(startPoint)) {
      return failAsync(QStringLiteral("branch-create"), tr("Invalid start point: %1").arg(startPoint));
    }
    args << startPoint.trimmed();
  }
  return launchGit(repoRoot, QStringLiteral("branch-create"), args);
}

uint64_t GitWorkflowService::renameBranch(const QString& repoRoot,
                                          const QString& oldName,
                                          const QString& newName) {
  if (!isSafeRefName(oldName) || !isSafeRefName(newName)) {
    return failAsync(QStringLiteral("branch-rename"), tr("Invalid branch name for rename."));
  }
  return launchGit(repoRoot, QStringLiteral("branch-rename"),
                   {QStringLiteral("branch"), QStringLiteral("-m"), QStringLiteral("--"),
                    oldName.trimmed(), newName.trimmed()});
}

uint64_t GitWorkflowService::deleteBranch(const QString& repoRoot,
                                          const QString& branchName,
                                          bool force) {
  if (!isSafeRefName(branchName)) {
    return failAsync(QStringLiteral("branch-delete"), tr("Invalid branch name: %1").arg(branchName));
  }
  return launchGit(repoRoot, QStringLiteral("branch-delete"),
                   {QStringLiteral("branch"), force ? QStringLiteral("-D") : QStringLiteral("-d"),
                    QStringLiteral("--"), branchName.trimmed()});
}

uint64_t GitWorkflowService::setBranchUpstream(const QString& repoRoot,
                                               const QString& branchName,
                                               const QString& upstream) {
  if (!isSafeRefName(branchName) || !isSafeRefName(upstream)) {
    return failAsync(QStringLiteral("branch-upstream"), tr("Invalid branch or upstream ref."));
  }
  return launchGit(repoRoot, QStringLiteral("branch-upstream"),
                   {QStringLiteral("branch"),
                    QStringLiteral("--set-upstream-to=%1").arg(upstream.trimmed()),
                    QStringLiteral("--"), branchName.trimmed()});
}

uint64_t GitWorkflowService::switchBranch(const QString& repoRoot,
                                          const QString& target,
                                          bool createNew,
                                          bool detach,
                                          const QString& startPoint) {
  const QString clean = target.trimmed();
  if (!isSafeRefName(clean)) {
    return failAsync(QStringLiteral("switch"), tr("Invalid switch target: %1").arg(clean));
  }
  QStringList args = {QStringLiteral("switch")};
  if (createNew) {
    args << QStringLiteral("-c") << clean;
    if (!startPoint.trimmed().isEmpty()) {
      if (!isSafeRefName(startPoint)) {
        return failAsync(QStringLiteral("switch"), tr("Invalid start point: %1").arg(startPoint));
      }
      args << startPoint.trimmed();
    }
  } else if (detach) {
    args << QStringLiteral("--detach") << clean;
  } else {
    args << clean;
  }
  return launchGit(repoRoot, QStringLiteral("switch"), args);
}

uint64_t GitWorkflowService::mergeRef(const QString& repoRoot,
                                      const QString& targetRef,
                                      GitMergeMode mode) {
  const QString clean = targetRef.trimmed();
  if (!isSafeRefName(clean)) {
    return failAsync(QStringLiteral("merge"), tr("Invalid merge target ref: %1").arg(clean));
  }
  QStringList args = {QStringLiteral("merge")};
  if (mode == GitMergeMode::FastForwardOnly) args << QStringLiteral("--ff-only");
  else if (mode == GitMergeMode::NoFastForward) args << QStringLiteral("--no-ff");
  else if (mode == GitMergeMode::Squash) args << QStringLiteral("--squash");
  args << QStringLiteral("--no-edit") << clean;
  return launchGit(repoRoot, QStringLiteral("merge"), args);
}

uint64_t GitWorkflowService::mergeAbort(const QString& repoRoot) {
  return launchGit(repoRoot, QStringLiteral("merge-abort"),
                   {QStringLiteral("merge"), QStringLiteral("--abort")});
}

uint64_t GitWorkflowService::mergeContinue(const QString& repoRoot) {
  const QMap<QString, QString> env = {{QStringLiteral("GIT_EDITOR"), QStringLiteral("true")}};
  return launchGit(repoRoot, QStringLiteral("merge-continue"),
                   {QStringLiteral("merge"), QStringLiteral("--continue")}, {}, env);
}

bool GitWorkflowService::launchMergetool(const QString& repoRoot, const QString& tool) {
  const QString cleanRoot = repoRoot.trimmed();
  if (cleanRoot.isEmpty() || !QFileInfo(cleanRoot).isDir()) return false;
  if (!ConfigManager::instance().isWorkspaceTrusted(cleanRoot)) {
    return false;
  }
  QStringList args = {QStringLiteral("mergetool"), QStringLiteral("--no-prompt")};
  const QString cleanTool = tool.trimmed();
  if (!cleanTool.isEmpty()) {
    if (!isSafeRemoteName(cleanTool)) return false;
    args << QStringLiteral("--tool=%1").arg(cleanTool);
  }
  return QProcess::startDetached(m_gitExecutable, args, cleanRoot);
}

}  // namespace gridlock::core::git
