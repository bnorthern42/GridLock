/**
 * @file PluginIdeProviderRegistry.cpp
 * @brief Implementation of `gridlock_ide_api_t` registration, validation, trust gating,
 *        built-in ID hijack protection, and deterministic pre-`dlclose()` teardown.
 */

#include "PluginIdeProviderRegistry.hpp"
#include "../PluginHostBridge.hpp"
#include "../PluginIdeBridgeStores.hpp"
#include "../PluginLanguagePackStores.hpp"
#include "../../lsp/PolyglotLspClient.hpp"
#include "../../project/providers/BuildSystemRegistry.hpp"
#include "../../refactor/RefactorRegistry.hpp"

#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cstring>

namespace gridlock::core::plugins {

namespace {

QString safeUtf8(const char* raw, size_t maxBytes = 4096u) {
  if (!raw) return {};
  return QString::fromUtf8(raw, static_cast<qsizetype>(strnlen(raw, maxBytes)));
}

bool readBoundedList(const char* const* arr, size_t count, size_t maxCount, QStringList& out) {
  out.clear();
  if (count > maxCount || (count > 0u && !arr)) return false;
  for (size_t i = 0u; i < count; ++i) {
    if (!arr[i]) return false;
    const QString item = safeUtf8(arr[i], 1024u).trimmed();
    if (item.isEmpty() || ide_detail::hasUnsafeControlBytes(item)) return false;
    if (!out.contains(item)) out.append(item);
  }
  return true;
}

bool isReservedBuildId(const QString& low) {
  static const QSet<QString> kBuiltins = {
      QStringLiteral("meson"),          QStringLiteral("bazel"),      QStringLiteral("cmake"),
      QStringLiteral("autotools"),      QStringLiteral("make"),       QStringLiteral("cargo"),
      QStringLiteral("odin"),           QStringLiteral("zig"),        QStringLiteral("ninja"),
      QStringLiteral("fpm"),            QStringLiteral("spack"),      QStringLiteral("xmake"),
      QStringLiteral("generic_script"), QStringLiteral("single_file_mpi"),
  };
  return kBuiltins.contains(low);
}

bool isReservedRefactorLangId(const QString& low) {
  static const QSet<QString> kBuiltins = {
      QStringLiteral("c"),    QStringLiteral("cpp"), QStringLiteral("fortran"),
      QStringLiteral("asm"),  QStringLiteral("rust"), QStringLiteral("zig"),
      QStringLiteral("odin"),
  };
  return kBuiltins.contains(low);
}

bool isReservedLspServerId(const QString& low) {
  static const QSet<QString> kBuiltins = {
      QStringLiteral("clangd"), QStringLiteral("fortls"), QStringLiteral("rust-analyzer"),
      QStringLiteral("zls"),    QStringLiteral("ols"),    QStringLiteral("polyglot"),
      QStringLiteral("autotools-language-server"),
  };
  return kBuiltins.contains(low);
}

bool isReservedFormatterId(const QString& low) {
  static const QSet<QString> kBuiltins = {
      QStringLiteral("clang-format"), QStringLiteral("fprettify"), QStringLiteral("rustfmt"),
      QStringLiteral("zig-fmt"),      QStringLiteral("odinfmt"),
  };
  return kBuiltins.contains(low);
}

bool isReservedIconId(const QString& low) {
  static const QSet<QString> kBuiltins = {
      QStringLiteral("dir"),     QStringLiteral("dir_src"),     QStringLiteral("dir_tests"),
      QStringLiteral("dir_scripts"), QStringLiteral("dir_docs"), QStringLiteral("dir_build"),
      QStringLiteral("build"),   QStringLiteral("cpp"),         QStringLiteral("hpp"),
      QStringLiteral("c"),       QStringLiteral("h"),           QStringLiteral("rust"),
      QStringLiteral("zig"),     QStringLiteral("zig_zon"),     QStringLiteral("odin"),
      QStringLiteral("fortran"), QStringLiteral("nasm"),        QStringLiteral("asm"),
      QStringLiteral("python"),  QStringLiteral("lua"),         QStringLiteral("org"),
      QStringLiteral("markdown"), QStringLiteral("file"),       QStringLiteral("artifact"),
  };
  return kBuiltins.contains(low);
}

bool isValidStaticSvg(const char* raw, size_t len) {
  if (!raw || len == 0u || len > GRIDLOCK_IDE_MAX_SVG_BYTES) return false;
  for (size_t i = 0u; i < len; ++i) {
    if (raw[i] == '\0') return false;
  }
  const QString text = QString::fromUtf8(raw, static_cast<qsizetype>(len));
  const QString trimmed = text.trimmed();
  const QString low = trimmed.toLower();
  if (!(low.startsWith(QLatin1String("<svg")) || low.startsWith(QLatin1String("<?xml")))) return false;
  if (!low.contains(QLatin1String("<svg")) || !low.contains(QLatin1String("</svg>"))) return false;
  // Reject external entities, active script, network/file URIs (excluding the standard SVG xmlns), and event handlers.
  QString sanitizedForUriScan = low;
  sanitizedForUriScan.replace(QStringLiteral("xmlns=\"http://www.w3.org/2000/svg\""), QString());
  sanitizedForUriScan.replace(QStringLiteral("xmlns='http://www.w3.org/2000/svg'"), QString());
  static const QStringList kForbidden = {
      QStringLiteral("<!doctype"),
      QStringLiteral("<!entity"),
      QStringLiteral("<script"),
      QStringLiteral("javascript:"),
      QStringLiteral("http://"),
      QStringLiteral("https://"),
      QStringLiteral("file://"),
      QStringLiteral("<foreignobject"),
      QStringLiteral("externalresourcesrequired"),
  };
  for (const QString& bad : kForbidden) {
    if (sanitizedForUriScan.contains(bad)) return false;
  }
  static const QRegularExpression kEventHandlerRe(QStringLiteral("\\bon[a-z]+\\s*="));
  if (kEventHandlerRe.match(low).hasMatch()) return false;
  return true;
}

bool isValidBadgeText(const QString& badge) {
  if (badge.isEmpty() || badge.size() > static_cast<qsizetype>(GRIDLOCK_IDE_MAX_BADGE_LEN)) return false;
  for (const QChar ch : badge) {
    if (ch.unicode() < 0x21u || ch.unicode() > 0x7Eu) return false;
  }
  return true;
}

template <typename Vec>
size_t countOwned(const Vec& list, uint32_t ownerId) {
  size_t n = 0u;
  for (const auto& e : list) {
    if (e.ownerPluginId == ownerId) ++n;
  }
  return n;
}

void invokeDestroySafe(gridlock_ide_user_data_destroy_fn_t fn, void* ud) noexcept {
  if (!fn) return;
  try {
    fn(ud);
  } catch (...) {
  }
}

}  // namespace

PluginIdeProviderRegistry::PluginIdeProviderRegistry(QObject* parent) : QObject(parent) {
  m_vtable.struct_size = static_cast<uint32_t>(sizeof(gridlock_ide_api_t));
  m_vtable.reserved_flags = 0u;
  m_vtable.register_build_provider = &PluginIdeProviderRegistry::cbRegisterBuildProvider;
  m_vtable.unregister_build_provider = &PluginIdeProviderRegistry::cbUnregisterBuildProvider;
  m_vtable.register_refactor_provider = &PluginIdeProviderRegistry::cbRegisterRefactorProvider;
  m_vtable.unregister_refactor_provider = &PluginIdeProviderRegistry::cbUnregisterRefactorProvider;
  m_vtable.register_lsp_server_profile = &PluginIdeProviderRegistry::cbRegisterLspServerProfile;
  m_vtable.unregister_lsp_server_profile = &PluginIdeProviderRegistry::cbUnregisterLspServerProfile;
  m_vtable.register_formatter = &PluginIdeProviderRegistry::cbRegisterFormatter;
  m_vtable.unregister_formatter = &PluginIdeProviderRegistry::cbUnregisterFormatter;
  m_vtable.register_file_icon = &PluginIdeProviderRegistry::cbRegisterFileIcon;
  m_vtable.unregister_file_icon = &PluginIdeProviderRegistry::cbUnregisterFileIcon;
  m_vtable.register_language_metadata = &PluginIdeProviderRegistry::cbRegisterLanguageMetadata;
  m_vtable.unregister_language_metadata = &PluginIdeProviderRegistry::cbUnregisterLanguageMetadata;
  m_vtable.register_diagnostic_parser = &PluginIdeProviderRegistry::cbRegisterDiagnosticParser;
  m_vtable.unregister_diagnostic_parser = &PluginIdeProviderRegistry::cbUnregisterDiagnosticParser;
}

PluginIdeProviderRegistry::~PluginIdeProviderRegistry() {
  clearAll();
}

PluginIdeProviderRegistry* PluginIdeProviderRegistry::resolveRegistry(
    void* hostCtx, PluginBindingContext** outCtx, bool requireTrusted) noexcept {
  auto* ctx = static_cast<PluginBindingContext*>(hostCtx);
  if (!ctx || !ctx->bridge) return nullptr;
  if (requireTrusted && (!ctx->workspaceTrusted || ctx->shuttingDown.load(std::memory_order_acquire))) {
    return nullptr;
  }
  if (outCtx) *outCtx = ctx;
  return ctx->bridge->ideProviderRegistry();
}

void PluginIdeProviderRegistry::onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) {
  Q_UNUSED(pluginId);
  std::vector<OwnedEntry> deadIcons, deadFormatters, deadDiagParsers, deadLangMeta, deadLsp,
      deadRefactor, deadBuild;
  auto extractOwned = [numericPluginId](std::vector<OwnedEntry>& src, std::vector<OwnedEntry>& dst) {
    src.erase(std::remove_if(src.begin(), src.end(),
                             [&](OwnedEntry& e) {
                               if (e.ownerPluginId == numericPluginId) {
                                 dst.push_back(std::move(e));
                                 return true;
                               }
                               return false;
                             }),
              src.end());
  };
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    extractOwned(m_iconEntries, deadIcons);
    extractOwned(m_formatterEntries, deadFormatters);
    extractOwned(m_diagParserEntries, deadDiagParsers);
    extractOwned(m_langMetadataEntries, deadLangMeta);
    extractOwned(m_lspEntries, deadLsp);
    extractOwned(m_refactorEntries, deadRefactor);
    extractOwned(m_buildEntries, deadBuild);
  }

  // Deterministic pre-dlclose() teardown across all 7 IDE registries:
  // 1) File icons (bumps generation -> invalidates FileIconProvider QIcon cache immediately)
  for (const auto& e : deadIcons) {
    (void)PluginFileIconStore::instance().unregisterIcon(e.key);
  }
  // 2) Code formatters (drop from store before invoking destroy_user_data)
  for (const auto& e : deadFormatters) {
    (void)PluginFormatterStore::instance().unregisterFormatter(e.key);
    invokeDestroySafe(e.destroyUserData, e.userData);
  }
  // 3) Diagnostic parsers (exclusive lock drains in-flight parse calls before destroy_user_data)
  for (const auto& e : deadDiagParsers) {
    (void)PluginDiagnosticParserStore::instance().unregisterParser(e.key);
    invokeDestroySafe(e.destroyUserData, e.userData);
  }
  // 4) Language metadata (drops language identity/comment/extension entries immediately)
  for (const auto& e : deadLangMeta) {
    (void)PluginLanguageMetadataStore::instance().unregisterMetadata(e.key);
  }
  // 5) LSP server profiles (shuts down active session and removes profile)
  for (const auto& e : deadLsp) {
    (void)PolyglotLspClient::instance().unregisterServerProfile(e.key);
  }
  // 6) Refactor providers (removes from shared RefactorRegistry before destroy_user_data)
  for (const auto& e : deadRefactor) {
    (void)refactor::RefactorRegistry::sharedInstance().unregisterProvider(e.key);
    invokeDestroySafe(e.destroyUserData, e.userData);
  }
  // 7) Build-system providers (removes from BuildSystemRegistry before destroy_user_data)
  for (const auto& e : deadBuild) {
    (void)BuildSystemRegistry::instance().unregisterProvider(e.key);
    invokeDestroySafe(e.destroyUserData, e.userData);
  }

  if (!deadIcons.empty() || !deadFormatters.empty() || !deadDiagParsers.empty() ||
      !deadLangMeta.empty() || !deadLsp.empty() || !deadRefactor.empty() || !deadBuild.empty()) {
    emit ideProvidersChanged(numericPluginId);
  }
}

void PluginIdeProviderRegistry::clearAll() {
  std::vector<OwnedEntry> deadIcons, deadFormatters, deadDiagParsers, deadLangMeta, deadLsp,
      deadRefactor, deadBuild;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    deadIcons.swap(m_iconEntries);
    deadFormatters.swap(m_formatterEntries);
    deadDiagParsers.swap(m_diagParserEntries);
    deadLangMeta.swap(m_langMetadataEntries);
    deadLsp.swap(m_lspEntries);
    deadRefactor.swap(m_refactorEntries);
    deadBuild.swap(m_buildEntries);
  }
  for (const auto& e : deadIcons) (void)PluginFileIconStore::instance().unregisterIcon(e.key);
  for (const auto& e : deadFormatters) {
    (void)PluginFormatterStore::instance().unregisterFormatter(e.key);
    invokeDestroySafe(e.destroyUserData, e.userData);
  }
  for (const auto& e : deadDiagParsers) {
    (void)PluginDiagnosticParserStore::instance().unregisterParser(e.key);
    invokeDestroySafe(e.destroyUserData, e.userData);
  }
  for (const auto& e : deadLangMeta) {
    (void)PluginLanguageMetadataStore::instance().unregisterMetadata(e.key);
  }
  for (const auto& e : deadLsp) (void)PolyglotLspClient::instance().unregisterServerProfile(e.key);
  for (const auto& e : deadRefactor) {
    (void)refactor::RefactorRegistry::sharedInstance().unregisterProvider(e.key);
    invokeDestroySafe(e.destroyUserData, e.userData);
  }
  for (const auto& e : deadBuild) {
    (void)BuildSystemRegistry::instance().unregisterProvider(e.key);
    invokeDestroySafe(e.destroyUserData, e.userData);
  }
}

size_t PluginIdeProviderRegistry::buildProviderCount() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_buildEntries.size();
}
size_t PluginIdeProviderRegistry::refactorProviderCount() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_refactorEntries.size();
}
size_t PluginIdeProviderRegistry::lspProfileCount() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_lspEntries.size();
}
size_t PluginIdeProviderRegistry::formatterCount() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_formatterEntries.size();
}
size_t PluginIdeProviderRegistry::fileIconCount() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_iconEntries.size();
}

// --- Hook 1: Build Provider ---

GridLockStatus GRIDLOCK_CALL PluginIdeProviderRegistry::cbRegisterBuildProvider(
    void* hostCtx, const gridlock_build_provider_desc_t* desc, uint64_t* outHandle) noexcept {
  if (outHandle) *outHandle = GRIDLOCK_IDE_INVALID_HANDLE;
  PluginBindingContext* ctx = nullptr;
  auto* reg = resolveRegistry(hostCtx, &ctx, true);
  if (!reg) return GRIDLOCK_ERR_PERMISSION_DENIED;
  if (!desc || !outHandle) return GRIDLOCK_ERR_INVALID_ARG;

  QString err;
  auto provider = ide_detail::makePluginBuildSystemProvider(*desc, &err);
  if (!provider) return GRIDLOCK_ERR_INVALID_ARG;
  const QString id = provider->id().trimmed().toLower();
  if (isReservedBuildId(id)) return GRIDLOCK_ERR_PERMISSION_DENIED;

  uint64_t handle = GRIDLOCK_IDE_INVALID_HANDLE;
  {
    std::lock_guard<std::mutex> lock(reg->m_mutex);
    if (countOwned(reg->m_buildEntries, ctx->numericPluginId) >= GRIDLOCK_IDE_MAX_PROVIDERS_PER_PLUGIN) {
      return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
    }
    for (const auto& existing : reg->m_buildEntries) {
      if (existing.key == id && existing.ownerPluginId != ctx->numericPluginId) {
        return GRIDLOCK_ERR_PERMISSION_DENIED;
      }
    }
    if (!BuildSystemRegistry::instance().registerProvider(std::move(provider))) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    handle = reg->m_nextHandle++;
    reg->m_buildEntries.push_back(OwnedEntry{handle, ctx->numericPluginId, id, desc->user_data,
                                             desc->destroy_user_data});
  }
  *outHandle = handle;
  emit reg->ideProvidersChanged(ctx->numericPluginId);
  return GRIDLOCK_OK;
}

GridLockStatus GRIDLOCK_CALL PluginIdeProviderRegistry::cbUnregisterBuildProvider(
    void* hostCtx, uint64_t handle) noexcept {
  PluginBindingContext* ctx = nullptr;
  auto* reg = resolveRegistry(hostCtx, &ctx, false);
  if (!reg || handle == GRIDLOCK_IDE_INVALID_HANDLE) return GRIDLOCK_ERR_INVALID_ARG;
  OwnedEntry removed;
  bool found = false;
  {
    std::lock_guard<std::mutex> lock(reg->m_mutex);
    for (auto it = reg->m_buildEntries.begin(); it != reg->m_buildEntries.end(); ++it) {
      if (it->handle == handle && it->ownerPluginId == ctx->numericPluginId) {
        removed = std::move(*it);
        reg->m_buildEntries.erase(it);
        found = true;
        break;
      }
    }
  }
  if (!found) return GRIDLOCK_ERR_NOT_FOUND;
  (void)BuildSystemRegistry::instance().unregisterProvider(removed.key);
  invokeDestroySafe(removed.destroyUserData, removed.userData);
  emit reg->ideProvidersChanged(ctx->numericPluginId);
  return GRIDLOCK_OK;
}

// --- Hook 2: Refactor Provider ---

GridLockStatus GRIDLOCK_CALL PluginIdeProviderRegistry::cbRegisterRefactorProvider(
    void* hostCtx, const gridlock_refactor_provider_desc_t* desc, uint64_t* outHandle) noexcept {
  if (outHandle) *outHandle = GRIDLOCK_IDE_INVALID_HANDLE;
  PluginBindingContext* ctx = nullptr;
  auto* reg = resolveRegistry(hostCtx, &ctx, true);
  if (!reg) return GRIDLOCK_ERR_PERMISSION_DENIED;
  if (!desc || !outHandle) return GRIDLOCK_ERR_INVALID_ARG;

  QString err;
  auto provider = ide_detail::makePluginRefactorProvider(*desc, &err);
  if (!provider) return GRIDLOCK_ERR_INVALID_ARG;
  const QString langId = provider->languageId().trimmed().toLower();
  if (isReservedRefactorLangId(langId)) return GRIDLOCK_ERR_PERMISSION_DENIED;

  uint64_t handle = GRIDLOCK_IDE_INVALID_HANDLE;
  {
    std::lock_guard<std::mutex> lock(reg->m_mutex);
    if (countOwned(reg->m_refactorEntries, ctx->numericPluginId) >= GRIDLOCK_IDE_MAX_PROVIDERS_PER_PLUGIN) {
      return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
    }
    if (!refactor::RefactorRegistry::sharedInstance().registerProvider(std::move(provider))) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    handle = reg->m_nextHandle++;
    reg->m_refactorEntries.push_back(OwnedEntry{handle, ctx->numericPluginId, langId, desc->user_data,
                                                desc->destroy_user_data});
  }
  *outHandle = handle;
  emit reg->ideProvidersChanged(ctx->numericPluginId);
  return GRIDLOCK_OK;
}

GridLockStatus GRIDLOCK_CALL PluginIdeProviderRegistry::cbUnregisterRefactorProvider(
    void* hostCtx, uint64_t handle) noexcept {
  PluginBindingContext* ctx = nullptr;
  auto* reg = resolveRegistry(hostCtx, &ctx, false);
  if (!reg || handle == GRIDLOCK_IDE_INVALID_HANDLE) return GRIDLOCK_ERR_INVALID_ARG;
  OwnedEntry removed;
  bool found = false;
  {
    std::lock_guard<std::mutex> lock(reg->m_mutex);
    for (auto it = reg->m_refactorEntries.begin(); it != reg->m_refactorEntries.end(); ++it) {
      if (it->handle == handle && it->ownerPluginId == ctx->numericPluginId) {
        removed = std::move(*it);
        reg->m_refactorEntries.erase(it);
        found = true;
        break;
      }
    }
  }
  if (!found) return GRIDLOCK_ERR_NOT_FOUND;
  (void)refactor::RefactorRegistry::sharedInstance().unregisterProvider(removed.key);
  invokeDestroySafe(removed.destroyUserData, removed.userData);
  emit reg->ideProvidersChanged(ctx->numericPluginId);
  return GRIDLOCK_OK;
}

// --- Hook 3: Declarative LSP Server Profile ---

GridLockStatus GRIDLOCK_CALL PluginIdeProviderRegistry::cbRegisterLspServerProfile(
    void* hostCtx, const gridlock_lsp_server_profile_desc_t* desc, uint64_t* outHandle) noexcept {
  if (outHandle) *outHandle = GRIDLOCK_IDE_INVALID_HANDLE;
  PluginBindingContext* ctx = nullptr;
  auto* reg = resolveRegistry(hostCtx, &ctx, true);
  if (!reg) return GRIDLOCK_ERR_PERMISSION_DENIED;
  if (!desc || !outHandle || desc->struct_size < sizeof(gridlock_lsp_server_profile_desc_t)) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }

  const QString serverId = safeUtf8(desc->server_id_utf8, 128u).trimmed();
  const QString langId = safeUtf8(desc->language_id_utf8, 128u).trimmed().toLower();
  const QString exe = safeUtf8(desc->executable_utf8, 1024u).trimmed();
  if (serverId.isEmpty() || langId.isEmpty() || exe.isEmpty() ||
      ide_detail::hasUnsafeControlBytes(serverId) || ide_detail::hasUnsafeControlBytes(langId) ||
      ide_detail::hasUnsafeControlBytes(exe)) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  if (isReservedLspServerId(serverId.toLower())) return GRIDLOCK_ERR_PERMISSION_DENIED;

  QStringList exts, markers, defaultArgs;
  if (!readBoundedList(desc->extensions_utf8, desc->extension_count,
                       GRIDLOCK_IDE_MAX_EXTENSIONS_PER_PROVIDER, exts) ||
      exts.isEmpty() ||
      !readBoundedList(desc->root_markers_utf8, desc->root_marker_count,
                       GRIDLOCK_IDE_MAX_MARKERS_PER_PROVIDER, markers) ||
      !readBoundedList(desc->default_args_utf8, desc->default_arg_count,
                       GRIDLOCK_IDE_MAX_ARGS_PER_COMMAND, defaultArgs)) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }

  QJsonObject initOpts;
  if (desc->init_options_json_len > 0u) {
    if (!desc->init_options_json_utf8 || desc->init_options_json_len > GRIDLOCK_IDE_MAX_INIT_OPTIONS_BYTES) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    QJsonParseError jerr;
    const QJsonDocument doc = QJsonDocument::fromJson(
        QByteArray(desc->init_options_json_utf8, static_cast<qsizetype>(desc->init_options_json_len)), &jerr);
    if (jerr.error != QJsonParseError::NoError || !doc.isObject()) return GRIDLOCK_ERR_INVALID_ARG;
    initOpts = doc.object();
  }

  PolyglotServerProfile prof;
  prof.kind = PolyglotLspKind::None;
  prof.serverName = serverId;
  prof.languageId = langId;
  prof.extensions = exts;
  prof.rootMarkers = markers;
  prof.executable = exe;
  prof.defaultArgs = defaultArgs;
  prof.initOptions = initOpts;
  prof.capabilityFlags = desc->capability_flags;
  // Force workspace trust for workspace-relative binaries (and honor caller flag otherwise).
  const bool isRelativeOrPathBin = exe.startsWith(QLatin1String("./")) ||
                                   exe.startsWith(QLatin1String("../")) ||
                                   exe.contains(QLatin1Char('/'));
  prof.requiresTrust = desc->requires_workspace_trust || isRelativeOrPathBin;

  uint64_t handle = GRIDLOCK_IDE_INVALID_HANDLE;
  {
    std::lock_guard<std::mutex> lock(reg->m_mutex);
    if (countOwned(reg->m_lspEntries, ctx->numericPluginId) >= GRIDLOCK_IDE_MAX_PROVIDERS_PER_PLUGIN) {
      return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
    }
    PolyglotLspClient::instance().registerServerProfile(serverId, prof);
    handle = reg->m_nextHandle++;
    reg->m_lspEntries.push_back(OwnedEntry{handle, ctx->numericPluginId, serverId, nullptr, nullptr});
  }
  *outHandle = handle;
  emit reg->ideProvidersChanged(ctx->numericPluginId);
  return GRIDLOCK_OK;
}

GridLockStatus GRIDLOCK_CALL PluginIdeProviderRegistry::cbUnregisterLspServerProfile(
    void* hostCtx, uint64_t handle) noexcept {
  PluginBindingContext* ctx = nullptr;
  auto* reg = resolveRegistry(hostCtx, &ctx, false);
  if (!reg || handle == GRIDLOCK_IDE_INVALID_HANDLE) return GRIDLOCK_ERR_INVALID_ARG;
  OwnedEntry removed;
  bool found = false;
  {
    std::lock_guard<std::mutex> lock(reg->m_mutex);
    for (auto it = reg->m_lspEntries.begin(); it != reg->m_lspEntries.end(); ++it) {
      if (it->handle == handle && it->ownerPluginId == ctx->numericPluginId) {
        removed = std::move(*it);
        reg->m_lspEntries.erase(it);
        found = true;
        break;
      }
    }
  }
  if (!found) return GRIDLOCK_ERR_NOT_FOUND;
  (void)PolyglotLspClient::instance().unregisterServerProfile(removed.key);
  emit reg->ideProvidersChanged(ctx->numericPluginId);
  return GRIDLOCK_OK;
}

// --- Hook 4: Code Formatter ---

GridLockStatus GRIDLOCK_CALL PluginIdeProviderRegistry::cbRegisterFormatter(
    void* hostCtx, const gridlock_formatter_desc_t* desc, uint64_t* outHandle) noexcept {
  if (outHandle) *outHandle = GRIDLOCK_IDE_INVALID_HANDLE;
  PluginBindingContext* ctx = nullptr;
  auto* reg = resolveRegistry(hostCtx, &ctx, true);
  if (!reg) return GRIDLOCK_ERR_PERMISSION_DENIED;
  if (!desc || !outHandle || desc->struct_size < sizeof(gridlock_formatter_desc_t)) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }

  const QString fmtId = safeUtf8(desc->formatter_id_utf8, 128u).trimmed();
  const QString langId = safeUtf8(desc->language_id_utf8, 128u).trimmed().toLower();
  QStringList exts;
  if (fmtId.isEmpty() || ide_detail::hasUnsafeControlBytes(fmtId) ||
      !readBoundedList(desc->extensions_utf8, desc->extension_count,
                       GRIDLOCK_IDE_MAX_EXTENSIONS_PER_PROVIDER, exts) ||
      exts.isEmpty()) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  if (isReservedFormatterId(fmtId.toLower())) return GRIDLOCK_ERR_PERMISSION_DENIED;

  PluginFormatterSpec spec;
  spec.id = fmtId;
  spec.languageId = langId;
  spec.extensions = exts;
  spec.priority = desc->priority;

  if (desc->mode == GRIDLOCK_FORMATTER_MODE_IN_PROCESS) {
    if (!desc->format_utf8) return GRIDLOCK_ERR_INVALID_ARG;
    spec.mode = PluginFormatterExecMode::InProcess;
    void* ud = desc->user_data;
    auto fn = desc->format_utf8;
    spec.inProcessFormat = [ud, fn](const QString& filePath,
                                    const QString& utf8Source,
                                    const QString& workspaceRoot) -> PluginFormatterSpec::InProcessResult {
      PluginFormatterSpec::InProcessResult out;
      const QByteArray fpUtf8 = filePath.toUtf8();
      const QByteArray srcUtf8 = utf8Source.toUtf8();
      const QByteArray wsUtf8 = workspaceRoot.toUtf8();
      volatile bool cancelFlag = false;

      struct OutSinkState {
        QByteArray formatted;
        bool received = false;
        bool overflow = false;
      } s;
      gridlock_utf8_sink_t sink{};
      sink.struct_size = static_cast<uint32_t>(sizeof(sink));
      sink.sink_ctx = &s;
      sink.set_utf8 = +[](void* sc, const char* utf8, size_t len) -> GridLockStatus {
        auto* st = static_cast<OutSinkState*>(sc);
        if (!st || (len > 0u && !utf8)) return GRIDLOCK_ERR_INVALID_ARG;
        if (len > GRIDLOCK_IDE_MAX_FORMATTER_OUTPUT_BYTES) {
          st->overflow = true;
          return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
        }
        st->formatted = len > 0u ? QByteArray(utf8, static_cast<qsizetype>(len)) : QByteArray{};
        st->received = true;
        return GRIDLOCK_OK;
      };

      GridLockStatus status = GRIDLOCK_ERR_UNSUPPORTED;
      try {
        status = fn(ud, fpUtf8.constData(), srcUtf8.constData(), static_cast<size_t>(srcUtf8.size()),
                    wsUtf8.constData(), &cancelFlag, &sink);
      } catch (...) {
        out.ok = false;
        out.errorMessage = QStringLiteral("Plugin formatter callback threw an exception.");
        return out;
      }
      if (status != GRIDLOCK_OK || s.overflow || !s.received) {
        out.ok = false;
        out.errorMessage = s.overflow ? QStringLiteral("Plugin formatter exceeded output size cap.")
                                      : QStringLiteral("Plugin formatter returned status %1.").arg(status);
        return out;
      }
      out.ok = true;
      out.formattedText = QString::fromUtf8(s.formatted);
      return out;
    };
  } else if (desc->mode == GRIDLOCK_FORMATTER_MODE_HOST_EXEC) {
    const QString prog = safeUtf8(desc->program_utf8, 1024u).trimmed();
    QStringList args;
    if (prog.isEmpty() || ide_detail::hasUnsafeControlBytes(prog) ||
        !readBoundedList(desc->args_utf8, desc->arg_count, GRIDLOCK_IDE_MAX_ARGS_PER_COMMAND, args)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    spec.mode = PluginFormatterExecMode::HostExec;
    spec.program = prog;
    spec.args = args;
    spec.useStdin = desc->use_stdin;
    spec.timeoutMs = static_cast<int>(std::clamp<uint32_t>(desc->timeout_ms == 0u ? 5000u : desc->timeout_ms,
                                                           250u, 30000u));
  } else {
    return GRIDLOCK_ERR_INVALID_ARG;
  }

  uint64_t handle = GRIDLOCK_IDE_INVALID_HANDLE;
  {
    std::lock_guard<std::mutex> lock(reg->m_mutex);
    if (countOwned(reg->m_formatterEntries, ctx->numericPluginId) >= GRIDLOCK_IDE_MAX_PROVIDERS_PER_PLUGIN) {
      return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
    }
    if (!PluginFormatterStore::instance().registerFormatter(std::move(spec))) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    handle = reg->m_nextHandle++;
    reg->m_formatterEntries.push_back(OwnedEntry{
        handle, ctx->numericPluginId, fmtId,
        desc->mode == GRIDLOCK_FORMATTER_MODE_IN_PROCESS ? desc->user_data : nullptr,
        desc->mode == GRIDLOCK_FORMATTER_MODE_IN_PROCESS ? desc->destroy_user_data : nullptr});
  }
  *outHandle = handle;
  emit reg->ideProvidersChanged(ctx->numericPluginId);
  return GRIDLOCK_OK;
}

GridLockStatus GRIDLOCK_CALL PluginIdeProviderRegistry::cbUnregisterFormatter(
    void* hostCtx, uint64_t handle) noexcept {
  PluginBindingContext* ctx = nullptr;
  auto* reg = resolveRegistry(hostCtx, &ctx, false);
  if (!reg || handle == GRIDLOCK_IDE_INVALID_HANDLE) return GRIDLOCK_ERR_INVALID_ARG;
  OwnedEntry removed;
  bool found = false;
  {
    std::lock_guard<std::mutex> lock(reg->m_mutex);
    for (auto it = reg->m_formatterEntries.begin(); it != reg->m_formatterEntries.end(); ++it) {
      if (it->handle == handle && it->ownerPluginId == ctx->numericPluginId) {
        removed = std::move(*it);
        reg->m_formatterEntries.erase(it);
        found = true;
        break;
      }
    }
  }
  if (!found) return GRIDLOCK_ERR_NOT_FOUND;
  (void)PluginFormatterStore::instance().unregisterFormatter(removed.key);
  invokeDestroySafe(removed.destroyUserData, removed.userData);
  emit reg->ideProvidersChanged(ctx->numericPluginId);
  return GRIDLOCK_OK;
}

// --- Hook 5: File-Tree Icon ---

GridLockStatus GRIDLOCK_CALL PluginIdeProviderRegistry::cbRegisterFileIcon(
    void* hostCtx, const gridlock_file_icon_desc_t* desc, uint64_t* outHandle) noexcept {
  if (outHandle) *outHandle = GRIDLOCK_IDE_INVALID_HANDLE;
  PluginBindingContext* ctx = nullptr;
  auto* reg = resolveRegistry(hostCtx, &ctx, true);
  if (!reg) return GRIDLOCK_ERR_PERMISSION_DENIED;
  if (!desc || !outHandle || desc->struct_size < sizeof(gridlock_file_icon_desc_t)) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }

  const QString iconId = safeUtf8(desc->icon_id_utf8, 128u).trimmed();
  if (iconId.isEmpty() || ide_detail::hasUnsafeControlBytes(iconId)) return GRIDLOCK_ERR_INVALID_ARG;
  if (isReservedIconId(iconId.toLower())) return GRIDLOCK_ERR_PERMISSION_DENIED;

  QStringList exactNames, exts;
  if (!readBoundedList(desc->exact_filenames_utf8, desc->exact_filename_count,
                       GRIDLOCK_IDE_MAX_MARKERS_PER_PROVIDER, exactNames) ||
      !readBoundedList(desc->extensions_utf8, desc->extension_count,
                       GRIDLOCK_IDE_MAX_EXTENSIONS_PER_PROVIDER, exts) ||
      (exactNames.isEmpty() && exts.isEmpty())) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }

  PluginFileIconSpec spec;
  spec.id = iconId;
  spec.exactFileNames = exactNames;
  spec.extensions = exts;
  spec.priority = desc->priority;
  spec.caseSensitive = desc->case_sensitive;

  if (desc->payload_kind == GRIDLOCK_FILE_ICON_BADGE) {
    const QString badge = safeUtf8(desc->badge_text_utf8, 16u).trimmed();
    if (!isValidBadgeText(badge)) return GRIDLOCK_ERR_INVALID_ARG;
    spec.isSvg = false;
    spec.badgeText = badge;
    spec.badgeBgRole = desc->badge_bg_role;
    spec.badgeFgRole = desc->badge_fg_role;
  } else if (desc->payload_kind == GRIDLOCK_FILE_ICON_SVG) {
    if (!isValidStaticSvg(desc->svg_utf8, desc->svg_byte_len)) return GRIDLOCK_ERR_INVALID_ARG;
    spec.isSvg = true;
    spec.svgBytes = QByteArray(desc->svg_utf8, static_cast<qsizetype>(desc->svg_byte_len));
  } else {
    return GRIDLOCK_ERR_INVALID_ARG;
  }

  uint64_t handle = GRIDLOCK_IDE_INVALID_HANDLE;
  {
    std::lock_guard<std::mutex> lock(reg->m_mutex);
    if (countOwned(reg->m_iconEntries, ctx->numericPluginId) >= GRIDLOCK_IDE_MAX_PROVIDERS_PER_PLUGIN) {
      return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
    }
    if (!PluginFileIconStore::instance().registerIcon(std::move(spec))) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    handle = reg->m_nextHandle++;
    reg->m_iconEntries.push_back(OwnedEntry{handle, ctx->numericPluginId, iconId, nullptr, nullptr});
  }
  *outHandle = handle;
  emit reg->ideProvidersChanged(ctx->numericPluginId);
  return GRIDLOCK_OK;
}

GridLockStatus GRIDLOCK_CALL PluginIdeProviderRegistry::cbUnregisterFileIcon(
    void* hostCtx, uint64_t handle) noexcept {
  PluginBindingContext* ctx = nullptr;
  auto* reg = resolveRegistry(hostCtx, &ctx, false);
  if (!reg || handle == GRIDLOCK_IDE_INVALID_HANDLE) return GRIDLOCK_ERR_INVALID_ARG;
  OwnedEntry removed;
  bool found = false;
  {
    std::lock_guard<std::mutex> lock(reg->m_mutex);
    for (auto it = reg->m_iconEntries.begin(); it != reg->m_iconEntries.end(); ++it) {
      if (it->handle == handle && it->ownerPluginId == ctx->numericPluginId) {
        removed = std::move(*it);
        reg->m_iconEntries.erase(it);
        found = true;
        break;
      }
    }
  }
  if (!found) return GRIDLOCK_ERR_NOT_FOUND;
  (void)PluginFileIconStore::instance().unregisterIcon(removed.key);
  emit reg->ideProvidersChanged(ctx->numericPluginId);
  return GRIDLOCK_OK;
}

}  // namespace gridlock::core::plugins
