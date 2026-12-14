/**
 * @file DockPanelIcons.hpp
 * @brief Theme-aware monochrome `@2x` HiDPI vector icon factory for docks, bottom panels, and `View -> Docks & Panels`.
 */

#pragma once

#include <QColor>
#include <QIcon>
#include <QStringView>

namespace gridlock::ui {

/**
 * @brief Renders a crisp `@2x` HiDPI anti-aliased `QPainter` vector icon for a dock or inspector panel.
 * @param kind Logical panel icon identifier (e.g., `"openmp_inspector"`, `"server_rack"`,
 *             `"collective_alignment"`, `"mpi_message_queue"`, `"differential_grid"`,
 *             `"registers_simd"`, `"memory_view"`, `"project_files"`, `"variables"`, `"call_stack"`).
 * @param color Foreground stroke/fill color derived from `ThemeManager::activePalette()`.
 * @param logicalPx Logical square icon size in DIPs (default `16`).
 */
QIcon makeDockPanelIcon(QStringView kind, const QColor& color, int logicalPx = 16);

}  // namespace gridlock::ui
