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

  connect(m_table, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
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

  const auto& tm = gridlock::core::ThemeManager::instance();
  const auto pal = tm.paletteForTheme(tm.activeThemeId());
  const QColor crimsonFg = pal.isDark ? QColor(QStringLiteral("#f87171")) : QColor(QStringLiteral("#b91c1c"));
  const QColor amberFg = pal.isDark ? QColor(QStringLiteral("#fbbf24")) : QColor(QStringLiteral("#b45309"));
  const QColor okFg = pal.isDark ? QColor(QStringLiteral("#34d399")) : QColor(QStringLiteral("#15803d"));
  const QColor mismatchBg = pal.isDark ? QColor(244, 71, 71, 42) : QColor(254, 226, 226);
  const QColor warnBg = pal.isDark ? QColor(245, 158, 11, 38) : QColor(254, 243, 199);

  for (int i = 0; i < groups.size(); ++i) {
    const auto& g = groups.at(i);
    auto makeCell = [&](const QString& text) {
      auto* item = new QTableWidgetItem(text);
      if (g.isMismatch) {
        const bool isCollectiveGroup = !g.collective.isEmpty() && g.collective.startsWith(QLatin1String("MPI_"));
        item->setBackground(QBrush(isCollectiveGroup ? mismatchBg : warnBg));
        item->setForeground(QBrush(isCollectiveGroup ? crimsonFg : amberFg));
      } else {
        item->setForeground(QBrush(QColor(pal.textHex)));
      }
      return item;
    };
    auto* locItem = makeCell(g.callerLocation);
    auto* collItem = makeCell(g.collective.isEmpty() ? tr("(User Code)") : g.collective);
    auto* ranksItem = makeCell(g.rankSetLabel);
    auto* statusItem = makeCell(g.status);
    if (!g.isMismatch) statusItem->setForeground(QBrush(okFg));
    m_table->setItem(i, 0, locItem);
    m_table->setItem(i, 1, collItem);
    m_table->setItem(i, 2, ranksItem);
    m_table->setItem(i, 3, statusItem);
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
  const auto& tm = gridlock::core::ThemeManager::instance();
  const auto pal = tm.paletteForTheme(tm.activeThemeId());
  const QString statusColor = m_hasMismatch ? pal.errorHex : pal.successHex;
  if (m_summaryLabel) {
    m_summaryLabel->setStyleSheet(
        QStringLiteral("color: %1; font-weight: bold; font-size: 8.5pt;").arg(statusColor));
  }
}

}  // namespace gridlock::ui
