/// @file InitLuaSettings.cpp
/// @brief Validated `gridlock.set(key, value)` dispatch into `ConfigManager`.

#include "InitLuaLoader.hpp"

#include "../managers/ConfigManager.hpp"

#include <QColor>
#include <QStringList>

#include <algorithm>

namespace gridlock::core::config {

namespace {

bool requireBool(const QString& key, const InitLuaSettingValue& v, bool* out, QString* warn) {
  if (v.kind != InitLuaSettingValue::Kind::Bool) {
    if (warn) *warn = QStringLiteral("Setting '%1' expects a boolean value.").arg(key);
    return false;
  }
  *out = v.boolValue;
  return true;
}

bool requireInt(const QString& key, const InitLuaSettingValue& v, int* out, QString* warn) {
  if (v.kind != InitLuaSettingValue::Kind::Int) {
    if (warn) *warn = QStringLiteral("Setting '%1' expects an integer value.").arg(key);
    return false;
  }
  *out = v.intValue;
  return true;
}

bool requireString(const QString& key, const InitLuaSettingValue& v, QString* out, QString* warn) {
  if (v.kind != InitLuaSettingValue::Kind::String) {
    if (warn) *warn = QStringLiteral("Setting '%1' expects a string value.").arg(key);
    return false;
  }
  *out = v.stringValue;
  return true;
}

bool requireEnumString(const QString& key,
                       const InitLuaSettingValue& v,
                       const QStringList& allowed,
                       QString* out,
                       QString* warn) {
  QString s;
  if (!requireString(key, v, &s, warn)) return false;
  const QString lowered = s.trimmed().toLower();
  if (!allowed.contains(lowered)) {
    if (warn) {
      *warn = QStringLiteral("Setting '%1' received invalid value '%2' (expected one of: %3).")
                  .arg(key, s, allowed.join(QStringLiteral(", ")));
    }
    return false;
  }
  *out = lowered;
  return true;
}

}  // namespace

bool applyInitLuaSetting(const QString& rawKey,
                         const InitLuaSettingValue& value,
                         QString* warningOut) {
  const QString key = rawKey.trimmed().toLower();
  if (key.isEmpty()) {
    if (warningOut) *warningOut = QStringLiteral("gridlock.set() requires a non-empty setting key.");
    return false;
  }

  auto& cfg = ConfigManager::instance();
  bool b = false;
  int n = 0;
  QString s;

  // Theme & appearance
  if (key == QLatin1String("theme") || key == QLatin1String("appearance.theme")) {
    if (!requireString(key, value, &s, warningOut)) return false;
    if (s.trimmed().isEmpty()) {
      if (warningOut) *warningOut = QStringLiteral("Setting '%1' must not be empty.").arg(key);
      return false;
    }
    cfg.setThemeName(s.trimmed());
    return true;
  }
  if (key == QLatin1String("appearance.reduced_motion")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setReducedMotion(b);
    return true;
  }
  if (key == QLatin1String("appearance.search_popup_size") || key == QLatin1String("ui.search_popup_size")) {
    if (!requireEnumString(key, value,
                           {QStringLiteral("small"), QStringLiteral("medium"),
                            QStringLiteral("large"), QStringLiteral("xlarge")},
                           &s, warningOut)) {
      return false;
    }
    cfg.setSearchPopupSize(s);
    return true;
  }
  if (key == QLatin1String("appearance.show_menubar_window_controls") ||
      key == QLatin1String("ui.show_menubar_window_controls")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setShowMenuBarWindowControls(b);
    return true;
  }
  if (key == QLatin1String("appearance.memory_map_color_scheme")) {
    if (!requireString(key, value, &s, warningOut)) return false;
    cfg.setMemoryMapColorScheme(s.trimmed());
    return true;
  }

  // Editor settings
  if (key == QLatin1String("editor.vim_mode")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setVimModeEnabled(b);
    return true;
  }
  if (key == QLatin1String("editor.emacs_mode")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setEmacsModeEnabled(b);
    return true;
  }
  if (key == QLatin1String("editor.relative_line_numbers")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setRelativeLineNumbersEnabled(b);
    return true;
  }
  if (key == QLatin1String("editor.inlay_hints")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setInlayHintsEnabled(b);
    return true;
  }
  if (key == QLatin1String("editor.semantic_highlighting")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setSemanticHighlightingEnabled(b);
    return true;
  }
  if (key == QLatin1String("editor.format_on_save")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setFormatOnSaveEnabled(b);
    return true;
  }
  if (key == QLatin1String("editor.show_git_blame_gutter")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setShowGitBlameGutter(b);
    return true;
  }
  if (key == QLatin1String("editor.rainbow_brackets")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setRainbowBracketsEnabled(b);
    return true;
  }
  if (key == QLatin1String("editor.data_doc_highlighting")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setDataDocHighlightingEnabled(b);
    return true;
  }
  if (key == QLatin1String("editor.show_whitespace")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setShowWhitespaceEnabled(b);
    return true;
  }
  if (key == QLatin1String("editor.inline_variable_values")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setInlineVariableValuesEnabled(b);
    return true;
  }
  if (key == QLatin1String("editor.leader_key")) {
    if (!requireString(key, value, &s, warningOut)) return false;
    if (s.trimmed().isEmpty()) {
      if (warningOut) *warningOut = QStringLiteral("Setting '%1' must not be empty.").arg(key);
      return false;
    }
    cfg.setLeaderKeyNotation(s.trimmed());
    return true;
  }
  if (key == QLatin1String("editor.what_key_delay_ms")) {
    if (!requireInt(key, value, &n, warningOut)) return false;
    cfg.setWhatKeyDelayMs(std::clamp(n, 20, 3000));
    return true;
  }
  if (key == QLatin1String("editor.completion_preview_drawer")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setShowCompletionPreviewDrawer(b);
    return true;
  }
  if (key == QLatin1String("editor.lsp_completion_min_chars")) {
    if (!requireInt(key, value, &n, warningOut)) return false;
    cfg.setLspCompletionMinChars(n);
    return true;
  }
  if (key == QLatin1String("editor.show_edge_column")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setShowEdgeColumn(b);
    return true;
  }
  if (key == QLatin1String("editor.edge_column")) {
    if (!requireInt(key, value, &n, warningOut)) return false;
    cfg.setEdgeColumn(n);
    return true;
  }
  if (key == QLatin1String("editor.show_edge_column_shadow")) {
    // Legacy key accepted as a no-op for backward compatibility with older init.lua configs.
    if (!requireBool(key, value, &b, warningOut)) return false;
    return true;
  }
  if (key == QLatin1String("editor.edge_column_line_color") ||
      key == QLatin1String("editor.edge_column_shadow_color")) {
    if (!requireString(key, value, &s, warningOut)) return false;
    const QString trimmed = s.trimmed();
    if (!trimmed.isEmpty() && !QColor::isValidColorName(trimmed)) {
      if (warningOut) {
        *warningOut = QStringLiteral("Setting '%1' received invalid color '%2'.").arg(key, s);
      }
      return false;
    }
    cfg.setEdgeColumnLineColor(trimmed);
    return true;
  }
  if (key == QLatin1String("editor.hide_inlay_hints_in_zen_mode")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setHideInlayHintsInZenMode(b);
    return true;
  }
  if (key == QLatin1String("editor.inlay_hint_block_end")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setInlayHintBlockEnd(b);
    return true;
  }
  if (key == QLatin1String("editor.inlay_hint_default_arguments")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setInlayHintDefaultArguments(b);
    return true;
  }
  if (key == QLatin1String("editor.inlay_hint_type_name_limit")) {
    if (!requireInt(key, value, &n, warningOut)) return false;
    cfg.setInlayHintTypeNameLimit(std::clamp(n, 4, 128));
    return true;
  }
  if (key == QLatin1String("editor.gutter_min_width_px")) {
    if (!requireInt(key, value, &n, warningOut)) return false;
    cfg.setGutterWidthBoundsPx(n, std::max(n, cfg.gutterMaxWidthPx()));
    return true;
  }
  if (key == QLatin1String("editor.gutter_max_width_px")) {
    if (!requireInt(key, value, &n, warningOut)) return false;
    cfg.setGutterWidthBoundsPx(std::min(cfg.gutterMinWidthPx(), n), n);
    return true;
  }
  if (key == QLatin1String("editor.user_gutter_width_px")) {
    if (!requireInt(key, value, &n, warningOut)) return false;
    cfg.setUserGutterWidthPx(std::max(0, n));
    return true;
  }

  // Debugger & toolchain settings
  if (key == QLatin1String("debugger.engine")) {
    if (!requireEnumString(key, value,
                           {QStringLiteral("gdb"), QStringLiteral("lldb-dap"),
                            QStringLiteral("cuda-gdb"), QStringLiteral("rocgdb")},
                           &s, warningOut)) {
      return false;
    }
    cfg.setDebuggerEngine(s);
    return true;
  }
  if (key == QLatin1String("debugger.gdb_path")) {
    if (!requireString(key, value, &s, warningOut)) return false;
    cfg.setGlobalGdbPath(s.trimmed());
    return true;
  }
  if (key == QLatin1String("debugger.dap_adapter_path")) {
    if (!requireString(key, value, &s, warningOut)) return false;
    cfg.setGlobalDapAdapterPath(s.trimmed());
    return true;
  }
  if (key == QLatin1String("debugger.clangd_path")) {
    if (!requireString(key, value, &s, warningOut)) return false;
    cfg.setGlobalClangdPath(s.trimmed());
    return true;
  }
  if (key == QLatin1String("debugger.mpi_args")) {
    if (!requireString(key, value, &s, warningOut)) return false;
    cfg.setGlobalMpiArgs(s.trimmed());
    return true;
  }
  if (key == QLatin1String("debugger.auto_focus_stopped_rank") ||
      key == QLatin1String("behavior.auto_focus_stopped_rank")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setAutoFocusStoppedRank(b);
    return true;
  }
  if (key == QLatin1String("debugger.show_decompiler_with_source")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setShowDecompilerWithSource(b);
    return true;
  }
  if (key == QLatin1String("debugger.default_disassembly_mode")) {
    if (!requireEnumString(key, value,
                           {QStringLiteral("cfg"), QStringLiteral("linear"), QStringLiteral("split")},
                           &s, warningOut)) {
      return false;
    }
    cfg.setDefaultDisassemblyMode(s);
    return true;
  }

  // Behavior, UI, toolbar, workspace, logging, docs, terminal
  if (key == QLatin1String("behavior.confirm_quit")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setConfirmQuitEnabled(b);
    return true;
  }
  if (key == QLatin1String("ui.open_unfocused")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setOpenUnfocused(b);
    return true;
  }
  if (key == QLatin1String("ui.preferred_monitor")) {
    if (!requireString(key, value, &s, warningOut)) return false;
    cfg.setPreferredMonitor(s.trimmed());
    return true;
  }
  if (key == QLatin1String("ui.show_vcs_status_badge")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setShowVcsStatusBadge(b);
    return true;
  }
  if (key == QLatin1String("ui.vcs_executable_path")) {
    if (!requireString(key, value, &s, warningOut)) return false;
    cfg.setVcsExecutablePath(s.trimmed());
    return true;
  }
  if (key == QLatin1String("ui.telemetry_display_format")) {
    if (!requireEnumString(key, value,
                           {QStringLiteral("gb"), QStringLiteral("percent"), QStringLiteral("both")},
                           &s, warningOut)) {
      return false;
    }
    cfg.setTelemetryDisplayFormat(s);
    return true;
  }
  if (key == QLatin1String("workspace.show_hidden_files")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setShowHiddenFiles(b);
    return true;
  }
  if (key == QLatin1String("toolbar.show_execution_button_labels")) {
    if (!requireBool(key, value, &b, warningOut)) return false;
    cfg.setShowExecutionButtonLabels(b);
    return true;
  }
  if (key == QLatin1String("toolbar.execution_button_size")) {
    if (!requireEnumString(key, value,
                           {QStringLiteral("compact"), QStringLiteral("standard"), QStringLiteral("large")},
                           &s, warningOut)) {
      return false;
    }
    cfg.setExecutionButtonSize(s);
    return true;
  }
  if (key == QLatin1String("logging.terminal_log_level")) {
    if (!requireEnumString(key, value,
                           {QStringLiteral("off"), QStringLiteral("warn"),
                            QStringLiteral("info"), QStringLiteral("trace")},
                           &s, warningOut)) {
      return false;
    }
    cfg.setTerminalLogLevel(s);
    return true;
  }
  if (key == QLatin1String("docs.docset_directory")) {
    if (!requireString(key, value, &s, warningOut)) return false;
    cfg.setDocsetDirectory(s.trimmed());
    return true;
  }
  if (key == QLatin1String("terminal.shell_path") ||
      key == QLatin1String("terminal.font_family") ||
      key == QLatin1String("terminal.font_size") ||
      key == QLatin1String("terminal.color_scheme_override")) {
    TerminalSettings ts = cfg.terminalSettings();
    if (key == QLatin1String("terminal.shell_path")) {
      if (!requireString(key, value, &s, warningOut)) return false;
      ts.shellPath = s.trimmed();
    } else if (key == QLatin1String("terminal.font_family")) {
      if (!requireString(key, value, &s, warningOut)) return false;
      ts.fontFamily = s.trimmed();
    } else if (key == QLatin1String("terminal.font_size")) {
      if (!requireInt(key, value, &n, warningOut)) return false;
      ts.fontSize = std::clamp(n, 6, 48);
    } else {
      if (!requireString(key, value, &s, warningOut)) return false;
      ts.colorSchemeOverride = s.trimmed();
    }
    cfg.saveTerminalSettings(ts);
    return true;
  }

  if (warningOut) {
    *warningOut = QStringLiteral("Unknown init.lua setting key '%1' (ignored).").arg(rawKey);
  }
  return false;
}

}  // namespace gridlock::core::config
