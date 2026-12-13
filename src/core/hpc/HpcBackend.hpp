// Abstract asynchronous interface for HPC cluster operations (Spack package
// discovery and Slurm job submission/cancellation).
//
// Decouples UI dialogs (`SpackEnvDialog`, `SlurmDialog`) from local or SSH
// subprocess transport so offline sessions and CI tests can substitute
// `MockHpcBackend`.

#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

namespace gridlock::core {

// Result envelope emitted when an asynchronous `HpcBackend` operation finishes.
struct HpcResult {
  // True when the underlying command exited with status `0`.
  bool success = false;
  // Captured standard output.
  QString output;
  // Captured standard error or transport diagnostic text.
  QString errorOutput;
};

// Pure-virtual interface for querying Spack environments and controlling Slurm
// batch jobs asynchronously.
class HpcBackend : public QObject {
  Q_OBJECT

 public:
  // Constructs the HPC backend owned by `parent`.
  explicit HpcBackend(QObject* parent = nullptr) : QObject(parent) {}

  // Virtual destructor for polymorphic subclass cleanup.
  ~HpcBackend() override = default;

  // Queries `spack find` asynchronously and emits `packagesReady()`.
  virtual void fetchPackages() = 0;

  // Submits rendered Slurm batch `script` via `sbatch` and emits
  // `slurmJobSubmitted()`.
  virtual void submitSlurmJob(const QString& script) = 0;

  // Cancels a running Slurm batch job by numeric `jobId` via `scancel`.
  virtual void cancelSlurmJob(int jobId) = 0;

 signals:
  // Emitted when `fetchPackages()` completes.
  void packagesReady(const HpcResult& result);
  // Emitted when `submitSlurmJob()` completes.
  void slurmJobSubmitted(const HpcResult& result);
  // Emitted when a tagged cluster command (such as `scancel`) completes.
  void commandFinished(const QString& tag, const HpcResult& result);
};

}  // namespace gridlock::core
