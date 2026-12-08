/**
 * @file PluginPlaygroundRunner.hpp
 * @brief Opt-in live runner for Plugin Playground Lua (`gl.*`) and C99 (`v2.0` ABI) buffers
 *        with `/tmp` build isolation, diagnostic parsing, and clean `IPluginSubsystem` teardown.
 */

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

/**
 * @class PluginPlaygroundRunner
 * @brief Executes Lua and C99 playground buffers in isolation without writing to `~/.config/gridlock/`.
 */
class PluginPlaygroundRunner : public QObject {
  Q_OBJECT

 public:
  static constexpr uint32_t kLuaPlaygroundNumericId = 0x7FFF0001u;
  static constexpr uint32_t kC99PlaygroundNumericId = 0x7FFF0002u;

  explicit PluginPlaygroundRunner(PluginManager* pluginManager, QObject* parent = nullptr);
  ~PluginPlaygroundRunner() override;

  bool reloadBuffer(const QString& sourceCode, const QString& fileOrUri);
  void unloadActive();

  bool hasActivePlugin() const noexcept { return m_luaActive || m_c99Active; }
  QString activePluginLabel() const { return m_activeLabel; }

  static QVector<gridlock::core::CompilerDiagnostic> parseLuaErrorDiagnostics(
      const QString& rawError, const QString& targetFileOrUri);
  static QVector<gridlock::core::CompilerDiagnostic> parseCompilerDiagnostics(
      const QString& rawStderr, const QString& tempSrcPath, const QString& targetFileOrUri);

 signals:
  void diagnosticsProduced(const QVector<gridlock::core::CompilerDiagnostic>& diagnostics);
  void logMessage(const QString& text, bool isError);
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
