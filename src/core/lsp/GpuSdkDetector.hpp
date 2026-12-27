/**
 * @file GpuSdkDetector.hpp
 * @brief Lightweight, non-executing, cacheable detector for installed CUDA / ROCm-HIP SDKs
 *        and explicit per-project GPU compilation settings (`compile_commands.json`, `.clangd`).
 */

#pragma once

#include <QString>
#include <QStringList>

#include <cstdint>
#include <functional>
#include <optional>

namespace gridlock::core {

/** @brief GPU shader/kernel language classification gated before routing to `clangd`. */
enum class GpuLanguageKind : std::uint8_t {
  None = 0,
  Cuda = 1,  ///< `.cu`, `.cuh`
  Hip = 2,   ///< `.hip`
};

/** @brief Result of probing the host machine for a usable CUDA SDK. */
struct CudaSdkProbeResult {
  bool hasHeaders = false;     ///< True when `cuda_runtime.h` was found.
  bool hasLibdevice = false;   ///< True when `libdevice*.bc` was found.
  QString sdkRoot;

  /// @brief Clang's CUDA driver requires both `cuda_runtime.h` and `libdevice*.bc`
  ///        (unless `-nocudalib` / `--cuda-path` is configured in the project).
  [[nodiscard]] bool isUsableForClangd() const noexcept { return hasHeaders && hasLibdevice; }
};

/** @brief Result of probing the host machine for a usable ROCm / HIP SDK. */
struct HipSdkProbeResult {
  bool hasHeaders = false;     ///< True when `hip/hip_runtime.h` was found.
  QString sdkRoot;

  [[nodiscard]] bool isUsableForClangd() const noexcept { return hasHeaders; }
};

/** @brief Injectable probe dependencies so unit tests remain 100% deterministic. */
struct GpuSdkProbeOptions {
  std::function<QString(const QString&)> envLookup;
  std::function<QString(const QString&)> findExecutable;
  std::optional<QStringList> cudaCandidateDirs;
  std::optional<QStringList> hipCandidateDirs;
  std::function<bool(const QString&)> isWorkspaceTrusted;
  qint64 maxCompileCommandsBytes = 16LL * 1024LL * 1024LL;
  qint64 maxClangdConfigBytes = 512LL * 1024LL;
};

/**
 * @class GpuSdkDetector
 * @brief Determines whether `.cu`/`.cuh` (CUDA) or `.hip` (ROCm/HIP) files have a usable host SDK
 *        or explicit project configuration (`compile_commands.json` or trusted `.clangd`) so
 *        `clangd` does not emit bogus missing-SDK diagnostic storms.
 */
class GpuSdkDetector final {
 public:
  /** @brief Maps file extension to `GpuLanguageKind` (`.cu`/`.cuh` -> `Cuda`, `.hip` -> `Hip`). */
  [[nodiscard]] static GpuLanguageKind gpuKindForFile(const QString& filePath);

  /** @brief Probes host environment, PATH tool prefixes, and standard SDK dirs for CUDA. */
  [[nodiscard]] static CudaSdkProbeResult probeCudaSdk(
      const GpuSdkProbeOptions* optionsOverride = nullptr);

  /** @brief Probes host environment, PATH tool prefixes, and standard SDK dirs for ROCm/HIP. */
  [[nodiscard]] static HipSdkProbeResult probeHipSdk(
      const GpuSdkProbeOptions* optionsOverride = nullptr);

  /**
   * @brief Returns true if @p filePath (or any GPU file of @p kind when @p filePath is empty)
   *        has explicit GPU flags/compiler in `compile_commands.json` or a trusted `.clangd`.
   */
  [[nodiscard]] static bool hasExplicitProjectGpuConfig(
      GpuLanguageKind kind,
      const QString& filePath,
      const QString& workspaceRoot,
      const QString& explicitCompileCommandsDir = QString(),
      const GpuSdkProbeOptions* optionsOverride = nullptr);

  /**
   * @brief Returns true when `clangd` should analyze a GPU file of @p kind (either a usable
   *        host SDK for that exact kind exists OR explicit project config enables it).
   */
  [[nodiscard]] static bool isGpuFileClangdEnabled(
      GpuLanguageKind kind,
      const QString& filePath,
      const QString& workspaceRoot,
      const QString& explicitCompileCommandsDir = QString(),
      const GpuSdkProbeOptions* optionsOverride = nullptr);

  /** @brief Formats a concise, user-facing skip hint for status bars and deduped logs. */
  [[nodiscard]] static QString formatSkipHint(GpuLanguageKind kind, const QString& filePath);

  /**
   * @brief Logs and returns true at most once per `(canonicalWorkspaceRoot, kind)` per session.
   *        Returns false on subsequent skips in the same workspace/kind to prevent log spam.
   */
  static bool recordAndLogSkipOnce(GpuLanguageKind kind,
                                   const QString& filePath,
                                   const QString& workspaceRoot);

  /** @brief Invalidates cached host SDK and config probe results. */
  static void invalidateCache();

  /** @brief Installs or clears injectable probe overrides for deterministic unit testing. */
  static void setProbeOptionsForTesting(std::optional<GpuSdkProbeOptions> options);

  /** @brief Resets the per-session skip-log deduplication set for unit testing. */
  static void resetSkipLogDedupeForTesting();
};

}  // namespace gridlock::core
