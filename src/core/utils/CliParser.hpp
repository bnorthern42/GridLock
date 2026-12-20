/// @file CliParser.hpp
/// @brief Command-line option parser and pre-`QApplication` headless platform detector for GridLock.

#pragma once

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QString>
#include <QStringList>

class QCoreApplication;

namespace gridlock {
namespace core {
namespace utils {

/// @brief Parsed command-line target path, inferior arguments, and launch mode flags.
struct CliOptions {
  /// @brief Positional binary, source file, or workspace directory path.
  QString targetPath;
  /// @brief Trailing inferior arguments captured after `--` or `--args`.
  QStringList programArgs;
  /// @brief True when `--tutorial-mode` is set.
  bool tutorialMode = false;
  /// @brief True when `--ui-showcase` is set.
  bool uiShowcase = false;
  /// @brief True when `--test-mode` is set.
  bool testMode = false;
  /// @brief True when `--verbose` is set.
  bool verbose = false;
  /// @brief True when `--headless`, `--snapshot`, or `--verify-plugin` is set.
  bool headless = false;
  /// @brief Output PNG path when `--snapshot <file>` is set.
  QString snapshotPath;
  /// @brief Plugin shared library path when `--verify-plugin <path>` is set.
  QString verifyPluginPath;
  /// @brief Output file path when `--export-mi-trace <file>` is set.
  QString exportMiTracePath;
  /// @brief Validated MPI rank count when `--ranks` / `-np` is set (`1..4096`).
  int ranks = 0;
  /// @brief Validated positive OS PID when `--attach <pid>` is set.
  qint64 attachPid = 0;
  /// @brief Validated `host:port` endpoint when `--remote <host:port>` is set.
  QString remoteEndpoint;
  /// @brief Validated readable core dump path when `--core <file>` is set.
  QString coreFilePath;
  /// @brief Validated named session snapshot identifier when `--session <name>` is set.
  QString sessionName;
  /// @brief Isolated configuration directory path when `--config-dir <path>` is set.
  QString configDir;
  /// @brief True when `--batch` non-interactive verification mode is active.
  bool batchMode = false;
  /// @brief Path to a Lua batch automation script when `--batch-script <path.lua>` is set.
  QString batchScriptPath;
  /// @brief Batch execution timeout in seconds (`--timeout`, default `30`).
  int timeoutSeconds = 30;
  /// @brief EventPoint pipeline preset path (`--pipeline <eventpoints.toml>`).
  QString pipelinePath;
  /// @brief Enabled batch check domains (`deadlock`, `mpi`, `openmp`, `fp`, `leaks`).
  QStringList checks;
  /// @brief Batch report output format (`sarif`, `junit`, or `json`).
  QString reportFormat = QStringLiteral("json");
  /// @brief Batch report output file path (`--output <path>`), or empty/`"-"` for stdout.
  QString outputPath;
  /// @brief True when `--mcp-stdio` JSON-RPC MCP server mode is active.
  bool mcpStdio = false;
  /// @brief True when `--mcp-allow-write` explicitly opts into mutating MCP tools.
  bool mcpAllowWrite = false;
  /// @brief Optional terminal log-level override (`--log-level <off|warn|info|trace>`).
  QString logLevel;
  /// @brief True when `--perf-hud` is set to show the developer frame-time overlay.
  bool perfHud = false;
  /// @brief True when `--capture-perf-hud` is set to allow HUD rendering during a screenshot run.
  bool capturePerfHud = false;
  /// @brief Optional CSV telemetry output path when `--perf-log <path>` is set.
  QString perfLogPath;
  /// @brief True when `--no-init-lua` is set to skip loading `<config_dir>/init.lua`.
  bool noInitLua = false;
  /// @brief Validation error detail populated when `CliParser::parse()` returns false.
  QString errorMessage;
};

/// @brief Parses and validates GridLock command-line arguments and exposes launch mode queries.
class CliParser {
 public:
  /// @brief Initializes all supported CLI flags and positional argument definitions.
  CliParser();

  /// @brief Parses `args` (with executable name at index 0) without exiting the process on error.
  /// @param args Command-line argument vector including `argv[0]`.
  /// @returns True when all flags and constraints are valid.
  bool parse(const QStringList& args);

  /// @brief Processes arguments bound to a live `QCoreApplication`, exiting with standard `--help`/`--version` handling when requested.
  /// @param app Live `QCoreApplication` instance.
  void process(const QCoreApplication& app);

  /// @brief Returns the structured `CliOptions` snapshot populated by `parse()` or `process()`.
  const CliOptions& options() const { return m_options; }

  /// @brief Returns true when `--tutorial-mode` was passed.
  bool isTutorialMode() const;
  /// @brief Returns true when `--ui-showcase` was passed.
  bool isUiShowcase() const;
  /// @brief Returns true when `--test-mode` was passed.
  bool isTestMode() const;
  /// @brief Returns true when `--verbose` was passed.
  bool isVerbose() const;
  /// @brief Returns true when `--headless`, `--snapshot`, or `--verify-plugin` was passed.
  bool isHeadless() const;
  /// @brief Returns the `--snapshot` output PNG path, or empty if unset.
  QString snapshotFilePath() const;
  /// @brief Returns the `--verify-plugin` shared library path, or empty if unset.
  QString verifyPluginPath() const;
  /// @brief Returns the `--export-mi-trace` output file path, or empty if unset.
  QString exportMiTracePath() const;
  /// @brief Returns the validated MPI rank count (`0` if unset).
  int ranks() const { return m_options.ranks; }
  /// @brief Returns the validated target PID from `--attach` (`0` if unset).
  qint64 attachPid() const { return m_options.attachPid; }
  /// @brief Returns the validated `host:port` endpoint from `--remote`.
  QString remoteEndpoint() const { return m_options.remoteEndpoint; }
  /// @brief Returns the validated core dump path from `--core`.
  QString coreFilePath() const { return m_options.coreFilePath; }
  /// @brief Returns the sanitized session snapshot name from `--session`.
  QString sessionName() const { return m_options.sessionName; }
  /// @brief Returns the isolated configuration directory from `--config-dir`.
  QString configDir() const { return m_options.configDir; }
  /// @brief Returns true when `--batch` was passed.
  bool isBatchMode() const;
  /// @brief Returns the Lua batch script path passed to `--batch-script <path.lua>`, or empty if unset.
  QString batchScriptPath() const { return m_options.batchScriptPath; }
  /// @brief Returns true when `--batch-script <path.lua>` was passed.
  bool isBatchScriptMode() const { return !m_options.batchScriptPath.isEmpty(); }
  /// @brief Returns the batch execution timeout in seconds (`--timeout`).
  int batchTimeoutSeconds() const { return m_options.timeoutSeconds; }
  /// @brief Returns the `--pipeline` TOML preset path, or empty if unset.
  QString pipelinePath() const { return m_options.pipelinePath; }
  /// @brief Returns the normalized `--checks` domain list.
  QStringList batchChecks() const { return m_options.checks; }
  /// @brief Returns the `--format` report format (`sarif`, `junit`, or `json`).
  QString reportFormat() const { return m_options.reportFormat; }
  /// @brief Returns the `--output` report path, or empty if unset.
  QString outputPath() const { return m_options.outputPath; }
  /// @brief Returns true when `--mcp-stdio` was passed.
  bool isMcpStdio() const;
  /// @brief Returns true when `--mcp-allow-write` was passed.
  bool isMcpAllowWrite() const;
  /// @brief Returns the optional `--log-level` override (`"off"`, `"warn"`, `"info"`, `"trace"`), or empty if unset.
  QString logLevel() const { return m_options.logLevel; }
  /// @brief Returns true when `--perf-hud` was passed.
  bool isPerfHudEnabled() const;
  /// @brief Returns true when `--capture-perf-hud` was passed.
  bool isCapturePerfHudEnabled() const;
  /// @brief Returns the `--perf-log` CSV output path, or empty if unset.
  QString perfLogPath() const;
  /// @brief Returns true when `--no-init-lua` was passed to skip loading `<config_dir>/init.lua`.
  bool isNoInitLua() const;
  /// @brief Returns the last validation error message recorded by `parse()`.
  QString errorMessage() const { return m_options.errorMessage; }

  /// @brief Validates a `host:port` remote endpoint string (`1 <= port <= 65535`).
  /// @param endpoint Candidate `host:port` string.
  /// @returns True if formatted validly with an in-range port.
  static bool isValidRemoteEndpoint(const QString& endpoint);

  /// @brief Returns the positional binary, source file, or workspace directory path.
  QString targetPath() const;

  /// @brief Returns inferior command-line arguments supplied after `--`.
  QStringList programArgs() const { return m_options.programArgs; }

  /// @brief Formats `programArgs()` as a shell-quoted string for `ProjectSettings`.
  QString programArgsString() const;

  /// @brief Inspects raw `main()` `argv` prior to `QApplication` construction.
  /// @param argc Argument count from `main()`.
  /// @param argv Argument vector from `main()`.
  /// @returns True only when `--headless`, `--snapshot`, or `--verify-plugin` appears before `--`.
  static bool shouldUseOffscreenPlatform(int argc, char* argv[]);

  /// @brief Returns a mutable reference to the underlying `QCommandLineParser`.
  QCommandLineParser& getParser();

 private:
  bool syncAndValidateOptions(const QStringList& explicitProgramArgs,
                              bool hadArgSeparator,
                              const QString& batchArgsRaw,
                              bool hasBatchArgs);

  QCommandLineParser m_parser;
  QCommandLineOption m_testModeOption;
  QCommandLineOption m_tutorialModeOption;
  QCommandLineOption m_uiShowcaseOption;
  QCommandLineOption m_verboseOption;
  QCommandLineOption m_headlessOption;
  QCommandLineOption m_snapshotOption;
  QCommandLineOption m_verifyPluginOption;
  QCommandLineOption m_exportMiTraceOption;
  QCommandLineOption m_ranksOption;
  QCommandLineOption m_attachOption;
  QCommandLineOption m_remoteOption;
  QCommandLineOption m_coreOption;
  QCommandLineOption m_sessionOption;
  QCommandLineOption m_configDirOption;
  QCommandLineOption m_batchOption;
  QCommandLineOption m_batchScriptOption;
  QCommandLineOption m_targetOption;
  QCommandLineOption m_argsValueOption;
  QCommandLineOption m_timeoutOption;
  QCommandLineOption m_pipelineOption;
  QCommandLineOption m_checksOption;
  QCommandLineOption m_formatOption;
  QCommandLineOption m_outputOption;
  QCommandLineOption m_mcpStdioOption;
  QCommandLineOption m_mcpAllowWriteOption;
  QCommandLineOption m_logLevelOption;
  QCommandLineOption m_perfHudOption;
  QCommandLineOption m_capturePerfHudOption;
  QCommandLineOption m_perfLogOption;
  QCommandLineOption m_noInitLuaOption;
  CliOptions m_options;
};

}  // namespace utils
}  // namespace core
}  // namespace gridlock
