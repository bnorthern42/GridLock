// Deterministic in-memory `HpcBackend` implementation for offline development
// and headless testing.
//
// Emits simulated Spack and SLURM responses asynchronously via
// `QTimer::singleShot` so UI callers exercise realistic non-blocking signal
// delivery without live SSH or cluster daemons.

#pragma once

#include <QStringList>

#include "../HpcBackend.hpp"

namespace gridlock::core {

// Simulates `spack find`, `sbatch`, and `scancel` cluster operations locally
// with deterministic responses and optional fault injection.
class MockHpcBackend : public HpcBackend {
  Q_OBJECT

 public:
  // Constructs the mock backend pre-populated with a representative HPC Spack
  // environment.
  explicit MockHpcBackend(QObject* parent = nullptr);

  // Asynchronously emits `packagesReady()` with the configured mock package
  // specs.
  void fetchPackages() override;

  // Asynchronously emits `slurmJobSubmitted()` with a synthetic job ID, or a
  // simulated SLURM daemon error when fault injection is armed.
  void submitSlurmJob(const QString& script) override;

  // Asynchronously emits `commandFinished("scancel", ...)` for `jobId`.
  void cancelSlurmJob(int jobId) override;

  // Overrides the list of Spack specs emitted by `fetchPackages()`.
  void setFakePackages(const QStringList& packages);

  // Arms or clears one-shot fault injection for the next `submitSlurmJob()`
  // call.
  void setNextSubmitFails(bool fail);

 private:
  QStringList m_fakePackages;
  bool m_nextSubmitFails = false;
};

}  // namespace gridlock::core
