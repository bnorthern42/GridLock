/// @file HpcBackend.hpp
/// @brief Abstract asynchronous interface for HPC cluster operations (Spack package discovery and Slurm job submission/cancellation).

#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

namespace gridlock::core {

/// @brief Result envelope emitted when an asynchronous `HpcBackend` operation finishes.
struct HpcResult {
  /// @brief True when the underlying command exited with status `0`.
  bool success = false;
  /// @brief Captured standard output.
  QString output;
  /// @brief Captured standard error or transport diagnostic text.
  QString errorOutput;
};

/// @brief Pure-virtual interface for querying Spack environments and controlling Slurm batch jobs asynchronously.
/// @par Architecture
/// Decouples UI dialogs (`SpackEnvDialog`, `SlurmDialog`) from local or SSH subprocess transport
/// so offline sessions and CI tests can substitute `MockHpcBackend`.
class HpcBackend : public QObject {
  Q_OBJECT

 public:
  /// @brief Constructs the HPC backend owned by `parent`.
  /// @param parent Optional Qt parent object.
  explicit HpcBackend(QObject* parent = nullptr) : QObject(parent) {}

  /// @brief Virtual destructor for polymorphic subclass cleanup.
  ~HpcBackend() override = default;

  /// @brief Queries `spack find` asynchronously and emits `packagesReady()`.
  virtual void fetchPackages() = 0;

  /// @brief Submits rendered Slurm batch `script` via `sbatch` and emits `slurmJobSubmitted()`.
  /// @param script SLURM batch script contents.
  virtual void submitSlurmJob(const QString& script) = 0;

  /// @brief Cancels a running Slurm batch job by numeric `jobId` via `scancel`.
  /// @param jobId SLURM job identifier.
  virtual void cancelSlurmJob(int jobId) = 0;

  /// @brief Returns true when a submitted cluster job is currently active or pending.
  [[nodiscard]] virtual bool isJobActive() const { return false; }

  /// @brief Cancels the currently active/pending cluster job and cleans up associated tunnels.
  virtual void cancelActiveJob() {}

  /// @brief Returns true when this backend supports staging and submitting an interactive debug job.
  [[nodiscard]] virtual bool supportsDebugJobSubmission() const { return false; }

  /// @brief Stages and submits an interactive cluster debug job (default delegates to `submitSlurmJob`).
  virtual void submitDebugJob(const QString& scriptTemplate,
                              const QString& targetBinary,
                              const QString& targetArgs = QString(),
                              const QString& workingDir = QString()) {
    Q_UNUSED(targetBinary);
    Q_UNUSED(targetArgs);
    Q_UNUSED(workingDir);
    submitSlurmJob(scriptTemplate);
  }

 signals:
  /// @brief Emitted when `fetchPackages()` completes.
  void packagesReady(const HpcResult& result);
  /// @brief Emitted when `submitSlurmJob()` completes.
  void slurmJobSubmitted(const HpcResult& result);
  /// @brief Emitted when a tagged cluster command (such as `scancel`) completes.
  void commandFinished(const QString& tag, const HpcResult& result);
};

}  // namespace gridlock::core
