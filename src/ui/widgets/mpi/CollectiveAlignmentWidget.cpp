/**
 * @file CollectiveAlignmentWidget.cpp
 * @brief Implementation of the 4-column MPI Collective Alignment Matrix, semantic validation banner,
 *        and `"Jump to Late Rank"` skew action.
 */

#include "CollectiveAlignmentWidget.hpp"
#include "core/managers/ThemeManager.hpp"

#include <QAbstractItemView>
#include <QBrush>
#include <QColor>
#include <QFontMetrics>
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

  m_banner = new QWidget(this);
  m_banner->setObjectName(QStringLiteral("collectiveAlignmentBanner"));
  auto* bannerLay = new QHBoxLayout(m_banner);
  bannerLay->setContentsMargins(6, 2, 6, 2);
  bannerLay->setSpacing(6);
  m_summaryLabel = new QLabel(tr("COLLECTIVE ALIGNMENT: IDLE"), m_banner);
  m_summaryLabel->setObjectName(QStringLiteral("collectiveAlignmentSummaryLabel"));
  bannerLay->addWidget(m_summaryLabel);
  bannerLay->addStretch(1);

  m_jumpLateRankBtn = new QPushButton(tr("Jump to Late Rank"), m_banner);
  m_jumpLateRankBtn->setObjectName(QStringLiteral("collectiveJumpLateRankBtn"));
  m_jumpLateRankBtn->setEnabled(false);
  m_jumpLateRankBtn->setToolTip(tr("Focus the latest-arriving or straggler rank in the collective"));
  bannerLay->addWidget(m_jumpLateRankBtn);
  root->addWidget(m_banner);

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

  m_semanticList = new QListWidget(this);
  m_semanticList->setObjectName(QStringLiteral("collectiveSemanticFindingsList"));
  m_semanticList->setFrameShape(QFrame::NoFrame);
  m_semanticList->setMaximumHeight(68);
  m_semanticList->setVisible(false);
  root->addWidget(m_semanticList);

  connect(m_table, &QTableWidget::cellActivated, this, [this](int row, int) {
    if (row < 0 || row >= m_cachedGroups.size()) return;
    const auto& g = m_cachedGroups.at(row);
    const int repRank = g.ranks.isEmpty() ? 0 : g.ranks.first();
    emit jumpToCallerRequested(repRank, g.callerFile, g.callerLine);
  });

  connect(m_jumpLateRankBtn, &QPushButton::clicked, this, [this]() {
    const auto late = effectiveLateRank();
    if (!late.has_value() || late->rank < 0) return;
    emit jumpToLateRankRequested(late->rank, late->callsiteFile, late->callsiteLine);
    emit jumpToCallerRequested(late->rank, late->callsiteFile, late->callsiteLine);
  });

  connect(m_semanticList, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
    if (!item) return;
    const int rank = item->data(Qt::UserRole).toInt();
    const QString file = item->data(Qt::UserRole + 1).toString();
    const int line = item->data(Qt::UserRole + 2).toInt();
    if (rank >= 0) emit jumpToCallerRequested(rank, file, line);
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

  refreshSummaryAndLateButton();
  reloadStyle();
}

void CollectiveAlignmentWidget::updateSemanticValidation(
    const QVector<gridlock::core::mpi::MpiCollectiveSemanticFinding>& findings,
    const std::optional<gridlock::core::mpi::MpiLateRankInfo>& lateRank) {
  m_semanticFindings = findings;
  m_lateRank = lateRank;
  if (m_semanticList) {
    m_semanticList->clear();
    for (const auto& f : std::as_const(m_semanticFindings)) {
      const QString prefix = f.isError ? QStringLiteral("[ERR]") : QStringLiteral("[SKEW]");
      auto* item = new QListWidgetItem(
          QStringLiteral("%1 %2 — %3")
              .arg(prefix)
              .arg(gridlock::core::mpi::MpiCollectiveValidator::issueKindLabel(f.kind))
              .arg(f.summary));
      item->setToolTip(f.detail);
      item->setData(Qt::UserRole, f.involvedRanks.isEmpty() ? -1 : f.involvedRanks.first());
      item->setData(Qt::UserRole + 1, QString());
      item->setData(Qt::UserRole + 2, 0);
      item->setData(Qt::UserRole + 3, f.isError);
      m_semanticList->addItem(item);
    }
    m_semanticList->setVisible(!m_semanticFindings.isEmpty());
  }
  refreshSummaryAndLateButton();
  reloadStyle();
}

void CollectiveAlignmentWidget::clearMatrix() {
  m_cachedGroups.clear();
  m_semanticFindings.clear();
  m_lateRank = std::nullopt;
  m_hasMismatch = false;
  m_table->setRowCount(0);
  if (m_semanticList) {
    m_semanticList->clear();
    m_semanticList->setVisible(false);
  }
  refreshSummaryAndLateButton();
  reloadStyle();
}

int CollectiveAlignmentWidget::groupRowCount() const {
  return m_table ? m_table->rowCount() : 0;
}

int CollectiveAlignmentWidget::semanticFindingCount() const {
  return m_semanticList ? m_semanticList->count() : 0;
}

int CollectiveAlignmentWidget::lateRankId() const noexcept {
  if (m_lateRank.has_value() && m_lateRank->rank >= 0) return m_lateRank->rank;
  bool anyInCollective = false;
  for (const auto& g : m_cachedGroups) {
    if (!g.collective.isEmpty() && g.collective.startsWith(QLatin1String("MPI_"))) {
      anyInCollective = true;
      break;
    }
  }
  if (anyInCollective) {
    for (const auto& g : m_cachedGroups) {
      if ((g.collective.isEmpty() || !g.collective.startsWith(QLatin1String("MPI_"))) && !g.ranks.isEmpty()) {
        return g.ranks.at(0);
      }
    }
  }
  return -1;
}

std::optional<gridlock::core::mpi::MpiLateRankInfo> CollectiveAlignmentWidget::effectiveLateRank() const {
  if (m_lateRank.has_value() && m_lateRank->rank >= 0) return m_lateRank;
  // Fallback: if some ranks are waiting in an MPI_* collective while another group is in user code,
  // treat the user-code group's first rank as the straggler/late rank.
  bool anyInCollective = false;
  for (const auto& g : m_cachedGroups) {
    if (!g.collective.isEmpty() && g.collective.startsWith(QLatin1String("MPI_"))) {
      anyInCollective = true;
      break;
    }
  }
  if (anyInCollective) {
    for (const auto& g : m_cachedGroups) {
      if ((g.collective.isEmpty() || !g.collective.startsWith(QLatin1String("MPI_"))) && !g.ranks.isEmpty()) {
        gridlock::core::mpi::MpiLateRankInfo info;
        info.rank = g.ranks.first();
        info.callsiteFile = g.callerFile;
        info.callsiteLine = g.callerLine;
        info.primitive = QStringLiteral("User Code");
        return info;
      }
    }
  }
  return std::nullopt;
}

void CollectiveAlignmentWidget::refreshSummaryAndLateButton() {
  int semanticErrors = 0;
  for (const auto& f : std::as_const(m_semanticFindings)) {
    if (f.isError) ++semanticErrors;
  }

  if (m_summaryLabel) {
    if (semanticErrors > 0) {
      m_summaryLabel->setText(
          tr("COLLECTIVE ALIGNMENT: %1 SEMANTIC ERROR(S)").arg(semanticErrors));
    } else if (m_cachedGroups.isEmpty() && m_semanticFindings.isEmpty()) {
      m_summaryLabel->setText(tr("COLLECTIVE ALIGNMENT: IDLE"));
    } else if (m_hasMismatch) {
      m_summaryLabel->setText(
          tr("COLLECTIVE ALIGNMENT: MISMATCH DETECTED (%1 GROUPS)").arg(m_cachedGroups.size()));
    } else if (!m_semanticFindings.isEmpty()) {
      m_summaryLabel->setText(
          tr("COLLECTIVE ALIGNMENT: ARRIVAL SKEW (%1 WARNING)").arg(m_semanticFindings.size()));
    } else {
      m_summaryLabel->setText(
          tr("COLLECTIVE ALIGNMENT: ALIGNED (%1 GROUP)").arg(m_cachedGroups.size()));
    }
  }

  if (m_jumpLateRankBtn) {
    const auto late = effectiveLateRank();
    const bool hasLate = late.has_value() && late->rank >= 0;
    m_jumpLateRankBtn->setEnabled(hasLate);
    if (hasLate && late->skewMs > 0.0) {
      m_jumpLateRankBtn->setText(
          tr("Jump to Late Rank (R%1 +%2 ms)").arg(late->rank).arg(late->skewMs, 0, 'f', 1));
    } else if (hasLate) {
      m_jumpLateRankBtn->setText(tr("Jump to Late Rank (R%1)").arg(late->rank));
    } else {
      m_jumpLateRankBtn->setText(tr("Jump to Late Rank"));
    }
  }
}

void CollectiveAlignmentWidget::reloadStyle() {
  const auto pal = gridlock::core::ThemeManager::activePalette();
  const QFont uiF = gridlock::core::ThemeManager::uiFont();
  const int ctrlH = (std::max)(22, QFontMetrics(uiF).height() + 6);
  const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
  const QString uiPt = QString::number(uiF.pointSizeF(), 'g', 4);

  bool hasSemanticError = false;
  for (const auto& f : std::as_const(m_semanticFindings)) {
    if (f.isError) {
      hasSemanticError = true;
      break;
    }
  }
  const QString statusColor =
      (m_hasMismatch || hasSemanticError)
          ? pal.errorHex
          : (!m_semanticFindings.isEmpty()
                 ? pal.warningHex
                 : (m_cachedGroups.isEmpty() ? pal.mutedTextHex : pal.successHex));

  if (m_banner) m_banner->setMinimumHeight(ctrlH + 4);
  if (m_summaryLabel) {
    m_summaryLabel->setStyleSheet(
        QStringLiteral("color: %1; font-family: %2; font-weight: bold; font-size: %3pt;")
            .arg(statusColor, uiStack, uiPt));
  }
  if (m_jumpLateRankBtn) {
    m_jumpLateRankBtn->setMinimumHeight(ctrlH);
    m_jumpLateRankBtn->setStyleSheet(
        QStringLiteral(
            "QPushButton#collectiveJumpLateRankBtn { background-color: %1; color: %2; "
            "border: 1px solid %3; border-radius: 2px; padding: 1px 8px; "
            "font-family: %4; font-size: %5pt; font-weight: 600; }"
            "QPushButton#collectiveJumpLateRankBtn:disabled { color: %6; border-color: %7; }")
            .arg(pal.warningBgHex, pal.warningHex, pal.warningHex, uiStack, uiPt,
                 pal.mutedTextHex, pal.borderHex));
  }
  if (!m_table) return;
  m_table->verticalHeader()->setDefaultSectionSize(ctrlH);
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

  if (m_semanticList) {
    m_semanticList->setMaximumHeight((std::max)(64, ctrlH * 3 + 8));
    m_semanticList->setStyleSheet(
        QStringLiteral(
            "QListWidget#collectiveSemanticFindingsList { background-color: %1; color: %2; "
            "border-top: 1px solid %3; font-family: %4; font-size: %5pt; padding: 2px 6px; }")
            .arg(pal.canvasHex, pal.textHex, pal.borderHex, uiStack, uiPt));
    for (int i = 0; i < m_semanticList->count(); ++i) {
      if (auto* item = m_semanticList->item(i)) {
        const bool isErr = item->data(Qt::UserRole + 3).toBool();
        item->setForeground(QBrush(isErr ? errFg : warnFg));
        item->setBackground(QBrush(isErr ? errBg : warnBg));
      }
    }
  }
}

}  // namespace gridlock::ui
