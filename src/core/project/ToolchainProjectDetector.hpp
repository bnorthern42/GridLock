#pragma once

/**
 * @file ToolchainProjectDetector.hpp
 * @brief Pure filesystem project detection, static manifest parsers (`Cargo.toml`,
 *        `rust-toolchain.toml`, `ols.json`, `build.zig.zon`), output/JSON parsers
 *        (`cargo metadata`, `cargo --message-format=json`, `rustup toolchain list`,
 *        `odin -json-errors`, `zig build --list-steps`), and `.gridlock/settings.toml`
 *        persistence. Performs ZERO subprocess execution.
 */

#include "ExternalToolchainTypes.hpp"

#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core {

class ToolchainProjectDetector {
 public:
  /// @brief Detects Rust/Cargo, Odin, or Zig projects for `targetPath` bounded by `workspaceRoot`.
  ///        Never spawns subprocesses. Respects root `BUILD.bazel`/`CMakeLists.txt`/`meson.build`
  ///        precedence unless overridden via `buildSystemOverride`.
  [[nodiscard]] static ToolchainProjectDetection detectProject(
      const QString& targetPath,
      const QString& workspaceRoot = QString(),
      const QString& buildSystemOverride = QString());

  /// @brief Returns the human-readable badge label for `kind`.
  [[nodiscard]] static QString kindDisplayName(ToolchainBuildKind kind);

  /// @brief Parses `Cargo.toml` statically using `toml++` (zero subprocesses).
  [[nodiscard]] static CargoManifestInfo parseCargoToml(const QString& cargoTomlPath);

  /// @brief Parses `rust-toolchain.toml` or plain-text `rust-toolchain` inside `dirPath`.
  static void parseRustToolchainInDir(const QString& dirPath, CargoManifestInfo* manifest);

  /// @brief Parses `ols.json` statically using `QJsonDocument` (zero subprocesses).
  [[nodiscard]] static OdinManifestInfo parseOlsJson(const QString& olsJsonPath);

  /// @brief Parses inert `build.zig.zon` literals statically (zero subprocesses).
  [[nodiscard]] static ZigZonInfo parseZigZon(const QString& zonPath);

  /// @brief Parses raw `build.zig.zon` text without touching disk (for tests and editors).
  [[nodiscard]] static ZigZonInfo parseZigZonText(const QString& text, const QString& zonPath = QString());

  /// @brief Compares semantic versions (`actual` vs `minimum`). Returns <0 if actual < minimum,
  ///        0 if equal, >0 if actual > minimum. Handles pre-release suffixes like `0.15.0-dev.12+abc`.
  [[nodiscard]] static int compareSemver(const QString& actual, const QString& minimum);

  /// @brief Parses `rustup toolchain list` stdout lines into structured entries.
  [[nodiscard]] static QVector<RustupToolchainInfo> parseRustupToolchainList(const QString& stdoutText);

  /// @brief Parses `cargo metadata --format-version 1 --no-deps` JSON stdout.
  [[nodiscard]] static CargoMetadataResult parseCargoMetadataJson(const QString& jsonText);

  /// @brief Parses a single JSON line from `cargo build --message-format=json*`.
  ///        Returns true if the line was recognized as a Cargo JSON message.
  static bool parseCargoBuildJsonLine(const QString& line,
                                      CargoBuildArtifact* artifactOut,
                                      QVector<CompilerDiagnostic>* diagsOut,
                                      const QString& baseDir = QString());

  /// @brief Parses a full Cargo `--message-format=json*` output transcript.
  [[nodiscard]] static CargoJsonParseResult parseCargoBuildJsonOutput(const QString& text,
                                                                      const QString& baseDir = QString());

  /// @brief Parses Odin `-json-errors` JSON output (or falls back to standard `file(line:col)` text).
  [[nodiscard]] static QVector<CompilerDiagnostic> parseOdinDiagnostics(const QString& stderrText,
                                                                        const QString& baseDir = QString());

  /// @brief Parses `zig build --list-steps` output into step names and descriptions.
  [[nodiscard]] static QVector<ZigBuildStepInfo> parseZigListSteps(const QString& stdoutText);

  /// @brief Loads workspace-local `[toolchain_build]` preferences from `<workspaceRoot>/.gridlock/settings.toml`.
  [[nodiscard]] static ToolchainWorkspaceSettings loadWorkspaceSettings(const QString& workspaceRoot);

  /// @brief Atomically persists `[toolchain_build]` preferences to `<workspaceRoot>/.gridlock/settings.toml`,
  ///        preserving all other tables and never writing `trusted_workspaces`.
  static bool saveWorkspaceSettings(const QString& workspaceRoot,
                                    const ToolchainWorkspaceSettings& settings);
};

}  // namespace gridlock::core
