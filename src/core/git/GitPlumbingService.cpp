/**
 * @file GitPlumbingService.cpp
 * @brief Implementation of async GitPlumbingService with dynamic command discovery and safe runner.
 */

#include "GitPlumbingService.hpp"

#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>

#include <algorithm>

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

GitPlumbingService::GitPlumbingService(QObject* parent) : QObject(parent) {}

GitPlumbingService::~GitPlumbingService() { cancelAll(); }

void GitPlumbingService::cancelAll() {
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

void GitPlumbingService::cancelRequest(uint64_t requestId) {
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

bool GitPlumbingService::isSafeRefOrObject(const QString& rev) {
  const QString clean = rev.trimmed();
  if (clean.isEmpty() || clean.startsWith(QLatin1Char('-')) || clean.contains(QLatin1Char(' ')) ||
      hasControlChars(clean)) {
    return false;
  }
  static const QRegularExpression kRe(QStringLiteral(R"(^[A-Za-z0-9._/@^~{}:+-]+$)"));
  return kRe.match(clean).hasMatch();
}

bool GitPlumbingService::isSafeCommandName(const QString& cmd) {
  const QString clean = cmd.trimmed();
  if (clean.isEmpty() || clean.startsWith(QLatin1Char('-')) || hasControlChars(clean)) return false;
  static const QRegularExpression kRe(QStringLiteral(R"(^[a-z0-9][a-z0-9._-]*$)"));
  return kRe.match(clean).hasMatch();
}

QStringList GitPlumbingService::tokenizeArguments(const QString& commandLine, QString* errorOut) {
  if (errorOut) errorOut->clear();
  QStringList tokens;
  QString current;
  bool inToken = false;
  bool inSingle = false;
  bool inDouble = false;
  bool escaped = false;

  for (int i = 0; i < commandLine.size(); ++i) {
    const QChar ch = commandLine.at(i);
    if (escaped) {
      current.append(ch);
      escaped = false;
      inToken = true;
      continue;
    }
    if (inSingle) {
      if (ch == QLatin1Char('\'')) {
        inSingle = false;
      } else {
        current.append(ch);
      }
      continue;
    }
    if (inDouble) {
      if (ch == QLatin1Char('\\') && i + 1 < commandLine.size()) {
        const QChar next = commandLine.at(i + 1);
        if (next == QLatin1Char('"') || next == QLatin1Char('\\')) {
          escaped = true;
          continue;
        }
      }
      if (ch == QLatin1Char('"')) {
        inDouble = false;
      } else {
        current.append(ch);
      }
      continue;
    }

    if (ch.isSpace()) {
      if (inToken) {
        tokens.append(current);
        current.clear();
        inToken = false;
      }
      continue;
    }
    if (ch == QLatin1Char('\\')) {
      escaped = true;
      inToken = true;
      continue;
    }
    if (ch == QLatin1Char('\'')) {
      inSingle = true;
      inToken = true;
      continue;
    }
    if (ch == QLatin1Char('"')) {
      inDouble = true;
      inToken = true;
      continue;
    }
    current.append(ch);
    inToken = true;
  }

  if (escaped || inSingle || inDouble) {
    if (errorOut) *errorOut = QObject::tr("Unterminated quote or escape in Git arguments.");
    return {};
  }
  if (inToken) tokens.append(current);
  return tokens;
}

QString GitPlumbingService::commandDescription(const QString& commandName) {
  static const QHash<QString, QString> kDescriptions = {
      {QStringLiteral("cat-file"), QStringLiteral("Inspect object type, size, or pretty-printed contents")},
      {QStringLiteral("check-attr"), QStringLiteral("Display gitattributes information for paths")},
      {QStringLiteral("check-ignore"), QStringLiteral("Debug .gitignore / exclude rules for paths")},
      {QStringLiteral("commit-graph"), QStringLiteral("Write and verify serialized commit-graph files")},
      {QStringLiteral("count-objects"), QStringLiteral("Count unpacked objects and display disk usage")},
      {QStringLiteral("diff-files"), QStringLiteral("Compare files in working tree and index")},
      {QStringLiteral("diff-index"), QStringLiteral("Compare a tree to the working tree or index")},
      {QStringLiteral("diff-tree"), QStringLiteral("Compare content and mode of blobs between two trees")},
      {QStringLiteral("for-each-ref"), QStringLiteral("Iterate over all refs and format metadata")},
      {QStringLiteral("fsck"), QStringLiteral("Verify connectivity and validity of database objects")},
      {QStringLiteral("hash-object"), QStringLiteral("Compute object ID and optionally create a blob")},
      {QStringLiteral("ls-files"), QStringLiteral("Show information about files in index and working tree")},
      {QStringLiteral("ls-remote"), QStringLiteral("List references in a remote repository")},
      {QStringLiteral("ls-tree"), QStringLiteral("List contents of a tree object")},
      {QStringLiteral("merge-base"), QStringLiteral("Find best common ancestors between commits")},
      {QStringLiteral("name-rev"), QStringLiteral("Find symbolic names for given revisions")},
      {QStringLiteral("pack-objects"), QStringLiteral("Create a packed archive of objects")},
      {QStringLiteral("rev-list"), QStringLiteral("List commit objects in reverse chronological order")},
      {QStringLiteral("rev-parse"), QStringLiteral("Pick out and massage parameters and revision hashes")},
      {QStringLiteral("show-ref"), QStringLiteral("List references in a local repository")},
      {QStringLiteral("symbolic-ref"), QStringLiteral("Read, modify, and delete symbolic refs")},
      {QStringLiteral("update-index"), QStringLiteral("Register file contents in working tree to the index")},
      {QStringLiteral("update-ref"), QStringLiteral("Update the object name stored in a ref safely")},
      {QStringLiteral("verify-commit"), QStringLiteral("Check the GPG signature of commits")},
      {QStringLiteral("verify-pack"), QStringLiteral("Validate packed Git archive files")},
      {QStringLiteral("verify-tag"), QStringLiteral("Check the GPG signature of tags")},
      {QStringLiteral("write-tree"), QStringLiteral("Create a tree object from the current index")},
  };
  return kDescriptions.value(commandName, QStringLiteral("Installed Git command"));
}

QVector<GitCommandCatalogEntry> GitPlumbingService::parseCommandList(const QString& stdoutText) {
  QSet<QString> seen;
  QStringList names;
  for (const QString& raw : stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    const QString cmd = raw.trimmed();
    if (cmd.isEmpty() || seen.contains(cmd)) continue;
    seen.insert(cmd);
    names.append(cmd);
  }
  std::sort(names.begin(), names.end());
  QVector<GitCommandCatalogEntry> out;
  out.reserve(names.size());
  for (const QString& cmd : names) {
    out.push_back(GitCommandCatalogEntry{cmd, commandDescription(cmd)});
  }
  return out;
}

uint64_t GitPlumbingService::failAsync(const QString& op,
                                       const QString& errorMessage,
                                       CompletionHandler handler) {
  const uint64_t reqId = ++m_nextRequestId;
  const uint64_t gen = m_generation;
  QTimer::singleShot(0, this, [this, reqId, gen, op, errorMessage, cb = std::move(handler)]() {
    if (gen != m_generation) return;
    GitPlumbingResult res;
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

uint64_t GitPlumbingService::launchGit(const QString& repoRoot,
                                       const QString& op,
                                       const QStringList& args,
                                       CompletionHandler handler) {
  const QString cleanRoot = repoRoot.trimmed();
  if (!cleanRoot.isEmpty() && !QFileInfo(cleanRoot).isDir()) {
    return failAsync(op, tr("Repository directory does not exist: %1").arg(cleanRoot),
                     std::move(handler));
  }

  const uint64_t reqId = ++m_nextRequestId;
  const uint64_t gen = m_generation;
  auto* proc = new QProcess(this);
  if (!cleanRoot.isEmpty()) proc->setWorkingDirectory(cleanRoot);

  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
  env.insert(QStringLiteral("GIT_PAGER"), QStringLiteral("cat"));
  env.insert(QStringLiteral("PAGER"), QStringLiteral("cat"));
  env.insert(QStringLiteral("MANPAGER"), QStringLiteral("cat"));
  env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
  proc->setProcessEnvironment(env);

  m_activeProcesses.insert(reqId, proc);

  auto* timer = new QTimer(proc);
  timer->setSingleShot(true);
  connect(timer, &QTimer::timeout, this, [this, reqId, gen, proc, op, args, handler]() {
    if (!m_activeProcesses.contains(reqId)) return;
    m_activeProcesses.remove(reqId);
    proc->disconnect(this);
    if (proc->state() != QProcess::NotRunning) proc->kill();
    proc->deleteLater();
    if (gen != m_generation) return;
    GitPlumbingResult res;
    res.requestId = reqId;
    res.ok = false;
    res.exitCode = -1;
    res.op = op;
    res.args = args;
    res.errorMessage = tr("Git %1 timed out after %2 ms.").arg(op).arg(m_timeoutMs);
    if (handler) handler(res);
    emit operationFinished(reqId, op, res);
  });

  connect(proc, &QProcess::errorOccurred, this,
          [this, reqId, gen, proc, op, args, timer, handler](QProcess::ProcessError err) {
            if (!m_activeProcesses.contains(reqId)) return;
            if (err == QProcess::FailedToStart) {
              timer->stop();
              m_activeProcesses.remove(reqId);
              const QString msg = proc->errorString();
              proc->disconnect(this);
              proc->deleteLater();
              if (gen != m_generation) return;
              GitPlumbingResult res;
              res.requestId = reqId;
              res.ok = false;
              res.exitCode = -1;
              res.op = op;
              res.args = args;
              res.errorMessage = tr("Failed to start git: %1").arg(msg);
              if (handler) handler(res);
              emit operationFinished(reqId, op, res);
            }
          });

  connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          [this, reqId, gen, proc, op, args, timer, handler](int exitCode, QProcess::ExitStatus status) {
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

            GitPlumbingResult res;
            res.requestId = reqId;
            res.exitCode = exitCode;
            res.op = op;
            res.args = args;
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

uint64_t GitPlumbingService::discoverCommands(const QString& repoRoot, bool forceRefresh) {
  if (!forceRefresh && !m_cachedCommands.isEmpty()) {
    const uint64_t reqId = ++m_nextRequestId;
    const uint64_t gen = m_generation;
    const auto cached = m_cachedCommands;
    QTimer::singleShot(0, this, [this, reqId, gen, cached]() {
      if (gen != m_generation) return;
      GitPlumbingResult res;
      res.requestId = reqId;
      res.ok = true;
      res.exitCode = 0;
      res.op = QStringLiteral("list-cmds");
      emit commandsDiscovered(reqId, cached, res);
      emit operationFinished(reqId, res.op, res);
    });
    return reqId;
  }

  return launchGit(repoRoot, QStringLiteral("list-cmds"),
                   {QStringLiteral("--list-cmds=builtins,main,others")},
                   [this](GitPlumbingResult& res) {
                     const auto cmds = res.ok ? parseCommandList(res.stdoutText)
                                              : QVector<GitCommandCatalogEntry>{};
                     if (res.ok && !cmds.isEmpty()) m_cachedCommands = cmds;
                     emit commandsDiscovered(res.requestId, cmds, res);
                   });
}

uint64_t GitPlumbingService::catFile(const QString& repoRoot, const QString& rev, bool prettyPrint) {
  return catFile(repoRoot, rev, prettyPrint ? GitCatFileMode::PrettyPrint : GitCatFileMode::Type);
}

uint64_t GitPlumbingService::catFile(const QString& repoRoot,
                                     const QString& rev,
                                     GitCatFileMode mode) {
  if (!isSafeRefOrObject(rev)) {
    return failAsync(QStringLiteral("cat-file"), tr("Invalid object or revision: %1").arg(rev));
  }
  QString flag = QStringLiteral("-p");
  if (mode == GitCatFileMode::Type) flag = QStringLiteral("-t");
  else if (mode == GitCatFileMode::Size) flag = QStringLiteral("-s");
  return launchGit(repoRoot, QStringLiteral("cat-file"),
                   {QStringLiteral("cat-file"), flag, rev.trimmed()});
}

uint64_t GitPlumbingService::checkIgnore(const QString& repoRoot, const QStringList& paths) {
  QStringList clean;
  for (const QString& p : paths) {
    const QString t = p.trimmed();
    if (!t.isEmpty() && !hasControlChars(t)) clean.append(t);
  }
  if (clean.isEmpty()) {
    return failAsync(QStringLiteral("check-ignore"), tr("Provide at least one path for check-ignore."));
  }
  QStringList args = {QStringLiteral("check-ignore"), QStringLiteral("-v"), QStringLiteral("--")};
  args.append(clean);
  return launchGit(repoRoot, QStringLiteral("check-ignore"), args, [](GitPlumbingResult& res) {
    // Exit code 1 with empty stderr means none of the paths are ignored (not a tool error).
    if (!res.ok && res.exitCode == 1 && res.stderrText.isEmpty()) {
      res.ok = true;
      res.errorMessage.clear();
    }
  });
}

uint64_t GitPlumbingService::checkAttr(const QString& repoRoot,
                                       const QString& attr,
                                       const QStringList& paths) {
  const QString cleanAttr = attr.trimmed();
  if (cleanAttr.isEmpty() || hasControlChars(cleanAttr) || cleanAttr.contains(QLatin1Char(' '))) {
    return failAsync(QStringLiteral("check-attr"), tr("Invalid attribute name."));
  }
  QStringList cleanPaths;
  for (const QString& p : paths) {
    const QString t = p.trimmed();
    if (!t.isEmpty() && !hasControlChars(t)) cleanPaths.append(t);
  }
  if (cleanPaths.isEmpty()) {
    return failAsync(QStringLiteral("check-attr"), tr("Provide at least one path for check-attr."));
  }
  QStringList args = {QStringLiteral("check-attr")};
  if (cleanAttr == QLatin1String("-a") || cleanAttr == QLatin1String("--all") ||
      cleanAttr == QLatin1String("*")) {
    args << QStringLiteral("-a");
  } else if (!cleanAttr.startsWith(QLatin1Char('-'))) {
    args << cleanAttr;
  } else {
    return failAsync(QStringLiteral("check-attr"), tr("Invalid attribute flag: %1").arg(cleanAttr));
  }
  args << QStringLiteral("--");
  args.append(cleanPaths);
  return launchGit(repoRoot, QStringLiteral("check-attr"), args);
}

uint64_t GitPlumbingService::forEachRef(const QString& repoRoot, const QString& format) {
  QStringList args = {QStringLiteral("for-each-ref")};
  const QString cleanFmt = format.trimmed();
  if (!cleanFmt.isEmpty()) {
    if (hasControlChars(cleanFmt)) {
      return failAsync(QStringLiteral("for-each-ref"), tr("Invalid format string."));
    }
    args << QStringLiteral("--format=%1").arg(cleanFmt);
  }
  return launchGit(repoRoot, QStringLiteral("for-each-ref"), args);
}

uint64_t GitPlumbingService::lsFiles(const QString& repoRoot, const QStringList& flags) {
  QStringList args = {QStringLiteral("ls-files")};
  for (const QString& flag : flags) {
    const QString clean = flag.trimmed();
    if (clean.isEmpty() || hasControlChars(clean)) continue;
    args << clean;
  }
  return launchGit(repoRoot, QStringLiteral("ls-files"), args);
}

uint64_t GitPlumbingService::lsTree(const QString& repoRoot, const QString& rev, bool recursive) {
  const QString cleanRev = rev.trimmed().isEmpty() ? QStringLiteral("HEAD") : rev.trimmed();
  if (!isSafeRefOrObject(cleanRev)) {
    return failAsync(QStringLiteral("ls-tree"), tr("Invalid tree revision: %1").arg(cleanRev));
  }
  QStringList args = {QStringLiteral("ls-tree")};
  if (recursive) args << QStringLiteral("-r");
  args << cleanRev;
  return launchGit(repoRoot, QStringLiteral("ls-tree"), args);
}

uint64_t GitPlumbingService::revParse(const QString& repoRoot, const QString& rev) {
  const QString cleanRev = rev.trimmed().isEmpty() ? QStringLiteral("HEAD") : rev.trimmed();
  if (!isSafeRefOrObject(cleanRev)) {
    return failAsync(QStringLiteral("rev-parse"), tr("Invalid revision: %1").arg(cleanRev));
  }
  return launchGit(repoRoot, QStringLiteral("rev-parse"), {QStringLiteral("rev-parse"), cleanRev});
}

uint64_t GitPlumbingService::revList(const QString& repoRoot, const QStringList& args) {
  if (args.isEmpty()) {
    return failAsync(QStringLiteral("rev-list"), tr("Provide rev-list arguments (e.g. -n 20 HEAD)."));
  }
  QStringList full = {QStringLiteral("rev-list")};
  for (const QString& a : args) {
    if (!hasControlChars(a)) full << a;
  }
  return launchGit(repoRoot, QStringLiteral("rev-list"), full);
}

uint64_t GitPlumbingService::showRef(const QString& repoRoot) {
  return launchGit(repoRoot, QStringLiteral("show-ref"), {QStringLiteral("show-ref")});
}

uint64_t GitPlumbingService::symbolicRef(const QString& repoRoot, const QString& name) {
  const QString cleanName = name.trimmed().isEmpty() ? QStringLiteral("HEAD") : name.trimmed();
  if (!isSafeRefOrObject(cleanName)) {
    return failAsync(QStringLiteral("symbolic-ref"), tr("Invalid symbolic ref: %1").arg(cleanName));
  }
  return launchGit(repoRoot, QStringLiteral("symbolic-ref"),
                   {QStringLiteral("symbolic-ref"), cleanName});
}

uint64_t GitPlumbingService::verifyCommit(const QString& repoRoot, const QString& rev) {
  const QString cleanRev = rev.trimmed().isEmpty() ? QStringLiteral("HEAD") : rev.trimmed();
  if (!isSafeRefOrObject(cleanRev)) {
    return failAsync(QStringLiteral("verify-commit"), tr("Invalid commit rev: %1").arg(cleanRev));
  }
  return launchGit(repoRoot, QStringLiteral("verify-commit"),
                   {QStringLiteral("verify-commit"), cleanRev});
}

uint64_t GitPlumbingService::verifyTag(const QString& repoRoot, const QString& tag) {
  if (!isSafeRefOrObject(tag)) {
    return failAsync(QStringLiteral("verify-tag"), tr("Invalid tag name: %1").arg(tag));
  }
  return launchGit(repoRoot, QStringLiteral("verify-tag"),
                   {QStringLiteral("verify-tag"), tag.trimmed()});
}

uint64_t GitPlumbingService::runCommandArgs(const QString& repoRoot, const QStringList& args) {
  QStringList clean = args;
  if (!clean.isEmpty() && clean.first() == QLatin1String("git")) {
    clean.removeFirst();
  }
  if (clean.isEmpty()) {
    return failAsync(QStringLiteral("custom"), tr("Git command arguments cannot be empty."));
  }
  for (const QString& a : clean) {
    if (hasControlChars(a)) {
      return failAsync(QStringLiteral("custom"), tr("Control characters are not allowed in Git arguments."));
    }
  }
  return launchGit(repoRoot, clean.first(), clean);
}

uint64_t GitPlumbingService::runCommandLine(const QString& repoRoot, const QString& commandLine) {
  QString parseErr;
  const QStringList args = tokenizeArguments(commandLine, &parseErr);
  if (!parseErr.isEmpty()) {
    return failAsync(QStringLiteral("custom"), parseErr);
  }
  return runCommandArgs(repoRoot, args);
}

uint64_t GitPlumbingService::fetchCommandHelp(const QString& repoRoot, const QString& commandName) {
  const QString clean = commandName.trimmed();
  if (!isSafeCommandName(clean)) {
    return failAsync(QStringLiteral("help"), tr("Invalid Git command name: %1").arg(clean));
  }
  // Use `git <cmd> -h` for instant, zero-pager usage summary without requiring installed manpages.
  return launchGit(repoRoot, QStringLiteral("help"), {clean, QStringLiteral("-h")},
                   [](GitPlumbingResult& res) {
                     // Many git commands exit 129 when printing `-h` usage text to stderr/stdout.
                     if (!res.ok && res.exitCode == 129 &&
                         (!res.stdoutText.isEmpty() || !res.stderrText.isEmpty())) {
                       res.ok = true;
                       if (res.stdoutText.trimmed().isEmpty()) {
                         res.stdoutText = res.stderrText;
                         res.stderrText.clear();
                       }
                       res.errorMessage.clear();
                     }
                   });
}

}  // namespace gridlock::core::git
