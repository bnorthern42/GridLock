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
  const std::string globalGdb = m_tomlState->config["global"]["gdb_path"].value_or("");
  const QString tomlGdb = QString::fromStdString(
      !globalGdb.empty() ? globalGdb : m_tomlState->config["debugger"]["gdb_path"].value_or("gdb"));
  const QString tomlMpiArgs = QString::fromStdString(
      m_tomlState->config["global"]["mpi_launch_args"].value_or("--oversubscribe"));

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
  if (auto* ed = m_tomlState->config["editing"].as_table()) if (auto v = ed->get("rainbow_brackets"); v && v->is_boolean()) return v->as_boolean()->get();
  return true;
}

/** @brief Returns whether TOML, YAML, Markdown, and CSV syntax highlighting is enabled (default: true). */
bool ConfigManager::dataDocHighlightingEnabled() const {
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editing/data_doc_highlighting"))) return s.value(QStringLiteral("editing/data_doc_highlighting"), true).toBool();
  if (auto* ed = m_tomlState->config["editing"].as_table()) if (auto v = ed->get("data_doc_highlighting"); v && v->is_boolean()) return v->as_boolean()->get();
  return true;
}

/** @brief Sets and persists Rainbow Brackets enabled state and broadcasts a live editor rehighlight property. */
void ConfigManager::setRainbowBracketsEnabled(bool enabled) {
  toml::table edTbl; if (auto* ex = m_tomlState->config["editing"].as_table()) edTbl = *ex;
  edTbl.insert_or_assign("rainbow_brackets", enabled); m_tomlState->config.insert_or_assign("editing", edTbl); saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat); s.setValue(QStringLiteral("editing/rainbow_brackets"), enabled); s.sync();
  if (auto* app = QCoreApplication::instance()) {
    app->setProperty("gridlock_rainbow_brackets", enabled);
    app->setProperty("gridlock_editor_highlight_rev", app->property("gridlock_editor_highlight_rev").toInt() + 1);
  }
}

/** @brief Sets and persists TOML/YAML/Markdown/CSV syntax highlighting and broadcasts a live editor rehighlight property. */
void ConfigManager::setDataDocHighlightingEnabled(bool enabled) {
  toml::table edTbl; if (auto* ex = m_tomlState->config["editing"].as_table()) edTbl = *ex;
  edTbl.insert_or_assign("data_doc_highlighting", enabled); m_tomlState->config.insert_or_assign("editing", edTbl); saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat); s.setValue(QStringLiteral("editing/data_doc_highlighting"), enabled); s.sync();
  if (auto* app = QCoreApplication::instance()) {
    app->setProperty("gridlock_data_doc_highlighting", enabled);
    app->setProperty("gridlock_editor_highlight_rev", app->property("gridlock_editor_highlight_rev").toInt() + 1);
  }
}

/** @brief Returns whether CLion-style inline variable ghost values are shown when paused (default: true). */
bool ConfigManager::inlineVariableValuesEnabled() const {
  ensureDebuggerIniCacheFresh();
  if (m_cachedInlineVarValues >= 0) return m_cachedInlineVarValues != 0;
  bool val = true;
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editor/inline_variable_values"))) {
    val = s.value(QStringLiteral("editor/inline_variable_values"), true).toBool();
  } else if (auto* ed = m_tomlState->config["editor"].as_table()) {
    if (auto v = ed->get("inline_variable_values"); v && v->is_boolean()) val = v->as_boolean()->get();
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
    if (const auto* v = ed->get("inlay_hints"); v && v->is_boolean()) val = v->as_boolean()->get();
  }
  m_cachedInlayHints = val ? 1 : 0;
  return val;
}

void ConfigManager::setInlayHintsEnabled(bool enabled) {
  toml::table edTbl;
  if (const auto* ex = m_tomlState->config["editor"].as_table()) edTbl = *ex;
  edTbl.insert_or_assign("inlay_hints", enabled);
  m_tomlState->config.insert_or_assign("editor", edTbl);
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
    if (const auto* v = ed->get("hide_inlay_hints_in_zen_mode"); v && v->is_boolean()) {
      return v->as_boolean()->get();
    }
  }
  return true;
}

void ConfigManager::setHideInlayHintsInZenMode(bool enabled) {
  toml::table edTbl;
  if (const auto* ex = m_tomlState->config["editor"].as_table()) edTbl = *ex;
  edTbl.insert_or_assign("hide_inlay_hints_in_zen_mode", enabled);
  m_tomlState->config.insert_or_assign("editor", edTbl);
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
    if (const auto* v = ed->get("semantic_highlighting"); v && v->is_boolean()) {
      val = v->as_boolean()->get();
    }
  }
  m_cachedSemanticHl = val ? 1 : 0;
  return val;
}

void ConfigManager::setSemanticHighlightingEnabled(bool enabled) {
  toml::table edTbl;
  if (const auto* ex = m_tomlState->config["editor"].as_table()) edTbl = *ex;
  edTbl.insert_or_assign("semantic_highlighting", enabled);
  m_tomlState->config.insert_or_assign("editor", edTbl);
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

bool ConfigManager::vimModeEnabled() const {
  if (!m_workspacePath.isEmpty()) {
    for (const QString& rel : {QStringLiteral(".gridlock.toml"), QStringLiteral(".gridlock/settings.toml")}) {
      const QString p = QDir(m_workspacePath).filePath(rel);
      if (!QFileInfo::exists(p)) continue;
      try {
        const toml::table wtbl = toml::parse_file(p.toStdString());
        if (const auto* ed = wtbl["editor"].as_table()) {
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
  if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* v = ed->get("vim_mode"); v && v->is_boolean()) return v->as_boolean()->get();
  }
  return false;
}

void ConfigManager::setVimModeEnabled(bool enabled) {
  toml::table edTbl;
  if (const auto* ex = m_tomlState->config["editor"].as_table()) edTbl = *ex;
  edTbl.insert_or_assign("vim_mode", enabled);
  m_tomlState->config.insert_or_assign("editor", edTbl);
  saveGlobalConfig();

  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("editor.vim_mode"), enabled);
  s.setValue(QStringLiteral("editor/vim_mode"), enabled);
  s.sync();

  if (auto* app = QCoreApplication::instance()) {
    app->setProperty("gridlock_vim_mode", enabled);
    app->setProperty("gridlock_vim_mode_rev", app->property("gridlock_vim_mode_rev").toInt() + 1);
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
    if (const auto* v = ed->get("gutter_min_width_px"); v && v->is_integer()) {
      raw = static_cast<int>(v->as_integer()->get());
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
    if (const auto* v = ed->get("gutter_max_width_px"); v && v->is_integer()) {
      raw = static_cast<int>(v->as_integer()->get());
    }
  }
  m_cachedGutterMaxPx = std::clamp(raw, minW, 160);
  return m_cachedGutterMaxPx;
}

void ConfigManager::setGutterWidthBoundsPx(int minWidthPx, int maxWidthPx) {
  const int clampedMin = std::clamp(minWidthPx, 20, 64);
  const int clampedMax = std::clamp(maxWidthPx, clampedMin, 160);

  toml::table edTbl;
  if (const auto* ex = m_tomlState->config["editor"].as_table()) edTbl = *ex;
  edTbl.insert_or_assign("gutter_min_width_px", int64_t{clampedMin});
  edTbl.insert_or_assign("gutter_max_width_px", int64_t{clampedMax});
  m_tomlState->config.insert_or_assign("editor", edTbl);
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
  toml::table edTbl; if (auto* ex = m_tomlState->config["editor"].as_table()) edTbl = *ex;
  edTbl.insert_or_assign("inline_variable_values", enabled); m_tomlState->config.insert_or_assign("editor", edTbl); saveGlobalConfig();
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

/** @brief Returns whether `appearance/reduced_motion` is enabled (default: `false`). */
bool ConfigManager::reducedMotion() const {
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("appearance/reduced_motion"))) {
    return s.value(QStringLiteral("appearance/reduced_motion"), false).toBool();
  }
  if (auto* ap = m_tomlState->config["appearance"].as_table()) {
    if (auto v = ap->get("reduced_motion"); v && v->is_boolean()) {
      return v->as_boolean()->get();
    }
  }
  return false;
}

/** @brief Persists `appearance/reduced_motion` to TOML/QSettings and notifies live UI widgets. */
void ConfigManager::setReducedMotion(bool enabled) {
  toml::table apTbl;
  if (auto* ex = m_tomlState->config["appearance"].as_table()) apTbl = *ex;
  apTbl.insert_or_assign("reduced_motion", enabled);
  m_tomlState->config.insert_or_assign("appearance", apTbl);
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("appearance/reduced_motion"), enabled);
  s.sync();
  if (auto* app = QCoreApplication::instance()) {
    app->setProperty("gridlock_reduced_motion", enabled);
    app->setProperty("gridlock_reduced_motion_rev", app->property("gridlock_reduced_motion_rev").toInt() + 1);
  }
}

/** @brief Loads persisted user-customized shortcut overrides keyed by action identifier. */
QHash<QString, QKeySequence> ConfigManager::customShortcuts() const {
  QHash<QString, QKeySequence> out;
  if (auto* kb = m_tomlState->config["keybindings"].as_table()) {
    for (const auto& [k, v] : *kb) {
      if (v.is_string()) {
        out.insert(QString::fromStdString(std::string(k.str())),
                   QKeySequence::fromString(QString::fromStdString(v.as_string()->get()), QKeySequence::PortableText));
      }
    }
  }
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat); s.beginGroup(QStringLiteral("keybindings"));
  for (const QString& key : s.childKeys()) {
    out.insert(key, QKeySequence::fromString(s.value(key).toString(), QKeySequence::PortableText));
  }
  s.endGroup();
  return out;
}

/** @brief Persists user-customized shortcut overrides to QSettings and global TOML configuration. */
void ConfigManager::setCustomShortcuts(const QHash<QString, QKeySequence>& overrides) {
  toml::table kbTbl;
  for (auto it = overrides.constBegin(); it != overrides.constEnd(); ++it) {
    kbTbl.insert_or_assign(it.key().toStdString(), it.value().toString(QKeySequence::PortableText).toStdString());
  }
  m_tomlState->config.insert_or_assign("keybindings", kbTbl);
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat); s.remove(QStringLiteral("keybindings")); s.beginGroup(QStringLiteral("keybindings"));
  for (auto it = overrides.constBegin(); it != overrides.constEnd(); ++it) {
    s.setValue(it.key(), it.value().toString(QKeySequence::PortableText));
  }
  s.endGroup();
  s.sync();
}

/** @brief Returns true when @p pluginId is listed in `[plugins] disabled_ids`. */
bool ConfigManager::isPluginDisabled(const QString& pluginId) const {
  const QString trimmed = pluginId.trimmed();
  return !trimmed.isEmpty() && disabledPluginIds().contains(trimmed);
}

/** @brief Inserts or removes @p pluginId in `[plugins] disabled_ids` and persists the list. */
void ConfigManager::setPluginDisabled(const QString& pluginId, bool disabled) {
  const QString trimmed = pluginId.trimmed();
  if (trimmed.isEmpty()) return;
  QStringList ids = disabledPluginIds();
  if (disabled) {
    if (!ids.contains(trimmed)) ids.append(trimmed);
  } else {
    ids.removeAll(trimmed);
  }
  setDisabledPluginIds(ids);
}

/** @brief Returns true when @p pluginId is enabled globally across workspaces. */
bool ConfigManager::isPluginGloballyEnabled(const QString& pluginId) const {
  const QString trimmed = pluginId.trimmed();
  return !trimmed.isEmpty() && !disabledPluginIds().contains(trimmed);
}

/** @brief Sets global enablement for @p pluginId by updating `[plugins] disabled_ids`. */
void ConfigManager::setPluginGloballyEnabled(const QString& pluginId, bool enabled) {
  setPluginDisabled(pluginId, !enabled);
}

/** @brief Returns true when @p pluginId is enabled in the active workspace. */
bool ConfigManager::isPluginWorkspaceEnabled(const QString& pluginId) const {
  const QString trimmed = pluginId.trimmed();
  return !trimmed.isEmpty() && !workspaceDisabledPluginIds().contains(trimmed);
}

/** @brief Updates active-workspace enablement for @p pluginId in user-global `config.toml`. */
void ConfigManager::setPluginWorkspaceEnabled(const QString& pluginId, bool enabled) {
  const QString trimmed = pluginId.trimmed();
  if (trimmed.isEmpty()) return;
  QStringList ids = workspaceDisabledPluginIds();
  if (!enabled) {
    if (!ids.contains(trimmed)) ids.append(trimmed);
  } else {
    ids.removeAll(trimmed);
  }
  setWorkspaceDisabledPluginIds(ids);
}

/** @brief Returns true only when @p pluginId is enabled both globally and in the active workspace. */
bool ConfigManager::effectivePluginEnabled(const QString& pluginId) const {
  return isPluginGloballyEnabled(pluginId) && isPluginWorkspaceEnabled(pluginId);
}

/** @brief Returns the canonical default `#MainToolbar` ordered item token list. */
QStringList ConfigManager::defaultToolbarLayout() {
  return {
      QStringLiteral("target_selector"),
      QStringLiteral("config_menu"),
      QStringLiteral("rank_spin"),
      QStringLiteral("separator"),
      QStringLiteral("build"),
      QStringLiteral("run"),
      QStringLiteral("separator"),
      QStringLiteral("continue"),
      QStringLiteral("pause"),
      QStringLiteral("stop"),
      QStringLiteral("separator"),
      QStringLiteral("step_over"),
      QStringLiteral("step_into"),
      QStringLiteral("step_out"),
      QStringLiteral("run_to_cursor"),
      QStringLiteral("separator"),
      QStringLiteral("record"),
      QStringLiteral("flex_spacer"),
      QStringLiteral("address_nav"),
      QStringLiteral("search_everywhere"),
      QStringLiteral("perspectives"),
  };
}

/** @brief Registers a `QPointer`-guarded callback invoked whenever `setToolbarLayout()` updates the toolbar layout. */
void ConfigManager::registerToolbarLayoutListener(
    QObject* context, std::function<void(const QStringList&)> callback) {
  if (!context || !callback) return;
  m_toolbarLayoutListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

/** @brief Broadcasts the active toolbar layout to all live `QPointer`-guarded listeners, pruning destroyed receivers. */
void ConfigManager::toolbarLayoutChanged() {
  const QStringList current = toolbarLayout();
  std::erase_if(m_toolbarLayoutListeners, [](const auto& entry) { return entry.first.isNull(); });
  const auto snapshot = m_toolbarLayoutListeners;
  for (const auto& entry : snapshot) {
    if (!entry.first.isNull() && entry.second) entry.second(current);
  }
}

/** @brief Registers a `QPointer`-guarded callback invoked whenever execution toolbar label or size settings change. */
void ConfigManager::registerExecutionToolbarStyleListener(
    QObject* context, std::function<void()> callback) {
  if (!context || !callback) return;
  m_executionToolbarStyleListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

/** @brief Registers a `QPointer`-guarded callback invoked whenever `setSearchPopupSize()` updates the size preset. */
void ConfigManager::registerSearchPopupSizeListener(
    QObject* context, std::function<void(const QString&)> callback) {
  if (!context || !callback) return;
  m_searchPopupSizeListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

/** @brief Registers a `QPointer`-guarded callback invoked whenever `setShowMenuBarWindowControls()` updates menu-bar window control visibility. */
void ConfigManager::registerMenuBarWindowControlsListener(
    QObject* context, std::function<void(bool)> callback) {
  if (!context || !callback) return;
  m_menuBarWindowControlsListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

/** @brief Registers a `QPointer`-guarded callback invoked whenever `hpc/enable_slurm_menu` changes. */
void ConfigManager::registerSlurmMenuVisibilityListener(
    QObject* context, std::function<void(bool)> callback) {
  if (!context || !callback) return;
  m_slurmMenuVisibilityListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

}  // namespace gridlock::core