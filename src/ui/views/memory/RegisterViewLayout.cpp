/**
 * @file RegisterViewLayout.cpp
 * @brief Responsive sizing, collapsible ABI splitter geometry, scrollable column widths,
 *        font-scaled control metrics, and ThemeManager palette synchronization for RegisterView.
 */

#include "RegisterView.hpp"

#include "../../../core/managers/ThemeManager.hpp"

#include <QCheckBox>
#include <QColor>
#include <QEvent>
#include <QFontMetrics>
#include <QHeaderView>
#include <QPalette>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTabBar>
#include <algorithm>

namespace gridlock::ui {

QSize RegisterView::minimumSizeHint() const {
  const int rowH = (std::max)(20, fontMetrics().height() + 6);
  return QSize(180, (std::max)(180, rowH * 7));
}

QSize RegisterView::sizeHint() const {
  return QSize(360, 440);
}

void RegisterView::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  if (m_abiSection && m_abiSection->isVisible() && !m_abiUserToggled) {
    setAbiTableExpanded(m_abiHighlighted || height() >= 440, false);
  } else {
    updateResponsiveLayout();
  }
  updateResponsiveColumnWidths();
}

void RegisterView::changeEvent(QEvent* event) {
  QWidget::changeEvent(event);
  if (event && (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange)) {
    applyResponsiveControlMetrics();
    updateResponsiveLayout();
    updateResponsiveColumnWidths();
  }
}

void RegisterView::setAbiTableExpanded(bool expanded, bool fromUser) {
  if (fromUser) m_abiUserToggled = true;
  m_abiExpanded = expanded;
  if (m_abiToggleBtn) {
    const QSignalBlocker blocker(m_abiToggleBtn);
    m_abiToggleBtn->setChecked(expanded);
    m_abiToggleBtn->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
  }
  if (m_abiTable) m_abiTable->setVisible(expanded);
  updateResponsiveLayout();
}

void RegisterView::applyResponsiveControlMetrics() {
  const QFontMetrics uiFm(font());
  const int ctrlH = (std::max)(22, uiFm.height() + 4);
  for (QComboBox* cb : {m_laneFormatCombo, m_opmaskCombo}) {
    if (!cb) continue;
    cb->setMinimumHeight(ctrlH);
    cb->setMaximumHeight(QWIDGETSIZE_MAX);
  }
  if (m_castTypeBtn) {
    m_castTypeBtn->setMinimumHeight(ctrlH);
    m_castTypeBtn->setMaximumHeight(QWIDGETSIZE_MAX);
  }
  if (m_abiToggleBtn) {
    const int btnSz = (std::max)(18, uiFm.height() + 2);
    m_abiToggleBtn->setMinimumSize(btnSz, btnSz);
    m_abiToggleBtn->setMaximumSize(btnSz + 6, btnSz + 6);
  }
  if (m_searchEdit) {
    m_searchEdit->setMinimumHeight(ctrlH);
    m_searchEdit->setMinimumWidth((std::max)(80, uiFm.horizontalAdvance(QStringLiteral("Filter...")) + 24));
  }
  const int rowH = (std::max)(20, (std::max)(uiFm.height(), QFontMetrics(core::ThemeManager::codeFont()).height()) + 6);
  if (m_table) m_table->verticalHeader()->setDefaultSectionSize(rowH);
  if (m_abiTable) m_abiTable->verticalHeader()->setDefaultSectionSize(rowH);
  if (m_tree) {
    m_tree->header()->setMinimumSectionSize(
        (std::max)(48, QFontMetrics(m_tree->font()).horizontalAdvance(QStringLiteral("xmm0")) + 24));
    m_tree->setMinimumHeight((std::max)(72, rowH * 3));
  }
  if (m_viewTabs) m_viewTabs->setMinimumHeight((std::max)(96, rowH * 4));
}

void RegisterView::updateResponsiveLayout() {
  if (m_ftzDazBanner) {
    const bool tall = (height() == 0 || height() >= 420);
    if (m_ftzDazBanner->wordWrap() != tall) {
      m_ftzDazBanner->setWordWrap(tall);
    }
    const int bannerSingleH = (std::max)(20, fontMetrics().height() + 4);
    m_ftzDazBanner->setMaximumHeight(tall ? QWIDGETSIZE_MAX : bannerSingleH);
  }
  const bool narrow = (width() > 0 && width() < 380);
  const bool compactAbi = (width() > 0 && width() < 440);
  if (m_archBadgeLabel) {
    const auto activeArch = effectiveArchitecture();
    const QString archLbl = (activeArch == core::hpc::CpuArch::Unknown)
                                ? QStringLiteral("-")
                                : core::hpc::RegisterCatalog::architectureLabel(activeArch);
    m_archBadgeLabel->setText(narrow ? archLbl : QStringLiteral("ARCH: %1").arg(archLbl));
    m_archBadgeLabel->setToolTip(tr("Target CPU architecture: %1").arg(archLbl));
  }
  if (m_abiHeaderLabel) {
    if (m_abiHighlighted) {
      m_abiHeaderLabel->setText(
          compactAbi ? tr("ABI Args (Stripped)") : tr("ABI Entry Arguments (SysV AMD64 - Stripped Frame)"));
    } else {
      m_abiHeaderLabel->setText(compactAbi ? tr("ABI Args (SysV)") : tr("ABI Entry Arguments (SysV AMD64)"));
    }
    m_abiHeaderLabel->setToolTip(m_abiHighlighted ? tr("ABI Entry Arguments (SysV AMD64 - Stripped Frame)")
                                                  : tr("ABI Entry Arguments (SysV AMD64)"));
  }
  if (m_castTypeBtn) {
    m_castTypeBtn->setText(compactAbi ? tr("Cast...") : tr("Cast Address as Type..."));
    m_castTypeBtn->setToolTip(tr("Cast Address as Type..."));
  }
  if (!m_abiSection || !m_contentSplitter || !m_viewTabs) return;
  if (!m_abiSection->isVisible()) return;
  const int availW = (std::max)(140, width() - 8);
  const int hdrH = m_abiHeaderBar ? (std::max)(22, m_abiHeaderBar->heightForWidth(availW)) : 22;
  if (!m_abiExpanded) {
    const int collapsedH = hdrH + 4;
    m_abiSection->setMinimumHeight(collapsedH);
    m_abiSection->setMaximumHeight(collapsedH);
    if (m_contentSplitter->height() > collapsedH) {
      m_contentSplitter->setSizes({collapsedH, (std::max)(1, m_contentSplitter->height() - collapsedH)});
    }
    return;
  }
  const int rowH = m_abiTable ? (std::max)(20, m_abiTable->verticalHeader()->defaultSectionSize()) : 22;
  const int tblHdrH = (m_abiTable && m_abiTable->horizontalHeader())
                          ? (std::max)(20, m_abiTable->horizontalHeader()->sizeHint().height())
                          : 22;
  const int rows = m_abiTable ? (std::max)(1, m_abiTable->rowCount()) : 1;
  const int desiredH = hdrH + tblHdrH + rows * rowH + 8;
  const int splitH = (std::max)(m_contentSplitter->height(), 180);
  const int tabBarH = (m_viewTabs->tabBar() && m_viewTabs->tabBar()->sizeHint().height() > 0)
                          ? m_viewTabs->tabBar()->sizeHint().height()
                          : 24;
  const int treeHdrH = (m_tree && m_tree->header() && m_tree->header()->sizeHint().height() > 0)
                           ? m_tree->header()->sizeHint().height()
                           : 22;
  const int treeRowH = m_tree ? (std::max)(18, m_tree->fontMetrics().height()) : 18;
  const int minTabsH = tabBarH + treeHdrH + treeRowH * 3 + 18;
  const int maxForViewport = (std::max)(hdrH + 4, splitH - minTabsH - m_contentSplitter->handleWidth());
  const int maxShareH = (std::min)(maxForViewport, (std::max)(hdrH + tblHdrH + rowH, splitH * 30 / 100));
  const int targetAbiH = (std::min)(desiredH, (std::min)(148, maxShareH));
  m_abiSection->setMinimumHeight((std::min)(hdrH + tblHdrH + rowH, maxForViewport));
  m_abiSection->setMaximumHeight(QWIDGETSIZE_MAX);
  m_contentSplitter->setSizes({targetAbiH, (std::max)(1, splitH - targetAbiH)});
}

void RegisterView::updateResponsiveColumnWidths() {
  if (m_adjustingColumns) return;
  m_adjustingColumns = true;
  if (m_tree) {
    const QFontMetrics fm(m_tree->font());
    const int vpW = (m_tree->viewport() && m_tree->viewport()->width() > 0)
                        ? m_tree->viewport()->width()
                        : (std::max)(180, width() - 16);
    const int indentPad = m_tree->indentation() * 2 + 24;
    const int minCol0 = fm.horizontalAdvance(QStringLiteral("[15] (f32)")) + indentPad;
    const int idealCol0 = fm.horizontalAdvance(m_widestTreeCol0Text) + indentPad;
    const int col0W = m_userResizedTreeCol0
                          ? (std::max)(minCol0, m_tree->columnWidth(0))
                          : std::clamp(idealCol0, minCol0, (std::max)(minCol0, vpW * 45 / 100));
    const int minCol1 = fm.horizontalAdvance(QStringLiteral("0x0000000000000000")) + 24;
    const int idealCol1 = fm.horizontalAdvance(m_widestTreeCol1Text) + 28;
    const int col1W = (std::max)({minCol1, idealCol1, (std::max)(0, vpW - col0W)});
    if (!m_userResizedTreeCol0) m_tree->setColumnWidth(0, col0W);
    m_tree->setColumnWidth(1, col1W);
  }
  if (m_table) {
    const QFontMetrics fm(m_table->font());
    const int vpW = (m_table->viewport() && m_table->viewport()->width() > 0)
                        ? m_table->viewport()->width()
                        : (std::max)(180, width() - 16);
    const int minCol0 = fm.horizontalAdvance(QStringLiteral("eflags")) + 20;
    const int idealCol0 = fm.horizontalAdvance(m_widestTableCol0Text) + 20;
    const int col0W = m_userResizedTableCol0
                          ? (std::max)(minCol0, m_table->columnWidth(0))
                          : std::clamp(idealCol0, minCol0, (std::max)(minCol0, vpW * 38 / 100));
    const int minCol1 = fm.horizontalAdvance(QStringLiteral("0x0000000000000000")) + 24;
    const int idealCol1 = fm.horizontalAdvance(m_widestTableCol1Text) + 28;
    const int col1W = (std::max)({minCol1, idealCol1, (std::max)(0, vpW - col0W)});
    if (!m_userResizedTableCol0) m_table->setColumnWidth(0, col0W);
    m_table->setColumnWidth(1, col1W);
  }
  m_adjustingColumns = false;
}

void RegisterView::syncRegisterChromeTheme() {
  auto& tm = core::managers::ThemeManager::instance();
  const auto pal = tm.paletteForTheme(tm.activeThemeId());
  if (m_searchEdit) {
    m_searchEdit->setStyleSheet(QStringLiteral(
        "QLineEdit { background-color: %1; color: %2; border: 1px solid %3; padding: 1px 6px; } "
        "QLineEdit:focus { border: 1.5px solid %4; }")
                                    .arg(pal.headerHex, pal.textHex, pal.borderHex, pal.accentHex));
  }
  const QString focusRingQss = QStringLiteral(
      "QComboBox:focus, QPushButton:focus, QToolButton:focus, QCheckBox:focus { "
      "outline: none; border: 1.5px solid %1; border-radius: 3px; }")
                                   .arg(pal.accentHex);
  for (QWidget* w : {static_cast<QWidget*>(m_laneFormatCombo), static_cast<QWidget*>(m_opmaskCombo),
                     static_cast<QWidget*>(m_castTypeBtn), static_cast<QWidget*>(m_abiToggleBtn),
                     static_cast<QWidget*>(m_trapInvalidCheck), static_cast<QWidget*>(m_trapDivZeroCheck),
                     static_cast<QWidget*>(m_trapOverflowCheck), static_cast<QWidget*>(m_trapUnderflowCheck)}) {
    if (w) w->setStyleSheet(focusRingQss);
  }
  auto applyCanvasPal = [&](QWidget* w) {
    if (!w) return;
    QPalette p = w->palette();
    p.setColor(QPalette::Base, QColor(pal.canvasHex));
    p.setColor(QPalette::Text, QColor(pal.textHex));
    w->setPalette(p);
  };
  applyCanvasPal(m_table);
  applyCanvasPal(m_tree);
  applyCanvasPal(m_abiTable);
  refreshFtzDazAuditBanner();
}

}  // namespace gridlock::ui
