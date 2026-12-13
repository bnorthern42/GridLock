/// @file PluginUiModels.hpp
/// @brief Host-side binding context and UI surface registration models for GridLock plugins.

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

/// @brief Heap-owned per-plugin identity and teardown state passed through `gridlock_host_api_t::host_ctx`.
/// @par Teardown Synchronization
/// `shuttingDown` uses release/acquire semantics so worker threads marshaling into host subsystems
/// bail out immediately once `PluginManager` begins unloading the owning plugin.
struct PluginBindingContext {
  /// @brief Owning host bridge servicing C99 callbacks.
  PluginHostBridge* bridge = nullptr;
  /// @brief Monotonic numeric plugin ID assigned by `PluginManager` at load time.
  uint32_t numericPluginId = 0u;
  /// @brief Canonical string identifier from `GridLockPluginDescriptor::plugin_id_utf8`.
  QString pluginId;
  /// @brief True when the active workspace is trusted for this plugin context.
  bool workspaceTrusted = true;
  /// @brief Per-plugin `gridlock_host_api_t` vtable handed to the plugin's entry point.
  const gridlock_host_api_t* boundApi = nullptr;
  /// @brief Atomic teardown flag set prior to invoking plugin `shutdown()`.
  std::atomic<bool> shuttingDown{false};
};

/// @brief Registered variable-inspector context-menu action bound to a type regex.
struct RegisteredVariableAction {
  /// @brief Owning plugin string identifier.
  QString pluginId;
  /// @brief Stable action identifier unique within the plugin.
  QString actionId;
  /// @brief Display label shown in the Variables context menu.
  QString menuLabel;
  /// @brief Raw regular expression matched against variable C/C++ type names.
  QString typeRegexPattern;
  /// @brief Precompiled `QRegularExpression` for `typeRegexPattern`.
  QRegularExpression compiledRegex;
  /// @brief C99 callback invoked when the user triggers this action.
  GridLockVariableActionCallback callback = nullptr;
  /// @brief Opaque plugin-owned context pointer forwarded to `callback`.
  void* pluginCtx = nullptr;
  /// @brief Owning plugin's host API vtable passed to `callback`.
  const gridlock_host_api_t* hostApi = nullptr;
};

/// @brief Registered command-palette action provided by a plugin.
struct RegisteredCommandAction {
  /// @brief Owning plugin string identifier.
  QString pluginId;
  /// @brief Unique command identifier.
  QString commandId;
  /// @brief Human-readable title displayed in the Command Palette.
  QString menuLabel;
  /// @brief Optional keyboard shortcut hint string.
  QString shortcutHint;
  /// @brief C99 callback invoked when the command executes.
  GridLockCommandActionCallback callback = nullptr;
  /// @brief Opaque plugin-owned context pointer forwarded to `callback`.
  void* pluginCtx = nullptr;
  /// @brief Owning plugin's host API vtable passed to `callback`.
  const gridlock_host_api_t* hostApi = nullptr;
};

/// @brief Registered main-window menu bar action provided by a plugin.
struct RegisteredMenuAction {
  /// @brief Owning plugin string identifier.
  QString pluginId;
  /// @brief Unique menu action identifier.
  QString actionId;
  /// @brief Slash-delimited menu path (for example `"Tools/MPI/Inspect"`).
  QString menuPath;
  /// @brief Pre-split menu path segments for submenu creation.
  QStringList pathSegments;
  /// @brief Optional keyboard shortcut hint string.
  QString shortcutHint;
  /// @brief C99 callback invoked when the menu action is triggered.
  GridLockCommandActionCallback callback = nullptr;
  /// @brief Opaque plugin-owned context pointer forwarded to `callback`.
  void* pluginCtx = nullptr;
  /// @brief Owning plugin's host API vtable passed to `callback`.
  const gridlock_host_api_t* hostApi = nullptr;
};

/// @brief Live status-bar pill registered by a plugin.
struct PluginStatusItem {
  /// @brief Owning plugin string identifier.
  QString pluginId;
  /// @brief Unique item identifier within the plugin.
  QString itemId;
  /// @brief Short status-bar display text.
  QString text;
  /// @brief Hover tooltip text.
  QString tooltip;
  /// @brief Semantic `ThemePalette` color token (for example `"accent"`, `"warning"`).
  QString colorToken;
  /// @brief Optional click callback invoked when the user clicks the status pill.
  GridLockStatusItemCallback callback = nullptr;
  /// @brief Opaque plugin-owned context pointer forwarded to `callback`.
  void* pluginCtx = nullptr;
  /// @brief Owning plugin's host API vtable passed to `callback`.
  const gridlock_host_api_t* hostApi = nullptr;
};

/// @brief Registered context-menu action targeting a specific IDE surface.
struct RegisteredContextAction {
  /// @brief Owning plugin string identifier.
  QString pluginId;
  /// @brief Target surface (Variables, Editor, Disassembly, Memory, Server Rack, etc.).
  GridLockContextSurface surface = GRIDLOCK_SURFACE_VARIABLES;
  /// @brief Unique action identifier.
  QString actionId;
  /// @brief Context-menu label shown to the user.
  QString menuLabel;
  /// @brief Optional regex pattern restricting visibility by type, symbol, or file.
  QString filterRegexPattern;
  /// @brief Precompiled `QRegularExpression` for `filterRegexPattern`.
  QRegularExpression compiledRegex;
  /// @brief True when `filterRegexPattern` is non-empty and valid.
  bool hasFilterRegex = false;
  /// @brief C99 callback invoked when the context-menu action is selected.
  GridLockContextActionFn callback = nullptr;
  /// @brief Opaque plugin-owned context pointer forwarded to `callback`.
  void* pluginCtx = nullptr;
  /// @brief Owning plugin's host API vtable passed to `callback`.
  const gridlock_host_api_t* hostApi = nullptr;
};

/// @brief Inline badge and detail annotation attached to a source file line by a plugin.
struct PluginEditorAnnotation {
  /// @brief Owning plugin string identifier.
  QString pluginId;
  /// @brief Unique annotation identifier (supports prefix clearing).
  QString annotationId;
  /// @brief Canonical or workspace-relative file path.
  QString filePath;
  /// @brief 1-based target line number.
  int32_t line = 0;
  /// @brief Short inline or gutter badge text.
  QString badgeText;
  /// @brief Detailed hover or inspector description.
  QString detailText;
  /// @brief Semantic `ThemePalette` color token.
  QString colorToken;
};

/// @brief Dockable report panel published by a plugin into `PluginReportDockWidget`.
struct PluginReportPanel {
  /// @brief Owning plugin string identifier.
  QString pluginId;
  /// @brief Stable panel identifier for incremental updates and closure.
  QString panelId;
  /// @brief Tab title displayed in the report dock.
  QString title;
  /// @brief Payload format (`Markdown`, `PlainText`, `Html`, or `Json`).
  GridLockReportFormat format = GRIDLOCK_REPORT_MARKDOWN;
  /// @brief Rendered or raw body payload.
  QString content;
};

}  // namespace gridlock::core::plugins

Q_DECLARE_METATYPE(gridlock::core::plugins::PluginStatusItem)
Q_DECLARE_METATYPE(gridlock::core::plugins::PluginEditorAnnotation)
Q_DECLARE_METATYPE(gridlock::core::plugins::PluginReportPanel)
