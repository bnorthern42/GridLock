/**
 * @file GitCommandSafety.cpp
 * @brief Implementation of shared Git subprocess hardening utilities.
 */

#include "core/git/GitCommandSafety.hpp"

#include "core/git/GitProcessTeardown.hpp"

#include <QPointer>
#include <QSet>
#include <QTimer>

namespace gridlock::core::git {

QStringList gitHardeningPrefixArgs(bool trustedWriteOp) {
  if (trustedWriteOp) {
    return {
        QStringLiteral("-c"),
        QStringLiteral("core.pager=cat"),
        QStringLiteral("-c"),
        QStringLiteral("core.quotePath=false"),
    };
  }
  return {
      QStringLiteral("-c"), QStringLiteral("core.fsmonitor=false"),
      QStringLiteral("-c"), QStringLiteral("core.hooksPath=/dev/null"),
      QStringLiteral("-c"), QStringLiteral("core.sshCommand=false"),
      QStringLiteral("-c"), QStringLiteral("diff.external="),
      QStringLiteral("-c"), QStringLiteral("credential.helper="),
      QStringLiteral("-c"), QStringLiteral("gpg.program=false"),
      QStringLiteral("-c"), QStringLiteral("gpg.ssh.program=false"),
      QStringLiteral("-c"), QStringLiteral("core.pager=cat"),
      QStringLiteral("-c"), QStringLiteral("core.quotePath=false"),
  };
}

QStringList gitSafeClonePrefixArgs(bool allowRemoteAuth) {
  QStringList args{
      QStringLiteral("-c"), QStringLiteral("core.symlinks=false"),
      QStringLiteral("-c"), QStringLiteral("core.fsmonitor=false"),
      QStringLiteral("-c"), QStringLiteral("core.hooksPath=/dev/null"),
      QStringLiteral("-c"), QStringLiteral("diff.external="),
      QStringLiteral("-c"), QStringLiteral("gpg.program=false"),
      QStringLiteral("-c"), QStringLiteral("gpg.ssh.program=false"),
      QStringLiteral("-c"), QStringLiteral("core.pager=cat"),
      QStringLiteral("-c"), QStringLiteral("core.quotePath=false"),
  };
  if (!allowRemoteAuth) {
    args << QStringLiteral("-c") << QStringLiteral("core.sshCommand=false")
         << QStringLiteral("-c") << QStringLiteral("credential.helper=");
  }
  return args;
}

QStringList gitReadOnlyDiffFlags() {
  return {
      QStringLiteral("--no-ext-diff"),
      QStringLiteral("--no-textconv"),
  };
}

bool isGitTrustedWriteSubcommand(const QStringList& subcommandArgs) {
  int idx = 0;
  while (idx < subcommandArgs.size()) {
    const QString& tok = subcommandArgs[idx];
    if (tok == QLatin1String("-C") || tok == QLatin1String("-c") ||
        tok == QLatin1String("--git-dir") || tok == QLatin1String("--work-tree")) {
      idx += 2;
      continue;
    }
    if (tok.startsWith(QLatin1Char('-'))) {
      ++idx;
      continue;
    }
    break;
  }
  if (idx >= subcommandArgs.size()) {
    return false;
  }
  const QString& verb = subcommandArgs[idx];
  static const QSet<QString> kTrustedWriteVerbs{
      QStringLiteral("commit"),
      QStringLiteral("push"),
      QStringLiteral("fetch"),
      QStringLiteral("pull"),
      QStringLiteral("merge"),
      QStringLiteral("rebase"),
      QStringLiteral("cherry-pick"),
      QStringLiteral("revert"),
      QStringLiteral("checkout"),
      QStringLiteral("switch"),
      QStringLiteral("am"),
      QStringLiteral("send-email"),
      QStringLiteral("clone"),
      QStringLiteral("submodule"),
      QStringLiteral("ls-remote"),
  };
  if (kTrustedWriteVerbs.contains(verb)) {
    return true;
  }
  if (verb == QLatin1String("tag")) {
    for (int i = idx + 1; i < subcommandArgs.size(); ++i) {
      if (subcommandArgs[i] == QLatin1String("-l") ||
          subcommandArgs[i] == QLatin1String("--list") ||
          subcommandArgs[i] == QLatin1String("-v") ||
          subcommandArgs[i] == QLatin1String("--verify")) {
        return false;
      }
    }
    return subcommandArgs.size() > idx + 1;
  }
  if (verb == QLatin1String("notes")) {
    const QString next = (idx + 1 < subcommandArgs.size()) ? subcommandArgs[idx + 1] : QString();
    return next == QLatin1String("add") || next == QLatin1String("append") ||
           next == QLatin1String("edit") || next == QLatin1String("copy") ||
           next == QLatin1String("merge") || next == QLatin1String("remove");
  }
  return false;
}

QStringList buildHardenedGitArgs(const QStringList& subcommandArgs, bool trustedWriteOp) {
  QStringList out = gitHardeningPrefixArgs(trustedWriteOp);
  out.append(subcommandArgs);
  return out;
}

bool isValidGitRefOrSha(QStringView ref) {
  if (ref.isEmpty()) {
    return false;
  }
  if (ref.front() == QLatin1Char('-')) {
    return false;
  }
  for (const QChar c : ref) {
    const ushort u = c.unicode();
    if (u < 0x20 || u == 0x7F || c.isSpace()) {
      return false;
    }
  }
  return true;
}

bool isSafeGitPathArg(QStringView path) {
  if (path.isEmpty()) {
    return false;
  }
  if (path.front() == QLatin1Char('-')) {
    return false;
  }
  for (const QChar c : path) {
    const ushort u = c.unicode();
    if (u == 0 || u == '\r' || u == '\n') {
      return false;
    }
  }
  return true;
}

QStringList ensureDoubleDashBeforePaths(const QStringList& baseArgs, const QStringList& paths) {
  QStringList out = baseArgs;
  if (paths.isEmpty()) {
    return out;
  }
  if (out.isEmpty() || out.last() != QLatin1String("--")) {
    out << QStringLiteral("--");
  }
  out.append(paths);
  return out;
}

void applySafeGitEnvironment(QProcessEnvironment& env, bool forceEnglishMessages) {
  env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
  env.insert(QStringLiteral("GIT_PAGER"), QStringLiteral("cat"));
  env.insert(QStringLiteral("PAGER"), QStringLiteral("cat"));
  if (forceEnglishMessages) {
    if (env.contains(QStringLiteral("LC_ALL"))) {
      if (!env.contains(QStringLiteral("LC_CTYPE"))) {
        const QString lcAll = env.value(QStringLiteral("LC_ALL"));
        if (!lcAll.isEmpty()) {
          env.insert(QStringLiteral("LC_CTYPE"), lcAll);
        }
      }
      env.remove(QStringLiteral("LC_ALL"));
    }
    env.insert(QStringLiteral("LC_MESSAGES"), QStringLiteral("C"));
    env.insert(QStringLiteral("LC_NUMERIC"), QStringLiteral("C"));
  }
}

QString buildGitHistoryLogFormat(bool trustedWorkspace) {
  if (trustedWorkspace) {
    return QStringLiteral("--format=%H%x1f%h%x1f%G?%x1f%GS%x1f%an%x1f%ad%x1f%s%x1e");
  }
  return QStringLiteral("--format=%H%x1f%h%x1f%x1f%x1f%an%x1f%ad%x1f%s%x1e");
}

void attachGitProcessTimeout(QProcess* proc, int timeoutMs, std::function<void()> onTimeout) {
  if (!proc || timeoutMs <= 0) {
    return;
  }
  auto* timer = new QTimer(proc);
  timer->setSingleShot(true);
  QPointer<QProcess> guard(proc);
  QObject::connect(timer, &QTimer::timeout, proc, [guard, cb = std::move(onTimeout)]() {
    if (!guard || guard->state() == QProcess::NotRunning) {
      return;
    }
    if (cb) {
      cb();
    }
    cancelGitProcessAsync(guard.data());
  });
  QObject::connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
                   timer, &QTimer::stop);
  QObject::connect(proc, &QProcess::errorOccurred, timer, &QTimer::stop);
  timer->start(timeoutMs);
}

void terminateGitProcessSafely(QProcess* proc) {
  cancelGitProcessAsync(proc);
}

}  // namespace gridlock::core::git
