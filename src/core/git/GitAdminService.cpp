/**
 * @file GitAdminService.cpp
 * @brief Implementation of async GitAdminService for repository administration and maintenance.
 */

#include "GitAdminService.hpp"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>

namespace gridlock::core::git {

namespace {

constexpr qsizetype kMaxCapturedBytes = 2 * 1024 * 1024;

bool hasControlChars(const QString& s) {
  for (const QChar ch : s) {
    if (ch.unicode() < 0x20 || ch.unicode() == 0x7f) return true;
  }
  return false;
}

}  // namespace

GitAdminService::GitAdminService(QObject* parent) : QObject(parent) {}

GitAdminService::~GitAdminService() { cancelAll(); }

void GitAdminService::cancelAll() {
  ++m_generation;
  const auto active = m_activeProcesses.values();
  m_activeProcesses.clear();
  for (const QPointer<QProcess>& proc : active) {
    if (!proc) continue;
    proc->disconnect(this);
    if (proc->state() != QProcess::NotRunning) proc->kill();
    proc->deleteLater();
  }
}

void GitAdminService::cancelRequest(uint64_t requestId) {
  const auto it = m_activeProcesses.find(requestId);
  if (it == m_activeProcesses.end()) return;
  QPointer<QProcess> proc = it.value();
  m_activeProcesses.erase(it);
  if (proc) {
    proc->disconnect(this);
    if (proc->state() != QProcess::NotRunning) proc->kill();
    proc->deleteLater();
  }
}

bool GitAdminService::isSafeObjectSpec(const QString& spec) {
  const QString clean = spec.trimmed();
  if (clean.isEmpty() || clean.startsWith(QLatin1Char('-')) || clean.contains(QLatin1Char(' ')) ||
      hasControlChars(clean)) {
    return false;
  }
  static const QRegularExpression kRe(QStringLiteral(R"(^[A-Za-z0-9._/@^~{}:+-]+$)"));
  return kRe.match(clean).hasMatch();
}

bool GitAdminService::isAllowedMaintenanceTask(const QString& task) {
  const QString clean = task.trimmed();
  if (clean.isEmpty()) return true;
  return clean == QLatin1String("gc") || clean == QLatin1String("commit-graph") ||
         clean == QLatin1String("prefetch") || clean == QLatin1String("loose-objects") ||
         clean == QLatin1String("incremental-repack") || clean == QLatin1String("pack-refs");
}

QStringList GitAdminService::parseCleanPreviewPaths(const QString& stdoutText) {
  QStringList out;
  const QString prefix = QStringLiteral("Would remove ");
  for (const QString& raw : stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    const QString line = raw.trimmed();
    if (line.startsWith(prefix)) {
      out.append(line.mid(prefix.size()).trimmed());
    } else if (!line.isEmpty()) {
      out.append(line);
    }
  }
  return out;
}

QMap<QString, QString> GitAdminService::parseCountObjectsOutput(const QString& stdoutText) {
  QMap<QString, QString> stats;
  for (const QString& raw : stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    const int colon = raw.indexOf(QLatin1Char(':'));
    if (colon <= 0) continue;
    const QString key = raw.left(colon).trimmed();
    const QString val = raw.mid(colon + 1).trimmed();
    if (!key.isEmpty()) stats.insert(key, val);
  }
  return stats;
}

QStringList GitAdminService::parseLineList(const QString& stdoutText) {
  QStringList out;
  for (const QString& raw : stdoutText.split(QLatin1Char('\n'))) {
    const QString line = raw.trimmed();
    if (!line.isEmpty()) out.append(line);
  }
  return out;
}

uint64_t GitAdminService::failAsync(const QString& op,
                                    const QString& errorMessage,
                                    CompletionHandler handler) {
  const uint64_t reqId = ++m_nextRequestId;
  const uint64_t gen = m_generation;
  QTimer::singleShot(0, this, [this, reqId, gen, op, errorMessage, cb = std::move(handler)]() {
    if (gen != m_generation) return;
    GitAdminOpResult res;
    res.requestId = reqId;
    res.ok = false;
    res.exitCode = -1;
    res.op = op;
    res.errorMessage = errorMessage;
    res.stderrText = errorMessage;
    if (cb) cb(res);
    emit operationFinished(reqId, op, res);
  });
  return reqId;
}

uint64_t GitAdminService::launchGit(const QString& repoRoot,
                                    const QString& op,
                                    const QStringList& args,
                                    CompletionHandler handler) {
  const QString cleanRoot = repoRoot.trimmed();
  if (cleanRoot.isEmpty() || !QFileInfo(cleanRoot).isDir()) {
    return failAsync(op, tr("Repository directory does not exist: %1").arg(cleanRoot),
                     std::move(handler));
  }

  const uint64_t reqId = ++m_nextRequestId;
  const uint64_t gen = m_generation;
  auto* proc = new QProcess(this);
  proc->setWorkingDirectory(cleanRoot);

  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
  env.insert(QStringLiteral("GIT_PAGER"), QStringLiteral("cat"));
  env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
  proc->setProcessEnvironment(env);

  m_activeProcesses.insert(reqId, proc);

  auto* timer = new QTimer(proc);
  timer->setSingleShot(true);
  connect(timer, &QTimer::timeout, this, [this, reqId, gen, proc, op, handler]() {
    if (!m_activeProcesses.contains(reqId)) return;
    m_activeProcesses.remove(reqId);
    proc->disconnect(this);
    if (proc->state() != QProcess::NotRunning) proc->kill();
    proc->deleteLater();
    if (gen != m_generation) return;
    GitAdminOpResult res;
    res.requestId = reqId;
    res.ok = false;
    res.exitCode = -1;
    res.op = op;
    res.errorMessage = tr("Git %1 timed out after %2 ms.").arg(op).arg(m_timeoutMs);
    if (handler) handler(res);
    emit operationFinished(reqId, op, res);
  });

  connect(proc, &QProcess::errorOccurred, this,
          [this, reqId, gen, proc, op, timer, handler](QProcess::ProcessError err) {
            if (!m_activeProcesses.contains(reqId)) return;
            if (err == QProcess::FailedToStart) {
              timer->stop();
              m_activeProcesses.remove(reqId);
              const QString msg = proc->errorString();
              proc->disconnect(this);
              proc->deleteLater();
              if (gen != m_generation) return;
              GitAdminOpResult res;
              res.requestId = reqId;
              res.ok = false;
              res.exitCode = -1;
              res.op = op;
              res.errorMessage = tr("Failed to start git: %1").arg(msg);
              if (handler) handler(res);
              emit operationFinished(reqId, op, res);
            }
          });

  connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          [this, reqId, gen, proc, op, timer, handler](int exitCode, QProcess::ExitStatus status) {
            timer->stop();
            if (!m_activeProcesses.contains(reqId)) return;
            m_activeProcesses.remove(reqId);
            QByteArray rawOut = proc->readAllStandardOutput();
            QByteArray rawErr = proc->readAllStandardError();
            if (rawOut.size() > kMaxCapturedBytes) rawOut.truncate(kMaxCapturedBytes);
            if (rawErr.size() > kMaxCapturedBytes) rawErr.truncate(kMaxCapturedBytes);
            proc->disconnect(this);
            proc->deleteLater();
            if (gen != m_generation) return;

            GitAdminOpResult res;
            res.requestId = reqId;
            res.exitCode = exitCode;
            res.op = op;
            res.stdoutText = QString::fromUtf8(rawOut);
            res.stderrText = QString::fromUtf8(rawErr).trimmed();
            res.ok = (status == QProcess::NormalExit && exitCode == 0);
            if (!res.ok) {
              res.errorMessage = !res.stderrText.isEmpty()
                                     ? res.stderrText
                                     : tr("git %1 exited with code %2.").arg(op).arg(exitCode);
            }
            if (handler) handler(res);
            emit operationFinished(reqId, op, res);
          });

  timer->start(m_timeoutMs);
  proc->start(m_gitExecutable, args);
  proc->closeWriteChannel();
  return reqId;
}

uint64_t GitAdminService::previewClean(const QString& repoRoot,
                                       bool includeDirs,
                                       bool includeIgnored) {
  QStringList args = {QStringLiteral("clean"), QStringLiteral("-n")};
  if (includeDirs) args << QStringLiteral("-d");
  if (includeIgnored) args << QStringLiteral("-x");
  return launchGit(repoRoot, QStringLiteral("clean-preview"), args,
                   [this](GitAdminOpResult& res) {
                     const QStringList paths =
                         res.ok ? parseCleanPreviewPaths(res.stdoutText) : QStringList{};
                     emit cleanPreviewReady(res.requestId, paths, res);
                   });
}

uint64_t GitAdminService::runClean(const QString& repoRoot,
                                   bool includeDirs,
                                   bool includeIgnored) {
  QStringList args = {QStringLiteral("clean"), QStringLiteral("-f")};
  if (includeDirs) args << QStringLiteral("-d");
  if (includeIgnored) args << QStringLiteral("-x");
  return launchGit(repoRoot, QStringLiteral("clean"), args);
}

uint64_t GitAdminService::runGc(const QString& repoRoot, bool aggressive) {
  QStringList args = {QStringLiteral("gc")};
  args << (aggressive ? QStringLiteral("--aggressive") : QStringLiteral("--auto"));
  return launchGit(repoRoot, QStringLiteral("gc"), args);
}

uint64_t GitAdminService::runRepack(const QString& repoRoot, bool all, bool removeRedundant) {
  QStringList args = {QStringLiteral("repack")};
  if (all) args << QStringLiteral("-a");
  if (removeRedundant) args << QStringLiteral("-d");
  return launchGit(repoRoot, QStringLiteral("repack"), args);
}

uint64_t GitAdminService::runPrune(const QString& repoRoot, bool dryRun) {
  QStringList args = {QStringLiteral("prune")};
  if (dryRun) args << QStringLiteral("-n");
  return launchGit(repoRoot, dryRun ? QStringLiteral("prune-preview") : QStringLiteral("prune"),
                   args);
}

uint64_t GitAdminService::runFsck(const QString& repoRoot, bool full, bool dangling) {
  QStringList args = {QStringLiteral("fsck"), QStringLiteral("--no-progress")};
  if (full) args << QStringLiteral("--full");
  if (!dangling) args << QStringLiteral("--no-dangling");
  return launchGit(repoRoot, QStringLiteral("fsck"), args);
}

uint64_t GitAdminService::countObjects(const QString& repoRoot) {
  return launchGit(repoRoot, QStringLiteral("count-objects"),
                   {QStringLiteral("count-objects"), QStringLiteral("-vH")},
                   [this](GitAdminOpResult& res) {
                     const auto stats =
                         res.ok ? parseCountObjectsOutput(res.stdoutText) : QMap<QString, QString>{};
                     emit objectStatsReady(res.requestId, stats, res);
                   });
}

uint64_t GitAdminService::maintenanceRun(const QString& repoRoot, const QString& task) {
  const QString cleanTask = task.trimmed();
  if (!isAllowedMaintenanceTask(cleanTask)) {
    return failAsync(QStringLiteral("maintenance-run"),
                     tr("Unsupported git maintenance task: %1").arg(cleanTask));
  }
  QStringList args = {QStringLiteral("maintenance"), QStringLiteral("run")};
  if (!cleanTask.isEmpty()) args << QStringLiteral("--task=%1").arg(cleanTask);
  return launchGit(repoRoot, QStringLiteral("maintenance-run"), args);
}

uint64_t GitAdminService::maintenanceRegister(const QString& repoRoot) {
  return launchGit(repoRoot, QStringLiteral("maintenance-register"),
                   {QStringLiteral("maintenance"), QStringLiteral("register")});
}

uint64_t GitAdminService::commitGraphWrite(const QString& repoRoot, bool reachable) {
  QStringList args = {QStringLiteral("commit-graph"), QStringLiteral("write")};
  if (reachable) args << QStringLiteral("--reachable");
  return launchGit(repoRoot, QStringLiteral("commit-graph-write"), args);
}

uint64_t GitAdminService::commitGraphVerify(const QString& repoRoot) {
  return launchGit(repoRoot, QStringLiteral("commit-graph-verify"),
                   {QStringLiteral("commit-graph"), QStringLiteral("verify")});
}

uint64_t GitAdminService::listReplaceRefs(const QString& repoRoot) {
  return launchGit(repoRoot, QStringLiteral("replace-list"),
                   {QStringLiteral("replace"), QStringLiteral("-l")},
                   [this](GitAdminOpResult& res) {
                     const QStringList refs =
                         res.ok ? parseLineList(res.stdoutText) : QStringList{};
                     emit replaceRefsListed(res.requestId, refs, res);
                   });
}

uint64_t GitAdminService::createReplace(const QString& repoRoot,
                                        const QString& object,
                                        const QString& replacement,
                                        bool force) {
  if (!isSafeObjectSpec(object) || !isSafeObjectSpec(replacement)) {
    return failAsync(QStringLiteral("replace-create"),
                     tr("Invalid object or replacement reference."));
  }
  QStringList args = {QStringLiteral("replace")};
  if (force) args << QStringLiteral("-f");
  args << object.trimmed() << replacement.trimmed();
  return launchGit(repoRoot, QStringLiteral("replace-create"), args);
}

uint64_t GitAdminService::deleteReplace(const QString& repoRoot, const QString& object) {
  if (!isSafeObjectSpec(object)) {
    return failAsync(QStringLiteral("replace-delete"), tr("Invalid replace object reference."));
  }
  return launchGit(repoRoot, QStringLiteral("replace-delete"),
                   {QStringLiteral("replace"), QStringLiteral("-d"), object.trimmed()});
}

uint64_t GitAdminService::sparseCheckoutInit(const QString& repoRoot, bool cone) {
  QStringList args = {QStringLiteral("sparse-checkout"), QStringLiteral("init"),
                      cone ? QStringLiteral("--cone") : QStringLiteral("--no-cone")};
  return launchGit(repoRoot, QStringLiteral("sparse-checkout-init"), args);
}

uint64_t GitAdminService::sparseCheckoutSet(const QString& repoRoot,
                                            const QStringList& patterns,
                                            bool cone) {
  QStringList clean;
  for (const QString& p : patterns) {
    const QString trimmed = p.trimmed();
    if (trimmed.isEmpty() || hasControlChars(trimmed)) continue;
    clean.append(trimmed);
  }
  if (clean.isEmpty()) {
    return failAsync(QStringLiteral("sparse-checkout-set"),
                     tr("Provide at least one sparse-checkout path or pattern."));
  }
  QStringList args = {QStringLiteral("sparse-checkout"), QStringLiteral("set"),
                      cone ? QStringLiteral("--cone") : QStringLiteral("--no-cone"),
                      QStringLiteral("--")};
  args.append(clean);
  return launchGit(repoRoot, QStringLiteral("sparse-checkout-set"), args);
}

uint64_t GitAdminService::sparseCheckoutAdd(const QString& repoRoot, const QStringList& patterns) {
  QStringList clean;
  for (const QString& p : patterns) {
    const QString trimmed = p.trimmed();
    if (trimmed.isEmpty() || hasControlChars(trimmed)) continue;
    clean.append(trimmed);
  }
  if (clean.isEmpty()) {
    return failAsync(QStringLiteral("sparse-checkout-add"),
                     tr("Provide at least one path to add to sparse-checkout."));
  }
  QStringList args = {QStringLiteral("sparse-checkout"), QStringLiteral("add"),
                      QStringLiteral("--")};
  args.append(clean);
  return launchGit(repoRoot, QStringLiteral("sparse-checkout-add"), args);
}

uint64_t GitAdminService::sparseCheckoutDisable(const QString& repoRoot) {
  return launchGit(repoRoot, QStringLiteral("sparse-checkout-disable"),
                   {QStringLiteral("sparse-checkout"), QStringLiteral("disable")});
}

uint64_t GitAdminService::sparseCheckoutList(const QString& repoRoot) {
  return launchGit(repoRoot, QStringLiteral("sparse-checkout-list"),
                   {QStringLiteral("sparse-checkout"), QStringLiteral("list")},
                   [this](GitAdminOpResult& res) {
                     const QStringList patterns =
                         res.ok ? parseLineList(res.stdoutText) : QStringList{};
                     emit sparseCheckoutListed(res.requestId, patterns, res);
                   });
}

uint64_t GitAdminService::filterBranchAdvisory(const QString& repoRoot) {
  return launchGit(
      repoRoot, QStringLiteral("filter-branch-advisory"), {QStringLiteral("--exec-path")},
      [this](GitAdminOpResult& res) {
        const QString execPath = res.ok ? res.stdoutText.trimmed() : QString();
        const bool inPath = !QStandardPaths::findExecutable(QStringLiteral("git-filter-repo")).isEmpty();
        const bool inExecPath =
            !execPath.isEmpty() && QFileInfo::exists(QDir(execPath).filePath(QStringLiteral("git-filter-repo")));
        const bool installed = inPath || inExecPath;
        const QString advisory =
            installed
                ? tr("History Rewriting Notice (Read-Only)\n"
                     "git filter-branch is deprecated and has serious performance and safety pitfalls.\n"
                     "Recommended alternative: git filter-repo (detected on this system).\n"
                     "Example: git filter-repo --path <subdir> --invert-paths")
                : tr("History Rewriting Notice (Read-Only)\n"
                     "git filter-branch is deprecated and has serious performance and safety pitfalls.\n"
                     "Recommended alternative: install 'git-filter-repo' (not currently detected in PATH or %1).")
                      .arg(execPath);
        res.ok = true;
        res.stdoutText = advisory;
        emit filterBranchAdvisoryReady(res.requestId, installed, advisory, res);
      });
}

}  // namespace gridlock::core::git
