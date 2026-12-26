/**
 * @file GitNotesService.cpp
 * @brief Implementation of async, argument-array-only QProcess execution for `git notes`.
 */

#include "GitNotesService.hpp"
#include "GitCommandSafety.hpp"
#include "GitProcessTeardown.hpp"
#include "../managers/ConfigManager.hpp"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTimer>

namespace gridlock::core::git {

namespace {

bool hasUnsafeRefChars(const QString& s) {
  if (s.isEmpty() || s.startsWith(QLatin1Char('-')) || s.startsWith(QLatin1Char('/')) ||
      s.endsWith(QLatin1Char('/')) || s.endsWith(QLatin1Char('.')) ||
      s.contains(QStringLiteral("..")) || s.contains(QStringLiteral("//")) ||
      s.contains(QStringLiteral("@{")) || s.endsWith(QStringLiteral(".lock"))) {
    return true;
  }
  for (const QChar ch : s) {
    const ushort u = ch.unicode();
    if (u <= 0x20 || u == 0x7f) return true;
    if (ch == QLatin1Char('~') || ch == QLatin1Char('^') || ch == QLatin1Char(':') ||
        ch == QLatin1Char('?') || ch == QLatin1Char('*') || ch == QLatin1Char('[') ||
        ch == QLatin1Char('\\')) {
      return true;
    }
  }
  return false;
}

bool detectConflictError(const QString& stderrText) {
  const QString lower = stderrText.toLower();
  return lower.contains(QStringLiteral("already has a note")) ||
         lower.contains(QStringLiteral("cannot add notes")) ||
         lower.contains(QStringLiteral("non-fast-forward")) ||
         lower.contains(QStringLiteral("fetch first")) ||
         lower.contains(QStringLiteral("rejected")) ||
         lower.contains(QStringLiteral("conflict"));
}

bool detectNotFoundError(const QString& stderrText) {
  const QString lower = stderrText.toLower();
  return lower.contains(QStringLiteral("no note found")) ||
         lower.contains(QStringLiteral("has no note"));
}

QVector<GitNoteEntry> parseNotesListOutput(const QString& stdoutText) {
  QVector<GitNoteEntry> out;
  const QStringList lines = stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
  out.reserve(lines.size());
  for (const QString& raw : lines) {
    const QString line = raw.trimmed();
    if (line.isEmpty()) continue;
    const QStringList parts = line.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (parts.size() >= 2) {
      out.append(GitNoteEntry{parts[0], parts[1]});
    }
  }
  return out;
}

}  // namespace

GitNotesService::GitNotesService(QObject* parent) : QObject(parent) {}

GitNotesService::~GitNotesService() {
  ++m_generation;
  m_activeProcesses.clear();
  stopAndReapChildGitProcesses(this);
}

QString GitNotesService::normalizeNotesRef(const QString& ref) {
  const QString trimmed = ref.trimmed();
  if (trimmed.isEmpty()) {
    return QStringLiteral("refs/notes/commits");
  }
  if (trimmed.startsWith(QStringLiteral("refs/notes/"))) {
    const QString suffix = trimmed.mid(QStringLiteral("refs/notes/").size());
    if (hasUnsafeRefChars(suffix)) return QString();
    return trimmed;
  }
  if (trimmed.startsWith(QStringLiteral("refs/"))) {
    return QString();
  }
  if (hasUnsafeRefChars(trimmed)) {
    return QString();
  }
  return QStringLiteral("refs/notes/") + trimmed;
}

bool GitNotesService::isValidObjectToken(const QString& token) {
  const QString trimmed = token.trimmed();
  if (trimmed.isEmpty() || trimmed.startsWith(QLatin1Char('-'))) return false;
  for (const QChar ch : trimmed) {
    const ushort u = ch.unicode();
    if (u <= 0x20 || u == 0x7f) return false;
  }
  return true;
}

bool GitNotesService::isValidRemoteName(const QString& remote) {
  const QString trimmed = remote.trimmed();
  if (trimmed.isEmpty() || trimmed.startsWith(QLatin1Char('-'))) return false;
  for (const QChar ch : trimmed) {
    const ushort u = ch.unicode();
    if (u <= 0x20 || u == 0x7f) return false;
  }
  return true;
}

void GitNotesService::cancelAll() {
  ++m_generation;
  const auto active = m_activeProcesses.values();
  m_activeProcesses.clear();
  for (const QPointer<QProcess>& proc : active) {
    cancelGitProcessAsync(proc.data());
  }
}

void GitNotesService::cancelRequest(uint64_t requestId) {
  const auto it = m_activeProcesses.find(requestId);
  if (it == m_activeProcesses.end()) return;
  const QPointer<QProcess> proc = it.value();
  m_activeProcesses.erase(it);
  cancelGitProcessAsync(proc.data());
}

uint64_t GitNotesService::failAsync(const QString& op,
                                    const QString& normalizedRef,
                                    const QString& errorMessage,
                                    CompletionHandler handler) {
  const uint64_t reqId = ++m_nextRequestId;
  const uint64_t gen = m_generation;
  QTimer::singleShot(0, this, [this, gen, reqId, op, normalizedRef, errorMessage,
                               cb = std::move(handler)]() mutable {
    if (gen != m_generation) return;
    GitNotesOpResult res;
    res.requestId = reqId;
    res.ok = false;
    res.exitCode = -1;
    res.ref = normalizedRef;
    res.errorMessage = errorMessage;
    res.stderrText = errorMessage;
    if (cb) cb(res);
    emit operationFinished(reqId, op, res);
  });
  return reqId;
}

uint64_t GitNotesService::launchGit(const QString& repoRoot,
                                    const QString& op,
                                    const QString& normalizedRef,
                                    const QStringList& args,
                                    const QByteArray& stdinPayload,
                                    CompletionHandler handler) {
  const QString cleanRoot = repoRoot.trimmed();
  if (cleanRoot.isEmpty() || !QFileInfo(cleanRoot).isDir()) {
    return failAsync(op, normalizedRef,
                     tr("Repository directory does not exist: %1").arg(cleanRoot),
                     std::move(handler));
  }

  const uint64_t reqId = ++m_nextRequestId;
  const uint64_t gen = m_generation;

  auto* proc = new QProcess(this);
  proc->setWorkingDirectory(cleanRoot);
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  applySafeGitEnvironment(env, true);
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

  auto finalize = [this, proc, timer, state, reqId, gen, op, normalizedRef](
                      bool ok, int exitCode, const QString& errOverride) {
    if (state->completed) return;
    state->completed = true;
    timer->stop();
    const bool stillTracked = (m_activeProcesses.remove(reqId) > 0);
    const QString outStr = proc ? QString::fromUtf8(proc->readAllStandardOutput()) : QString();
    const QString errStr = proc ? QString::fromUtf8(proc->readAllStandardError()) : QString();
    if (proc) terminateGitProcessSafely(proc);
    if (!stillTracked || gen != m_generation) return;

    GitNotesOpResult res;
    res.requestId = reqId;
    res.ok = ok;
    res.exitCode = exitCode;
    res.ref = normalizedRef;
    res.stdoutText = outStr;
    res.stderrText = errStr.trimmed();
    res.notFound = !ok && detectNotFoundError(res.stderrText);
    res.conflict = !ok && detectConflictError(res.stderrText);
    if (!ok) {
      if (!errOverride.isEmpty()) {
        res.errorMessage = errOverride;
      } else if (!res.stderrText.isEmpty()) {
        res.errorMessage = res.stderrText;
      } else {
        res.errorMessage = tr("git %1 failed with exit code %2").arg(op).arg(exitCode);
      }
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
      finalize(false, -1, tr("Failed to start git executable for %1: %2").arg(op, proc->errorString()));
    }
  });

  connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          [state, finalize](int exitCode, QProcess::ExitStatus status) {
            if (state->completed) return;
            const bool ok = (status == QProcess::NormalExit && exitCode == 0);
            finalize(ok, exitCode, QString());
          });

  if (!stdinPayload.isEmpty()) {
    connect(proc, &QProcess::started, proc, [proc, stdinPayload]() {
      proc->write(stdinPayload);
      proc->closeWriteChannel();
    });
  } else {
    connect(proc, &QProcess::started, proc, [proc]() {
      proc->closeWriteChannel();
    });
  }

  const bool trustedWrite = ConfigManager::instance().isWorkspaceTrusted(cleanRoot) &&
                            isGitTrustedWriteSubcommand(args);
  timer->start();
  proc->start(m_gitExecutable, buildHardenedGitArgs(args, trustedWrite));
  return reqId;
}

uint64_t GitNotesService::listNotes(const QString& repoRoot, const QString& ref) {
  const QString fullRef = normalizeNotesRef(ref);
  if (fullRef.isEmpty()) {
    return failAsync(QStringLiteral("list"), ref, tr("Invalid notes ref: %1").arg(ref),
                     [this](const GitNotesOpResult& res) { emit notesListed(res.requestId, {}, res); });
  }
  const QStringList args = {QStringLiteral("notes"), QStringLiteral("--ref=%1").arg(fullRef),
                            QStringLiteral("list")};
  return launchGit(repoRoot, QStringLiteral("list"), fullRef, args, {},
                   [this](const GitNotesOpResult& res) {
                     const auto entries = res.ok ? parseNotesListOutput(res.stdoutText) : QVector<GitNoteEntry>{};
                     emit notesListed(res.requestId, entries, res);
                   });
}

uint64_t GitNotesService::showNote(const QString& repoRoot, const QString& commitHash, const QString& ref) {
  const QString fullRef = normalizeNotesRef(ref);
  const QString cleanCommit = commitHash.trimmed();
  if (fullRef.isEmpty()) {
    return failAsync(QStringLiteral("show"), ref, tr("Invalid notes ref: %1").arg(ref),
                     [this, cleanCommit](const GitNotesOpResult& res) {
                       emit noteShown(res.requestId, cleanCommit, QString(), res);
                     });
  }
  if (!isValidObjectToken(cleanCommit)) {
    return failAsync(QStringLiteral("show"), fullRef, tr("Invalid commit hash: %1").arg(commitHash),
                     [this, cleanCommit](const GitNotesOpResult& res) {
                       emit noteShown(res.requestId, cleanCommit, QString(), res);
                     });
  }
  const QStringList args = {QStringLiteral("notes"), QStringLiteral("--ref=%1").arg(fullRef),
                            QStringLiteral("show"), cleanCommit};
  return launchGit(repoRoot, QStringLiteral("show"), fullRef, args, {},
                   [this, cleanCommit](const GitNotesOpResult& res) {
                     emit noteShown(res.requestId, cleanCommit, res.ok ? res.stdoutText : QString(), res);
                   });
}

uint64_t GitNotesService::addNote(const QString& repoRoot,
                                  const QString& commitHash,
                                  const QString& message,
                                  bool force,
                                  const QString& ref) {
  const QString fullRef = normalizeNotesRef(ref);
  const QString cleanCommit = commitHash.trimmed();
  if (fullRef.isEmpty()) {
    return failAsync(QStringLiteral("add"), ref, tr("Invalid notes ref: %1").arg(ref),
                     [this](const GitNotesOpResult& res) {
                       emit noteModified(res.requestId, QStringLiteral("add"), res);
                     });
  }
  if (!isValidObjectToken(cleanCommit)) {
    return failAsync(QStringLiteral("add"), fullRef, tr("Invalid commit hash: %1").arg(commitHash),
                     [this](const GitNotesOpResult& res) {
                       emit noteModified(res.requestId, QStringLiteral("add"), res);
                     });
  }
  QStringList args = {QStringLiteral("notes"), QStringLiteral("--ref=%1").arg(fullRef), QStringLiteral("add")};
  if (force) args << QStringLiteral("-f");
  args << QStringLiteral("-F") << QStringLiteral("-") << cleanCommit;
  return launchGit(repoRoot, QStringLiteral("add"), fullRef, args, message.toUtf8(),
                   [this](const GitNotesOpResult& res) {
                     emit noteModified(res.requestId, QStringLiteral("add"), res);
                   });
}

uint64_t GitNotesService::appendNote(const QString& repoRoot,
                                     const QString& commitHash,
                                     const QString& message,
                                     const QString& ref) {
  const QString fullRef = normalizeNotesRef(ref);
  const QString cleanCommit = commitHash.trimmed();
  if (fullRef.isEmpty()) {
    return failAsync(QStringLiteral("append"), ref, tr("Invalid notes ref: %1").arg(ref),
                     [this](const GitNotesOpResult& res) {
                       emit noteModified(res.requestId, QStringLiteral("append"), res);
                     });
  }
  if (!isValidObjectToken(cleanCommit)) {
    return failAsync(QStringLiteral("append"), fullRef, tr("Invalid commit hash: %1").arg(commitHash),
                     [this](const GitNotesOpResult& res) {
                       emit noteModified(res.requestId, QStringLiteral("append"), res);
                     });
  }
  const QStringList args = {QStringLiteral("notes"), QStringLiteral("--ref=%1").arg(fullRef),
                            QStringLiteral("append"), QStringLiteral("-F"), QStringLiteral("-"), cleanCommit};
  return launchGit(repoRoot, QStringLiteral("append"), fullRef, args, message.toUtf8(),
                   [this](const GitNotesOpResult& res) {
                     emit noteModified(res.requestId, QStringLiteral("append"), res);
                   });
}

uint64_t GitNotesService::removeNote(const QString& repoRoot, const QString& commitHash, const QString& ref) {
  const QString fullRef = normalizeNotesRef(ref);
  const QString cleanCommit = commitHash.trimmed();
  if (fullRef.isEmpty()) {
    return failAsync(QStringLiteral("remove"), ref, tr("Invalid notes ref: %1").arg(ref),
                     [this](const GitNotesOpResult& res) {
                       emit noteModified(res.requestId, QStringLiteral("remove"), res);
                     });
  }
  if (!isValidObjectToken(cleanCommit)) {
    return failAsync(QStringLiteral("remove"), fullRef, tr("Invalid commit hash: %1").arg(commitHash),
                     [this](const GitNotesOpResult& res) {
                       emit noteModified(res.requestId, QStringLiteral("remove"), res);
                     });
  }
  const QStringList args = {QStringLiteral("notes"), QStringLiteral("--ref=%1").arg(fullRef),
                            QStringLiteral("remove"), cleanCommit};
  return launchGit(repoRoot, QStringLiteral("remove"), fullRef, args, {},
                   [this](const GitNotesOpResult& res) {
                     emit noteModified(res.requestId, QStringLiteral("remove"), res);
                   });
}

uint64_t GitNotesService::copyNote(const QString& repoRoot,
                                   const QString& fromCommit,
                                   const QString& toCommit,
                                   bool force,
                                   const QString& ref) {
  const QString fullRef = normalizeNotesRef(ref);
  const QString cleanFrom = fromCommit.trimmed();
  const QString cleanTo = toCommit.trimmed();
  if (fullRef.isEmpty()) {
    return failAsync(QStringLiteral("copy"), ref, tr("Invalid notes ref: %1").arg(ref),
                     [this](const GitNotesOpResult& res) {
                       emit noteModified(res.requestId, QStringLiteral("copy"), res);
                     });
  }
  if (!isValidObjectToken(cleanFrom) || !isValidObjectToken(cleanTo)) {
    return failAsync(QStringLiteral("copy"), fullRef, tr("Invalid source or destination commit hash"),
                     [this](const GitNotesOpResult& res) {
                       emit noteModified(res.requestId, QStringLiteral("copy"), res);
                     });
  }
  QStringList args = {QStringLiteral("notes"), QStringLiteral("--ref=%1").arg(fullRef), QStringLiteral("copy")};
  if (force) args << QStringLiteral("-f");
  args << cleanFrom << cleanTo;
  return launchGit(repoRoot, QStringLiteral("copy"), fullRef, args, {},
                   [this](const GitNotesOpResult& res) {
                     emit noteModified(res.requestId, QStringLiteral("copy"), res);
                   });
}

uint64_t GitNotesService::pruneNotes(const QString& repoRoot, const QString& ref) {
  const QString fullRef = normalizeNotesRef(ref);
  if (fullRef.isEmpty()) {
    return failAsync(QStringLiteral("prune"), ref, tr("Invalid notes ref: %1").arg(ref),
                     [this](const GitNotesOpResult& res) {
                       emit noteModified(res.requestId, QStringLiteral("prune"), res);
                     });
  }
  const QStringList args = {QStringLiteral("notes"), QStringLiteral("--ref=%1").arg(fullRef),
                            QStringLiteral("prune")};
  return launchGit(repoRoot, QStringLiteral("prune"), fullRef, args, {},
                   [this](const GitNotesOpResult& res) {
                     emit noteModified(res.requestId, QStringLiteral("prune"), res);
                   });
}

uint64_t GitNotesService::getRef(const QString& repoRoot, const QString& ref) {
  const QString fullRef = normalizeNotesRef(ref);
  if (fullRef.isEmpty()) {
    return failAsync(QStringLiteral("get-ref"), ref, tr("Invalid notes ref: %1").arg(ref),
                     [this](const GitNotesOpResult& res) {
                       emit refResolved(res.requestId, QString(), res);
                     });
  }
  const QStringList args = {QStringLiteral("notes"), QStringLiteral("--ref=%1").arg(fullRef),
                            QStringLiteral("get-ref")};
  return launchGit(repoRoot, QStringLiteral("get-ref"), fullRef, args, {},
                   [this](const GitNotesOpResult& res) {
                     emit refResolved(res.requestId, res.ok ? res.stdoutText.trimmed() : QString(), res);
                   });
}

uint64_t GitNotesService::listRefs(const QString& repoRoot) {
  const QStringList args = {QStringLiteral("for-each-ref"), QStringLiteral("--format=%(refname)"),
                            QStringLiteral("refs/notes")};
  return launchGit(repoRoot, QStringLiteral("list-refs"), QStringLiteral("refs/notes"), args, {},
                   [this](const GitNotesOpResult& res) {
                     QStringList refs;
                     if (res.ok) {
                       for (const QString& raw : res.stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                         const QString r = raw.trimmed();
                         if (!r.isEmpty()) refs << r;
                       }
                     }
                     emit refsListed(res.requestId, refs, res);
                   });
}

uint64_t GitNotesService::fetchNotes(const QString& repoRoot, const QString& remote, const QString& ref) {
  const QString fullRef = normalizeNotesRef(ref);
  const QString cleanRemote = remote.trimmed().isEmpty() ? QStringLiteral("origin") : remote.trimmed();
  if (fullRef.isEmpty()) {
    return failAsync(QStringLiteral("fetch"), ref, tr("Invalid notes ref: %1").arg(ref),
                     [this](const GitNotesOpResult& res) {
                       emit notesSynced(res.requestId, QStringLiteral("fetch"), res);
                     });
  }
  if (!isValidRemoteName(cleanRemote)) {
    return failAsync(QStringLiteral("fetch"), fullRef, tr("Invalid remote name: %1").arg(remote),
                     [this](const GitNotesOpResult& res) {
                       emit notesSynced(res.requestId, QStringLiteral("fetch"), res);
                     });
  }
  const QString refspec = QStringLiteral("%1:%1").arg(fullRef);
  const QStringList args = {QStringLiteral("fetch"), QStringLiteral("--"), cleanRemote, refspec};
  return launchGit(repoRoot, QStringLiteral("fetch"), fullRef, args, {},
                   [this](const GitNotesOpResult& res) {
                     emit notesSynced(res.requestId, QStringLiteral("fetch"), res);
                   });
}

uint64_t GitNotesService::pushNotes(const QString& repoRoot, const QString& remote, const QString& ref) {
  const QString fullRef = normalizeNotesRef(ref);
  const QString cleanRemote = remote.trimmed().isEmpty() ? QStringLiteral("origin") : remote.trimmed();
  if (fullRef.isEmpty()) {
    return failAsync(QStringLiteral("push"), ref, tr("Invalid notes ref: %1").arg(ref),
                     [this](const GitNotesOpResult& res) {
                       emit notesSynced(res.requestId, QStringLiteral("push"), res);
                     });
  }
  if (!isValidRemoteName(cleanRemote)) {
    return failAsync(QStringLiteral("push"), fullRef, tr("Invalid remote name: %1").arg(remote),
                     [this](const GitNotesOpResult& res) {
                       emit notesSynced(res.requestId, QStringLiteral("push"), res);
                     });
  }
  const QStringList args = {QStringLiteral("push"), QStringLiteral("--"), cleanRemote, fullRef};
  return launchGit(repoRoot, QStringLiteral("push"), fullRef, args, {},
                   [this](const GitNotesOpResult& res) {
                     emit notesSynced(res.requestId, QStringLiteral("push"), res);
                   });
}

}  // namespace gridlock::core::git
