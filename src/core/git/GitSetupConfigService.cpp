/**
 * @file GitSetupConfigService.cpp
 * @brief Async QProcess implementation for Git init, clone, config, aliases, credentials, help, and diagnostics.
 */

#include "GitSetupConfigService.hpp"
#include "GitCommandSafety.hpp"
#include "GitProcessTeardown.hpp"
#include "../managers/ConfigManager.hpp"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>

#include <memory>

namespace gridlock::core::git {

namespace {

QString scopeFlag(GitConfigScope scope) {
  switch (scope) {
    case GitConfigScope::Local:
      return QStringLiteral("--local");
    case GitConfigScope::Global:
      return QStringLiteral("--global");
    case GitConfigScope::System:
      return QStringLiteral("--system");
    case GitConfigScope::All:
      return QString();
  }
  return QString();
}

bool containsUnsafeControlChars(const QString& s) {
  for (const QChar c : s) {
    if (c.unicode() < 0x20 || c.unicode() == 0x7f) return true;
  }
  return false;
}

QSet<QString> listBugReportFiles(const QString& outDir) {
  QSet<QString> out;
  const QDir dir(outDir);
  if (!dir.exists()) return out;
  const QStringList matches = dir.entryList(
      {QStringLiteral("git-bugreport-*"), QStringLiteral("git-diagnostics-*")},
      QDir::Files | QDir::Readable);
  for (const QString& name : matches) {
    out.insert(dir.absoluteFilePath(name));
  }
  return out;
}

}  // namespace

GitSetupConfigService::GitSetupConfigService(QObject* parent) : QObject(parent) {}

GitSetupConfigService::~GitSetupConfigService() {
  ++m_generation;
  m_activeProcesses.clear();
  stopAndReapChildGitProcesses(this);
}

void GitSetupConfigService::cancelAll() {
  ++m_generation;
  const auto active = m_activeProcesses.values();
  m_activeProcesses.clear();
  for (const QPointer<QProcess>& proc : active) {
    cancelGitProcessAsync(proc.data());
  }
}

void GitSetupConfigService::cancelRequest(uint64_t requestId) {
  const auto it = m_activeProcesses.find(requestId);
  if (it == m_activeProcesses.end()) return;
  QPointer<QProcess> proc = it.value();
  m_activeProcesses.erase(it);
  cancelGitProcessAsync(proc.data());
}

bool GitSetupConfigService::isSafeConfigKey(const QString& key) {
  const QString clean = key.trimmed();
  if (clean.isEmpty() || clean.startsWith(QLatin1Char('-')) || containsUnsafeControlChars(clean)) {
    return false;
  }
  const qsizetype dot = clean.indexOf(QLatin1Char('.'));
  if (dot <= 0 || dot + 1 >= clean.size()) return false;
  static const QRegularExpression kRe(QStringLiteral(R"(^[A-Za-z][A-Za-z0-9-]*(?:\.[^/\r\n\t]+)?\.[A-Za-z][A-Za-z0-9-]*$)"));
  return kRe.match(clean).hasMatch();
}

bool GitSetupConfigService::isSafeAliasName(const QString& name) {
  const QString clean = name.trimmed();
  if (clean.isEmpty() || clean.startsWith(QLatin1Char('-')) || containsUnsafeControlChars(clean)) {
    return false;
  }
  static const QRegularExpression kRe(QStringLiteral(R"(^[A-Za-z][A-Za-z0-9-]*$)"));
  return kRe.match(clean).hasMatch();
}

bool GitSetupConfigService::isSafeBranchName(const QString& branch) {
  const QString clean = branch.trimmed();
  if (clean.isEmpty() || clean.startsWith(QLatin1Char('-')) || clean.contains(QStringLiteral("..")) ||
      clean.contains(QLatin1Char(' ')) || containsUnsafeControlChars(clean)) {
    return false;
  }
  static const QRegularExpression kRe(QStringLiteral(R"(^[A-Za-z0-9._/@+-]+$)"));
  return kRe.match(clean).hasMatch();
}

bool GitSetupConfigService::isSafeHelpTopic(const QString& topic) {
  const QString clean = topic.trimmed();
  if (clean.isEmpty() || clean.startsWith(QLatin1Char('-')) || containsUnsafeControlChars(clean)) {
    return false;
  }
  static const QRegularExpression kRe(QStringLiteral(R"(^[A-Za-z0-9._-]+$)"));
  return kRe.match(clean).hasMatch();
}

QVector<GitConfigEntry> GitSetupConfigService::parseNullDelimitedConfigOutput(const QByteArray& rawStdout) {
  QVector<GitConfigEntry> out;
  if (rawStdout.isEmpty()) return out;
  // With `--show-origin -z`, git emits alternating NUL-terminated tokens:
  // `<origin>\0<key>\n<value>\0` (or `<origin>\0<key>\0` when key has no value).
  const QList<QByteArray> tokens = rawStdout.split('\0');
  for (qsizetype i = 0; i + 1 < tokens.size(); i += 2) {
    const QString origin = QString::fromUtf8(tokens[i]).trimmed();
    const QByteArray kv = tokens[i + 1];
    if (origin.isEmpty() && kv.isEmpty()) continue;
    GitConfigEntry entry;
    entry.origin = origin;
    const qsizetype nl = kv.indexOf('\n');
    if (nl < 0) {
      entry.key = QString::fromUtf8(kv).trimmed();
    } else {
      entry.key = QString::fromUtf8(kv.left(nl)).trimmed();
      entry.value = QString::fromUtf8(kv.mid(nl + 1));
    }
    if (!entry.key.isEmpty()) out.push_back(std::move(entry));
  }
  return out;
}

QVector<GitAliasEntry> GitSetupConfigService::extractAliases(const QVector<GitConfigEntry>& entries) {
  QVector<GitAliasEntry> out;
  static const QString kPrefix = QStringLiteral("alias.");
  for (const auto& e : entries) {
    if (!e.key.startsWith(kPrefix, Qt::CaseInsensitive)) continue;
    const QString name = e.key.mid(kPrefix.size()).trimmed();
    if (name.isEmpty()) continue;
    out.push_back(GitAliasEntry{name, e.value, e.origin});
  }
  return out;
}

QVector<GitCredentialHelperEntry> GitSetupConfigService::extractCredentialHelpers(
    const QVector<GitConfigEntry>& entries) {
  QVector<GitCredentialHelperEntry> out;
  for (const auto& e : entries) {
    if (!e.key.startsWith(QStringLiteral("credential."), Qt::CaseInsensitive)) continue;
    out.push_back(GitCredentialHelperEntry{e.origin, e.key, e.value});
  }
  return out;
}

uint64_t GitSetupConfigService::failAsync(const QString& op,
                                          const QString& errorMessage,
                                          CompletionHandler handler) {
  const uint64_t reqId = ++m_nextRequestId;
  const uint64_t gen = m_generation;
  QTimer::singleShot(0, this, [this, reqId, gen, op, errorMessage, handler = std::move(handler)]() mutable {
    if (gen != m_generation) return;
    GitSetupOpResult res;
    res.requestId = reqId;
    res.ok = false;
    res.exitCode = -1;
    res.op = op;
    res.errorMessage = errorMessage;
    const QByteArray emptyRaw;
    if (handler) handler(res, emptyRaw);
    emit operationFinished(reqId, op, res);
  });
  return reqId;
}

uint64_t GitSetupConfigService::launchGit(const QString& workDir,
                                          const QString& op,
                                          const QStringList& args,
                                          CompletionHandler handler,
                                          bool streamStderrProgress,
                                          const QMap<QString, QString>& extraEnv) {
  const QString cleanDir = workDir.trimmed();
  if (!cleanDir.isEmpty() && !QFileInfo(cleanDir).isDir()) {
    return failAsync(op, tr("Working directory does not exist: %1").arg(cleanDir), std::move(handler));
  }
  const uint64_t reqId = ++m_nextRequestId;
  const uint64_t gen = m_generation;

  auto* proc = new QProcess(this);
  if (!cleanDir.isEmpty()) proc->setWorkingDirectory(cleanDir);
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
    QByteArray stderrAccum;
    CompletionHandler handler;
  };
  auto state = std::make_shared<State>();
  state->handler = std::move(handler);
  m_activeProcesses.insert(reqId, proc);

  if (streamStderrProgress) {
    connect(proc, &QProcess::readyReadStandardError, this, [this, proc, state, reqId, gen]() {
      if (state->completed || gen != m_generation) return;
      const QByteArray chunk = proc->readAllStandardError();
      state->stderrAccum.append(chunk);
      QString text = QString::fromUtf8(chunk);
      text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
      for (const QString& line : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const QString trimmed = line.trimmed();
        if (!trimmed.isEmpty()) emit cloneProgress(reqId, trimmed);
      }
    });
  }

  auto finalize = [this, proc, timer, state, reqId, gen, op](bool ok, int exitCode, const QString& errOverride) {
    if (state->completed) return;
    state->completed = true;
    timer->stop();
    const bool stillTracked = (m_activeProcesses.remove(reqId) > 0);
    const QByteArray rawOut = proc ? proc->readAllStandardOutput() : QByteArray();
    QByteArray rawErr = state->stderrAccum;
    if (proc) rawErr.append(proc->readAllStandardError());
    if (proc) terminateGitProcessSafely(proc);
    if (!stillTracked || gen != m_generation) return;

    GitSetupOpResult res;
    res.requestId = reqId;
    res.ok = ok;
    res.exitCode = exitCode;
    res.op = op;
    res.stdoutText = QString::fromUtf8(rawOut);
    res.stderrText = QString::fromUtf8(rawErr).trimmed();
    if (!ok) {
      res.errorMessage = !errOverride.isEmpty()
                             ? errOverride
                             : (!res.stderrText.isEmpty()
                                    ? res.stderrText
                                    : tr("git %1 failed with exit code %2").arg(op).arg(exitCode));
    }
    if (state->handler) state->handler(res, rawOut);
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

  const bool trustedWrite = !cleanDir.isEmpty() &&
                            ConfigManager::instance().isWorkspaceTrusted(cleanDir) &&
                            isGitTrustedWriteSubcommand(args);
  timer->start();
  proc->start(m_gitExecutable, buildHardenedGitArgs(args, trustedWrite));
  return reqId;
}

uint64_t GitSetupConfigService::initRepo(const QString& path,
                                         bool bare,
                                         const QString& initialBranch) {
  const QString cleanPath = path.trimmed();
  if (cleanPath.isEmpty() || containsUnsafeControlChars(cleanPath)) {
    return failAsync(QStringLiteral("init"), tr("Target path for git init cannot be empty."));
  }
  const QString cleanBranch = initialBranch.trimmed();
  if (!cleanBranch.isEmpty() && !isSafeBranchName(cleanBranch)) {
    return failAsync(QStringLiteral("init"), tr("Invalid initial branch name: %1").arg(cleanBranch));
  }
  QStringList args = {QStringLiteral("init")};
  if (bare) args << QStringLiteral("--bare");
  if (!cleanBranch.isEmpty()) args << QStringLiteral("-b") << cleanBranch;
  args << QStringLiteral("--") << cleanPath;
  return launchGit(QString(), QStringLiteral("init"), args,
                   [cleanPath](GitSetupOpResult& res, const QByteArray&) {
                     if (res.ok) res.artifactPath = QDir(cleanPath).absolutePath();
                   });
}

uint64_t GitSetupConfigService::cloneRepo(const QString& url,
                                          const QString& destPath,
                                          const QString& branch,
                                          int depth,
                                          bool recursive) {
  const QString cleanUrl = url.trimmed();
  const QString cleanDest = destPath.trimmed();
  if (cleanUrl.isEmpty() || cleanUrl.startsWith(QLatin1Char('-')) || containsUnsafeControlChars(cleanUrl)) {
    return failAsync(QStringLiteral("clone"), tr("Invalid repository URL for git clone."));
  }
  if (cleanDest.isEmpty() || containsUnsafeControlChars(cleanDest)) {
    return failAsync(QStringLiteral("clone"), tr("Destination path for git clone cannot be empty."));
  }
  const QString cleanBranch = branch.trimmed();
  if (!cleanBranch.isEmpty() && !isSafeBranchName(cleanBranch)) {
    return failAsync(QStringLiteral("clone"), tr("Invalid branch name: %1").arg(cleanBranch));
  }
  QStringList args = {QStringLiteral("clone"), QStringLiteral("--progress")};
  if (!cleanBranch.isEmpty()) args << QStringLiteral("--branch") << cleanBranch;
  if (depth > 0) args << QStringLiteral("--depth") << QString::number(depth);
  if (recursive) args << QStringLiteral("--recurse-submodules");
  args << QStringLiteral("--") << cleanUrl << cleanDest;
  return launchGit(QString(), QStringLiteral("clone"), args,
                   [cleanDest](GitSetupOpResult& res, const QByteArray&) {
                     if (res.ok) res.artifactPath = QDir(cleanDest).absolutePath();
                   },
                   /*streamStderrProgress=*/true);
}

uint64_t GitSetupConfigService::listConfig(const QString& repoRoot, GitConfigScope scope) {
  QStringList args = {QStringLiteral("config"), QStringLiteral("--show-origin"), QStringLiteral("-z")};
  if (const QString flag = scopeFlag(scope); !flag.isEmpty()) args << flag;
  args << QStringLiteral("--list");
  const QString workDir = (scope == GitConfigScope::Local || !repoRoot.trimmed().isEmpty())
                              ? repoRoot.trimmed()
                              : QString();
  return launchGit(workDir, QStringLiteral("config-list"), args,
                   [this](GitSetupOpResult& res, const QByteArray& rawOut) {
                     const auto entries = res.ok ? parseNullDelimitedConfigOutput(rawOut)
                                                 : QVector<GitConfigEntry>{};
                     emit configListed(res.requestId, entries, res);
                   });
}

uint64_t GitSetupConfigService::getConfig(const QString& repoRoot,
                                          const QString& key,
                                          GitConfigScope scope) {
  const QString cleanKey = key.trimmed();
  if (!isSafeConfigKey(cleanKey)) {
    return failAsync(QStringLiteral("config-get"), tr("Invalid Git config key: %1").arg(cleanKey),
                     [this, cleanKey](GitSetupOpResult& res, const QByteArray&) {
                       emit configValueReady(res.requestId, cleanKey, QString(), res);
                     });
  }
  QStringList args = {QStringLiteral("config")};
  if (const QString flag = scopeFlag(scope); !flag.isEmpty()) args << flag;
  args << QStringLiteral("--get") << QStringLiteral("--") << cleanKey;
  return launchGit(repoRoot.trimmed(), QStringLiteral("config-get"), args,
                   [this, cleanKey](GitSetupOpResult& res, const QByteArray&) {
                     emit configValueReady(res.requestId, cleanKey,
                                           res.ok ? res.stdoutText.trimmed() : QString(), res);
                   });
}

uint64_t GitSetupConfigService::setConfig(const QString& repoRoot,
                                          const QString& key,
                                          const QString& value,
                                          GitConfigScope scope) {
  const QString cleanKey = key.trimmed();
  if (!isSafeConfigKey(cleanKey)) {
    return failAsync(QStringLiteral("config-set"), tr("Invalid Git config key: %1").arg(cleanKey));
  }
  QStringList args = {QStringLiteral("config")};
  if (const QString flag = scopeFlag(scope); !flag.isEmpty()) args << flag;
  args << QStringLiteral("--") << cleanKey << value;
  return launchGit(repoRoot.trimmed(), QStringLiteral("config-set"), args);
}

uint64_t GitSetupConfigService::unsetConfig(const QString& repoRoot,
                                            const QString& key,
                                            GitConfigScope scope) {
  const QString cleanKey = key.trimmed();
  if (!isSafeConfigKey(cleanKey)) {
    return failAsync(QStringLiteral("config-unset"), tr("Invalid Git config key: %1").arg(cleanKey));
  }
  QStringList args = {QStringLiteral("config")};
  if (const QString flag = scopeFlag(scope); !flag.isEmpty()) args << flag;
  args << QStringLiteral("--unset-all") << QStringLiteral("--") << cleanKey;
  return launchGit(repoRoot.trimmed(), QStringLiteral("config-unset"), args);
}

uint64_t GitSetupConfigService::listAliases(const QString& repoRoot) {
  const QStringList args = {QStringLiteral("config"), QStringLiteral("--show-origin"),
                            QStringLiteral("-z"), QStringLiteral("--get-regexp"),
                            QStringLiteral("^alias\\.")};
  return launchGit(repoRoot.trimmed(), QStringLiteral("alias-list"), args,
                   [this](GitSetupOpResult& res, const QByteArray& rawOut) {
                     // git config --get-regexp exits 1 when no aliases exist; treat empty match as ok.
                     if (!res.ok && res.exitCode == 1 && res.stderrText.isEmpty()) {
                       res.ok = true;
                       res.errorMessage.clear();
                     }
                     const auto entries = res.ok ? parseNullDelimitedConfigOutput(rawOut)
                                                 : QVector<GitConfigEntry>{};
                     emit aliasesListed(res.requestId, extractAliases(entries), res);
                   });
}

uint64_t GitSetupConfigService::setAlias(const QString& repoRoot,
                                         const QString& name,
                                         const QString& cmd,
                                         GitConfigScope scope) {
  const QString cleanName = name.trimmed();
  if (!isSafeAliasName(cleanName)) {
    return failAsync(QStringLiteral("alias-set"), tr("Invalid Git alias name: %1").arg(cleanName));
  }
  if (cmd.trimmed().isEmpty()) {
    return failAsync(QStringLiteral("alias-set"), tr("Alias command cannot be empty."));
  }
  QStringList args = {QStringLiteral("config")};
  if (const QString flag = scopeFlag(scope); !flag.isEmpty()) args << flag;
  args << QStringLiteral("--") << (QStringLiteral("alias.") + cleanName) << cmd.trimmed();
  return launchGit(repoRoot.trimmed(), QStringLiteral("alias-set"), args);
}

uint64_t GitSetupConfigService::unsetAlias(const QString& repoRoot,
                                           const QString& name,
                                           GitConfigScope scope) {
  const QString cleanName = name.trimmed();
  if (!isSafeAliasName(cleanName)) {
    return failAsync(QStringLiteral("alias-unset"), tr("Invalid Git alias name: %1").arg(cleanName));
  }
  QStringList args = {QStringLiteral("config")};
  if (const QString flag = scopeFlag(scope); !flag.isEmpty()) args << flag;
  args << QStringLiteral("--unset-all") << QStringLiteral("--") << (QStringLiteral("alias.") + cleanName);
  return launchGit(repoRoot.trimmed(), QStringLiteral("alias-unset"), args);
}

uint64_t GitSetupConfigService::listCredentialHelpers(const QString& repoRoot) {
  const QStringList args = {QStringLiteral("config"), QStringLiteral("--show-origin"),
                            QStringLiteral("-z"), QStringLiteral("--get-regexp"),
                            QStringLiteral("^credential")};
  return launchGit(repoRoot.trimmed(), QStringLiteral("credential-list"), args,
                   [this](GitSetupOpResult& res, const QByteArray& rawOut) {
                     if (!res.ok && res.exitCode == 1 && res.stderrText.isEmpty()) {
                       res.ok = true;
                       res.errorMessage.clear();
                     }
                     const auto entries = res.ok ? parseNullDelimitedConfigOutput(rawOut)
                                                 : QVector<GitConfigEntry>{};
                     emit credentialHelpersListed(res.requestId, extractCredentialHelpers(entries), res);
                   });
}

uint64_t GitSetupConfigService::generateBugReport(const QString& repoRoot,
                                                  const QString& outDir,
                                                  bool includeDiagnose) {
  const QString cleanOut = outDir.trimmed();
  if (cleanOut.isEmpty() || !QFileInfo(cleanOut).isDir()) {
    return failAsync(QStringLiteral("bugreport"), tr("Output directory does not exist: %1").arg(cleanOut));
  }
  const QSet<QString> beforeFiles = listBugReportFiles(cleanOut);
  QStringList args = {QStringLiteral("bugreport"), QStringLiteral("--output-directory"), cleanOut};
  if (includeDiagnose) {
    args << QStringLiteral("--diagnose=stats");
  } else {
    args << QStringLiteral("--no-diagnose");
  }
  const QString workDir = (!repoRoot.trimmed().isEmpty() && QFileInfo(repoRoot.trimmed()).isDir())
                              ? repoRoot.trimmed()
                              : cleanOut;
  const QMap<QString, QString> nonInteractiveEnv = {
      {QStringLiteral("GIT_EDITOR"), QStringLiteral("true")},
      {QStringLiteral("EDITOR"), QStringLiteral("true")},
      {QStringLiteral("VISUAL"), QStringLiteral("true")},
  };
  return launchGit(workDir, QStringLiteral("bugreport"), args,
                   [cleanOut, beforeFiles](GitSetupOpResult& res, const QByteArray&) {
                     if (!res.ok) return;
                     const QSet<QString> afterFiles = listBugReportFiles(cleanOut);
                     for (const QString& f : afterFiles) {
                       if (!beforeFiles.contains(f) &&
                           QFileInfo(f).fileName().startsWith(QStringLiteral("git-bugreport-"))) {
                         res.artifactPath = f;
                         break;
                       }
                     }
                     if (res.artifactPath.isEmpty()) {
                       for (const QString& f : afterFiles) {
                         if (!beforeFiles.contains(f)) {
                           res.artifactPath = f;
                           break;
                         }
                       }
                     }
                   },
                   /*streamStderrProgress=*/false, nonInteractiveEnv);
}

uint64_t GitSetupConfigService::showHelp(const QString& topic) {
  const QString cleanTopic = topic.trimmed();
  if (!isSafeHelpTopic(cleanTopic)) {
    return failAsync(QStringLiteral("help"), tr("Invalid Git help topic: %1").arg(cleanTopic),
                     [this, cleanTopic](GitSetupOpResult& res, const QByteArray&) {
                       emit helpTextReady(res.requestId, cleanTopic, QString(), res);
                     });
  }
  const QMap<QString, QString> helpEnv = {
      {QStringLiteral("MANPAGER"), QStringLiteral("cat")},
      {QStringLiteral("PAGER"), QStringLiteral("cat")},
      {QStringLiteral("GIT_PAGER"), QStringLiteral("cat")},
      {QStringLiteral("COLUMNS"), QStringLiteral("100")},
  };
  return launchGit(QString(), QStringLiteral("help"),
                   {QStringLiteral("help"), QStringLiteral("-m"), cleanTopic},
                   [this, cleanTopic](GitSetupOpResult& res, const QByteArray&) {
                     QString text = res.stdoutText;
                     if (text.trimmed().isEmpty()) text = res.stderrText;
                     if (!res.ok) {
                       // Fallback to `git <topic> -h` when manpages are unavailable on minimal systems.
                       launchGit(QString(), QStringLiteral("help-fallback"),
                                 {cleanTopic, QStringLiteral("-h")},
                                 [this, cleanTopic](GitSetupOpResult& fbRes, const QByteArray&) {
                                   // `git <cmd> -h` commonly exits 129 while printing full usage to stderr/stdout.
                                   const QString usage = !fbRes.stdoutText.trimmed().isEmpty()
                                                             ? fbRes.stdoutText
                                                             : fbRes.stderrText;
                                   if (!usage.trimmed().isEmpty()) {
                                     fbRes.ok = true;
                                     fbRes.errorMessage.clear();
                                   }
                                   emit helpTextReady(fbRes.requestId, cleanTopic, usage, fbRes);
                                 });
                       return;
                     }
                     emit helpTextReady(res.requestId, cleanTopic, text, res);
                   },
                   /*streamStderrProgress=*/false, helpEnv);
}

}  // namespace gridlock::core::git
