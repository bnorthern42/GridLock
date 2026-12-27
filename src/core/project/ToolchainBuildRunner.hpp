#pragma once

/**
 * @file ToolchainBuildRunner.hpp
 * @brief Trust-gated tool probing (`rustup`, `cargo`, `rustc`, `rust-gdb`/`rust-lldb`, `odin`, `zig`),
 *        metadata/step discovery (`rustup toolchain list`, `cargo metadata`, `zig build --list-steps`),
 *        and shell-free `BuildCommandSpec` synthesis for Rust, Odin, and Zig.
 */

#include "ExternalToolchainTypes.hpp"

#include <QString>

namespace gridlock::core {

class ToolchainBuildRunner {
 public:
  /// @brief Checks whether `workspaceRoot` is trusted in global `config.toml` (`[plugins] trusted_workspaces`).
  [[nodiscard]] static bool checkWorkspaceTrust(const QString& workspaceRoot, QString* errorOut = nullptr);

  /// @brief Probes local tool binaries and versions without executing any workspace code.
  ///        When `allowCustomToolPaths` is false (untrusted workspace), custom `odin_path` and
  ///        `zig_path` values from workspace settings are NOT executed.
  [[nodiscard]] static ToolchainAvailability detectTools(const QString& customOdinPath = QString(),
                                                            const QString& customZigPath = QString(),
                                                            bool allowCustomToolPaths = true);

  /// @brief Validates that `odin version` output identifies the Odin programming language compiler
  ///        (rejecting unrelated binaries such as Debian's medical-imaging `/usr/bin/odin`).
  [[nodiscard]] static bool isValidOdinVersionOutput(const QString& output);

  /// @brief Evaluates whether `cargoPath` shadows a `rustup` proxy on `PATH` (when `+<toolchain>` would fail).
  [[nodiscard]] static bool detectCargoShadowsRustup(const QString& cargoPath,
                                                     const QString& rustupPath,
                                                     QString* warningOut = nullptr);

  /// @brief Trust-gated `rustup toolchain list` discovery. Refuses to run when `workspaceRoot` is untrusted.
  [[nodiscard]] static RustupProbeResult queryRustupToolchains(const QString& workspaceRoot,
                                                               int timeoutMs = 8000);

  /// @brief Trust-gated `cargo metadata --format-version 1 --no-deps` target discovery.
  [[nodiscard]] static CargoMetadataResult queryCargoMetadata(const QString& workspaceRoot,
                                                              const QString& projectRoot,
                                                              const QString& rustToolchain = QString(),
                                                              int timeoutMs = 15000);

  /// @brief Trust-gated `zig build --list-steps` discovery (requires existing `build.zig`).
  [[nodiscard]] static ZigStepsResult queryZigBuildSteps(const QString& workspaceRoot,
                                                         const QString& projectRoot,
                                                         const QString& customZigPath = QString(),
                                                         int timeoutMs = 15000);

  /// @brief Synthesizes a trust-gated Cargo build/check/test/clean command with
  ///        `--message-format=json-render-diagnostics` (except for Clean).
  [[nodiscard]] static BuildCommandSpec buildCargoCommand(const QString& workspaceRoot,
                                                          const ToolchainProjectDetection& detection,
                                                          const ToolchainWorkspaceSettings& settings,
                                                          ToolchainBuildAction action = ToolchainBuildAction::Build,
                                                          QString* errorOut = nullptr);

  /// @brief Synthesizes a trust-gated standalone `rustc -g <file> -o <out>` command.
  [[nodiscard]] static BuildCommandSpec buildRustcStandaloneCommand(const QString& workspaceRoot,
                                                                    const QString& sourceFile,
                                                                    const ToolchainWorkspaceSettings& settings,
                                                                    QString* outBinaryPath = nullptr,
                                                                    QString* errorOut = nullptr);

  /// @brief Synthesizes a trust-gated, workspace-contained Clean action removing a standalone `rustc` output binary.
  [[nodiscard]] static BuildCommandSpec buildRustcStandaloneCleanCommand(const QString& workspaceRoot,
                                                                         const QString& sourceFile,
                                                                         const ToolchainWorkspaceSettings& settings,
                                                                         QString* outBinaryPath = nullptr,
                                                                         QString* errorOut = nullptr);

  /// @brief Synthesizes a trust-gated Odin `build`/`check`/`test` command supporting package and `-file` modes,
  ///        `-debug -o:none`, `-build-mode:*`, `-collection:*`, `-vet`, `-strict-style`, `-json-errors`, `-out:*`.
  [[nodiscard]] static BuildCommandSpec buildOdinCommand(const QString& workspaceRoot,
                                                         const ToolchainProjectDetection& detection,
                                                         const ToolchainWorkspaceSettings& settings,
                                                         ToolchainBuildAction action = ToolchainBuildAction::Build,
                                                         QString* outBinaryPath = nullptr,
                                                         QString* errorOut = nullptr);

  /// @brief Synthesizes a trust-gated Zig `zig build` or standalone `zig build-exe` command.
  [[nodiscard]] static BuildCommandSpec buildZigCommand(const QString& workspaceRoot,
                                                        const ToolchainProjectDetection& detection,
                                                        const ToolchainWorkspaceSettings& settings,
                                                        ToolchainBuildAction action = ToolchainBuildAction::Build,
                                                        QString* outBinaryPath = nullptr,
                                                        QString* errorOut = nullptr);

  /// @brief Resolves an optional Rust debugger executable (`rust-gdb` / `rust-lldb`) from settings or PATH.
  [[nodiscard]] static QString resolveRustDebuggerPath(const ToolchainWorkspaceSettings& settings,
                                                       bool preferLldb = false);

  /// @brief Resolves a trust-gated Rust debugger path for a Rust/Cargo workspace or target binary.
  /// @details Returns empty when the workspace is not a Rust/Cargo project or is untrusted (preventing
  ///          untrusted `.gridlock/settings.toml` `rust_gdb_path`/`rust_lldb_path` execution). When
  ///          `preferLldb` is true, only an explicit configured `rust_lldb_path` is returned (never
  ///          auto-substituting CLI `rust-lldb` for `lldb-dap`).
  [[nodiscard]] static QString resolveTrustedRustDebuggerPath(const QString& workspaceRoot,
                                                              bool preferLldb = false,
                                                              const QString& targetBinary = QString());
};

}  // namespace gridlock::core
