/// @file MockHpcBackend.hpp
/// @brief Deterministic in-memory `HpcBackend` implementation for offline development and headless testing.

#pragma once

#include <QStringList>

#include "../HpcBackend.hpp"

namespace gridlock::core {

/// @brief Simulates `spack find`, `sbatch`, and `scancel` cluster operations locally with deterministic responses and optional fault injection.
/// @par Threading & Lifetime
/// Emits simulated Spack and SLURM responses asynchronously via `QTimer::singleShot` so UI callers
/// exercise realistic non-blocking signal delivery without live SSH or cluster daemons.
class MockHpcBackend : public HpcBackend {
  Q_OBJECT

 public:
  /// @brief Constructs the mock backend pre-populated with a representative HPC Spack environment.
  /// @param parent Optional Qt parent object.
  explicit MockHpcBackend(QObject* parent = nullptr);

  /// @brief Asynchronously emits `packagesReady()` with the configured mock package specs.
  void fetchPackages() override;

  /// @brief Asynchronously emits `slurmJobSubmitted()` with a synthetic job ID, or a simulated SLURM daemon error when fault injection is armed.
  /// @param script SLURM batch script payload.
  void submitSlurmJob(const QString& script) override;

  /// @brief Asynchronously emits `commandFinished("scancel", ...)` for `jobId`.
  /// @param jobId Synthetic SLURM job identifier.
  void cancelSlurmJob(int jobId) override;

  /// @brief Overrides the list of Spack specs emitted by `fetchPackages()`.
  /// @param packages Mock Spack package spec strings.
  void setFakePackages(const QStringList& packages);

  /// @brief Arms or clears one-shot fault injection for the next `submitSlurmJob()` call.
  /// @param fail True to simulate an `sbatch` submission failure on the next call.
  void setNextSubmitFails(bool fail);

 private:
  QStringList m_fakePackages;
  bool m_nextSubmitFails = false;
};

}  // namespace gridlock::core
