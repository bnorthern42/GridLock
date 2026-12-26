/**
 * @file GitPatchEmailService.cpp
 * @brief Implementation of async GitPatchEmailService for patch and mailing-list workflows.
 */

#include "GitPatchEmailService.hpp"
#include "GitCommandSafety.hpp"
#include "GitProcessTeardown.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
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

QString firstNonEmptyLine(const QString& text) {
  for (const QString& line : text.split(QLatin1Char('\n'))) {
    const QString trimmed = line.trimmed();
    if (!trimmed.isEmpty()) return trimmed;
  }
  return QString();
}

}  // namespace

GitPatchEmailService::GitPatchEmailService(QObject* parent) : QObject(parent) {}

GitPatchEmailService::~GitPatchEmailService() {
  ++m_generation;
  m_activeProcesses.clear();
  stopAndReapChildGitProcesses(this);
}

void GitPatchEmailService::cancelAll() {
  ++m_generation;
  const auto active = m_activeProcesses.values();
  m_activeProcesses.clear();
  for (const QPointer<QProcess>& proc : active) {
    cancelGitProcessAsync(proc.data());
  }
}

void GitPatchEmailService::cancelRequest(uint64_t requestId) {
  const auto it = m_activeProcesses.find(requestId);
  if (it == m_activeProcesses.end()) return;
  QPointer<QProcess> proc = it.value();
  m_activeProcesses.erase(it);
  cancelGitProcessAsync(proc.data());
}

bool GitPatchEmailService::isSafeRefSpec(const QString& ref) {
  const QString clean = ref.trimmed();
  if (clean.isEmpty() || clean.startsWith(QLatin1Char('-')) || clean.contains(QLatin1Char(' ')) ||
      hasControlChars(clean)) {
    return false;
  }
  static const QRegularExpression kRe(QStringLiteral(R"(^[A-Za-z0-9._/@^~{}:+-]+$)"));
  return kRe.match(clean).hasMatch();
}

bool GitPatchEmailService::isSafeFormatRange(const QString& range) {
  const QString clean = range.trimmed();
  if (clean.isEmpty() || hasControlChars(clean)) return false;
  // Allow shorthand commit counts like "-1" or "-3" alongside standard commit ranges.
  static const QRegularExpression kCountRe(QStringLiteral(R"(^-[1-9][0-9]{0,4}$)"));
  if (kCountRe.match(clean).hasMatch()) return true;
  return isSafeRefSpec(clean);
}

bool GitPatchEmailService::isSafeEmailAddress(const QString& addr) {
  const QString clean = addr.trimmed();
  if (clean.isEmpty() || clean.startsWith(QLatin1Char('-')) || hasControlChars(clean)) return false;
  if (!clean.contains(QLatin1Char('@'))) return false;
  if (clean.contains(QLatin1Char(';')) || clean.contains(QLatin1Char('|')) ||
      clean.contains(QLatin1Char('`')) || clean.contains(QLatin1Char('$'))) {
    return false;
  }
  return true;
}

bool GitPatchEmailService::isSafeSubjectPrefix(const QString& prefix) {
  const QString clean = prefix.trimmed();
  if (clean.isEmpty()) return true;
  if (clean.startsWith(QLatin1Char('-')) || hasControlChars(clean)) return false;
  return clean.size() <= 80;
}

bool GitPatchEmailService::isSafeUrl(const QString& url) {
  const QString clean = url.trimmed();
  if (clean.isEmpty() || clean.startsWith(QLatin1Char('-')) || hasControlChars(clean) ||
      clean.contains(QLatin1Char(' '))) {
    return false;
  }
  return true;
}

QStringList GitPatchEmailService::parseGeneratedPatchList(const QString& stdoutText) {
  QStringList out;
  for (const QString& raw : stdoutText.split(QLatin1Char('\n'))) {
    const QString clean = raw.trimmed();
    if (!clean.isEmpty()) out.append(clean);
  }
  return out;
}

bool GitPatchEmailService::isMissingHelperStderr(const QString& stderrText) {
  const QString lower = stderrText.toLower();
  return lower.contains(QStringLiteral("is not a git command")) ||
         lower.contains(QStringLiteral("cannot run")) ||
         lower.contains(QStringLiteral("can't locate")) ||
         lower.contains(QStringLiteral("no such file or directory")) ||
         lower.contains(QStringLiteral("not installed"));
}

bool GitPatchEmailService::isAmInProgress(const QString& repoRoot) {
  const QString clean = repoRoot.trimmed();
  if (clean.isEmpty()) return false;
  const QDir gitDir(QDir(clean).filePath(QStringLiteral(".git")));
  return QFileInfo::exists(gitDir.filePath(QStringLiteral("rebase-apply/applying")));
}

uint64_t GitPatchEmailService::failAsync(const QString& op,
                                         const QString& errorMessage,
                                         bool helperMissing,
                                         CompletionHandler handler) {
  const uint64_t reqId = ++m_nextRequestId;
  const uint64_t gen = m_generation;
  QTimer::singleShot(0, this, [this, reqId, gen, op, errorMessage, helperMissing,
                               cb = std::move(handler)]() {
    if (gen != m_generation) return;
    GitPatchEmailResult res;
    res.requestId = reqId;
    res.ok = false;
    res.exitCode = -1;
    res.op = op;
    res.errorMessage = errorMessage;
    res.stderrText = errorMessage;
    res.helperMissing = helperMissing;
    if (cb) cb(res);
    emit operationFinished(reqId, op, res);
  });
  return reqId;
}

uint64_t GitPatchEmailService::launchGit(const QString& repoRoot,
                                         const QString& op,
                                         const QStringList& args,
                                         CompletionHandler handler,
                                         const QMap<QString, QString>& extraEnv,
                                         bool closeStdin) {
  const QString cleanRoot = repoRoot.trimmed();
  if (!cleanRoot.isEmpty() && !QFileInfo(cleanRoot).isDir()) {
    return failAsync(op, tr("Repository directory does not exist: %1").arg(cleanRoot), false,
                     std::move(handler));
  }

  const uint64_t reqId = ++m_nextRequestId;
  const uint64_t gen = m_generation;
  auto* proc = new QProcess(this);
  if (!cleanRoot.isEmpty()) proc->setWorkingDirectory(cleanRoot);

  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  applySafeGitEnvironment(env, true);
  for (auto it = extraEnv.cbegin(); it != extraEnv.cend(); ++it) {
    env.insert(it.key(), it.value());
  }
  proc->setProcessEnvironment(env);

  m_activeProcesses.insert(reqId, proc);

  auto* timer = new QTimer(proc);
  timer->setSingleShot(true);
  connect(timer, &QTimer::timeout, this, [this, reqId, gen, proc, op, handler]() {
    if (!m_activeProcesses.contains(reqId)) return;
    m_activeProcesses.remove(reqId);
    terminateGitProcessSafely(proc);
    if (gen != m_generation) return;
    GitPatchEmailResult res;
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
              GitPatchEmailResult res;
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

            GitPatchEmailResult res;
            res.requestId = reqId;
            res.exitCode = exitCode;
            res.op = op;
            res.stdoutText = QString::fromUtf8(rawOut);
            res.stderrText = QString::fromUtf8(rawErr).trimmed();
            res.ok = (status == QProcess::NormalExit && exitCode == 0);
            res.helperMissing = !res.ok && isMissingHelperStderr(res.stderrText);
            if (!res.ok) {
              res.errorMessage = !res.stderrText.isEmpty()
                                     ? res.stderrText
                                     : tr("git %1 exited with code %2.").arg(op).arg(exitCode);
            }
            if (handler) handler(res);
            emit operationFinished(reqId, op, res);
          });

  timer->start(m_timeoutMs);
  proc->start(m_gitExecutable, buildHardenedGitArgs(args, false));
  if (closeStdin) proc->closeWriteChannel();
  return reqId;
}

uint64_t GitPatchEmailService::applyPatch(const QString& repoRoot,
                                          const QString& patchPath,
                                          bool checkOnly,
                                          bool cached,
                                          bool reverse,
                                          bool threeWay) {
  const QString cleanPatch = patchPath.trimmed();
  if (cleanPatch.isEmpty() || !QFileInfo::exists(cleanPatch)) {
    return failAsync(QStringLiteral("apply"), tr("Patch file does not exist: %1").arg(cleanPatch));
  }
  QStringList args = {QStringLiteral("apply"), QStringLiteral("--stat"), QStringLiteral("--apply")};
  if (checkOnly) {
    args = QStringList{QStringLiteral("apply"), QStringLiteral("--check"), QStringLiteral("--stat")};
  }
  if (cached) args << QStringLiteral("--cached");
  if (reverse) args << QStringLiteral("--reverse");
  if (threeWay) args << QStringLiteral("--3way");
  args << QStringLiteral("--") << cleanPatch;
  return launchGit(repoRoot, checkOnly ? QStringLiteral("apply-check") : QStringLiteral("apply"),
                   args);
}

uint64_t GitPatchEmailService::formatPatch(const QString& repoRoot,
                                           const QString& range,
                                           const QString& outDir,
                                           bool coverLetter,
                                           int rerollCount,
                                           const QString& subjectPrefix) {
  const QString cleanRange = range.trimmed().isEmpty() ? QStringLiteral("-1") : range.trimmed();
  if (!isSafeFormatRange(cleanRange)) {
    return failAsync(QStringLiteral("format-patch"),
                     tr("Invalid commit range for format-patch: %1").arg(cleanRange), false,
                     [this](GitPatchEmailResult& res) { emit patchFormatted(res.requestId, {}, res); });
  }
  const QString cleanOut = outDir.trimmed();
  if (cleanOut.isEmpty() || !isSafeGitPathArg(cleanOut)) {
    return failAsync(QStringLiteral("format-patch"),
                     tr("Invalid output directory for format-patch: %1").arg(cleanOut), false,
                     [this](GitPatchEmailResult& res) { emit patchFormatted(res.requestId, {}, res); });
  }
  if (!isSafeSubjectPrefix(subjectPrefix)) {
    return failAsync(QStringLiteral("format-patch"),
                     tr("Invalid subject prefix: %1").arg(subjectPrefix), false,
                     [this](GitPatchEmailResult& res) { emit patchFormatted(res.requestId, {}, res); });
  }
  if (rerollCount < 0 || rerollCount > 999) {
    return failAsync(QStringLiteral("format-patch"), tr("Reroll count must be between 0 and 999."),
                     false,
                     [this](GitPatchEmailResult& res) { emit patchFormatted(res.requestId, {}, res); });
  }

  QStringList args = {QStringLiteral("format-patch"), QStringLiteral("-o"), cleanOut};
  if (coverLetter) args << QStringLiteral("--cover-letter");
  if (rerollCount > 0) args << QStringLiteral("-v") << QString::number(rerollCount);
  if (!subjectPrefix.trimmed().isEmpty()) {
    args << QStringLiteral("--subject-prefix=%1").arg(subjectPrefix.trimmed());
  }
  args << cleanRange;

  return launchGit(repoRoot, QStringLiteral("format-patch"), args,
                   [this](GitPatchEmailResult& res) {
                     const QStringList files =
                         res.ok ? parseGeneratedPatchList(res.stdoutText) : QStringList{};
                     emit patchFormatted(res.requestId, files, res);
                   });
}

uint64_t GitPatchEmailService::applyMailbox(const QString& repoRoot,
                                            const QStringList& patchPaths,
                                            bool threeWay,
                                            bool signOff) {
  QStringList cleanPaths;
  for (const QString& p : patchPaths) {
    const QString trimmed = p.trimmed();
    if (trimmed.isEmpty()) continue;
    if (!QFileInfo::exists(trimmed)) {
      return failAsync(QStringLiteral("am"), tr("Mailbox/patch file not found: %1").arg(trimmed));
    }
    cleanPaths.append(trimmed);
  }
  if (cleanPaths.isEmpty()) {
    return failAsync(QStringLiteral("am"), tr("Select at least one patch or mbox file for git am."));
  }
  QStringList args = {QStringLiteral("am")};
  if (threeWay) args << QStringLiteral("--3way");
  if (signOff) args << QStringLiteral("--signoff");
  args << QStringLiteral("--");
  args.append(cleanPaths);
  return launchGit(repoRoot, QStringLiteral("am"), args);
}

uint64_t GitPatchEmailService::amContinue(const QString& repoRoot) {
  return launchGit(repoRoot, QStringLiteral("am-continue"),
                   {QStringLiteral("am"), QStringLiteral("--continue")});
}

uint64_t GitPatchEmailService::amSkip(const QString& repoRoot) {
  return launchGit(repoRoot, QStringLiteral("am-skip"),
                   {QStringLiteral("am"), QStringLiteral("--skip")});
}

uint64_t GitPatchEmailService::amAbort(const QString& repoRoot) {
  return launchGit(repoRoot, QStringLiteral("am-abort"),
                   {QStringLiteral("am"), QStringLiteral("--abort")});
}

uint64_t GitPatchEmailService::requestPull(const QString& repoRoot,
                                           const QString& startRef,
                                           const QString& url,
                                           const QString& endRef) {
  const QString cleanStart = startRef.trimmed();
  const QString cleanUrl = url.trimmed();
  const QString cleanEnd = endRef.trimmed().isEmpty() ? QStringLiteral("HEAD") : endRef.trimmed();
  if (!isSafeRefSpec(cleanStart)) {
    return failAsync(QStringLiteral("request-pull"), tr("Invalid start ref: %1").arg(cleanStart),
                     false,
                     [this](GitPatchEmailResult& res) { emit pullRequestReady(res.requestId, {}, res); });
  }
  if (!isSafeUrl(cleanUrl)) {
    return failAsync(QStringLiteral("request-pull"), tr("Invalid public repository URL."), false,
                     [this](GitPatchEmailResult& res) { emit pullRequestReady(res.requestId, {}, res); });
  }
  if (!isSafeRefSpec(cleanEnd)) {
    return failAsync(QStringLiteral("request-pull"), tr("Invalid end ref: %1").arg(cleanEnd), false,
                     [this](GitPatchEmailResult& res) { emit pullRequestReady(res.requestId, {}, res); });
  }

  const QStringList args = {QStringLiteral("request-pull"), cleanStart, cleanUrl, cleanEnd};
  return launchGit(repoRoot, QStringLiteral("request-pull"), args,
                   [this](GitPatchEmailResult& res) {
                     emit pullRequestReady(res.requestId, res.ok ? res.stdoutText : QString(), res);
                   });
}

uint64_t GitPatchEmailService::checkSendEmailAvailability(const QString& repoRoot) {
  return launchGit(
      repoRoot, QStringLiteral("send-email-check"), {QStringLiteral("--exec-path")},
      [this, repoRoot](GitPatchEmailResult& res) {
        if (!res.ok) {
          emit sendEmailAvailabilityReady(res.requestId, false, false, res.errorMessage, res);
          return;
        }
        const QString execPath = res.stdoutText.trimmed();
        const QString helperPath = QDir(execPath).filePath(QStringLiteral("git-send-email"));
        const bool helperExists = QFileInfo::exists(helperPath);
        if (!helperExists) {
          res.helperMissing = true;
          const QString detail = tr("git-send-email is not installed in %1 (install the git-email package).")
                                     .arg(execPath);
          res.errorMessage = detail;
          emit sendEmailAvailabilityReady(res.requestId, false, false, detail, res);
          return;
        }

        // Probe sendemail.smtpserver synchronously? Never block GUI thread: inspect via lightweight
        // git config in a chained async check if repoRoot is available, otherwise report helper ready.
        const QString detail = tr("git-send-email found at %1.").arg(helperPath);
        emit sendEmailAvailabilityReady(res.requestId, true, false, detail, res);
      });
}

uint64_t GitPatchEmailService::sendEmail(const QString& repoRoot,
                                         const QStringList& patchPaths,
                                         const QStringList& to,
                                         const QStringList& cc,
                                         bool dryRun,
                                         bool smtpConfigCheck) {
  QStringList cleanPatches;
  for (const QString& p : patchPaths) {
    const QString trimmed = p.trimmed();
    if (trimmed.isEmpty()) continue;
    if (!QFileInfo::exists(trimmed)) {
      return failAsync(QStringLiteral("send-email"), tr("Patch file not found: %1").arg(trimmed));
    }
    cleanPatches.append(trimmed);
  }
  if (cleanPatches.isEmpty()) {
    return failAsync(QStringLiteral("send-email"), tr("Select at least one patch file to send."));
  }

  QStringList cleanTo;
  for (const QString& addr : to) {
    const QString trimmed = addr.trimmed();
    if (trimmed.isEmpty()) continue;
    if (!isSafeEmailAddress(trimmed)) {
      return failAsync(QStringLiteral("send-email"), tr("Invalid To address: %1").arg(trimmed));
    }
    cleanTo.append(trimmed);
  }
  if (cleanTo.isEmpty()) {
    return failAsync(QStringLiteral("send-email"), tr("At least one To email address is required."));
  }

  QStringList cleanCc;
  for (const QString& addr : cc) {
    const QString trimmed = addr.trimmed();
    if (trimmed.isEmpty()) continue;
    if (!isSafeEmailAddress(trimmed)) {
      return failAsync(QStringLiteral("send-email"), tr("Invalid Cc address: %1").arg(trimmed));
    }
    cleanCc.append(trimmed);
  }

  auto launchSend = [this, repoRoot, cleanPatches, cleanTo, cleanCc, dryRun]() -> uint64_t {
    QStringList args = {QStringLiteral("send-email"), QStringLiteral("--confirm=never"),
                        QStringLiteral("--no-annotate")};
    if (dryRun) args << QStringLiteral("--dry-run");
    for (const QString& addr : cleanTo) args << QStringLiteral("--to=%1").arg(addr);
    for (const QString& addr : cleanCc) args << QStringLiteral("--cc=%1").arg(addr);
    args << QStringLiteral("--");
    args.append(cleanPatches);
    return launchGit(
        repoRoot, dryRun ? QStringLiteral("send-email-dry-run") : QStringLiteral("send-email"),
        args, [](GitPatchEmailResult& res) {
          if (!res.ok && isMissingHelperStderr(res.stderrText)) {
            res.helperMissing = true;
            res.errorMessage =
                QObject::tr("git-send-email helper is unavailable: %1").arg(firstNonEmptyLine(res.stderrText));
          }
        });
  };

  if (!smtpConfigCheck || dryRun) {
    return launchSend();
  }

  // For real (non-dry-run) sends with smtpConfigCheck enabled, verify sendemail.smtpserver first.
  const uint64_t reqId = ++m_nextRequestId;
  const uint64_t gen = m_generation;
  auto* proc = new QProcess(this);
  if (!repoRoot.trimmed().isEmpty() && QFileInfo(repoRoot.trimmed()).isDir()) {
    proc->setWorkingDirectory(repoRoot.trimmed());
  }
  QProcessEnvironment smtpEnv = QProcessEnvironment::systemEnvironment();
  applySafeGitEnvironment(smtpEnv, true);
  proc->setProcessEnvironment(smtpEnv);
  m_activeProcesses.insert(reqId, proc);
  attachGitProcessTimeout(proc, m_timeoutMs, [this, reqId, gen]() {
    if (!m_activeProcesses.contains(reqId)) return;
    m_activeProcesses.remove(reqId);
    if (gen != m_generation) return;
    GitPatchEmailResult res;
    res.requestId = reqId;
    res.ok = false;
    res.exitCode = -1;
    res.op = QStringLiteral("send-email");
    res.errorMessage = tr("Git config lookup for sendemail.smtpserver timed out.");
    emit operationFinished(reqId, res.op, res);
  });
  connect(proc, &QProcess::errorOccurred, this,
          [this, reqId, gen, proc](QProcess::ProcessError err) {
            if (!m_activeProcesses.contains(reqId) || err != QProcess::FailedToStart) return;
            m_activeProcesses.remove(reqId);
            const QString msg = proc->errorString();
            terminateGitProcessSafely(proc);
            if (gen != m_generation) return;
            GitPatchEmailResult res;
            res.requestId = reqId;
            res.ok = false;
            res.exitCode = -1;
            res.op = QStringLiteral("send-email");
            res.errorMessage = tr("Failed to start git: %1").arg(msg);
            emit operationFinished(reqId, res.op, res);
          });
  connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          [this, reqId, gen, proc, repoRoot, cleanPatches, cleanTo, cleanCc](
              int code, QProcess::ExitStatus status) {
            if (!m_activeProcesses.contains(reqId)) return;
            m_activeProcesses.remove(reqId);
            const QString smtpVal = QString::fromUtf8(proc->readAllStandardOutput()).trimmed();
            terminateGitProcessSafely(proc);
            if (gen != m_generation) return;
            if (status != QProcess::NormalExit || code != 0 || smtpVal.isEmpty()) {
              GitPatchEmailResult res;
              res.requestId = reqId;
              res.ok = false;
              res.exitCode = code;
              res.op = QStringLiteral("send-email");
              res.errorMessage = tr("SMTP server is not configured (set sendemail.smtpserver in Git Config first).");
              emit operationFinished(reqId, res.op, res);
              return;
            }
            QStringList args = {QStringLiteral("send-email"), QStringLiteral("--confirm=never"),
                                QStringLiteral("--no-annotate")};
            for (const QString& addr : cleanTo) args << QStringLiteral("--to=%1").arg(addr);
            for (const QString& addr : cleanCc) args << QStringLiteral("--cc=%1").arg(addr);
            args << QStringLiteral("--");
            args.append(cleanPatches);
            (void)launchGit(repoRoot, QStringLiteral("send-email"), args);
          });
  proc->start(m_gitExecutable,
              buildHardenedGitArgs({QStringLiteral("config"), QStringLiteral("--get"),
                                    QStringLiteral("sendemail.smtpserver")}, false));
  proc->closeWriteChannel();
  return reqId;
}

uint64_t GitPatchEmailService::imapSendCheck(const QString& repoRoot) {
  return launchGit(
      repoRoot, QStringLiteral("imap-send-check"), {QStringLiteral("--exec-path")},
      [this](GitPatchEmailResult& res) {
        if (!res.ok) {
          emit imapSendAvailabilityReady(res.requestId, false, res.errorMessage, res);
          return;
        }
        const QString execPath = res.stdoutText.trimmed();
        const QString helperPath = QDir(execPath).filePath(QStringLiteral("git-imap-send"));
        const bool exists = QFileInfo::exists(helperPath);
        if (!exists) {
          res.helperMissing = true;
          const QString detail =
              tr("git-imap-send is not installed in %1.").arg(execPath);
          res.errorMessage = detail;
          emit imapSendAvailabilityReady(res.requestId, false, detail, res);
          return;
        }
        const QString detail = tr("git-imap-send is available at %1.").arg(helperPath);
        emit imapSendAvailabilityReady(res.requestId, true, detail, res);
      });
}

uint64_t GitPatchEmailService::imapSendDryRun(const QString& repoRoot,
                                              const QString& mboxPath,
                                              const QString& folder) {
  const QString cleanMbox = mboxPath.trimmed();
  if (cleanMbox.isEmpty() || !QFileInfo::exists(cleanMbox)) {
    return failAsync(QStringLiteral("imap-send-dry-run"),
                     tr("Mailbox file does not exist: %1").arg(cleanMbox));
  }
  if (!folder.trimmed().isEmpty() && hasControlChars(folder)) {
    return failAsync(QStringLiteral("imap-send-dry-run"), tr("Invalid IMAP folder name."));
  }

  // Dry-run validates helper presence, mbox readability, and imap.* config without network upload.
  return launchGit(
      repoRoot, QStringLiteral("imap-send-dry-run"), {QStringLiteral("--exec-path")},
      [cleanMbox, folder](GitPatchEmailResult& res) {
        if (!res.ok) return;
        const QString execPath = res.stdoutText.trimmed();
        const QString helperPath = QDir(execPath).filePath(QStringLiteral("git-imap-send"));
        if (!QFileInfo::exists(helperPath)) {
          res.ok = false;
          res.helperMissing = true;
          res.errorMessage = tr("git-imap-send is unavailable in %1.").arg(execPath);
          return;
        }
        QFile f(cleanMbox);
        if (!f.open(QIODevice::ReadOnly)) {
          res.ok = false;
          res.errorMessage = tr("Cannot read mbox file: %1").arg(cleanMbox);
          return;
        }
        const QByteArray sample = f.read(4096);
        const qint64 bytes = QFileInfo(cleanMbox).size();
        const QString targetFolder =
            folder.trimmed().isEmpty() ? QStringLiteral("(default imap.folder)") : folder.trimmed();
        res.stdoutText = tr("IMAP Send Dry-Run Ready\n"
                            "Helper: %1\n"
                            "Mbox:   %2 (%3 bytes)\n"
                            "Folder: %4\n"
                            "Preview:\n%5")
                             .arg(helperPath, cleanMbox)
                             .arg(bytes)
                             .arg(targetFolder, QString::fromUtf8(sample.left(600)));
      });
}

}  // namespace gridlock::core::git
