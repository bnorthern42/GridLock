/**
 * @file DockPanelIcons.cpp
 * @brief Implementation of theme-tinted `@2x` HiDPI vector icons for docks and parallel runtime panels.
 */

#include "DockPanelIcons.hpp"

#include "QtAwesome.h"

#include "../../core/managers/ThemeManager.hpp"

#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>

#include <algorithm>

namespace gridlock::ui {

QIcon makeDockPanelIcon(QStringView kind, const QColor& color, int logicalPx) {
  // Keep custom HPC/MPI/NUMA vector badges for domain-specific parallel panels;
  // route standard IDE docks and toolbars through ThemeManager's Font Awesome 7 engine.
  static constexpr QStringView kStandardRoles[] = {
      u"project_files", u"variables", u"call_stack", u"breakpoints",
      u"terminal", u"build_output", u"gdb_console", u"expression_eval",
      u"find_in_files", u"reference_manual", u"spack_manager", u"disassembly",
      u"memory_view", u"registers", u"active_panels", u"reset_layout",
  };
  if (kind == u"code_diagnostics") {
    return gridlock::core::ThemeManager::faIcon(fa::fa_solid, fa::fa_triangle_exclamation, color);
  }
  for (const QStringView role : kStandardRoles) {
    if (kind == role) {
      return gridlock::core::ThemeManager::iconForRole(kind, color);
    }
  }

  const int px = (std::max)(12, logicalPx);
  QPixmap pm(px * 2, px * 2);
  pm.setDevicePixelRatio(2.0);
  pm.fill(Qt::transparent);

  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.scale(static_cast<double>(px) / 16.0, static_cast<double>(px) / 16.0);

  const QPen stroke(color, 1.35, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  const QPen thin(color, 1.1, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  p.setPen(stroke);
  p.setBrush(Qt::NoBrush);

  if (kind == u"project_files") {
    QPainterPath folder;
    folder.moveTo(2.0, 4.2);
    folder.lineTo(6.2, 4.2);
    folder.lineTo(7.6, 5.8);
    folder.lineTo(14.0, 5.8);
    folder.lineTo(14.0, 12.6);
    folder.lineTo(2.0, 12.6);
    folder.closeSubpath();
    p.drawPath(folder);
  } else if (kind == u"variables") {
    // {x} braces
    QPainterPath left;
    left.moveTo(5.6, 2.8);
    left.cubicTo(3.8, 2.8, 3.8, 5.0, 3.8, 6.4);
    left.lineTo(2.6, 8.0);
    left.lineTo(3.8, 9.6);
    left.cubicTo(3.8, 11.0, 3.8, 13.2, 5.6, 13.2);
    p.drawPath(left);
    QPainterPath right;
    right.moveTo(10.4, 2.8);
    right.cubicTo(12.2, 2.8, 12.2, 5.0, 12.2, 6.4);
    right.lineTo(13.4, 8.0);
    right.lineTo(12.2, 9.6);
    right.cubicTo(12.2, 11.0, 12.2, 13.2, 10.4, 13.2);
    p.drawPath(right);
    p.drawLine(QPointF(6.5, 6.2), QPointF(9.5, 9.8));
    p.drawLine(QPointF(9.5, 6.2), QPointF(6.5, 9.8));
  } else if (kind == u"watch") {
    QPainterPath eye;
    eye.moveTo(1.8, 8.0);
    eye.quadTo(8.0, 2.5, 14.2, 8.0);
    eye.quadTo(8.0, 13.5, 1.8, 8.0);
    p.drawPath(eye);
    p.setBrush(color);
    p.drawEllipse(QPointF(8.0, 8.0), 1.9, 1.9);
  } else if (kind == u"call_stack") {
    for (int i = 0; i < 4; ++i) {
      const double y = 3.2 + i * 3.1;
      const double x0 = (i == 0) ? 2.2 : 3.8;
      p.drawLine(QPointF(x0, y), QPointF(13.8, y));
    }
  } else if (kind == u"breakpoints") {
    p.drawEllipse(QPointF(8.0, 8.0), 5.2, 5.2);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawEllipse(QPointF(8.0, 8.0), 2.6, 2.6);
  } else if (kind == u"symbols") {
    // Function/symbol glyph
    p.drawRoundedRect(QRectF(2.2, 2.2, 11.6, 11.6), 2.2, 2.2);
    p.drawLine(QPointF(5.5, 11.2), QPointF(8.0, 4.8));
    p.drawLine(QPointF(8.0, 4.8), QPointF(10.5, 11.2));
    p.drawLine(QPointF(6.4, 9.0), QPointF(9.6, 9.0));
  } else if (kind == u"disassembly_cfg") {
    p.drawRoundedRect(QRectF(5.2, 1.8, 5.6, 3.0), 0.8, 0.8);
    p.drawRoundedRect(QRectF(1.8, 10.8, 5.0, 3.0), 0.8, 0.8);
    p.drawRoundedRect(QRectF(9.2, 10.8, 5.0, 3.0), 0.8, 0.8);
    p.setPen(thin);
    p.drawLine(QPointF(6.8, 4.8), QPointF(4.3, 10.8));
    p.drawLine(QPointF(9.2, 4.8), QPointF(11.7, 10.8));
  } else if (kind == u"registers_simd") {
    // CPU chip with pins
    p.drawRoundedRect(QRectF(4.2, 4.2, 7.6, 7.6), 1.1, 1.1);
    p.setPen(thin);
    for (int i = 0; i < 3; ++i) {
      const double off = 5.6 + i * 2.4;
      p.drawLine(QPointF(off, 1.8), QPointF(off, 4.2));
      p.drawLine(QPointF(off, 11.8), QPointF(off, 14.2));
      p.drawLine(QPointF(1.8, off), QPointF(4.2, off));
      p.drawLine(QPointF(11.8, off), QPointF(14.2, off));
    }
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawRect(QRectF(6.4, 6.4, 3.2, 3.2));
  } else if (kind == u"memory_view") {
    // 3x3 hex grid
    p.drawRoundedRect(QRectF(2.2, 2.2, 11.6, 11.6), 1.2, 1.2);
    p.setPen(thin);
    p.drawLine(QPointF(6.1, 2.4), QPointF(6.1, 13.6));
    p.drawLine(QPointF(9.9, 2.4), QPointF(9.9, 13.6));
    p.drawLine(QPointF(2.4, 6.1), QPointF(13.6, 6.1));
    p.drawLine(QPointF(2.4, 9.9), QPointF(13.6, 9.9));
  } else if (kind == u"gdb_console") {
    p.drawRoundedRect(QRectF(2.0, 2.6, 12.0, 10.8), 1.5, 1.5);
    p.drawLine(QPointF(4.4, 5.8), QPointF(6.8, 7.9));
    p.drawLine(QPointF(6.8, 7.9), QPointF(4.4, 10.0));
    p.drawLine(QPointF(8.2, 10.0), QPointF(11.6, 10.0));
  } else if (kind == u"server_rack") {
    // 3-blade server rack chassis
    for (int i = 0; i < 3; ++i) {
      const double y = 2.0 + i * 4.2;
      p.drawRoundedRect(QRectF(2.2, y, 11.6, 3.3), 0.7, 0.7);
      p.setPen(Qt::NoPen);
      p.setBrush(color);
      p.drawEllipse(QPointF(4.2, y + 1.65), 0.75, 0.75);
      p.setPen(thin);
      p.setBrush(Qt::NoBrush);
      p.drawLine(QPointF(6.4, y + 1.65), QPointF(12.2, y + 1.65));
      p.setPen(stroke);
    }
  } else if (kind == u"mpi_diagnostics") {
    // 4-node MPI ring / deadlock cycle
    p.setPen(thin);
    p.drawRect(QRectF(4.0, 4.0, 8.0, 8.0));
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawEllipse(QPointF(4.0, 4.0), 1.8, 1.8);
    p.drawEllipse(QPointF(12.0, 4.0), 1.8, 1.8);
    p.drawEllipse(QPointF(4.0, 12.0), 1.8, 1.8);
    p.drawEllipse(QPointF(12.0, 12.0), 1.8, 1.8);
  } else if (kind == u"mpi_message_queue") {
    // Envelope + queued lines
    p.drawRoundedRect(QRectF(2.0, 3.0, 12.0, 7.4), 1.0, 1.0);
    p.setPen(thin);
    p.drawLine(QPointF(2.4, 3.6), QPointF(8.0, 7.3));
    p.drawLine(QPointF(13.6, 3.6), QPointF(8.0, 7.3));
    p.setPen(stroke);
    p.drawLine(QPointF(3.0, 12.6), QPointF(13.0, 12.6));
  } else if (kind == u"collective_alignment") {
    // Barrier line + converging rank arrows
    p.drawLine(QPointF(11.6, 2.2), QPointF(11.6, 13.8));
    for (int i = 0; i < 3; ++i) {
      const double y = 3.8 + i * 4.2;
      p.drawLine(QPointF(2.2, y), QPointF(9.2, y));
      p.drawLine(QPointF(7.4, y - 1.4), QPointF(9.2, y));
      p.drawLine(QPointF(7.4, y + 1.4), QPointF(9.2, y));
    }
  } else if (kind == u"differential_grid") {
    // 2x2 comparison matrix with highlighted outlier cell
    p.drawRoundedRect(QRectF(2.2, 2.2, 5.0, 5.0), 0.8, 0.8);
    p.drawRoundedRect(QRectF(8.8, 2.2, 5.0, 5.0), 0.8, 0.8);
    p.drawRoundedRect(QRectF(2.2, 8.8, 5.0, 5.0), 0.8, 0.8);
    p.setBrush(color);
    p.drawRoundedRect(QRectF(8.8, 8.8, 5.0, 5.0), 0.8, 0.8);
  } else if (kind == u"openmp_inspector") {
    // Fork-join parallel team tree
    p.drawLine(QPointF(2.0, 8.0), QPointF(5.2, 8.0));
    p.drawLine(QPointF(5.2, 3.4), QPointF(5.2, 12.6));
    p.drawLine(QPointF(5.2, 3.4), QPointF(10.8, 3.4));
    p.drawLine(QPointF(5.2, 8.0), QPointF(10.8, 8.0));
    p.drawLine(QPointF(5.2, 12.6), QPointF(10.8, 12.6));
    p.drawLine(QPointF(10.8, 3.4), QPointF(10.8, 12.6));
    p.drawLine(QPointF(10.8, 8.0), QPointF(14.0, 8.0));
  } else if (kind == u"build_output") {
    // Wrench/build silhouette
    p.drawLine(QPointF(3.2, 12.8), QPointF(9.6, 6.4));
    p.drawArc(QRectF(7.6, 2.0, 6.2, 6.2), 20 * 16, 230 * 16);
  } else if (kind == u"program_output") {
    p.drawRoundedRect(QRectF(2.2, 2.4, 11.6, 11.2), 1.3, 1.3);
    p.setPen(thin);
    p.drawLine(QPointF(4.4, 5.6), QPointF(11.6, 5.6));
    p.drawLine(QPointF(4.4, 8.2), QPointF(10.4, 8.2));
    p.drawLine(QPointF(4.4, 10.8), QPointF(8.6, 10.8));
  } else if (kind == u"find_in_files") {
    p.drawEllipse(QRectF(2.6, 2.6, 7.6, 7.6));
    p.drawLine(QPointF(9.2, 9.2), QPointF(13.4, 13.4));
  } else if (kind == u"terminal") {
    p.drawRoundedRect(QRectF(2.0, 2.6, 12.0, 10.8), 1.5, 1.5);
    p.drawLine(QPointF(4.4, 5.8), QPointF(7.2, 8.0));
    p.drawLine(QPointF(7.2, 8.0), QPointF(4.4, 10.2));
    p.drawLine(QPointF(8.4, 10.2), QPointF(11.8, 10.2));
  } else if (kind == u"reference_manual") {
    p.drawRoundedRect(QRectF(2.2, 2.8, 11.6, 10.4), 1.4, 1.4);
    p.drawLine(QPointF(8.0, 3.0), QPointF(8.0, 13.0));
    p.setPen(thin);
    p.drawLine(QPointF(4.2, 5.8), QPointF(6.6, 5.8));
    p.drawLine(QPointF(4.2, 8.4), QPointF(6.6, 8.4));
    p.drawLine(QPointF(9.4, 5.8), QPointF(11.8, 5.8));
    p.drawLine(QPointF(9.4, 8.4), QPointF(11.8, 8.4));
  } else if (kind == u"active_panels") {
    p.drawRoundedRect(QRectF(2.2, 2.2, 11.6, 11.6), 1.6, 1.6);
    p.drawLine(QPointF(4.8, 8.2), QPointF(7.0, 10.4));
    p.drawLine(QPointF(7.0, 10.4), QPointF(11.4, 5.6));
  } else {
    // reset_layout / generic panel icon
    p.drawRoundedRect(QRectF(2.2, 2.2, 11.6, 11.6), 1.4, 1.4);
    p.setPen(thin);
    p.drawLine(QPointF(6.2, 2.4), QPointF(6.2, 13.6));
    p.drawLine(QPointF(6.2, 9.2), QPointF(13.6, 9.2));
  }

  p.end();
  return QIcon(pm);
}

QIcon makeCheckableDockPanelIcon(QStringView kind,
                                 bool checkable,
                                 bool checked,
                                 const QColor& iconColor,
                                 const QColor& accentColor,
                                 const QColor& checkFg,
                                 const QColor& borderColor,
                                 int logicalPx) {
  const int px = (std::max)(12, logicalPx);
  const int boxExtent = (std::max)(12, px - 2);
  const int gap = 5;
  const int totalW = boxExtent + gap + px;
  QPixmap pm(totalW * 2, px * 2);
  pm.setDevicePixelRatio(2.0);
  pm.fill(Qt::transparent);

  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing, true);

  if (checkable) {
    const double yOff = (static_cast<double>(px) - static_cast<double>(boxExtent)) * 0.5;
    const QRectF boxRect(0.75, yOff + 0.75, static_cast<double>(boxExtent) - 1.5, static_cast<double>(boxExtent) - 1.5);
    if (checked) {
      p.setPen(QPen(accentColor, 1.25));
      p.setBrush(accentColor);
      p.drawRoundedRect(boxRect, 2.5, 2.5);
      p.setPen(QPen(checkFg, 1.85, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      p.setBrush(Qt::NoBrush);
      QPainterPath check;
      check.moveTo(boxRect.left() + boxRect.width() * 0.22, boxRect.top() + boxRect.height() * 0.52);
      check.lineTo(boxRect.left() + boxRect.width() * 0.44, boxRect.top() + boxRect.height() * 0.74);
      check.lineTo(boxRect.left() + boxRect.width() * 0.80, boxRect.top() + boxRect.height() * 0.28);
      p.drawPath(check);
    } else {
      p.setPen(QPen(borderColor, 1.25));
      p.setBrush(Qt::NoBrush);
      p.drawRoundedRect(boxRect, 2.5, 2.5);
    }
  }

  const QIcon panelIcon = makeDockPanelIcon(kind, iconColor, px);
  panelIcon.paint(&p, QRect(boxExtent + gap, 0, px, px), Qt::AlignCenter);
  p.end();
  return QIcon(pm);
}

}  // namespace gridlock::ui
