/**
 * @file ConfigManagerToml.cpp
 * @brief Global `config.toml` bootstrap, legacy migration, and TOML-backed global/terminal/UI accessors.
 *
 * Implements first-run `config.toml` seeding, non-destructive migration from legacy
 * `~/.config/gridlock/gridlock/` and `~/.config/GridLock/` stores, `saveGlobalConfig()`,
 * global toolchain paths (`clangd`, `lldb-dap`, `gdb`, `mpi_launch_args`), syntax color
 * tokens, `[ui]` monitor routing hints, and `[terminal]` shell/font persistence.
 */

#include "ConfigManager.hpp"
#include "ConfigTomlState.hpp"
#include "../utils/GridlockLog.hpp"
#include "../utils/SafeFileLoader.hpp"

#include <exception>
#include <fstream>
#include <iostream>
#include <sstream>

#include <QColor>
#include <QCryptographicHash>
#include <QDebug>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QIODevice>
#include <QMutex>
#include <QMutexLocker>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTextStream>
#include <algorithm>
#include <array>
#include <utility>

namespace gridlock::core {

/**
 * @brief Loads `config.toml` from disk, creating a default file on first launch.
 *
 * Respects `GRIDLOCK_TEST_CONFIG_DIR` when running under the automated test suite
 * so test cases never mutate the developer's personal `~/.config/gridlock/config.toml`.
 */
void ConfigManager::loadConfig() {
  const QString configDir = configDirectory();
  QDir dir(configDir);
  if (!dir.exists()) dir.mkpath(QStringLiteral("."));
  m_globalConfigPath = dir.filePath(QStringLiteral("config.toml"));

  // Non-destructive one-time migration from legacy ~/.config/gridlock/gridlock/config.toml.
  if (!QFile::exists(m_globalConfigPath) && !hasConfigDirectoryOverride()) {
    const QString legacyNested = dir.filePath(QStringLiteral("gridlock/config.toml"));
    if (QFile::exists(legacyNested)) QFile::copy(legacyNested, m_globalConfigPath);
  }

  // Seed a default schema v1 `config.toml` if none exists on disk yet.
  if (!QFile::exists(m_globalConfigPath)) {
    QFile file(m_globalConfigPath);
    if (file.open(QIODevice::WriteOnly | QIODevice::Text)) {
      QTextStream out(&file);
      out << "schema_version = 1\n\n"
          << "[appearance]\ncolor_scheme_mode = \"auto\"\n\n"
          << "[lsp]\nclangd_path = \"clangd\"\n\n"
          << "[debugger]\ndap_adapter_path = \"lldb-dap\"\ndefault_ranks = 2\ngdb_path = \"gdb\"\nmpi_launch_args = \"--oversubscribe\"\n\n"
          << "[theme.source]\nbackground = \"#1e1e1e\"\ntext = \"#f0f0f0\"\nactive_line = \"#505000\"\n\n"
          << "[theme.assembly]\nopcode = \"#00ff7f\"\nregister = \"#ff7f50\"\naddress = \"#555555\"\n\n"
          << "[ui]\npreferred_monitor = \"\"\nopen_unfocused = false\nshow_menubar_window_controls = false\n";
      file.close();
    }
  }

  loadState();

  utils::SafeFileLoadOptions cfgOpts;
  cfgOpts.maxBytes = 4LL * 1024 * 1024;
  cfgOpts.allowBinary = false;
  cfgOpts.allowInvalidUtf8 = false;
  const auto loaded = utils::SafeFileLoader::inspectAndRead(m_globalConfigPath, cfgOpts);
  if (!loaded.isOk()) {
    qWarning() << "[ConfigManager] Falling back to default config.toml:" << loaded.errorMessage;
    m_tomlState->config = toml::table();
    return;
  }
  if (loaded.rawBytes.trimmed().isEmpty()) {
    m_tomlState->config = toml::table();
    return;
  }
  try {
    m_tomlState->config = toml::parse(std::string_view(loaded.rawBytes.constData(),
                                                       static_cast<size_t>(loaded.rawBytes.size())));
  } catch (const std::exception& err) {
    qWarning() << "[ConfigManager] Corrupt config.toml; falling back to defaults:" << err.what();
    m_tomlState->config = toml::table();
    return;
  }
}

/** @brief Atomically serializes the in-memory `m_tomlState->config` TOML table to `m_globalConfigPath`. */
void ConfigManager::saveGlobalConfig() {
  if (!m_tomlState->config.contains("schema_version")) {
    m_tomlState->config.insert_or_assign("schema_version", int64_t{1});
  }
  std::ostringstream oss;
  oss << m_tomlState->config << "\n";
  const QByteArray payload = QByteArray::fromStdString(oss.str());
  const QFileInfo fi(m_globalConfigPath);
  if (!fi.dir().exists()) fi.dir().mkpath(QStringLiteral("."));
  QSaveFile saveFile(m_globalConfigPath);
  if (saveFile.open(QIODevice::WriteOnly | QIODevice::Text) &&
      saveFile.write(payload) == payload.size() &&
      saveFile.commit()) {
    recordInternalConfigWrite(m_globalConfigPath, payload);
  }
}

namespace {

QMutex& internalWriteHashMutex() {
  static QMutex mtx;
  return mtx;
}

QHash<QString, QByteArray>& internalWriteHashMap() {
  static QHash<QString, QByteArray> map;
  return map;
}

QString normalizeConfigWritePath(const QString& path) {
  const QString trimmed = path.trimmed();
  return trimmed.isEmpty() ? QString() : QDir::cleanPath(QFileInfo(trimmed).absoluteFilePath());
}

std::string serializeTableKey(const toml::table& root, std::string_view section, std::string_view key) {
  const auto* tbl = root[section].as_table();
  if (!tbl) return {};
  const auto* node = tbl->get(key);
  if (!node) return {};
  std::ostringstream oss;
  node->visit([&](const auto& el) { oss << el; });
  return oss.str();
}

}  // namespace

void ConfigManager::recordInternalConfigWrite(const QString& filePath, const QByteArray& payload) {
  const QString norm = normalizeConfigWritePath(filePath);
  if (norm.isEmpty()) return;
  QMutexLocker lock(&internalWriteHashMutex());
  internalWriteHashMap().insert(norm, QCryptographicHash::hash(payload, QCryptographicHash::Sha256));
}

QByteArray ConfigManager::lastInternalWriteHash(const QString& filePath) {
  const QString norm = normalizeConfigWritePath(filePath);
  if (norm.isEmpty()) return {};
  QMutexLocker lock(&internalWriteHashMutex());
  return internalWriteHashMap().value(norm);
}

QString ConfigManager::ensureGlobalConfigFile() {
  const QString dirPath = configDirectory();
  QDir dir(dirPath);
  if (!dir.exists()) dir.mkpath(QStringLiteral("."));
  const QString path = dir.filePath(QStringLiteral("config.toml"));
  m_globalConfigPath = path;
  if (!QFileInfo::exists(path)) {
    const QByteArray tmpl =
        "# GridLock Global Configuration (schema_version = 1)\n"
        "# Changes saved here are validated and hot-reloaded automatically.\n"
        "schema_version = 1\n\n"
        "[appearance]\n"
        "# theme = \"gridlock_slate\"\n"
        "color_scheme_mode = \"auto\"\n\n"
        "[editor]\n"
        "# input_mode = \"default\" # default | vim | emacs\n"
        "# which_key_delay_ms = 350\n\n"
        "[treesitter]\n"
        "enabled = true\n"
        "highlight = true\n"
        "prefer_lsp_semantic = true\n"
        "on_missing_grammar = \"fallback\"\n\n"
        "[lsp]\n"
        "clangd_path = \"clangd\"\n\n"
        "[debugger]\n"
        "dap_adapter_path = \"lldb-dap\"\n"
        "default_ranks = 2\n"
        "gdb_path = \"gdb\"\n"
        "mpi_launch_args = \"--oversubscribe\"\n\n"
        "[ui]\n"
        "preferred_monitor = \"\"\n"
        "open_unfocused = false\n"
        "show_menubar_window_controls = false\n";
    QSaveFile sf(path);
    if (sf.open(QIODevice::WriteOnly | QIODevice::Text) && sf.write(tmpl) == tmpl.size() && sf.commit()) {
      recordInternalConfigWrite(path, tmpl);
    }
  }
  return path;
}

QString ConfigManager::activeWorkspaceConfigPath(const QString& workspaceDir) const {
  const QString ws = workspaceDir.trimmed().isEmpty() ? m_workspacePath.trimmed() : workspaceDir.trimmed();
  if (ws.isEmpty()) return {};
  const QDir dir(ws);
  const QString wsToml = dir.filePath(QStringLiteral(".gridlock/workspace.toml"));
  const QString settingsToml = dir.filePath(QStringLiteral(".gridlock/settings.toml"));
  if (!QFileInfo::exists(wsToml) && QFileInfo::exists(settingsToml)) {
    return settingsToml;
  }
  return wsToml;
}

QString ConfigManager::ensureWorkspaceConfigFile(const QString& workspaceDir) {
  const QString path = activeWorkspaceConfigPath(workspaceDir);
  if (path.isEmpty()) return {};
  const QFileInfo fi(path);
  if (!fi.dir().exists()) fi.dir().mkpath(QStringLiteral("."));
  if (!fi.exists()) {
    const QByteArray tmpl =
        "# GridLock Workspace Configuration\n"
        "# Overrides global config.toml for this workspace; CLI flags remain highest precedence.\n\n"
        "[appearance]\n"
        "# theme = \"gridlock_slate\"\n\n"
        "[debugger]\n"
        "# engine = \"gdb\"\n"
        "# default_disassembly_mode = \"cfg\"\n\n"
        "[editor]\n"
        "# input_mode = \"default\"\n";
    QSaveFile sf(path);
    if (sf.open(QIODevice::WriteOnly | QIODevice::Text) && sf.write(tmpl) == tmpl.size() && sf.commit()) {
      recordInternalConfigWrite(path, tmpl);
    }
  }
  return path;
}

ConfigReloadResult ConfigManager::reloadGlobalConfigStaged(const QString& filePathOverride) {
  ConfigReloadResult res;
  const QString targetPath = filePathOverride.trimmed().isEmpty()
                                 ? (m_globalConfigPath.isEmpty() ? (configDirectory() + QStringLiteral("/config.toml"))
                                                                 : m_globalConfigPath)
                                 : filePathOverride.trimmed();

  utils::SafeFileLoadOptions cfgOpts;
  cfgOpts.maxBytes = 4LL * 1024 * 1024;
  cfgOpts.allowBinary = false;
  cfgOpts.allowInvalidUtf8 = false;
  const auto loaded = utils::SafeFileLoader::inspectAndRead(targetPath, cfgOpts);
  if (!loaded.isOk()) {
    res.ok = false;
    res.errorMessage = loaded.errorMessage;
    return res;
  }

  toml::table staged;
  if (!loaded.rawBytes.trimmed().isEmpty()) {
    try {
      staged = toml::parse(std::string_view(loaded.rawBytes.constData(),
                                            static_cast<size_t>(loaded.rawBytes.size())));
    } catch (const std::exception& err) {
      res.ok = false;
      res.errorMessage = QString::fromUtf8(err.what());
      return res;
    }
  }

  // Detect changes to keys that require a backend or plugin-host restart.
  struct RestartKeySpec { const char* section; const char* key; const char* label; };
  constexpr RestartKeySpec kRestartKeys[] = {
      {"debugger", "gdb_path", "debugger.gdb_path"},
      {"debugger", "dap_adapter_path", "debugger.dap_adapter_path"},
      {"debugger", "mpi_launch_args", "debugger.mpi_launch_args"},
      {"lsp", "clangd_path", "lsp.clangd_path"},
      {"lsp", "rust_analyzer_path", "lsp.rust_analyzer_path"},
      {"lsp", "zls_path", "lsp.zls_path"},
      {"lsp", "ols_path", "lsp.ols_path"},
      {"lsp", "rust_analyzer_safe_mode", "lsp.rust_analyzer_safe_mode"},
      {"plugins", "disabled_ids", "plugins.disabled_ids"},
      {"plugins", "trusted_workspaces", "plugins.trusted_workspaces"},
      {"plugins", "trusted_workspace_binaries", "plugins.trusted_workspace_binaries"},
  };
  for (const auto& spec : kRestartKeys) {
    if (serializeTableKey(m_tomlState->config, spec.section, spec.key) !=
        serializeTableKey(staged, spec.section, spec.key)) {
      res.restartRequiredKeys.append(QString::fromLatin1(spec.label));
    }
  }
  res.restartRequired = !res.restartRequiredKeys.isEmpty();

  // Commit staged TOML atomically into live in-memory state.
  m_globalConfigPath = targetPath;
  m_tomlState->config = std::move(staged);

  // Sync hot-reloadable INI shadow keys when explicitly specified in config.toml so getters reflect edits immediately.
  {
    QSettings ini(debuggerSettingsPath(), QSettings::IniFormat);
    bool iniChanged = false;
    if (const auto* ed = m_tomlState->config["editor"].as_table()) {
      if (auto iv = (*ed)["which_key_delay_ms"].value<int64_t>()) {
        ini.setValue(QStringLiteral("editor/what_key_delay_ms"),
                     std::clamp(static_cast<int>(*iv), 50, 3000));
        iniChanged = true;
      }
      if (auto bv = (*ed)["show_whitespace"].value<bool>()) {
        ini.setValue(QStringLiteral("editing/show_whitespace"), *bv);
        iniChanged = true;
      }
      if (const auto* hl = (*ed)["highlighting"].as_table()) {
        if (auto bv = (*hl)["semantic"].value<bool>()) {
          ini.setValue(QStringLiteral("editor.semantic_highlighting"), *bv);
          ini.setValue(QStringLiteral("editor/semantic_highlighting"), *bv);
          iniChanged = true;
        }
        if (auto bv = (*hl)["rainbow_brackets"].value<bool>()) {
          ini.setValue(QStringLiteral("editing/rainbow_brackets"), *bv);
          iniChanged = true;
        }
        if (auto bv = (*hl)["data_doc"].value<bool>()) {
          ini.setValue(QStringLiteral("editing/data_doc_highlighting"), *bv);
          iniChanged = true;
        }
        if (auto bv = (*hl)["inline_variable_values"].value<bool>()) {
          ini.setValue(QStringLiteral("editor/inline_variable_values"), *bv);
          iniChanged = true;
        }
      }
      if (const auto* ih = (*ed)["inlay_hints"].as_table()) {
        if (auto bv = (*ih)["enabled"].value<bool>()) {
          ini.setValue(QStringLiteral("editor.inlay_hints"), *bv);
          ini.setValue(QStringLiteral("editor/inlay_hints"), *bv);
          iniChanged = true;
        }
      }
      if (const auto* gut = (*ed)["gutter"].as_table()) {
        if (auto bv = (*gut)["show_git_blame"].value<bool>()) {
          ini.setValue(QStringLiteral("editor/show_git_blame_gutter"), *bv);
          iniChanged = true;
        }
      }
    }
    if (const auto* logTbl = m_tomlState->config["logging"].as_table()) {
      if (auto sv = (*logTbl)["terminal_log_level"].value<std::string>()) {
        const auto parsed = log::parseLogLevel(QString::fromStdString(*sv)).value_or(log::LogLevel::Warn);
        ini.setValue(QStringLiteral("logging/terminal_log_level"), log::logLevelToString(parsed));
        if (!log::hasRuntimeLogLevelOverride()) log::setLogLevel(parsed);
        iniChanged = true;
      }
    }
    if (iniChanged) ini.sync();
  }
  m_cachedDebuggerIniMtimeMs = -2;

  // Broadcast live hot-reload notifications to all active listeners.
  const TreeSitterConfig tsCfg = treeSitterConfig();
  for (const auto& [ctx, cb] : m_treeSitterConfigListeners) { if (ctx && cb) cb(tsCfg); }
  const bool semOn = semanticHighlightingEnabled();
  for (const auto& [ctx, cb] : m_semanticHighlightingListeners) { if (ctx && cb) cb(semOn); }
  const bool ihOn = inlayHintsEnabled();
  for (const auto& [ctx, cb] : m_inlayHintsListeners) { if (ctx && cb) cb(ihOn); }
  const bool relOn = relativeLineNumbersEnabled();
  for (const auto& [ctx, cb] : m_relativeLineNumbersListeners) { if (ctx && cb) cb(relOn); }
  const bool rbOn = rainbowBracketsEnabled();
  for (const auto& [ctx, cb] : m_rainbowBracketsListeners) { if (ctx && cb) cb(rbOn); }
  const bool ddOn = dataDocHighlightingEnabled();
  for (const auto& [ctx, cb] : m_dataDocHighlightingListeners) { if (ctx && cb) cb(ddOn); }
  const bool wsOn = showWhitespaceEnabled();
  for (const auto& [ctx, cb] : m_showWhitespaceListeners) { if (ctx && cb) cb(wsOn); }
  const bool blameOn = showGitBlameGutter();
  for (const auto& [ctx, cb] : m_gitBlameGutterListeners) { if (ctx && cb) cb(blameOn); }
  const bool winCtrlOn = showMenuBarWindowControls();
  for (const auto& [ctx, cb] : m_menuBarWindowControlsListeners) { if (ctx && cb) cb(winCtrlOn); }
  toolbarLayoutChanged();

  return res;
}

ConfigReloadResult ConfigManager::reloadWorkspaceConfigStaged(const QString& filePath) {
  ConfigReloadResult res;
  const QString targetPath = filePath.trimmed().isEmpty() ? activeWorkspaceConfigPath() : filePath.trimmed();
  if (targetPath.isEmpty()) return res;

  utils::SafeFileLoadOptions opts;
  opts.maxBytes = 4LL * 1024 * 1024;
  opts.allowBinary = false;
  opts.allowInvalidUtf8 = false;
  const auto loaded = utils::SafeFileLoader::inspectAndRead(targetPath, opts);
  if (!loaded.isOk()) {
    res.ok = false;
    res.errorMessage = loaded.errorMessage;
    return res;
  }
  if (!loaded.rawBytes.trimmed().isEmpty()) {
    try {
      (void)toml::parse(std::string_view(loaded.rawBytes.constData(),
                                         static_cast<size_t>(loaded.rawBytes.size())));
    } catch (const std::exception& err) {
      res.ok = false;
      res.errorMessage = QString::fromUtf8(err.what());
      return res;
    }
  }
  m_cachedDebuggerIniMtimeMs = -2;
  const TreeSitterConfig tsCfg = treeSitterConfig();
  for (const auto& [ctx, cb] : m_treeSitterConfigListeners) { if (ctx && cb) cb(tsCfg); }
  return res;
}

bool ConfigManager::autoFocusStoppedRank() const {
  return m_tomlState->config["debugger"]["auto_focus_stopped_rank"].value_or(true);
}

void ConfigManager::setAutoFocusStoppedRank(bool enabled) {
  if (!m_tomlState->config["debugger"].is_table()) {
    m_tomlState->config.insert_or_assign("debugger", toml::table());
  }
  m_tomlState->config["debugger"].as_table()->insert_or_assign("auto_focus_stopped_rank", enabled);
  saveGlobalConfig();
}

bool ConfigManager::confirmQuitEnabled() const {
  return QSettings(debuggerSettingsPath(), QSettings::IniFormat)
      .value(QStringLiteral("behavior/confirm_quit"), true)
      .toBool();
}

void ConfigManager::setConfirmQuitEnabled(bool enabled) {
  QSettings ini(debuggerSettingsPath(), QSettings::IniFormat);
  ini.setValue(QStringLiteral("behavior/confirm_quit"), enabled);
  ini.sync();
}

/** @brief Returns `[theme.source] background` from `config.toml`. */
QString ConfigManager::sourceBackground() const {
  return QString::fromStdString(m_tomlState->config["theme"]["source"]["background"].value_or("#1e1e1e"));
}

/** @brief Returns `[theme.source] text` from `config.toml`. */
QString ConfigManager::sourceText() const {
  return QString::fromStdString(m_tomlState->config["theme"]["source"]["text"].value_or("#f0f0f0"));
}

/** @brief Returns `[theme.source] active_line` from `config.toml`. */
QString ConfigManager::sourceActiveLine() const {
  return QString::fromStdString(m_tomlState->config["theme"]["source"]["active_line"].value_or("#505000"));
}

/** @brief Returns `[theme.assembly] opcode` from `config.toml`. */
QString ConfigManager::assemblyOpcode() const {
  return QString::fromStdString(m_tomlState->config["theme"]["assembly"]["opcode"].value_or("#00ff7f"));
}

/** @brief Returns `[theme.assembly] register` from `config.toml`. */
QString ConfigManager::assemblyRegister() const {
  return QString::fromStdString(m_tomlState->config["theme"]["assembly"]["register"].value_or("#ff7f50"));
}

/** @brief Returns `[theme.assembly] address` from `config.toml`. */
QString ConfigManager::assemblyAddress() const {
  return QString::fromStdString(m_tomlState->config["theme"]["assembly"]["address"].value_or("#555555"));
}

/** @brief Returns `[lsp] clangd_path` from `config.toml`. */
QString ConfigManager::globalClangdPath() const {
  return QString::fromStdString(m_tomlState->config["lsp"]["clangd_path"].value_or("clangd"));
}

using detail::ensureChildTable;

/** @brief Sets `[lsp] clangd_path` in `config.toml` and flushes to disk. */
void ConfigManager::setGlobalClangdPath(const QString& path) {
  ensureChildTable(m_tomlState->config, "lsp").insert_or_assign("clangd_path", path.toStdString());
  saveGlobalConfig();
}

/** @brief Returns `[debugger] dap_adapter_path` from `config.toml`. */
QString ConfigManager::globalDapAdapterPath() const {
  return QString::fromStdString(m_tomlState->config["debugger"]["dap_adapter_path"].value_or("lldb-dap"));
}

/** @brief Sets `[debugger] dap_adapter_path` in `config.toml` and flushes to disk. */
void ConfigManager::setGlobalDapAdapterPath(const QString& path) {
  ensureChildTable(m_tomlState->config, "debugger").insert_or_assign("dap_adapter_path", path.toStdString());
  saveGlobalConfig();
}

/** @brief Returns `[debugger] gdb_path` from `config.toml`. */
QString ConfigManager::globalGdbPath() const {
  return QString::fromStdString(m_tomlState->config["debugger"]["gdb_path"].value_or("gdb"));
}

/** @brief Sets `[debugger] gdb_path` in `config.toml` and flushes to disk. */
void ConfigManager::setGlobalGdbPath(const QString& path) {
  ensureChildTable(m_tomlState->config, "debugger").insert_or_assign("gdb_path", path.toStdString());
  saveGlobalConfig();
}

/** @brief Returns `[debugger] mpi_launch_args` from `config.toml`. */
QString ConfigManager::globalMpiArgs() const {
  return QString::fromStdString(m_tomlState->config["debugger"]["mpi_launch_args"].value_or("--oversubscribe"));
}

/** @brief Sets `[debugger] mpi_launch_args` in `config.toml` and flushes to disk. */
void ConfigManager::setGlobalMpiArgs(const QString& args) {
  ensureChildTable(m_tomlState->config, "debugger").insert_or_assign("mpi_launch_args", args.toStdString());
  saveGlobalConfig();
}

/** @brief Returns `[ui] preferred_monitor` from `config.toml`. */
QString ConfigManager::preferredMonitor() const {
  return QString::fromStdString(m_tomlState->config["ui"]["preferred_monitor"].value_or(""));
}

/** @brief Sets `[ui] preferred_monitor` in `config.toml` and flushes to disk. */
void ConfigManager::setPreferredMonitor(const QString& monitorHint) {
  ensureChildTable(m_tomlState->config, "ui").insert_or_assign("preferred_monitor", monitorHint.toStdString());
  saveGlobalConfig();
}

/** @brief Returns `[ui] open_unfocused` from `config.toml`. */
bool ConfigManager::openUnfocused() const {
  return m_tomlState->config["ui"]["open_unfocused"].value_or(false);
}

/** @brief Sets `[ui] open_unfocused` in `config.toml` and flushes to disk. */
void ConfigManager::setOpenUnfocused(bool unfocused) {
  ensureChildTable(m_tomlState->config, "ui").insert_or_assign("open_unfocused", unfocused);
  saveGlobalConfig();
}

/** @brief Reads `[ui] show_menubar_window_controls` from `config.toml` (falling back to `QSettings` or `false`). */
bool ConfigManager::showMenuBarWindowControls() const {
  if (const auto* uiTbl = m_tomlState->config["ui"].as_table()) {
    if (auto bv = (*uiTbl)["show_menubar_window_controls"].value<bool>()) return *bv;
  }
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  return s.value(QStringLiteral("ui/show_menubar_window_controls"), false).toBool();
}

/** @brief Persists `[ui] show_menubar_window_controls` to `config.toml` and `QSettings`, then notifies live listeners. */
void ConfigManager::setShowMenuBarWindowControls(bool enabled) {
  ensureChildTable(m_tomlState->config, "ui").insert_or_assign("show_menubar_window_controls", enabled);
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("ui/show_menubar_window_controls"), enabled);
  s.sync();
  std::vector<std::pair<QPointer<QObject>, std::function<void(bool)>>> snapshot;
  snapshot.reserve(m_menuBarWindowControlsListeners.size());
  std::erase_if(m_menuBarWindowControlsListeners, [](const auto& entry) { return entry.first.isNull(); });
  snapshot = m_menuBarWindowControlsListeners;
  for (const auto& entry : snapshot) {
    if (!entry.first.isNull() && entry.second) entry.second(enabled);
  }
}

namespace {
QString canonicalizeToolbarToken(const QString& entry) {
  const QString t = entry.trimmed();
  const QString low = t.toLower();
  static const QHash<QString, QString> kAliases = {
      {QStringLiteral("build.target_selector"), QStringLiteral("target_selector")},
      {QStringLiteral("build.launch_options"), QStringLiteral("config_menu")},
      {QStringLiteral("mpi.rank_spin"), QStringLiteral("rank_spin")},
      {QStringLiteral("build.target"), QStringLiteral("build")},
      {QStringLiteral("debug.start"), QStringLiteral("run")},
      {QStringLiteral("debug.continue"), QStringLiteral("continue")},
      {QStringLiteral("debug.step_over"), QStringLiteral("step_over")},
      {QStringLiteral("debug.step_into"), QStringLiteral("step_into")},
      {QStringLiteral("debug.step_out"), QStringLiteral("step_out")},
      {QStringLiteral("debug.run_to_cursor"), QStringLiteral("run_to_cursor")},
      {QStringLiteral("debug.pause"), QStringLiteral("pause")},
      {QStringLiteral("debug.stop"), QStringLiteral("stop")},
      {QStringLiteral("debug.record"), QStringLiteral("record")},
      {QStringLiteral("nav.address_bar"), QStringLiteral("address_nav")},
      {QStringLiteral("nav.search_everywhere"), QStringLiteral("search_everywhere")},
      {QStringLiteral("view.perspectives"), QStringLiteral("perspectives")},
      {QStringLiteral("file.open_workspace"), QStringLiteral("open_workspace")},
  };
  if (kAliases.contains(low)) return kAliases.value(low);
  if (t.startsWith(QStringLiteral("pluginCmd_")) || t.startsWith(QStringLiteral("pluginMenuAct_")) ||
      t.startsWith(QStringLiteral("plugin:"))) {
    return t;
  }
  return low;
}

QStringList normalizeToolbarTokens(const QStringList& raw) {
  static const QSet<QString> kKnownControls = {
      QStringLiteral("target_selector"), QStringLiteral("config_menu"),
      QStringLiteral("rank_spin"),       QStringLiteral("build"),
      QStringLiteral("run"),             QStringLiteral("continue"),
      QStringLiteral("step_over"),       QStringLiteral("step_into"),
      QStringLiteral("step_out"),        QStringLiteral("run_to_cursor"),
      QStringLiteral("pause"),           QStringLiteral("stop"),
      QStringLiteral("record"),
      QStringLiteral("address_nav"),     QStringLiteral("search_everywhere"),
      QStringLiteral("perspectives"),    QStringLiteral("open_workspace")};
  QStringList out;
  QSet<QString> seenControls;
  bool hasKnownControl = false;
  for (const QString& entry : raw) {
    const QString tok = canonicalizeToolbarToken(entry);
    if (tok.isEmpty()) continue;
    if (tok == QStringLiteral("spacer") || tok == QStringLiteral("flex_spacer") || tok == QStringLiteral("separator")) {
      if (tok == QStringLiteral("spacer") && !out.isEmpty() && out.last() == QStringLiteral("flex_spacer")) {
        continue;
      }
      out.append(tok);
    } else if (kKnownControls.contains(tok)) {
      if (!seenControls.contains(tok)) {
        seenControls.insert(tok);
        hasKnownControl = true;
        out.append(tok);
      }
    } else if (!seenControls.contains(tok)) {
      seenControls.insert(tok);
      out.append(tok);
    }
  }
  if (!hasKnownControl) return {};
  static const QStringList kLegacyDefault = {
      QStringLiteral("target_selector"), QStringLiteral("config_menu"),
      QStringLiteral("rank_spin"),       QStringLiteral("separator"),
      QStringLiteral("build"),           QStringLiteral("run"),
      QStringLiteral("continue"),        QStringLiteral("step_over"),
      QStringLiteral("step_into"),       QStringLiteral("step_out"),
      QStringLiteral("pause"),           QStringLiteral("stop"),
      QStringLiteral("record"),          QStringLiteral("spacer"),
      QStringLiteral("search_everywhere"), QStringLiteral("perspectives")};
  static const QStringList kLegacyFlexDefault = {
      QStringLiteral("target_selector"), QStringLiteral("config_menu"),
      QStringLiteral("rank_spin"),       QStringLiteral("separator"),
      QStringLiteral("build"),           QStringLiteral("run"),
      QStringLiteral("continue"),        QStringLiteral("step_over"),
      QStringLiteral("step_into"),       QStringLiteral("step_out"),
      QStringLiteral("pause"),           QStringLiteral("stop"),
      QStringLiteral("record"),          QStringLiteral("flex_spacer"),
      QStringLiteral("search_everywhere"), QStringLiteral("perspectives")};
  static const QStringList kLegacyUnseparatedDefault = {
      QStringLiteral("target_selector"), QStringLiteral("config_menu"),
      QStringLiteral("rank_spin"),       QStringLiteral("separator"),
      QStringLiteral("build"),           QStringLiteral("run"),
      QStringLiteral("continue"),        QStringLiteral("step_over"),
      QStringLiteral("step_into"),       QStringLiteral("step_out"),
      QStringLiteral("pause"),           QStringLiteral("stop"),
      QStringLiteral("record"),          QStringLiteral("flex_spacer"),
      QStringLiteral("address_nav"),     QStringLiteral("search_everywhere"),
      QStringLiteral("perspectives")};
  if (out == kLegacyDefault || out == kLegacyFlexDefault || out == kLegacyUnseparatedDefault) {
    return ConfigManager::defaultToolbarLayout();
  }
  return out;
}
}  // namespace

/** @brief Reads `[toolbar] layout` from `config.toml` (falling back to `QSettings` or `defaultToolbarLayout()`). */
QStringList ConfigManager::toolbarLayout() const {
  auto readArr = [](const toml::array* arr) -> QStringList {
    if (!arr) return {};
    QStringList raw;
    for (const auto& node : *arr) {
      if (auto sv = node.value<std::string>()) raw.append(QString::fromStdString(*sv));
    }
    return normalizeToolbarTokens(raw);
  };
  if (const auto* tbTbl = m_tomlState->config["toolbar"].as_table()) {
    const QStringList norm = readArr((*tbTbl)["layout"].as_array());
    if (!norm.isEmpty()) return norm;
  }
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("ui/toolbar_layout"))) {
    const QStringList norm = normalizeToolbarTokens(s.value(QStringLiteral("ui/toolbar_layout")).toStringList());
    if (!norm.isEmpty()) return norm;
  }
  return defaultToolbarLayout();
}

/** @brief Persists `[toolbar] layout` to `config.toml` and `QSettings`, then broadcasts `toolbarLayoutChanged()`. */
void ConfigManager::setToolbarLayout(const QStringList& items) {
  QStringList norm = normalizeToolbarTokens(items);
  if (norm.isEmpty()) norm = defaultToolbarLayout();
  toml::array arr;
  for (const QString& tok : norm) arr.push_back(tok.toStdString());
  ensureChildTable(m_tomlState->config, "toolbar").insert_or_assign("layout", std::move(arr));
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("ui/toolbar_layout"), norm);
  s.sync();
  toolbarLayoutChanged();
}

namespace {
QString normalizeExecutionButtonSize(const QString& raw) {
  const QString v = raw.trimmed().toLower();
  if (v == QStringLiteral("compact")) return QStringLiteral("compact");
  if (v == QStringLiteral("large")) return QStringLiteral("large");
  if (v == QStringLiteral("standard") || v == QStringLiteral("medium") || v == QStringLiteral("default")) {
    return QStringLiteral("standard");
  }
  return QString();
}
}  // namespace

/** @brief Reads `[toolbar] show_execution_button_labels` from `config.toml` (falling back to `QSettings` or `false`). */
bool ConfigManager::showExecutionButtonLabels() const {
  if (const auto* tbTbl = m_tomlState->config["toolbar"].as_table()) {
    if (auto bv = (*tbTbl)["show_execution_button_labels"].value<bool>()) return *bv;
  }
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  return s.value(QStringLiteral("toolbar/show_execution_button_labels"), false).toBool();
}

/** @brief Persists `[toolbar] show_execution_button_labels` to `config.toml` and `QSettings`, then notifies live listeners. */
void ConfigManager::setShowExecutionButtonLabels(bool enabled) {
  ensureChildTable(m_tomlState->config, "toolbar").insert_or_assign("show_execution_button_labels", enabled);
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("toolbar/show_execution_button_labels"), enabled);
  s.sync();
  std::erase_if(m_executionToolbarStyleListeners, [](const auto& entry) { return entry.first.isNull(); });
  const auto snapshot = m_executionToolbarStyleListeners;
  for (const auto& entry : snapshot) {
    if (!entry.first.isNull() && entry.second) entry.second();
  }
}

/** @brief Reads `[toolbar] execution_button_size` from `config.toml` (falling back to `QSettings` or `"standard"`). */
QString ConfigManager::executionButtonSize() const {
  if (const auto* tbTbl = m_tomlState->config["toolbar"].as_table()) {
    if (auto sv = (*tbTbl)["execution_button_size"].value<std::string>()) {
      const QString norm = normalizeExecutionButtonSize(QString::fromStdString(*sv));
      if (!norm.isEmpty()) return norm;
    }
  }
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("toolbar/execution_button_size"))) {
    const QString norm = normalizeExecutionButtonSize(s.value(QStringLiteral("toolbar/execution_button_size")).toString());
    if (!norm.isEmpty()) return norm;
  }
  return QStringLiteral("standard");
}

/** @brief Persists `[toolbar] execution_button_size` to `config.toml` and `QSettings`, then notifies live listeners. */
void ConfigManager::setExecutionButtonSize(const QString& size) {
  QString norm = normalizeExecutionButtonSize(size);
  if (norm.isEmpty()) norm = QStringLiteral("standard");
  ensureChildTable(m_tomlState->config, "toolbar").insert_or_assign("execution_button_size", norm.toStdString());
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("toolbar/execution_button_size"), norm);
  s.sync();
  std::erase_if(m_executionToolbarStyleListeners, [](const auto& entry) { return entry.first.isNull(); });
  const auto snapshot = m_executionToolbarStyleListeners;
  for (const auto& entry : snapshot) {
    if (!entry.first.isNull() && entry.second) entry.second();
  }
}

namespace {
QString normalizeSearchPopupPreset(const QString& raw) {
  const QString v = raw.trimmed().toLower();
  if (v == QStringLiteral("small") || v == QStringLiteral("s")) return QStringLiteral("small");
  if (v == QStringLiteral("medium") || v == QStringLiteral("m")) return QStringLiteral("medium");
  if (v == QStringLiteral("xlarge") || v == QStringLiteral("x-large") || v == QStringLiteral("xl")) return QStringLiteral("xlarge");
  if (v == QStringLiteral("large") || v == QStringLiteral("l")) return QStringLiteral("large");
  return QString();
}
}  // namespace

/** @brief Reads `[ui] search_popup_size` from `config.toml` (falling back to `QSettings` or `"large"`). */
QString ConfigManager::searchPopupSize() const {
  if (const auto* uiTbl = m_tomlState->config["ui"].as_table()) {
    if (auto sv = (*uiTbl)["search_popup_size"].value<std::string>()) {
      const QString norm = normalizeSearchPopupPreset(QString::fromStdString(*sv));
      if (!norm.isEmpty()) return norm;
    }
  }
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("ui/search_popup_size"))) {
    const QString norm = normalizeSearchPopupPreset(s.value(QStringLiteral("ui/search_popup_size")).toString());
    if (!norm.isEmpty()) return norm;
  }
  return QStringLiteral("large");
}

/** @brief Persists `[ui] search_popup_size` to `config.toml` and `QSettings`, then notifies live listeners. */
void ConfigManager::setSearchPopupSize(const QString& preset) {
  QString norm = normalizeSearchPopupPreset(preset);
  if (norm.isEmpty()) norm = QStringLiteral("large");
  ensureChildTable(m_tomlState->config, "ui").insert_or_assign("search_popup_size", norm.toStdString());
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("ui/search_popup_size"), norm);
  s.sync();
  std::vector<std::pair<QPointer<QObject>, std::function<void(const QString&)>>> snapshot;
  snapshot.reserve(m_searchPopupSizeListeners.size());
  std::erase_if(m_searchPopupSizeListeners, [](const auto& entry) { return entry.first.isNull(); });
  snapshot = m_searchPopupSizeListeners;
  for (const auto& entry : snapshot) {
    if (!entry.first.isNull() && entry.second) entry.second(norm);
  }
}

/** @brief Retrieves embedded terminal shell and font settings from `config.toml` (falling back to `QSettings` and `$SHELL`). */
TerminalSettings ConfigManager::terminalSettings() const {
  TerminalSettings ts;
  QString defaultShell = qEnvironmentVariable("SHELL").trimmed();
  if (defaultShell.isEmpty()) {
    defaultShell = QStringLiteral("/bin/bash");
  }

  QString shellPath;
  if (const auto* termTbl = m_tomlState->config["terminal"].as_table()) {
    if (auto sv = (*termTbl)["shell_path"].value<std::string>()) {
      shellPath = QString::fromStdString(*sv).trimmed();
    }
    if (auto fv = (*termTbl)["font_family"].value<std::string>()) {
      const QString f = QString::fromStdString(*fv).trimmed();
      if (!f.isEmpty()) ts.fontFamily = f;
    }
    if (auto sz = (*termTbl)["font_size"].value<int64_t>(); sz && *sz > 0) {
      ts.fontSize = static_cast<int>(*sz);
    }
    if (auto cs = (*termTbl)["color_scheme"].value<std::string>()) {
      ts.colorSchemeOverride = QString::fromStdString(*cs).trimmed();
    }
  }

  if (ts.colorSchemeOverride.isEmpty()) {
    QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
    ts.colorSchemeOverride = s.value(QStringLiteral("terminal/color_scheme")).toString().trimmed();
  }
  if (ts.colorSchemeOverride.compare(QStringLiteral("auto"), Qt::CaseInsensitive) == 0) {
    ts.colorSchemeOverride.clear();
  }

  if (shellPath.isEmpty()) {
    QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
    shellPath = s.value(QStringLiteral("terminal/shell_path")).toString().trimmed();
  }
  ts.shellPath = shellPath.isEmpty() ? defaultShell : shellPath;

  if (ts.fontFamily.trimmed().isEmpty()) {
    QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
    const QString iniFont = s.value(QStringLiteral("terminal/font_family")).toString().trimmed();
    ts.fontFamily = iniFont.isEmpty() ? QStringLiteral("FiraCode Nerd Font") : iniFont;
  }
  if (ts.fontSize <= 0) {
    QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
    ts.fontSize = (std::max)(1, s.value(QStringLiteral("terminal/font_size"), 12).toInt());
  }
  return ts;
}

/** @brief Persists embedded terminal shell and font settings to `config.toml` and `QSettings`. */
void ConfigManager::saveTerminalSettings(const TerminalSettings& ts) {
  const QString trimmedShell = ts.shellPath.trimmed();
  const QString trimmedFont = ts.fontFamily.trimmed().isEmpty()
                                  ? QStringLiteral("FiraCode Nerd Font")
                                  : ts.fontFamily.trimmed();
  const int safeSize = (std::max)(1, ts.fontSize);

  const QString trimmedScheme =
      (ts.colorSchemeOverride.trimmed().compare(QStringLiteral("auto"), Qt::CaseInsensitive) == 0)
          ? QString()
          : ts.colorSchemeOverride.trimmed();

  auto& table = ensureChildTable(m_tomlState->config, "terminal");
  table.insert_or_assign("shell_path", trimmedShell.toStdString());
  table.insert_or_assign("font_family", trimmedFont.toStdString());
  table.insert_or_assign("font_size", safeSize);
  if (trimmedScheme.isEmpty()) {
    table.erase("color_scheme");
  } else {
    table.insert_or_assign("color_scheme", trimmedScheme.toStdString());
  }
  saveGlobalConfig();

  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (trimmedShell.isEmpty()) {
    s.remove(QStringLiteral("terminal/shell_path"));
  } else {
    s.setValue(QStringLiteral("terminal/shell_path"), trimmedShell);
  }
  if (trimmedScheme.isEmpty()) {
    s.remove(QStringLiteral("terminal/color_scheme"));
  } else {
    s.setValue(QStringLiteral("terminal/color_scheme"), trimmedScheme);
  }
  s.setValue(QStringLiteral("terminal/font_family"), trimmedFont);
  s.setValue(QStringLiteral("terminal/font_size"), safeSize);
  s.sync();
}

}  // namespace gridlock::core
