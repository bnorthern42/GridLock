/**
 * @file MemoryProfilerWidget.cpp
 * @brief Qt UI controls and signal wiring for the interactive Library & Heap Memory Profiler.
 *
 * Delegates `/proc/<pid>/smaps` aggregation, `addr2line` symbolication, and
 * `LD_PRELOAD` interposer compilation to `gridlock::core::ProcSmapsCollector`.
 */

#include "MemoryProfilerWidget.hpp"

#include <algorithm>

#include <QAbstractItemView>
#include <QCoreApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QSplitter>
#include <QVBoxLayout>

#include "../../../core/hpc/analysis/ProcSmapsCollector.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include <utility>

namespace gridlock::ui {

/** @brief Constructs the interactive Library & Heap Memory Profiler widget. */
MemoryProfilerWidget::MemoryProfilerWidget(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("memoryProfilerWidget"));
  auto* rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(0, 0, 0, 0);
  rootLayout->setSpacing(0);

  auto* ctrlBar = new QWidget(this);
  ctrlBar->setObjectName(QStringLiteral("memProfileControlBar"));
  auto* ctrlVBox = new QVBoxLayout(ctrlBar);
  ctrlVBox->setContentsMargins(6, 3, 6, 3);
  ctrlVBox->setSpacing(3);

  auto* row1 = new QWidget(ctrlBar);
  row1->setObjectName(QStringLiteral("memProfileControlRow1"));
  auto* row1Layout = new QHBoxLayout(row1);
  row1Layout->setContentsMargins(0, 0, 0, 0);
  row1Layout->setSpacing(6);

  m_rankCombo = new QComboBox(row1);
  m_rankCombo->setObjectName(QStringLiteral("memProfileRankCombo"));
  m_rankCombo->setMinimumWidth(118);
  m_rankCombo->addItem(QStringLiteral("Rank 0"), 0);
  m_rankCombo->addItem(QStringLiteral("All Ranks Overview"), -1);
  row1Layout->addWidget(m_rankCombo);

  m_refreshBtn = new QPushButton(tr("Refresh Now"), row1);
  m_refreshBtn->setObjectName(QStringLiteral("memProfileRefreshBtn"));
  row1Layout->addWidget(m_refreshBtn);

  m_preloadCheck = new QCheckBox(tr("Track Heap Callers (LD_PRELOAD)"), row1);
  m_preloadCheck->setObjectName(QStringLiteral("memTrackPreloadCheck"));
  m_preloadCheck->setChecked(true);
  m_preloadCheck->setToolTip(tr("Preload lightweight >=4 KB malloc/new caller tracker into newly launched MPI ranks"));
  row1Layout->addWidget(m_preloadCheck);
  row1Layout->addStretch(1);

  m_summaryLabel = new QLabel(tr("TOTAL: 0.00 MB"), row1);
  m_summaryLabel->setObjectName(QStringLiteral("memProfileSummaryLabel"));
  row1Layout->addWidget(m_summaryLabel);
  ctrlVBox->addWidget(row1);

  auto* row2 = new QWidget(ctrlBar);
  row2->setObjectName(QStringLiteral("memProfileControlRow2"));
  auto* row2Layout = new QHBoxLayout(row2);
  row2Layout->setContentsMargins(0, 0, 0, 0);
  row2Layout->setSpacing(6);

  m_schemeCombo = new QComboBox(row2);
  m_schemeCombo->setObjectName(QStringLiteral("memProfileColorSchemeCombo"));
  for (const auto& opt : {std::pair<QString, QString>{QStringLiteral("Distinct"), QStringLiteral("Distinct")},
                          {QStringLiteral("Viridis"), QStringLiteral("Viridis")},
                          {QStringLiteral("Plasma"), QStringLiteral("Plasma")},
                          {QStringLiteral("Ocean"), QStringLiteral("Ocean")},
                          {QStringLiteral("High-Contrast"), QStringLiteral("HighContrast")}}) {
    m_schemeCombo->addItem(opt.first, opt.second);
  }
  if (const int si = m_schemeCombo->findData(gridlock::core::ConfigManager::instance().memoryMapColorScheme()); si >= 0) {
    m_schemeCombo->setCurrentIndex(si);
  }
  connect(m_schemeCombo, &QComboBox::currentIndexChanged, this, [this](int) {
    gridlock::core::ConfigManager::instance().setMemoryMapColorScheme(m_schemeCombo->currentData().toString());
    reapplyColors();
  });
  row2Layout->addWidget(m_schemeCombo);
  if (auto* app = QCoreApplication::instance()) app->installEventFilter(this);

  m_searchEdit = new QLineEdit(row2);
  m_searchEdit->setObjectName(QStringLiteral("memProfileSearchEdit"));
  m_searchEdit->setPlaceholderText(tr("Filter libraries, symbols, or categories..."));
  m_searchEdit->setClearButtonEnabled(true);
  m_searchEdit->setMinimumWidth(140);
  row2Layout->addWidget(m_searchEdit, 1);
  ctrlVBox->addWidget(row2);
  rootLayout->addWidget(ctrlBar);

  auto* splitter = new QSplitter(Qt::Vertical, this);
  splitter->setChildrenCollapsible(false);
  splitter->setOpaqueResize(true);
  m_canvas = new MemoryTreemapCanvas(splitter);
  splitter->addWidget(m_canvas);

  m_table = new QTableWidget(0, 6, splitter);
  m_table->setObjectName(QStringLiteral("memoryBreakdownTable"));
  m_table->setHorizontalHeaderLabels({QStringLiteral("Library / Region"), QStringLiteral("Category"),
                                      QStringLiteral("Live / RSS (MB)"), QStringLiteral("Private Dirty (MB)"),
                                      QStringLiteral("% of Total"), QStringLiteral("Top Symbol / Address Range")});
  m_table->verticalHeader()->setVisible(false);
  m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_table->setSelectionMode(QAbstractItemView::SingleSelection);
  m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_table->setSortingEnabled(true);
  if (QHeaderView* hdr = m_table->horizontalHeader()) {
    hdr->setSectionsMovable(false);
    hdr->setStretchLastSection(true);
    hdr->setMinimumSectionSize(56);
    const QList<int> widths = {210, 125, 115, 125, 88, 260};
    for (int c = 0; c < widths.size(); ++c) {
      hdr->setSectionResizeMode(c, QHeaderView::Interactive);
      m_table->setColumnWidth(c, widths[c]);
    }
    hdr->setSortIndicatorShown(true);
    hdr->setSortIndicator(m_sortColumn, m_sortOrder);
    connect(hdr, &QHeaderView::sectionClicked, this, [this, hdr](int) {
      m_sortColumn = hdr->sortIndicatorSection();
      m_sortOrder = hdr->sortIndicatorOrder();
    });
  }
  splitter->addWidget(m_table);
  splitter->setStretchFactor(0, 3);
  splitter->setStretchFactor(1, 2);
  rootLayout->addWidget(splitter, 1);

  syncPreloadTrackerEnvironment(m_preloadCheck->isChecked());
  connect(m_refreshBtn, &QPushButton::clicked, this, &MemoryProfilerWidget::onRefreshClicked);
  connect(m_rankCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { onRefreshClicked(); });
  connect(m_preloadCheck, &QCheckBox::toggled, this, [](bool checked) { syncPreloadTrackerEnvironment(checked); });
  connect(m_searchEdit, &QLineEdit::textChanged, this, &MemoryProfilerWidget::applySearchFilter);
  connect(m_canvas, &MemoryTreemapCanvas::entryClicked, this, [this](const QString& name, uint64_t) {
    if (!m_table) return;
    for (int r = 0; r < m_table->rowCount(); ++r) {
      if (m_table->item(r, 0) && m_table->item(r, 0)->text() == name && !m_table->isRowHidden(r)) {
        m_table->selectRow(r);
        m_table->scrollToItem(m_table->item(r, 0));
        break;
      }
    }
  });
  connect(m_canvas, &MemoryTreemapCanvas::addressActivated, this, &MemoryProfilerWidget::inspectAddressRequested);
  connect(m_table, &QTableWidget::cellActivated, this, [this](int row, int) {
    if (auto* item = m_table->item(row, 0)) {
      if (const uint64_t addr = item->data(Qt::UserRole).toULongLong(); addr != 0ULL) emit inspectAddressRequested(addr);
    }
  });
  reloadStyle();
  syncRefreshButtonState();
  auto& tm = gridlock::core::ThemeManager::instance();
  connect(&tm, &gridlock::core::ThemeManager::themeChanged, this, [this](const QString&) { reloadStyle(); });
  connect(&tm, &gridlock::core::ThemeManager::themeModeChanged, this, [this](bool) { reloadStyle(); });
}

void MemoryProfilerWidget::syncRefreshButtonState() {
  if (!m_refreshBtn) return;
  bool hasLive = (m_lastPid > 0);
  if (!hasLive && m_pidGetter) {
    for (int r = 0; r < m_rankCount; ++r) {
      if (m_pidGetter(r) > 0) { hasLive = true; break; }
    }
  }
  m_refreshBtn->setEnabled(hasLive);
  m_refreshBtn->setToolTip(hasLive
                               ? tr("Refresh live memory map from /proc/<pid>/smaps")
                               : tr("No live rank PID attached — start or pause a debug session to sample memory"));
}

QString MemoryProfilerWidget::syncPreloadTrackerEnvironment(bool enabled) {
  return gridlock::core::ProcSmapsCollector::syncPreloadTrackerEnvironment(enabled);
}

void MemoryProfilerWidget::setAvailableRanks(int rankCount, int focusedRank, RankPidGetter pidGetter) {
  m_pidGetter = std::move(pidGetter);
  m_rankCount = (std::max)(1, rankCount);
  if (!m_rankCombo) return;
  const bool blocked = m_rankCombo->blockSignals(true);
  const int prevData = m_rankCombo->currentData().toInt();
  m_rankCombo->clear();
  for (int r = 0; r < m_rankCount; ++r) {
    const qint64 pid = m_pidGetter ? m_pidGetter(r) : 0;
    m_rankCombo->addItem(pid > 0 ? QStringLiteral("Rank %1 (PID %2)").arg(r).arg(pid) : QStringLiteral("Rank %1").arg(r), r);
  }
  if (m_rankCount > 1) m_rankCombo->addItem(QStringLiteral("All Ranks Overview"), -1);
  const int targetVal = (prevData == -1 && m_rankCount > 1) ? -1 : std::clamp(focusedRank, 0, m_rankCount - 1);
  if (const int idx = m_rankCombo->findData(targetVal); idx >= 0) m_rankCombo->setCurrentIndex(idx);
  m_rankCombo->blockSignals(blocked);
  syncRefreshButtonState();
}

void MemoryProfilerWidget::onRefreshClicked() {
  if (!m_rankCombo) return;
  const int selRank = m_rankCombo->currentData().toInt();
  if (selRank < 0) {
    refreshAllRanks();
    return;
  }
  if (const qint64 pid = m_pidGetter ? m_pidGetter(selRank) : m_lastPid; pid > 0) refreshForPid(pid);
}

QString MemoryProfilerWidget::demangleSymbol(const QString& rawSym) {
  return gridlock::core::ProcSmapsCollector::demangleSymbol(rawSym);
}

QString MemoryProfilerWidget::formatMegabytes(uint64_t bytes) {
  return gridlock::core::ProcSmapsCollector::formatMegabytes(bytes);
}

QVector<MemoryProfileEntry> MemoryProfilerWidget::collectEntriesForPid(qint64 pid) {
  return gridlock::core::ProcSmapsCollector::collectEntriesForPid(pid);
}

}  // namespace gridlock::ui
