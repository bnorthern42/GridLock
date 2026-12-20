/// @file InitLuaLoader.hpp
/// @brief Doom Emacs-style global `<config_dir>/init.lua` loader and declarative `gridlock.*` distribution API.

#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

namespace gridlock::core::config {

/// @brief Plugin enablement or path load request declared via `gridlock.plugin(...)`.
struct InitLuaPluginRequest {
  QString pathOrId;
  QString resolvedPath;
  bool enabled = true;
  bool isPath = false;
};

/// @brief Keymap binding declared via `gridlock.keymap(mode, chord, command_id)`.
struct InitLuaKeymapRequest {
  QString mode;
  QString chord;
  QString commandId;
};

/// @brief Structured diagnostic summary returned by `InitLuaLoader::load()`.
struct InitLuaReport {
  bool found = false;
  bool ok = true;
  bool skipped = false;
  bool timedOut = false;
  QString configDir;
  QString initFilePath;
  QString errorMessage;
  QStringList warnings;
  QStringList logs;
  QString requestedTheme;
  QStringList importedThemePaths;
  QStringList registeredSnippetPaths;
  QVector<InitLuaPluginRequest> pluginRequests;
  QVector<InitLuaKeymapRequest> keymapRequests;
};

/// @brief Optional host UI/plugin callbacks wired by `MainWindow` during startup or live reload.
struct InitLuaHostHooks {
  std::function<bool(const QString& themeName, QString* warnOut)> applyTheme;
  std::function<bool(const QString& filePath, QString* errorOut)> importTheme;
  std::function<bool(const InitLuaPluginRequest& req, QString* warnOut)> loadPlugin;
  std::function<bool(const InitLuaKeymapRequest& req, QString* warnOut)> bindKeymap;
  std::function<void(const QString& level, const QString& message)> logMessage;
};

/// @brief Loads and executes `<global_config_dir>/init.lua` inside a sandboxed, watchdog-guarded Lua VM.
class InitLuaLoader {
 public:
  /// @brief Returns the process-wide `InitLuaLoader` singleton.
  static InitLuaLoader& instance();

  /// @brief Returns `<ConfigManager::configDirectory()>/init.lua`.
  [[nodiscard]] static QString initLuaFilePath();

  /// @brief Returns a commented starter `init.lua` template for explicit user creation.
  [[nodiscard]] static QString starterTemplateContent();

  /// @brief Loads `<ConfigManager::configDirectory()>/init.lua` if present.
  InitLuaReport load(const InitLuaHostHooks& hooks = {},
                     int timeoutMs = 1500,
                     int maxInstructions = 2'000'000);

  /// @brief Loads `<configDir>/init.lua` if present (used by tests and explicit overrides).
  InitLuaReport loadFromDirectory(const QString& configDir,
                                  const InitLuaHostHooks& hooks = {},
                                  int timeoutMs = 1500,
                                  int maxInstructions = 2'000'000);

  /// @brief Records a skipped load report (for example when `--no-init-lua` is passed).
  InitLuaReport markSkipped(const QString& configDir = QString());

  /// @brief Returns the most recent load/reload report.
  [[nodiscard]] const InitLuaReport& lastReport() const noexcept { return m_lastReport; }

 private:
  InitLuaLoader() = default;
  InitLuaReport m_lastReport;
};

/// @brief Typed value passed from Lua `gridlock.set(key, value)` into `ConfigManager`.
struct InitLuaSettingValue {
  enum class Kind { Bool, Int, Double, String };
  Kind kind = Kind::String;
  bool boolValue = false;
  int intValue = 0;
  double doubleValue = 0.0;
  QString stringValue;
};

/// @brief Applies a single validated `key -> value` setting into `ConfigManager`.
/// @returns True when recognized and valid; otherwise writes a human-readable warning into `warningOut`.
bool applyInitLuaSetting(const QString& rawKey,
                         const InitLuaSettingValue& value,
                         QString* warningOut);

}  // namespace gridlock::core::config
