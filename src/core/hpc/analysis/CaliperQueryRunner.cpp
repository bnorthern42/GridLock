/**
 * @file CaliperQueryRunner.cpp
 * @brief Implementation of the unified `IProcessRunner`-backed `cali-query` helper.
 */

#include "CaliperQueryRunner.hpp"

#include "../../process/TrustedProcessRunner.hpp"

#include <QStandardPaths>

#include <atomic>
#include <mutex>

namespace gridlock::core {

namespace {

process::ProcessRequest buildCaliQueryRequest(const QString& exe,
                                              const QString& filePath,
                                              bool jsonFormat,
                                              int timeoutMs) {
  process::ProcessRequest req;
  req.program = exe;
  if (jsonFormat) {
    req.args = {QStringLiteral("-q"), QStringLiteral("FORMAT json(object)"),
                QStringLiteral("--"), filePath};
  } else {
    req.args = {QStringLiteral("-t"), QStringLiteral("--"), filePath};
  }
  req.trustPolicy = process::ProcessTrustPolicy::SystemToolReadOnly;
  req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
  req.timeoutMs = (timeoutMs > 0) ? timeoutMs : 8000;
  req.maxStdoutBytes = 16LL * 1024LL * 1024LL;
  req.maxStderrBytes = 2LL * 1024LL * 1024LL;
  req.mergeStderrIntoStdout = true;
  return req;
}

}  // namespace

std::shared_ptr<process::ProcessHandle> CaliperQueryRunner::runAsync(
    const QString& caliQueryExe,
    const QString& filePath,
    std::function<void(CaliperQueryRunResult)> onDone,
    process::IProcessRunner* runner,
    int timeoutMs) {
  process::IProcessRunner& effRunner =
      runner ? *runner : process::TrustedProcessRunner::sharedDefault();
  const QString effectiveExe = caliQueryExe.trimmed().isEmpty()
                                   ? QStandardPaths::findExecutable(QStringLiteral("cali-query"))
                                   : caliQueryExe.trimmed();

  struct SharedState {
    std::mutex mutex;
    std::shared_ptr<process::ProcessHandle> currentHandle;
    std::atomic<bool> canceled{false};
    std::atomic<bool> completed{false};
    std::function<void(CaliperQueryRunResult)> callback;
  };
  auto state = std::make_shared<SharedState>();
  state->callback = std::move(onDone);

  auto outerHandle = std::make_shared<process::ProcessHandle>([state]() {
    state->canceled.store(true);
    std::shared_ptr<process::ProcessHandle> active;
    {
      std::lock_guard<std::mutex> lock(state->mutex);
      active = state->currentHandle;
    }
    if (active) active->cancel();
  });

  auto finish = [state](CaliperQueryRunResult result) {
    bool expected = false;
    if (!state->completed.compare_exchange_strong(expected, true)) return;
    if (state->canceled.load()) return;
    auto cb = std::move(state->callback);
    if (cb) cb(std::move(result));
  };

  const process::ProcessRequest primaryReq =
      buildCaliQueryRequest(effectiveExe, filePath, true, timeoutMs);

  auto primaryHandle = effRunner.runAsync(
      primaryReq,
      [&effRunner, state, effectiveExe, filePath, timeoutMs, finish](process::ProcessResult res) {
        if (state->canceled.load() || res.canceled) {
          CaliperQueryRunResult out;
          out.started = res.started;
          out.canceled = true;
          out.errorString = res.errorString;
          finish(std::move(out));
          return;
        }

        const QString raw = QString::fromUtf8(res.stdoutBytes);
        if (res.succeeded()) {
          const CaliperParsedReport parsed = CaliperQueryParser::parseJsonOutput(raw);
          if (!parsed.headers.isEmpty() && !parsed.rows.isEmpty()) {
            CaliperQueryRunResult out;
            out.started = true;
            out.succeeded = true;
            out.exitCode = res.exitCode;
            out.rawOutput = raw;
            out.parsedReport = parsed;
            finish(std::move(out));
            return;
          }
        }

        if (!res.started && !res.timedOut) {
          CaliperQueryRunResult out;
          out.started = false;
          out.exitCode = res.exitCode;
          out.rawOutput = raw;
          out.errorString = res.errorString;
          finish(std::move(out));
          return;
        }

        // Fallback to tabular `-t -- <filePath>` query.
        const process::ProcessRequest fbReq =
            buildCaliQueryRequest(effectiveExe, filePath, false, timeoutMs);
        auto fbHandle = effRunner.runAsync(
            fbReq,
            [state, finish](process::ProcessResult fbRes) {
              CaliperQueryRunResult out;
              out.started = fbRes.started;
              out.timedOut = fbRes.timedOut;
              out.canceled = fbRes.canceled || state->canceled.load();
              out.usedFallbackTabular = true;
              out.exitCode = fbRes.exitCode;
              out.rawOutput = QString::fromUtf8(fbRes.stdoutBytes);
              out.errorString = fbRes.errorString;
              if (fbRes.succeeded()) {
                out.parsedReport = CaliperQueryParser::parseTabularOutput(out.rawOutput);
                out.succeeded = true;
              }
              finish(std::move(out));
            });
        {
          std::lock_guard<std::mutex> lock(state->mutex);
          state->currentHandle = fbHandle;
        }
        if (state->canceled.load() && fbHandle) {
          fbHandle->cancel();
        }
      });

  {
    std::lock_guard<std::mutex> lock(state->mutex);
    state->currentHandle = primaryHandle;
  }
  if (state->canceled.load() && primaryHandle) {
    primaryHandle->cancel();
  }
  return outerHandle;
}

}  // namespace gridlock::core
