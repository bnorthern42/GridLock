// Host-side binding context and UI surface registration models for GridLock
// plugins.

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

// Heap-owned per-plugin identity and teardown state passed through
// `gridlock_host_api_t::host_ctx`.
//
// `shuttingDown` uses release/acquire semantics so worker threads marshaling
// into host subsystems bail out immediately once `PluginManager` begins
// unloading the owning plugin.
struct PluginBindingContext {
  // Owning host bridge servicing C99 callbacks.
  PluginHostBridge* bridge = nullptr;
  // Monotonic numeric plugin ID assigned by `PluginManager` at load time.
  uint32_t numericPluginId = 0u;
  // Canonical string identifier from `GridLockPluginDescriptor::plugin_id_utf8`.
  QString pluginId;
  // True when the active workspace is trusted for this plugin context.
  bool workspaceTrusted = true;
  // Per-plugin `gridlock_host_api_t` vtable handed to the plugin's entry point.
  const gridlock_host_api_t* boundApi = nullptr;
  // Atomic teardown flag set prior to invoking plugin `shutdown()`.
  std::atomic<bool> shuttingDown{false};
};

// Registered variable-inspector context-menu action bound to a type regex.
struct RegisteredVariableAction {
  // Owning plugin string identifier.
  QString pluginId;
  // Stable action identifier unique within the plugin.
  QString actionId;
  // Display label shown in the Variables context menu.
  QString menuLabel;
  // Raw regular expression matched against variable C/C++ type names.
  QString typeRegexPattern;
  // Precompiled `QRegularExpression` for `typeRegexPattern`.
  QRegularExpression compiledRegex;
  // C99 callback invoked when the user triggers this action.
  GridLockVariableActionCallback callback = nullptr;
  // Opaque plugin-owned context pointer forwarded to `callback`.
  void* pluginCtx = nullptr;
  // Owning plugin's host API vtable passed to `callback`.
  const gridlock_host_api_t* hostApi = nullptr;
};

// Registered command-palette action provided by a plugin.
struct RegisteredCommandAction {
  // Owning plugin string identifier.
  QString pluginId;
  // Unique command identifier.
  QString commandId;
  // Human-readable title displayed in the Command Palette.
  QString menuLabel;
  // Optional keyboard shortcut hint string.
  QString shortcutHint;
  // C99 callback invoked when the command executes.
  GridLockCommandActionCallback callback = nullptr;
  // Opaque plugin-owned context pointer forwarded to `callback`.
  void* pluginCtx = nullptr;
  // Owning plugin's host API vtable passed to `callback`.
  const gridlock_host_api_t* hostApi = nullptr;
};

// Registered main-window menu bar action provided by a plugin.
struct RegisteredMenuAction {
  // Owning plugin string identifier.
  QString pluginId;
  // Unique menu action identifier.
  QString actionId;
  // Slash-delimited menu path (for example `"Tools/MPI/Inspect"`).
  QString menuPath;
  // Pre-split menu path segments for submenu creation.
  QStringList pathSegments;
  // Optional keyboard shortcut hint string.
  QString shortcutHint;
  // C99 callback invoked when the menu action is triggered.
  GridLockCommandActionCallback callback = nullptr;
  // Opaque plugin-owned context pointer forwarded to `callback`.
  void* pluginCtx = nullptr;
  // Owning plugin's host API vtable passed to `callback`.
  const gridlock_host_api_t* hostApi = nullptr;
};

// Live status-bar pill registered by a plugin.
struct PluginStatusItem {
  // Owning plugin string identifier.
  QString pluginId;
  // Unique item identifier within the plugin.
  QString itemId;
  // Short status-bar display text.
  QString text;
  // Hover tooltip text.
  QString tooltip;
  // Semantic `ThemePalette` color token (for example `"accent"`, `"warning"`).
  QString colorToken;
  // Optional click callback invoked when the user clicks the status pill.
  GridLockStatusItemCallback callback = nullptr;
  // Opaque plugin-owned context pointer forwarded to `callback`.
  void* pluginCtx = nullptr;
  // Owning plugin's host API vtable passed to `callback`.
  const gridlock_host_api_t* hostApi = nullptr;
};

// Registered context-menu action targeting a specific IDE surface.
struct RegisteredContextAction {
  // Owning plugin string identifier.
  QString pluginId;
  // Target surface (Variables, Editor, Disassembly, Memory, Server Rack, etc.).
  GridLockContextSurface surface = GRIDLOCK_SURFACE_VARIABLES;
  // Unique action identifier.
  QString actionId;
  // Context-menu label shown to the user.
  QString menuLabel;
  // Optional regex pattern restricting visibility by type, symbol, or file.
  QString filterRegexPattern;
  // Precompiled `QRegularExpression` for `filterRegexPattern`.
  QRegularExpression compiledRegex;
  // True when `filterRegexPattern` is non-empty and valid.
  bool hasFilterRegex = false;
  // C99 callback invoked when the context-menu action is selected.
  GridLockContextActionFn callback = nullptr;
  // Opaque plugin-owned context pointer forwarded to `callback`.
  void* pluginCtx = nullptr;
  // Owning plugin's host API vtable passed to `callback`.
  const gridlock_host_api_t* hostApi = nullptr;
};

// Inline badge and detail annotation attached to a source file line by a
// plugin.
struct PluginEditorAnnotation {
  // Owning plugin string identifier.
  QString pluginId;
  // Unique annotation identifier (supports prefix clearing).
  QString annotationId;
  // Canonical or workspace-relative file path.
  QString filePath;
  // 1-based target line number.
  int32_t line = 0;
  // Short inline or gutter badge text.
  QString badgeText;
  // Detailed hover or inspector description.
  QString detailText;
  // Semantic `ThemePalette` color token.
  QString colorToken;
};

// Dockable report panel published by a plugin into `PluginReportDockWidget`.
struct PluginReportPanel {
  // Owning plugin string identifier.
  QString pluginId;
  // Stable panel identifier for incremental updates and closure.
  QString panelId;
  // Tab title displayed in the report dock.
  QString title;
  // Payload format (`Markdown`, `PlainText`, `Html`, or `Json`).
  GridLockReportFormat format = GRIDLOCK_REPORT_MARKDOWN;
  // Rendered or raw body payload.
  QString content;
};

}  // namespace gridlock::core::plugins

Q_DECLARE_METATYPE(gridlock::core::plugins::PluginStatusItem)
Q_DECLARE_METATYPE(gridlock::core::plugins::PluginEditorAnnotation)
Q_DECLARE_METATYPE(gridlock::core::plugins::PluginReportPanel)
