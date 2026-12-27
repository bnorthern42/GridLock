/// @file LanguageProviderRegistry.hpp
/// @brief Implements `gridlock_lang_api_t` (ABI v2.2 semantic highlight, injection, fold, and outline providers).

#pragma once

#include "../IPluginSubsystem.hpp"
#include "../PluginLanguagePackStores.hpp"
#include "../PluginUiModels.hpp"
#include "core/editor/FoldTree.hpp"
#include "gridlock/plugin_api.h"

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <QObject>
#include <QString>
#include <QStringList>

namespace gridlock::core::plugins {

/// @brief Validated host-owned semantic highlight span `[startByte, endByte)`.
struct PluginHighlightSpan {
  uint32_t startByte = 0u;
  uint32_t endByte = 0u;
  uint16_t tokenKind = GRIDLOCK_SEM_PLAIN;
  uint16_t flags = GRIDLOCK_SPAN_FLAG_NONE;

  bool operator==(const PluginHighlightSpan&) const noexcept = default;
};

/// @brief Validated host-owned embedded language-injection range `[startByte, endByte)`.
struct PluginInjectionSpan {
  uint32_t startByte = 0u;
  uint32_t endByte = 0u;
  std::string langId;

  bool operator==(const PluginInjectionSpan&) const noexcept = default;
};

/// @brief Validated host-owned hierarchical outline entry (0-based inclusive lines).
struct PluginOutlineEntry {
  int32_t parentIndex = -1;
  uint16_t level = 0u;
  uint16_t kind = GRIDLOCK_OUTLINE_OTHER;
  uint32_t startLine = 0u;
  uint32_t endLine = 0u;
  uint32_t selectionLine = 0u;
  QString label;
  QString detail;

  bool operator==(const PluginOutlineEntry&) const noexcept = default;
};

/// @brief Host-owned validated output of one highlight/injection/fold provider evaluation.
struct PluginDocumentDataResult {
  bool matched = false;
  bool ok = false;
  bool spansTruncated = false;
  bool injectionsTruncated = false;
  bool foldsTruncated = false;
  uint32_t ownerPluginId = 0u;
  uint64_t providerHandle = GRIDLOCK_LANG_INVALID_PROVIDER_ID;
  uint64_t revision = 0u;
  QString providerId;
  std::vector<PluginHighlightSpan> spans;
  std::vector<PluginInjectionSpan> injections;
  std::vector<core::editor::FoldSpan> folds;
};

/// @brief Host-owned validated output of one outline provider evaluation.
struct PluginOutlineResult {
  bool matched = false;
  bool ok = false;
  bool truncated = false;
  uint32_t ownerPluginId = 0u;
  uint64_t providerHandle = GRIDLOCK_LANG_INVALID_PROVIDER_ID;
  uint64_t revision = 0u;
  QString providerId;
  std::vector<PluginOutlineEntry> entries;
};

/// @brief Registry managing ABI v2.2 language highlight, injection, fold, and outline providers.
///
/// @par Trust, Bounds & Unload Safety
/// Rejects registrations from untrusted workspaces (`!bindingCtx->workspaceTrusted`) with
/// `GRIDLOCK_ERR_PERMISSION_DENIED`. Enforces strict UTF-8 boundary alignment, bounds clamping,
/// cycle/index validation on outline hierarchies, and per-document caps. On `onPluginUnloading`,
/// revokes every provider owned by `numericPluginId`, invokes optional `destroy_user_data`, and
/// synchronously emits `providersChanged` so open editors clear cached spans/folds/outlines
/// prior to `dlclose()`.
class LanguageProviderRegistry : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  explicit LanguageProviderRegistry(QObject* parent = nullptr);
  ~LanguageProviderRegistry() override;

  /// @brief Returns the immutable C99 `gridlock_lang_api_t` vtable wired into `gridlock_host_api_t::lang`.
  [[nodiscard]] const gridlock_lang_api_t* vtable() const noexcept { return &m_vtable; }

  /// @brief Removes all providers owned by `numericPluginId` and notifies open editors before `dlclose()`.
  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;

  /// @brief Purges all registered providers across every plugin.
  void clearAll() override;

  /// @brief Returns true if any registered highlight provider matches `filePath` or `languageId`.
  [[nodiscard]] bool hasHighlightProviderFor(const QString& filePath,
                                             const QString& languageId = QString()) const;

  /// @brief Returns true if any registered outline provider matches `filePath` or `languageId`.
  [[nodiscard]] bool hasOutlineProviderFor(const QString& filePath,
                                           const QString& languageId = QString()) const;

  /// @brief Returns the highest-priority matching highlight provider ID, or empty string.
  [[nodiscard]] QString activeHighlightProviderId(const QString& filePath,
                                                  const QString& languageId = QString()) const;

  /// @brief Returns the highest-priority matching outline provider ID, or empty string.
  [[nodiscard]] QString activeOutlineProviderId(const QString& filePath,
                                                const QString& languageId = QString()) const;

  /// @brief Evaluates the highest-priority matching highlight/injection/fold provider on `utf8Text`.
  [[nodiscard]] PluginDocumentDataResult evaluateDocument(const QString& filePath,
                                                          const QString& languageId,
                                                          std::string_view utf8Text,
                                                          uint64_t revision,
                                                          size_t maxBytes = 0u) const;

  /// @brief Evaluates the highest-priority matching outline provider on `utf8Text`.
  [[nodiscard]] PluginOutlineResult evaluateOutline(const QString& filePath,
                                                    const QString& languageId,
                                                    std::string_view utf8Text,
                                                    uint64_t revision,
                                                    size_t maxBytes = 0u) const;

  /// @brief Returns total registered highlight providers (for diagnostics/tests).
  [[nodiscard]] size_t highlightProviderCount() const;

  /// @brief Returns total registered outline providers (for diagnostics/tests).
  [[nodiscard]] size_t outlineProviderCount() const;

  /// @brief Maps a `gridlock_outline_kind_e` code to a user-facing short label (`"Heading"`, `"Section"`, ...).
  [[nodiscard]] static QString outlineKindLabel(uint16_t kind);

  /// @brief Looks up ABI v2.2 plugin-registered language metadata matching `filePath`.
  [[nodiscard]] static std::optional<PluginLanguageMetadataSpec> metadataForFile(const QString& filePath) {
    return PluginLanguageMetadataStore::instance().findForFile(filePath);
  }

  /// @brief Looks up ABI v2.2 plugin-registered language metadata by canonical `languageId`.
  [[nodiscard]] static std::optional<PluginLanguageMetadataSpec> metadataForLanguageId(
      const QString& languageId) {
    return PluginLanguageMetadataStore::instance().findByLanguageId(languageId);
  }

  /// @brief Returns the plugin-registered language display name for `filePath`, or empty string.
  [[nodiscard]] static QString displayNameForFile(const QString& filePath) {
    if (const auto meta = metadataForFile(filePath); meta.has_value()) return meta->displayName;
    return {};
  }

  /// @brief Returns the plugin-registered single-line comment prefix for `filePath`, or empty string.
  [[nodiscard]] static QString lineCommentPrefixForFile(const QString& filePath) {
    if (const auto meta = metadataForFile(filePath); meta.has_value()) return meta->lineCommentPrefix;
    return {};
  }

 signals:
  /// @brief Emitted synchronously whenever providers are registered, unregistered, or unloaded.
  void providersChanged(uint32_t affectedPluginId);

  /// @brief Emitted when a plugin calls `lang->notify_document_changed(filePath)` (`empty` = all buffers).
  void documentRefreshRequested(const QString& filePath);

 private:
  struct HighlightProviderEntry {
    uint64_t handle = GRIDLOCK_LANG_INVALID_PROVIDER_ID;
    uint32_t ownerPluginId = 0u;
    int32_t priority = 0;
    QString providerId;
    QStringList extensions;
    QStringList languageIds;
    void* userData = nullptr;
    gridlock_provide_document_data_fn_t callback = nullptr;
    gridlock_lang_user_data_destroy_fn_t destroyUserData = nullptr;
  };

  struct OutlineProviderEntry {
    uint64_t handle = GRIDLOCK_LANG_INVALID_PROVIDER_ID;
    uint32_t ownerPluginId = 0u;
    int32_t priority = 0;
    QString providerId;
    QStringList extensions;
    QStringList languageIds;
    void* userData = nullptr;
    gridlock_provide_outline_fn_t callback = nullptr;
    gridlock_lang_user_data_destroy_fn_t destroyUserData = nullptr;
  };

  static GridLockStatus GRIDLOCK_CALL cbRegisterHighlightProvider(
      void* hostCtx,
      const gridlock_lang_highlight_provider_desc_t* desc,
      uint64_t* outHandle) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbUnregisterHighlightProvider(
      void* hostCtx,
      uint64_t providerHandle) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbRegisterOutlineProvider(
      void* hostCtx,
      const gridlock_lang_outline_provider_desc_t* desc,
      uint64_t* outHandle) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbUnregisterOutlineProvider(
      void* hostCtx,
      uint64_t providerHandle) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbNotifyDocumentChanged(
      void* hostCtx,
      const char* filePathUtf8) noexcept;

  static QString extractNormalizedExtension(const QString& filePath);
  static bool matchesProvider(const QStringList& extensions,
                              const QStringList& languageIds,
                              const QString& normExt,
                              const QString& normLangId);

  gridlock_lang_api_t m_vtable = {};
  mutable std::mutex m_mutex;
  uint64_t m_nextHandle = 1u;
  std::vector<HighlightProviderEntry> m_highlightProviders;
  std::vector<OutlineProviderEntry> m_outlineProviders;
};

}  // namespace gridlock::core::plugins
