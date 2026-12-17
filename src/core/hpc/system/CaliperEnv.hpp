/// @file CaliperEnv.hpp
/// @brief Optional LLNL Caliper CALI_CONFIG preset builder and environment injector.

#pragma once

#include <QProcessEnvironment>
#include <QString>
#include <QStringView>

namespace gridlock::core {

/// @brief Built-in LLNL Caliper profiling preset modes selectable in Execution Center.
enum class CaliperPreset {
  Off = 0,
  RuntimeReport,
  RuntimeProfile,
  OpenMpReport,
  MpiReportPreload,
  CallpathSampleReportPreload,
  Custom,
};

/// @brief User-configured Caliper profiling options persisted via ConfigManager TOML.
struct CaliperConfig {
  /// @brief Active Caliper preset (default: Off).
  CaliperPreset preset = CaliperPreset::Off;
  /// @brief Raw CALI_CONFIG string used when `preset == CaliperPreset::Custom`.
  QString customConfig;
  /// @brief Optional `.cali` output file path injected as `spot(output=...)`.
  QString outputFilePath;
  /// @brief Optional explicit `libcaliper.so` path used by LD_PRELOAD diagnostic presets.
  QString preloadLibPath;

  bool operator==(const CaliperConfig&) const = default;
};

/// @brief Returns true when @p preset injects `libcaliper.so` via `LD_PRELOAD`.
[[nodiscard]] bool isCaliperPreloadPreset(CaliperPreset preset) noexcept;

/// @brief Resolves `libcaliper.so` from @p userOverride or common system library directories.
[[nodiscard]] QString resolveCaliperPreloadLibPath(const QString& userOverride = QString());

/// @brief Converts a @ref CaliperPreset enum to its canonical TOML serialization token.
[[nodiscard]] QString caliperPresetToString(CaliperPreset preset);

/// @brief Parses a serialized TOML token into a @ref CaliperPreset (defaults to `Off`).
[[nodiscard]] CaliperPreset caliperPresetFromString(QStringView text) noexcept;

/// @brief Synthesizes the effective `CALI_CONFIG` value for @p cfg, or empty when `Off`.
[[nodiscard]] QString buildCaliConfigValue(const CaliperConfig& cfg);

/// @brief Injects `CALI_CONFIG` (and `CALI_USE_OMPT=1` for `openmp-report`) into @p env.
///
/// Leaves @p env completely untouched when `cfg.preset == CaliperPreset::Off`.
/// Never overwrites an explicit user-supplied `.cali` or `output=` clause inside `Custom`.
void applyCaliperEnv(QProcessEnvironment& env, const CaliperConfig& cfg);

/// @brief Returns true when `cali-query` is found on `PATH` (or inside @p searchPathOverride).
[[nodiscard]] bool isCaliQueryAvailable(const QString& searchPathOverride = QString());

}  // namespace gridlock::core
