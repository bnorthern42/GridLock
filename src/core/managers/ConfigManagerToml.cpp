/**
 * @file ConfigManagerToml.cpp
 * @brief Global `config.toml` bootstrap, atomic persistence, template generation, and staged hot-reload.
 *
 * Implements first-run `config.toml` seeding, non-destructive copy from legacy
 * `~/.config/gridlock/gridlock/config.toml`, `saveGlobalConfig()`, self-write hash tracking,
 * on-demand config template creation, and staged reload validation (`reloadGlobalConfigStaged()`,
 * `reloadWorkspaceConfigStaged()`).
 */

#include "ConfigManager.hpp"
#include "ConfigTomlState.hpp"
#include "../utils/GridlockLog.hpp"
#include "../utils/SafeFileLoader.hpp"

#include <algorithm>
#include <exception>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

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
#include <QTextStream>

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
      if (auto bv = (*ed)["minimap_enabled"].value<bool>()) {
        ini.setValue(QStringLiteral("editor/minimap_enabled"), *bv);
        iniChanged = true;
      }
      if (auto bv = (*ed)["minimap_visible"].value<bool>()) {
        ini.setValue(QStringLiteral("editor/minimap_visible"), *bv);
        iniChanged = true;
      }
      if (const auto* mv = ed->get("minimap_scrollbar_mode")) {
        const MinimapScrollbarMode parsed =
            mv->is_string() ? parseMinimapScrollbarMode(QString::fromStdString(mv->as_string()->get()))
                            : MinimapScrollbarMode::Both;
        ini.setValue(QStringLiteral("editor/minimap_scrollbar_mode"), minimapScrollbarModeToString(parsed));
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
    if (const auto* wsTbl = m_tomlState->config["workspace"].as_table()) {
      if (auto sv = (*wsTbl)["open_project_mode"].value<std::string>()) {
        const auto parsed = openProjectWindowModeFromString(QString::fromStdString(*sv));
        ini.setValue(QStringLiteral("workspace/open_project_mode"), openProjectWindowModeToString(parsed));
        iniChanged = true;
      }
    }
    if (const auto* buildTbl = m_tomlState->config["build"].as_table()) {
      if (auto bv = (*buildTbl)["colorize_raw_log"].value<bool>()) {
        ini.setValue(QStringLiteral("build/colorize_raw_log"), *bv);
        iniChanged = true;
      }
      if (auto bv = (*buildTbl)["colorize_diagnostics_table"].value<bool>()) {
        ini.setValue(QStringLiteral("build/colorize_diagnostics_table"), *bv);
        iniChanged = true;
      }
    }
    if (const auto* dbgTbl = m_tomlState->config["debug"].as_table()) {
      if (auto bv = (*dbgTbl)["colorize_gdb_output"].value<bool>()) {
        ini.setValue(QStringLiteral("debug/colorize_gdb_output"), *bv);
        iniChanged = true;
      }
    }
    if (const auto* docsTbl = m_tomlState->config["docs"].as_table()) {
      if (auto sv = (*docsTbl)["manual_provider"].value<std::string>()) {
        const auto parsed = docs::docsManualProviderFromString(QString::fromStdString(*sv));
        ini.setValue(QStringLiteral("docs/manual_provider"), docs::docsManualProviderToString(parsed));
        iniChanged = true;
      }
      if (auto sv = (*docsTbl)["tldr_executable"].value<std::string>()) {
        ini.setValue(QStringLiteral("docs/tldr_executable"), QString::fromStdString(*sv).trimmed());
        iniChanged = true;
      }
      if (auto sv = (*docsTbl)["tldr_cache_dir"].value<std::string>()) {
        ini.setValue(QStringLiteral("docs/tldr_cache_dir"), QString::fromStdString(*sv).trimmed());
        iniChanged = true;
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
  const bool minimapEn = minimapEnabled();
  for (const auto& [ctx, cb] : m_minimapEnabledListeners) { if (ctx && cb) cb(minimapEn); }
  const bool minimapVis = minimapVisible();
  for (const auto& [ctx, cb] : m_minimapVisibleListeners) { if (ctx && cb) cb(minimapVis); }
  const auto manualProv = docsManualProvider();
  for (const auto& [ctx, cb] : m_docsManualProviderListeners) { if (ctx && cb) cb(manualProv); }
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

}  // namespace gridlock::core
