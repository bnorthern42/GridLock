/**
 * @file GitPowerOpsService.cpp
 * @brief Core async runner, parsers, and bisect/worktree/reflog/stash ops for GitPowerOpsService.
 */

#include "GitPowerOpsService.hpp"
#include "GitCommandSafety.hpp"
#include "GitProcessTeardown.hpp"
#include "../managers/ConfigManager.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QTimer>

#include <algorithm>
#include <memory>

namespace gridlock::core::git {

namespace {

constexpr QChar kFieldSep(0x1f);

QString resolveGitDir(const QString& repoRoot) {
  const QString dotGit = QDir(repoRoot).filePath(QStringLiteral(".git"));
  const QFileInfo fi(dotGit);
  if (fi.isDir()) return fi.absoluteFilePath();
  if (fi.isFile()) {
    QFile f(dotGit);
    if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
      const QString line = QString::fromUtf8(f.readLine(4096)).trimmed();
      static const QString kPrefix = QStringLiteral("gitdir:");
      if (line.startsWith(kPrefix, Qt::CaseInsensitive)) {
        const QString rel = line.mid(kPrefix.size()).trimmed();
        return QFileInfo(rel).isAbsolute() ? rel : QDir(repoRoot).absoluteFilePath(rel);
      }
    }
  }
  return QString();
}

QString readTrimmedFirstLine(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return QString();
  return QString::fromUtf8(f.readLine(4096)).trimmed();
}

}  // namespace

GitPowerOpsService::GitPowerOpsService(QObject* parent)
    : QObject(parent), m_runner(std::make_unique<process::TrustedProcessRunner>()) {}

GitPowerOpsService::~GitPowerOpsService() {
  ++m_generation;
  cancelAll();
  m_runner.reset();
}

void GitPowerOpsService::cancelAll() {
  ++m_generation;
  const auto active = m_activeHandles.values();
  m_activeHandles.clear();
  for (const auto& h : active) {
    if (h) h->cancel();
  }
}

void GitPowerOpsService::cancelRequest(uint64_t requestId) {
  const auto it = m_activeHandles.find(requestId);
  if (it == m_activeHandles.end()) return;
  auto h = it.value();
  m_activeHandles.erase(it);
  if (h) h->cancel();
}

bool GitPowerOpsService::isSafeRevisionToken(const QString& token) {
  const QString s = token.trimmed();
  if (s.isEmpty() || s.startsWith(QLatin1Char('-'))) return false;
  for (const QChar ch : s) {
    const ushort u = ch.unicode();
    if (u <= 0x20 || u == 0x7f) return false;
  }
  return true;
}

bool GitPowerOpsService::isSafeBranchName(const QString& branch) {
  const QString s = branch.trimmed();
  if (s.isEmpty() || s.startsWith(QLatin1Char('-')) || s.startsWith(QLatin1Char('/')) ||
      s.endsWith(QLatin1Char('/')) || s.endsWith(QLatin1Char('.')) ||
      s.contains(QStringLiteral("..")) || s.contains(QStringLiteral("//")) ||
      s.contains(QStringLiteral("@{")) || s.endsWith(QStringLiteral(".lock"))) {
    return false;
  }
  for (const QChar ch : s) {
    const ushort u = ch.unicode();
    if (u <= 0x20 || u == 0x7f) return false;
    if (ch == QLatin1Char('~') || ch == QLatin1Char('^') || ch == QLatin1Char(':') ||
        ch == QLatin1Char('?') || ch == QLatin1Char('*') || ch == QLatin1Char('[') ||
        ch == QLatin1Char('\\')) {
      return false;
    }
  }
  return true;
}

QVector<GitWorktreeEntry> GitPowerOpsService::parseWorktreePorcelain(const QString& stdoutText) {
  QVector<GitWorktreeEntry> out;
  GitWorktreeEntry cur;
  bool hasCur = false;
  auto flush = [&]() {
    if (hasCur && !cur.path.isEmpty()) out.append(cur);
    cur = GitWorktreeEntry{};
    hasCur = false;
  };
  for (const QString& raw : stdoutText.split(QLatin1Char('\n'))) {
    const QString line = raw.trimmed();
    if (line.isEmpty()) {
      flush();
      continue;
    }
    if (line.startsWith(QStringLiteral("worktree "))) {
      flush();
      cur.path = line.mid(9).trimmed();
      hasCur = true;
    } else if (line.startsWith(QStringLiteral("HEAD "))) {
      cur.headHash = line.mid(5).trimmed();
    } else if (line.startsWith(QStringLiteral("branch "))) {
      QString br = line.mid(7).trimmed();
      if (br.startsWith(QStringLiteral("refs/heads/"))) br = br.mid(11);
      cur.branch = br;
    } else if (line == QLatin1String("bare")) {
      cur.bare = true;
    } else if (line == QLatin1String("detached")) {
      cur.detached = true;
    } else if (line == QLatin1String("locked")) {
      cur.locked = true;
    } else if (line.startsWith(QStringLiteral("locked "))) {
      cur.locked = true;
      cur.lockReason = line.mid(7).trimmed();
    } else if (line.startsWith(QStringLiteral("prunable"))) {
      cur.prunable = true;
    }
  }
  flush();
  return out;
}

QVector<GitReflogEntry> GitPowerOpsService::parseReflogOutput(const QString& stdoutText) {
  QVector<GitReflogEntry> out;
  for (const QString& raw : stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    const QStringList parts = raw.split(kFieldSep);
    if (parts.size() < 5) continue;
    GitReflogEntry e;
    e.selector = parts[0].trimmed();
    e.hash = parts[1].trimmed();
    e.shortHash = e.hash.left(8);
    const QString rawAction = parts[2].trimmed();
    const int colon = rawAction.indexOf(QLatin1Char(':'));
    if (colon > 0) {
      e.action = rawAction.left(colon).trimmed();
      e.subject = rawAction.mid(colon + 1).trimmed();
    } else {
      e.action = rawAction;
      e.subject = parts[3].trimmed();
    }
    if (e.subject.isEmpty()) e.subject = parts[3].trimmed();
    e.dateIso = parts[4].trimmed();
    out.append(e);
  }
  return out;
}

QVector<GitStashEntry> GitPowerOpsService::parseStashListOutput(const QString& stdoutText) {
  QVector<GitStashEntry> out;
  static const QRegularExpression kBranchRe(QStringLiteral(R"(^(?:WIP on|On)\s+([^:]+):\s*(.*)$)"));
  for (const QString& raw : stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    const QStringList parts = raw.split(kFieldSep);
    if (parts.size() < 4) continue;
    GitStashEntry e;
    e.selector = parts[0].trimmed();
    e.hash = parts[1].trimmed();
    const QString msg = parts[2].trimmed();
    if (const auto m = kBranchRe.match(msg); m.hasMatch()) {
      e.branch = m.captured(1).trimmed();
      e.summary = m.captured(2).trimmed();
    } else {
      e.summary = msg;
    }
    e.dateIso = parts[3].trimmed();
    out.append(e);
  }
  return out;
}

GitBisectState GitPowerOpsService::parseBisectOutput(const QString& repoRoot,
                                                     const QString& stdoutText,
                                                     const QString& currentHead) {
  GitBisectState st;
  const QString gitDir = resolveGitDir(repoRoot);
  if (!gitDir.isEmpty()) {
    st.active = QFileInfo::exists(QDir(gitDir).filePath(QStringLiteral("BISECT_START")));
    if (currentHead.isEmpty()) {
      st.currentHead = readTrimmedFirstLine(QDir(gitDir).filePath(QStringLiteral("HEAD")));
    }
  }
  if (!currentHead.isEmpty()) st.currentHead = currentHead.trimmed();

  static const QRegularExpression kRevRe(
      QStringLiteral(R"(Bisecting:\s*(\d+)\s+revision[s]?\s+left\s+to\s+test\s+after\s+this\s+\(roughly\s+(\d+)\s+step)"));
  if (const auto m = kRevRe.match(stdoutText); m.hasMatch()) {
    st.remainingCommits = m.captured(1).toInt();
    st.stepsRemaining = m.captured(2).toInt();
  }
  const QStringList lines = stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
  st.summary = lines.isEmpty() ? QString() : lines.first().trimmed();
  return st;
}

GitSignatureInfo GitPowerOpsService::parseSignatureOutput(const QString& stdoutText) {
  GitSignatureInfo info;
  const QStringList parts = stdoutText.trimmed().split(kFieldSep);
  if (parts.size() >= 1) info.commitHash = parts[0].trimmed();
  if (parts.size() >= 2 && !parts[1].trimmed().isEmpty()) {
    info.statusCode = parts[1].trimmed().at(0);
  }
  if (parts.size() >= 3) info.signer = parts[2].trimmed();
  info.valid = (info.statusCode == QLatin1Char('G') || info.statusCode == QLatin1Char('U'));
  return info;
}

QVector<GitSubmoduleEntry> GitPowerOpsService::parseSubmoduleStatusOutput(const QString& stdoutText) {
  QVector<GitSubmoduleEntry> out;
  for (const QString& raw : stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    if (raw.size() < 42) continue;
    GitSubmoduleEntry e;
    e.statusChar = raw.at(0);
    const QString rest = raw.mid(1).trimmed();
    const int sp1 = rest.indexOf(QLatin1Char(' '));
    if (sp1 <= 0) continue;
    e.commitHash = rest.left(sp1);
    const QString tail = rest.mid(sp1 + 1).trimmed();
    const int sp2 = tail.indexOf(QLatin1Char(' '));
    if (sp2 > 0) {
      e.path = tail.left(sp2);
      e.describe = tail.mid(sp2 + 1).trimmed();
    } else {
      e.path = tail;
    }
    out.append(e);
  }
  return out;
}

QString GitPowerOpsService::detectBlameIgnoreRevsFile(const QString& repoRoot) {
  const QString candidate = QDir(repoRoot.trimmed()).filePath(QStringLiteral(".git-blame-ignore-revs"));
  return QFileInfo::exists(candidate) ? QFileInfo(candidate).absoluteFilePath() : QString();
}

uint64_t GitPowerOpsService::failAsync(const QString& op, const QString& errorMessage, CompletionHandler handler) {
  const uint64_t reqId = ++m_nextRequestId;
  const uint64_t gen = m_generation;
  QTimer::singleShot(0, this, [this, gen, reqId, op, errorMessage, cb = std::move(handler)]() mutable {
    if (gen != m_generation) return;
    GitOpResult res;
    res.requestId = reqId;
    res.ok = false;
    res.exitCode = -1;
    res.op = op;
    res.stderrText = errorMessage;
    res.errorMessage = errorMessage;
    if (cb) cb(res);
    emit operationFinished(reqId, op, res);
  });
  return reqId;
}

uint64_t GitPowerOpsService::launchGit(const QString& repoRoot,
                                       const QString& op,
                                       const QStringList& args,
                                       CompletionHandler handler,
                                       const QByteArray& stdinPayload,
                                       const QMap<QString, QString>& extraEnv) {
  const QString cleanRoot = repoRoot.trimmed();
  if (cleanRoot.isEmpty() || !QFileInfo(cleanRoot).isDir()) {
    return failAsync(op, tr("Repository directory does not exist: %1").arg(cleanRoot), std::move(handler));
  }
  const uint64_t reqId = ++m_nextRequestId;
  const uint64_t gen = m_generation;

  const bool trustedWrite = ConfigManager::instance().isWorkspaceTrusted(cleanRoot) &&
                            isGitTrustedWriteSubcommand(args);
  process::ProcessRequest req;
  req.program = m_gitExecutable;
  req.workingDir = cleanRoot;
  req.workspaceRoot = cleanRoot;
  req.stdinBytes = stdinPayload;
  req.timeoutMs = m_timeoutMs;
  req.maxStdoutBytes = 4LL * 1024LL * 1024LL;
  req.maxStderrBytes = 2LL * 1024LL * 1024LL;
  req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
  req.extraEnv = extraEnv;
  if (trustedWrite) {
    req.trustPolicy = process::ProcessTrustPolicy::WorkspaceTrustedRequired;
    req.args = buildHardenedGitArgs(args, true);
    req.extraEnv.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    req.extraEnv.insert(QStringLiteral("GIT_PAGER"), QStringLiteral("cat"));
    req.extraEnv.insert(QStringLiteral("PAGER"), QStringLiteral("cat"));
  } else {
    req.trustPolicy = process::ProcessTrustPolicy::HardenedUntrustedGitReadOnly;
    req.args = args;
  }

  const QPointer<GitPowerOpsService> self(this);
  auto handle = m_runner->runAsync(
      req, [self, reqId, gen, op, cb = std::move(handler)](process::ProcessResult pRes) mutable {
        if (!self) return;
        const bool stillTracked = (self->m_activeHandles.remove(reqId) > 0);
        if (!stillTracked || gen != self->m_generation || pRes.canceled) return;

        GitOpResult res;
        res.requestId = reqId;
        res.ok = pRes.succeeded();
        res.exitCode = pRes.exitCode;
        res.op = op;
        res.stdoutText = QString::fromUtf8(pRes.stdoutBytes);
        res.stderrText = QString::fromUtf8(pRes.stderrBytes).trimmed();
        if (!res.ok) {
          if (pRes.timedOut) {
            res.errorMessage = tr("git %1 timed out").arg(op);
          } else if (!pRes.started) {
            res.errorMessage = tr("Failed to start git for %1: %2").arg(op, pRes.errorString);
          } else {
            res.errorMessage = !res.stderrText.isEmpty()
                                   ? res.stderrText
                                   : tr("git %1 failed with exit code %2").arg(op).arg(res.exitCode);
          }
        }
        if (cb) cb(res);
        emit self->operationFinished(reqId, op, res);
      });
  m_activeHandles.insert(reqId, std::move(handle));
  return reqId;
}

// ---------------------------------------------------------------------------
// 1. Bisect
// ---------------------------------------------------------------------------

uint64_t GitPowerOpsService::bisectStart(const QString& repoRoot, const QString& badRev, const QString& goodRev) {
  QStringList args = {QStringLiteral("bisect"), QStringLiteral("start")};
  if (!badRev.trimmed().isEmpty()) {
    if (!isSafeRevisionToken(badRev)) {
      return failAsync(QStringLiteral("bisect-start"), tr("Invalid bad revision: %1").arg(badRev),
                       [this](const GitOpResult& r) { emit bisectUpdated(r.requestId, {}, r); });
    }
    args << badRev.trimmed();
    if (!goodRev.trimmed().isEmpty()) {
      if (!isSafeRevisionToken(goodRev)) {
        return failAsync(QStringLiteral("bisect-start"), tr("Invalid good revision: %1").arg(goodRev),
                         [this](const GitOpResult& r) { emit bisectUpdated(r.requestId, {}, r); });
      }
      args << goodRev.trimmed();
    }
  }
  return launchGit(repoRoot, QStringLiteral("bisect-start"), args, [this, repoRoot](const GitOpResult& r) {
    emit bisectUpdated(r.requestId, parseBisectOutput(repoRoot, r.stdoutText, QString()), r);
  });
}

uint64_t GitPowerOpsService::bisectGood(const QString& repoRoot, const QString& rev) {
  QStringList args = {QStringLiteral("bisect"), QStringLiteral("good")};
  if (!rev.trimmed().isEmpty()) {
    if (!isSafeRevisionToken(rev)) {
      return failAsync(QStringLiteral("bisect-good"), tr("Invalid revision: %1").arg(rev),
                       [this](const GitOpResult& r) { emit bisectUpdated(r.requestId, {}, r); });
    }
    args << rev.trimmed();
  }
  return launchGit(repoRoot, QStringLiteral("bisect-good"), args, [this, repoRoot](const GitOpResult& r) {
    emit bisectUpdated(r.requestId, parseBisectOutput(repoRoot, r.stdoutText, QString()), r);
  });
}

uint64_t GitPowerOpsService::bisectBad(const QString& repoRoot, const QString& rev) {
  QStringList args = {QStringLiteral("bisect"), QStringLiteral("bad")};
  if (!rev.trimmed().isEmpty()) {
    if (!isSafeRevisionToken(rev)) {
      return failAsync(QStringLiteral("bisect-bad"), tr("Invalid revision: %1").arg(rev),
                       [this](const GitOpResult& r) { emit bisectUpdated(r.requestId, {}, r); });
    }
    args << rev.trimmed();
  }
  return launchGit(repoRoot, QStringLiteral("bisect-bad"), args, [this, repoRoot](const GitOpResult& r) {
    emit bisectUpdated(r.requestId, parseBisectOutput(repoRoot, r.stdoutText, QString()), r);
  });
}

uint64_t GitPowerOpsService::bisectSkip(const QString& repoRoot, const QString& rev) {
  QStringList args = {QStringLiteral("bisect"), QStringLiteral("skip")};
  if (!rev.trimmed().isEmpty()) {
    if (!isSafeRevisionToken(rev)) {
      return failAsync(QStringLiteral("bisect-skip"), tr("Invalid revision: %1").arg(rev),
                       [this](const GitOpResult& r) { emit bisectUpdated(r.requestId, {}, r); });
    }
    args << rev.trimmed();
  }
  return launchGit(repoRoot, QStringLiteral("bisect-skip"), args, [this, repoRoot](const GitOpResult& r) {
    emit bisectUpdated(r.requestId, parseBisectOutput(repoRoot, r.stdoutText, QString()), r);
  });
}

uint64_t GitPowerOpsService::bisectReset(const QString& repoRoot, const QString& commit) {
  QStringList args = {QStringLiteral("bisect"), QStringLiteral("reset")};
  if (!commit.trimmed().isEmpty()) {
    if (!isSafeRevisionToken(commit)) {
      return failAsync(QStringLiteral("bisect-reset"), tr("Invalid commit: %1").arg(commit),
                       [this](const GitOpResult& r) { emit bisectUpdated(r.requestId, {}, r); });
    }
    args << commit.trimmed();
  }
  return launchGit(repoRoot, QStringLiteral("bisect-reset"), args, [this, repoRoot](const GitOpResult& r) {
    emit bisectUpdated(r.requestId, parseBisectOutput(repoRoot, r.stdoutText, QString()), r);
  });
}

uint64_t GitPowerOpsService::bisectStatus(const QString& repoRoot) {
  const QStringList args = {QStringLiteral("rev-parse"), QStringLiteral("HEAD")};
  return launchGit(repoRoot, QStringLiteral("bisect-status"), args, [this, repoRoot](const GitOpResult& r) {
    emit bisectUpdated(r.requestId, parseBisectOutput(repoRoot, QString(), r.stdoutText.trimmed()), r);
  });
}

// ---------------------------------------------------------------------------
// 2. Worktrees
// ---------------------------------------------------------------------------

uint64_t GitPowerOpsService::worktreeList(const QString& repoRoot) {
  const QStringList args = {QStringLiteral("worktree"), QStringLiteral("list"), QStringLiteral("--porcelain")};
  return launchGit(repoRoot, QStringLiteral("worktree-list"), args, [this](const GitOpResult& r) {
    emit worktreesListed(r.requestId, r.ok ? parseWorktreePorcelain(r.stdoutText) : QVector<GitWorktreeEntry>{}, r);
  });
}

uint64_t GitPowerOpsService::worktreeAdd(const QString& repoRoot,
                                         const QString& worktreePath,
                                         const QString& branchOrCommit,
                                         bool createBranch,
                                         const QString& startPoint) {
  const QString cleanPath = worktreePath.trimmed();
  if (cleanPath.isEmpty() || cleanPath.startsWith(QLatin1Char('-'))) {
    return failAsync(QStringLiteral("worktree-add"), tr("Invalid worktree path: %1").arg(worktreePath));
  }
  QStringList args = {QStringLiteral("worktree"), QStringLiteral("add")};
  if (createBranch) {
    if (!isSafeBranchName(branchOrCommit)) {
      return failAsync(QStringLiteral("worktree-add"), tr("Invalid branch name: %1").arg(branchOrCommit));
    }
    args << QStringLiteral("-b") << branchOrCommit.trimmed() << cleanPath;
    if (!startPoint.trimmed().isEmpty()) {
      if (!isSafeRevisionToken(startPoint)) {
        return failAsync(QStringLiteral("worktree-add"), tr("Invalid start point: %1").arg(startPoint));
      }
      args << startPoint.trimmed();
    }
  } else {
    args << cleanPath;
    if (!branchOrCommit.trimmed().isEmpty()) {
      if (!isSafeRevisionToken(branchOrCommit)) {
        return failAsync(QStringLiteral("worktree-add"), tr("Invalid revision: %1").arg(branchOrCommit));
      }
      args << branchOrCommit.trimmed();
    }
  }
  return launchGit(repoRoot, QStringLiteral("worktree-add"), args);
}

uint64_t GitPowerOpsService::worktreeRemove(const QString& repoRoot, const QString& worktreePath, bool force) {
  const QString cleanPath = worktreePath.trimmed();
  if (cleanPath.isEmpty() || cleanPath.startsWith(QLatin1Char('-'))) {
    return failAsync(QStringLiteral("worktree-remove"), tr("Invalid worktree path: %1").arg(worktreePath));
  }
  QStringList args = {QStringLiteral("worktree"), QStringLiteral("remove")};
  if (force) args << QStringLiteral("--force");
  args << cleanPath;
  return launchGit(repoRoot, QStringLiteral("worktree-remove"), args);
}

uint64_t GitPowerOpsService::worktreeLock(const QString& repoRoot, const QString& worktreePath, const QString& reason) {
  const QString cleanPath = worktreePath.trimmed();
  if (cleanPath.isEmpty() || cleanPath.startsWith(QLatin1Char('-'))) {
    return failAsync(QStringLiteral("worktree-lock"), tr("Invalid worktree path: %1").arg(worktreePath));
  }
  QStringList args = {QStringLiteral("worktree"), QStringLiteral("lock")};
  if (!reason.trimmed().isEmpty()) args << QStringLiteral("--reason") << reason.trimmed();
  args << cleanPath;
  return launchGit(repoRoot, QStringLiteral("worktree-lock"), args);
}

uint64_t GitPowerOpsService::worktreeUnlock(const QString& repoRoot, const QString& worktreePath) {
  const QString cleanPath = worktreePath.trimmed();
  if (cleanPath.isEmpty() || cleanPath.startsWith(QLatin1Char('-'))) {
    return failAsync(QStringLiteral("worktree-unlock"), tr("Invalid worktree path: %1").arg(worktreePath));
  }
  return launchGit(repoRoot, QStringLiteral("worktree-unlock"),
                   {QStringLiteral("worktree"), QStringLiteral("unlock"), cleanPath});
}

uint64_t GitPowerOpsService::worktreePrune(const QString& repoRoot) {
  return launchGit(repoRoot, QStringLiteral("worktree-prune"),
                   {QStringLiteral("worktree"), QStringLiteral("prune")});
}

// ---------------------------------------------------------------------------
// 3. Reflog
// ---------------------------------------------------------------------------

uint64_t GitPowerOpsService::reflogList(const QString& repoRoot, int limit, const QString& ref) {
  const QString cleanRef = ref.trimmed().isEmpty() ? QStringLiteral("HEAD") : ref.trimmed();
  if (!isSafeRevisionToken(cleanRef)) {
    return failAsync(QStringLiteral("reflog-list"), tr("Invalid reflog ref: %1").arg(ref),
                     [this](const GitOpResult& r) { emit reflogListed(r.requestId, {}, r); });
  }
  const int safeLimit = std::clamp(limit, 1, 2000);
  const QString fmt = QStringLiteral("%gd%x1f%H%x1f%gs%x1f%s%x1f%ci");
  const QStringList args = {QStringLiteral("reflog"), QStringLiteral("show"),
                            QStringLiteral("-n"), QString::number(safeLimit),
                            QStringLiteral("--format=%1").arg(fmt), cleanRef};
  return launchGit(repoRoot, QStringLiteral("reflog-list"), args, [this](const GitOpResult& r) {
    emit reflogListed(r.requestId, r.ok ? parseReflogOutput(r.stdoutText) : QVector<GitReflogEntry>{}, r);
  });
}

uint64_t GitPowerOpsService::reflogCheckoutDetached(const QString& repoRoot, const QString& selector) {
  if (!isSafeRevisionToken(selector)) {
    return failAsync(QStringLiteral("reflog-checkout"), tr("Invalid reflog selector: %1").arg(selector));
  }
  return launchGit(repoRoot, QStringLiteral("reflog-checkout"),
                   {QStringLiteral("checkout"), QStringLiteral("--detach"), selector.trimmed()});
}

uint64_t GitPowerOpsService::reflogCreateBranch(const QString& repoRoot,
                                                const QString& branchName,
                                                const QString& selector) {
  if (!isSafeBranchName(branchName) || !isSafeRevisionToken(selector)) {
    return failAsync(QStringLiteral("reflog-branch"), tr("Invalid branch name or reflog selector"));
  }
  return launchGit(repoRoot, QStringLiteral("reflog-branch"),
                   {QStringLiteral("branch"), branchName.trimmed(), selector.trimmed()});
}

// ---------------------------------------------------------------------------
// 4. Stash
// ---------------------------------------------------------------------------

uint64_t GitPowerOpsService::stashList(const QString& repoRoot) {
  const QString fmt = QStringLiteral("%gd%x1f%H%x1f%gs%x1f%ci");
  const QStringList args = {QStringLiteral("stash"), QStringLiteral("list"),
                            QStringLiteral("--format=%1").arg(fmt)};
  return launchGit(repoRoot, QStringLiteral("stash-list"), args, [this](const GitOpResult& r) {
    emit stashesListed(r.requestId, r.ok ? parseStashListOutput(r.stdoutText) : QVector<GitStashEntry>{}, r);
  });
}

uint64_t GitPowerOpsService::stashPush(const QString& repoRoot,
                                       const QString& message,
                                       bool includeUntracked,
                                       bool keepIndex) {
  QStringList args = {QStringLiteral("stash"), QStringLiteral("push")};
  if (includeUntracked) args << QStringLiteral("--include-untracked");
  if (keepIndex) args << QStringLiteral("--keep-index");
  if (!message.isEmpty()) args << QStringLiteral("-m") << message;
  return launchGit(repoRoot, QStringLiteral("stash-push"), args);
}

uint64_t GitPowerOpsService::stashApply(const QString& repoRoot, const QString& selector) {
  const QString sel = selector.trimmed().isEmpty() ? QStringLiteral("stash@{0}") : selector.trimmed();
  if (!isSafeRevisionToken(sel)) {
    return failAsync(QStringLiteral("stash-apply"), tr("Invalid stash selector: %1").arg(selector));
  }
  return launchGit(repoRoot, QStringLiteral("stash-apply"), {QStringLiteral("stash"), QStringLiteral("apply"), sel});
}

uint64_t GitPowerOpsService::stashPop(const QString& repoRoot, const QString& selector) {
  const QString sel = selector.trimmed().isEmpty() ? QStringLiteral("stash@{0}") : selector.trimmed();
  if (!isSafeRevisionToken(sel)) {
    return failAsync(QStringLiteral("stash-pop"), tr("Invalid stash selector: %1").arg(selector));
  }
  return launchGit(repoRoot, QStringLiteral("stash-pop"), {QStringLiteral("stash"), QStringLiteral("pop"), sel});
}

uint64_t GitPowerOpsService::stashDrop(const QString& repoRoot, const QString& selector) {
  const QString sel = selector.trimmed().isEmpty() ? QStringLiteral("stash@{0}") : selector.trimmed();
  if (!isSafeRevisionToken(sel)) {
    return failAsync(QStringLiteral("stash-drop"), tr("Invalid stash selector: %1").arg(selector));
  }
  return launchGit(repoRoot, QStringLiteral("stash-drop"), {QStringLiteral("stash"), QStringLiteral("drop"), sel});
}

uint64_t GitPowerOpsService::stashBranch(const QString& repoRoot,
                                         const QString& branchName,
                                         const QString& selector) {
  const QString sel = selector.trimmed().isEmpty() ? QStringLiteral("stash@{0}") : selector.trimmed();
  if (!isSafeBranchName(branchName) || !isSafeRevisionToken(sel)) {
    return failAsync(QStringLiteral("stash-branch"), tr("Invalid branch name or stash selector"));
  }
  return launchGit(repoRoot, QStringLiteral("stash-branch"),
                   {QStringLiteral("stash"), QStringLiteral("branch"), branchName.trimmed(), sel});
}

uint64_t GitPowerOpsService::stashShowPatch(const QString& repoRoot, const QString& selector) {
  const QString sel = selector.trimmed().isEmpty() ? QStringLiteral("stash@{0}") : selector.trimmed();
  if (!isSafeRevisionToken(sel)) {
    return failAsync(QStringLiteral("stash-show"), tr("Invalid stash selector: %1").arg(selector),
                     [this, sel](const GitOpResult& r) { emit stashPatchReady(r.requestId, sel, QString(), r); });
  }
  QStringList args = {QStringLiteral("stash"), QStringLiteral("show"), QStringLiteral("-p")};
  args.append(gitReadOnlyDiffFlags());
  args << sel;
  return launchGit(repoRoot, QStringLiteral("stash-show"), args, [this, sel](const GitOpResult& r) {
    emit stashPatchReady(r.requestId, sel, r.ok ? r.stdoutText : QString(), r);
  });
}

}  // namespace gridlock::core::git
