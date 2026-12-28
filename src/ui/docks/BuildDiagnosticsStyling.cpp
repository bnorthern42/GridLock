/**
 * @file BuildDiagnosticsStyling.cpp
 * @brief Theme-aware severity icons, safe build-color env injection, and QSS helpers for BuildDiagnosticsDockWidget.
 */

#include "BuildDiagnosticsStyling.hpp"

#include <algorithm>

#include <QColor>
#include <QFileInfo>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QPolygonF>
#include <QProcessEnvironment>

namespace gridlock::ui {

namespace {

bool isKnownColorFlagCompiler(const QString& program) {
  QString base = QFileInfo(program.trimmed()).fileName().toLower();
  if (base.endsWith(QLatin1String(".exe"))) base.chop(4);
  static const QStringList kExact = {
      QStringLiteral("gcc"),      QStringLiteral("g++"),     QStringLiteral("clang"),
      QStringLiteral("clang++"),  QStringLiteral("cc"),      QStringLiteral("c++"),
      QStringLiteral("mpicc"),    QStringLiteral("mpicxx"),  QStringLiteral("mpic++"),
      QStringLiteral("gfortran"), QStringLiteral("mpif90"),  QStringLiteral("mpifort")};
  if (kExact.contains(base)) return true;
  for (const QString& prefix : {QStringLiteral("gcc-"), QStringLiteral("g++-"),
                                QStringLiteral("clang-"), QStringLiteral("clang++-"),
                                QStringLiteral("gfortran-")}) {
    if (base.startsWith(prefix)) return true;
  }
  return false;
}

}  // namespace

QIcon makeBuildSeverityBadgeIcon(core::DiagnosticSeverity sev,
                                 const core::managers::ThemeManager::ThemePalette& pal,
                                 bool colorize) {
  QPixmap pm(12, 12);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing, true);
  QColor col(pal.textHex);
  if (colorize) {
    if (sev == core::DiagnosticSeverity::Error) col = QColor(pal.errorHex);
    else if (sev == core::DiagnosticSeverity::Warning) col = QColor(pal.warningHex);
    else col = QColor(pal.infoHex);
  }
  p.setPen(Qt::NoPen);
  p.setBrush(col);
  const QColor glyphCol(pal.contrastTextFor(col.name()));
  if (sev == core::DiagnosticSeverity::Error) {
    p.drawEllipse(1, 1, 10, 10);
    p.setPen(QPen(glyphCol, 1.5));
    p.drawLine(4, 4, 8, 8);
    p.drawLine(8, 4, 4, 8);
  } else if (sev == core::DiagnosticSeverity::Warning) {
    const QPolygonF tri = {QPointF(6.0, 1.0), QPointF(11.0, 10.5), QPointF(1.0, 10.5)};
    p.drawPolygon(tri);
    p.setPen(QPen(glyphCol, 1.4));
    p.drawLine(QPointF(6.0, 4.2), QPointF(6.0, 7.2));
    p.drawPoint(QPointF(6.0, 8.9));
  } else {
    p.drawEllipse(1, 1, 10, 10);
    p.setPen(QPen(glyphCol, 1.5));
    p.drawPoint(QPointF(6.0, 3.6));
    p.drawLine(QPointF(6.0, 5.4), QPointF(6.0, 8.8));
  }
  return QIcon(pm);
}

void applyBuildSubprocessColorEnv(QProcessEnvironment& env,
                                  QStringList& args,
                                  const QString& program,
                                  bool colorizeEnabled,
                                  bool workspaceTrusted) {
  if (!colorizeEnabled || !workspaceTrusted) return;
  if (env.contains(QStringLiteral("NO_COLOR")) && !env.value(QStringLiteral("NO_COLOR")).isEmpty()) {
    return;
  }
  if (!env.contains(QStringLiteral("CLICOLOR_FORCE"))) {
    env.insert(QStringLiteral("CLICOLOR_FORCE"), QStringLiteral("1"));
  }
  if (!env.contains(QStringLiteral("CARGO_TERM_COLOR"))) {
    env.insert(QStringLiteral("CARGO_TERM_COLOR"), QStringLiteral("always"));
  }
  if (isKnownColorFlagCompiler(program)) {
    const bool hasColorFlag = std::any_of(args.cbegin(), args.cend(), [](const QString& a) {
      return a.startsWith(QLatin1String("-fdiagnostics-color")) ||
             a == QLatin1String("-fcolor-diagnostics") ||
             a == QLatin1String("-fno-color-diagnostics");
    });
    if (!hasColorFlag) {
      args.prepend(QStringLiteral("-fdiagnostics-color=always"));
    }
  }
}

QString buildDiagnosticsDockStyleSheet(const core::managers::ThemeManager::ThemePalette& pal) {
  const QString uiStack = core::ThemeManager::uiFontCssStack();
  const QString codeStack = core::ThemeManager::codeFontCssStack();
  const QString uiPtStr = QString::number(core::ThemeManager::uiFont().pointSizeF(), 'g', 4);
  const QString codePtStr = QString::number(core::ThemeManager::codeFont().pointSizeF(), 'g', 4);
  const QString accentHoverHex =
      pal.isDark ? QColor(pal.accentHex).lighter(112).name() : QColor(pal.accentHex).darker(112).name();
  const QString errOnHex = pal.contrastTextFor(pal.errorHex);
  const QString errHoverHex =
      pal.isDark ? QColor(pal.errorHex).lighter(112).name() : QColor(pal.errorHex).darker(112).name();
  const QString warnOnHex = pal.contrastTextFor(pal.warningHex);
  const QString warnHoverHex =
      pal.isDark ? QColor(pal.warningHex).lighter(110).name() : QColor(pal.warningHex).darker(112).name();

  const QString btnQss =
      QStringLiteral(
          " QWidget#BuildDiagnosticsDock QPushButton {"
          " background-color: %1; color: %2; border: 1px solid %3; border-radius: 3px;"
          " padding: 2px 9px; font-family: %4; font-size: %5pt; font-weight: 400; text-transform: none; }"
          " QWidget#BuildDiagnosticsDock QPushButton:hover { background-color: %6; border-color: %7; }"
          " QWidget#BuildDiagnosticsDock QPushButton:focus { border: 1.5px solid %7; outline: none; }"
          " QWidget#BuildDiagnosticsDock QPushButton:disabled { background-color: %8; color: %9; border-color: %3; }"
          " QWidget#BuildDiagnosticsDock QPushButton[checkable=\"true\"]:checked,"
          " QWidget#BuildDiagnosticsDock QPushButton#buildFilterAllBtn:checked,"
          " QWidget#BuildDiagnosticsDock QPushButton#buildToggleRawLogBtn:checked {"
          " background-color: %7; color: %10; border: 1px solid %7; font-weight: 600; }"
          " QWidget#BuildDiagnosticsDock QPushButton[checkable=\"true\"]:checked:hover,"
          " QWidget#BuildDiagnosticsDock QPushButton#buildFilterAllBtn:checked:hover,"
          " QWidget#BuildDiagnosticsDock QPushButton#buildToggleRawLogBtn:checked:hover {"
          " background-color: %11; color: %10; border: 1px solid %11; font-weight: 600; }")
          .arg(pal.surfaceHex, pal.textHex, pal.borderHex, uiStack, uiPtStr, pal.hoverHex,
               pal.accentHex, pal.disabledBgHex, pal.disabledTextHex, pal.accentTextHex, accentHoverHex);

  const QString sevBtnQss =
      QStringLiteral(
          " QWidget#BuildDiagnosticsDock QPushButton#buildFilterErrorsBtn:checked {"
          " background-color: %1; color: %2; border: 1px solid %1; font-weight: 600; }"
          " QWidget#BuildDiagnosticsDock QPushButton#buildFilterErrorsBtn:checked:hover {"
          " background-color: %3; color: %2; border: 1px solid %3; font-weight: 600; }"
          " QWidget#BuildDiagnosticsDock QPushButton#buildFilterWarningsBtn:checked {"
          " background-color: %4; color: %5; border: 1px solid %4; font-weight: 600; }"
          " QWidget#BuildDiagnosticsDock QPushButton#buildFilterWarningsBtn:checked:hover {"
          " background-color: %6; color: %5; border: 1px solid %6; font-weight: 600; }")
          .arg(pal.errorHex, errOnHex, errHoverHex, pal.warningHex, warnOnHex, warnHoverHex);

  return QStringLiteral(
             "QWidget#BuildDiagnosticsDock { background: %1; color: %2; font-family: %5; font-size: %7pt; }"
             " QTableWidget#buildDiagnosticsTable { background: %1; color: %2; border: 1px solid %3; gridline-color: %3; font-family: %5; font-size: %7pt; }"
             " QHeaderView::section { background: %4; color: %2; border: 1px solid %3; padding: 3px 6px; font-family: %5; font-size: %7pt; font-weight: 600; }"
             " QPlainTextEdit#buildRawLogView { background: %1; color: %2; border: 1px solid %3; font-family: %6; font-size: %8pt; }"
             " QSplitter#buildContentSplitter::handle { background: %3; }"
             " QSplitter#buildContentSplitter::handle:hover { background: %9; }")
             .arg(pal.canvasHex, pal.textHex, pal.borderHex, pal.headerHex, uiStack, codeStack, uiPtStr, codePtStr,
                  pal.accentHex) +
         btnQss + sevBtnQss;
}

}  // namespace gridlock::ui
