/**
 * @file ConfigManager.cpp
 * @brief Core ConfigManager singleton lifecycle, QSettings-backed PODs, and live editor/shortcut preferences.
 *
 * Implements singleton initialization, active workspace switching, QSettings-backed
 * DebuggerSettings, HpcSettings, SshSettings, SlurmSettings, docset/dialog path
 * helpers, live editor highlight/treemap toggles, and custom keybinding overrides.
 */

#include "ConfigManager.hpp"
#include "ConfigTomlState.hpp"
#include "../utils/GridlockLog.hpp"
#include "../utils/SourcePathMapper.hpp"

#include <memory>
#include <sstream>
#include <string>

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QSaveFile>
#include <QSettings>
#include <QStringList>
#include <QTemporaryDir>
#include <algorithm>
#include <utility>

namespace gridlock::core {

/** @brief Initializes the singleton with the current working directory and loads `config.toml`. */
ConfigManager::ConfigManager() : m_tomlState(std::make_unique<ConfigTomlState>()) {
  const QString appName = QCoreApplication::applicationName();
  if (!hasConfigDirectoryOverride() &&
      (appName.endsWith(QStringLiteral("_tests")) || appName.startsWith(QStringLiteral("test_")))) {
    static QTemporaryDir s_testCfgDir;
    if (s_testCfgDir.isValid()) {
      qputenv("GRIDLOCK_TEST_CONFIG_DIR", s_testCfgDir.path().toUtf8());
      QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, s_testCfgDir.path());
      QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, s_testCfgDir.path());
    }
  }
  m_workspacePath = QDir::currentPath();
  m_debuggerEngine.clear();
  loadConfig();
  if (!gridlock::core::log::hasRuntimeLogLevelOverride()) {
    (void)gridlock::core::log::setLogLevel(terminalLogLevel());
  }
}

ConfigManager::~ConfigManager() = default;

/** @brief Updates the active workspace root directory used for `.gridlock/` TOML files. */
void ConfigManager::setWorkspace(const QString& path) {
  m_workspacePath = path;
  m_debuggerEngine.clear();
}

// ─── Debugger settings (QSettings-backed, seeded from TOML) ──────────────────

namespace {

/** @brief Returns true when @p path points to a deleted ephemeral `ui_tests` temporary directory. */
bool isStaleEphemeralTestGdbPath(const QString& path) {
  const QString trimmed = path.trimmed();
  if (trimmed.isEmpty()) return false;
  const QString tempPrefix = QDir::cleanPath(QDir::tempPath()) + QStringLiteral("/gridlock_ui_tests-");
  const bool looksEphemeral = trimmed.startsWith(QStringLiteral("/tmp/gridlock_ui_tests-")) ||
                              trimmed.startsWith(tempPrefix);
  return looksEphemeral && !QFileInfo::exists(trimmed);
}

}  // namespace

/** @brief Retrieves local MPI and GDB execution settings from QSettings. */
DebuggerSettings ConfigManager::debuggerSettings() const {
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);

  const int tomlRanks = m_tomlState->config["debugger"]["default_ranks"].value_or(2);
  const QString tomlGdb = QString::fromStdString(
      m_tomlState->config["debugger"]["gdb_path"].value_or("gdb"));
  const QString tomlMpiArgs = QString::fromStdString(
      m_tomlState->config["debugger"]["mpi_launch_args"].value_or("--oversubscribe"));

  DebuggerSettings ds;
  ds.gdbPath = s.value("debugger/gdb_path", tomlGdb).toString();
  if (isStaleEphemeralTestGdbPath(ds.gdbPath)) {
    ds.gdbPath = QStringLiteral("gdb");
  }
  ds.mpiExecutable = s.value("debugger/mpi_executable", "mpiexec").toString();
  ds.mpiArgs = s.value("debugger/mpi_args", tomlMpiArgs).toString();
  ds.defaultRanks = s.value("debugger/default_ranks", tomlRanks).toInt();
  ds.trapFpe = s.value("debugger/trap_fpe", false).toBool();
  ds.trapFpInvalid = s.value("debugger/trap_fp_invalid", true).toBool();
  ds.trapFpDivByZero = s.value("debugger/trap_fp_divbyzero", true).toBool();
  ds.trapFpOverflow = s.value("debugger/trap_fp_overflow", true).toBool();
  ds.trapFpUnderflow = s.value("debugger/trap_fp_underflow", false).toBool();
  ds.loadUserGdbInit = s.value("debugger/load_user_gdbinit", false).toBool();
  ds.mpiLauncherFamily = s.value("debugger/mpi_launcher_family", "auto").toString().trimmed().toLower();
  if (ds.mpiLauncherFamily.isEmpty()) ds.mpiLauncherFamily = QStringLiteral("auto");
  ds.mcpSseEnabled = s.value("debugger/mcp_sse_enabled", false).toBool();
  ds.mcpSsePort = std::clamp(s.value("debugger/mcp_sse_port", 7331).toInt(), 1024, 65535);
  ds.mcpAllowWriteTools = s.value("debugger/mcp_allow_write_tools", false).toBool();

  if (ds.defaultRanks < 1) {
    ds.defaultRanks = 1;
  }
  ds.sourceSubstitutions = sourceSubstitutions();
  return ds;
}

/** @brief Persists local MPI and GDB execution settings to QSettings. */
void ConfigManager::saveDebuggerSettings(const DebuggerSettings& ds) {
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue("debugger/gdb_path", ds.gdbPath);
  s.setValue("debugger/mpi_executable", ds.mpiExecutable);
  s.setValue("debugger/mpi_args", ds.mpiArgs);
  s.setValue("debugger/default_ranks", (std::max)(1, ds.defaultRanks));
  s.setValue("debugger/trap_fpe", ds.trapFpe);
  s.setValue("debugger/trap_fp_invalid", ds.trapFpInvalid);
  s.setValue("debugger/trap_fp_divbyzero", ds.trapFpDivByZero);
  s.setValue("debugger/trap_fp_overflow", ds.trapFpOverflow);
  s.setValue("debugger/trap_fp_underflow", ds.trapFpUnderflow);
  s.setValue("debugger/load_user_gdbinit", ds.loadUserGdbInit);
  s.setValue("debugger/mpi_launcher_family",
             ds.mpiLauncherFamily.trimmed().isEmpty() ? QStringLiteral("auto") : ds.mpiLauncherFamily.trimmed().toLower());
  s.setValue("debugger/mcp_sse_enabled", ds.mcpSseEnabled);
  s.setValue("debugger/mcp_sse_port", std::clamp(ds.mcpSsePort, 1024, 65535));
  s.setValue("debugger/mcp_allow_write_tools", ds.mcpAllowWriteTools);
  s.sync();
  saveSourceSubstitutions(ds.sourceSubstitutions);
}

std::vector<std::pair<QString, QString>> ConfigManager::sourceSubstitutions() const {
  std::vector<std::pair<QString, QString>> out;
  if (!m_workspacePath.isEmpty()) {
    const QString workspaceFile = QDir(m_workspacePath).filePath(QStringLiteral(".gridlock/workspace.toml"));
    if (QFileInfo::exists(workspaceFile)) {
      try {
        const toml::table tbl = toml::parse_file(workspaceFile.toStdString());
        if (const auto* dbgTbl = tbl["debugger"].as_table()) {
          if (const auto* mapTbl = dbgTbl->get("source_map") ? dbgTbl->get("source_map")->as_table() : nullptr) {
            for (const auto& [k, v] : *mapTbl) {
              if (!v.is_string()) continue;
              const QString from = utils::SourcePathMapper::normalizePrefix(QString::fromStdString(std::string(k.str())));
              const QString to = utils::SourcePathMapper::normalizePrefix(QString::fromStdString(std::string(v.as_string()->get())));
              if (!from.isEmpty() && !to.isEmpty()) {
                out.emplace_back(from, to);
              }
            }
            return out;
          }
        }
      } catch (...) {
      }
    }
  }

  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  const int n = s.beginReadArray(QStringLiteral("debugger/source_map"));
  for (int i = 0; i < n; ++i) {
    s.setArrayIndex(i);
    const QString from = utils::SourcePathMapper::normalizePrefix(s.value(QStringLiteral("from")).toString());
    const QString to = utils::SourcePathMapper::normalizePrefix(s.value(QStringLiteral("to")).toString());
    if (!from.isEmpty() && !to.isEmpty()) {
      out.emplace_back(from, to);
    }
  }
  s.endArray();
  return out;
}

namespace detail {
bool loadTomlForUpdate(const QString& filePath, toml::table& outTbl);
bool writeTomlAtomically(const QString& filePath, const toml::table& tbl);
}  // namespace detail

void ConfigManager::saveSourceSubstitutions(const std::vector<std::pair<QString, QString>>& rules) {
  std::vector<std::pair<QString, QString>> cleaned;
  cleaned.reserve(rules.size());
  for (const auto& [rawFrom, rawTo] : rules) {
    const QString from = utils::SourcePathMapper::normalizePrefix(rawFrom);
    const QString to = utils::SourcePathMapper::normalizePrefix(rawTo);
    if (!from.isEmpty() && !to.isEmpty()) {
      cleaned.emplace_back(from, to);
    }
  }

  if (!m_workspacePath.isEmpty()) {
    QDir dir(m_workspacePath);
    QDir().mkpath(dir.filePath(QStringLiteral(".gridlock")));
    const QString workspaceFile = dir.filePath(QStringLiteral(".gridlock/workspace.toml"));

    toml::table tbl;
    if (!detail::loadTomlForUpdate(workspaceFile, tbl)) {
      return;
    }

    toml::table dbgTbl;
    if (const auto* existingDbg = tbl["debugger"].as_table()) {
      dbgTbl = *existingDbg;
    }
    toml::table mapTbl;
    for (const auto& [from, to] : cleaned) {
      mapTbl.insert_or_assign(from.toStdString(), to.toStdString());
    }
    dbgTbl.insert_or_assign("source_map", std::move(mapTbl));
    tbl.insert_or_assign("debugger", std::move(dbgTbl));
    (void)detail::writeTomlAtomically(workspaceFile, tbl);
    return;
  }

  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.remove(QStringLiteral("debugger/source_map"));
  s.beginWriteArray(QStringLiteral("debugger/source_map"));
  for (int i = 0; i < static_cast<int>(cleaned.size()); ++i) {
    s.setArrayIndex(i);
    s.setValue(QStringLiteral("from"), cleaned[static_cast<size_t>(i)].first);
    s.setValue(QStringLiteral("to"), cleaned[static_cast<size_t>(i)].second);
  }
  s.endArray();
  s.sync();
}

// ─── HPC settings ────────────────────────────────────────────────────────────

/** @brief Retrieves HPC cluster hostfile, environment, and affinity settings. */
HpcSettings ConfigManager::hpcSettings() const {
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  HpcSettings hs;
  hs.hostsFile = s.value("hpc/hosts_file", "").toString();
  hs.envVars = s.value("hpc/env_vars", "").toString();
  hs.strictAffinity = s.value("hpc/strict_affinity", false).toBool();
  hs.enableSlurmMenu = s.value("hpc/enable_slurm_menu", false).toBool();
  hs.baseGdbserverPort = std::clamp(s.value("hpc/base_gdbserver_port", 2345).toInt(), 1024, 65000);
  hs.attachRetryTimeout = std::chrono::seconds(std::clamp(s.value("hpc/attach_retry_timeout_sec", 15).toInt(), 2, 120));
  return hs;
}

/** @brief Persists HPC cluster hostfile, environment, affinity, and remote attach settings. */
void ConfigManager::saveHpcSettings(const HpcSettings& hs) {
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue("hpc/hosts_file", hs.hostsFile);
  s.setValue("hpc/env_vars", hs.envVars);
  s.setValue("hpc/strict_affinity", hs.strictAffinity);
  s.setValue("hpc/enable_slurm_menu", hs.enableSlurmMenu);
  s.setValue("hpc/base_gdbserver_port", std::clamp(hs.baseGdbserverPort, 1024, 65000));
  s.setValue("hpc/attach_retry_timeout_sec",
             static_cast<int>(std::clamp(hs.attachRetryTimeout, std::chrono::seconds(2), std::chrono::seconds(120)) /
                              std::chrono::seconds(1)));
  s.sync();
  m_slurmMenuVisibilityListeners.erase(
      std::remove_if(m_slurmMenuVisibilityListeners.begin(), m_slurmMenuVisibilityListeners.end(),
                     [](const auto& entry) { return entry.first.isNull(); }),
      m_slurmMenuVisibilityListeners.end());
  const auto snapshot = m_slurmMenuVisibilityListeners;
  for (const auto& [guard, cb] : snapshot) {
    if (!guard.isNull() && cb) cb(hs.enableSlurmMenu);
  }
}

// ─── SSH settings ────────────────────────────────────────────────────────────

/** @brief Retrieves remote cluster SSH login node settings from QSettings. */
SshSettings ConfigManager::sshSettings() const {
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  SshSettings ss;
  ss.host = s.value("ssh/host", "").toString();
  ss.user = s.value("ssh/user", "").toString();
  ss.keyPath = s.value("ssh/key_path", "").toString();
  return ss;
}

/** @brief Persists remote cluster SSH login node settings to QSettings. */
void ConfigManager::saveSshSettings(const SshSettings& ss) {
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue("ssh/host", ss.host);
  s.setValue("ssh/user", ss.user);
  s.setValue("ssh/key_path", ss.keyPath);
  s.sync();
}

// ─── SLURM / Spack settings ─────────────────────────────────────────────────

/** @brief Retrieves SLURM batch allocation, tool paths, and remote Spack root settings. */
SlurmSettings ConfigManager::slurmSettings() const {
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  SlurmSettings sl;
  sl.scriptTemplate = s.value("slurm/script_template", "").toString();
  sl.partition = s.value("slurm/partition", "batch").toString();
  sl.nodes = (std::max)(1, s.value("slurm/nodes", 1).toInt());
  sl.tasksPerNode = (std::max)(1, s.value("slurm/tasks_per_node", 4).toInt());
  sl.requestGpus = s.value("slurm/request_gpus", false).toBool();
  sl.gpusPerNode = (std::max)(1, s.value("slurm/gpus_per_node", 1).toInt());
  sl.spackRoot = s.value("slurm/spack_root", "/opt/spack").toString();
  sl.jobName = s.value("slurm/job_name", "gridlock_debug").toString();
  sl.account = s.value("slurm/account", "").toString();
  sl.qos = s.value("slurm/qos", "(default)").toString();
  sl.wallTime = s.value("slurm/wall_time", "01:00:00").toString();
  sl.cpusPerTask = (std::max)(1, s.value("slurm/cpus_per_task", 1).toInt());
  sl.memory = s.value("slurm/memory", "").toString();
  sl.gpuType = s.value("slurm/gpu_type", "").toString();
  sl.constraint = s.value("slurm/constraint", "").toString();
  sl.mpiLauncher = s.value("slurm/mpi_launcher", "srun").toString();
  sl.modules = s.value("slurm/modules", "").toString();
  sl.outputLog = s.value("slurm/output_log", "gridlock_%j.log").toString();
  sl.errorLog = s.value("slurm/error_log", "").toString();
  sl.mailType = s.value("slurm/mail_type", "NONE").toString();
  sl.mailUser = s.value("slurm/mail_user", "").toString();
  sl.scriptPath = s.value("slurm/script_path", "").toString();
  sl.sbatchPath = s.value("slurm/sbatch_path", "sbatch").toString();
  sl.squeuePath = s.value("slurm/squeue_path", "squeue").toString();
  sl.scontrolPath = s.value("slurm/scontrol_path", "scontrol").toString();
  return sl;
}

/** @brief Persists SLURM batch allocation, tool paths, and remote Spack root settings. */
void ConfigManager::saveSlurmSettings(const SlurmSettings& sl) {
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue("slurm/script_template", sl.scriptTemplate);
  s.setValue("slurm/partition", sl.partition);
  s.setValue("slurm/nodes", (std::max)(1, sl.nodes));
  s.setValue("slurm/tasks_per_node", (std::max)(1, sl.tasksPerNode));
  s.setValue("slurm/request_gpus", sl.requestGpus);
  s.setValue("slurm/gpus_per_node", (std::max)(1, sl.gpusPerNode));
  s.setValue("slurm/spack_root", sl.spackRoot);
  s.setValue("slurm/job_name", sl.jobName);
  s.setValue("slurm/account", sl.account);
  s.setValue("slurm/qos", sl.qos);
  s.setValue("slurm/wall_time", sl.wallTime);
  s.setValue("slurm/cpus_per_task", (std::max)(1, sl.cpusPerTask));
  s.setValue("slurm/memory", sl.memory);
  s.setValue("slurm/gpu_type", sl.gpuType);
  s.setValue("slurm/constraint", sl.constraint);
  s.setValue("slurm/mpi_launcher", sl.mpiLauncher);
  s.setValue("slurm/modules", sl.modules);
  s.setValue("slurm/output_log", sl.outputLog);
  s.setValue("slurm/error_log", sl.errorLog);
  s.setValue("slurm/mail_type", sl.mailType);
  s.setValue("slurm/mail_user", sl.mailUser);
  s.setValue("slurm/script_path", sl.scriptPath);
  s.setValue("slurm/sbatch_path", sl.sbatchPath.trimmed().isEmpty() ? QStringLiteral("sbatch") : sl.sbatchPath.trimmed());
  s.setValue("slurm/squeue_path", sl.squeuePath.trimmed().isEmpty() ? QStringLiteral("squeue") : sl.squeuePath.trimmed());
  s.setValue("slurm/scontrol_path", sl.scontrolPath.trimmed().isEmpty() ? QStringLiteral("scontrol") : sl.scontrolPath.trimmed());
  s.sync();
}

// ─── Convenience shims & dialog/docset directories ──────────────────────────

/** @brief Returns the configured default MPI rank count. */
int ConfigManager::defaultRanks() const { return debuggerSettings().defaultRanks; }

/** @brief Returns the active project's custom GDB path or global debugger GDB path. */
QString ConfigManager::gdbPath() const {
  const QString projGdb = QString::fromStdString(loadProjectSettings().customGdbPath).trimmed();
  if (!projGdb.isEmpty() && projGdb != QLatin1String("gdb") && !isStaleEphemeralTestGdbPath(projGdb)) {
    return projGdb;
  }
  const QString dsGdb = debuggerSettings().gdbPath.trimmed();
  if (!dsGdb.isEmpty() && !isStaleEphemeralTestGdbPath(dsGdb)) return dsGdb;
  return QStringLiteral("gdb");
}

/** @brief Returns the configured MPI launcher executable name. */
QString ConfigManager::mpiExecutable() const { return debuggerSettings().mpiExecutable; }

/** @brief Returns the configured MPI launcher CLI arguments. */
QString ConfigManager::mpiArgs() const { return debuggerSettings().mpiArgs; }

/** @brief Returns the last directory visited by a file-open dialog. */
QString ConfigManager::lastOpenDir() const {
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  return s.value("ui/last_open_dir", QDir::currentPath()).toString();
}

/** @brief Saves the last directory visited by a file-open dialog. */
void ConfigManager::setLastOpenDir(const QString& path) {
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue("ui/last_open_dir", path);
  s.sync();
}

/** @brief Returns the configured Zeal/Dash docset directory path. */
QString ConfigManager::docsetDirectory() const {
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  return s.value("docsets/directory", "").toString();
}

/** @brief Saves the configured Zeal/Dash docset directory path. */
void ConfigManager::setDocsetDirectory(const QString& path) {
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue("docsets/directory", path);
  s.sync();
}

// ─── Live editor, visualization, and shortcut preferences ───────────────────

/** @brief Returns whether nested Rainbow Brackets depth coloring is enabled (default: true). */
bool ConfigManager::rainbowBracketsEnabled() const {
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editing/rainbow_brackets"))) return s.value(QStringLiteral("editing/rainbow_brackets"), true).toBool();
  if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* hl = (*ed)["highlighting"].as_table()) {
      if (const auto* v = hl->get("rainbow_brackets"); v && v->is_boolean()) return v->as_boolean()->get();
    }
  }
  return true;
}

/** @brief Returns whether TOML, YAML, Markdown, and CSV syntax highlighting is enabled (default: true). */
bool ConfigManager::dataDocHighlightingEnabled() const {
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editing/data_doc_highlighting"))) return s.value(QStringLiteral("editing/data_doc_highlighting"), true).toBool();
  if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* hl = (*ed)["highlighting"].as_table()) {
      if (const auto* v = hl->get("data_doc"); v && v->is_boolean()) return v->as_boolean()->get();
    }
  }
  return true;
}

/** @brief Sets and persists Rainbow Brackets enabled state and broadcasts a live editor rehighlight property. */
void ConfigManager::setRainbowBracketsEnabled(bool enabled) {
  detail::ensureChildTable(detail::ensureChildTable(m_tomlState->config, "editor"), "highlighting")
      .insert_or_assign("rainbow_brackets", enabled);
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat); s.setValue(QStringLiteral("editing/rainbow_brackets"), enabled); s.sync();
  if (auto* app = QCoreApplication::instance()) {
    app->setProperty("gridlock_rainbow_brackets", enabled);
    app->setProperty("gridlock_editor_highlight_rev", app->property("gridlock_editor_highlight_rev").toInt() + 1);
  }
  for (const auto& [ctx, cb] : m_rainbowBracketsListeners) {
    if (ctx && cb) cb(enabled);
  }
}

void ConfigManager::registerRainbowBracketsListener(QObject* context, std::function<void(bool)> callback) {
  if (!context || !callback) return;
  m_rainbowBracketsListeners.erase(
      std::remove_if(m_rainbowBracketsListeners.begin(), m_rainbowBracketsListeners.end(),
                     [](const auto& entry) { return entry.first.isNull(); }),
      m_rainbowBracketsListeners.end());
  m_rainbowBracketsListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

/** @brief Sets and persists TOML/YAML/Markdown/CSV syntax highlighting and broadcasts a live editor rehighlight property. */
void ConfigManager::setDataDocHighlightingEnabled(bool enabled) {
  detail::ensureChildTable(detail::ensureChildTable(m_tomlState->config, "editor"), "highlighting")
      .insert_or_assign("data_doc", enabled);
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat); s.setValue(QStringLiteral("editing/data_doc_highlighting"), enabled); s.sync();
  if (auto* app = QCoreApplication::instance()) {
    app->setProperty("gridlock_data_doc_highlighting", enabled);
    app->setProperty("gridlock_editor_highlight_rev", app->property("gridlock_editor_highlight_rev").toInt() + 1);
  }
  for (const auto& [ctx, cb] : m_dataDocHighlightingListeners) {
    if (ctx && cb) cb(enabled);
  }
}

void ConfigManager::registerDataDocHighlightingListener(QObject* context, std::function<void(bool)> callback) {
  if (!context || !callback) return;
  m_dataDocHighlightingListeners.erase(
      std::remove_if(m_dataDocHighlightingListeners.begin(), m_dataDocHighlightingListeners.end(),
                     [](const auto& entry) { return entry.first.isNull(); }),
      m_dataDocHighlightingListeners.end());
  m_dataDocHighlightingListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

/** @brief Returns whether invisible whitespace glyphs are rendered in source editors (default: false). */
bool ConfigManager::showWhitespaceEnabled() const {
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editing/show_whitespace"))) {
    return s.value(QStringLiteral("editing/show_whitespace"), false).toBool();
  }
  if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* v = ed->get("show_whitespace"); v && v->is_boolean()) return v->as_boolean()->get();
  }
  return false;
}

/** @brief Sets and persists whitespace glyph rendering and broadcasts live editor refresh. */
void ConfigManager::setShowWhitespaceEnabled(bool enabled) {
  detail::ensureChildTable(m_tomlState->config, "editor").insert_or_assign("show_whitespace", enabled);
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("editing/show_whitespace"), enabled);
  s.sync();
  if (auto* app = QCoreApplication::instance()) {
    app->setProperty("gridlock_show_whitespace", enabled);
  }
  for (const auto& [ctx, cb] : m_showWhitespaceListeners) {
    if (ctx && cb) cb(enabled);
  }
}

void ConfigManager::registerShowWhitespaceListener(QObject* context, std::function<void(bool)> callback) {
  if (!context || !callback) return;
  m_showWhitespaceListeners.erase(
      std::remove_if(m_showWhitespaceListeners.begin(), m_showWhitespaceListeners.end(),
                     [](const auto& entry) { return entry.first.isNull(); }),
      m_showWhitespaceListeners.end());
  m_showWhitespaceListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

/** @brief Returns whether inline variable ghost values are shown when paused (default: true). */
bool ConfigManager::inlineVariableValuesEnabled() const {
  ensureDebuggerIniCacheFresh();
  if (m_cachedInlineVarValues >= 0) return m_cachedInlineVarValues != 0;
  bool val = true;
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editor/inline_variable_values"))) {
    val = s.value(QStringLiteral("editor/inline_variable_values"), true).toBool();
  } else if (auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* hl = (*ed)["highlighting"].as_table(); hl && hl->get("inline_variable_values") && hl->get("inline_variable_values")->is_boolean()) {
      val = hl->get("inline_variable_values")->as_boolean()->get();
    }
  }
  m_cachedInlineVarValues = val ? 1 : 0;
  return val;
}

bool ConfigManager::inlayHintsEnabled() const {
  ensureDebuggerIniCacheFresh();
  if (m_cachedInlayHints >= 0) return m_cachedInlayHints != 0;
  bool val = true;
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editor.inlay_hints"))) {
    val = s.value(QStringLiteral("editor.inlay_hints"), true).toBool();
  } else if (s.contains(QStringLiteral("editor/inlay_hints"))) {
    val = s.value(QStringLiteral("editor/inlay_hints"), true).toBool();
  } else if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* ih = (*ed)["inlay_hints"].as_table(); ih && ih->get("enabled") && ih->get("enabled")->is_boolean()) {
      val = ih->get("enabled")->as_boolean()->get();
    }
  }
  m_cachedInlayHints = val ? 1 : 0;
  return val;
}

void ConfigManager::setInlayHintsEnabled(bool enabled) {
  auto& ed = detail::ensureChildTable(m_tomlState->config, "editor");
  if (ed.contains("inlay_hints") && !ed["inlay_hints"].is_table()) ed.erase("inlay_hints");
  detail::ensureChildTable(ed, "inlay_hints").insert_or_assign("enabled", enabled);
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("editor.inlay_hints"), enabled);
  s.setValue(QStringLiteral("editor/inlay_hints"), enabled);
  s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
  m_cachedInlayHints = enabled ? 1 : 0;
  const auto snap = m_inlayHintsListeners;
  for (const auto& [ctx, cb] : snap) {
    if (ctx && cb) cb(enabled);
  }
}

bool ConfigManager::hideInlayHintsInZenMode() const {
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editor/hide_inlay_hints_in_zen_mode"))) {
    return s.value(QStringLiteral("editor/hide_inlay_hints_in_zen_mode"), true).toBool();
  }
  if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* ih = (*ed)["inlay_hints"].as_table(); ih && ih->get("hide_in_zen_mode") && ih->get("hide_in_zen_mode")->is_boolean()) {
      return ih->get("hide_in_zen_mode")->as_boolean()->get();
    }
  }
  return true;
}

void ConfigManager::setHideInlayHintsInZenMode(bool enabled) {
  auto& ed = detail::ensureChildTable(m_tomlState->config, "editor");
  if (ed.contains("inlay_hints") && !ed["inlay_hints"].is_table()) ed.erase("inlay_hints");
  detail::ensureChildTable(ed, "inlay_hints").insert_or_assign("hide_in_zen_mode", enabled);
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("editor/hide_inlay_hints_in_zen_mode"), enabled);
  s.sync();
}

void ConfigManager::registerInlayHintsListener(QObject* context, std::function<void(bool)> callback) {
  if (!context || !callback) return;
  m_inlayHintsListeners.erase(
      std::remove_if(m_inlayHintsListeners.begin(), m_inlayHintsListeners.end(),
                     [](const auto& entry) { return entry.first.isNull(); }),
      m_inlayHintsListeners.end());
  m_inlayHintsListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

void ConfigManager::registerGitBlameGutterListener(QObject* context,
                                                   std::function<void(bool)> callback) {
  if (!context || !callback) return;
  m_gitBlameGutterListeners.erase(
      std::remove_if(m_gitBlameGutterListeners.begin(), m_gitBlameGutterListeners.end(),
                     [](const auto& entry) { return entry.first.isNull(); }),
      m_gitBlameGutterListeners.end());
  m_gitBlameGutterListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

void ConfigManager::registerWorkspaceTrustListener(
    QObject* context, std::function<void(const QString&, bool)> callback) {
  if (!context || !callback) return;
  m_workspaceTrustListeners.erase(
      std::remove_if(m_workspaceTrustListeners.begin(), m_workspaceTrustListeners.end(),
                     [](const auto& entry) { return entry.first.isNull(); }),
      m_workspaceTrustListeners.end());
  m_workspaceTrustListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

void ConfigManager::notifyWorkspaceTrustListeners(const QString& canonicalWorkspacePath,
                                                  bool trusted) {
  m_workspaceTrustListeners.erase(
      std::remove_if(m_workspaceTrustListeners.begin(), m_workspaceTrustListeners.end(),
                     [](const auto& entry) { return entry.first.isNull(); }),
      m_workspaceTrustListeners.end());
  const auto snapshot = m_workspaceTrustListeners;
  for (const auto& entry : snapshot) {
    if (!entry.first.isNull() && entry.second) {
      entry.second(canonicalWorkspacePath, trusted);
    }
  }
}

bool ConfigManager::semanticHighlightingEnabled() const {
  ensureDebuggerIniCacheFresh();
  if (m_cachedSemanticHl >= 0) return m_cachedSemanticHl != 0;
  bool val = true;
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editor.semantic_highlighting"))) {
    val = s.value(QStringLiteral("editor.semantic_highlighting"), true).toBool();
  } else if (s.contains(QStringLiteral("editor/semantic_highlighting"))) {
    val = s.value(QStringLiteral("editor/semantic_highlighting"), true).toBool();
  } else if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* hl = (*ed)["highlighting"].as_table(); hl && hl->get("semantic") && hl->get("semantic")->is_boolean()) {
      val = hl->get("semantic")->as_boolean()->get();
    }
  }
  m_cachedSemanticHl = val ? 1 : 0;
  return val;
}

void ConfigManager::setSemanticHighlightingEnabled(bool enabled) {
  auto& ed = detail::ensureChildTable(m_tomlState->config, "editor");
  detail::ensureChildTable(ed, "highlighting").insert_or_assign("semantic", enabled);
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("editor.semantic_highlighting"), enabled);
  s.setValue(QStringLiteral("editor/semantic_highlighting"), enabled);
  s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
  m_cachedSemanticHl = enabled ? 1 : 0;
  const auto snap = m_semanticHighlightingListeners;
  for (const auto& [ctx, cb] : snap) {
    if (ctx && cb) cb(enabled);
  }
}

void ConfigManager::registerSemanticHighlightingListener(QObject* context,
                                                         std::function<void(bool)> callback) {
  if (!context || !callback) return;
  m_semanticHighlightingListeners.erase(
      std::remove_if(m_semanticHighlightingListeners.begin(),
                     m_semanticHighlightingListeners.end(),
                     [](const auto& entry) { return entry.first.isNull(); }),
      m_semanticHighlightingListeners.end());
  m_semanticHighlightingListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

QString ConfigManager::editorInputMode() const {
  if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (auto sv = (*ed)["input_mode"].value<std::string>()) {
      const QString norm = QString::fromStdString(*sv).trimmed().toLower();
      if (norm == QLatin1String("vim") || norm == QLatin1String("emacs") || norm == QLatin1String("default")) {
        return norm;
      }
    }
  }
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.value(QStringLiteral("editor.vim_mode"), s.value(QStringLiteral("editor/vim_mode"), false)).toBool()) {
    return QStringLiteral("vim");
  }
  if (s.value(QStringLiteral("editor.emacs_mode"), s.value(QStringLiteral("editor/emacs_mode"), false)).toBool()) {
    return QStringLiteral("emacs");
  }
  return QStringLiteral("default");
}

void ConfigManager::setEditorInputMode(const QString& mode) {
  const QString low = mode.trimmed().toLower();
  const QString norm = (low == QLatin1String("vim") || low == QLatin1String("emacs")) ? low : QStringLiteral("default");
  const bool vimOn = (norm == QLatin1String("vim"));
  const bool emacsOn = (norm == QLatin1String("emacs"));

  auto& ed = detail::ensureChildTable(m_tomlState->config, "editor");
  ed.insert_or_assign("input_mode", norm.toStdString());
  saveGlobalConfig();

  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("editor.vim_mode"), vimOn);
  s.setValue(QStringLiteral("editor/vim_mode"), vimOn);
  s.setValue(QStringLiteral("editor.emacs_mode"), emacsOn);
  s.setValue(QStringLiteral("editor/emacs_mode"), emacsOn);
  s.sync();

  if (auto* app = QCoreApplication::instance()) {
    app->setProperty("gridlock_vim_mode", vimOn);
    app->setProperty("gridlock_emacs_mode", emacsOn);
    app->setProperty("gridlock_vim_mode_rev", app->property("gridlock_vim_mode_rev").toInt() + 1);
    app->setProperty("gridlock_emacs_mode_rev", app->property("gridlock_emacs_mode_rev").toInt() + 1);
  }
}

bool ConfigManager::vimModeEnabled() const {
  if (!m_workspacePath.isEmpty()) {
    for (const QString& rel : {QStringLiteral(".gridlock.toml"), QStringLiteral(".gridlock/settings.toml")}) {
      const QString p = QDir(m_workspacePath).filePath(rel);
      if (!QFileInfo::exists(p)) continue;
      try {
        const toml::table wtbl = toml::parse_file(p.toStdString());
        if (const auto* ed = wtbl["editor"].as_table()) {
          if (const auto* v = ed->get("input_mode"); v && v->is_string()) {
            return QString::fromStdString(v->as_string()->get()).trimmed().compare(QStringLiteral("vim"), Qt::CaseInsensitive) == 0;
          }
          if (const auto* v = ed->get("vim_mode"); v && v->is_boolean()) {
            return v->as_boolean()->get();
          }
        }
      } catch (...) {
      }
    }
  }
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editor.vim_mode"))) return s.value(QStringLiteral("editor.vim_mode"), false).toBool();
  if (s.contains(QStringLiteral("editor/vim_mode"))) return s.value(QStringLiteral("editor/vim_mode"), false).toBool();
  return editorInputMode() == QLatin1String("vim");
}

void ConfigManager::setVimModeEnabled(bool enabled) {
  if (enabled) {
    setEditorInputMode(QStringLiteral("vim"));
  } else {
    const bool keepEmacs = emacsModeEnabled();
    setEditorInputMode(keepEmacs ? QStringLiteral("emacs") : QStringLiteral("default"));
  }
}

bool ConfigManager::emacsModeEnabled() const {
  if (!m_workspacePath.isEmpty()) {
    for (const QString& rel : {QStringLiteral(".gridlock.toml"), QStringLiteral(".gridlock/settings.toml")}) {
      const QString p = QDir(m_workspacePath).filePath(rel);
      if (!QFileInfo::exists(p)) continue;
      try {
        const toml::table wtbl = toml::parse_file(p.toStdString());
        if (const auto* ed = wtbl["editor"].as_table()) {
          if (const auto* v = ed->get("input_mode"); v && v->is_string()) {
            return QString::fromStdString(v->as_string()->get()).trimmed().compare(QStringLiteral("emacs"), Qt::CaseInsensitive) == 0;
          }
          if (const auto* v = ed->get("emacs_mode"); v && v->is_boolean()) {
            return v->as_boolean()->get();
          }
        }
      } catch (...) {
      }
    }
  }
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editor.emacs_mode"))) {
    return s.value(QStringLiteral("editor.emacs_mode"), false).toBool();
  }
  if (s.contains(QStringLiteral("editor/emacs_mode"))) {
    return s.value(QStringLiteral("editor/emacs_mode"), false).toBool();
  }
  return editorInputMode() == QLatin1String("emacs");
}

void ConfigManager::setEmacsModeEnabled(bool enabled) {
  if (enabled) {
    setEditorInputMode(QStringLiteral("emacs"));
  } else {
    const bool keepVim = vimModeEnabled();
    setEditorInputMode(keepVim ? QStringLiteral("vim") : QStringLiteral("default"));
  }
}

void ConfigManager::ensureDebuggerIniCacheFresh() const {
  const QString iniPath = debuggerSettingsPath();
  const QFileInfo fi(iniPath);
  const qint64 mtime = fi.exists() ? fi.lastModified().toMSecsSinceEpoch() : -1;
  const qint64 size = fi.exists() ? fi.size() : -1;
  if (m_cachedDebuggerIniPath != iniPath || m_cachedDebuggerIniMtimeMs != mtime ||
      m_cachedDebuggerIniSize != size) {
    m_cachedDebuggerIniPath = iniPath;
    m_cachedDebuggerIniMtimeMs = mtime;
    m_cachedDebuggerIniSize = size;
    m_cachedGutterMinPx = -1;
    m_cachedGutterMaxPx = -1;
    m_cachedInlineVarValues = -1;
    m_cachedInlayHints = -1;
    m_cachedSemanticHl = -1;
  }
}

int ConfigManager::gutterMinWidthPx() const {
  ensureDebuggerIniCacheFresh();
  if (m_cachedGutterMinPx >= 0) return m_cachedGutterMinPx;
  int raw = 28;
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editing/gutter_min_width_px"))) {
    raw = s.value(QStringLiteral("editing/gutter_min_width_px"), 28).toInt();
  } else if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* gut = (*ed)["gutter"].as_table(); gut && gut->get("min_width_px") && gut->get("min_width_px")->is_integer()) {
      raw = static_cast<int>(gut->get("min_width_px")->as_integer()->get());
    }
  }
  m_cachedGutterMinPx = std::clamp(raw, 20, 64);
  return m_cachedGutterMinPx;
}

int ConfigManager::gutterMaxWidthPx() const {
  ensureDebuggerIniCacheFresh();
  if (m_cachedGutterMaxPx >= 0) return m_cachedGutterMaxPx;
  const int minW = gutterMinWidthPx();
  int raw = 72;
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editing/gutter_max_width_px"))) {
    raw = s.value(QStringLiteral("editing/gutter_max_width_px"), 72).toInt();
  } else if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* gut = (*ed)["gutter"].as_table(); gut && gut->get("max_width_px") && gut->get("max_width_px")->is_integer()) {
      raw = static_cast<int>(gut->get("max_width_px")->as_integer()->get());
    }
  }
  m_cachedGutterMaxPx = std::clamp(raw, minW, 160);
  return m_cachedGutterMaxPx;
}

void ConfigManager::setGutterWidthBoundsPx(int minWidthPx, int maxWidthPx) {
  const int clampedMin = std::clamp(minWidthPx, 20, 64);
  const int clampedMax = std::clamp(maxWidthPx, clampedMin, 160);

  auto& ed = detail::ensureChildTable(m_tomlState->config, "editor");
  auto& gut = detail::ensureChildTable(ed, "gutter");
  gut.insert_or_assign("min_width_px", int64_t{clampedMin});
  gut.insert_or_assign("max_width_px", int64_t{clampedMax});
  saveGlobalConfig();

  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("editing/gutter_min_width_px"), clampedMin);
  s.setValue(QStringLiteral("editing/gutter_max_width_px"), clampedMax);
  s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
  m_cachedGutterMinPx = clampedMin;
  m_cachedGutterMaxPx = clampedMax;
}

/** @brief Sets and persists whether inline variable ghost values are shown and broadcasts live update. */
void ConfigManager::setInlineVariableValuesEnabled(bool enabled) {
  auto& ed = detail::ensureChildTable(m_tomlState->config, "editor");
  detail::ensureChildTable(ed, "highlighting").insert_or_assign("inline_variable_values", enabled);
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat); s.setValue(QStringLiteral("editor/inline_variable_values"), enabled); s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
  m_cachedInlineVarValues = enabled ? 1 : 0;
  if (auto* app = QCoreApplication::instance()) {
    app->setProperty("gridlock_inline_var_values", enabled);
    app->setProperty("gridlock_editor_highlight_rev", app->property("gridlock_editor_highlight_rev").toInt() + 1);
  }
}

/** @brief Returns the active Memory Map treemap color scheme (`Distinct`, `Viridis`, `Plasma`, `Ocean`, `HighContrast`). */
QString ConfigManager::memoryMapColorScheme() const {
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("appearance/memory_map_color_scheme"))) {
    return s.value(QStringLiteral("appearance/memory_map_color_scheme"), QStringLiteral("Distinct")).toString();
  }
  if (auto* ap = m_tomlState->config["appearance"].as_table()) {
    if (auto v = ap->get("memory_map_color_scheme"); v && v->is_string()) {
      return QString::fromStdString(std::string(v->as_string()->get()));
    }
  }
  return QStringLiteral("Distinct");
}

/** @brief Persists Memory Map color scheme to TOML/QSettings and notifies live MemoryProfilerWidget instances. */
void ConfigManager::setMemoryMapColorScheme(const QString& scheme) {
  static const QStringList kValid = {
      QStringLiteral("Distinct"), QStringLiteral("Viridis"), QStringLiteral("Plasma"),
      QStringLiteral("Ocean"), QStringLiteral("HighContrast")};
  const QString norm = kValid.contains(scheme) ? scheme : QStringLiteral("Distinct");
  toml::table apTbl; if (auto* ex = m_tomlState->config["appearance"].as_table()) apTbl = *ex;
  apTbl.insert_or_assign("memory_map_color_scheme", norm.toStdString()); m_tomlState->config.insert_or_assign("appearance", apTbl); saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat); s.setValue(QStringLiteral("appearance/memory_map_color_scheme"), norm); s.sync();
  if (auto* app = QCoreApplication::instance()) {
    app->setProperty("gridlock_memmap_color_scheme", norm);
    app->setProperty("gridlock_memmap_scheme_rev", app->property("gridlock_memmap_scheme_rev").toInt() + 1);
  }
}

}  // namespace gridlock::core
