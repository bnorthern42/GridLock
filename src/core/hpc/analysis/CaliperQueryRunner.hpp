/**
 * @file CaliperQueryRunner.hpp
 * @brief Unified asynchronous `cali-query` runner backed by `IProcessRunner` with `--` operand
 *        termination, `LC_NUMERIC=C` locale enforcement, bounded timeouts, and JSON -> tabular fallback.
 */

#pragma once

#include "CaliperQueryParser.hpp"
#include "../../process/IProcessRunner.hpp"

#include <QString>

#include <functional>
#include <memory>

namespace gridlock::core {

/// @brief Outcome of an asynchronous `cali-query` invocation (JSON primary with tabular `-t` fallback).
struct CaliperQueryRunResult {
  bool started = false;
  bool succeeded = false;
  bool timedOut = false;
  bool canceled = false;
  bool usedFallbackTabular = false;
  int exitCode = -1;
  QString rawOutput;
  QString errorString;
  CaliperParsedReport parsedReport;
};

/**
 * @class CaliperQueryRunner
 * @brief Shared async `cali-query` helper unifying `CaliperReportWidget`, `CaliperProfilerView`,
 *        and `ExecutionControlDock` onto `IProcessRunner`.
 */
class CaliperQueryRunner {
 public:
  /**
   * @brief Runs `cali-query -q "FORMAT json(object)" -- <filePath>`, falling back to
   *        `cali-query -t -- <filePath>` when JSON output fails or yields no rows.
   *
   * Returns a single cancelable `ProcessHandle` covering both the primary and fallback phases.
   */
  static std::shared_ptr<process::ProcessHandle> runAsync(
      const QString& caliQueryExe,
      const QString& filePath,
      std::function<void(CaliperQueryRunResult)> onDone,
      process::IProcessRunner* runner = nullptr,
      int timeoutMs = 8000);
};

}  // namespace gridlock::core
