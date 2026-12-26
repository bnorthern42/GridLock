/**
 * @file MockProcessRunner.hpp
 * @brief Lightweight deterministic test double implementing `IProcessRunner` with zero OS subprocesses.
 */

#pragma once

#include "IProcessRunner.hpp"

#include <QSet>
#include <QVector>

#include <functional>
#include <memory>
#include <utility>

namespace gridlock::core::process {

/**
 * @class MockProcessRunner
 * @brief Records every `ProcessRequest` and delivers queued, matched, or delayed `ProcessResult`s.
 */
class MockProcessRunner final : public IProcessRunner {
 public:
  using HandlerFn = std::function<ProcessResult(const ProcessRequest&)>;

  struct PendingAsync {
    ProcessRequest request;
    std::function<void(ProcessResult)> onDone;
    bool canceled = false;
  };

  void setDefaultWorkspaceTrusted(bool trusted) noexcept { m_defaultTrusted = trusted; }
  void setWorkspaceTrusted(const QString& root, bool trusted) {
    if (trusted) m_trustedRoots.insert(root);
    else m_trustedRoots.remove(root);
  }

  /// @brief Enqueues a canned result popped FIFO by `runAsync` / `runBoundedSync`.
  void enqueueResult(ProcessResult res) { m_queuedResults.append(std::move(res)); }

  /// @brief Installs a custom synchronous responder used when the FIFO queue is empty.
  void setHandler(HandlerFn handler) { m_handler = std::move(handler); }

  /// @brief When true, `runAsync()` defers completion until `completeNextAsync()` / `completeAllAsync()`.
  void setDeferAsyncCompletion(bool defer) noexcept { m_deferAsync = defer; }

  /// @brief Completes the oldest pending deferred async request with @p result (if not canceled).
  bool completeNextAsync(ProcessResult result) {
    while (!m_pendingAsync.isEmpty()) {
      auto pending = m_pendingAsync.takeFirst();
      if (!pending || pending->canceled) continue;
      if (pending->onDone) pending->onDone(std::move(result));
      return true;
    }
    return false;
  }

  [[nodiscard]] const QVector<ProcessRequest>& recordedRequests() const noexcept {
    return m_recordedRequests;
  }
  [[nodiscard]] int pendingAsyncCount() const noexcept {
    int count = 0;
    for (const auto& p : m_pendingAsync) {
      if (p && !p->canceled) ++count;
    }
    return count;
  }
  void clearRecorded() { m_recordedRequests.clear(); }

  bool isWorkspaceTrusted(const QString& workspaceRoot) const override {
    if (m_trustedRoots.contains(workspaceRoot)) return true;
    return m_defaultTrusted;
  }

  ProcessResult runBoundedSync(const ProcessRequest& request) override {
    m_recordedRequests.append(request);
    if (request.trustPolicy == ProcessTrustPolicy::WorkspaceTrustedRequired &&
        !isWorkspaceTrusted(request.workspaceRoot)) {
      ProcessResult blocked;
      blocked.trustBlocked = true;
      blocked.errorString = QStringLiteral("Workspace untrusted (mock).");
      return blocked;
    }
    if (!m_queuedResults.isEmpty()) {
      return m_queuedResults.takeFirst();
    }
    if (m_handler) {
      return m_handler(request);
    }
    ProcessResult ok;
    ok.started = true;
    ok.exitCode = 0;
    ok.exitStatus = QProcess::NormalExit;
    return ok;
  }

  std::shared_ptr<ProcessHandle> runAsync(
      const ProcessRequest& request,
      std::function<void(ProcessResult)> onDone) override {
    if (m_deferAsync) {
      m_recordedRequests.append(request);
      if (request.trustPolicy == ProcessTrustPolicy::WorkspaceTrustedRequired &&
          !isWorkspaceTrusted(request.workspaceRoot)) {
        ProcessResult blocked;
        blocked.trustBlocked = true;
        blocked.errorString = QStringLiteral("Workspace untrusted (mock).");
        if (onDone) onDone(std::move(blocked));
        return std::make_shared<ProcessHandle>();
      }
      auto pending = std::make_shared<PendingAsync>();
      pending->request = request;
      pending->onDone = std::move(onDone);
      m_pendingAsync.append(pending);
      return std::make_shared<ProcessHandle>([pending]() {
        if (pending->canceled) return;
        pending->canceled = true;
        if (pending->onDone) {
          ProcessResult canceled;
          canceled.started = true;
          canceled.canceled = true;
          canceled.errorString = QStringLiteral("Canceled (mock).");
          auto cb = std::move(pending->onDone);
          cb(std::move(canceled));
        }
      });
    }

    ProcessResult res = runBoundedSync(request);
    if (onDone) onDone(std::move(res));
    return std::make_shared<ProcessHandle>();
  }

 private:
  bool m_defaultTrusted = true;
  bool m_deferAsync = false;
  QSet<QString> m_trustedRoots;
  QVector<ProcessRequest> m_recordedRequests;
  QVector<ProcessResult> m_queuedResults;
  QVector<std::shared_ptr<PendingAsync>> m_pendingAsync;
  HandlerFn m_handler;
};

}  // namespace gridlock::core::process
