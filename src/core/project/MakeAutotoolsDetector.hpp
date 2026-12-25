#pragma once

/**
 * @file MakeAutotoolsDetector.hpp
 * @brief Pure filesystem detection, safe static Makefile parsing, GNU Make database parsing,
 *        Autotools `--help=short` / `config.status --config` parsing, and `.gridlock/settings.toml`
 *        persistence for GNU Make and Autotools projects.
 */

#include "MakeAutotoolsTypes.hpp"

#include <QString>
#include <QStringList>

namespace gridlock::core {

class MakeAutotoolsDetector {
 public:
  /// @brief Classifies `targetPath` within `workspaceRoot` using pure filesystem inspection (zero subprocesses).
  [[nodiscard]] static MakeAutotoolsDetection detectProject(
      const QString& targetPath,
      const QString& workspaceRoot = QString(),
      const QString& configuredBuildDir = QString());

  /// @brief Human-readable badge label for `kind`.
  [[nodiscard]] static QString projectKindLabel(MakeAutotoolsProjectKind kind);

  /// @brief Safely parses a Makefile statically without invoking `make` (safe for untrusted workspaces).
  ///        Follows explicit `include`/`-include` directives up to `maxIncludeDepth` with a canonical cycle guard.
  [[nodiscard]] static MakeParseResult parseMakefileStatic(const QString& makefilePath,
                                                           int maxIncludeDepth = 6);

  /// @brief Parses captured `make -rRp -n` database output into targets and variables.
  [[nodiscard]] static MakeParseResult parseMakeDatabaseOutput(const QString& databaseText,
                                                               const QString& baseDirectory = QString());

  /// @brief Parses captured `./configure --help=short` (or `--help=recursive`) output into structured options.
  [[nodiscard]] static AutotoolsConfigureHelp parseConfigureHelp(const QString& helpText);

  /// @brief Parses shell-quoted argument line emitted by `./config.status --config`.
  [[nodiscard]] static QStringList parseShellQuotedArgs(const QString& rawLine);

  /// @brief Splits `VAR=VAL` whitespace/quote-aware overrides into clean `QStringList` arguments.
  [[nodiscard]] static QStringList splitCommandArgs(const QString& rawArgs);

  /// @brief Loads workspace-local `[make_autotools]` preferences from `<workspaceRoot>/.gridlock/settings.toml`.
  [[nodiscard]] static MakeAutotoolsWorkspaceSettings loadWorkspaceSettings(const QString& workspaceRoot);

  /// @brief Atomically persists `[make_autotools]` preferences to `<workspaceRoot>/.gridlock/settings.toml`,
  ///        preserving all existing tables (`[project]`, `[[launch_config]]`, etc.).
  static bool saveWorkspaceSettings(const QString& workspaceRoot,
                                    const MakeAutotoolsWorkspaceSettings& settings);
};

}  // namespace gridlock::core
