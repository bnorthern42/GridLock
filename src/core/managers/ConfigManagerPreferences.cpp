/**
 * @file ConfigManagerPreferences.cpp
 * @brief Workspace/global editor, appearance, VCS, recent-session, shortcut, and listener preferences.
 */

#include "ConfigManager.hpp"
#include "ConfigTomlState.hpp"
#include "../utils/GridlockLog.hpp"

#include <algorithm>
#include <string_view>

#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QKeySequence>
#include <QSettings>

namespace gridlock::core {

namespace {

QString normalizeRecentPath(const QString& raw) {
  const QString t = raw.trimmed();
  if (t.isEmpty()) return QString();
  const QFileInfo fi(t);
  return !fi.canonicalFilePath().isEmpty() ? fi.canonicalFilePath() : QDir::cleanPath(fi.absoluteFilePath());
}

bool readEditorBoolPref(const toml::table& root, const QString& iniPath,
                        const QString& iniKey, std::string_view tomlKey, bool defVal) {
  const QSettings s(iniPath, QSettings::IniFormat);
  if (s.contains(iniKey)) return s.value(iniKey, defVal).toBool();
  if (const auto* ed = root["editor"].as_table()) {
    if (const auto* v = ed->get(tomlKey); v && v->is_boolean()) return v->as_boolean()->get();
  }
  return defVal;
}

}  // namespace

using detail::loadTomlForUpdate;
using detail::writeTomlAtomically;

QString ConfigManager::themeName() const {
  if (!m_workspacePath.isEmpty()) {
    try {
      auto tbl = toml::parse_file(QDir(m_workspacePath).filePath(QStringLiteral(".gridlock/workspace.toml")).toStdString());
      if (auto* app = tbl["appearance"].as_table()) {
        if (auto val = app->get("theme"); val && val->is_string()) return QString::fromStdString(val->as_string()->get());
        if (auto val = app->get("theme_id"); val && val->is_string()) return QString::fromStdString(val->as_string()->get());
      }
      if (auto* thm = tbl["theme"].as_table()) if (auto val = thm->get("name"); val && val->is_string()) return QString::fromStdString(val->as_string()->get());
    } catch (...) {}
  }
  if (const auto* app = m_tomlState->config["appearance"].as_table()) {
    if (auto sv = (*app)["theme"].value<std::string>(); sv && !sv->empty()) {
      return QString::fromStdString(*sv).trimmed();
    }
  }
  QSettings ds(debuggerSettingsPath(), QSettings::IniFormat);
  const QString t = ds.value(QStringLiteral("appearance/theme_id"), ds.value(QStringLiteral("appearance/theme"))).toString().trimmed();
  return t.isEmpty() ? QStringLiteral("gridlock_slate") : t;
}

void ConfigManager::setThemeName(const QString& name) {
  const QString id = name.trimmed().isEmpty() ? QStringLiteral("gridlock_slate") : name.trimmed();
  if (!m_workspacePath.isEmpty()) {
    QDir dir(m_workspacePath); dir.mkpath(QStringLiteral(".gridlock"));
    const QString wf = dir.filePath(QStringLiteral(".gridlock/workspace.toml"));
    toml::table tbl;
    if (loadTomlForUpdate(wf, tbl)) {
      toml::table appTbl; if (auto* ex = tbl["appearance"].as_table()) appTbl = *ex;
      appTbl.insert_or_assign("theme_id", id.toStdString()); tbl.insert_or_assign("appearance", appTbl);
      (void)writeTomlAtomically(wf, tbl);
    }
  }
  auto& app = detail::ensureChildTable(m_tomlState->config, "appearance");
  app.insert_or_assign("theme", id.toStdString());
  saveGlobalConfig();
  QSettings ds(debuggerSettingsPath(), QSettings::IniFormat);
  ds.setValue(QStringLiteral("appearance/theme_id"), id);
  ds.setValue(QStringLiteral("appearance/theme"), id);
  ds.sync();
}

QString ConfigManager::colorSchemeMode() const {
  if (const auto* app = m_tomlState->config["appearance"].as_table()) {
    if (auto sv = (*app)["color_scheme_mode"].value<std::string>()) {
      const QString norm = QString::fromStdString(*sv).trimmed().toLower();
      if (norm == QLatin1String("dark") || norm == QLatin1String("light") || norm == QLatin1String("auto")) {
        return norm;
      }
    }
  }
  return QStringLiteral("auto");
}

void ConfigManager::setColorSchemeMode(const QString& mode) {
  const QString low = mode.trimmed().toLower();
  const QString norm = (low == QLatin1String("dark") || low == QLatin1String("light")) ? low : QStringLiteral("auto");
  auto& app = detail::ensureChildTable(m_tomlState->config, "appearance");
  app.insert_or_assign("color_scheme_mode", norm.toStdString());
  saveGlobalConfig();
}

QString ConfigManager::debuggerEngine() const {
  if (!m_debuggerEngine.trimmed().isEmpty()) return m_debuggerEngine.trimmed();
  if (!m_workspacePath.isEmpty()) {
    try {
      auto tbl = toml::parse_file(QDir(m_workspacePath).filePath(QStringLiteral(".gridlock/workspace.toml")).toStdString());
      if (auto* dbg = tbl["debugger"].as_table()) if (auto val = dbg->get("engine"); val && val->is_string()) { const QString eng = QString::fromStdString(val->as_string()->get()).trimmed(); if (!eng.isEmpty()) return eng; }
    } catch (...) {}
  }
  if (m_tomlState) {
    if (const auto* dbg = m_tomlState->config["debugger"].as_table()) {
      if (const auto* val = dbg->get("engine"); val && val->is_string()) {
        const QString eng = QString::fromStdString(val->as_string()->get()).trimmed();
        if (!eng.isEmpty()) return eng;
      }
    }
  }
  const QString persisted = QSettings(debuggerSettingsPath(), QSettings::IniFormat).value(QStringLiteral("debugger/engine"), QStringLiteral("gdb")).toString().trimmed();
  return persisted.isEmpty() ? QStringLiteral("gdb") : persisted;
}

void ConfigManager::setDebuggerEngine(const QString& engine) {
  const QString clean = engine.trimmed().isEmpty() ? QStringLiteral("gdb") : engine.trimmed();
  m_debuggerEngine = clean;
  if (m_tomlState) {
    detail::ensureChildTable(m_tomlState->config, "debugger").insert_or_assign("engine", clean.toStdString());
    saveGlobalConfig();
  }
  if (!m_workspacePath.isEmpty()) {
    QDir dir(m_workspacePath); dir.mkpath(QStringLiteral(".gridlock"));
    const QString wf = dir.filePath(QStringLiteral(".gridlock/workspace.toml"));
    toml::table tbl;
    if (loadTomlForUpdate(wf, tbl)) {
      toml::table dbgTbl; if (auto* ex = tbl["debugger"].as_table()) dbgTbl = *ex;
      dbgTbl.insert_or_assign("engine", clean.toStdString()); tbl.insert_or_assign("debugger", dbgTbl);
      (void)writeTomlAtomically(wf, tbl);
    }
  }
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat); s.setValue(QStringLiteral("debugger/engine"), clean); s.sync();
  if (auto* app = QCoreApplication::instance()) app->setProperty("gridlock_debugger_engine", clean);
}

bool ConfigManager::showDecompilerWithSource() const {
  if (!m_workspacePath.isEmpty()) {
    try { auto tbl = toml::parse_file(QDir(m_workspacePath).filePath(QStringLiteral(".gridlock/workspace.toml")).toStdString()); if (auto* dbg = tbl["debugger"].as_table()) if (auto v = dbg->get("show_decompiler_with_source"); v && v->is_boolean()) return v->as_boolean()->get(); } catch (...) {}
  }
  return QSettings(debuggerSettingsPath(), QSettings::IniFormat).value(QStringLiteral("debugger/show_decompiler_with_source"), false).toBool();
}

void ConfigManager::setShowDecompilerWithSource(bool show) {
  if (!m_workspacePath.isEmpty()) {
    QDir dir(m_workspacePath); dir.mkpath(QStringLiteral(".gridlock")); const QString wf = dir.filePath(QStringLiteral(".gridlock/workspace.toml"));
    toml::table tbl;
    if (loadTomlForUpdate(wf, tbl)) {
      toml::table dbgTbl; if (auto* ex = tbl["debugger"].as_table()) dbgTbl = *ex;
      dbgTbl.insert_or_assign("show_decompiler_with_source", show); tbl.insert_or_assign("debugger", dbgTbl);
      (void)writeTomlAtomically(wf, tbl);
    }
  }
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat); s.setValue(QStringLiteral("debugger/show_decompiler_with_source"), show); s.sync();
}

QString ConfigManager::defaultDisassemblyMode() const {
  if (!m_workspacePath.isEmpty()) {
    try { auto tbl = toml::parse_file(QDir(m_workspacePath).filePath(QStringLiteral(".gridlock/workspace.toml")).toStdString()); if (auto* dbg = tbl["debugger"].as_table()) if (auto v = dbg->get("default_disassembly_mode"); v && v->is_string()) return QString::fromStdString(v->as_string()->get()); } catch (...) {}
  }
  return QSettings(debuggerSettingsPath(), QSettings::IniFormat).value(QStringLiteral("debugger/default_disassembly_mode"), QStringLiteral("cfg")).toString();
}

void ConfigManager::setDefaultDisassemblyMode(const QString& mode) {
  const QString clean = mode.trimmed().isEmpty() ? QStringLiteral("cfg") : mode.trimmed().toLower();
  if (!m_workspacePath.isEmpty()) {
    QDir dir(m_workspacePath); dir.mkpath(QStringLiteral(".gridlock")); const QString wf = dir.filePath(QStringLiteral(".gridlock/workspace.toml"));
    toml::table tbl;
    if (loadTomlForUpdate(wf, tbl)) {
      toml::table dbgTbl; if (auto* ex = tbl["debugger"].as_table()) dbgTbl = *ex;
      dbgTbl.insert_or_assign("default_disassembly_mode", clean.toStdString()); tbl.insert_or_assign("debugger", dbgTbl);
      (void)writeTomlAtomically(wf, tbl);
    }
  }
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat); s.setValue(QStringLiteral("debugger/default_disassembly_mode"), clean); s.sync();
}

QString ConfigManager::telemetryDisplayFormat() const {
  if (!m_workspacePath.isEmpty()) {
    try { auto tbl = toml::parse_file(QDir(m_workspacePath).filePath(QStringLiteral(".gridlock/workspace.toml")).toStdString()); if (auto* uiTbl = tbl["ui"].as_table()) if (auto v = uiTbl->get("telemetry_display_format"); v && v->is_string()) return QString::fromStdString(v->as_string()->get()); } catch (...) {}
  }
  return QSettings(debuggerSettingsPath(), QSettings::IniFormat).value(QStringLiteral("ui/telemetry_display_format"), QStringLiteral("gb")).toString();
}

void ConfigManager::setTelemetryDisplayFormat(const QString& fmt) {
  const QString clean = fmt.trimmed().isEmpty() ? QStringLiteral("gb") : fmt.trimmed().toLower();
  if (!m_workspacePath.isEmpty()) {
    QDir dir(m_workspacePath); dir.mkpath(QStringLiteral(".gridlock")); const QString wf = dir.filePath(QStringLiteral(".gridlock/workspace.toml"));
    toml::table tbl;
    if (loadTomlForUpdate(wf, tbl)) {
      toml::table uiTbl; if (auto* ex = tbl["ui"].as_table()) uiTbl = *ex;
      uiTbl.insert_or_assign("telemetry_display_format", clean.toStdString()); tbl.insert_or_assign("ui", uiTbl);
      (void)writeTomlAtomically(wf, tbl);
    }
  }
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat); s.setValue(QStringLiteral("ui/telemetry_display_format"), clean); s.sync();
}

bool ConfigManager::showVcsStatusBadge() const {
  return QSettings(debuggerSettingsPath(), QSettings::IniFormat)
      .value(QStringLiteral("ui/show_vcs_status_badge"), true).toBool();
}

void ConfigManager::setShowVcsStatusBadge(bool enabled) {
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("ui/show_vcs_status_badge"), enabled);
  s.sync();
}

QString ConfigManager::vcsExecutablePath() const {
  return QSettings(debuggerSettingsPath(), QSettings::IniFormat)
      .value(QStringLiteral("ui/vcs_executable_path"), QString()).toString().trimmed();
}

void ConfigManager::setVcsExecutablePath(const QString& path) {
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("ui/vcs_executable_path"), path.trimmed());
  s.sync();
}

bool ConfigManager::showHiddenFiles() const {
  if (auto* ws = m_tomlState->config["workspace"].as_table()) {
    if (auto v = ws->get("show_hidden_files"); v && v->is_boolean()) {
      return v->as_boolean()->get();
    }
  }
  return QSettings(debuggerSettingsPath(), QSettings::IniFormat)
      .value(QStringLiteral("workspace/show_hidden_files"), false).toBool();
}

void ConfigManager::setShowHiddenFiles(bool show) {
  toml::table ws;
  if (auto* ex = m_tomlState->config["workspace"].as_table()) ws = *ex;
  ws.insert_or_assign("show_hidden_files", show);
  m_tomlState->config.insert_or_assign("workspace", ws);
  (void)writeTomlAtomically(configFilePath(), m_tomlState->config);
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("workspace/show_hidden_files"), show);
  s.sync();
}

QStringList ConfigManager::recentSessions() const {
  QStringList out;
  auto push = [&](const QString& raw) {
    const QString norm = normalizeRecentPath(raw);
    if (!norm.isEmpty() && QFileInfo::exists(norm) && !out.contains(norm) && out.size() < 10) out.append(norm);
  };
  if (const auto* arr = m_tomlState->state["recent_sessions"].as_array()) {
    for (const auto& elem : *arr) if (elem.is_string()) push(QString::fromStdString(elem.as_string()->get()));
  }
  if (out.isEmpty()) {
    QSettings ds(debuggerSettingsPath(), QSettings::IniFormat);
    for (const QString& p : ds.value(QStringLiteral("recentSessions")).toStringList()) push(p);
  }
  return out;
}

void ConfigManager::recordRecentSession(const QString& path) {
  const QString norm = normalizeRecentPath(path);
  if (norm.isEmpty()) return;
  QStringList entries = recentSessions();
  entries.removeAll(norm);
  entries.prepend(norm);
  while (entries.size() > 10) entries.removeLast();
  toml::array arr;
  for (const QString& e : entries) arr.push_back(e.toStdString());
  m_tomlState->state.insert_or_assign("recent_sessions", std::move(arr));
  saveState();
  QSettings ds(debuggerSettingsPath(), QSettings::IniFormat); ds.setValue(QStringLiteral("recentSessions"), entries); ds.sync();
}

void ConfigManager::clearRecentSessions() {
  m_tomlState->state.insert_or_assign("recent_sessions", toml::array{});
  saveState();
  QSettings ds(debuggerSettingsPath(), QSettings::IniFormat); ds.remove(QStringLiteral("recentSessions")); ds.sync();
}

QString ConfigManager::terminalLogLevel() const {
  QString raw;
  const QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("logging/terminal_log_level"))) {
    raw = s.value(QStringLiteral("logging/terminal_log_level"), QStringLiteral("warn")).toString();
  } else if (const auto* tbl = m_tomlState->config["logging"].as_table()) {
    if (const auto* v = tbl->get("terminal_log_level"); v && v->is_string()) {
      raw = QString::fromStdString(v->as_string()->get());
    }
  }
  const auto parsed = log::parseLogLevel(raw).value_or(log::LogLevel::Warn);
  return log::logLevelToString(parsed);
}

bool ConfigManager::formatOnSaveEnabled() const {
  return readEditorBoolPref(m_tomlState->config, debuggerSettingsPath(),
                            QStringLiteral("editor/format_on_save"), "format_on_save", false);
}

void ConfigManager::setFormatOnSaveEnabled(bool enabled) {
  toml::table edTbl;
  if (const auto* ex = m_tomlState->config["editor"].as_table()) edTbl = *ex;
  edTbl.insert_or_assign("format_on_save", enabled);
  m_tomlState->config.insert_or_assign("editor", edTbl);
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("editor/format_on_save"), enabled);
  s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
}

bool ConfigManager::showGitBlameGutter() const {
  const QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editor/show_git_blame_gutter"))) {
    return s.value(QStringLiteral("editor/show_git_blame_gutter"), false).toBool();
  }
  if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* gut = (*ed)["gutter"].as_table(); gut && gut->get("show_git_blame") && gut->get("show_git_blame")->is_boolean()) {
      return gut->get("show_git_blame")->as_boolean()->get();
    }
  }
  return false;
}

void ConfigManager::setShowGitBlameGutter(bool enabled) {
  auto& ed = detail::ensureChildTable(m_tomlState->config, "editor");
  detail::ensureChildTable(ed, "gutter").insert_or_assign("show_git_blame", enabled);
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("editor/show_git_blame_gutter"), enabled);
  s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
  const auto snap = m_gitBlameGutterListeners;
  for (const auto& [ctx, cb] : snap) {
    if (ctx && cb) cb(enabled);
  }
}

bool ConfigManager::minimapEnabled() const {
  const QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editor/minimap_enabled"))) {
    return s.value(QStringLiteral("editor/minimap_enabled"), true).toBool();
  }
  if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* v = ed->get("minimap_enabled"); v && v->is_boolean()) {
      return v->as_boolean()->get();
    }
  }
  return true;
}

void ConfigManager::setMinimapEnabled(bool enabled) {
  auto& ed = detail::ensureChildTable(m_tomlState->config, "editor");
  ed.insert_or_assign("minimap_enabled", enabled);
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("editor/minimap_enabled"), enabled);
  s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
  const auto snap = m_minimapEnabledListeners;
  for (const auto& [ctx, cb] : snap) {
    if (ctx && cb) cb(enabled);
  }
}

void ConfigManager::registerMinimapEnabledListener(QObject* context, std::function<void(bool)> callback) {
  if (!context || !callback) return;
  m_minimapEnabledListeners.erase(
      std::remove_if(m_minimapEnabledListeners.begin(), m_minimapEnabledListeners.end(),
                     [](const auto& entry) { return entry.first.isNull(); }),
      m_minimapEnabledListeners.end());
  m_minimapEnabledListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

bool ConfigManager::minimapVisible() const {
  const QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editor/minimap_visible"))) {
    return s.value(QStringLiteral("editor/minimap_visible"), true).toBool();
  }
  if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* v = ed->get("minimap_visible"); v && v->is_boolean()) {
      return v->as_boolean()->get();
    }
  }
  return true;
}

void ConfigManager::setMinimapVisible(bool visible) {
  auto& ed = detail::ensureChildTable(m_tomlState->config, "editor");
  ed.insert_or_assign("minimap_visible", visible);
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("editor/minimap_visible"), visible);
  s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
  const auto snap = m_minimapVisibleListeners;
  for (const auto& [ctx, cb] : snap) {
    if (ctx && cb) cb(visible);
  }
}

void ConfigManager::registerMinimapVisibleListener(QObject* context, std::function<void(bool)> callback) {
  if (!context || !callback) return;
  m_minimapVisibleListeners.erase(
      std::remove_if(m_minimapVisibleListeners.begin(), m_minimapVisibleListeners.end(),
                     [](const auto& entry) { return entry.first.isNull(); }),
      m_minimapVisibleListeners.end());
  m_minimapVisibleListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

QString ConfigManager::minimapScrollbarModeToString(MinimapScrollbarMode mode) {
  return (mode == MinimapScrollbarMode::ReplaceScrollbar) ? QStringLiteral("replace_scrollbar")
                                                          : QStringLiteral("both");
}

ConfigManager::MinimapScrollbarMode ConfigManager::parseMinimapScrollbarMode(const QString& raw) {
  const QString norm = raw.trimmed().toLower();
  if (norm == QLatin1String("replace_scrollbar")) return MinimapScrollbarMode::ReplaceScrollbar;
  return MinimapScrollbarMode::Both;
}

ConfigManager::MinimapScrollbarMode ConfigManager::minimapScrollbarMode() const {
  const QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editor/minimap_scrollbar_mode"))) {
    return parseMinimapScrollbarMode(
        s.value(QStringLiteral("editor/minimap_scrollbar_mode"), QStringLiteral("both")).toString());
  }
  if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* v = ed->get("minimap_scrollbar_mode"); v && v->is_string()) {
      return parseMinimapScrollbarMode(QString::fromStdString(v->as_string()->get()));
    }
  }
  return MinimapScrollbarMode::Both;
}

void ConfigManager::setMinimapScrollbarMode(MinimapScrollbarMode mode) {
  const QString serialized = minimapScrollbarModeToString(mode);
  auto& ed = detail::ensureChildTable(m_tomlState->config, "editor");
  ed.insert_or_assign("minimap_scrollbar_mode", serialized.toStdString());
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("editor/minimap_scrollbar_mode"), serialized);
  s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
  const auto snap = m_minimapScrollbarModeListeners;
  for (const auto& [ctx, cb] : snap) {
    if (ctx && cb) cb(mode);
  }
}

void ConfigManager::registerMinimapScrollbarModeListener(
    QObject* context, std::function<void(MinimapScrollbarMode)> callback) {
  if (!context || !callback) return;
  m_minimapScrollbarModeListeners.erase(
      std::remove_if(m_minimapScrollbarModeListeners.begin(), m_minimapScrollbarModeListeners.end(),
                     [](const auto& entry) { return entry.first.isNull(); }),
      m_minimapScrollbarModeListeners.end());
  m_minimapScrollbarModeListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

QString ConfigManager::leaderKeyNotation() const {
  const QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editor/leader_key"))) {
    const QString v = s.value(QStringLiteral("editor/leader_key"), QStringLiteral("Space")).toString().trimmed();
    return v.isEmpty() ? QStringLiteral("Space") : v;
  }
  if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* v = ed->get("leader_key"); v && v->is_string()) {
      const QString str = QString::fromStdString(v->as_string()->get()).trimmed();
      if (!str.isEmpty()) return str;
    }
  }
  return QStringLiteral("Space");
}

void ConfigManager::setLeaderKeyNotation(const QString& notation) {
  const QString clean = notation.trimmed().isEmpty() ? QStringLiteral("Space") : notation.trimmed();
  toml::table edTbl;
  if (const auto* ex = m_tomlState->config["editor"].as_table()) edTbl = *ex;
  edTbl.insert_or_assign("leader_key", clean.toStdString());
  m_tomlState->config.insert_or_assign("editor", edTbl);
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("editor/leader_key"), clean);
  s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
}

int ConfigManager::whatKeyDelayMs() const {
  const QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editor/what_key_delay_ms"))) {
    return std::clamp(s.value(QStringLiteral("editor/what_key_delay_ms"), 350).toInt(), 50, 3000);
  }
  if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* v = ed->get("which_key_delay_ms"); v && v->is_integer()) {
      return std::clamp(static_cast<int>(v->as_integer()->get()), 50, 3000);
    }
  }
  return 350;
}

void ConfigManager::setWhatKeyDelayMs(int delayMs) {
  const int clamped = std::clamp(delayMs, 50, 3000);
  auto& ed = detail::ensureChildTable(m_tomlState->config, "editor");
  ed.insert_or_assign("which_key_delay_ms", static_cast<int64_t>(clamped));
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("editor/what_key_delay_ms"), clamped);
  s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
}

bool ConfigManager::showCompletionPreviewDrawer() const {
  const QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editor/completion_preview_drawer"))) {
    return s.value(QStringLiteral("editor/completion_preview_drawer"), true).toBool();
  }
  if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* comp = (*ed)["completion"].as_table(); comp && comp->get("preview_drawer") && comp->get("preview_drawer")->is_boolean()) {
      return comp->get("preview_drawer")->as_boolean()->get();
    }
  }
  return true;
}

void ConfigManager::setShowCompletionPreviewDrawer(bool enabled) {
  auto& ed = detail::ensureChildTable(m_tomlState->config, "editor");
  detail::ensureChildTable(ed, "completion").insert_or_assign("preview_drawer", enabled);
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("editor/completion_preview_drawer"), enabled);
  s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
}

ConfigManager::CompletionPreviewMode ConfigManager::completionPreviewMode() const {
  auto parseMode = [](const QString& raw) -> CompletionPreviewMode {
    const QString norm = raw.trimmed().toLower();
    if (norm == QLatin1String("hover_only") || norm == QLatin1String("hover") ||
        norm == QLatin1String("on_hover")) {
      return CompletionPreviewMode::HoverOnly;
    }
    return CompletionPreviewMode::Always;
  };
  const QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editor/completion_preview_mode"))) {
    return parseMode(s.value(QStringLiteral("editor/completion_preview_mode"),
                             QStringLiteral("always")).toString());
  }
  if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* comp = (*ed)["completion"].as_table(); comp && comp->get("preview_mode") && comp->get("preview_mode")->is_string()) {
      return parseMode(QString::fromStdString(comp->get("preview_mode")->as_string()->get()));
    }
  }
  return CompletionPreviewMode::Always;
}

void ConfigManager::setCompletionPreviewMode(CompletionPreviewMode mode) {
  const char* keyVal =
      (mode == CompletionPreviewMode::HoverOnly) ? "hover_only" : "always";
  auto& ed = detail::ensureChildTable(m_tomlState->config, "editor");
  detail::ensureChildTable(ed, "completion").insert_or_assign("preview_mode", std::string(keyVal));
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("editor/completion_preview_mode"), QString::fromLatin1(keyVal));
  s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
  const auto snap = m_completionPreviewModeListeners;
  for (const auto& [ctx, cb] : snap) {
    if (ctx && cb) cb(mode);
  }
}

void ConfigManager::registerCompletionPreviewModeListener(
    QObject* context, std::function<void(CompletionPreviewMode)> callback) {
  if (!context || !callback) return;
  m_completionPreviewModeListeners.erase(
      std::remove_if(m_completionPreviewModeListeners.begin(),
                     m_completionPreviewModeListeners.end(),
                     [](const auto& entry) { return entry.first.isNull(); }),
      m_completionPreviewModeListeners.end());
  m_completionPreviewModeListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

int ConfigManager::lspCompletionMinChars() const {
  const QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editor/lsp_completion_min_chars"))) {
    return std::clamp(s.value(QStringLiteral("editor/lsp_completion_min_chars"), 3).toInt(), 1, 10);
  }
  if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* comp = (*ed)["completion"].as_table(); comp && comp->get("min_chars") && comp->get("min_chars")->is_integer()) {
      return std::clamp(static_cast<int>(comp->get("min_chars")->as_integer()->get()), 1, 10);
    }
  }
  return 3;
}

void ConfigManager::setLspCompletionMinChars(int minChars) {
  const int clamped = std::clamp(minChars, 1, 10);
  auto& ed = detail::ensureChildTable(m_tomlState->config, "editor");
  detail::ensureChildTable(ed, "completion").insert_or_assign("min_chars", static_cast<int64_t>(clamped));
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("editor/lsp_completion_min_chars"), clamped);
  s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
}

bool ConfigManager::showEdgeColumn() const {
  const QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editing/show_edge_column"))) {
    return s.value(QStringLiteral("editing/show_edge_column"), true).toBool();
  }
  if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* g = (*ed)["guides"].as_table(); g && g->get("show_edge_column") && g->get("show_edge_column")->is_boolean()) {
      return g->get("show_edge_column")->as_boolean()->get();
    }
  }
  return true;
}

void ConfigManager::setShowEdgeColumn(bool enabled) {
  auto& ed = detail::ensureChildTable(m_tomlState->config, "editor");
  detail::ensureChildTable(ed, "guides").insert_or_assign("show_edge_column", enabled);
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("editing/show_edge_column"), enabled);
  s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
}

int ConfigManager::edgeColumn() const {
  const QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editing/edge_column"))) {
    return std::clamp(s.value(QStringLiteral("editing/edge_column"), 80).toInt(), 1, 300);
  }
  if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* g = (*ed)["guides"].as_table(); g && g->get("edge_column") && g->get("edge_column")->is_integer()) {
      return std::clamp(static_cast<int>(g->get("edge_column")->as_integer()->get()), 1, 300);
    }
  }
  return 80;
}

void ConfigManager::setEdgeColumn(int column) {
  const int clamped = std::clamp(column, 1, 300);
  auto& ed = detail::ensureChildTable(m_tomlState->config, "editor");
  detail::ensureChildTable(ed, "guides").insert_or_assign("edge_column", static_cast<int64_t>(clamped));
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("editing/edge_column"), clamped);
  s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
}

QString ConfigManager::edgeColumnLineColor() const {
  auto normalizeColor = [](const QString& raw) -> QString {
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty() || !QColor::isValidColorName(trimmed)) return QString();
    const QColor c(trimmed);
    if (!c.isValid()) return QString();
    return c.name(c.alpha() < 255 ? QColor::HexArgb : QColor::HexRgb).toLower();
  };
  const QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("editing/edge_column_line_color"))) {
    return normalizeColor(s.value(QStringLiteral("editing/edge_column_line_color")).toString());
  }
  if (s.contains(QStringLiteral("editing/edge_column_shadow_color"))) {
    return normalizeColor(s.value(QStringLiteral("editing/edge_column_shadow_color")).toString());
  }
  if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* g = (*ed)["guides"].as_table()) {
      if (const auto* v = g->get("edge_column_shadow_color"); v && v->is_string()) {
        return normalizeColor(QString::fromStdString(v->as_string()->get()));
      }
    }
  }
  return QString();
}

void ConfigManager::setEdgeColumnLineColor(const QString& colorHex) {
  QString clean;
  const QString trimmed = colorHex.trimmed();
  if (!trimmed.isEmpty() && QColor::isValidColorName(trimmed)) {
    const QColor c(trimmed);
    if (c.isValid()) {
      clean = c.name(c.alpha() < 255 ? QColor::HexArgb : QColor::HexRgb).toLower();
    }
  }
  auto& ed = detail::ensureChildTable(m_tomlState->config, "editor");
  auto& g = detail::ensureChildTable(ed, "guides");
  if (clean.isEmpty()) {
    g.erase("edge_column_shadow_color");
  } else {
    g.insert_or_assign("edge_column_shadow_color", clean.toStdString());
  }
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("editing/edge_column_line_color"), clean);
  s.remove(QStringLiteral("editing/edge_column_shadow_color"));
  s.remove(QStringLiteral("editing/show_edge_column_shadow"));
  s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
}

void ConfigManager::setTerminalLogLevel(const QString& level) {
  const auto parsed = log::parseLogLevel(level).value_or(log::LogLevel::Warn);
  const QString norm = log::logLevelToString(parsed);

  toml::table logTbl;
  if (const auto* ex = m_tomlState->config["logging"].as_table()) logTbl = *ex;
  logTbl.insert_or_assign("terminal_log_level", norm.toStdString());
  m_tomlState->config.insert_or_assign("logging", logTbl);
  saveGlobalConfig();

  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("logging/terminal_log_level"), norm);
  s.sync();

  if (!log::hasRuntimeLogLevelOverride()) {
    log::setLogLevel(parsed);
  }
}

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

bool ConfigManager::isPluginDisabled(const QString& pluginId) const {
  const QString trimmed = pluginId.trimmed();
  return !trimmed.isEmpty() && disabledPluginIds().contains(trimmed);
}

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

bool ConfigManager::isPluginGloballyEnabled(const QString& pluginId) const {
  const QString trimmed = pluginId.trimmed();
  return !trimmed.isEmpty() && !disabledPluginIds().contains(trimmed);
}

void ConfigManager::setPluginGloballyEnabled(const QString& pluginId, bool enabled) {
  setPluginDisabled(pluginId, !enabled);
}

bool ConfigManager::isPluginWorkspaceEnabled(const QString& pluginId) const {
  const QString trimmed = pluginId.trimmed();
  return !trimmed.isEmpty() && !workspaceDisabledPluginIds().contains(trimmed);
}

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

bool ConfigManager::effectivePluginEnabled(const QString& pluginId) const {
  return isPluginGloballyEnabled(pluginId) && isPluginWorkspaceEnabled(pluginId);
}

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

void ConfigManager::registerToolbarLayoutListener(
    QObject* context, std::function<void(const QStringList&)> callback) {
  if (!context || !callback) return;
  m_toolbarLayoutListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

void ConfigManager::toolbarLayoutChanged() {
  const QStringList current = toolbarLayout();
  std::erase_if(m_toolbarLayoutListeners, [](const auto& entry) { return entry.first.isNull(); });
  const auto snapshot = m_toolbarLayoutListeners;
  for (const auto& entry : snapshot) {
    if (!entry.first.isNull() && entry.second) entry.second(current);
  }
}

void ConfigManager::registerExecutionToolbarStyleListener(
    QObject* context, std::function<void()> callback) {
  if (!context || !callback) return;
  m_executionToolbarStyleListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

void ConfigManager::registerSearchPopupSizeListener(
    QObject* context, std::function<void(const QString&)> callback) {
  if (!context || !callback) return;
  m_searchPopupSizeListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

void ConfigManager::registerMenuBarWindowControlsListener(
    QObject* context, std::function<void(bool)> callback) {
  if (!context || !callback) return;
  m_menuBarWindowControlsListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

void ConfigManager::registerSlurmMenuVisibilityListener(
    QObject* context, std::function<void(bool)> callback) {
  if (!context || !callback) return;
  m_slurmMenuVisibilityListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

}  // namespace gridlock::core
