#pragma once

/**
 * @file PluginIdeProviderRegistry.hpp
 * @brief Implements `gridlock_ide_api_t` (ABI v2.2 build-system, refactor, LSP profile,
 *        formatter, file-tree icon, language metadata, and diagnostic parser hooks) with
 *        strict trust, bounds, built-in ID protection, and deterministic pre-`dlclose()` teardown.
 */

#include "../IPluginSubsystem.hpp"
#include "../PluginUiModels.hpp"
#include "../../project/providers/IBuildSystemProvider.hpp"
#include "../../refactor/ILanguageRefactorProvider.hpp"
#include "gridlock/plugin_api.h"

#include <QObject>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace gridlock::core::plugins {

namespace ide_detail {

[[nodiscard]] std::shared_ptr<IBuildSystemProvider> makePluginBuildSystemProvider(
    const gridlock_build_provider_desc_t& desc,
    QString* errorOut);

[[nodiscard]] std::unique_ptr<refactor::ILanguageRefactorProvider> makePluginRefactorProvider(
    const gridlock_refactor_provider_desc_t& desc,
    QString* errorOut);

[[nodiscard]] bool validateContainedWorkspacePath(const QString& rawPath,
                                                  const QString& workspaceRoot,
                                                  QString* resolvedOut = nullptr,
                                                  QString* errorOut = nullptr);

[[nodiscard]] bool hasUnsafeControlBytes(const QString& s) noexcept;

}  // namespace ide_detail

/// @brief Host subsystem backing `gridlock_host_api_t::ide` (ABI v2.2).
///
/// Tracks ownership of every build provider, refactor provider, LSP server profile,
/// code formatter, and file-tree icon registered by native plugins and purges them
/// deterministically on `onPluginUnloading()` strictly prior to `dlclose()`.
class PluginIdeProviderRegistry : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  explicit PluginIdeProviderRegistry(QObject* parent = nullptr);
  ~PluginIdeProviderRegistry() override;

  [[nodiscard]] const gridlock_ide_api_t* vtable() const noexcept { return &m_vtable; }

  /// @brief Deterministically purges all 5 IDE registries owned by `numericPluginId` before `dlclose()`.
  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;

  /// @brief Purges all plugin-registered IDE providers across all 5 registries.
  void clearAll() override;

  [[nodiscard]] size_t buildProviderCount() const;
  [[nodiscard]] size_t refactorProviderCount() const;
  [[nodiscard]] size_t lspProfileCount() const;
  [[nodiscard]] size_t formatterCount() const;
  [[nodiscard]] size_t fileIconCount() const;
  [[nodiscard]] size_t languageMetadataCount() const;
  [[nodiscard]] size_t diagnosticParserCount() const;

 signals:
  void ideProvidersChanged(uint32_t affectedPluginId);

 private:
  struct OwnedEntry {
    uint64_t handle = GRIDLOCK_IDE_INVALID_HANDLE;
    uint32_t ownerPluginId = 0u;
    QString key;  ///< Canonical ID registered in the underlying host registry.
    void* userData = nullptr;
    gridlock_ide_user_data_destroy_fn_t destroyUserData = nullptr;
  };

  static GridLockStatus GRIDLOCK_CALL cbRegisterBuildProvider(
      void* hostCtx, const gridlock_build_provider_desc_t* desc, uint64_t* outHandle) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbUnregisterBuildProvider(
      void* hostCtx, uint64_t handle) noexcept;

  static GridLockStatus GRIDLOCK_CALL cbRegisterRefactorProvider(
      void* hostCtx, const gridlock_refactor_provider_desc_t* desc, uint64_t* outHandle) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbUnregisterRefactorProvider(
      void* hostCtx, uint64_t handle) noexcept;

  static GridLockStatus GRIDLOCK_CALL cbRegisterLspServerProfile(
      void* hostCtx, const gridlock_lsp_server_profile_desc_t* desc, uint64_t* outHandle) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbUnregisterLspServerProfile(
      void* hostCtx, uint64_t handle) noexcept;

  static GridLockStatus GRIDLOCK_CALL cbRegisterFormatter(
      void* hostCtx, const gridlock_formatter_desc_t* desc, uint64_t* outHandle) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbUnregisterFormatter(
      void* hostCtx, uint64_t handle) noexcept;

  static GridLockStatus GRIDLOCK_CALL cbRegisterFileIcon(
      void* hostCtx, const gridlock_file_icon_desc_t* desc, uint64_t* outHandle) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbUnregisterFileIcon(
      void* hostCtx, uint64_t handle) noexcept;

  static GridLockStatus GRIDLOCK_CALL cbRegisterLanguageMetadata(
      void* hostCtx, const gridlock_lang_metadata_desc_t* desc, uint64_t* outHandle) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbUnregisterLanguageMetadata(
      void* hostCtx, uint64_t handle) noexcept;

  static GridLockStatus GRIDLOCK_CALL cbRegisterDiagnosticParser(
      void* hostCtx, const gridlock_diag_parser_desc_t* desc, uint64_t* outHandle) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbUnregisterDiagnosticParser(
      void* hostCtx, uint64_t handle) noexcept;

  static PluginIdeProviderRegistry* resolveRegistry(void* hostCtx,
                                                    PluginBindingContext** outCtx,
                                                    bool requireTrusted) noexcept;

  gridlock_ide_api_t m_vtable = {};
  mutable std::mutex m_mutex;
  uint64_t m_nextHandle = 1u;
  std::vector<OwnedEntry> m_buildEntries;
  std::vector<OwnedEntry> m_refactorEntries;
  std::vector<OwnedEntry> m_lspEntries;
  std::vector<OwnedEntry> m_formatterEntries;
  std::vector<OwnedEntry> m_iconEntries;
  std::vector<OwnedEntry> m_langMetadataEntries;
  std::vector<OwnedEntry> m_diagParserEntries;
};

}  // namespace gridlock::core::plugins
