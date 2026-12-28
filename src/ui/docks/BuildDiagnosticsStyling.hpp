/**
 * @file BuildDiagnosticsStyling.hpp
 * @brief Theme-aware severity icons, safe build-color env injection, and QSS helpers for BuildDiagnosticsDockWidget.
 */

#pragma once

#include <QIcon>
#include <QString>
#include <QStringList>

#include "../../core/managers/ThemeManager.hpp"
#include "../../core/project/BuildProfileManager.hpp"

class QProcessEnvironment;

namespace gridlock::ui {

/// @brief Renders a crisp 12x12 severity badge icon (semantic color when @p colorize is true, monochrome theme ink when false).
[[nodiscard]] QIcon makeBuildSeverityBadgeIcon(core::DiagnosticSeverity sev,
                                               const core::managers::ThemeManager::ThemePalette& pal,
                                               bool colorize);

/// @brief Injects safe, trust-gated color env vars/flags into build subprocesses (honoring `NO_COLOR`).
void applyBuildSubprocessColorEnv(QProcessEnvironment& env,
                                  QStringList& args,
                                  const QString& program,
                                  bool colorizeEnabled,
                                  bool workspaceTrusted);

/// @brief Builds the complete ThemeManager-aware stylesheet for `BuildDiagnosticsDockWidget`.
[[nodiscard]] QString buildDiagnosticsDockStyleSheet(const core::managers::ThemeManager::ThemePalette& pal);

}  // namespace gridlock::ui
