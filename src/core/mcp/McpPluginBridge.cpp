/**
 * @file McpPluginBridge.cpp
 * @brief Unified C99 & Lua plugin MCP bridge (`gridlock_mcp_api_t`) with namespace isolation,
 *        permission enforcement, 256 KiB output caps, main-thread marshaling, and unload cleanup.
 */

#include "McpPluginBridge.hpp"

#include "core/plugins/loader/PluginManager.hpp"

#include <QJsonDocument>
#include <QJsonParseError>
#include <QMetaObject>
#include <QRegularExpression>
#include <QSet>
#include <QThread>

#include <algorithm>
#include <cstring>
#include <exception>
#include <utility>
#include <vector>

namespace gridlock::core::mcp {

namespace {

constexpr int kErrInvalidParams = -32602;
constexpr int kErrInternalError = -32603;
constexpr int kErrResourceNotFound = -32002;
constexpr int kErrPermissionDenied = -32003;

struct ActiveOwnerFrame {
  McpPluginBridge* bridge = nullptr;
  uint32_t numericPluginId = 0u;
  QString ownerId;
  QString kind;
};

thread_local std::vector<ActiveOwnerFrame> tl_ownerStack;

std::mutex& defaultBridgeMutex() {
  static std::mutex m;
  return m;
}

std::vector<McpPluginBridge*>& liveBridges() {
  static std::vector<McpPluginBridge*> bridges;
  return bridges;
}

bool isCoreToolName(const QString& name) {
  static const QSet<QString> kCoreTools = {
      QStringLiteral("get_session_status"),
      QStringLiteral("list_ranks"),
      QStringLiteral("get_call_stack"),
      QStringLiteral("evaluate_expression"),
      QStringLiteral("list_variables"),
      QStringLiteral("set_breakpoint"),
      QStringLiteral("remove_breakpoint"),
      QStringLiteral("step_execution"),
      QStringLiteral("get_mpi_diagnostics"),
      QStringLiteral("get_openmp_state"),
      QStringLiteral("list_loaded_plugins"),
  };
  return kCoreTools.contains(name);
}

QJsonObject parseInputSchemaJson(const char* rawJson) {
  QJsonObject fallback{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"), QJsonObject{}}};
  if (rawJson == nullptr || rawJson[0] == '\0') return fallback;
  QJsonParseError err{};
  const QJsonDocument doc = QJsonDocument::fromJson(QByteArray(rawJson), &err);
  if (err.error != QJsonParseError::NoError || !doc.isObject()) return fallback;
  QJsonObject obj = doc.object();
  if (!obj.contains(QStringLiteral("type"))) {
    obj[QStringLiteral("type")] = QStringLiteral("object");
  }
  return obj;
}

}  // namespace

McpPluginBridge::ScopedActiveOwner::ScopedActiveOwner(McpPluginBridge* bridge,
                                                      uint32_t numericPluginId,
                                                      const QString& ownerId,
                                                      const QString& kind) {
  if (bridge != nullptr) {
    tl_ownerStack.push_back(ActiveOwnerFrame{
        bridge,
        numericPluginId,
        ownerId.trimmed(),
        kind.trimmed().isEmpty() ? inferPluginKind(ownerId) : kind.trimmed(),
    });
    m_pushed = true;
  }
}

McpPluginBridge::ScopedActiveOwner::~ScopedActiveOwner() {
  if (m_pushed && !tl_ownerStack.empty()) {
    tl_ownerStack.pop_back();
  }
}

McpPluginBridge::McpPluginBridge(QObject* parent) : QObject(parent) {
  m_vtable.struct_size = static_cast<uint32_t>(sizeof(gridlock_mcp_api_t));
  m_vtable.is_enabled = &McpPluginBridge::cbIsEnabled;
  m_vtable.is_read_write_enabled = &McpPluginBridge::cbIsReadWriteEnabled;
  m_vtable.register_tool = &McpPluginBridge::cbRegisterTool;
  m_vtable.unregister_tool = &McpPluginBridge::cbUnregisterTool;
  m_vtable.register_resource = &McpPluginBridge::cbRegisterResource;
  m_vtable.unregister_resource = &McpPluginBridge::cbUnregisterResource;
  for (void*& slot : m_vtable._reserved) {
    slot = nullptr;
  }

  std::lock_guard<std::mutex> lock(defaultBridgeMutex());
  liveBridges().push_back(this);
}

McpPluginBridge::~McpPluginBridge() {
  clearAll();
  std::lock_guard<std::mutex> lock(defaultBridgeMutex());
  auto& bridges = liveBridges();
  bridges.erase(std::remove(bridges.begin(), bridges.end(), this), bridges.end());
}

void McpPluginBridge::setMcpServerState(bool enabled, bool readWriteEnabled) noexcept {
  m_mcpEnabled.store(enabled, std::memory_order_release);
  m_readWriteEnabled.store(enabled && readWriteEnabled, std::memory_order_release);
}

void McpPluginBridge::setFallbackOwner(uint32_t numericPluginId,
                                       const QString& ownerId,
                                       const QString& kind) {
  std::lock_guard<std::mutex> lock(m_mutex);
  m_fallbackNumericId = numericPluginId;
  m_fallbackOwnerId = ownerId.trimmed();
  m_fallbackKind = kind.trimmed().isEmpty() ? inferPluginKind(ownerId) : kind.trimmed();
}

QString McpPluginBridge::inferPluginKind(const QString& ownerId) {
  const QString low = ownerId.trimmed().toLower();
  if (low == QLatin1String("org.gridlock.lua") ||
      low == QLatin1String("org.gridlock.playground.lua") ||
      low.startsWith(QLatin1String("lua."))) {
    return QStringLiteral("lua");
  }
  return QStringLiteral("c99");
}

QString McpPluginBridge::sanitizeOwnerSlug(const QString& ownerId) {
  const QString trimmed = ownerId.trimmed();
  if (trimmed.isEmpty() || trimmed.contains(QStringLiteral(".."))) return {};
  static const QRegularExpression kValidOwnerRe(QStringLiteral(R"(^[A-Za-z0-9][A-Za-z0-9._-]{0,95}$)"));
  if (!kValidOwnerRe.match(trimmed).hasMatch()) return {};
  if (trimmed.endsWith(QLatin1Char('.'))) return {};
  return trimmed;
}

bool McpPluginBridge::isValidShortToolName(const QString& name) {
  const QString trimmed = name.trimmed();
  if (trimmed.isEmpty() || trimmed.size() > 64) return false;
  if (trimmed.contains(QStringLiteral("..")) || trimmed.startsWith(QLatin1String("plugin."))) {
    return false;
  }
  if (isCoreToolName(trimmed)) return false;
  static const QRegularExpression kToolRe(QStringLiteral(R"(^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$)"));
  return kToolRe.match(trimmed).hasMatch();
}

bool McpPluginBridge::isValidResourceSuffix(const QString& suffix) {
  const QString trimmed = suffix.trimmed();
  if (trimmed.isEmpty() || trimmed.size() > 128) return false;
  if (trimmed.startsWith(QLatin1Char('/')) || trimmed.endsWith(QLatin1Char('/')) ||
      trimmed.contains(QStringLiteral("..")) || trimmed.contains(QStringLiteral("://")) ||
      trimmed.contains(QStringLiteral("//"))) {
    return false;
  }
  static const QRegularExpression kResRe(QStringLiteral(R"(^[A-Za-z0-9][A-Za-z0-9._/-]{0,127}$)"));
  return kResRe.match(trimmed).hasMatch();
}

McpPluginBridge* McpPluginBridge::resolveActiveBridge(uint32_t* outNumericId,
                                                      QString* outOwnerId,
                                                      QString* outKind) noexcept {
  try {
    if (!tl_ownerStack.empty()) {
      const ActiveOwnerFrame& top = tl_ownerStack.back();
      if (outNumericId) *outNumericId = top.numericPluginId;
      if (outOwnerId) *outOwnerId = top.ownerId;
      if (outKind) *outKind = top.kind;
      return top.bridge;
    }
    McpPluginBridge* fallback = nullptr;
    {
      std::lock_guard<std::mutex> lock(defaultBridgeMutex());
      if (!liveBridges().empty()) fallback = liveBridges().back();
    }
    if (!fallback) return nullptr;
    std::lock_guard<std::mutex> lock(fallback->m_mutex);
    if (outNumericId) *outNumericId = fallback->m_fallbackNumericId;
    if (outOwnerId) *outOwnerId = fallback->m_fallbackOwnerId;
    if (outKind) *outKind = fallback->m_fallbackKind;
    return fallback;
  } catch (...) {
    return nullptr;
  }
}

int GRIDLOCK_CALL McpPluginBridge::cbIsEnabled() noexcept {
  McpPluginBridge* bridge = resolveActiveBridge(nullptr, nullptr, nullptr);
  return (bridge && bridge->isMcpEnabled()) ? 1 : 0;
}

int GRIDLOCK_CALL McpPluginBridge::cbIsReadWriteEnabled() noexcept {
  McpPluginBridge* bridge = resolveActiveBridge(nullptr, nullptr, nullptr);
  return (bridge && bridge->isReadWriteEnabled()) ? 1 : 0;
}

int GRIDLOCK_CALL McpPluginBridge::cbRegisterTool(const gridlock_mcp_tool_spec_t* spec,
                                                  gridlock_mcp_tool_cb_t callback,
                                                  void* userData) noexcept {
  try {
    uint32_t numericId = 0u;
    QString ownerId;
    QString kind;
    McpPluginBridge* bridge = resolveActiveBridge(&numericId, &ownerId, &kind);
    if (!bridge) return GRIDLOCK_ERR_UNSUPPORTED;
    return bridge->registerToolInternal(numericId, ownerId, kind, spec, callback, userData);
  } catch (...) {
    return GRIDLOCK_ERR_EVAL_FAILED;
  }
}

int GRIDLOCK_CALL McpPluginBridge::cbUnregisterTool(const char* name) noexcept {
  try {
    if (!name || name[0] == '\0') return GRIDLOCK_ERR_INVALID_ARG;
    uint32_t numericId = 0u;
    QString ownerId;
    McpPluginBridge* bridge = resolveActiveBridge(&numericId, &ownerId, nullptr);
    if (!bridge) return GRIDLOCK_ERR_UNSUPPORTED;
    return bridge->unregisterToolInternal(numericId, ownerId, QString::fromUtf8(name).trimmed());
  } catch (...) {
    return GRIDLOCK_ERR_EVAL_FAILED;
  }
}

int GRIDLOCK_CALL McpPluginBridge::cbRegisterResource(const gridlock_mcp_resource_spec_t* spec,
                                                      gridlock_mcp_resource_cb_t callback,
                                                      void* userData) noexcept {
  try {
    uint32_t numericId = 0u;
    QString ownerId;
    QString kind;
    McpPluginBridge* bridge = resolveActiveBridge(&numericId, &ownerId, &kind);
    if (!bridge) return GRIDLOCK_ERR_UNSUPPORTED;
    return bridge->registerResourceInternal(numericId, ownerId, kind, spec, callback, userData);
  } catch (...) {
    return GRIDLOCK_ERR_EVAL_FAILED;
  }
}

int GRIDLOCK_CALL McpPluginBridge::cbUnregisterResource(const char* uriSuffix) noexcept {
  try {
    if (!uriSuffix || uriSuffix[0] == '\0') return GRIDLOCK_ERR_INVALID_ARG;
    uint32_t numericId = 0u;
    QString ownerId;
    McpPluginBridge* bridge = resolveActiveBridge(&numericId, &ownerId, nullptr);
    if (!bridge) return GRIDLOCK_ERR_UNSUPPORTED;
    return bridge->unregisterResourceInternal(numericId, ownerId, QString::fromUtf8(uriSuffix).trimmed());
  } catch (...) {
    return GRIDLOCK_ERR_EVAL_FAILED;
  }
}

int McpPluginBridge::registerToolInternal(uint32_t numericPluginId,
                                          const QString& ownerId,
                                          const QString& kind,
                                          const gridlock_mcp_tool_spec_t* spec,
                                          gridlock_mcp_tool_cb_t callback,
                                          void* userData) {
  if (!spec || !callback) return GRIDLOCK_ERR_INVALID_ARG;
  if (spec->struct_size < static_cast<uint32_t>(sizeof(gridlock_mcp_tool_spec_t))) {
    return GRIDLOCK_ERR_ABI_MISMATCH;
  }
  const QString shortName = spec->name ? QString::fromUtf8(spec->name).trimmed() : QString();
  if (!isValidShortToolName(shortName)) return GRIDLOCK_ERR_INVALID_ARG;
  const QString ownerSlug = sanitizeOwnerSlug(ownerId);
  if (ownerSlug.isEmpty()) return GRIDLOCK_ERR_PERMISSION_DENIED;
  const QString fullName = QStringLiteral("plugin.%1.%2").arg(ownerSlug, shortName);

  RegisteredTool entry;
  entry.numericPluginId = numericPluginId;
  entry.ownerId = ownerId.trimmed();
  entry.ownerSlug = ownerSlug;
  entry.kind = kind.trimmed().isEmpty() ? inferPluginKind(ownerId) : kind.trimmed();
  entry.shortName = shortName;
  entry.fullName = fullName;
  entry.description = spec->description ? QString::fromUtf8(spec->description).trimmed() : QString();
  entry.inputSchema = parseInputSchemaJson(spec->input_schema_json);
  entry.readOnly = (spec->read_only != 0);
  entry.callback = callback;
  entry.userData = userData;

  {
    std::lock_guard<std::mutex> lock(m_mutex);
    int ownedCount = 0;
    for (int i = 0; i < m_tools.size(); ++i) {
      const auto& cur = m_tools.at(i);
      const bool sameOwner = (cur.ownerSlug == ownerSlug) ||
                             (numericPluginId != 0u && cur.numericPluginId == numericPluginId);
      if (sameOwner) ++ownedCount;
      if (cur.fullName == fullName) {
        if (!sameOwner) return GRIDLOCK_ERR_PERMISSION_DENIED;
        m_tools[i] = std::move(entry);
        emit pluginMcpRegistrationsChanged();
        return GRIDLOCK_OK;
      }
    }
    if (ownedCount >= kMaxToolsPerPlugin) return GRIDLOCK_ERR_PERMISSION_DENIED;
    m_tools.append(std::move(entry));
  }
  emit pluginMcpRegistrationsChanged();
  return GRIDLOCK_OK;
}

int McpPluginBridge::unregisterToolInternal(uint32_t numericPluginId,
                                            const QString& ownerId,
                                            const QString& rawName) {
  const QString ownerSlug = sanitizeOwnerSlug(ownerId);
  const QString fullCandidate = (!ownerSlug.isEmpty() && !rawName.startsWith(QLatin1String("plugin.")))
                                    ? QStringLiteral("plugin.%1.%2").arg(ownerSlug, rawName)
                                    : rawName;
  bool removed = false;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (int i = m_tools.size() - 1; i >= 0; --i) {
      const auto& cur = m_tools.at(i);
      const bool sameOwner = (numericPluginId != 0u && cur.numericPluginId == numericPluginId) ||
                             (!ownerSlug.isEmpty() && cur.ownerSlug == ownerSlug);
      if (sameOwner && (cur.fullName == fullCandidate || cur.shortName == rawName)) {
        m_tools.removeAt(i);
        removed = true;
      }
    }
  }
  if (removed) emit pluginMcpRegistrationsChanged();
  return removed ? GRIDLOCK_OK : GRIDLOCK_ERR_NOT_FOUND;
}

int McpPluginBridge::registerResourceInternal(uint32_t numericPluginId,
                                              const QString& ownerId,
                                              const QString& kind,
                                              const gridlock_mcp_resource_spec_t* spec,
                                              gridlock_mcp_resource_cb_t callback,
                                              void* userData) {
  if (!spec || !callback) return GRIDLOCK_ERR_INVALID_ARG;
  if (spec->struct_size < static_cast<uint32_t>(sizeof(gridlock_mcp_resource_spec_t))) {
    return GRIDLOCK_ERR_ABI_MISMATCH;
  }
  const QString suffix = spec->uri_suffix ? QString::fromUtf8(spec->uri_suffix).trimmed() : QString();
  if (!isValidResourceSuffix(suffix)) return GRIDLOCK_ERR_INVALID_ARG;
  const QString ownerSlug = sanitizeOwnerSlug(ownerId);
  if (ownerSlug.isEmpty()) return GRIDLOCK_ERR_PERMISSION_DENIED;
  const QString fullUri = QStringLiteral("gridlock://plugin/%1/%2").arg(ownerSlug, suffix);

  RegisteredResource entry;
  entry.numericPluginId = numericPluginId;
  entry.ownerId = ownerId.trimmed();
  entry.ownerSlug = ownerSlug;
  entry.kind = kind.trimmed().isEmpty() ? inferPluginKind(ownerId) : kind.trimmed();
  entry.uriSuffix = suffix;
  entry.fullUri = fullUri;
  entry.name = (spec->name && spec->name[0] != '\0') ? QString::fromUtf8(spec->name).trimmed() : suffix;
  entry.description = spec->description ? QString::fromUtf8(spec->description).trimmed() : QString();
  entry.mimeType = (spec->mime_type && spec->mime_type[0] != '\0')
                       ? QString::fromUtf8(spec->mime_type).trimmed()
                       : QStringLiteral("application/json");
  entry.callback = callback;
  entry.userData = userData;

  {
    std::lock_guard<std::mutex> lock(m_mutex);
    int ownedCount = 0;
    for (int i = 0; i < m_resources.size(); ++i) {
      const auto& cur = m_resources.at(i);
      const bool sameOwner = (cur.ownerSlug == ownerSlug) ||
                             (numericPluginId != 0u && cur.numericPluginId == numericPluginId);
      if (sameOwner) ++ownedCount;
      if (cur.fullUri == fullUri) {
        if (!sameOwner) return GRIDLOCK_ERR_PERMISSION_DENIED;
        m_resources[i] = std::move(entry);
        emit pluginMcpRegistrationsChanged();
        return GRIDLOCK_OK;
      }
    }
    if (ownedCount >= kMaxResourcesPerPlugin) return GRIDLOCK_ERR_PERMISSION_DENIED;
    m_resources.append(std::move(entry));
  }
  emit pluginMcpRegistrationsChanged();
  return GRIDLOCK_OK;
}

int McpPluginBridge::unregisterResourceInternal(uint32_t numericPluginId,
                                                const QString& ownerId,
                                                const QString& rawSuffix) {
  const QString ownerSlug = sanitizeOwnerSlug(ownerId);
  const QString fullCandidate =
      (!ownerSlug.isEmpty() && !rawSuffix.startsWith(QLatin1String("gridlock://")))
          ? QStringLiteral("gridlock://plugin/%1/%2").arg(ownerSlug, rawSuffix)
          : rawSuffix;
  bool removed = false;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (int i = m_resources.size() - 1; i >= 0; --i) {
      const auto& cur = m_resources.at(i);
      const bool sameOwner = (numericPluginId != 0u && cur.numericPluginId == numericPluginId) ||
                             (!ownerSlug.isEmpty() && cur.ownerSlug == ownerSlug);
      if (sameOwner && (cur.fullUri == fullCandidate || cur.uriSuffix == rawSuffix)) {
        m_resources.removeAt(i);
        removed = true;
      }
    }
  }
  if (removed) emit pluginMcpRegistrationsChanged();
  return removed ? GRIDLOCK_OK : GRIDLOCK_ERR_NOT_FOUND;
}

void McpPluginBridge::onPluginLoaded(uint32_t numericPluginId, const QString& pluginId) {
  const QString newSlug = sanitizeOwnerSlug(pluginId);
  if (numericPluginId == 0u || newSlug.isEmpty()) return;
  const QString newKind = inferPluginKind(pluginId);
  bool changed = false;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& tool : m_tools) {
      if (tool.numericPluginId == numericPluginId && tool.ownerSlug != newSlug) {
        tool.ownerId = pluginId.trimmed();
        tool.ownerSlug = newSlug;
        tool.kind = newKind;
        tool.fullName = QStringLiteral("plugin.%1.%2").arg(newSlug, tool.shortName);
        changed = true;
      }
    }
    for (auto& res : m_resources) {
      if (res.numericPluginId == numericPluginId && res.ownerSlug != newSlug) {
        res.ownerId = pluginId.trimmed();
        res.ownerSlug = newSlug;
        res.kind = newKind;
        res.fullUri = QStringLiteral("gridlock://plugin/%1/%2").arg(newSlug, res.uriSuffix);
        changed = true;
      }
    }
  }
  if (changed) emit pluginMcpRegistrationsChanged();
}

void McpPluginBridge::onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) {
  unregisterAllForPlugin(numericPluginId, pluginId);
}

void McpPluginBridge::unregisterAllForOwner(const QString& ownerId) {
  unregisterAllForPlugin(0u, ownerId);
}

void McpPluginBridge::unregisterAllForPlugin(uint32_t numericPluginId, const QString& ownerId) {
  const QString trimmed = ownerId.trimmed();
  const QString slug = sanitizeOwnerSlug(trimmed);
  bool changed = false;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (int i = m_tools.size() - 1; i >= 0; --i) {
      const auto& t = m_tools.at(i);
      const bool matchNum = (numericPluginId != 0u && t.numericPluginId == numericPluginId);
      const bool matchId = !trimmed.isEmpty() && (t.ownerId == trimmed || (!slug.isEmpty() && t.ownerSlug == slug));
      if (matchNum || matchId) {
        m_tools.removeAt(i);
        changed = true;
      }
    }
    for (int i = m_resources.size() - 1; i >= 0; --i) {
      const auto& r = m_resources.at(i);
      const bool matchNum = (numericPluginId != 0u && r.numericPluginId == numericPluginId);
      const bool matchId = !trimmed.isEmpty() && (r.ownerId == trimmed || (!slug.isEmpty() && r.ownerSlug == slug));
      if (matchNum || matchId) {
        m_resources.removeAt(i);
        changed = true;
      }
    }
  }
  if (changed) emit pluginMcpRegistrationsChanged();
}

void McpPluginBridge::clearAll() {
  bool hadAny = false;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    hadAny = !m_tools.isEmpty() || !m_resources.isEmpty();
    m_tools.clear();
    m_resources.clear();
    m_fallbackNumericId = 0u;
    m_fallbackOwnerId.clear();
    m_fallbackKind.clear();
  }
  if (hadAny) emit pluginMcpRegistrationsChanged();
}

QJsonArray McpPluginBridge::listPluginTools() const {
  QJsonArray out;
  std::lock_guard<std::mutex> lock(m_mutex);
  for (const auto& t : m_tools) {
    out.append(QJsonObject{
        {QStringLiteral("name"), t.fullName},
        {QStringLiteral("description"), t.description},
        {QStringLiteral("inputSchema"), t.inputSchema},
        {QStringLiteral("annotations"), QJsonObject{
                                            {QStringLiteral("readOnlyHint"), t.readOnly},
                                            {QStringLiteral("destructiveHint"), !t.readOnly},
                                            {QStringLiteral("pluginId"), t.ownerId},
                                            {QStringLiteral("pluginKind"), t.kind},
                                        }},
    });
  }
  return out;
}

QJsonArray McpPluginBridge::listPluginResources() const {
  QJsonArray out;
  std::lock_guard<std::mutex> lock(m_mutex);
  for (const auto& r : m_resources) {
    out.append(QJsonObject{
        {QStringLiteral("uri"), r.fullUri},
        {QStringLiteral("name"), r.name},
        {QStringLiteral("description"), r.description},
        {QStringLiteral("mimeType"), r.mimeType},
    });
  }
  return out;
}

bool McpPluginBridge::hasPluginTool(const QString& fullName) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return std::any_of(m_tools.cbegin(), m_tools.cend(),
                     [&](const RegisteredTool& t) { return t.fullName == fullName; });
}

bool McpPluginBridge::hasPluginResource(const QString& fullUri) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return std::any_of(m_resources.cbegin(), m_resources.cend(),
                     [&](const RegisteredResource& r) { return r.fullUri == fullUri; });
}

bool McpPluginBridge::invokePluginTool(const QString& fullName,
                                       const QJsonObject& args,
                                       bool readWriteAllowed,
                                       QJsonObject* outPayload,
                                       int* outErrorCode,
                                       QString* outErrorMessage) {
  RegisteredTool tool;
  bool found = false;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& t : m_tools) {
      if (t.fullName == fullName) {
        tool = t;
        found = true;
        break;
      }
    }
  }
  if (!found || !tool.callback) {
    if (outErrorCode) *outErrorCode = kErrInvalidParams;
    if (outErrorMessage) *outErrorMessage = QStringLiteral("Unknown plugin MCP tool '%1'.").arg(fullName);
    return false;
  }
  if (!tool.readOnly && !readWriteAllowed) {
    if (outErrorCode) *outErrorCode = kErrPermissionDenied;
    if (outErrorMessage) {
      *outErrorMessage = QStringLiteral("Plugin tool '%1' requires MCP read-write mode (explicit opt-in).").arg(fullName);
    }
    return false;
  }

  const QByteArray argsJson = QJsonDocument(args).toJson(QJsonDocument::Compact);
  std::vector<char> outBuf(kMaxOutputBytes + 1u, '\0');
  size_t writtenLen = 0u;
  int rc = GRIDLOCK_ERR_EVAL_FAILED;
  QString exceptionMsg;

  auto runCallback = [&]() {
    ScopedActiveOwner ownerScope(this, tool.numericPluginId, tool.ownerId, tool.kind);
    try {
      rc = tool.callback(argsJson.constData(), outBuf.data(), kMaxOutputBytes, &writtenLen, tool.userData);
    } catch (const std::exception& e) {
      exceptionMsg = QString::fromUtf8(e.what());
      rc = GRIDLOCK_ERR_EVAL_FAILED;
    } catch (...) {
      exceptionMsg = QStringLiteral("Unhandled non-standard exception in plugin MCP tool callback.");
      rc = GRIDLOCK_ERR_EVAL_FAILED;
    }
  };

  if (QThread::currentThread() == thread()) {
    runCallback();
  } else {
    (void)QMetaObject::invokeMethod(this, runCallback, Qt::BlockingQueuedConnection);
  }

  if (rc == GRIDLOCK_ERR_BUFFER_TOO_SMALL || writtenLen > kMaxOutputBytes) {
    if (outErrorCode) *outErrorCode = kErrInternalError;
    if (outErrorMessage) {
      *outErrorMessage = QStringLiteral("Plugin tool '%1' output exceeded the 256 KiB cap.").arg(fullName);
    }
    return false;
  }
  if (rc != GRIDLOCK_OK) {
    if (outErrorCode) *outErrorCode = kErrInternalError;
    if (outErrorMessage) {
      *outErrorMessage = exceptionMsg.isEmpty()
                             ? QStringLiteral("Plugin tool '%1' failed with status %2.").arg(fullName).arg(rc)
                             : QStringLiteral("Plugin tool '%1' threw: %2").arg(fullName, exceptionMsg);
    }
    return false;
  }

  const size_t effectiveLen = (writtenLen > 0u) ? (std::min)(writtenLen, kMaxOutputBytes)
                                                : strnlen(outBuf.data(), kMaxOutputBytes);
  const QByteArray rawBytes(outBuf.data(), static_cast<qsizetype>(effectiveLen));
  QJsonParseError parseErr{};
  const QJsonDocument doc = QJsonDocument::fromJson(rawBytes, &parseErr);
  if (outPayload) {
    if (parseErr.error == QJsonParseError::NoError && doc.isObject()) {
      *outPayload = doc.object();
    } else if (parseErr.error == QJsonParseError::NoError && doc.isArray()) {
      *outPayload = QJsonObject{{QStringLiteral("items"), doc.array()}};
    } else {
      *outPayload = QJsonObject{{QStringLiteral("output"), QString::fromUtf8(rawBytes)}};
    }
  }
  return true;
}

bool McpPluginBridge::readPluginResource(const QString& fullUri,
                                         QString* outMimeType,
                                         QString* outText,
                                         int* outErrorCode,
                                         QString* outErrorMessage) {
  RegisteredResource res;
  bool found = false;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& r : m_resources) {
      if (r.fullUri == fullUri) {
        res = r;
        found = true;
        break;
      }
    }
  }
  if (!found || !res.callback) {
    if (outErrorCode) *outErrorCode = kErrResourceNotFound;
    if (outErrorMessage) *outErrorMessage = QStringLiteral("Unknown plugin MCP resource URI '%1'.").arg(fullUri);
    return false;
  }

  std::vector<char> outBuf(kMaxOutputBytes + 1u, '\0');
  size_t writtenLen = 0u;
  int rc = GRIDLOCK_ERR_EVAL_FAILED;
  QString exceptionMsg;

  auto runCallback = [&]() {
    ScopedActiveOwner ownerScope(this, res.numericPluginId, res.ownerId, res.kind);
    try {
      rc = res.callback(outBuf.data(), kMaxOutputBytes, &writtenLen, res.userData);
    } catch (const std::exception& e) {
      exceptionMsg = QString::fromUtf8(e.what());
      rc = GRIDLOCK_ERR_EVAL_FAILED;
    } catch (...) {
      exceptionMsg = QStringLiteral("Unhandled non-standard exception in plugin MCP resource callback.");
      rc = GRIDLOCK_ERR_EVAL_FAILED;
    }
  };

  if (QThread::currentThread() == thread()) {
    runCallback();
  } else {
    (void)QMetaObject::invokeMethod(this, runCallback, Qt::BlockingQueuedConnection);
  }

  if (rc == GRIDLOCK_ERR_BUFFER_TOO_SMALL || writtenLen > kMaxOutputBytes) {
    if (outErrorCode) *outErrorCode = kErrInternalError;
    if (outErrorMessage) {
      *outErrorMessage = QStringLiteral("Plugin resource '%1' output exceeded the 256 KiB cap.").arg(fullUri);
    }
    return false;
  }
  if (rc != GRIDLOCK_OK) {
    if (outErrorCode) *outErrorCode = kErrInternalError;
    if (outErrorMessage) {
      *outErrorMessage = exceptionMsg.isEmpty()
                             ? QStringLiteral("Plugin resource '%1' failed with status %2.").arg(fullUri).arg(rc)
                             : QStringLiteral("Plugin resource '%1' threw: %2").arg(fullUri, exceptionMsg);
    }
    return false;
  }

  const size_t effectiveLen = (writtenLen > 0u) ? (std::min)(writtenLen, kMaxOutputBytes)
                                                : strnlen(outBuf.data(), kMaxOutputBytes);
  if (outMimeType) *outMimeType = res.mimeType;
  if (outText) *outText = QString::fromUtf8(outBuf.data(), static_cast<qsizetype>(effectiveLen));
  return true;
}

QVector<McpPluginBridge::OwnerRegistrationSummary> McpPluginBridge::ownerSummaries() const {
  QVector<OwnerRegistrationSummary> out;
  auto findOrAdd = [&](uint32_t numId, const QString& ownerId, const QString& kind) -> OwnerRegistrationSummary& {
    for (auto& s : out) {
      if ((numId != 0u && s.numericPluginId == numId) || s.ownerId == ownerId) return s;
    }
    out.append(OwnerRegistrationSummary{numId, ownerId, kind, {}, {}});
    return out.last();
  };
  std::lock_guard<std::mutex> lock(m_mutex);
  for (const auto& t : m_tools) {
    auto& s = findOrAdd(t.numericPluginId, t.ownerId, t.kind);
    if (!s.toolNames.contains(t.fullName)) s.toolNames.append(t.fullName);
  }
  for (const auto& r : m_resources) {
    auto& s = findOrAdd(r.numericPluginId, r.ownerId, r.kind);
    if (!s.resourceUris.contains(r.fullUri)) s.resourceUris.append(r.fullUri);
  }
  return out;
}

QJsonObject McpPluginBridge::buildLoadedPluginsPayload(const plugins::PluginManager* pluginManager) const {
  const QVector<OwnerRegistrationSummary> summaries = ownerSummaries();
  QHash<QString, OwnerRegistrationSummary> byId;
  for (const auto& s : summaries) {
    byId.insert(s.ownerId, s);
  }

  QJsonArray pluginsArr;
  QSet<QString> emittedIds;
  int totalTools = 0;
  int totalResources = 0;

  if (pluginManager != nullptr) {
    for (const auto& info : pluginManager->plugins()) {
      const QString id = info.id.trimmed();
      if (id.isEmpty()) continue;
      emittedIds.insert(id);
      const OwnerRegistrationSummary reg = byId.value(id);
      QJsonArray toolsArr;
      for (const QString& t : reg.toolNames) toolsArr.append(t);
      QJsonArray resArr;
      for (const QString& r : reg.resourceUris) resArr.append(r);
      totalTools += reg.toolNames.size();
      totalResources += reg.resourceUris.size();
      pluginsArr.append(QJsonObject{
          {QStringLiteral("id"), id},
          {QStringLiteral("name"), info.name.isEmpty() ? id : info.name},
          {QStringLiteral("kind"), inferPluginKind(id)},
          {QStringLiteral("abi_version"),
           QStringLiteral("%1.%2").arg(info.abiMajor > 0u ? info.abiMajor : GRIDLOCK_PLUGIN_ABI_MAJOR)
               .arg(info.abiMinor)},
          {QStringLiteral("version"), info.version},
          {QStringLiteral("enabled"), info.enabled},
          {QStringLiteral("trusted"), info.trusted},
          {QStringLiteral("mcp_tools"), toolsArr},
          {QStringLiteral("mcp_resources"), resArr},
      });
    }
  }

  for (const auto& s : summaries) {
    if (emittedIds.contains(s.ownerId)) continue;
    emittedIds.insert(s.ownerId);
    QJsonArray toolsArr;
    for (const QString& t : s.toolNames) toolsArr.append(t);
    QJsonArray resArr;
    for (const QString& r : s.resourceUris) resArr.append(r);
    totalTools += s.toolNames.size();
    totalResources += s.resourceUris.size();
    pluginsArr.append(QJsonObject{
        {QStringLiteral("id"), s.ownerId},
        {QStringLiteral("name"), s.ownerId},
        {QStringLiteral("kind"), s.kind.isEmpty() ? inferPluginKind(s.ownerId) : s.kind},
        {QStringLiteral("abi_version"),
         QStringLiteral("%1.%2").arg(GRIDLOCK_PLUGIN_ABI_MAJOR).arg(GRIDLOCK_PLUGIN_ABI_MINOR)},
        {QStringLiteral("version"), QString()},
        {QStringLiteral("enabled"), true},
        {QStringLiteral("trusted"), true},
        {QStringLiteral("mcp_tools"), toolsArr},
        {QStringLiteral("mcp_resources"), resArr},
    });
  }

  return QJsonObject{
      {QStringLiteral("plugins"), pluginsArr},
      {QStringLiteral("plugin_count"), pluginsArr.size()},
      {QStringLiteral("registered_mcp_tools"), totalTools},
      {QStringLiteral("registered_mcp_resources"), totalResources},
  };
}

}  // namespace gridlock::core::mcp
