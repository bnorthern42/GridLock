/**
 * @file ConfigManagerTomlTools.cpp
 * @brief TOML-backed plugin trust/enablement, event-points, theme swatch overrides, Caliper, and inlay hints.
 */

#include "ConfigManager.hpp"
#include "ConfigTomlState.hpp"

#include <algorithm>
#include <array>
#include <sstream>
#include <string>
#include <utility>

#include <QColor>
#include <QDir>
#include <QFileInfo>
#include <QIODevice>
#include <QSaveFile>
#include <QSettings>

namespace gridlock::core {

using detail::ensureChildTable;

namespace {

QString resolveCanonicalPathKey(const QString& rawPath) {
  const QString trimmed = rawPath.trimmed();
  if (trimmed.isEmpty()) return QString();
  const QFileInfo fi(trimmed);
  return !fi.canonicalFilePath().isEmpty() ? fi.canonicalFilePath() : QDir::cleanPath(fi.absoluteFilePath());
}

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

void ConfigManager::trustWorkspacePlugin(const QString& canonicalPath, const QString& sha256Hex) {
  const QString pathKey = resolveCanonicalPathKey(canonicalPath), normSha = sha256Hex.trimmed().toLower();
  if (pathKey.isEmpty() || normSha.isEmpty()) return;
  ensureChildTable(ensureChildTable(m_tomlState->config, "plugins"), "trusted_workspace_binaries")
      .insert_or_assign(pathKey.toStdString(), normSha.toStdString());
  saveGlobalConfig();
}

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

QStringList ConfigManager::trustedWorkspaces() const {
  QStringList out;
  const auto* plugTbl = m_tomlState->config["plugins"].as_table();
  const auto* arr = plugTbl ? (*plugTbl)["trusted_workspaces"].as_array() : nullptr;
  if (!arr) return out;
  for (const auto& node : *arr) {
    if (auto sv = node.value<std::string>()) {
      const QString key = resolveCanonicalPathKey(QString::fromStdString(*sv));
      if (!key.isEmpty() && !out.contains(key)) out.append(key);
    }
  }
  return out;
}

bool ConfigManager::isWorkspaceTrusted(const QString& workspacePath) const {
  const QString candidate = workspacePath.trimmed().isEmpty() ? m_workspacePath : workspacePath.trimmed();
  const QString pathKey = resolveCanonicalPathKey(candidate);
  if (pathKey.isEmpty()) return false;
  for (const QString& trusted : trustedWorkspaces()) {
    if (pathKey == trusted || pathKey.startsWith(trusted + QLatin1Char('/'))) {
      return true;
    }
  }
  return false;
}

void ConfigManager::trustWorkspace(const QString& workspacePath) {
  const QString pathKey = resolveCanonicalPathKey(workspacePath);
  if (pathKey.isEmpty()) return;
  QStringList list = trustedWorkspaces();
  if (!list.contains(pathKey)) list.append(pathKey);
  toml::array arr;
  for (const QString& entry : list) arr.push_back(entry.toStdString());
  ensureChildTable(m_tomlState->config, "plugins").insert_or_assign("trusted_workspaces", std::move(arr));
  saveGlobalConfig();
  notifyWorkspaceTrustListeners(pathKey, true);
}

void ConfigManager::revokeWorkspaceTrust(const QString& workspacePath) {
  const QString pathKey = resolveCanonicalPathKey(workspacePath);
  if (pathKey.isEmpty()) return;
  QStringList list = trustedWorkspaces();
  if (!list.removeAll(pathKey)) return;
  toml::array arr;
  for (const QString& entry : list) arr.push_back(entry.toStdString());
  ensureChildTable(m_tomlState->config, "plugins").insert_or_assign("trusted_workspaces", std::move(arr));
  saveGlobalConfig();
  notifyWorkspaceTrustListeners(pathKey, false);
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
  if (m_tomlState) {
    if (const auto* ed = m_tomlState->config["editor"].as_table()) {
      if (const auto* ih = (*ed)["inlay_hints"].as_table(); ih && ih->get("block_end") && ih->get("block_end")->is_boolean()) {
        return ih->get("block_end")->as_boolean()->get();
      }
    }
  }
  return QSettings(debuggerSettingsPath(), QSettings::IniFormat).value(QStringLiteral("editor/inlay_hint_block_end"), false).toBool();
}

void ConfigManager::setInlayHintBlockEnd(bool enabled) {
  auto& ed = ensureChildTable(m_tomlState->config, "editor");
  if (ed.contains("inlay_hints") && !ed["inlay_hints"].is_table()) ed.erase("inlay_hints");
  ensureChildTable(ed, "inlay_hints").insert_or_assign("block_end", enabled);
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat); s.setValue(QStringLiteral("editor/inlay_hint_block_end"), enabled); s.sync();
}

bool ConfigManager::inlayHintDefaultArguments() const {
  if (m_tomlState) {
    if (const auto* ed = m_tomlState->config["editor"].as_table()) {
      if (const auto* ih = (*ed)["inlay_hints"].as_table(); ih && ih->get("default_arguments") && ih->get("default_arguments")->is_boolean()) {
        return ih->get("default_arguments")->as_boolean()->get();
      }
    }
  }
  return QSettings(debuggerSettingsPath(), QSettings::IniFormat).value(QStringLiteral("editor/inlay_hint_default_arguments"), false).toBool();
}

void ConfigManager::setInlayHintDefaultArguments(bool enabled) {
  auto& ed = ensureChildTable(m_tomlState->config, "editor");
  if (ed.contains("inlay_hints") && !ed["inlay_hints"].is_table()) ed.erase("inlay_hints");
  ensureChildTable(ed, "inlay_hints").insert_or_assign("default_arguments", enabled);
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat); s.setValue(QStringLiteral("editor/inlay_hint_default_arguments"), enabled); s.sync();
}

int ConfigManager::inlayHintTypeNameLimit() const {
  if (m_tomlState) {
    if (const auto* ed = m_tomlState->config["editor"].as_table()) {
      if (const auto* ih = (*ed)["inlay_hints"].as_table(); ih && ih->get("type_name_limit") && ih->get("type_name_limit")->is_integer()) {
        return static_cast<int>(ih->get("type_name_limit")->as_integer()->get());
      }
    }
  }
  return QSettings(debuggerSettingsPath(), QSettings::IniFormat).value(QStringLiteral("editor/inlay_hint_type_name_limit"), 24).toInt();
}

void ConfigManager::setInlayHintTypeNameLimit(int limit) {
  const int clamped = std::clamp(limit, 0, 128);
  auto& ed = ensureChildTable(m_tomlState->config, "editor");
  if (ed.contains("inlay_hints") && !ed["inlay_hints"].is_table()) ed.erase("inlay_hints");
  ensureChildTable(ed, "inlay_hints").insert_or_assign("type_name_limit", static_cast<int64_t>(clamped));
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat); s.setValue(QStringLiteral("editor/inlay_hint_type_name_limit"), clamped); s.sync();
}

QString ConfigManager::globalRustAnalyzerPath() const {
  return QString::fromStdString(
      m_tomlState->config["lsp"]["rust_analyzer_path"].value_or("rust-analyzer"));
}

void ConfigManager::setGlobalRustAnalyzerPath(const QString& path) {
  ensureChildTable(m_tomlState->config, "lsp")
      .insert_or_assign("rust_analyzer_path", path.trimmed().toStdString());
  saveGlobalConfig();
}

QString ConfigManager::globalZlsPath() const {
  return QString::fromStdString(m_tomlState->config["lsp"]["zls_path"].value_or("zls"));
}

void ConfigManager::setGlobalZlsPath(const QString& path) {
  ensureChildTable(m_tomlState->config, "lsp")
      .insert_or_assign("zls_path", path.trimmed().toStdString());
  saveGlobalConfig();
}

QString ConfigManager::globalOlsPath() const {
  return QString::fromStdString(m_tomlState->config["lsp"]["ols_path"].value_or("ols"));
}

void ConfigManager::setGlobalOlsPath(const QString& path) {
  ensureChildTable(m_tomlState->config, "lsp")
      .insert_or_assign("ols_path", path.trimmed().toStdString());
  saveGlobalConfig();
}

bool ConfigManager::rustAnalyzerSafeMode() const {
  return m_tomlState->config["lsp"]["rust_analyzer_safe_mode"].value_or(false);
}

void ConfigManager::setRustAnalyzerSafeMode(bool enabled) {
  ensureChildTable(m_tomlState->config, "lsp")
      .insert_or_assign("rust_analyzer_safe_mode", enabled);
  saveGlobalConfig();
}

QString ConfigManager::globalRustfmtPath() const {
  return QString::fromStdString(m_tomlState->config["lsp"]["rustfmt_path"].value_or("rustfmt"));
}

void ConfigManager::setGlobalRustfmtPath(const QString& path) {
  ensureChildTable(m_tomlState->config, "lsp")
      .insert_or_assign("rustfmt_path", path.trimmed().toStdString());
  saveGlobalConfig();
}

QString ConfigManager::globalOdinfmtPath() const {
  return QString::fromStdString(m_tomlState->config["lsp"]["odinfmt_path"].value_or("odinfmt"));
}

void ConfigManager::setGlobalOdinfmtPath(const QString& path) {
  ensureChildTable(m_tomlState->config, "lsp")
      .insert_or_assign("odinfmt_path", path.trimmed().toStdString());
  saveGlobalConfig();
}

docs::DocsManualProvider ConfigManager::docsManualProvider() const {
  const QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("docs/manual_provider"))) {
    return docs::docsManualProviderFromString(
        s.value(QStringLiteral("docs/manual_provider"), QStringLiteral("man")).toString());
  }
  if (const auto* docsTbl = m_tomlState->config["docs"].as_table()) {
    if (auto sv = (*docsTbl)["manual_provider"].value<std::string>()) {
      return docs::docsManualProviderFromString(QString::fromStdString(*sv));
    }
  }
  return docs::DocsManualProvider::Man;
}

void ConfigManager::setDocsManualProvider(docs::DocsManualProvider provider) {
  const QString key = docs::docsManualProviderToString(provider);
  ensureChildTable(m_tomlState->config, "docs")
      .insert_or_assign("manual_provider", key.toStdString());
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("docs/manual_provider"), key);
  s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
  const auto snap = m_docsManualProviderListeners;
  for (const auto& [ctx, cb] : snap) {
    if (ctx && cb) cb(provider);
  }
}

void ConfigManager::registerDocsManualProviderListener(
    QObject* context, std::function<void(docs::DocsManualProvider)> callback) {
  if (!context || !callback) return;
  m_docsManualProviderListeners.erase(
      std::remove_if(m_docsManualProviderListeners.begin(), m_docsManualProviderListeners.end(),
                     [](const auto& entry) { return entry.first.isNull(); }),
      m_docsManualProviderListeners.end());
  m_docsManualProviderListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

QString ConfigManager::tldrExecutablePath() const {
  const QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("docs/tldr_executable"))) {
    return s.value(QStringLiteral("docs/tldr_executable")).toString().trimmed();
  }
  if (const auto* docsTbl = m_tomlState->config["docs"].as_table()) {
    if (auto sv = (*docsTbl)["tldr_executable"].value<std::string>()) {
      return QString::fromStdString(*sv).trimmed();
    }
  }
  return {};
}

void ConfigManager::setTldrExecutablePath(const QString& path) {
  const QString clean = path.trimmed();
  ensureChildTable(m_tomlState->config, "docs")
      .insert_or_assign("tldr_executable", clean.toStdString());
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("docs/tldr_executable"), clean);
  s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
}

QString ConfigManager::tldrCacheDirectory() const {
  const QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("docs/tldr_cache_dir"))) {
    return s.value(QStringLiteral("docs/tldr_cache_dir")).toString().trimmed();
  }
  if (const auto* docsTbl = m_tomlState->config["docs"].as_table()) {
    if (auto sv = (*docsTbl)["tldr_cache_dir"].value<std::string>()) {
      return QString::fromStdString(*sv).trimmed();
    }
  }
  return {};
}

void ConfigManager::setTldrCacheDirectory(const QString& path) {
  const QString clean = path.trimmed();
  ensureChildTable(m_tomlState->config, "docs")
      .insert_or_assign("tldr_cache_dir", clean.toStdString());
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("docs/tldr_cache_dir"), clean);
  s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
}

QString ConfigManager::openProjectWindowModeToString(OpenProjectWindowMode mode) {
  switch (mode) {
    case OpenProjectWindowMode::ThisWindow:
      return QStringLiteral("this_window");
    case OpenProjectWindowMode::NewWindow:
      return QStringLiteral("new_window");
    case OpenProjectWindowMode::Ask:
    default:
      return QStringLiteral("ask");
  }
}

ConfigManager::OpenProjectWindowMode ConfigManager::openProjectWindowModeFromString(const QString& raw) {
  const QString key = raw.trimmed().toLower();
  if (key == QLatin1String("this_window") || key == QLatin1String("this-window")) {
    return OpenProjectWindowMode::ThisWindow;
  }
  if (key == QLatin1String("new_window") || key == QLatin1String("new-window")) {
    return OpenProjectWindowMode::NewWindow;
  }
  return OpenProjectWindowMode::Ask;
}

ConfigManager::OpenProjectWindowMode ConfigManager::openProjectWindowMode() const {
  const QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("workspace/open_project_mode"))) {
    return openProjectWindowModeFromString(
        s.value(QStringLiteral("workspace/open_project_mode"), QStringLiteral("ask")).toString());
  }
  if (const auto* wsTbl = m_tomlState->config["workspace"].as_table()) {
    if (auto sv = (*wsTbl)["open_project_mode"].value<std::string>()) {
      return openProjectWindowModeFromString(QString::fromStdString(*sv));
    }
  }
  return OpenProjectWindowMode::Ask;
}

void ConfigManager::setOpenProjectWindowMode(OpenProjectWindowMode mode) {
  const QString key = openProjectWindowModeToString(mode);
  ensureChildTable(m_tomlState->config, "workspace")
      .insert_or_assign("open_project_mode", key.toStdString());
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("workspace/open_project_mode"), key);
  s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
}

bool ConfigManager::colorizeBuildRawLog() const {
  const QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("build/colorize_raw_log"))) {
    return s.value(QStringLiteral("build/colorize_raw_log"), true).toBool();
  }
  if (const auto* bTbl = m_tomlState->config["build"].as_table()) {
    if (auto bv = (*bTbl)["colorize_raw_log"].value<bool>()) {
      return *bv;
    }
  }
  return true;
}

void ConfigManager::setColorizeBuildRawLog(bool enabled) {
  ensureChildTable(m_tomlState->config, "build").insert_or_assign("colorize_raw_log", enabled);
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("build/colorize_raw_log"), enabled);
  s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
}

bool ConfigManager::colorizeBuildDiagnosticsTable() const {
  const QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("build/colorize_diagnostics_table"))) {
    return s.value(QStringLiteral("build/colorize_diagnostics_table"), true).toBool();
  }
  if (const auto* bTbl = m_tomlState->config["build"].as_table()) {
    if (auto bv = (*bTbl)["colorize_diagnostics_table"].value<bool>()) {
      return *bv;
    }
  }
  return true;
}

void ConfigManager::setColorizeBuildDiagnosticsTable(bool enabled) {
  ensureChildTable(m_tomlState->config, "build").insert_or_assign("colorize_diagnostics_table", enabled);
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("build/colorize_diagnostics_table"), enabled);
  s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
}

bool ConfigManager::colorizeGdbOutput() const {
  const QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (s.contains(QStringLiteral("debug/colorize_gdb_output"))) {
    return s.value(QStringLiteral("debug/colorize_gdb_output"), true).toBool();
  }
  if (const auto* dTbl = m_tomlState->config["debug"].as_table()) {
    if (auto bv = (*dTbl)["colorize_gdb_output"].value<bool>()) {
      return *bv;
    }
  }
  return true;
}

void ConfigManager::setColorizeGdbOutput(bool enabled) {
  ensureChildTable(m_tomlState->config, "debug").insert_or_assign("colorize_gdb_output", enabled);
  saveGlobalConfig();
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("debug/colorize_gdb_output"), enabled);
  s.sync();
  m_cachedDebuggerIniMtimeMs = -2;
}

}  // namespace gridlock::core
