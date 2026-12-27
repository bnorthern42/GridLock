#pragma once

/**
 * @file ExternalToolchainTypes.hpp
 * @brief Data structures for Cargo/Rust, Odin, and Zig project detection, static manifest parsing,
 *        trust-gated toolchain/metadata/step discovery, diagnostic/artifact extraction, and
 *        workspace-local `.gridlock/settings.toml` persistence.
 */

#include "BuildProfileManager.hpp"

#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>

namespace gridlock::core {

/// @brief High-level Rust / Odin / Zig build-system classification.
enum class ToolchainBuildKind : uint8_t {
  None = 0,
  Cargo = 1,
  RustStandalone = 2,
  Odin = 3,
  ZigBuild = 4,
  ZigStandalone = 5,
};

/// @brief Requested build/check/test action for Cargo, Odin, or Zig runners.
enum class ToolchainBuildAction : uint8_t {
  Build = 0,
  Check = 1,
  Test = 2,
  TestNoRun = 3,
  Clean = 4,
};

/// @brief Single Cargo target entry (from static `Cargo.toml` or `cargo metadata`).
struct CargoTargetInfo {
  QString name;
  QString kind;         ///< e.g. "bin", "lib", "example", "test", "bench"
  QString srcPath;
  QString packageName;
};

/// @brief Static, untrusted-safe parse result for `Cargo.toml` and `rust-toolchain[.toml]`.
struct CargoManifestInfo {
  bool parseOk = false;
  bool isWorkspace = false;
  QString cargoTomlPath;
  QString packageName;
  QString packageVersion;
  QStringList workspaceMembers;
  QVector<CargoTargetInfo> targets;
  QStringList features;
  QString rustToolchainFile;
  QString rustToolchainChannel;
  QStringList rustToolchainTargets;
  QStringList rustToolchainComponents;
  QString parseError;
};

/// @brief Single Odin `-collection:<name>=<path>` mapping parsed from `ols.json`.
struct OdinCollectionInfo {
  QString name;
  QString path;
};

/// @brief Static, untrusted-safe parse result for `ols.json`.
struct OdinManifestInfo {
  bool parseOk = false;
  QString olsJsonPath;
  QVector<OdinCollectionInfo> collections;
  QStringList checkerPaths;
  QString defaultProfile;
  QStringList profiles;
  QString parseError;
};

/// @brief Static, untrusted-safe parse result for `build.zig.zon`.
struct ZigZonInfo {
  bool parseOk = false;
  QString zonPath;
  QString name;
  QString version;
  QString minimumZigVersion;
  QStringList dependencies;
  QString parseError;
};

/// @brief Pure filesystem & static manifest detection snapshot (zero subprocesses).
struct ToolchainProjectDetection {
  ToolchainBuildKind kind = ToolchainBuildKind::None;
  QString projectRoot;
  QString manifestPath;
  QString singleSourceFile;
  bool hasCompetingRootBuildSystem = false;
  QString competingBuildSystemName;
  CargoManifestInfo cargo;
  OdinManifestInfo odin;
  ZigZonInfo zig;
  QStringList subprojectDirs;
};

/// @brief Single installed toolchain entry parsed from `rustup toolchain list`.
struct RustupToolchainInfo {
  QString name;
  bool isDefault = false;
  bool isActive = false;
  bool isLinked = false;
  QString activeReason;
};

/// @brief Result of probing `rustup toolchain list` and `PATH` proxy precedence.
struct RustupProbeResult {
  bool ok = false;
  bool hasRustup = false;
  bool systemCargoShadowsRustup = false;
  QString rustupPath;
  QString cargoPath;
  QString warningMessage;
  QString errorMessage;
  QVector<RustupToolchainInfo> toolchains;
};

/// @brief Structured output of `cargo metadata --format-version 1 --no-deps`.
struct CargoMetadataResult {
  bool ok = false;
  QString errorMessage;
  QString workspaceRoot;
  QString targetDirectory;
  QStringList packages;
  QVector<CargoTargetInfo> targets;
};

/// @brief Executable or library artifact emitted by `cargo build --message-format=json*`.
struct CargoBuildArtifact {
  QString packageName;
  QString targetName;
  QStringList targetKinds;
  QString executablePath;
  bool isTest = false;
  bool fresh = false;
};

/// @brief Combined artifacts and diagnostics parsed from Cargo JSON build output.
struct CargoJsonParseResult {
  QVector<CargoBuildArtifact> artifacts;
  QVector<CompilerDiagnostic> diagnostics;
  QString lastExecutablePath;
};

/// @brief Single named step parsed from `zig build --list-steps`.
struct ZigBuildStepInfo {
  QString name;
  QString description;
  bool isDefault = false;
};

/// @brief Result of running `zig build --list-steps`.
struct ZigStepsResult {
  bool ok = false;
  QString errorMessage;
  QVector<ZigBuildStepInfo> steps;
};

/// @brief Snapshot of local Rust, Odin, and Zig tool availability.
struct ToolchainAvailability {
  bool hasCargo = false;
  QString cargoPath;
  QString cargoVersion;

  bool hasRustc = false;
  QString rustcPath;
  QString rustcVersion;

  bool hasRustup = false;
  QString rustupPath;
  bool systemCargoShadowsRustup = false;
  QString cargoShadowWarning;

  bool hasRustGdb = false;
  QString rustGdbPath;
  bool hasRustLldb = false;
  QString rustLldbPath;

  bool hasOdin = false;
  QString odinPath;
  QString odinVersion;
  bool odinRejected = false;
  QString odinRejectionReason;
  bool customOdinPathDeferred = false;

  bool hasZig = false;
  QString zigPath;
  QString zigVersion;
  bool customZigPathDeferred = false;
};

/// @brief Workspace-local Rust/Odin/Zig build settings persisted under `[toolchain_build]`
///        in `<workspace>/.gridlock/settings.toml`. Trust decisions are NEVER stored here.
struct ToolchainWorkspaceSettings {
  QString buildSystemOverride = QStringLiteral("auto");  ///< auto, cargo, rust_standalone, odin, zig, zig_standalone

  // Rust / Cargo / rustup
  QString rustToolchain;
  QString cargoPackage;
  QString cargoBin;
  QString cargoProfile = QStringLiteral("dev");  ///< dev, release, or custom profile name
  QString cargoFeatures;
  bool cargoNoDefaultFeatures = false;
  QString cargoTargetTriple;
  QString cargoExtraArgs;
  QString rustGdbPath;
  QString rustLldbPath;

  // Odin
  QString odinPath;
  bool odinSingleFileMode = false;
  QString odinSingleFile;
  bool odinDebugPreset = true;  ///< Default Debug for GDB: `-debug -o:none`
  QString odinOptMode = QStringLiteral("none");     ///< none, minimal, size, speed, aggressive
  QString odinBuildMode = QStringLiteral("exe");    ///< exe, test, shared, static
  QString odinExtraCollections;                     ///< space/comma separated name=path pairs
  bool odinVet = false;
  bool odinStrictStyle = false;
  bool odinJsonErrors = true;
  bool odinKeepTestExecutable = true;
  QString odinExtraArgs;

  // Zig
  QString zigPath;
  QString zigStep = QStringLiteral("install");
  QString zigOptimize = QStringLiteral("Debug");  ///< Debug, ReleaseSafe, ReleaseFast, ReleaseSmall
  QString zigTargetTriple;
  QString zigExtraArgs;

  // Shared output override
  QString outputBinaryOverride;
};

}  // namespace gridlock::core
