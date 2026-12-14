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

DocksAndPanelsGridWidget::DocksAndPanelsGridWidget(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("docksAndPanelsGridWidget"));
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(8, 8, 8, 8);
  root->setSpacing(6);

  m_columnsGrid = new QGridLayout();
  m_columnsGrid->setContentsMargins(0, 0, 0, 0);
  m_columnsGrid->setHorizontalSpacing(10);
  m_columnsGrid->setVerticalSpacing(2);
  root->addLayout(m_columnsGrid);

  m_footerDivider = new QFrame(this);
  m_footerDivider->setFrameShape(QFrame::HLine);
  m_footerDivider->setFrameShadow(QFrame::Plain);
  m_footerDivider->setFixedHeight(1);
  root->addWidget(m_footerDivider);

  m_footerLayout = new QHBoxLayout();
  m_footerLayout->setContentsMargins(0, 2, 0, 0);
  m_footerLayout->setSpacing(8);
  root->addLayout(m_footerLayout);
}

void DocksAndPanelsGridWidget::addColumn(const QString& title,
                                         const QVector<PanelItemSpec>& items) {
  const int col = m_nextColumn++;
  auto* colWidget = new QWidget(this);
  auto* colLayout = new QVBoxLayout(colWidget);
  colLayout->setContentsMargins(0, 0, 0, 0);
  colLayout->setSpacing(2);

  auto* header = new QLabel(title, colWidget);
  header->setObjectName(QStringLiteral("docksGridHeader_%1").arg(col));
  QFont hdrFont = core::ThemeManager::uiFont();
  hdrFont.setBold(true);
  hdrFont.setPointSizeF((std::max)(8.0, hdrFont.pointSizeF() - 0.5));
  header->setFont(hdrFont);
  header->setContentsMargins(6, 2, 6, 4);
  colLayout->addWidget(header);
  m_columnHeaders.append(header);

  const QFontMetrics fm(core::ThemeManager::uiFont());
  const int btnHeight = (std::max)(26, fm.height() + 10);
  const int minBtnWidth = (std::max)(178, fm.horizontalAdvance(QStringLiteral("Collective Alignment")) + 44);

  for (const PanelItemSpec& spec : items) {
    auto* btn = new QToolButton(colWidget);
    btn->setObjectName(QStringLiteral("panelBtn_") + spec.actionObjectName);
    btn->setText(spec.label);
    btn->setToolTip(spec.tooltip);
    btn->setCheckable(true);
    btn->setChecked(spec.action ? spec.action->isChecked() : false);
    btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    btn->setIconSize(QSize(16, 16));
    btn->setAutoRaise(true);
    btn->setFocusPolicy(Qt::StrongFocus);
    btn->setMinimumHeight(btnHeight);
    btn->setMinimumWidth(minBtnWidth);
    btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    const QPointer<QAction> actGuard(spec.action);
    connect(btn, &QToolButton::clicked, this, [this, actGuard](bool) {
      if (actGuard) {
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
}

void DocksAndPanelsGridWidget::setFooterActions(QAction* showActiveAction,
                                                QAction* resetLayoutAction) {
  auto addFooterBtn = [this](QAction* act, const QString& iconKind) {
    if (!act) return;
    auto* btn = new QToolButton(this);
    btn->setObjectName(QStringLiteral("panelFooterBtn_") + act->objectName());
    btn->setText(act->text());
    btn->setToolTip(act->toolTip());
    btn->setProperty("gl_panel_icon_kind", iconKind);
    btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    btn->setIconSize(QSize(15, 15));
    btn->setAutoRaise(true);
    btn->setFocusPolicy(Qt::StrongFocus);
    const QFontMetrics fm(core::ThemeManager::uiFont());
    btn->setMinimumHeight((std::max)(26, fm.height() + 8));
    const QPointer<QAction> actGuard(act);
    connect(btn, &QToolButton::clicked, this, [this, actGuard]() {
      if (actGuard) actGuard->trigger();
      syncStatesAndTheme();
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

void DocksAndPanelsGridWidget::applyButtonVisualState(const ButtonBinding& binding) const {
  if (!binding.button) return;
  const bool active = binding.action ? binding.action->isChecked() : binding.button->isChecked();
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
  const QColor iconCol(active ? pal.textHex : pal.mutedTextHex);
  if (!binding.iconKind.isEmpty()) {
    binding.button->setIcon(makeDockPanelIcon(binding.iconKind, iconCol));
  }
}

void DocksAndPanelsGridWidget::syncStatesAndTheme() {
  const auto pal = core::ThemeManager::activePalette();
  const QString checkedBg = pal.isDark ? QStringLiteral("rgba(122, 162, 247, 0.22)")
                                       : QStringLiteral("rgba(37, 99, 235, 0.14)");
  const QString checkedBorder = pal.accentHex;
  setStyleSheet(QStringLiteral(
                    "QWidget#docksAndPanelsGridWidget { background: %1; }"
                    "QWidget#docksAndPanelsGridWidget QToolButton { background: transparent; color: %2; "
                    "border: 1px solid transparent; border-radius: 4px; padding: 4px 8px; text-align: left; "
                    "font-weight: 400; min-height: 0px; max-height: 48px; }"
                    "QWidget#docksAndPanelsGridWidget QToolButton:hover { background: %3; color: %4; "
                    "border: 1px solid %5; }"
                    "QWidget#docksAndPanelsGridWidget QToolButton[panelActive=\"true\"], "
                    "QWidget#docksAndPanelsGridWidget QToolButton:checked { background: %6; color: %4; "
                    "border: 1px solid %7; font-weight: 700; }"
                    "QWidget#docksAndPanelsGridWidget QToolButton[panelActive=\"true\"]:hover, "
                    "QWidget#docksAndPanelsGridWidget QToolButton:checked:hover { background: %6; "
                    "border: 1px solid %7; font-weight: 700; }")
                    .arg(pal.surfaceHex, pal.mutedTextHex, pal.hoverHex, pal.textHex,
                         pal.borderHex, checkedBg, checkedBorder));

  const QString headerStyle =
      QStringLiteral("color: %1; letter-spacing: 0.4px; text-transform: uppercase;")
          .arg(pal.mutedTextHex);
  for (QLabel* hdr : std::as_const(m_columnHeaders)) {
    if (hdr) hdr->setStyleSheet(headerStyle);
  }
  if (m_footerDivider) {
    m_footerDivider->setStyleSheet(QStringLiteral("background: %1; border: none;").arg(pal.borderHex));
  }

  for (const ButtonBinding& binding : std::as_const(m_bindings)) {
    applyButtonVisualState(binding);
  }

  const QColor footerIconCol(pal.textHex);
  for (const QPointer<QToolButton>& btn : std::as_const(m_footerButtons)) {
    if (!btn) continue;
    const QString kind = btn->property("gl_panel_icon_kind").toString();
    if (!kind.isEmpty()) {
      btn->setIcon(makeDockPanelIcon(kind, footerIconCol));
    }
  }
}

QToolButton* DocksAndPanelsGridWidget::buttonForActionName(const QString& actionObjectName) const {
  for (const ButtonBinding& binding : std::as_const(m_bindings)) {
    if (binding.actionObjectName == actionObjectName) {
      return binding.button.data();
    }
  }
  return nullptr;
}

}  // namespace gridlock::ui
