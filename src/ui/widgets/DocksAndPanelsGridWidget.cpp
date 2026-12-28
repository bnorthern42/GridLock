/**
 * @file DocksAndPanelsGridWidget.cpp
 * @brief Implementation of the multi-column `View -> Docks & Panels` grid widget.
 */

#include "DocksAndPanelsGridWidget.hpp"

#include "../../core/managers/ThemeManager.hpp"
#include "../utils/DockPanelIcons.hpp"

#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QSignalBlocker>
#include <QStyle>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

QColor blendColors(const QColor& base, const QColor& overlay, double alpha) {
  const double inv = 1.0 - alpha;
  return QColor::fromRgbF(
      base.redF() * inv + overlay.redF() * alpha,
      base.greenF() * inv + overlay.greenF() * alpha,
      base.blueF() * inv + overlay.blueF() * alpha);
}

}  // namespace

DocksAndPanelsGridWidget::DocksAndPanelsGridWidget(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("docksAndPanelsGridWidget"));
  setAttribute(Qt::WA_StyledBackground, true);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(10, 10, 10, 10);
  root->setSpacing(8);

  m_columnsGrid = new QGridLayout();
  m_columnsGrid->setContentsMargins(0, 0, 0, 0);
  m_columnsGrid->setHorizontalSpacing(12);
  m_columnsGrid->setVerticalSpacing(4);
  root->addLayout(m_columnsGrid);

  m_footerDivider = new QFrame(this);
  m_footerDivider->setFrameShape(QFrame::HLine);
  m_footerDivider->setFrameShadow(QFrame::Plain);
  m_footerDivider->setFixedHeight(1);
  root->addWidget(m_footerDivider);

  m_footerLayout = new QHBoxLayout();
  m_footerLayout->setContentsMargins(0, 4, 0, 0);
  m_footerLayout->setSpacing(10);
  root->addLayout(m_footerLayout);

  root->addStretch(1);
}

int DocksAndPanelsGridWidget::computeButtonHeight() const {
  const QFontMetrics uiFm(core::ThemeManager::uiFont());
  const int lineH = (std::max)(fontMetrics().height(), uiFm.height());
  return (std::max)(28, lineH + 14);
}

void DocksAndPanelsGridWidget::addColumn(const QString& title,
                                         const QVector<PanelItemSpec>& items) {
  const int col = m_nextColumn++;
  auto* colWidget = new QWidget(this);
  colWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  auto* colLayout = new QVBoxLayout(colWidget);
  colLayout->setContentsMargins(0, 0, 0, 0);
  colLayout->setSpacing(4);

  auto* header = new QLabel(title.toUpper(), colWidget);
  header->setObjectName(QStringLiteral("docksGridHeader_%1").arg(col));
  QFont hdrFont = core::ThemeManager::uiFont();
  hdrFont.setBold(true);
  hdrFont.setPointSizeF((std::max)(8.0, hdrFont.pointSizeF() - 0.5));
  hdrFont.setLetterSpacing(QFont::AbsoluteSpacing, 0.4);
  header->setFont(hdrFont);
  header->setContentsMargins(4, 2, 4, 4);
  colLayout->addWidget(header);
  m_columnHeaders.append(header);

  const QFontMetrics fm(core::ThemeManager::uiFont());
  const int btnHeight = computeButtonHeight();
  const int minBtnWidth = (std::max)(178, fm.horizontalAdvance(QStringLiteral("Collective Alignment")) + 48);

  for (const PanelItemSpec& spec : items) {
    auto* btn = new QToolButton(colWidget);
    btn->setObjectName(QStringLiteral("DocksPanelToggleBtn"));
    btn->setProperty("actionObjectName", spec.actionObjectName);
    QString escapedLabel = spec.label;
    escapedLabel.replace(QLatin1Char('&'), QStringLiteral("&&"));
    btn->setText(escapedLabel);
    btn->setAccessibleName(spec.label);
    btn->setToolTip(spec.tooltip);
    btn->setCheckable(true);
    btn->setChecked(spec.action ? spec.action->isChecked() : false);
    btn->setIconSize(QSize(16, 16));
    btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    btn->setAutoRaise(false);
    btn->setFocusPolicy(Qt::StrongFocus);
    btn->setMinimumHeight(btnHeight);
    btn->setMinimumWidth(minBtnWidth);
    btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    const QPointer<QAction> actGuard(spec.action);
    const QString actObjName = spec.actionObjectName;
    connect(btn, &QToolButton::clicked, this, [this, actGuard, actObjName](bool) {
      if (m_previewMode) {
        if (!actObjName.isEmpty()) m_dirtyActionNames.insert(actObjName);
      } else if (actGuard) {
        actGuard->trigger();
      }
      syncStatesAndTheme();
      // Dismiss parent QMenu cleanly like a native menu item.
      for (QWidget* p = parentWidget(); p != nullptr; p = p->parentWidget()) {
        if (auto* menu = qobject_cast<QMenu*>(p)) {
          menu->close();
          break;
        }
      }
    });

    colLayout->addWidget(btn);
    m_buttons.append(btn);
    m_bindings.append(ButtonBinding{QPointer<QToolButton>(btn), actGuard, spec.iconKind,
                                    spec.actionObjectName});
  }
  colLayout->addStretch(1);
  m_columnsGrid->addWidget(colWidget, 0, col, Qt::AlignTop);
  m_columnsGrid->setColumnStretch(col, 1);
}

void DocksAndPanelsGridWidget::setFooterActions(QAction* showActiveAction,
                                                QAction* resetLayoutAction) {
  const QFontMetrics fm(core::ThemeManager::uiFont());
  const int btnHeight = computeButtonHeight();
  auto addFooterBtn = [this, &fm, btnHeight](QAction* act, const QString& iconKind) {
    if (!act) return;
    auto* btn = new QToolButton(this);
    btn->setObjectName(QStringLiteral("DocksPanelFooterBtn"));
    btn->setProperty("actionObjectName", act->objectName());
    btn->setText(act->text());
    btn->setToolTip(act->toolTip());
    btn->setProperty("gl_panel_icon_kind", iconKind);
    btn->setIconSize(QSize(16, 16));
    btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    btn->setAutoRaise(false);
    btn->setFocusPolicy(Qt::StrongFocus);
    btn->setMinimumHeight(btnHeight);
    btn->setMinimumWidth((std::max)(160, fm.horizontalAdvance(act->text()) + 48));
    btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    const QPointer<QAction> actGuard(act);
    connect(btn, &QToolButton::clicked, this, [this, actGuard]() {
      if (actGuard) actGuard->trigger();
      if (m_previewMode) {
        syncFromActions();
      } else {
        syncStatesAndTheme();
      }
      for (QWidget* p = parentWidget(); p != nullptr; p = p->parentWidget()) {
        if (auto* menu = qobject_cast<QMenu*>(p)) {
          menu->close();
          break;
        }
      }
    });
    m_footerLayout->addWidget(btn);
    m_footerButtons.append(QPointer<QToolButton>(btn));
  };

  addFooterBtn(showActiveAction, QStringLiteral("active_panels"));
  m_footerLayout->addStretch(1);
  addFooterBtn(resetLayoutAction, QStringLiteral("reset_layout"));
}

void DocksAndPanelsGridWidget::applyCheckedPanelLabels(const QStringList& visiblePanelLabels) {
  m_dirtyActionNames.clear();
  for (const ButtonBinding& binding : std::as_const(m_bindings)) {
    if (!binding.button) continue;
    const bool checked = visiblePanelLabels.contains(binding.button->text(), Qt::CaseInsensitive);
    {
      const QSignalBlocker blocker(binding.button.data());
      binding.button->setChecked(checked);
    }
  }
  syncStatesAndTheme();
}

void DocksAndPanelsGridWidget::syncFromActions() {
  m_dirtyActionNames.clear();
  for (const ButtonBinding& binding : std::as_const(m_bindings)) {
    if (!binding.button || !binding.action) continue;
    const QSignalBlocker blocker(binding.button.data());
    binding.button->setChecked(binding.action->isChecked());
  }
  syncStatesAndTheme();
}

void DocksAndPanelsGridWidget::applyToggleStatesToActions(bool onlyUserToggled) {
  const QSet<QString> dirty = m_dirtyActionNames;
  m_dirtyActionNames.clear();
  for (const ButtonBinding& binding : std::as_const(m_bindings)) {
    if (!binding.button || !binding.action) continue;
    if (onlyUserToggled && !dirty.contains(binding.actionObjectName)) continue;
    const bool wantChecked = binding.button->isChecked();
    if (binding.action->isChecked() != wantChecked) {
      binding.action->trigger();
    } else if (!wantChecked && dirty.contains(binding.actionObjectName)) {
      {
        const QSignalBlocker sb(binding.action.data());
        binding.action->setChecked(true);
      }
      binding.action->trigger();
    }
  }
}

void DocksAndPanelsGridWidget::applyButtonVisualState(const ButtonBinding& binding) const {
  if (!binding.button) return;
  const bool active = (!m_previewMode && binding.action)
                          ? binding.action->isChecked()
                          : binding.button->isChecked();
  {
    const QSignalBlocker blocker(binding.button.data());
    binding.button->setChecked(active);
  }
  binding.button->setProperty("panelActive", active);
  if (QStyle* st = binding.button->style()) {
    st->unpolish(binding.button.data());
    st->polish(binding.button.data());
  }
  QFont f = core::ThemeManager::uiFont();
  f.setBold(active);
  binding.button->setFont(f);

  const auto pal = core::ThemeManager::activePalette();
  const QColor iconCol(active ? pal.accentHex : pal.textHex);
  if (!binding.iconKind.isEmpty()) {
    binding.button->setIcon(makeDockPanelIcon(binding.iconKind, iconCol));
  }
}

void DocksAndPanelsGridWidget::syncStatesAndTheme() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiFont = core::ThemeManager::uiFont();
  const QString uiPt = QString::number(uiFont.pointSizeF() > 0.0 ? uiFont.pointSizeF() : 10.0, 'g', 4);
  const int btnHeight = computeButtonHeight();
  // Account for 5px top + 5px bottom padding and 1px top + 1px bottom border in Qt's QSS box model.
  const int contentMinH = (std::max)(16, btnHeight - 12);
  const int contentMaxH = contentMinH + 16;

  const QColor surfaceCol(pal.surfaceHex);
  const QColor accentCol(pal.accentHex);
  const QColor checkedBgCol = blendColors(surfaceCol, accentCol, pal.isDark ? 0.24 : 0.16);
  const QColor checkedHoverCol = blendColors(surfaceCol, accentCol, pal.isDark ? 0.32 : 0.24);
  const QString checkedBg = checkedBgCol.name();
  const QString checkedHoverBg = checkedHoverCol.name();
  const QString checkedText =
      core::ThemeManager::ThemePalette::wcagContrastRatio(QColor(pal.textHex), checkedBgCol) >= 4.5
          ? pal.textHex
          : pal.contrastTextFor(checkedBg);
  const QString inactiveBg = pal.isDark ? pal.headerHex : pal.surfaceHex;
  const QString footerBg = pal.surfaceHex;

  const QString qss = QStringLiteral(
      "QWidget#docksAndPanelsGridWidget { background-color: %1; }"
      "QWidget#docksAndPanelsGridWidget QToolButton#DocksPanelToggleBtn {"
      " background-color: %2; color: %3; border: 1px solid %4; border-radius: 4px;"
      " margin: 0px; padding: 5px 10px; text-align: left; font-weight: 400; font-size: %5pt;"
      " min-height: %6px; height: %6px; max-height: %7px; }"
      "QWidget#docksAndPanelsGridWidget QToolButton#DocksPanelToggleBtn:hover {"
      " background-color: %8; color: %3; border: 1px solid %9;"
      " margin: 0px; padding: 5px 10px; text-align: left;"
      " min-height: %6px; height: %6px; max-height: %7px; }"
      "QWidget#docksAndPanelsGridWidget QToolButton#DocksPanelToggleBtn:checked,"
      "QWidget#docksAndPanelsGridWidget QToolButton#DocksPanelToggleBtn[panelActive=\"true\"] {"
      " background-color: %10; color: %11; border: 1px solid %9; font-weight: 700;"
      " margin: 0px; padding: 5px 10px; text-align: left;"
      " min-height: %6px; height: %6px; max-height: %7px; }"
      "QWidget#docksAndPanelsGridWidget QToolButton#DocksPanelToggleBtn:checked:hover,"
      "QWidget#docksAndPanelsGridWidget QToolButton#DocksPanelToggleBtn[panelActive=\"true\"]:hover {"
      " background-color: %12; color: %11; border: 1px solid %9; font-weight: 700;"
      " margin: 0px; padding: 5px 10px; text-align: left;"
      " min-height: %6px; height: %6px; max-height: %7px; }"
      "QWidget#docksAndPanelsGridWidget QToolButton#DocksPanelToggleBtn:focus {"
      " outline: none; border: 1.5px solid %9; }"
      "QWidget#docksAndPanelsGridWidget QToolButton#DocksPanelToggleBtn:disabled {"
      " background-color: %13; color: %14; border: 1px solid %4; }"
      "QWidget#docksAndPanelsGridWidget QToolButton#DocksPanelFooterBtn {"
      " background-color: %15; color: %3; border: 1px solid %4; border-radius: 4px;"
      " margin: 0px; padding: 5px 10px; text-align: left; font-weight: 600; font-size: %5pt;"
      " min-height: %6px; height: %6px; max-height: %7px; }"
      "QWidget#docksAndPanelsGridWidget QToolButton#DocksPanelFooterBtn:hover {"
      " background-color: %8; color: %3; border: 1px solid %9;"
      " margin: 0px; padding: 5px 10px; text-align: left;"
      " min-height: %6px; height: %6px; max-height: %7px; }"
      "QWidget#docksAndPanelsGridWidget QToolButton#DocksPanelFooterBtn:pressed {"
      " background-color: %10; color: %11; border: 1px solid %9;"
      " margin: 0px; padding: 5px 10px; text-align: left;"
      " min-height: %6px; height: %6px; max-height: %7px; }"
      "QWidget#docksAndPanelsGridWidget QToolButton#DocksPanelFooterBtn:focus {"
      " outline: none; border: 1.5px solid %9; }")
      .arg(pal.canvasHex, inactiveBg, pal.textHex, pal.borderHex, uiPt,
           QString::number(contentMinH), QString::number(contentMaxH), pal.hoverHex,
           pal.accentHex, checkedBg, checkedText, checkedHoverBg, pal.disabledBgHex,
           pal.disabledTextHex, footerBg);

  const bool themeChanged = (m_appliedStyleSheet != qss);
  if (themeChanged) {
    m_appliedStyleSheet = qss;
    setStyleSheet(qss);
    const QString headerStyle = QStringLiteral("color: %1;").arg(pal.mutedTextHex);
    QFont hdrFont = uiFont;
    hdrFont.setBold(true);
    hdrFont.setPointSizeF((std::max)(8.0, hdrFont.pointSizeF() - 0.5));
    hdrFont.setLetterSpacing(QFont::AbsoluteSpacing, 0.4);
    for (QLabel* hdr : std::as_const(m_columnHeaders)) {
      if (!hdr) continue;
      hdr->setFont(hdrFont);
      hdr->setStyleSheet(headerStyle);
    }
    if (m_footerDivider) {
      m_footerDivider->setStyleSheet(QStringLiteral("background: %1; border: none;").arg(pal.borderHex));
    }
  }

  for (const ButtonBinding& binding : std::as_const(m_bindings)) {
    if (binding.button && themeChanged) {
      binding.button->setMinimumHeight(btnHeight);
    }
    applyButtonVisualState(binding);
  }

  if (!themeChanged) return;

  const QColor footerIconCol(pal.textHex);
  const QFontMetrics fm(uiFont);
  for (const QPointer<QToolButton>& btn : std::as_const(m_footerButtons)) {
    if (!btn) continue;
    btn->setMinimumHeight(btnHeight);
    btn->setMinimumWidth((std::max)(160, fm.horizontalAdvance(btn->text()) + 48));
    btn->setFont(uiFont);
    if (QStyle* st = btn->style()) {
      st->unpolish(btn.data());
      st->polish(btn.data());
    }
    const QString kind = btn->property("gl_panel_icon_kind").toString();
    if (!kind.isEmpty()) {
      btn->setIcon(makeDockPanelIcon(kind, footerIconCol));
    }
  }
}

void DocksAndPanelsGridWidget::reloadStyle() {
  syncStatesAndTheme();
}

QVector<QToolButton*> DocksAndPanelsGridWidget::footerButtons() const {
  QVector<QToolButton*> result;
  result.reserve(m_footerButtons.size());
  for (const QPointer<QToolButton>& btn : m_footerButtons) {
    if (btn) result.append(btn.data());
  }
  return result;
}

QToolButton* DocksAndPanelsGridWidget::buttonForActionName(const QString& actionObjectName) const {
  for (const ButtonBinding& binding : std::as_const(m_bindings)) {
    if (binding.actionObjectName == actionObjectName) {
      return binding.button.data();
    }
  }
  return nullptr;
}

QToolButton* DocksAndPanelsGridWidget::footerButtonForActionName(const QString& actionObjectName) const {
  for (const QPointer<QToolButton>& btn : m_footerButtons) {
    if (btn && btn->property("actionObjectName").toString() == actionObjectName) {
      return btn.data();
    }
  }
  return nullptr;
}

}  // namespace gridlock::ui
