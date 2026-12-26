/**
 * @file ExecutionControlDockMenus.cpp
 * @brief Timing Metrics live interval log, filtered Hit History table, and Event Points
 *        context-menu actions for `ExecutionControlDock`.
 */

#include "ExecutionControlDock.hpp"

#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"

#include <QAbstractItemView>
#include <QComboBox>
#include <QDateTime>
#include <QFileDialog>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QHideEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QResizeEvent>
#include <QSettings>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>

namespace gridlock::ui {

using namespace core::execution;

QSize ExecutionControlDock::preferredFloatingSize(const QSize& maxBounds) const {
  QSize sz = m_lastFloatingSize;
  if (!sz.isValid() || sz.width() < 760 || sz.height() < 520) {
    QSettings s(core::ConfigManager::instance().debuggerSettingsPath(), QSettings::IniFormat);
    const QSize saved = s.value(QStringLiteral("ui/execution_control_popup_size")).toSize();
    if (saved.isValid() && saved.width() >= 760 && saved.height() >= 520) {
      sz = saved;
    } else {
      sz = QSize(960, 660);
    }
  }
  if (maxBounds.isValid() && maxBounds.width() > 0 && maxBounds.height() > 0) {
    const int maxW = (std::max)(760, maxBounds.width() - 48);
    const int maxH = (std::max)(520, maxBounds.height() - 48);
    sz.setWidth(std::clamp(sz.width(), 760, maxW));
    sz.setHeight(std::clamp(sz.height(), 520, maxH));
  }
  return sz;
}

ExecutionControlDock::~ExecutionControlDock() {
  ++m_caliperPlotGeneration;
  if (m_caliperPlotHandle) {
    m_caliperPlotHandle->cancel();
    m_caliperPlotHandle.reset();
  }
  flushFloatingSizePersistence();
}

void ExecutionControlDock::flushFloatingSizePersistence() {
  if (m_resizePersistTimer) m_resizePersistTimer->stop();
  if (!m_resizePersistDirty) return;
  m_resizePersistDirty = false;
  if (m_lastFloatingSize.isValid() && m_lastFloatingSize.width() >= 760 && m_lastFloatingSize.height() >= 520) {
    QSettings s(core::ConfigManager::instance().debuggerSettingsPath(), QSettings::IniFormat);
    if (s.value(QStringLiteral("ui/execution_control_popup_size")).toSize() != m_lastFloatingSize) {
      s.setValue(QStringLiteral("ui/execution_control_popup_size"), m_lastFloatingSize);
      s.sync();
    }
  }
}

void ExecutionControlDock::hideEvent(QHideEvent* event) {
  flushFloatingSizePersistence();
  QDockWidget::hideEvent(event);
}

void ExecutionControlDock::resizeEvent(QResizeEvent* event) {
  QDockWidget::resizeEvent(event);
  if (isFloating() && isVisible() && width() >= 760 && height() >= 520) {
    m_lastFloatingSize = size();
    m_resizePersistDirty = true;
    if (!m_resizePersistTimer) {
      m_resizePersistTimer = new QTimer(this);
      m_resizePersistTimer->setSingleShot(true);
      connect(m_resizePersistTimer, &QTimer::timeout, this, [this]() { flushFloatingSizePersistence(); });
    }
    m_resizePersistTimer->start(300);
  }
}

void ExecutionControlDock::applySignalDispositions(const QVector<SignalDisposition>& dispositions) {
  if (!m_signalTable || dispositions.isEmpty()) return;
  QHash<QString, SignalDisposition> byName;
  byName.reserve(dispositions.size());
  for (const auto& d : dispositions) {
    byName.insert(d.signal.trimmed().toUpper(), d);
  }
  for (int r = 0; r < m_signalTable->rowCount(); ++r) {
    const auto* nameItem = m_signalTable->item(r, 0);
    if (!nameItem) continue;
    const auto it = byName.constFind(nameItem->text().trimmed().toUpper());
    if (it == byName.constEnd()) continue;
    if (auto* stopCb = qobject_cast<QCheckBox*>(m_signalTable->cellWidget(r, 1))) {
      QSignalBlocker blk(stopCb);
      stopCb->setChecked(it->stop);
    }
    if (auto* printCb = qobject_cast<QCheckBox*>(m_signalTable->cellWidget(r, 2))) {
      QSignalBlocker blk(printCb);
      printCb->setChecked(it->print);
    }
    if (auto* passCb = qobject_cast<QCheckBox*>(m_signalTable->cellWidget(r, 3))) {
      QSignalBlocker blk(passCb);
      passCb->setChecked(it->pass);
    }
  }
}

void ExecutionControlDock::buildTimingMetricsTab() {
  m_timingMetricsTab = new QWidget(m_detailTabs);
  auto* tmLayout = new QVBoxLayout(m_timingMetricsTab);
  tmLayout->setContentsMargins(6, 8, 6, 6);
  tmLayout->setSpacing(6);

  m_timingOutputBannerLabel = new QLabel(
      tr("Live output: T0 -> T1 intervals stream to Timing Metrics, Hit History, and Program Output."),
      m_timingMetricsTab);
  m_timingOutputBannerLabel->setObjectName(QStringLiteral("timepointOutputBannerLabel"));
  m_timingOutputBannerLabel->setWordWrap(true);
  tmLayout->addWidget(m_timingOutputBannerLabel);

  auto* tmHdr = new QHBoxLayout();
  tmHdr->setSpacing(6);
  m_timingSummaryLabel = new QLabel(tr("No timing samples recorded yet."), m_timingMetricsTab);
  m_openTimepointHitHistoryBtn = new QPushButton(tr("Open Full Hit History"), m_timingMetricsTab);
  m_openTimepointHitHistoryBtn->setObjectName(QStringLiteral("openTimepointHitHistoryBtn"));
  connect(m_openTimepointHitHistoryBtn, &QPushButton::clicked, this, [this]() {
    QString filterCode;
    if (m_registry && m_selectedEventPointId != 0) {
      if (const auto spec = m_registry->eventPoint(m_selectedEventPointId)) {
        filterCode = spec->displayCode;
      }
    }
    openHitHistoryFiltered(filterCode);
  });
  m_resetTimingStatsBtn = new QPushButton(tr("Reset Stats"), m_timingMetricsTab);
  m_resetTimingStatsBtn->setObjectName(QStringLiteral("resetTimingStatsBtn"));
  connect(m_resetTimingStatsBtn, &QPushButton::clicked, this, [this]() {
    if (m_timepointTracker && m_selectedEventPointId != 0) {
      m_timepointTracker->resetStats(m_selectedEventPointId);
    }
  });
  tmHdr->addWidget(m_timingSummaryLabel, 1);
  tmHdr->addWidget(m_openTimepointHitHistoryBtn);
  tmHdr->addWidget(m_resetTimingStatsBtn);
  tmLayout->addLayout(tmHdr);

  m_timingMetricsTable = new QTableWidget(0, 6, m_timingMetricsTab);
  m_timingMetricsTable->setObjectName(QStringLiteral("timepointMetricsTable"));
  m_timingMetricsTable->setHorizontalHeaderLabels(
      {tr("Rank"), tr("Last (ms)"), tr("Min (ms)"), tr("Avg (ms)"), tr("Max (ms)"), tr("Samples")});
  m_timingMetricsTable->verticalHeader()->setVisible(false);
  m_timingMetricsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_timingMetricsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_timingMetricsTable->horizontalHeader()->setStretchLastSection(true);
  m_timingMetricsTable->setMaximumHeight(130);
  tmLayout->addWidget(m_timingMetricsTable);

  auto* logHdr = new QLabel(tr("Live Interval & Hit Log"), m_timingMetricsTab);
  tmLayout->addWidget(logHdr);

  m_timingHitLogTable = new QTableWidget(0, 4, m_timingMetricsTab);
  m_timingHitLogTable->setObjectName(QStringLiteral("timepointHitLogTable"));
  m_timingHitLogTable->setHorizontalHeaderLabels(
      {tr("Time"), tr("Rank"), tr("Interval"), tr("\u0394t")});
  m_timingHitLogTable->verticalHeader()->setVisible(false);
  m_timingHitLogTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_timingHitLogTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_timingHitLogTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  m_timingHitLogTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  m_timingHitLogTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
  m_timingHitLogTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
  tmLayout->addWidget(m_timingHitLogTable, 1);

  m_detailTabs->addTab(m_timingMetricsTab, tr("Timing Metrics"));
}

void ExecutionControlDock::refreshTimingMetricsTab(uint64_t eventPointId) {
  if (!m_timingMetricsTable || !m_timingSummaryLabel) return;
  if (!m_timepointTracker || eventPointId == 0) {
    m_timingSummaryLabel->setText(tr("No timing samples recorded yet."));
    m_timingMetricsTable->setRowCount(0);
    if (m_timingHitLogTable) m_timingHitLogTable->setRowCount(0);
    return;
  }

  const auto sum = m_timepointTracker->summary(eventPointId, m_registry);
  if (sum.totalSamples == 0) {
    m_timingSummaryLabel->setText(tr("No timing samples recorded yet."));
  } else {
    m_timingSummaryLabel->setText(
        tr("Samples: %1 \u00B7 Avg: %2 ms \u00B7 Min: %3 ms \u00B7 Max: %4 ms \u00B7 Skew: %5%")
            .arg(sum.totalSamples)
            .arg(sum.avgMs, 0, 'f', 2)
            .arg(sum.minMs, 0, 'f', 2)
            .arg(sum.maxMs, 0, 'f', 2)
            .arg(sum.skewPct, 0, 'f', 1));
  }

  m_timingMetricsTable->setRowCount(sum.perRank.size());
  for (int row = 0; row < sum.perRank.size(); ++row) {
    const auto& r = sum.perRank[row];
    m_timingMetricsTable->setItem(row, 0, new QTableWidgetItem(QString::number(r.rank)));
    m_timingMetricsTable->setItem(row, 1, new QTableWidgetItem(QString::number(r.lastMs, 'f', 2)));
    m_timingMetricsTable->setItem(row, 2, new QTableWidgetItem(QString::number(r.minMs, 'f', 2)));
    m_timingMetricsTable->setItem(row, 3, new QTableWidgetItem(QString::number(r.avgMs, 'f', 2)));
    m_timingMetricsTable->setItem(row, 4, new QTableWidgetItem(QString::number(r.maxMs, 'f', 2)));
    m_timingMetricsTable->setItem(row, 5, new QTableWidgetItem(QString::number(r.sampleCount)));
  }

  if (m_timingHitLogTable) {
    const auto entries = m_timepointTracker->hitLog(eventPointId);
    m_timingHitLogTable->setRowCount(entries.size());
    for (int row = 0; row < entries.size(); ++row) {
      const auto& e = entries[row];
      const QString tsText =
          QDateTime::fromMSecsSinceEpoch(e.timestampMs).toString(QStringLiteral("HH:mm:ss.zzz"));
      const QString rankText = (e.startRank != e.endRank)
                                   ? QStringLiteral("%1 -> %2").arg(e.startRank).arg(e.endRank)
                                   : QString::number(e.rank);
      auto* tsItem = new QTableWidgetItem(tsText);
      auto* rankItem = new QTableWidgetItem(rankText);
      auto* rangeItem = new QTableWidgetItem(e.targetRange);
      auto* dtItem = new QTableWidgetItem(
          e.isLogOnly ? QStringLiteral("LOG") : TimepointTracker::formatElapsedDuration(e.elapsedMs));
      tsItem->setToolTip(e.formattedLine);
      rangeItem->setToolTip(e.formattedLine);
      dtItem->setToolTip(e.formattedLine);
      m_timingHitLogTable->setItem(row, 0, tsItem);
      m_timingHitLogTable->setItem(row, 1, rankItem);
      m_timingHitLogTable->setItem(row, 2, rangeItem);
      m_timingHitLogTable->setItem(row, 3, dtItem);
    }
    if (!entries.isEmpty()) {
      m_timingHitLogTable->scrollToBottom();
    }
  }
}

void ExecutionControlDock::refreshHitHistoryTable() {
  if (!m_hitHistoryTable || !m_historyStore) return;
  const QString q = m_hitHistoryFilterEdit ? m_hitHistoryFilterEdit->text().trimmed() : QString();
  const auto allRecs = m_historyStore->records();
  QVector<HitHistoryRecord> filtered;
  filtered.reserve(allRecs.size());
  for (const auto& rec : allRecs) {
    if (!q.isEmpty()) {
      const bool match = rec.displayCode.contains(q, Qt::CaseInsensitive) ||
                         rec.target.contains(q, Qt::CaseInsensitive) ||
                         rec.formattedLog.contains(q, Qt::CaseInsensitive) ||
                         QString::number(rec.rank) == q;
      if (!match) continue;
    }
    filtered.append(rec);
  }
  m_hitHistoryTable->setRowCount(filtered.size());
  for (int i = 0; i < filtered.size(); ++i) {
    const auto& r = filtered[i];
    m_hitHistoryTable->setItem(i, 0, new QTableWidgetItem(r.displayCode));
    m_hitHistoryTable->setItem(i, 1, new QTableWidgetItem(r.target));
    m_hitHistoryTable->setItem(i, 2, new QTableWidgetItem(QString::number(r.rank)));
    m_hitHistoryTable->setItem(i, 3, new QTableWidgetItem(QString::number(r.hitNumber)));
    const QString details =
        !r.formattedLog.isEmpty()
            ? r.formattedLog
            : (r.suspended ? tr("Suspended") : tr("Non-stopping hit"));
    auto* detItem = new QTableWidgetItem(details);
    detItem->setToolTip(details);
    m_hitHistoryTable->setItem(i, 4, detItem);
  }
  if (!filtered.isEmpty()) {
    m_hitHistoryTable->scrollToBottom();
  }
}

bool ExecutionControlDock::openTimingMetricsForEventPoint(uint64_t eventPointId) {
  ensureUiBuilt();
  if (!focusEventPoint(eventPointId)) return false;
  if (m_detailTabs && m_timingMetricsTab) {
    const int idx = m_detailTabs->indexOf(m_timingMetricsTab);
    if (idx >= 0) {
      m_detailTabs->setTabVisible(idx, true);
      m_detailTabs->setCurrentIndex(idx);
    }
  }
  refreshTimingMetricsTab(eventPointId);
  return true;
}

void ExecutionControlDock::openHitHistoryFiltered(const QString& filterText) {
  ensureUiBuilt();
  selectCategory(SidebarCategory::HitHistory);
  if (m_hitHistoryFilterEdit) {
    m_hitHistoryFilterEdit->setText(filterText.trimmed());
  }
  refreshHitHistoryTable();
}

QMenu* ExecutionControlDock::createEventPointContextMenu(uint64_t eventPointId,
                                                         QWidget* menuParent) {
  ensureUiBuilt();
  auto* menu = new QMenu(menuParent ? menuParent : this);
  if (!m_registry || eventPointId == 0) return menu;
  const auto optSpec = m_registry->eventPoint(eventPointId);
  if (!optSpec) return menu;
  const EventPointSpec spec = *optSpec;

  menu->addAction(tr("Edit Target / Interval..."), this, [this, eventPointId, spec]() {
    (void)focusEventPoint(eventPointId);
    if (m_detailTabs) m_detailTabs->setCurrentIndex(0);
    if (spec.type == EventPointType::Timepoint && m_timepointStartLineSpin) {
      m_timepointStartLineSpin->setFocus();
    } else if (m_generalConditionEdit) {
      m_generalConditionEdit->setFocus();
    }
  });

  QAction* openMetricsAct = menu->addAction(tr("Open Timing Metrics"), this, [this, eventPointId]() {
    (void)openTimingMetricsForEventPoint(eventPointId);
  });
  openMetricsAct->setEnabled(spec.type == EventPointType::Timepoint);

  menu->addAction(tr("Open Hit History"), this, [this, spec]() {
    openHitHistoryFiltered(spec.displayCode);
  });

  menu->addSeparator();
  menu->addAction(spec.enabled ? tr("Toggle Enabled (Disable)") : tr("Toggle Enabled (Enable)"),
                  this, [this, eventPointId, enabled = spec.enabled]() {
                    if (m_registry) (void)m_registry->setEventPointEnabled(eventPointId, !enabled);
                  });

  menu->addAction(tr("Delete Event Point"), this, [this, eventPointId, type = spec.type]() {
    if (m_registry) (void)m_registry->removeEventPoint(eventPointId);
    if (type == EventPointType::Timepoint && m_timepointTracker) {
      m_timepointTracker->resetStats(eventPointId);
    }
  });

  return menu;
}

void ExecutionControlDock::showEventPointsTableContextMenu(const QPoint& pos) {
  if (!m_table) return;
  QTableWidgetItem* clickedItem = m_table->itemAt(pos);
  if (!clickedItem) return;
  const int row = clickedItem->row();
  m_table->selectRow(row);
  QTableWidgetItem* idItem = m_table->item(row, 0);
  if (!idItem) return;
  const uint64_t eventPointId = idItem->data(Qt::UserRole).toULongLong();
  if (eventPointId == 0) return;
  QPointer<QMenu> menu(createEventPointContextMenu(eventPointId, this));
  if (!menu) return;
  if (!menu->isEmpty()) {
    menu->exec(m_table->viewport()->mapToGlobal(pos));
  }
  if (menu) menu->deleteLater();
}

}  // namespace gridlock::ui
