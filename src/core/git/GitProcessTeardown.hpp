/**
 * @file GitProcessTeardown.hpp
 * @brief Shared helpers for non-blocking async QProcess cancellation and clean destructor reaping.
 */

#pragma once

#include <QObject>
#include <QProcess>

namespace gridlock::core::git {

/**
 * @brief Cancels a running git QProcess without blocking the GUI thread and defers deletion
 *        until QProcess transitions to NotRunning so Qt never warns about destroying a live process.
 */
inline void cancelGitProcessAsync(QProcess* proc) {
  if (!proc) return;
  proc->disconnect();
  if (proc->state() == QProcess::NotRunning) {
    proc->deleteLater();
    return;
  }
  QObject::connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
                   proc, &QObject::deleteLater);
  QObject::connect(proc, &QProcess::errorOccurred, proc, [proc](QProcess::ProcessError err) {
    if (err == QProcess::FailedToStart || proc->state() == QProcess::NotRunning) {
      proc->deleteLater();
    }
  });
  proc->kill();
}

/**
 * @brief Stops and reaps all direct child QProcess instances during object destruction so
 *        ~QObject() never destroys a still-running git process. Call in destructors only.
 */
inline void stopAndReapChildGitProcesses(QObject* owner, int killWaitMs = 1000) {
  if (!owner) return;
  const auto procs = owner->findChildren<QProcess*>(QString(), Qt::FindDirectChildrenOnly);
  for (QProcess* proc : procs) {
    if (!proc) continue;
    proc->disconnect();
    if (proc->state() != QProcess::NotRunning) {
      proc->terminate();
      if (proc->state() != QProcess::NotRunning && !proc->waitForFinished(200)) {
        proc->kill();
        (void)proc->waitForFinished(killWaitMs);
      }
    }
  }
}

}  // namespace gridlock::core::git
