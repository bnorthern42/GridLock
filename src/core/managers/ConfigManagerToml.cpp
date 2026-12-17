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
#include "../utils/SafeFileLoader.hpp"

#include <exception>
#include <fstream>
#include <iostream>
#include <sstream>

#include <QColor>
#include <QDebug>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QIODevice>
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

  // Non-destructive one-time migration from legacy ~/.config/gridlock/gridlock/config.toml and ~/.config/GridLock/*.conf.
  if (!QFile::exists(m_globalConfigPath) && !hasConfigDirectoryOverride()) {
    const QString legacyNested = dir.filePath(QStringLiteral("gridlock/config.toml"));
    if (QFile::exists(legacyNested)) QFile::copy(legacyNested, m_globalConfigPath);
  }
  if (!QFile::exists(workstationSettingsPath()) && !hasConfigDirectoryOverride()) {
    const QString genericBase = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    for (const QString& legacyName : {QStringLiteral("GridLock/GridLockWorkstation.conf"), QStringLiteral("GridLock/Workstation.conf")}) {
      const QString legacyFile = QDir(genericBase).filePath(legacyName);
      if (!QFile::exists(legacyFile)) continue;
      QSettings oldS(legacyFile, QSettings::IniFormat);
      QSettings newS(workstationSettingsPath(), QSettings::IniFormat);
      for (const QString& k : oldS.allKeys()) newS.setValue(k, oldS.value(k));
      newS.sync();
      break;
    }
  }

  // Seed a default `config.toml` if none exists on disk yet.
  if (!QFile::exists(m_globalConfigPath)) {
    QFile file(m_globalConfigPath);
    if (file.open(QIODevice::WriteOnly | QIODevice::Text)) {
      QTextStream out(&file);
      out << "[global]\nclangd_path = \"clangd\"\ndap_adapter_path = \"lldb-dap\"\ngdb_path = \"gdb\"\nmpi_launch_args = \"--oversubscribe\"\n\n"
          << "[theme.source]\nbackground = \"#1e1e1e\"\ntext = \"#f0f0f0\"\nactive_line = \"#505000\"\n\n"
          << "[theme.assembly]\nopcode = \"#00ff7f\"\nregister = \"#ff7f50\"\naddress = \"#555555\"\n\n"
          << "[debugger]\ndefault_ranks = 2\ngdb_path = \"gdb\"\n\n"
          << "[ui]\npreferred_monitor = \"\"\nopen_unfocused = false\nshow_menubar_window_controls = false\n";
      file.close();
    }
  }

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
  }
}

/** @brief Atomically serializes the in-memory `m_tomlState->config` TOML table to `m_globalConfigPath`. */
void ConfigManager::saveGlobalConfig() {
  std::ostringstream oss;
  oss << m_tomlState->config << "\n";
  const QByteArray payload = QByteArray::fromStdString(oss.str());
  const QFileInfo fi(m_globalConfigPath);
  if (!fi.dir().exists()) fi.dir().mkpath(QStringLiteral("."));
  QSaveFile saveFile(m_globalConfigPath);
  if (saveFile.open(QIODevice::WriteOnly | QIODevice::Text) &&
      saveFile.write(payload) == payload.size()) {
    (void)saveFile.commit();
  }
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

/** @brief Returns `[global] clangd_path` from `config.toml`. */
QString ConfigManager::globalClangdPath() const {
  return QString::fromStdString(m_tomlState->config["global"]["clangd_path"].value_or("clangd"));
}

namespace {
toml::table& ensureChildTable(toml::table& parent, std::string_view key) {
  if (!parent.contains(key) || !parent[key].is_table()) {
    parent.insert_or_assign(key, toml::table{});
  }
  return *parent[key].as_table();
}
}  // namespace

/** @brief Sets `[global] clangd_path` in `config.toml` and flushes to disk. */
void ConfigManager::setGlobalClangdPath(const QString& path) {
  ensureChildTable(m_tomlState->config, "global").insert_or_assign("clangd_path", path.toStdString());
  saveGlobalConfig();
}

/** @brief Returns `[global] dap_adapter_path` from `config.toml`. */
QString ConfigManager::globalDapAdapterPath() const {
  return QString::fromStdString(m_tomlState->config["global"]["dap_adapter_path"].value_or("lldb-dap"));
}

/** @brief Sets `[global] dap_adapter_path` in `config.toml` and flushes to disk. */
void ConfigManager::setGlobalDapAdapterPath(const QString& path) {
  ensureChildTable(m_tomlState->config, "global").insert_or_assign("dap_adapter_path", path.toStdString());
  saveGlobalConfig();
}

/** @brief Returns `[global] gdb_path` from `config.toml`. */
QString ConfigManager::globalGdbPath() const {
  return QString::fromStdString(m_tomlState->config["global"]["gdb_path"].value_or("gdb"));
}

/** @brief Sets `[global] gdb_path` in `config.toml` and flushes to disk. */
void ConfigManager::setGlobalGdbPath(const QString& path) {
  ensureChildTable(m_tomlState->config, "global").insert_or_assign("gdb_path", path.toStdString());
  saveGlobalConfig();
}

/** @brief Returns `[global] mpi_launch_args` from `config.toml`. */
QString ConfigManager::globalMpiArgs() const {
  return QString::fromStdString(m_tomlState->config["global"]["mpi_launch_args"].value_or("--oversubscribe"));
}

/** @brief Sets `[global] mpi_launch_args` in `config.toml` and flushes to disk. */
void ConfigManager::setGlobalMpiArgs(const QString& args) {
  ensureChildTable(m_tomlState->config, "global").insert_or_assign("mpi_launch_args", args.toStdString());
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

/** @brief Reads `[ui] toolbar_layout` from `config.toml` (falling back to `QSettings` or `defaultToolbarLayout()`). */
QStringList ConfigManager::toolbarLayout() const {
  if (const auto* uiTbl = m_tomlState->config["ui"].as_table()) {
    if (const auto* arr = (*uiTbl)["toolbar_layout"].as_array()) {
      QStringList raw;
      for (const auto& node : *arr) {
        if (auto sv = node.value<std::string>()) raw.append(QString::fromStdString(*sv));
      }
      const QStringList norm = normalizeToolbarTokens(raw);
      if (!norm.isEmpty()) return norm;
    }
  }
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("ui/toolbar_layout"))) {
    const QStringList norm = normalizeToolbarTokens(s.value(QStringLiteral("ui/toolbar_layout")).toStringList());
    if (!norm.isEmpty()) return norm;
  }
  return defaultToolbarLayout();
}

/** @brief Persists `[ui] toolbar_layout` to `config.toml` and `QSettings`, then broadcasts `toolbarLayoutChanged()`. */
void ConfigManager::setToolbarLayout(const QStringList& items) {
  QStringList norm = normalizeToolbarTokens(items);
  if (norm.isEmpty()) norm = defaultToolbarLayout();
  toml::array arr;
  for (const QString& tok : norm) arr.push_back(tok.toStdString());
  ensureChildTable(m_tomlState->config, "ui").insert_or_assign("toolbar_layout", std::move(arr));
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
  table.insert_or_assign("color_scheme", trimmedScheme.toStdString());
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

/** @brief Reads `[plugins] disabled_ids` from `config.toml` (falling back to `QSettings`). */
QStringList ConfigManager::disabledPluginIds() const {
  QStringList out;
  auto appendUnique = [&out](const QString& raw) {
    const QString trimmed = raw.trimmed();
    if (!trimmed.isEmpty() && !out.contains(trimmed)) out.append(trimmed);
  };
  if (const auto* plugTbl = m_tomlState->config["plugins"].as_table()) {
    if (const auto* arr = (*plugTbl)["disabled_ids"].as_array()) {
      for (const auto& node : *arr) {
        if (auto sv = node.value<std::string>()) appendUnique(QString::fromStdString(*sv));
      }
      return out;
    }
  }
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  for (const QString& id : s.value(QStringLiteral("plugins/disabled_ids")).toStringList()) {
    appendUnique(id);
  }
  return out;
}

/** @brief Persists `[plugins] disabled_ids` to `config.toml` and `QSettings`. */
void ConfigManager::setDisabledPluginIds(const QStringList& ids) {
  QStringList norm;
  for (const QString& raw : ids) {
    const QString trimmed = raw.trimmed();
    if (!trimmed.isEmpty() && !norm.contains(trimmed)) norm.append(trimmed);
  }
  toml::array arr;
  for (const QString& id : norm) arr.push_back(id.toStdString());
  ensureChildTable(m_tomlState->config, "plugins").insert_or_assign("disabled_ids", std::move(arr));
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("plugins/disabled_ids"), norm);
  s.sync();
}

namespace {
QString resolveCanonicalPathKey(const QString& rawPath) {
  const QString trimmed = rawPath.trimmed();
  if (trimmed.isEmpty()) return QString();
  const QFileInfo fi(trimmed);
  return !fi.canonicalFilePath().isEmpty() ? fi.canonicalFilePath() : QDir::cleanPath(fi.absoluteFilePath());
}
}  // namespace

/** @brief Reads `workspace_disabled_ids` for the active workspace from user-global `config.toml`. */
QStringList ConfigManager::workspaceDisabledPluginIds() const {
  QStringList out;
  const QString wsKey = resolveCanonicalPathKey(m_workspacePath);
  if (wsKey.isEmpty()) return out;
  const auto* plugTbl = m_tomlState->config["plugins"].as_table();
  const auto* wsMap = plugTbl ? (*plugTbl)["workspaces"].as_table() : nullptr;
  const auto* wsEntry = wsMap ? (*wsMap)[wsKey.toStdString()].as_table() : nullptr;
  const auto* arr = wsEntry ? (*wsEntry)["workspace_disabled_ids"].as_array() : nullptr;
  if (!arr) return out;
  for (const auto& node : *arr) {
    if (auto sv = node.value<std::string>()) {
      const QString id = QString::fromStdString(*sv).trimmed();
      if (!id.isEmpty() && !out.contains(id)) out.append(id);
    }
  }
  return out;
}

/** @brief Persists `workspace_disabled_ids` under `[plugins.workspaces."<path>"]` in `config.toml`. */
void ConfigManager::setWorkspaceDisabledPluginIds(const QStringList& ids) {
  const QString wsKey = resolveCanonicalPathKey(m_workspacePath);
  if (wsKey.isEmpty()) return;
  QStringList norm;
  for (const QString& raw : ids) {
    if (const QString t = raw.trimmed(); !t.isEmpty() && !norm.contains(t)) norm.append(t);
  }
  toml::array arr;
  for (const QString& id : norm) arr.push_back(id.toStdString());
  auto& wsEntry = ensureChildTable(ensureChildTable(ensureChildTable(m_tomlState->config, "plugins"), "workspaces"),
                                   wsKey.toStdString());
  wsEntry.insert_or_assign("workspace_disabled_ids", std::move(arr));
  saveGlobalConfig();
}

/** @brief Checks `[plugins.trusted_workspace_binaries]` in user-global `config.toml` for exact SHA-256 match. */
bool ConfigManager::isWorkspacePluginTrusted(const QString& canonicalPath, const QString& sha256Hex) const {
  const QString pathKey = resolveCanonicalPathKey(canonicalPath), normSha = sha256Hex.trimmed().toLower();
  if (pathKey.isEmpty() || normSha.isEmpty()) return false;
  const auto* plugTbl = m_tomlState->config["plugins"].as_table();
  const auto* trustTbl = plugTbl ? (*plugTbl)["trusted_workspace_binaries"].as_table() : nullptr;
  if (!trustTbl) return false;
  if (auto sv = (*trustTbl)[pathKey.toStdString()].value<std::string>()) {
    return QString::fromStdString(*sv).trimmed().toLower() == normSha;
  }
  return false;
}

/** @brief Approves @p canonicalPath with lowercase @p sha256Hex in `[plugins.trusted_workspace_binaries]`. */
void ConfigManager::trustWorkspacePlugin(const QString& canonicalPath, const QString& sha256Hex) {
  const QString pathKey = resolveCanonicalPathKey(canonicalPath), normSha = sha256Hex.trimmed().toLower();
  if (pathKey.isEmpty() || normSha.isEmpty()) return;
  ensureChildTable(ensureChildTable(m_tomlState->config, "plugins"), "trusted_workspace_binaries")
      .insert_or_assign(pathKey.toStdString(), normSha.toStdString());
  saveGlobalConfig();
}

/** @brief Revokes workspace plugin trust for @p canonicalPath in user-global `config.toml`. */
void ConfigManager::revokeWorkspacePluginTrust(const QString& canonicalPath) {
  const QString pathKey = resolveCanonicalPathKey(canonicalPath);
  if (pathKey.isEmpty()) return;
  if (auto* plugTbl = m_tomlState->config["plugins"].as_table()) {
    if (auto* trustTbl = (*plugTbl)["trusted_workspace_binaries"].as_table()) {
      trustTbl->erase(pathKey.toStdString());
      saveGlobalConfig();
    }
  }
}

QByteArray ConfigManager::eventPointsJson(const QString& targetExecutable) const {
  QString targetKey = targetExecutable;
  if (!m_workspacePath.isEmpty()) {
    if (targetKey.isEmpty()) targetKey = QString::fromStdString(loadProjectSettings().targetBinary);
    const QString workspaceFile = QDir(m_workspacePath).filePath(QStringLiteral(".gridlock/workspace.toml"));
    try {
      toml::table tbl = toml::parse_file(workspaceFile.toStdString());
      if (const auto* epTbl = tbl["event_points"].as_table()) {
        if (const auto* node = epTbl->get(targetKey.toStdString()); node && node->is_string()) {
          return QByteArray::fromStdString(node->as_string()->get());
        }
        if (const auto* defNode = epTbl->get("default"); defNode && defNode->is_string()) {
          return QByteArray::fromStdString(defNode->as_string()->get());
        }
      }
    } catch (...) {
    }
    return {};
  }
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  return s.value(QStringLiteral("event_points/%1").arg(targetKey.isEmpty() ? QStringLiteral("default") : targetKey))
      .toByteArray();
}

void ConfigManager::saveEventPointsJson(const QByteArray& jsonUtf8, const QString& targetExecutable) {
  QString targetKey = targetExecutable;
  if (!m_workspacePath.isEmpty()) {
    if (targetKey.isEmpty()) targetKey = QString::fromStdString(loadProjectSettings().targetBinary);
    QDir dir(m_workspacePath);
    QDir().mkpath(dir.filePath(QStringLiteral(".gridlock")));
    const QString workspaceFile = dir.filePath(QStringLiteral(".gridlock/workspace.toml"));
    toml::table tbl;
    if (QFileInfo::exists(workspaceFile)) {
      try {
        tbl = toml::parse_file(workspaceFile.toStdString());
      } catch (...) {
        return;
      }
    }
    toml::table epTbl;
    if (const auto* existing = tbl["event_points"].as_table()) epTbl = *existing;
    epTbl.insert_or_assign(targetKey.toStdString(), jsonUtf8.toStdString());
    tbl.insert_or_assign("event_points", epTbl);
    std::ostringstream oss;
    oss << tbl;
    QSaveFile sf(workspaceFile);
    if (sf.open(QIODevice::WriteOnly | QIODevice::Text)) {
      sf.write(oss.str().c_str(), static_cast<qint64>(oss.str().size()));
      (void)sf.commit();
    }
    return;
  }
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("event_points/%1").arg(targetKey.isEmpty() ? QStringLiteral("default") : targetKey),
             jsonUtf8);
}

namespace {

constexpr std::array<const char*, 5> kSwatchRoleKeys = {
    "canvas", "header", "border", "accent", "text",
};

[[nodiscard]] QString normalizeHexColorOrEmpty(const QString& raw) {
  const QString t = raw.trimmed();
  if (t.isEmpty()) return {};
  const QColor c(t);
  return c.isValid() ? c.name(QColor::HexRgb).toLower() : QString();
}

}  // namespace

QStringList ConfigManager::customThemeSwatchOverrides(const QString& themeId) const {
  const QString id = themeId.trimmed().toLower();
  QStringList out = {QString(), QString(), QString(), QString(), QString()};
  if (id.isEmpty()) return out;

  bool foundInToml = false;
  if (const auto* appTbl = m_tomlState->config["appearance"].as_table()) {
    if (const auto* ovRoot = (*appTbl)["palette_overrides"].as_table()) {
      if (const auto* thTbl = (*ovRoot)[id.toStdString()].as_table()) {
        for (int i = 0; i < 5; ++i) {
          if (auto sv = (*thTbl)[kSwatchRoleKeys[static_cast<size_t>(i)]].value<std::string>()) {
            const QString norm = normalizeHexColorOrEmpty(QString::fromStdString(*sv));
            if (!norm.isEmpty()) {
              out[i] = norm;
              foundInToml = true;
            }
          }
        }
      }
    }
  }
  if (foundInToml) return out;

  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  for (int i = 0; i < 5; ++i) {
    const QString key = QStringLiteral("appearance/palette_overrides/%1/%2")
                            .arg(id, QLatin1String(kSwatchRoleKeys[static_cast<size_t>(i)]));
    const QString norm = normalizeHexColorOrEmpty(s.value(key).toString());
    if (!norm.isEmpty()) out[i] = norm;
  }
  return out;
}

void ConfigManager::setCustomThemeSwatchOverrides(const QString& themeId,
                                                  const QStringList& swatchOverrides) {
  const QString id = themeId.trimmed().toLower();
  if (id.isEmpty()) return;

  QStringList normalized = {QString(), QString(), QString(), QString(), QString()};
  bool anyValid = false;
  for (int i = 0; i < 5 && i < swatchOverrides.size(); ++i) {
    normalized[i] = normalizeHexColorOrEmpty(swatchOverrides[i]);
    if (!normalized[i].isEmpty()) anyValid = true;
  }
  if (!anyValid) {
    clearCustomThemeSwatchOverrides(id);
    return;
  }

  auto& appTbl = ensureChildTable(m_tomlState->config, "appearance");
  auto& ovRoot = ensureChildTable(appTbl, "palette_overrides");
  toml::table thTbl;
  for (int i = 0; i < 5; ++i) {
    if (!normalized[i].isEmpty()) {
      thTbl.insert_or_assign(kSwatchRoleKeys[static_cast<size_t>(i)],
                             normalized[i].toStdString());
    }
  }
  ovRoot.insert_or_assign(id.toStdString(), std::move(thTbl));
  saveGlobalConfig();

  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  for (int i = 0; i < 5; ++i) {
    const QString key = QStringLiteral("appearance/palette_overrides/%1/%2")
                            .arg(id, QLatin1String(kSwatchRoleKeys[static_cast<size_t>(i)]));
    if (normalized[i].isEmpty()) {
      s.remove(key);
    } else {
      s.setValue(key, normalized[i]);
    }
  }
  s.sync();
}

void ConfigManager::clearCustomThemeSwatchOverrides(const QString& themeId) {
  const QString id = themeId.trimmed().toLower();
  if (id.isEmpty()) return;

  if (auto* appTbl = m_tomlState->config["appearance"].as_table()) {
    if (auto* ovRoot = (*appTbl)["palette_overrides"].as_table()) {
      ovRoot->erase(id.toStdString());
    }
  }
  saveGlobalConfig();

  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.remove(QStringLiteral("appearance/palette_overrides/%1").arg(id));
  s.sync();
}

bool ConfigManager::hasCustomThemeSwatchOverrides(const QString& themeId) const {
  for (const QString& hex : customThemeSwatchOverrides(themeId)) {
    if (!hex.isEmpty()) return true;
  }
  return false;
}

CaliperConfig ConfigManager::caliperConfig() const {
  CaliperConfig cfg;
  if (!m_tomlState) return cfg;
  if (const auto* tbl = m_tomlState->config["caliper"].as_table()) {
    const std::string presetStr = (*tbl)["preset"].value_or(std::string("off"));
    cfg.preset = caliperPresetFromString(QString::fromStdString(presetStr));
    cfg.customConfig = QString::fromStdString((*tbl)["custom_config"].value_or(std::string()));
    cfg.outputFilePath = QString::fromStdString((*tbl)["output_path"].value_or(std::string()));
    cfg.preloadLibPath = QString::fromStdString((*tbl)["preload_lib_path"].value_or(std::string()));
  }
  return cfg;
}

void ConfigManager::saveCaliperConfig(const CaliperConfig& cfg) {
  if (!m_tomlState) return;
  if (m_globalConfigPath.isEmpty()) {
    loadConfig();
  }
  toml::table tbl;
  tbl.insert_or_assign("preset", caliperPresetToString(cfg.preset).toStdString());
  tbl.insert_or_assign("custom_config", cfg.customConfig.trimmed().toStdString());
  tbl.insert_or_assign("output_path", cfg.outputFilePath.trimmed().toStdString());
  tbl.insert_or_assign("preload_lib_path", cfg.preloadLibPath.trimmed().toStdString());
  m_tomlState->config.insert_or_assign("caliper", std::move(tbl));
  saveGlobalConfig();
}

bool ConfigManager::inlayHintBlockEnd() const {
  if (m_tomlState) if (const auto* ed = m_tomlState->config["editor"].as_table()) if (const auto* v = ed->get("inlay_hint_block_end"); v && v->is_boolean()) return v->as_boolean()->get();
  return QSettings(debuggerSettingsPath(), QSettings::IniFormat).value(QStringLiteral("editor/inlay_hint_block_end"), false).toBool();
}
void ConfigManager::setInlayHintBlockEnd(bool enabled) {
  toml::table ed; if (const auto* ex = m_tomlState->config["editor"].as_table()) ed = *ex;
  ed.insert_or_assign("inlay_hint_block_end", enabled); m_tomlState->config.insert_or_assign("editor", ed); saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat); s.setValue(QStringLiteral("editor/inlay_hint_block_end"), enabled); s.sync();
}
bool ConfigManager::inlayHintDefaultArguments() const {
  if (m_tomlState) if (const auto* ed = m_tomlState->config["editor"].as_table()) if (const auto* v = ed->get("inlay_hint_default_arguments"); v && v->is_boolean()) return v->as_boolean()->get();
  return QSettings(debuggerSettingsPath(), QSettings::IniFormat).value(QStringLiteral("editor/inlay_hint_default_arguments"), false).toBool();
}
void ConfigManager::setInlayHintDefaultArguments(bool enabled) {
  toml::table ed; if (const auto* ex = m_tomlState->config["editor"].as_table()) ed = *ex;
  ed.insert_or_assign("inlay_hint_default_arguments", enabled); m_tomlState->config.insert_or_assign("editor", ed); saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat); s.setValue(QStringLiteral("editor/inlay_hint_default_arguments"), enabled); s.sync();
}
int ConfigManager::inlayHintTypeNameLimit() const {
  if (m_tomlState) if (const auto* ed = m_tomlState->config["editor"].as_table()) if (const auto* v = ed->get("inlay_hint_type_name_limit"); v && v->is_integer()) return static_cast<int>(v->as_integer()->get());
  return QSettings(debuggerSettingsPath(), QSettings::IniFormat).value(QStringLiteral("editor/inlay_hint_type_name_limit"), 24).toInt();
}
void ConfigManager::setInlayHintTypeNameLimit(int limit) {
  const int clamped = std::clamp(limit, 0, 128);
  toml::table ed; if (const auto* ex = m_tomlState->config["editor"].as_table()) ed = *ex;
  ed.insert_or_assign("inlay_hint_type_name_limit", static_cast<int64_t>(clamped)); m_tomlState->config.insert_or_assign("editor", ed); saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat); s.setValue(QStringLiteral("editor/inlay_hint_type_name_limit"), clamped); s.sync();
}

}  // namespace gridlock::core
