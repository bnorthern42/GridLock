/**
 * @file PluginPlaygroundRunner.cpp
 * @brief Isolated live Lua/C99 plugin execution, compiler/Lua error parsing, and unload cleanup.
 */

#include "PluginPlaygroundRunner.hpp"

#include "../PluginHostBridge.hpp"
#include "../loader/PluginManager.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>

namespace gridlock::core::plugins {

namespace {

using LuaEvalFn = GridLockStatus(GRIDLOCK_CALL*)(const gridlock_host_api_t*,
                                                 const char*,
                                                 const char*,
                                                 char*,
                                                 size_t);
using LuaUnloadFn = void(GRIDLOCK_CALL*)(void);

}  // namespace

PluginPlaygroundRunner::PluginPlaygroundRunner(PluginManager* pluginManager, QObject* parent)
    : QObject(parent),
      m_pluginManager(pluginManager),
      m_hostBridge(pluginManager ? pluginManager->hostBridge() : nullptr) {
  if (m_pluginManager) {
    connect(m_pluginManager, &PluginManager::aboutToDestroy,
            this, &PluginPlaygroundRunner::unloadActive, Qt::DirectConnection);
  }
}

PluginPlaygroundRunner::~PluginPlaygroundRunner() {
  unloadLuaPlayground();
  unloadC99Playground();
}

QVector<gridlock::core::CompilerDiagnostic> PluginPlaygroundRunner::parseLuaErrorDiagnostics(
    const QString& rawError, const QString& targetFileOrUri) {
  QVector<gridlock::core::CompilerDiagnostic> out;
  const QString trimmed = rawError.trimmed();
  if (trimmed.isEmpty()) return out;

  static const QRegularExpression luaLineRe(QStringLiteral(R"(^(?:\[string "[^"]*"\]|[^:\r\n]+):(\d+):\s*(.+)$)"));
  const QStringList lines = trimmed.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
  for (const QString& rawLine : lines) {
    const QString line = rawLine.trimmed();
    const QRegularExpressionMatch m = luaLineRe.match(line);
    if (m.hasMatch()) {
      gridlock::core::CompilerDiagnostic d;
      d.filePath = targetFileOrUri;
      d.line = (std::max)(1, m.captured(1).toInt());
      d.column = 1;
      d.severity = gridlock::core::DiagnosticSeverity::Error;
      d.message = QStringLiteral("[Lua Playground] ") + m.captured(2).trimmed();
      out.append(d);
    }
  }
  if (out.isEmpty()) {
    gridlock::core::CompilerDiagnostic d;
    d.filePath = targetFileOrUri;
    d.line = 1;
    d.column = 1;
    d.severity = gridlock::core::DiagnosticSeverity::Error;
    d.message = QStringLiteral("[Lua Playground] ") + trimmed;
    out.append(d);
  }
  return out;
}

QVector<gridlock::core::CompilerDiagnostic> PluginPlaygroundRunner::parseCompilerDiagnostics(
    const QString& rawStderr, const QString& tempSrcPath, const QString& targetFileOrUri) {
  QVector<gridlock::core::CompilerDiagnostic> out;
  static const QRegularExpression ccRe(
      QStringLiteral(R"(^([^:\r\n]+):(\d+):(\d+):\s+(fatal error|error|warning|note):\s+(.+)$)"));
  const QString tempBase = QFileInfo(tempSrcPath).fileName();
  const QStringList lines = rawStderr.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
  for (const QString& rawLine : lines) {
    const QRegularExpressionMatch m = ccRe.match(rawLine.trimmed());
    if (!m.hasMatch()) continue;
    gridlock::core::CompilerDiagnostic d;
    const QString reported = m.captured(1).trimmed();
    d.filePath = (reported == tempSrcPath || QFileInfo(reported).fileName() == tempBase)
                     ? targetFileOrUri
                     : reported;
    d.line = (std::max)(1, m.captured(2).toInt());
    d.column = (std::max)(1, m.captured(3).toInt());
    const QString sev = m.captured(4).toLower();
    if (sev.contains(QStringLiteral("error"))) d.severity = gridlock::core::DiagnosticSeverity::Error;
    else if (sev == QStringLiteral("warning")) d.severity = gridlock::core::DiagnosticSeverity::Warning;
    else d.severity = gridlock::core::DiagnosticSeverity::Note;
    d.message = QStringLiteral("[C99 Playground] ") + m.captured(5).trimmed();
    out.append(d);
  }
  return out;
}

QString PluginPlaygroundRunner::locateLuaHostLibrary() const {
#ifdef GRIDLOCK_PLAYGROUND_LUA_SO
  if (QFileInfo::exists(QStringLiteral(GRIDLOCK_PLAYGROUND_LUA_SO))) {
    return QStringLiteral(GRIDLOCK_PLAYGROUND_LUA_SO);
  }
#endif
  if (m_pluginManager) {
    for (const auto& info : m_pluginManager->plugins()) {
      if (info.id == QStringLiteral("org.gridlock.lua") && QFileInfo::exists(info.libraryPath)) {
        return info.libraryPath;
      }
    }
  }
  const QString appDir = QCoreApplication::applicationDirPath();
  for (const QString& cand : {
           QDir(appDir).filePath(QStringLiteral("plugins/gridlock_lua/libgridlock_lua.so")),
           QDir(appDir).filePath(QStringLiteral("../lib/gridlock/libgridlock_lua.so")),
       }) {
    if (QFileInfo::exists(cand)) return cand;
  }
  return {};
}

QString PluginPlaygroundRunner::locateIncludeDirectory() const {
#ifdef GRIDLOCK_PLAYGROUND_INCLUDE_DIR
  if (QFileInfo::exists(QDir(QStringLiteral(GRIDLOCK_PLAYGROUND_INCLUDE_DIR)).filePath(QStringLiteral("gridlock/plugin_api.h")))) {
    return QStringLiteral(GRIDLOCK_PLAYGROUND_INCLUDE_DIR);
  }
#endif
  const QString appDir = QCoreApplication::applicationDirPath();
  for (const QString& cand : {
           QDir(appDir).filePath(QStringLiteral("../include")),
           QDir::current().filePath(QStringLiteral("include")),
       }) {
    if (QFileInfo::exists(QDir(cand).filePath(QStringLiteral("gridlock/plugin_api.h")))) return cand;
  }
  return {};
}

void PluginPlaygroundRunner::unloadLuaPlayground() {
  if (m_luaActive && m_luaHostLib && m_luaHostLib->isLoaded()) {
    if (auto unloadFn = reinterpret_cast<LuaUnloadFn>(m_luaHostLib->resolve("gridlock_lua_playground_unload"))) {
      unloadFn();
    }
  }
  if (m_hostBridge && m_luaActive) {
    m_hostBridge->notifyPluginUnloading(kLuaPlaygroundNumericId,
                                        QStringLiteral("org.gridlock.playground.lua"));
  }
  m_luaActive = false;
  m_luaApi.reset();
  m_luaCtx.reset();
}

void PluginPlaygroundRunner::unloadC99Playground() {
  if (m_c99Active) {
    if (m_c99Ctx) m_c99Ctx->shuttingDown.store(true, std::memory_order_release);
    if (m_c99Desc.shutdown && m_c99Api) {
      try {
        m_c99Desc.shutdown(m_c99Desc.plugin_ctx, m_c99Api.get());
      } catch (...) {
      }
    }
    if (m_hostBridge) {
      m_hostBridge->notifyPluginUnloading(kC99PlaygroundNumericId,
                                          QStringLiteral("org.gridlock.playground.c99"));
    }
  }
  m_c99Active = false;
  m_c99Desc = gridlock_plugin_descriptor_t{};
  m_c99Api.reset();
  m_c99Ctx.reset();
  if (m_c99Lib) {
    if (m_c99Lib->isLoaded()) m_c99Lib->unload();
    m_c99Lib.reset();
  }
}

void PluginPlaygroundRunner::unloadActive() {
  const bool wasActive = hasActivePlugin();
  unloadLuaPlayground();
  unloadC99Playground();
  m_activeLabel.clear();
  emit diagnosticsProduced({});
  if (wasActive) {
    emit logMessage(QStringLiteral("[Playground] Unloaded active playground plugin and swept resources."), false);
  }
  emit activePluginChanged(false, QString());
}

bool PluginPlaygroundRunner::reloadBuffer(const QString& sourceCode, const QString& fileOrUri) {
  if (!m_pluginManager || !m_pluginManager->hostBridge()) return false;
  const QString lower = fileOrUri.trimmed().toLower();
  if (lower.endsWith(QStringLiteral(".lua"))) {
    return reloadLuaScript(sourceCode, fileOrUri);
  }
  return reloadC99Plugin(sourceCode, fileOrUri);
}

bool PluginPlaygroundRunner::reloadLuaScript(const QString& sourceCode, const QString& fileOrUri) {
  unloadC99Playground();
  unloadLuaPlayground();

  const QString luaLibPath = locateLuaHostLibrary();
  if (luaLibPath.isEmpty()) {
    const QString msg = QStringLiteral("Lua plugin host (libgridlock_lua.so) is not built or installed (-Dlua=enabled).");
    emit diagnosticsProduced(parseLuaErrorDiagnostics(msg, fileOrUri));
    emit logMessage(QStringLiteral("[Playground] ") + msg, true);
    emit activePluginChanged(false, QString());
    return false;
  }

  if (!m_luaHostLib || m_luaHostLib->fileName() != luaLibPath) {
    m_luaHostLib = std::make_unique<QLibrary>(luaLibPath);
    m_luaHostLib->setLoadHints(QLibrary::ResolveAllSymbolsHint | QLibrary::ExportExternalSymbolsHint);
  }
  if (!m_luaHostLib->isLoaded() && !m_luaHostLib->load()) {
    const QString msg = QStringLiteral("Failed to load Lua bridge: %1").arg(m_luaHostLib->errorString());
    emit diagnosticsProduced(parseLuaErrorDiagnostics(msg, fileOrUri));
    emit logMessage(QStringLiteral("[Playground] ") + msg, true);
    return false;
  }

  auto evalFn = reinterpret_cast<LuaEvalFn>(m_luaHostLib->resolve("gridlock_lua_playground_eval"));
  if (!evalFn) {
    const QString msg = QStringLiteral("Lua bridge missing gridlock_lua_playground_eval symbol.");
    emit diagnosticsProduced(parseLuaErrorDiagnostics(msg, fileOrUri));
    emit logMessage(QStringLiteral("[Playground] ") + msg, true);
    return false;
  }

  auto* bridge = m_pluginManager->hostBridge();
  m_luaCtx = std::make_unique<PluginBindingContext>();
  m_luaCtx->bridge = bridge;
  m_luaCtx->numericPluginId = kLuaPlaygroundNumericId;
  m_luaCtx->pluginId = QStringLiteral("org.gridlock.playground.lua");
  m_luaCtx->workspaceTrusted = true;
  m_luaApi = std::make_unique<gridlock_host_api_t>(bridge->makeHostApi(m_luaCtx.get()));
  m_luaCtx->boundApi = m_luaApi.get();

  const QByteArray srcUtf8 = sourceCode.toUtf8();
  const QByteArray chunkUtf8 = QFileInfo(fileOrUri).fileName().isEmpty()
                                   ? QByteArrayLiteral("playground.lua")
                                   : QFileInfo(fileOrUri).fileName().toUtf8();
  char errBuf[1024]{};
  GridLockStatus st = GRIDLOCK_ERR_UNSUPPORTED;
  {
    mcp::McpPluginBridge::ScopedActiveOwner mcpOwner(
        bridge->mcpBridge(), kLuaPlaygroundNumericId, QStringLiteral("org.gridlock.playground.lua"),
        QStringLiteral("lua"));
    st = evalFn(m_luaApi.get(), srcUtf8.constData(), chunkUtf8.constData(), errBuf, sizeof(errBuf));
  }
  if (st != GRIDLOCK_OK) {
    const QString errStr = QString::fromUtf8(errBuf).trimmed();
    const QString displayErr = errStr.isEmpty() ? QStringLiteral("Lua playground execution failed") : errStr;
    bridge->notifyPluginUnloading(kLuaPlaygroundNumericId, QStringLiteral("org.gridlock.playground.lua"));
    m_luaActive = false;
    emit diagnosticsProduced(parseLuaErrorDiagnostics(displayErr, fileOrUri));
    emit logMessage(QStringLiteral("[Playground Error] ") + displayErr, true);
    emit activePluginChanged(false, QString());
    return false;
  }

  m_luaActive = true;
  m_activeLabel = QStringLiteral("Lua: %1").arg(QString::fromUtf8(chunkUtf8));
  bridge->commandRegistry()->updatePluginIdentity(
      kLuaPlaygroundNumericId, QStringLiteral("org.gridlock.playground.lua"), m_activeLabel);
  emit diagnosticsProduced({});
  emit logMessage(QStringLiteral("[Playground] Reloaded %1 cleanly.").arg(m_activeLabel), false);
  emit activePluginChanged(true, m_activeLabel);
  return true;
}

bool PluginPlaygroundRunner::reloadC99Plugin(const QString& sourceCode, const QString& fileOrUri) {
  unloadLuaPlayground();
  unloadC99Playground();

  if (!m_tempDir || !m_tempDir->isValid()) {
    m_tempDir = std::make_unique<QTemporaryDir>();
  }
  if (!m_tempDir->isValid()) {
    emit logMessage(QStringLiteral("[Playground Error] Unable to allocate temporary build directory."), true);
    return false;
  }

  const QString incDir = locateIncludeDirectory();
  if (incDir.isEmpty()) {
    emit logMessage(QStringLiteral("[Playground Error] Could not locate include/gridlock/plugin_api.h."), true);
    return false;
  }

  const uint64_t seq = m_buildSeq++;
  const QString srcPath = m_tempDir->filePath(QStringLiteral("playground_%1.c").arg(seq));
  const QString soPath = m_tempDir->filePath(QStringLiteral("libplayground_%1.so").arg(seq));
  {
    QFile sf(srcPath);
    if (!sf.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
      emit logMessage(QStringLiteral("[Playground Error] Failed to write temporary C99 source."), true);
      return false;
    }
    sf.write(sourceCode.toUtf8());
  }

  QProcess cc;
  cc.start(QStringLiteral("cc"),
           {QStringLiteral("-std=c99"), QStringLiteral("-shared"), QStringLiteral("-fPIC"),
            QStringLiteral("-Wall"), QStringLiteral("-Wextra"),
            QStringLiteral("-I") + incDir, srcPath, QStringLiteral("-o"), soPath});
  if (!cc.waitForFinished(15000)) {
    cc.kill();
    emit logMessage(QStringLiteral("[Playground Error] C99 compiler timed out."), true);
    return false;
  }

  const QString stderrText = QString::fromUtf8(cc.readAllStandardError());
  auto diags = parseCompilerDiagnostics(stderrText, srcPath, fileOrUri);
  if (cc.exitStatus() != QProcess::NormalExit || cc.exitCode() != 0) {
    if (diags.isEmpty()) {
      gridlock::core::CompilerDiagnostic fallback;
      fallback.filePath = fileOrUri;
      fallback.line = 1;
      fallback.column = 1;
      fallback.severity = gridlock::core::DiagnosticSeverity::Error;
      fallback.message = QStringLiteral("[C99 Playground] Compilation failed: %1").arg(stderrText.trimmed());
      diags.append(fallback);
    }
    emit diagnosticsProduced(diags);
    emit logMessage(QStringLiteral("[Playground C99 Compile Error]\n%1").arg(stderrText.trimmed()), true);
    emit activePluginChanged(false, QString());
    return false;
  }

  auto lib = std::make_unique<QLibrary>(soPath);
  lib->setLoadHints(QLibrary::ResolveAllSymbolsHint);
  if (!lib->load()) {
    const QString msg = QStringLiteral("Failed to load compiled playground .so: %1").arg(lib->errorString());
    emit logMessage(QStringLiteral("[Playground Error] ") + msg, true);
    return false;
  }

  const QFunctionPointer rawSym = lib->resolve(GRIDLOCK_PLUGIN_INIT_SYMBOL);
  if (!rawSym) {
    lib->unload();
    emit logMessage(QStringLiteral("[Playground Error] Missing gridlock_plugin_init symbol."), true);
    return false;
  }

  auto* bridge = m_pluginManager->hostBridge();
  m_c99Ctx = std::make_unique<PluginBindingContext>();
  m_c99Ctx->bridge = bridge;
  m_c99Ctx->numericPluginId = kC99PlaygroundNumericId;
  m_c99Ctx->pluginId = QStringLiteral("org.gridlock.playground.c99");
  m_c99Ctx->workspaceTrusted = true;
  m_c99Api = std::make_unique<gridlock_host_api_t>(bridge->makeHostApi(m_c99Ctx.get()));
  m_c99Ctx->boundApi = m_c99Api.get();

  m_c99Desc = gridlock_plugin_descriptor_t{};
  m_c99Desc.api_version = GRIDLOCK_PLUGIN_API_VERSION;
  m_c99Desc.struct_size = static_cast<uint32_t>(sizeof(gridlock_plugin_descriptor_t));

  GridLockStatus st = GRIDLOCK_ERR_UNSUPPORTED;
  {
    mcp::McpPluginBridge::ScopedActiveOwner mcpOwner(
        bridge->mcpBridge(), kC99PlaygroundNumericId, QStringLiteral("org.gridlock.playground.c99"),
        QStringLiteral("c99"));
    try {
      st = reinterpret_cast<gridlock_plugin_init_fn_t>(rawSym)(m_c99Api.get(), &m_c99Desc);
    } catch (...) {
      st = GRIDLOCK_ERR_EVAL_FAILED;
    }
  }
  const bool abiMajorOk =
      (GRIDLOCK_API_VERSION_MAJOR(m_c99Desc.api_version) == GRIDLOCK_PLUGIN_ABI_MAJOR);
  const bool abiMinorOk =
      (GRIDLOCK_API_VERSION_MINOR(m_c99Desc.api_version) <= GRIDLOCK_PLUGIN_ABI_MINOR);
  const bool descSizeOk =
      (m_c99Desc.struct_size >= static_cast<uint32_t>(sizeof(gridlock_plugin_descriptor_t)));
  if (st != GRIDLOCK_OK || !abiMajorOk || !abiMinorOk || !descSizeOk) {
    bridge->notifyPluginUnloading(kC99PlaygroundNumericId, QStringLiteral("org.gridlock.playground.c99"));
    lib->unload();
    m_c99Api.reset();
    m_c99Ctx.reset();
    emit logMessage(
        QStringLiteral("[Playground Error] gridlock_plugin_init failed (status=%1, abi=v%2.%3).")
            .arg(st)
            .arg(GRIDLOCK_API_VERSION_MAJOR(m_c99Desc.api_version))
            .arg(GRIDLOCK_API_VERSION_MINOR(m_c99Desc.api_version)),
        true);
    return false;
  }

  m_c99Lib = std::move(lib);
  m_c99Active = true;
  const QString resolvedC99Id = (m_c99Desc.plugin_id_utf8 && m_c99Desc.plugin_id_utf8[0] != '\0')
                                    ? QString::fromUtf8(m_c99Desc.plugin_id_utf8).trimmed()
                                    : QStringLiteral("org.gridlock.playground.c99");
  m_c99Ctx->pluginId = resolvedC99Id;
  bridge->notifyPluginLoaded(kC99PlaygroundNumericId, resolvedC99Id);
  m_activeLabel = QStringLiteral("C99: %1")
                      .arg(m_c99Desc.plugin_name_utf8 ? QString::fromUtf8(m_c99Desc.plugin_name_utf8)
                                                      : QFileInfo(fileOrUri).fileName());
  bridge->commandRegistry()->updatePluginIdentity(
      kC99PlaygroundNumericId, resolvedC99Id, m_activeLabel);
  emit diagnosticsProduced(diags);
  emit logMessage(QStringLiteral("[Playground] Compiled & loaded %1 cleanly.").arg(m_activeLabel), false);
  emit activePluginChanged(true, m_activeLabel);
  return true;
}

}  // namespace gridlock::core::plugins
