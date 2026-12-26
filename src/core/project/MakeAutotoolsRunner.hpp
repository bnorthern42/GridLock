#pragma once

/**
 * @file MakeAutotoolsRunner.hpp
 * @brief Trust-gated GNU Make introspection (`make -rRp -n`), `make -q` up-to-date probe,
 *        Autotools lifecycle (`autoreconf`, `./configure`, `config.status --config`/`--recheck`),
 *        and `bear` / `compiledb` compilation database synthesis.
 */

#include "BuildProfileManager.hpp"
#include "MakeAutotoolsTypes.hpp"

#include <QString>
#include <QStringList>

namespace gridlock::core {

class MakeAutotoolsRunner {
 public:
  /// @brief Checks whether `workspaceRoot` is trusted in global `config.toml` (`[plugins] trusted_workspaces`).
  ///        Writes a clear refusal message into `errorOut` when untrusted.
  [[nodiscard]] static bool checkWorkspaceTrust(const QString& workspaceRoot, QString* errorOut = nullptr);

  /// @brief Probes optional external tools (`make`, `autoconf`, `automake`, `autoreconf`, `libtoolize`,
  ///        `bear` + version, `compiledb`, `autotools-language-server`) without failing if absent.
  [[nodiscard]] static MakeAutotoolsToolAvailability detectTools();

  /// @brief Parses a `bear --version` line and returns true when Bear >= 4.2 (supports `parse-sh` / `semantic`).
  [[nodiscard]] static bool bearVersionSupportsParseSh(const QString& versionText);

  /// @brief Trust-gated GNU Make database introspection via `make -rRp -n`.
  /// @warning GNU Make still executes recipe lines starting with `+` or containing `$(MAKE)` during `-n`
  ///          (and entire `.ONESHELL` recipes containing `$(MAKE)`). This method refuses to spawn `make`
  ///          unless `workspaceRoot` is explicitly trusted in global `config.toml`.
  [[nodiscard]] static MakeParseResult introspectMakeDatabase(
      const QString& workspaceRoot,
      const QString& buildDir,
      const QString& makefile = QString(),
      const QStringList& extraVars = {},
      int timeoutMs = 15000);

  /// @brief Trust-gated `make -q` up-to-date probe (exit 0 = UpToDate, 1 = NeedsRebuild, 2 = Error).
  [[nodiscard]] static MakeUpToDateStatus probeTargetUpToDate(
      const QString& workspaceRoot,
      const QString& buildDir,
      const QString& targetGoal = QString(),
      const QString& makefile = QString(),
      const QStringList& extraVars = {},
      int timeoutMs = 10000,
      QString* errorOut = nullptr);

  /// @brief Trust-gated query of `./configure --help=short` (or `--help=recursive` when `recursive` is true).
  [[nodiscard]] static AutotoolsConfigureHelp queryConfigureHelp(
      const QString& workspaceRoot,
      const QString& configureScriptPath,
      bool recursive = false,
      int timeoutMs = 10000);

  /// @brief Trust-gated query of `./config.status --config` returning the shell-quoted configure options.
  [[nodiscard]] static bool queryConfigStatusConfig(const QString& workspaceRoot,
                                                    const QString& configStatusPath,
                                                    QString* rawOutputOut,
                                                    QStringList* parsedArgsOut = nullptr,
                                                    QString* errorOut = nullptr,
                                                    int timeoutMs = 10000);

  /// @brief Synthesizes a trust-gated, shell-free `make` build command (`-w`, `-j<N>`, optional `-C`, `-f`, `--trace`, `-n`, vars, goal).
  [[nodiscard]] static BuildCommandSpec buildMakeCommand(const MakeAutotoolsDetection& detection,
                                                         const MakeAutotoolsWorkspaceSettings& settings,
                                                         const QString& goalOverride = QString(),
                                                         const QString& workspaceRoot = QString(),
                                                         QString* errorOut = nullptr);

  /// @brief Synthesizes a trust-gated `autoreconf --install --verbose` command (with missing-tool validation).
  [[nodiscard]] static BuildCommandSpec buildAutoreconfCommand(const QString& workspaceRoot,
                                                               const MakeAutotoolsDetection& detection,
                                                               bool force = false,
                                                               bool symlink = false,
                                                               QString* errorOut = nullptr);

  /// @brief Synthesizes a trust-gated `./configure` command running inside the chosen build directory (VPATH or in-tree).
  [[nodiscard]] static BuildCommandSpec buildConfigureCommand(const QString& workspaceRoot,
                                                              const MakeAutotoolsDetection& detection,
                                                              const MakeAutotoolsWorkspaceSettings& settings,
                                                              const QStringList& extraFlags = {},
                                                              QString* errorOut = nullptr);

  /// @brief Synthesizes a trust-gated `./config.status --recheck` command inside the configured build directory.
  [[nodiscard]] static BuildCommandSpec buildConfigStatusRecheckCommand(const QString& workspaceRoot,
                                                                        const MakeAutotoolsDetection& detection,
                                                                        QString* errorOut = nullptr);

  /// @brief Synthesizes a trust-gated `compile_commands.json` generation command using `bear` or `compiledb`.
  ///        Returns an empty command with an actionable `errorOut` message when untrusted or no tool is installed.
  [[nodiscard]] static BuildCommandSpec buildCompileDbCommand(const QString& workspaceRoot,
                                                              const MakeAutotoolsDetection& detection,
                                                              const MakeAutotoolsWorkspaceSettings& settings,
                                                              const MakeAutotoolsToolAvailability& tools,
                                                              QString* outCompileDbPath = nullptr,
                                                              QString* errorOut = nullptr);
};

}  // namespace gridlock::core
