/// @file PluginPlaygroundRunner.hpp
/// @brief Opt-in live runner for Plugin Playground Lua (`gl.*`) and C99 (ABI v2.0) buffers with temporary-directory build isolation, diagnostic parsing, and clean `IPluginSubsystem` teardown.

#pragma once

#include "../PluginUiModels.hpp"
#include "../../project/BuildProfileManager.hpp"
#include "gridlock/plugin_api.h"

#include <cstdint>
#include <memory>

#include <QLibrary>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTemporaryDir>
#include <QVector>

namespace gridlock::core::plugins {

class PluginHostBridge;
class PluginManager;

/// @brief Executes Lua and C99 playground buffers in an isolated temporary directory without modifying `~/.config/gridlock/`.
/// @par Reserved Plugin IDs
/// Assigns reserved numeric plugin IDs (`kLuaPlaygroundNumericId` and `kC99PlaygroundNumericId`)
/// so reloading or unloading purges all playground panels, keymaps, extmarks, and tracked heap
/// allocations cleanly through `PluginHostBridge::notifyPluginUnloading()`.
class PluginPlaygroundRunner : public QObject {
  Q_OBJECT

 public:
  /// @brief Reserved numeric plugin ID assigned to the active Lua playground session.
  static constexpr uint32_t kLuaPlaygroundNumericId = 0x7FFF0001u;
  /// @brief Reserved numeric plugin ID assigned to the active C99 playground session.
  static constexpr uint32_t kC99PlaygroundNumericId = 0x7FFF0002u;

  /// @brief Constructs a runner attached to `pluginManager` and its `PluginHostBridge`.
  /// @param pluginManager Active plugin manager hosting the target bridge.
  /// @param parent Optional Qt parent object.
  explicit PluginPlaygroundRunner(PluginManager* pluginManager, QObject* parent = nullptr);

  /// @brief Unloads any active playground plugin and removes temporary build artifacts.
  ~PluginPlaygroundRunner() override;

  /// @brief Unloads any previous playground instance and compiles or evaluates `sourceCode` (dispatching to Lua or C99 based on `fileOrUri`).
  /// @param sourceCode Buffer source text to compile or evaluate.
  /// @param fileOrUri Buffer path or virtual URI used to select Lua vs. C99 mode and remap diagnostics.
  /// @returns True if the playground plugin compiled and loaded cleanly.
  bool reloadBuffer(const QString& sourceCode, const QString& fileOrUri);

  /// @brief Shuts down and unloads whichever playground runtime is currently active.
  void unloadActive();

  /// @brief Returns true when either a Lua or C99 playground plugin is currently active.
  /// @returns True if an active playground session is loaded.
  bool hasActivePlugin() const noexcept { return m_luaActive || m_c99Active; }

  /// @brief Returns the human-readable label of the currently loaded playground plugin.
  /// @returns Active playground display label.
  QString activePluginLabel() const { return m_activeLabel; }

  /// @brief Extracts structured `CompilerDiagnostic` entries from a LuaJIT runtime or syntax error string, remapping line references to `targetFileOrUri`.
  /// @param rawError Raw LuaJIT error text.
  /// @param targetFileOrUri Original playground buffer path or URI.
  /// @returns Parsed diagnostics mapped to `targetFileOrUri`.
  static QVector<gridlock::core::CompilerDiagnostic> parseLuaErrorDiagnostics(
      const QString& rawError, const QString& targetFileOrUri);

  /// @brief Parses GCC/Clang stderr diagnostics emitted during C99 playground compilation, remapping `tempSrcPath` back to `targetFileOrUri`.
  /// @param rawStderr Raw compiler stderr output.
  /// @param tempSrcPath Temporary C source path passed to the compiler.
  /// @param targetFileOrUri Original playground buffer path or URI.
  /// @returns Parsed compiler diagnostics mapped to `targetFileOrUri`.
  static QVector<gridlock::core::CompilerDiagnostic> parseCompilerDiagnostics(
      const QString& rawStderr, const QString& tempSrcPath, const QString& targetFileOrUri);

 signals:
  /// @brief Emitted after every reload with parsed Lua or C compiler diagnostics.
  /// @param diagnostics Parsed compiler or LuaJIT diagnostic entries.
  void diagnosticsProduced(const QVector<gridlock::core::CompilerDiagnostic>& diagnostics);

  /// @brief Emitted with status or error lines for the playground output log.
  /// @param text Output line text.
  /// @param isError True for error-level output.
  void logMessage(const QString& text, bool isError);

  /// @brief Emitted whenever the active playground plugin loads, reloads, or unloads.
  /// @param active True when a playground plugin is active.
  /// @param label Active plugin display label.
  void activePluginChanged(bool active, const QString& label);

 private:
  bool reloadLuaScript(const QString& sourceCode, const QString& fileOrUri);
  bool reloadC99Plugin(const QString& sourceCode, const QString& fileOrUri);
  void unloadLuaPlayground();
  void unloadC99Playground();
  QString locateLuaHostLibrary() const;
  QString locateIncludeDirectory() const;

  QPointer<PluginManager> m_pluginManager;
  QPointer<PluginHostBridge> m_hostBridge;
  std::unique_ptr<QTemporaryDir> m_tempDir;
  uint64_t m_buildSeq = 1u;

  std::unique_ptr<QLibrary> m_luaHostLib;
  std::unique_ptr<PluginBindingContext> m_luaCtx;
  std::unique_ptr<gridlock_host_api_t> m_luaApi;
  bool m_luaActive = false;

  std::unique_ptr<QLibrary> m_c99Lib;
  std::unique_ptr<PluginBindingContext> m_c99Ctx;
  std::unique_ptr<gridlock_host_api_t> m_c99Api;
  gridlock_plugin_descriptor_t m_c99Desc = {};
  bool m_c99Active = false;

  QString m_activeLabel;
};

}  // namespace gridlock::core::plugins
