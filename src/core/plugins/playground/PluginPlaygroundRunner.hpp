// Opt-in live runner for Plugin Playground Lua (`gl.*`) and C99 (ABI v2.0)
// buffers with temporary-directory build isolation, diagnostic parsing, and
// clean `IPluginSubsystem` teardown.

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

// Executes Lua and C99 playground buffers in an isolated temporary directory
// without modifying `~/.config/gridlock/`.
//
// Assigns reserved numeric plugin IDs (`kLuaPlaygroundNumericId` and
// `kC99PlaygroundNumericId`) so reloading or unloading purges all playground
// panels, keymaps, extmarks, and tracked heap allocations cleanly through
// `PluginHostBridge::notifyPluginUnloading()`.
class PluginPlaygroundRunner : public QObject {
  Q_OBJECT

 public:
  // Reserved numeric plugin ID assigned to the active Lua playground session.
  static constexpr uint32_t kLuaPlaygroundNumericId = 0x7FFF0001u;
  // Reserved numeric plugin ID assigned to the active C99 playground session.
  static constexpr uint32_t kC99PlaygroundNumericId = 0x7FFF0002u;

  // Constructs a runner attached to `pluginManager` and its `PluginHostBridge`.
  explicit PluginPlaygroundRunner(PluginManager* pluginManager, QObject* parent = nullptr);

  // Unloads any active playground plugin and removes temporary build artifacts.
  ~PluginPlaygroundRunner() override;

  // Unloads any previous playground instance and compiles or evaluates
  // `sourceCode` (dispatching to Lua or C99 based on `fileOrUri`).
  bool reloadBuffer(const QString& sourceCode, const QString& fileOrUri);

  // Shuts down and unloads whichever playground runtime is currently active.
  void unloadActive();

  // Returns true when either a Lua or C99 playground plugin is currently active.
  bool hasActivePlugin() const noexcept { return m_luaActive || m_c99Active; }

  // Returns the human-readable label of the currently loaded playground plugin.
  QString activePluginLabel() const { return m_activeLabel; }

  // Extracts structured `CompilerDiagnostic` entries from a LuaJIT runtime or
  // syntax error string, remapping line references to `targetFileOrUri`.
  static QVector<gridlock::core::CompilerDiagnostic> parseLuaErrorDiagnostics(
      const QString& rawError, const QString& targetFileOrUri);

  // Parses GCC/Clang stderr diagnostics emitted during C99 playground
  // compilation, remapping `tempSrcPath` back to `targetFileOrUri`.
  static QVector<gridlock::core::CompilerDiagnostic> parseCompilerDiagnostics(
      const QString& rawStderr, const QString& tempSrcPath, const QString& targetFileOrUri);

 signals:
  // Emitted after every reload with parsed Lua or C compiler diagnostics.
  void diagnosticsProduced(const QVector<gridlock::core::CompilerDiagnostic>& diagnostics);
  // Emitted with status or error lines for the playground output log.
  void logMessage(const QString& text, bool isError);
  // Emitted whenever the active playground plugin loads, reloads, or unloads.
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
