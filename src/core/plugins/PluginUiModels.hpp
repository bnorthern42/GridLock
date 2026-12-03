/**
 * @file PluginUiModels.hpp
 * @brief Host-side binding context and UI surface registration models for GridLock plugins.
 */

#pragma once

#include "gridlock/plugin_api.h"

#include <atomic>
#include <cstdint>

#include <QMetaType>
#include <QRegularExpression>
#include <QString>
#include <QStringList>

namespace gridlock::core::plugins {

class PluginHostBridge;

/**
 * @struct PluginBindingContext
 * @brief Heap-owned per-plugin identity and teardown state passed via `gridlock_host_api_t::host_ctx`.
 */
struct PluginBindingContext {
  PluginHostBridge* bridge = nullptr;
  uint32_t numericPluginId = 0u;
  QString pluginId;
  bool workspaceTrusted = true;
  const gridlock_host_api_t* boundApi = nullptr;
  std::atomic<bool> shuttingDown{false};
};

struct RegisteredVariableAction {
  QString pluginId;
  QString actionId;
  QString menuLabel;
  QString typeRegexPattern;
  QRegularExpression compiledRegex;
  GridLockVariableActionCallback callback = nullptr;
  void* pluginCtx = nullptr;
  const gridlock_host_api_t* hostApi = nullptr;
};

struct RegisteredCommandAction {
  QString pluginId;
  QString commandId;
  QString menuLabel;
  QString shortcutHint;
  GridLockCommandActionCallback callback = nullptr;
  void* pluginCtx = nullptr;
  const gridlock_host_api_t* hostApi = nullptr;
};

struct RegisteredMenuAction {
  QString pluginId;
  QString actionId;
  QString menuPath;
  QStringList pathSegments;
  QString shortcutHint;
  GridLockCommandActionCallback callback = nullptr;
  void* pluginCtx = nullptr;
  const gridlock_host_api_t* hostApi = nullptr;
};

struct PluginStatusItem {
  QString pluginId;
  QString itemId;
  QString text;
  QString tooltip;
  QString colorToken;
  GridLockStatusItemCallback callback = nullptr;
  void* pluginCtx = nullptr;
  const gridlock_host_api_t* hostApi = nullptr;
};

struct RegisteredContextAction {
  QString pluginId;
  GridLockContextSurface surface = GRIDLOCK_SURFACE_VARIABLES;
  QString actionId;
  QString menuLabel;
  QString filterRegexPattern;
  QRegularExpression compiledRegex;
  bool hasFilterRegex = false;
  GridLockContextActionFn callback = nullptr;
  void* pluginCtx = nullptr;
  const gridlock_host_api_t* hostApi = nullptr;
};

struct PluginEditorAnnotation {
  QString pluginId;
  QString annotationId;
  QString filePath;
  int32_t line = 0;
  QString badgeText;
  QString detailText;
  QString colorToken;
};

struct PluginReportPanel {
  QString pluginId;
  QString panelId;
  QString title;
  GridLockReportFormat format = GRIDLOCK_REPORT_MARKDOWN;
  QString content;
};

}  // namespace gridlock::core::plugins

Q_DECLARE_METATYPE(gridlock::core::plugins::PluginStatusItem)
Q_DECLARE_METATYPE(gridlock::core::plugins::PluginEditorAnnotation)
Q_DECLARE_METATYPE(gridlock::core::plugins::PluginReportPanel)
