/**
 * @file CollectiveAlignmentWidget.cpp
 * @brief Implementation of the 4-column MPI Collective Alignment Matrix widget.
 */

#include "CollectiveAlignmentWidget.hpp"

#include "../../../core/managers/ThemeManager.hpp"

#include <QAbstractItemView>
#include <QBrush>
#include <QColor>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QVBoxLayout>
#include <algorithm>

namespace gridlock::ui {

CollectiveAlignmentWidget::CollectiveAlignmentWidget(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("collectiveAlignmentWidget"));
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(0);

  auto* banner = new QWidget(this);
  banner->setObjectName(QStringLiteral("collectiveAlignmentBanner"));
  banner->setFixedHeight(22);
  auto* bannerLay = new QHBoxLayout(banner);
  bannerLay->setContentsMargins(6, 1, 6, 1);
  bannerLay->setSpacing(6);
  m_summaryLabel = new QLabel(tr("COLLECTIVE ALIGNMENT: IDLE"), banner);
  m_summaryLabel->setObjectName(QStringLiteral("collectiveAlignmentSummaryLabel"));
  bannerLay->addWidget(m_summaryLabel);
  bannerLay->addStretch(1);
  root->addWidget(banner);

  m_table = new QTableWidget(0, 4, this);
  m_table->setObjectName(QStringLiteral("collectiveAlignmentTable"));
  m_table->setFrameShape(QFrame::NoFrame);
  m_table->setAlternatingRowColors(true);
  m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_table->setSelectionMode(QAbstractItemView::SingleSelection);
  m_table->verticalHeader()->setVisible(false);
  m_table->verticalHeader()->setDefaultSectionSize(22);
  m_table->setHorizontalHeaderLabels({
      tr("CALLER LOCATION"),
      tr("MPI COLLECTIVE"),
      tr("RANK SET"),
      tr("STATUS"),
  });
  m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
  m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  m_table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
  m_table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
  root->addWidget(m_table, 1);

  connect(m_table, &QTableWidget::cellActivated, this, [this](int row, int) {
    if (row < 0 || row >= m_cachedGroups.size()) return;
    const auto& g = m_cachedGroups.at(row);
    const int repRank = g.ranks.isEmpty() ? 0 : g.ranks.first();
    emit jumpToCallerRequested(repRank, g.callerFile, g.callerLine);
  });

  reloadStyle();
}

void CollectiveAlignmentWidget::updateGroups(
    const QVector<gridlock::core::CollectiveAlignmentGroup>& groups, bool hasMismatch) {
  m_cachedGroups = groups;
  m_hasMismatch = hasMismatch;
  m_table->setRowCount(groups.size());

  for (int i = 0; i < groups.size(); ++i) {
    const auto& g = groups.at(i);
    m_table->setItem(i, 0, new QTableWidgetItem(g.callerLocation));
    m_table->setItem(i, 1, new QTableWidgetItem(g.collective.isEmpty() ? tr("(User Code)") : g.collective));
    m_table->setItem(i, 2, new QTableWidgetItem(g.rankSetLabel));
    m_table->setItem(i, 3, new QTableWidgetItem(g.status));
  }

  if (groups.isEmpty()) {
    m_summaryLabel->setText(tr("COLLECTIVE ALIGNMENT: IDLE"));
  } else if (hasMismatch) {
    m_summaryLabel->setText(tr("COLLECTIVE ALIGNMENT: MISMATCH DETECTED (%1 GROUPS)").arg(groups.size()));
  } else {
    m_summaryLabel->setText(tr("COLLECTIVE ALIGNMENT: ALIGNED (%1 GROUP)").arg(groups.size()));
  }
  reloadStyle();
}

void CollectiveAlignmentWidget::clearMatrix() {
  m_cachedGroups.clear();
  m_hasMismatch = false;
  m_table->setRowCount(0);
  m_summaryLabel->setText(tr("COLLECTIVE ALIGNMENT: IDLE"));
  reloadStyle();
}

int CollectiveAlignmentWidget::groupRowCount() const {
  return m_table ? m_table->rowCount() : 0;
}

void CollectiveAlignmentWidget::reloadStyle() {
  const auto pal = gridlock::core::ThemeManager::activePalette();
  const QFont uiF = gridlock::core::ThemeManager::uiFont();
  const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
  const QString uiPt = QString::number(uiF.pointSizeF(), 'g', 4);
  const QString statusColor =
      m_cachedGroups.isEmpty() ? pal.mutedTextHex : (m_hasMismatch ? pal.errorHex : pal.successHex);
  if (m_summaryLabel) {
    m_summaryLabel->setStyleSheet(
        QStringLiteral("color: %1; font-family: %2; font-weight: bold; font-size: %3pt;")
            .arg(statusColor, uiStack, uiPt));
  }
  if (!m_table) return;
  m_table->setStyleSheet(QStringLiteral(
      "QTableWidget#collectiveAlignmentTable { background-color: %1; alternate-background-color: %2; "
      "color: %3; gridline-color: %4; border: none; font-family: %7; font-size: %8pt; }"
      "QTableWidget#collectiveAlignmentTable::item:selected { background-color: %5; color: %6; }"
      "QTableWidget#collectiveAlignmentTable QHeaderView::section { background-color: %9; color: %3; "
      "border: 1px solid %4; padding: 2px 6px; font-family: %7; font-size: %8pt; font-weight: 600; }")
                             .arg(pal.canvasHex, pal.altRowHex, pal.textHex, pal.borderHex,
                                  pal.selectionBgHex, pal.selectionTextHex, uiStack, uiPt, pal.headerHex));

  const QColor errFg(pal.errorHex);
  const QColor errBg(pal.errorBgHex);
  const QColor warnFg(pal.warningHex);
  const QColor warnBg(pal.warningBgHex);
  const QColor okFg(pal.successHex);
  const QColor textFg(pal.textHex);
  const int rows = (std::min)(m_table->rowCount(), static_cast<int>(m_cachedGroups.size()));
  for (int i = 0; i < rows; ++i) {
    const auto& g = m_cachedGroups.at(i);
    const bool isCollectiveGroup = !g.collective.isEmpty() && g.collective.startsWith(QLatin1String("MPI_"));
    for (int c = 0; c < m_table->columnCount(); ++c) {
      QTableWidgetItem* it = m_table->item(i, c);
      if (!it) continue;
      if (g.isMismatch) {
        it->setBackground(QBrush(isCollectiveGroup ? errBg : warnBg));
        it->setForeground(QBrush(isCollectiveGroup ? errFg : warnFg));
      } else {
        it->setBackground(QBrush());
        it->setForeground(QBrush(c == 3 ? okFg : textFg));
      }
    }
  }
}

}  // namespace gridlock::ui
