/**
 * @file ConfigManager.hpp
 * @brief Central configuration manager bridging TOML files and QSettings persistence.
 *
 * Manages global toolchain paths (`config.toml`), per-workspace breakpoints and
 * watch expressions (`.gridlock/workspace.toml`), project target settings
 * (`.gridlock/settings.toml`), and user-level debugger/HPC/SSH/SLURM preferences
 * stored via QSettings.
 */

#pragma once

#include <functional>
#include <memory>
#include <QDir>
#include <QKeySequence>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QString>
#include <QStringList>

#include <chrono>
#include <string>
#include <utility>
#include <vector>

#include "LayoutProfile.hpp"
#include "../docs/TldrProvider.hpp"
#include "TreeSitterConfig.hpp"
#include "../hpc/system/CaliperEnv.hpp"

namespace gridlock::core {

struct ConfigTomlState;

/**
 * @struct DebuggerSettings
 * @brief Canonical configuration for local MPI and GDB process spawning.
 */
struct DebuggerSettings {
  QString gdbPath = "gdb";                  ///< Path to the GDB executable.
  QString mpiExecutable = "mpiexec";        ///< Path to the MPI launcher (`mpiexec` or `mpirun`).
  QString mpiArgs = "--oversubscribe";      ///< Additional CLI flags passed to the MPI launcher.
  int defaultRanks = 2;                     ///< Default number of MPI ranks to spawn.
  bool trapFpe = false;                     ///< Whether to trap floating-point exceptions in GDB.
  bool loadUserGdbInit = false;             ///< Opt-in flag to omit `--nx` and load user `~/.gdbinit` / Python pretty-printers.
  QString mpiLauncherFamily = "auto";       ///< MPI launcher dialect (`auto`, `openmpi`, `mpich`, `custom`).
  std::vector<std::pair<QString, QString>> sourceSubstitutions;  ///< DWARF build-prefix -> local directory remapping rules.
  bool trapFpInvalid = true;                ///< Enable FE_INVALID hardware FP trap when FP trapping is active.
  bool trapFpDivByZero = true;              ///< Enable FE_DIVBYZERO hardware FP trap when FP trapping is active.
  bool trapFpOverflow = true;               ///< Enable FE_OVERFLOW hardware FP trap when FP trapping is active.
  bool trapFpUnderflow = false;             ///< Enable FE_UNDERFLOW hardware FP trap when FP trapping is active.
  bool mcpSseEnabled = false;               ///< Opt-in toggle for localhost-only (127.0.0.1) MCP SSE server.
  int mcpSsePort = 7331;                    ///< Localhost TCP port for the opt-in MCP SSE server (1024..65535).
  bool mcpAllowWriteTools = false;          ///< Explicit opt-in enabling execution-mutating MCP tools.
};

/**
 * @struct HpcSettings
 * @brief Cluster hostfile, environment, and NUMA affinity parameters.
 */
struct HpcSettings {
  QString hostsFile = "";          ///< Path to MPI hostfile (empty = local execution).
  QString envVars = "";            ///< Newline-separated `KEY=VALUE` environment variables.
  bool strictAffinity = false;     ///< Pass `--map-by node` to enforce strict node affinity.
  bool enableSlurmMenu = false;    ///< Opt-in toggle showing "Submit Slurm Job..." in the File menu.
  int baseGdbserverPort = 2345;    ///< Starting TCP port (`base + rank`) for Slurm/remote `gdbserver` listeners.
  std::chrono::seconds attachRetryTimeout = std::chrono::seconds(15); ///< Startup retry window for remote `gdbserver` sockets.
};

/**
 * @struct SshSettings
 * @brief SSH credentials for connecting to a remote HPC login node.
 */
struct SshSettings {
  QString host = "";    ///< Hostname or IP address of the remote login node.
  QString user = "";    ///< SSH username on the remote cluster.
  QString keyPath = ""; ///< Filesystem path to the private SSH key (`~/.ssh/id_ed25519`).
};

/**
 * @struct SlurmSettings
 * @brief SLURM batch job, scheduler tool paths, and remote Spack root configuration.
 */
struct SlurmSettings {
  QString scriptTemplate = "";             ///< Default `sbatch` script body (`{FILE}` / `%%FILE%%` placeholder).
  QString partition = "batch";             ///< SLURM partition or queue name.
  int nodes = 1;                           ///< Number of compute nodes to allocate.
  int tasksPerNode = 4;                    ///< Number of MPI tasks per allocated node.
  bool requestGpus = false;                ///< Whether to include `--gres=gpu` in the allocation.
  int gpusPerNode = 1;                     ///< Number of GPUs requested per node when `requestGpus` is true.
  QString spackRoot = "/opt/spack";        ///< Spack installation prefix on the cluster.
  QString jobName = "gridlock_debug";      ///< SLURM job name (`--job-name` / `-J`).
  QString account = "";                    ///< Optional billing/project account (`--account` / `-A`).
  QString qos = "(default)";               ///< Optional Quality of Service tier (`--qos` / `-q`).
  QString wallTime = "01:00:00";           ///< Job wall-clock limit (`--time` / `-t`).
  int cpusPerTask = 1;                     ///< CPU cores per MPI task (`--cpus-per-task` / `-c`).
  QString memory = "";                     ///< Optional per-node memory spec (`--mem` or `per-cpu:<val>`).
  QString gpuType = "";                    ///< Optional GPU model token (`a100`, `h100`) for `--gres=gpu:<type>:<n>`.
  QString constraint = "";                 ///< Optional node feature constraint (`--constraint` / `-C`).
  QString mpiLauncher = "srun";            ///< MPI job launcher inside the batch script (`srun`, `mpirun`, `mpiexec`).
  QString modules = "";                    ///< Space-separated environment modules for `module load`.
  QString outputLog = "gridlock_%j.log";   ///< Standard output log pattern (`--output` / `-o`).
  QString errorLog = "";                   ///< Optional standard error log pattern (`--error` / `-e`).
  QString mailType = "NONE";               ///< Notification event filter (`--mail-type`).
  QString mailUser = "";                   ///< Notification email recipient (`--mail-user`).
  QString scriptPath = "";                 ///< Last loaded `.sbatch`/`.slurm` script file path.
  QString sbatchPath = "sbatch";           ///< Path or command name for `sbatch`.
  QString squeuePath = "squeue";           ///< Path or command name for `squeue`.
  QString scontrolPath = "scontrol";       ///< Path or command name for `scontrol`.
};

/**
 * @struct TerminalSettings
 * @brief Embedded terminal shell and typography configuration.
 */
struct TerminalSettings {
  QString shellPath = "";                    ///< Shell executable path (defaults to `$SHELL` or `/bin/bash`).
  QString fontFamily = "FiraCode Nerd Font"; ///< Monospace font family for the embedded terminal.
  QString colorSchemeOverride = "";          ///< Optional explicit terminal color scheme override (empty follows ThemeManager).
  int fontSize = 12;                         ///< Terminal font point size.

  TerminalSettings() = default;
  TerminalSettings(QString shell, QString family, int size, QString scheme = QString())
      : shellPath(std::move(shell)),
        fontFamily(std::move(family)),
        colorSchemeOverride(std::move(scheme)),
        fontSize(size) {}
};

/**
 * @struct ProjectSettings
 * @brief Per-workspace target executable, arguments, environment, and watch list.
 */
struct ProjectSettings {
  QString projectName;                       ///< Optional user-assigned project name label.
  std::string targetBinary;                  ///< Path to the compiled target binary.
  std::string programArguments;              ///< Command-line arguments passed to the target binary.
  QString targetArguments;                   ///< QString mirror of programArguments for UI/launch integration.
  std::string environmentVariables;          ///< Environment overrides for the target process.
  std::string workingDirectory;              ///< Initial working directory for the target process.
  std::string customGdbPath = "gdb";         ///< Workspace-specific GDB executable override.
  int mpiRanks = 0;                          ///< Workspace-scoped MPI rank count override (0 = debugger default).
  QString mpiArgs;                           ///< Workspace-scoped mpirun extra flags override.
  bool enablePmpiQueueSidecar = false;       ///< Preload libgridlock_pmpi.so for MPI queue & request inspection.
  bool enablePthreadTracing = false;         ///< Preload libgridlock_pthread.so for OS-thread and lock contention tracing.
  QString mpiReplayMode = QStringLiteral("off");  ///< Deterministic MPI wildcard replay mode ("off", "record", "replay").
  QString buildProfile = QStringLiteral("Debug"); ///< Active build profile (`Debug`, `Release`, `RelWithDebInfo`, `Sanitizers`).
  QString buildDirectory;                    ///< Optional custom build directory override (relative to workspace or absolute).
  std::vector<std::string> watchExpressions; ///< Persisted watch expressions evaluated on stops.
};

/**
 * @struct BreakpointConfig
 * @brief Per-breakpoint predicate, hit ignore count, and non-suspending Logpoint message.
 */
struct BreakpointConfig {
  QString file;       ///< Source file path (empty for symbolic function breakpoints).
  int line = 0;       ///< One-based source line number (0 for symbolic function breakpoints).
  int rankFilter = -1; ///< Target zero-based MPI rank, or -1 for all ranks.
  QString condition;  ///< Optional boolean C/C++ condition expression.
  int ignoreCount = 0; ///< Number of hits to ignore before stopping (0 = stop immediately).
  QString logMessage; ///< Non-empty formatted trace message for non-suspending Logpoints.
  bool enabled = true; ///< Whether the breakpoint is active (true) or disabled (false).
  QString symbol;     ///< Optional C/C++ function symbol/signature for pending breakpoints.
  bool pending = true; ///< Whether pending shared-library resolution (-f) is enabled.
  bool isLogpoint = false;   ///< True for non-stopping tracepoints / logpoints (`[log]`).
  QString logTemplate;       ///< Template supporting `{expr}` interpolation (mirrors `logMessage`).
  bool autoContinue = false; ///< When true, immediately issues `-exec-continue` after logging/callback.
};

/** @brief Result of staging and applying an external global or workspace TOML config reload. */
struct ConfigReloadResult {
  bool ok = true;
  bool restartRequired = false;
  QStringList restartRequiredKeys;
  QString errorMessage;
};

/// @brief Singleton facade bridging TOML configs and QSettings INI stores.
/// @par Persistence & Security
/// Directory resolution obeys `--config-dir` > `GRIDLOCK_CONFIG_DIR` >
/// `GRIDLOCK_TEST_CONFIG_DIR` > `~/.config/gridlock` so headless tests stay isolated.
/// TOML writes use atomic temporary-file renames (`QSaveFile`) to prevent corruption on
/// crash. Live UI observer lists store `QPointer<QObject>` contexts and snapshot before
/// dispatching so callbacks can safely register or destroy widgets during notification.
/// Workspace plugin binaries default to untrusted unless their canonical path and SHA-256
/// digest match `[plugins.trusted_workspace_binaries]`.
class ConfigManager {
 public:
  /**
   * @brief Returns the process-wide ConfigManager singleton instance.
   */
  static ConfigManager& instance() {
    static ConfigManager instance;
    return instance;
  }

  /**
   * @brief Loads (or initializes if missing) the global `config.toml` file.
   */
  void loadConfig();

  /** @brief Returns the configured source editor background color hex string. */
  QString sourceBackground() const;
  /** @brief Returns the configured source editor foreground text color hex string. */
  QString sourceText() const;
  /** @brief Returns the configured source editor active execution line color hex string. */
  QString sourceActiveLine() const;

  /** @brief Returns the configured assembly opcode syntax highlight color. */
  QString assemblyOpcode() const;
  /** @brief Returns the configured assembly register syntax highlight color. */
  QString assemblyRegister() const;
  /** @brief Returns the configured assembly address gutter color. */
  QString assemblyAddress() const;

  /** @brief Returns the offline Zeal/Dash docset root directory path. */
  QString docsetDirectory() const;
  /** @brief Persists the offline Zeal/Dash docset root directory path. */
  void setDocsetDirectory(const QString& path);

  /** @brief Policy controlling where newly opened projects/workspaces open when a workspace is already active. */
  enum class OpenProjectWindowMode : int {
    Ask = 0,         ///< Prompt with This Window / New Window dialog (default).
    ThisWindow = 1,  ///< Replace the active workspace in the current window.
    NewWindow = 2,   ///< Launch a separate GridLock window for the opened workspace.
  };
  [[nodiscard]] static QString openProjectWindowModeToString(OpenProjectWindowMode mode);
  [[nodiscard]] static OpenProjectWindowMode openProjectWindowModeFromString(const QString& raw);

  /** @brief Returns the configured `workspace.open_project_mode` policy (default: Ask). */
  OpenProjectWindowMode openProjectWindowMode() const;
  /** @brief Persists `workspace.open_project_mode` to global `config.toml` and `QSettings`. */
  void setOpenProjectWindowMode(OpenProjectWindowMode mode);

  /** @brief Returns true when Build Raw Log ANSI colorization is enabled (`build.colorize_raw_log`, default true). */
  bool colorizeBuildRawLog() const;
  /** @brief Persists `build.colorize_raw_log` to global `config.toml` and `QSettings`. */
  void setColorizeBuildRawLog(bool enabled);

  /** @brief Returns true when Build Diagnostics Table severity tinting is enabled (`build.colorize_diagnostics_table`, default true). */
  bool colorizeBuildDiagnosticsTable() const;
  /** @brief Persists `build.colorize_diagnostics_table` to global `config.toml` and `QSettings`. */
  void setColorizeBuildDiagnosticsTable(bool enabled);

  /** @brief Returns true when GDB Console ANSI and semantic colorization is enabled (`debug.colorize_gdb_output`, default true). */
  bool colorizeGdbOutput() const;
  /** @brief Persists `debug.colorize_gdb_output` to global `config.toml` and `QSettings`. */
  void setColorizeGdbOutput(bool enabled);

  /** @brief Returns the preferred command-manual documentation source (`docs.manual_provider`, default: Man). */
  docs::DocsManualProvider docsManualProvider() const;
  /** @brief Sets and persists `docs.manual_provider` and notifies live observers. */
  void setDocsManualProvider(docs::DocsManualProvider provider);
  /** @brief Registers a `QPointer`-guarded listener invoked whenever `docsManualProvider()` changes. */
  void registerDocsManualProviderListener(QObject* context,
                                          std::function<void(docs::DocsManualProvider)> callback);
  /** @brief Returns the optional custom `tldr` CLI executable override (`docs.tldr_executable`, empty = auto-detect on PATH). */
  QString tldrExecutablePath() const;
  /** @brief Sets and persists `docs.tldr_executable`. */
  void setTldrExecutablePath(const QString& path);
  /** @brief Returns the optional custom local `tldr` cache directory (`docs.tldr_cache_dir`, empty = auto-detect). */
  QString tldrCacheDirectory() const;
  /** @brief Sets and persists `docs.tldr_cache_dir`. */
  void setTldrCacheDirectory(const QString& path);

  /** @brief Reads the active MPI/GDB settings from QSettings (seeded from TOML). */
  DebuggerSettings debuggerSettings() const;
  /** @brief Persists MPI/GDB settings to QSettings. */
  void saveDebuggerSettings(const DebuggerSettings& s);

  /** @brief Reads HPC hostfile and affinity settings from QSettings. */
  HpcSettings hpcSettings() const;
  /** @brief Persists HPC hostfile and affinity settings to QSettings. */
  void saveHpcSettings(const HpcSettings& s);

  /** @brief Reads remote SSH login settings from QSettings. */
  SshSettings sshSettings() const;
  /** @brief Persists remote SSH login settings to QSettings. */
  void saveSshSettings(const SshSettings& s);

  /** @brief Reads SLURM batch and Spack settings from QSettings. */
  SlurmSettings slurmSettings() const;
  /** @brief Persists SLURM batch and Spack settings to QSettings. */
  void saveSlurmSettings(const SlurmSettings& s);

  /** @brief Reads embedded terminal shell and font settings from `config.toml`. */
  TerminalSettings terminalSettings() const;
  /** @brief Persists embedded terminal shell and font settings to `config.toml`. */
  void saveTerminalSettings(const TerminalSettings& s);

  /** @brief Reads optional LLNL Caliper preset, custom config, and `.cali` output path from `config.toml`. */
  CaliperConfig caliperConfig() const;
  /** @brief Persists optional LLNL Caliper preset, custom config, and `.cali` output path to `config.toml`. */
  void saveCaliperConfig(const CaliperConfig& cfg);

  /** @brief Convenience accessor returning the default MPI rank count. */
  int defaultRanks() const;
  /** @brief Convenience accessor returning the project or global GDB path. */
  QString gdbPath() const;
  /** @brief Convenience accessor returning the configured MPI launcher executable. */
  QString mpiExecutable() const;
  /** @brief Convenience accessor returning the configured MPI launcher arguments. */
  QString mpiArgs() const;
  /** @brief Convenience accessor returning whether user `~/.gdbinit` / Python pretty-printer loading is opted in (default: false). */
  bool loadUserGdbInit() const { return debuggerSettings().loadUserGdbInit; }
  /** @brief Reads `[debugger.source_map]` DWARF source-path remapping rules from `.gridlock/workspace.toml` (or QSettings fallback). */
  std::vector<std::pair<QString, QString>> sourceSubstitutions() const;
  /** @brief Persists `[debugger.source_map]` DWARF source-path remapping rules to `.gridlock/workspace.toml` (or QSettings fallback). */
  void saveSourceSubstitutions(const std::vector<std::pair<QString, QString>>& rules);
  /** @brief Returns whether active rank focus automatically switches to the next stopped rank when the focused rank is running/finalizing/exited (default: true). */
  bool autoFocusStoppedRank() const;
  /** @brief Persists `[debugger] auto_focus_stopped_rank` into `config.toml`. */
  void setAutoFocusStoppedRank(bool enabled);

  /** @brief Returns the last directory visited by a file-open dialog. */
  QString lastOpenDir() const;
  /** @brief Persists the last directory visited by a file-open dialog. */
  void setLastOpenDir(const QString& path);

  /**
   * @brief Loads source-line breakpoints for @p targetExecutable from `.gridlock/workspace.toml`.
   */
  QHash<QString, QSet<int>> breakpoints(QString targetExecutable = QString()) const;

  /**
   * @brief Saves source-line breakpoints for @p targetExecutable to `.gridlock/workspace.toml`.
   */
  void saveBreakpoints(const QHash<QString, QSet<int>>& breakpoints,
                       QString targetExecutable = QString());

  /** @brief Loads extended per-breakpoint metadata (condition, ignoreCount, logMessage). */
  QList<BreakpointConfig> breakpointConfigs(const QString& targetExecutable = QString()) const;
  /** @brief Persists extended per-breakpoint metadata (condition, ignoreCount, logMessage). */
  void saveBreakpointConfigs(const QList<BreakpointConfig>& configs, const QString& targetExecutable = QString());

  /** @brief Loads persisted `EventPointType::Timepoint` JSON for @p targetExecutable. */
  QByteArray eventPointsJson(const QString& targetExecutable = QString()) const;
  /** @brief Persists `EventPointType::Timepoint` JSON for @p targetExecutable to `.gridlock/workspace.toml` (or INI). */
  void saveEventPointsJson(const QByteArray& jsonUtf8, const QString& targetExecutable = QString());

  /** @brief Loads per-workspace target and watch settings from `.gridlock/settings.toml`. */
  ProjectSettings loadProjectSettings() const;
  /** @brief Convenience alias returning current project settings. */
  ProjectSettings projectSettings() const { return loadProjectSettings(); }
  /** @brief Saves per-workspace target and watch settings to `.gridlock/settings.toml`. */
  void saveProjectSettings(const ProjectSettings& ps) const;

  /** @brief Returns CLI arguments strictly scoped to @p targetBinaryPath (workspace TOML or in-memory map; never global QSettings). */
  QString programArgs(const QString& targetBinaryPath = QString()) const;
  /** @brief Persists CLI arguments strictly for @p targetBinaryPath in `.gridlock/settings.toml` and in-memory target map. */
  void setProgramArgs(const QString& targetBinaryPath, const QString& args) const;

  /** @brief Sets the active project workspace root directory path. */
  void setWorkspace(const QString& path);
  /** @brief Returns the active project workspace root directory path. */
  QString workspacePath() const { return m_workspacePath; }

  /** @brief Returns the global `clangd` executable path from `config.toml`. */
  QString globalClangdPath() const;
  /** @brief Updates and saves the global `clangd` executable path in `config.toml`. */
  void setGlobalClangdPath(const QString& path);

  /** @brief Returns the global `rust-analyzer` executable path from `[lsp]` in `config.toml`. */
  QString globalRustAnalyzerPath() const;
  /** @brief Updates and saves `[lsp] rust_analyzer_path` in `config.toml`. */
  void setGlobalRustAnalyzerPath(const QString& path);

  /** @brief Returns the global `zls` executable path from `[lsp]` in `config.toml`. */
  QString globalZlsPath() const;
  /** @brief Updates and saves `[lsp] zls_path` in `config.toml`. */
  void setGlobalZlsPath(const QString& path);

  /** @brief Returns the global `ols` executable path from `[lsp]` in `config.toml`. */
  QString globalOlsPath() const;
  /** @brief Updates and saves `[lsp] ols_path` in `config.toml`. */
  void setGlobalOlsPath(const QString& path);

  /** @brief Returns whether explicit `rust-analyzer` check-off/proc-macro-off safe mode is enabled. */
  bool rustAnalyzerSafeMode() const;
  /** @brief Updates and saves `[lsp] rust_analyzer_safe_mode` in `config.toml`. */
  void setRustAnalyzerSafeMode(bool enabled);

  /** @brief Returns the global `rustfmt` executable path from `[lsp]` in `config.toml`. */
  QString globalRustfmtPath() const;
  /** @brief Updates and saves `[lsp] rustfmt_path` in `config.toml`. */
  void setGlobalRustfmtPath(const QString& path);

  /** @brief Returns the global `odinfmt` executable path from `[lsp]` in `config.toml`. */
  QString globalOdinfmtPath() const;
  /** @brief Updates and saves `[lsp] odinfmt_path` in `config.toml`. */
  void setGlobalOdinfmtPath(const QString& path);

  /** @brief Returns the global `lldb-dap` adapter path from `config.toml`. */
  QString globalDapAdapterPath() const;
  /** @brief Updates and saves the global `lldb-dap` adapter path in `config.toml`. */
  void setGlobalDapAdapterPath(const QString& path);

  /** @brief Returns the global `gdb` executable path from `config.toml`. */
  QString globalGdbPath() const;
  /** @brief Updates and saves the global `gdb` executable path in `config.toml`. */
  void setGlobalGdbPath(const QString& path);

  /** @brief Returns the global MPI launcher arguments from `config.toml`. */
  QString globalMpiArgs() const;
  /** @brief Updates and saves the global MPI launcher arguments in `config.toml`. */
  void setGlobalMpiArgs(const QString& args);

  /** @brief Returns the preferred output monitor name or substring from `[ui]` in `config.toml`. */
  QString preferredMonitor() const;
  /** @brief Updates and saves the preferred output monitor hint in `config.toml`. */
  void setPreferredMonitor(const QString& monitorHint);

  /** @brief Returns whether `[ui] open_unfocused` is enabled in `config.toml`. */
  bool openUnfocused() const;
  /** @brief Updates and saves `[ui] open_unfocused` in `config.toml`. */
  void setOpenUnfocused(bool unfocused);

  /** @brief Returns whether `appearance/reduced_motion` is enabled (default: `false`). */
  bool reducedMotion() const;
  /** @brief Persists `appearance/reduced_motion` to `config.toml` and `QSettings`. */
  void setReducedMotion(bool enabled);

  /** @brief Returns whether `[ui] show_menubar_window_controls` is enabled (default: `false`). */
  bool showMenuBarWindowControls() const;
  /** @brief Persists `[ui] show_menubar_window_controls` to `config.toml` and `QSettings`, then notifies live `MainWindow` listeners. */
  void setShowMenuBarWindowControls(bool enabled);
  /** @brief Registers a `QPointer`-guarded callback invoked whenever `setShowMenuBarWindowControls()` updates menu-bar window control visibility. */
  void registerMenuBarWindowControlsListener(QObject* context, std::function<void(bool)> callback);

  /** @brief Returns the canonical default `#MainToolbar` ordered item token list. */
  static QStringList defaultToolbarLayout();
  /** @brief Returns the persisted `#MainToolbar` item token list from `[toolbar] layout` in `config.toml` or `QSettings`. */
  QStringList toolbarLayout() const;
  /** @brief Persists @p items to `[toolbar] layout` in `config.toml` and `QSettings`, then notifies listeners via `toolbarLayoutChanged()`. */
  void setToolbarLayout(const QStringList& items);
  /** @brief Broadcasts the updated toolbar layout to all live `QPointer`-guarded `MainWindow` listeners. */
  void toolbarLayoutChanged();
  /** @brief Registers a `QPointer`-guarded callback invoked whenever `setToolbarLayout()` updates the toolbar layout. */
  void registerToolbarLayoutListener(QObject* context, std::function<void(const QStringList&)> callback);

  /** @brief Returns whether `[toolbar] show_execution_button_labels` is enabled (default: `false`). */
  bool showExecutionButtonLabels() const;
  /** @brief Persists `[toolbar] show_execution_button_labels` to `config.toml` and `QSettings`, then notifies live listeners. */
  void setShowExecutionButtonLabels(bool enabled);
  /** @brief Returns `[toolbar] execution_button_size` (`"compact"`, `"standard"`, or `"large"`; default: `"standard"`). */
  QString executionButtonSize() const;
  /** @brief Persists `[toolbar] execution_button_size` to `config.toml` and `QSettings`, then notifies live listeners. */
  void setExecutionButtonSize(const QString& size);
  /** @brief Registers a `QPointer`-guarded callback invoked whenever execution toolbar label or size settings change. */
  void registerExecutionToolbarStyleListener(QObject* context, std::function<void()> callback);

  /** @brief Returns the Search Everywhere popup size preset (`"small"`, `"medium"`, `"large"`, or `"xlarge"`; default: `"large"`). */
  QString searchPopupSize() const;
  /** @brief Persists the Search Everywhere popup size preset to `[ui] search_popup_size` in `config.toml` and `QSettings`. */
  void setSearchPopupSize(const QString& preset);
  /** @brief Registers a `QPointer`-guarded callback invoked whenever `setSearchPopupSize()` updates the size preset. */
  void registerSearchPopupSizeListener(QObject* context, std::function<void(const QString&)> callback);

  /** @brief Returns the persisted theme name from .gridlock/workspace.toml or QSettings. */
  QString themeName() const;
  /** @brief Persists the theme name to .gridlock/workspace.toml and QSettings. */
  void setThemeName(const QString& name);

  /** @brief Returns the configured local debugger backend engine ("gdb", "lldb-dap", "cuda-gdb", "rocgdb"). */
  QString debuggerEngine() const;
  /** @brief Sets and persists the local debugger backend engine in workspace.toml and QSettings. */
  void setDebuggerEngine(const QString& engine);

  /** @brief Returns whether the pseudo-C decompiler is allowed to stay visible alongside the C++ Source Editor (default: false). */
  bool showDecompilerWithSource() const;
  /** @brief Sets and persists whether the pseudo-C decompiler may stay visible alongside the C++ Source Editor. */
  void setShowDecompilerWithSource(bool show);

  /** @brief Returns the default DisassemblyView presentation mode ("cfg", "linear", or "split"; default: "cfg"). */
  QString defaultDisassemblyMode() const;
  /** @brief Sets and persists the default DisassemblyView presentation mode ("cfg", "linear", or "split"). */
  void setDefaultDisassemblyMode(const QString& mode);

  /** @brief Returns the status bar resource telemetry display format ("gb", "percent", or "both"; default: "gb"). */
  QString telemetryDisplayFormat() const;
  /** @brief Sets and persists the status bar resource telemetry display format ("gb", "percent", or "both"). */
  void setTelemetryDisplayFormat(const QString& fmt);

  /** @brief Returns whether the bottom status bar VCS branch indicator is enabled (default: true). */
  bool showVcsStatusBadge() const;
  /** @brief Sets and persists whether the bottom status bar VCS branch indicator is shown. */
  void setShowVcsStatusBadge(bool enabled);

  /** @brief Returns the optional custom VCS CLI executable path (empty = auto-detect on PATH). */
  QString vcsExecutablePath() const;
  /** @brief Sets and persists the optional custom VCS CLI executable path. */
  void setVcsExecutablePath(const QString& path);

  /** @brief Returns whether hidden files/directories are shown in ProjectExplorerWidget (default: false). */
  bool showHiddenFiles() const;
  /** @brief Sets and persists whether hidden files/directories are shown in ProjectExplorerWidget. */
  void setShowHiddenFiles(bool show);

  /** @brief Returns whether GridLock should prompt before quitting (default: true, unified INI store). */
  bool confirmQuitEnabled() const;
  /** @brief Sets and persists the confirm-before-quit preference in the unified INI settings store. */
  void setConfirmQuitEnabled(bool enabled);

  /** @brief Returns whether nested (), {}, [] Rainbow Brackets depth coloring is enabled (default: true). */
  bool rainbowBracketsEnabled() const;
  /** @brief Sets and persists whether Rainbow Brackets depth coloring is enabled and broadcasts live update. */
  void setRainbowBracketsEnabled(bool enabled);
  /** @brief Registers a `QPointer`-guarded listener invoked whenever `rainbowBracketsEnabled()` changes. */
  void registerRainbowBracketsListener(QObject* context, std::function<void(bool)> callback);

  /** @brief Returns whether TOML, YAML, Markdown, and CSV syntax highlighting is enabled (default: true). */
  bool dataDocHighlightingEnabled() const;
  /** @brief Sets and persists whether TOML/YAML/Markdown/CSV syntax highlighting is enabled and broadcasts live update. */
  void setDataDocHighlightingEnabled(bool enabled);
  /** @brief Registers a `QPointer`-guarded listener invoked whenever `dataDocHighlightingEnabled()` changes. */
  void registerDataDocHighlightingListener(QObject* context, std::function<void(bool)> callback);

  /** @brief Returns whether invisible whitespace glyphs (spaces/tabs) are rendered in editors (default: false). */
  bool showWhitespaceEnabled() const;
  /** @brief Sets and persists whether invisible whitespace glyphs are rendered and broadcasts live update. */
  void setShowWhitespaceEnabled(bool enabled);
  /** @brief Registers a `QPointer`-guarded listener invoked whenever `showWhitespaceEnabled()` changes. */
  void registerShowWhitespaceListener(QObject* context, std::function<void(bool)> callback);

  /** @brief Returns whether CLion-style inline variable ghost values are shown when paused (default: true). */
  bool inlineVariableValuesEnabled() const;
  /** @brief Sets and persists whether inline variable ghost values are shown and broadcasts live update. */
  void setInlineVariableValuesEnabled(bool enabled);

  /** @brief Returns whether Vim modal editing (`editor.vim_mode`) is enabled (default: false). */
  bool vimModeEnabled() const;
  /** @brief Sets and persists `editor.vim_mode` and broadcasts live update across open editors. */
  void setVimModeEnabled(bool enabled);
  /** @brief Returns whether Emacs editing mode (`editor.emacs_mode`) is enabled (default: false). */
  bool emacsModeEnabled() const;
  /** @brief Sets and persists `editor.emacs_mode` (mutually exclusive with Vim) and broadcasts live update. */
  void setEmacsModeEnabled(bool enabled);

  /** @brief Returns whether LSP virtual inline type/parameter hints (`editor.inlay_hints`) are enabled (default: true). */
  bool inlayHintsEnabled() const;
  /** @brief Sets and persists `editor.inlay_hints` and notifies registered live observers. */
  void setInlayHintsEnabled(bool enabled);
  /** @brief Returns whether automatic code formatting on save (`editor.format_on_save`) is enabled (default: false). */
  bool formatOnSaveEnabled() const;
  /** @brief Sets and persists `editor.format_on_save`. */
  void setFormatOnSaveEnabled(bool enabled);
  /** @brief Returns whether the dedicated Git Blame gutter lane (`editor.show_git_blame_gutter`) is enabled (default: false). */
  bool showGitBlameGutter() const;
  /** @brief Sets and persists `editor.show_git_blame_gutter` and notifies registered live observers. */
  void setShowGitBlameGutter(bool enabled);
  /** @brief Registers a `QPointer`-guarded listener invoked whenever `showGitBlameGutter()` changes. */
  void registerGitBlameGutterListener(QObject* context, std::function<void(bool)> callback);

  /** @brief Returns whether the code minimap feature master gate (`editor.minimap_enabled`) is enabled (default: true). */
  bool minimapEnabled() const;
  /** @brief Sets and persists `editor.minimap_enabled` without modifying `editor.minimap_visible`, and notifies live observers. */
  void setMinimapEnabled(bool enabled);
  /** @brief Registers a `QPointer`-guarded listener invoked whenever `minimapEnabled()` changes. */
  void registerMinimapEnabledListener(QObject* context, std::function<void(bool)> callback);

  /** @brief Returns whether the code minimap strip is shown when `minimapEnabled()` is true (`editor.minimap_visible`, default: true). */
  bool minimapVisible() const;
  /** @brief Sets and persists `editor.minimap_visible` and notifies registered live observers. */
  void setMinimapVisible(bool visible);
  /** @brief Registers a `QPointer`-guarded listener invoked whenever `minimapVisible()` changes. */
  void registerMinimapVisibleListener(QObject* context, std::function<void(bool)> callback);
  /** @brief Coexistence policy between `CodeMinimapWidget` and the editor's native vertical `QScrollBar`. */
  enum class MinimapScrollbarMode : int {
    Both = 0,              ///< Show both the minimap and the standard vertical scrollbar (default).
    ReplaceScrollbar = 1,  ///< Hide the vertical scrollbar while the minimap is actively visible.
  };
  /** @brief Serializes a `MinimapScrollbarMode` to its canonical TOML string (`"both"` or `"replace_scrollbar"`). */
  static QString minimapScrollbarModeToString(MinimapScrollbarMode mode);
  /** @brief Parses `"both"` / `"replace_scrollbar"` safely, falling back to `Both` for unknown/corrupt values. */
  static MinimapScrollbarMode parseMinimapScrollbarMode(const QString& raw);
  /** @brief Returns the configured `editor.minimap_scrollbar_mode` (default: `MinimapScrollbarMode::Both`). */
  MinimapScrollbarMode minimapScrollbarMode() const;
  /** @brief Sets and persists `editor.minimap_scrollbar_mode` and notifies live observers. */
  void setMinimapScrollbarMode(MinimapScrollbarMode mode);
  /** @brief Registers a `QPointer`-guarded listener invoked whenever `minimapScrollbarMode()` changes. */
  void registerMinimapScrollbarModeListener(QObject* context, std::function<void(MinimapScrollbarMode)> callback);

  /** @brief Returns the configured Vim `<leader>` key notation (`editor.leader_key`, default: `"Space"`). */
  QString leaderKeyNotation() const;
  /** @brief Sets and persists `editor.leader_key`. */
  void setLeaderKeyNotation(const QString& notation);
  /** @brief Returns the `WhatKeyPopup` activation delay in milliseconds (`editor.what_key_delay_ms`, default: 350). */
  int whatKeyDelayMs() const;
  /** @brief Sets and persists `editor.what_key_delay_ms`. */
  void setWhatKeyDelayMs(int delayMs);
  /** @brief Display mode for `LspCompletionPopup`'s side-by-side documentation drawer. */
  enum class CompletionPreviewMode : int {
    Always = 0,     ///< Auto-open alongside the completion list (default).
    HoverOnly = 1,  ///< Stay hidden until hovering an item or the info button.
  };

  /** @brief Returns whether `LspCompletionPopup`'s side-by-side preview drawer (`editor.completion_preview_drawer`) is shown (default: true). */
  bool showCompletionPreviewDrawer() const;
  /** @brief Sets and persists `editor.completion_preview_drawer`. */
  void setShowCompletionPreviewDrawer(bool enabled);
  /** @brief Returns the completion documentation preview display mode (`editor.completion_preview_mode`, default: Always). */
  CompletionPreviewMode completionPreviewMode() const;
  /** @brief Sets and persists `editor.completion_preview_mode` and notifies live observers. */
  void setCompletionPreviewMode(CompletionPreviewMode mode);
  /** @brief Registers a `QPointer`-guarded listener invoked whenever `completionPreviewMode()` changes. */
  void registerCompletionPreviewModeListener(
      QObject* context, std::function<void(CompletionPreviewMode)> callback);
  /** @brief Returns the minimum typed identifier characters before auto-triggering LSP completion (`editor.lsp_completion_min_chars`, default: 3, clamped 1..10). */
  int lspCompletionMinChars() const;
  /** @brief Sets and persists `editor.lsp_completion_min_chars` clamped to 1..10. */
  void setLspCompletionMinChars(int minChars);
  /** @brief Returns whether the vertical right-margin edge column line (`editor.show_edge_column`) is shown (default: true). */
  bool showEdgeColumn() const;
  /** @brief Sets and persists `editor.show_edge_column`. */
  void setShowEdgeColumn(bool enabled);
  /** @brief Returns the configured right-margin edge column index (`editor.edge_column`, default: 80, clamped 1..300). */
  int edgeColumn() const;
  /** @brief Sets and persists `editor.edge_column` clamped to 1..300. */
  void setEdgeColumn(int column);
  /** @brief Returns the optional `#rrggbb` or `#aarrggbb` color for the edge column line (`editor.edge_column_line_color`, empty = theme-aware default). */
  QString edgeColumnLineColor() const;
  /** @brief Sets and persists `editor.edge_column_line_color` (empty or invalid resets to theme-aware default). */
  void setEdgeColumnLineColor(const QString& colorHex);
  /** @brief Returns whether LSP inlay hints are hidden while ZEN Editing Mode is active (default: true). */
  bool hideInlayHintsInZenMode() const;
  /** @brief Sets and persists `editor.hide_inlay_hints_in_zen_mode`. */
  void setHideInlayHintsInZenMode(bool enabled);
  /** @brief Returns whether clangd `InlayHints.BlockEnd` is enabled (default: false). */
  bool inlayHintBlockEnd() const;
  void setInlayHintBlockEnd(bool enabled);
  /** @brief Returns whether clangd `InlayHints.DefaultArguments` is enabled (default: false). */
  bool inlayHintDefaultArguments() const;
  void setInlayHintDefaultArguments(bool enabled);
  /** @brief Returns clangd `InlayHints.TypeNameLimit` (default: 24). */
  int inlayHintTypeNameLimit() const;
  void setInlayHintTypeNameLimit(int limit);
  /** @brief Registers a `QPointer`-guarded listener invoked whenever `inlayHintsEnabled()` changes. */
  void registerInlayHintsListener(QObject* context, std::function<void(bool)> callback);

  /** @brief Returns whether LSP Semantic Highlighting & Inactive `#ifdef` Dimming (`editor.semantic_highlighting`) is enabled (default: true). */
  bool semanticHighlightingEnabled() const;
  /** @brief Sets and persists `editor.semantic_highlighting` and notifies registered live observers. */
  void setSemanticHighlightingEnabled(bool enabled);
  /** @brief Registers a `QPointer`-guarded listener invoked whenever `semanticHighlightingEnabled()` changes. */
  void registerSemanticHighlightingListener(QObject* context, std::function<void(bool)> callback);

  /** @brief Reads the `[treesitter]` configuration section and sparse per-language overrides from `config.toml`. */
  TreeSitterConfig treeSitterConfig() const;
  /** @brief Persists `[treesitter]` (and sparse `[treesitter.languages.<id>]` overrides) to `config.toml` and notifies live listeners. */
  void saveTreeSitterConfig(const TreeSitterConfig& cfg);
  /** @brief Registers a `QPointer`-guarded listener invoked whenever `[treesitter]` settings change. */
  void registerTreeSitterConfigListener(QObject* context, std::function<void(const TreeSitterConfig&)> callback);

  /** @brief Returns the configured minimum source-editor marker gutter width in pixels (default: 28, clamped 20..64). */
  int gutterMinWidthPx() const;
  /** @brief Returns the configured maximum auto-expanding source-editor marker gutter width in pixels (default: 72, clamped min..160). */
  int gutterMaxWidthPx() const;
  /** @brief Persists clamped `[editor] gutter_min_width_px` and `gutter_max_width_px` to `config.toml` and `QSettings`. */
  void setGutterWidthBoundsPx(int minWidthPx, int maxWidthPx);
  /** @brief Returns the user-dragged editor gutter width in pixels (0 = dynamic auto-fit). */
  int userGutterWidthPx() const;
  /** @brief Persists `[editor] user_gutter_width_px` to `config.toml` (0 resets to auto-fit). */
  void setUserGutterWidthPx(int widthPx);
  /** @brief Returns whether hybrid relative line numbers (`editor.relative_line_numbers`) are enabled (default: false). */
  bool relativeLineNumbersEnabled() const;
  /** @brief Persists `[editor] relative_line_numbers` to `config.toml` and notifies live observers. */
  void setRelativeLineNumbersEnabled(bool enabled);
  /** @brief Registers a `QPointer`-guarded listener invoked whenever `relativeLineNumbersEnabled()` changes. */
  void registerRelativeLineNumbersListener(QObject* context, std::function<void(bool)> callback);

  /** @brief Returns the active Memory Map treemap color scheme (`Distinct`, `Viridis`, `Plasma`, `Ocean`, `HighContrast`). */
  QString memoryMapColorScheme() const;
  /** @brief Sets and persists the Memory Map treemap color scheme and broadcasts live update. */
  void setMemoryMapColorScheme(const QString& scheme);

  /** @brief Returns the configured Kitpp terminal logging threshold (`"off"`, `"warn"`, `"info"`, `"trace"`, default `"warn"`). */
  QString terminalLogLevel() const;
  /** @brief Persists `logging.terminal_log_level` and updates the live runtime logger threshold. */
  void setTerminalLogLevel(const QString& level);

  /** @brief Returns 5 custom `#rrggbb` (or empty-string) swatch overrides (`canvas`, `header`, `border`, `accent`, `text`) for @p themeId. */
  QStringList customThemeSwatchOverrides(const QString& themeId) const;
  /** @brief Persists per-theme custom swatch overrides (5 entries; empty entries inherit base theme defaults). */
  void setCustomThemeSwatchOverrides(const QString& themeId, const QStringList& swatchOverrides);
  /** @brief Removes all custom palette swatch overrides for @p themeId. */
  void clearCustomThemeSwatchOverrides(const QString& themeId);
  /** @brief Returns true if @p themeId currently has any persisted custom palette swatch override. */
  bool hasCustomThemeSwatchOverrides(const QString& themeId) const;

  /** @brief Returns persisted user-customized shortcut overrides keyed by stable action identifier. */
  QHash<QString, QKeySequence> customShortcuts() const;
  /** @brief Persists user-customized shortcut overrides to QSettings and global TOML configuration. */
  void setCustomShortcuts(const QHash<QString, QKeySequence>& overrides);

  /** @brief Returns deduplicated plugin IDs disabled under `[plugins] disabled_ids` in `config.toml`. */
  QStringList disabledPluginIds() const;
  /** @brief Persists `[plugins] disabled_ids` to `config.toml` and `QSettings`. */
  void setDisabledPluginIds(const QStringList& ids);
  /** @brief Returns true if @p pluginId appears in `disabledPluginIds()`. */
  bool isPluginDisabled(const QString& pluginId) const;
  /** @brief Adds or removes @p pluginId in `[plugins] disabled_ids` and persists immediately. */
  void setPluginDisabled(const QString& pluginId, bool disabled);

  /** @brief Returns plugin IDs disabled for the active workspace under `[plugins.workspaces."<path>"]`. */
  QStringList workspaceDisabledPluginIds() const;
  /** @brief Persists `workspace_disabled_ids` for the active workspace in user-global `config.toml`. */
  void setWorkspaceDisabledPluginIds(const QStringList& ids);
  /** @brief Returns true when @p pluginId is enabled globally (not in `[plugins] disabled_ids`). */
  bool isPluginGloballyEnabled(const QString& pluginId) const;
  /** @brief Persists global enablement state for @p pluginId in user-global `config.toml`. */
  void setPluginGloballyEnabled(const QString& pluginId, bool enabled);
  /** @brief Returns true when @p pluginId is enabled in the active workspace. */
  bool isPluginWorkspaceEnabled(const QString& pluginId) const;
  /** @brief Persists active-workspace enablement state for @p pluginId in user-global `config.toml`. */
  void setPluginWorkspaceEnabled(const QString& pluginId, bool enabled);
  /** @brief Returns true when @p pluginId is enabled both globally and for the active workspace. */
  bool effectivePluginEnabled(const QString& pluginId) const;

  /** @brief Returns true when @p canonicalPath matches @p sha256Hex in `[plugins.trusted_workspace_binaries]`. */
  bool isWorkspacePluginTrusted(const QString& canonicalPath, const QString& sha256Hex) const;
  /** @brief Records @p canonicalPath -> lowercase @p sha256Hex under `[plugins.trusted_workspace_binaries]`. */
  void trustWorkspacePlugin(const QString& canonicalPath, const QString& sha256Hex);
  /** @brief Removes @p canonicalPath from `[plugins.trusted_workspace_binaries]` in `config.toml`. */
  void revokeWorkspacePluginTrust(const QString& canonicalPath);

  /** @brief Returns the canonical paths of all workspaces trusted in `[plugins] trusted_workspaces`. */
  QStringList trustedWorkspaces() const;
  /** @brief Returns true when @p workspacePath (or active workspace if empty) is trusted in global `config.toml`. */
  bool isWorkspaceTrusted(const QString& workspacePath = QString()) const;
  /** @brief Marks @p workspacePath trusted under `[plugins] trusted_workspaces` in global `config.toml`. */
  void trustWorkspace(const QString& workspacePath);
  /** @brief Removes @p workspacePath from `[plugins] trusted_workspaces` in global `config.toml`. */
  void revokeWorkspaceTrust(const QString& workspacePath);
  /** @brief Registers a live observer invoked whenever workspace trust is granted or revoked. */
  void registerWorkspaceTrustListener(QObject* context, std::function<void(const QString&, bool)> callback);

  /** @brief Sets an explicit process-wide config directory override (from `--config-dir <path>`). */
  static void setConfigDirectoryOverride(const QString& path) {
    const QString trimmed = path.trimmed();
    if (trimmed.isEmpty()) {
      s_configDirOverride().clear();
    } else {
      s_configDirOverride() = QDir::cleanPath(QDir::isAbsolutePath(trimmed) ? trimmed : QDir::current().filePath(trimmed));
    }
  }
  /** @brief Returns true when `--config-dir`, `GRIDLOCK_CONFIG_DIR`, or `GRIDLOCK_TEST_CONFIG_DIR` isolates config storage. */
  static bool hasConfigDirectoryOverride() {
    if (!s_configDirOverride().isEmpty()) return true;
    if (!qEnvironmentVariable("GRIDLOCK_CONFIG_DIR").trimmed().isEmpty()) return true;
    return !qEnvironmentVariable("GRIDLOCK_TEST_CONFIG_DIR").trimmed().isEmpty();
  }
  /** @brief Returns the active `appearance.color_scheme_mode` (`"auto"`, `"dark"`, or `"light"`). */
  QString colorSchemeMode() const;
  /** @brief Persists `appearance.color_scheme_mode` (`"auto"`, `"dark"`, or `"light"`) to `config.toml`. */
  void setColorSchemeMode(const QString& mode);
  /** @brief Returns the active `editor.input_mode` (`"default"`, `"vim"`, or `"emacs"`). */
  QString editorInputMode() const;
  /** @brief Persists `editor.input_mode` (`"default"`, `"vim"`, or `"emacs"`) to `config.toml`. */
  void setEditorInputMode(const QString& mode);
  /** @brief Alias for `whatKeyDelayMs()` reading `[editor].which_key_delay_ms`. */
  int whichKeyDelayMs() const { return whatKeyDelayMs(); }
  /** @brief Alias for `setWhatKeyDelayMs()` persisting `[editor].which_key_delay_ms`. */
  void setWhichKeyDelayMs(int delayMs) { setWhatKeyDelayMs(delayMs); }

  /** @brief Returns the canonical GridLock configuration directory (`--config-dir` > `GRIDLOCK_CONFIG_DIR` > `GRIDLOCK_TEST_CONFIG_DIR` > `~/.config/gridlock`). */
  static QString configDirectory() {
    if (!s_configDirOverride().isEmpty()) return s_configDirOverride();
    if (const QString envDir = qEnvironmentVariable("GRIDLOCK_CONFIG_DIR").trimmed(); !envDir.isEmpty()) {
      return QDir::cleanPath(QDir::isAbsolutePath(envDir) ? envDir : QDir::current().filePath(envDir));
    }
    if (const QString testDir = qEnvironmentVariable("GRIDLOCK_TEST_CONFIG_DIR").trimmed(); !testDir.isEmpty()) {
      return QDir::cleanPath(testDir);
    }
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    return (base.isEmpty() ? (QDir::homePath() + QStringLiteral("/.config")) : base) + QStringLiteral("/gridlock");
  }
  /** @brief Returns the XDG state directory (`<override>/state` when isolated, else `$XDG_STATE_HOME/gridlock` or `~/.local/state/gridlock`). */
  static QString stateDirectory();
  /** @brief Returns the XDG cache directory (`<override>/cache` when isolated, else `$XDG_CACHE_HOME/gridlock` or `~/.cache/gridlock`). */
  static QString cacheDirectory();
  /** @brief Returns the runtime state TOML path (`<stateDirectory>/state.toml`). */
  static QString stateFilePath();
  /** @brief Returns the regenerable plugin metadata cache JSON path (`<cacheDirectory>/plugin_cache.json`). */
  static QString pluginCachePath();
  /// @brief Returns mutable reference to the process-wide `--config-dir` path override.
  static QString& s_configDirOverride() { static QString p; return p; }
  /// @brief Returns the canonical INI path for debugger preferences (`debugger.conf`).
  static QString debuggerSettingsPath() { return configDirectory() + QStringLiteral("/debugger.conf"); }
  /// @brief Returns the active global `config.toml` file path.
  QString configFilePath() const { return m_globalConfigPath; }
  /// @brief Ensures `<configDirectory>/config.toml` exists (writing a clean commented template only if missing) and returns its path.
  QString ensureGlobalConfigFile();
  /// @brief Returns `<workspace>/.gridlock/settings.toml` if active without `workspace.toml`, else `<workspace>/.gridlock/workspace.toml`.
  QString activeWorkspaceConfigPath(const QString& workspaceDir = {}) const;
  /// @brief Ensures the active workspace config TOML exists (writing a clean commented template only if missing) and returns its path.
  QString ensureWorkspaceConfigFile(const QString& workspaceDir = {});
  /// @brief Parses global `config.toml` into a staging table, preserving last known-good state on error and applying hot-reloadable keys on success.
  ConfigReloadResult reloadGlobalConfigStaged(const QString& filePathOverride = {});
  /// @brief Parses workspace TOML into a staging table, preserving last known-good state on error and refreshing live listeners on success.
  ConfigReloadResult reloadWorkspaceConfigStaged(const QString& filePath = {});
  /// @brief Records the SHA-256 hash of an internal config write so `ConfigAutoReloader` suppresses redundant reload loops.
  static void recordInternalConfigWrite(const QString& filePath, const QByteArray& payload);
  /// @brief Returns the last SHA-256 hash written internally by GridLock for @p filePath (empty if none).
  static QByteArray lastInternalWriteHash(const QString& filePath);

  /// @brief Returns deduplicated existing recent session/workspace paths (most recent first, max 10).
  QStringList recentSessions() const;
  /// @brief Records `path` at index 0 of `recent_sessions` in `state.toml` and flushes immediately.
  /// @param path Session or workspace directory path to record.
  void recordRecentSession(const QString& path);
  /// @brief Clears all persisted recent session entries from `state.toml` and INI settings.
  void clearRecentSessions();

  /// @brief Returns the persistent GDB console command history file path.
  QString gdbHistoryFilePath() const { return resolveGdbHistoryFilePath(); }
  /// @brief Overrides the GDB console history path for isolated tests (empty restores default).
  /// @param path Custom history file path, or empty string to restore default.
  void setGdbHistoryFilePathOverride(const QString& path) { s_gdbHistoryPathOverride() = path; }
  /// @brief Resolves the active GDB history file path without constructing `ConfigManager::instance()`.
  /// @returns Resolved filesystem path to the GDB command history file under `stateDirectory()`.
  static QString resolveGdbHistoryFilePath();
  /// @brief Returns mutable reference to the test-only GDB history path override.
  static QString& s_gdbHistoryPathOverride() { static QString p; return p; }

  /** @brief Returns all layout profiles (seeding built-in Source/Debug/Binary if missing). */
  QVector<LayoutProfile> layoutProfiles() const;
  /** @brief Returns the active layout profile id (default: `"source"`). */
  QString activeLayoutProfileId() const;
  /** @brief Sets and persists the active layout profile id. */
  bool setActiveLayoutProfile(const QString& id);
  /** @brief Adds a new custom layout profile; returns its id or empty if invalid/duplicate. */
  QString addLayoutProfile(const QString& name,
                           const QString& windowStateBase64 = {},
                           const QStringList& visibleDocks = {});
  /** @brief Updates the saved Qt window state (preserving existing state when empty) and visible dock list. */
  bool updateLayoutProfileState(const QString& id,
                                const QString& windowStateBase64,
                                const QStringList& visibleDocks = {});
  /** @brief Explicitly clears the saved Qt window state of an existing layout profile. */
  bool clearLayoutProfileWindowState(const QString& id);
  /** @brief Renames an existing layout profile (rejects empty or duplicate names). */
  bool renameLayoutProfile(const QString& id, const QString& newName);
  /** @brief Deletes a custom layout profile (protects built-in profiles and falls back to `"source"`). */
  bool deleteLayoutProfile(const QString& id);
  /** @brief Resets built-in Source, Debug, and Binary profiles to factory defaults. */
  void resetBuiltInLayoutProfiles();

  /** @brief Registers a `QPointer`-guarded listener invoked whenever `hpc/enable_slurm_menu` changes. */
  void registerSlurmMenuVisibilityListener(QObject* context, std::function<void(bool)> callback);

  /** @brief Flushes the in-memory global TOML table to `m_globalConfigPath`. */
  void saveGlobalConfig();
  /** @brief Loads runtime state (`recent_sessions`, `user_gutter_width_px`, layout states) from `stateFilePath()`. */
  void loadState();
  /** @brief Atomically flushes runtime state to `stateFilePath()`. */
  void saveState();

 private:
  ConfigManager();
  ~ConfigManager();

  ConfigManager(const ConfigManager&) = delete;
  ConfigManager& operator=(const ConfigManager&) = delete;

  void ensureDebuggerIniCacheFresh() const;
  void notifyWorkspaceTrustListeners(const QString& canonicalWorkspacePath, bool trusted);

  std::unique_ptr<ConfigTomlState> m_tomlState; ///< Opaque in-memory representation of global `config.toml` and `state.toml`.
  mutable QString m_cachedDebuggerIniPath;
  mutable qint64 m_cachedDebuggerIniMtimeMs = -2;
  mutable qint64 m_cachedDebuggerIniSize = -1;
  mutable int m_cachedGutterMinPx = -1;
  mutable int m_cachedGutterMaxPx = -1;
  mutable int m_cachedInlineVarValues = -1;
  mutable int m_cachedInlayHints = -1;
  mutable int m_cachedSemanticHl = -1;
  QString m_workspacePath;    ///< Active project workspace root directory.
  QString m_globalConfigPath; ///< Absolute path to the active `config.toml` file.
  QString m_stateFilePath;    ///< Absolute path to the active `state.toml` file.
  QString m_debuggerEngine = QStringLiteral("gdb"); ///< Active local debugger backend engine identifier.
  mutable QHash<QString, QString> m_targetProgramArgs; ///< In-memory per-target CLI arguments for standalone binaries.
  std::vector<std::pair<QPointer<QObject>, std::function<void(const QStringList&)>>> m_toolbarLayoutListeners; ///< Live toolbar layout observers.
  std::vector<std::pair<QPointer<QObject>, std::function<void()>>> m_executionToolbarStyleListeners; ///< Live execution toolbar label/size observers.
  std::vector<std::pair<QPointer<QObject>, std::function<void(const QString&)>>> m_searchPopupSizeListeners; ///< Live Search Everywhere size observers.
  std::vector<std::pair<QPointer<QObject>, std::function<void(bool)>>> m_menuBarWindowControlsListeners; ///< Live menu-bar window controls visibility observers.
  std::vector<std::pair<QPointer<QObject>, std::function<void(bool)>>> m_slurmMenuVisibilityListeners; ///< Live File-menu Submit Slurm Job visibility observers.
  std::vector<std::pair<QPointer<QObject>, std::function<void(bool)>>> m_inlayHintsListeners; ///< Live LSP inlay-hints visibility observers.
  std::vector<std::pair<QPointer<QObject>, std::function<void(bool)>>> m_semanticHighlightingListeners; ///< Live LSP semantic-highlighting & inactive-dimming observers.
  std::vector<std::pair<QPointer<QObject>, std::function<void(const TreeSitterConfig&)>>> m_treeSitterConfigListeners; ///< Live `[treesitter]` configuration observers.
  std::vector<std::pair<QPointer<QObject>, std::function<void(bool)>>> m_gitBlameGutterListeners; ///< Live multi-pane Git Blame gutter visibility observers.
  std::vector<std::pair<QPointer<QObject>, std::function<void(bool)>>> m_minimapEnabledListeners; ///< Live code minimap master-gate observers.
  std::vector<std::pair<QPointer<QObject>, std::function<void(bool)>>> m_minimapVisibleListeners; ///< Live code minimap visibility toggle observers.
  std::vector<std::pair<QPointer<QObject>, std::function<void(MinimapScrollbarMode)>>> m_minimapScrollbarModeListeners; ///< Live minimap/scrollbar coexistence mode observers.
  std::vector<std::pair<QPointer<QObject>, std::function<void(docs::DocsManualProvider)>>> m_docsManualProviderListeners; ///< Live man/tldr documentation source observers.
  std::vector<std::pair<QPointer<QObject>, std::function<void(bool)>>> m_relativeLineNumbersListeners; ///< Live hybrid relative line number observers.
  std::vector<std::pair<QPointer<QObject>, std::function<void(bool)>>> m_rainbowBracketsListeners; ///< Live Rainbow Brackets depth coloring observers.
  std::vector<std::pair<QPointer<QObject>, std::function<void(bool)>>> m_dataDocHighlightingListeners; ///< Live TOML/YAML/Markdown/CSV highlighting observers.
  std::vector<std::pair<QPointer<QObject>, std::function<void(bool)>>> m_showWhitespaceListeners; ///< Live editor whitespace glyph visibility observers.
  std::vector<std::pair<QPointer<QObject>, std::function<void(CompletionPreviewMode)>>> m_completionPreviewModeListeners; ///< Live completion documentation preview mode observers.
  std::vector<std::pair<QPointer<QObject>, std::function<void(const QString&, bool)>>> m_workspaceTrustListeners; ///< Live workspace trust grant/revoke observers.

  static constexpr const char* kOrg = "gridlock"; ///< QSettings organization identifier.
  static constexpr const char* kApp = "debugger"; ///< QSettings application identifier.
};

}  // namespace gridlock::core