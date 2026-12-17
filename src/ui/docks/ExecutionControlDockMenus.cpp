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

QWidget* ExecutionControlDock::buildCaliperBar(QWidget* parent) {
  m_caliperFrame = new QFrame(parent);
  m_caliperFrame->setObjectName(QStringLiteral("executionControlCaliperBar"));
  m_caliperFrame->setFixedHeight(30);
  m_caliperFrame->setMinimumWidth(0);
  m_caliperFrame->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);

  auto* h = new QHBoxLayout(m_caliperFrame);
  h->setContentsMargins(10, 2, 10, 2);
  h->setSpacing(6);

  auto* titleLbl = new QLabel(tr("Caliper:"), m_caliperFrame);
  titleLbl->setObjectName(QStringLiteral("execCaliperTitleLabel"));
  titleLbl->setToolTip(tr("Optional LLNL Caliper runtime profiling (injects CALI_CONFIG on target launch)."));
  h->addWidget(titleLbl);

  m_caliperPresetCombo = new QComboBox(m_caliperFrame);
  m_caliperPresetCombo->setObjectName(QStringLiteral("execCaliperPresetCombo"));
  m_caliperPresetCombo->setMinimumWidth(0);
  m_caliperPresetCombo->addItem(QStringLiteral("Off"), static_cast<int>(core::CaliperPreset::Off));
  m_caliperPresetCombo->addItem(QStringLiteral("runtime-report"), static_cast<int>(core::CaliperPreset::RuntimeReport));
  m_caliperPresetCombo->addItem(QStringLiteral("runtime-profile"), static_cast<int>(core::CaliperPreset::RuntimeProfile));
  m_caliperPresetCombo->addItem(QStringLiteral("openmp-report"), static_cast<int>(core::CaliperPreset::OpenMpReport));
  m_caliperPresetCombo->addItem(QStringLiteral("mpi-report (LD_PRELOAD)"), static_cast<int>(core::CaliperPreset::MpiReportPreload));
  m_caliperPresetCombo->addItem(QStringLiteral("callpath-sample-report (LD_PRELOAD)"), static_cast<int>(core::CaliperPreset::CallpathSampleReportPreload));
  m_caliperPresetCombo->addItem(QStringLiteral("Custom"), static_cast<int>(core::CaliperPreset::Custom));
  m_caliperPresetCombo->setToolTip(
      tr("Select a Caliper profiling preset. LD_PRELOAD presets work on unmodified dynamically "
         "linked binaries (non-setuid) at launch and cannot attach to already-running processes."));
  h->addWidget(m_caliperPresetCombo);

  m_caliperCustomEdit = new QLineEdit(m_caliperFrame);
  m_caliperCustomEdit->setObjectName(QStringLiteral("execCaliperCustomEdit"));
  m_caliperCustomEdit->setMinimumWidth(0);
  m_caliperCustomEdit->setPlaceholderText(tr("Custom CALI_CONFIG (e.g. runtime-report,mem.highwatermark)"));
  h->addWidget(m_caliperCustomEdit, 1);

  m_caliperOutputEdit = new QLineEdit(m_caliperFrame);
  m_caliperOutputEdit->setObjectName(QStringLiteral("execCaliperOutputEdit"));
  m_caliperOutputEdit->setMinimumWidth(0);
  m_caliperOutputEdit->setPlaceholderText(tr("Optional .cali file (spot output)"));
  m_caliperOutputEdit->setClearButtonEnabled(true);
  h->addWidget(m_caliperOutputEdit, 1);

  m_caliperDefaultOutBtn = new QPushButton(tr(".cali"), m_caliperFrame);
  m_caliperDefaultOutBtn->setObjectName(QStringLiteral("execCaliperDefaultOutBtn"));
  m_caliperDefaultOutBtn->setCheckable(true);
  m_caliperDefaultOutBtn->setMinimumWidth(0);
  m_caliperDefaultOutBtn->setToolTip(tr("Toggle default gridlock_profile.cali output file for cali-query."));
  h->addWidget(m_caliperDefaultOutBtn);

  m_caliperBrowseBtn = new QPushButton(tr("..."), m_caliperFrame);
  m_caliperBrowseBtn->setObjectName(QStringLiteral("execCaliperBrowseBtn"));
  m_caliperBrowseBtn->setMinimumWidth(0);
  m_caliperBrowseBtn->setFixedWidth(26);
  m_caliperBrowseBtn->setToolTip(tr("Choose .cali output file path."));
  h->addWidget(m_caliperBrowseBtn);

  m_caliperPreloadEdit = new QLineEdit(m_caliperFrame);
  m_caliperPreloadEdit->setObjectName(QStringLiteral("execCaliperPreloadEdit"));
  m_caliperPreloadEdit->setMinimumWidth(0);
  const QString detectedLib = core::resolveCaliperPreloadLibPath();
  m_caliperPreloadEdit->setPlaceholderText(
      detectedLib.isEmpty() ? tr("libcaliper.so path (auto-detect)")
                            : tr("Auto: %1").arg(detectedLib));
  m_caliperPreloadEdit->setToolTip(
      tr("Optional explicit libcaliper.so path for LD_PRELOAD presets. Works on unmodified "
         "dynamically linked binaries (non-setuid); cannot attach to already-running processes."));
  m_caliperPreloadEdit->setClearButtonEnabled(true);
  h->addWidget(m_caliperPreloadEdit, 1);

  m_caliperPreloadBrowseBtn = new QPushButton(tr(".so"), m_caliperFrame);
  m_caliperPreloadBrowseBtn->setObjectName(QStringLiteral("execCaliperPreloadBrowseBtn"));
  m_caliperPreloadBrowseBtn->setMinimumWidth(0);
  m_caliperPreloadBrowseBtn->setFixedWidth(30);
  m_caliperPreloadBrowseBtn->setToolTip(tr("Browse for libcaliper.so."));
  h->addWidget(m_caliperPreloadBrowseBtn);

  m_caliperWarningLabel = new QLabel(tr("cali-query not in PATH"), m_caliperFrame);
  m_caliperWarningLabel->setObjectName(QStringLiteral("execCaliperWarningBadge"));
  m_caliperWarningLabel->setMinimumWidth(0);
  m_caliperWarningLabel->setToolTip(
      tr("cali-query was not detected on PATH. Target launches will still export CALI_CONFIG, "
         "but install LLNL Caliper on the host to inspect .cali files or collect profiling data."));
  m_caliperWarningLabel->setVisible(false);
  h->addWidget(m_caliperWarningLabel);

  loadCaliperControlsFromConfig();

  connect(m_caliperPresetCombo, &QComboBox::currentIndexChanged, this, [this](int) {
    syncAndPersistCaliperControls(true);
  });
  connect(m_caliperCustomEdit, &QLineEdit::editingFinished, this, [this]() {
    syncAndPersistCaliperControls(true);
  });
  connect(m_caliperOutputEdit, &QLineEdit::textChanged, this, [this](const QString& txt) {
    if (m_caliperDefaultOutBtn) {
      QSignalBlocker sb(m_caliperDefaultOutBtn);
      m_caliperDefaultOutBtn->setChecked(!txt.trimmed().isEmpty());
    }
    syncAndPersistCaliperControls(true);
  });
  connect(m_caliperDefaultOutBtn, &QPushButton::toggled, this, [this](bool checked) {
    if (!m_caliperOutputEdit) return;
    if (checked && m_caliperOutputEdit->text().trimmed().isEmpty()) {
      m_caliperOutputEdit->setText(QStringLiteral("gridlock_profile.cali"));
    } else if (!checked && m_caliperOutputEdit->text().trimmed() == QLatin1String("gridlock_profile.cali")) {
      m_caliperOutputEdit->clear();
    }
  });
  connect(m_caliperBrowseBtn, &QPushButton::clicked, this, [this]() {
    if (!m_caliperOutputEdit) return;
    if (QGuiApplication::platformName() == QLatin1String("offscreen")) {
      if (m_caliperOutputEdit->text().trimmed().isEmpty()) {
        m_caliperOutputEdit->setText(QStringLiteral("gridlock_profile.cali"));
      }
      return;
    }
    const QString chosen = QFileDialog::getSaveFileName(
        this, tr("Select Caliper Output File"),
        m_caliperOutputEdit->text().trimmed().isEmpty()
            ? QStringLiteral("gridlock_profile.cali")
            : m_caliperOutputEdit->text().trimmed(),
        tr("Caliper Files (*.cali);;All Files (*)"));
    if (!chosen.trimmed().isEmpty()) {
      m_caliperOutputEdit->setText(chosen.trimmed());
    }
  });
  connect(m_caliperPreloadEdit, &QLineEdit::editingFinished, this, [this]() {
    syncAndPersistCaliperControls(true);
  });
  connect(m_caliperPreloadBrowseBtn, &QPushButton::clicked, this, [this]() {
    if (!m_caliperPreloadEdit) return;
    if (QGuiApplication::platformName() == QLatin1String("offscreen")) return;
    const QString chosen = QFileDialog::getOpenFileName(
        this, tr("Select libcaliper.so"), m_caliperPreloadEdit->text().trimmed(),
        tr("Shared Libraries (*.so *.so.*);;All Files (*)"));
    if (!chosen.trimmed().isEmpty()) {
      m_caliperPreloadEdit->setText(chosen.trimmed());
      syncAndPersistCaliperControls(true);
    }
  });

  return m_caliperFrame;
}

void ExecutionControlDock::loadCaliperControlsFromConfig() {
  if (!m_caliperPresetCombo || !m_caliperCustomEdit || !m_caliperOutputEdit) return;
  const auto cfg = core::ConfigManager::instance().caliperConfig();
  QSignalBlocker b1(m_caliperPresetCombo);
  QSignalBlocker b2(m_caliperCustomEdit);
  QSignalBlocker b3(m_caliperOutputEdit);
  const int idx = m_caliperPresetCombo->findData(static_cast<int>(cfg.preset));
  m_caliperPresetCombo->setCurrentIndex(idx >= 0 ? idx : 0);
  m_caliperCustomEdit->setText(cfg.customConfig);
  m_caliperOutputEdit->setText(cfg.outputFilePath);
  if (m_caliperPreloadEdit) {
    QSignalBlocker bPreload(m_caliperPreloadEdit);
    m_caliperPreloadEdit->setText(cfg.preloadLibPath);
  }
  if (m_caliperDefaultOutBtn) {
    QSignalBlocker b4(m_caliperDefaultOutBtn);
    m_caliperDefaultOutBtn->setChecked(!cfg.outputFilePath.trimmed().isEmpty());
  }
  syncAndPersistCaliperControls(false);
}

void ExecutionControlDock::syncAndPersistCaliperControls(bool persist) {
  if (!m_caliperPresetCombo) return;
  const auto preset = static_cast<core::CaliperPreset>(m_caliperPresetCombo->currentData().toInt());
  const bool active = (preset != core::CaliperPreset::Off);
  const bool isCustom = (preset == core::CaliperPreset::Custom);
  const bool isPreload = core::isCaliperPreloadPreset(preset);

  if (m_caliperCustomEdit) {
    m_caliperCustomEdit->setEnabled(isCustom);
    m_caliperCustomEdit->setVisible(isCustom);
  }
  if (m_caliperOutputEdit) m_caliperOutputEdit->setEnabled(active);
  if (m_caliperDefaultOutBtn) m_caliperDefaultOutBtn->setEnabled(active);
  if (m_caliperBrowseBtn) m_caliperBrowseBtn->setEnabled(active);
  if (m_caliperPreloadEdit) {
    m_caliperPreloadEdit->setEnabled(isPreload);
    m_caliperPreloadEdit->setVisible(isPreload);
  }
  if (m_caliperPreloadBrowseBtn) {
    m_caliperPreloadBrowseBtn->setEnabled(isPreload);
    m_caliperPreloadBrowseBtn->setVisible(isPreload);
  }

  if (m_caliperWarningLabel) {
    const QString preloadText = m_caliperPreloadEdit ? m_caliperPreloadEdit->text().trimmed() : QString();
    const bool missingPreloadLib = isPreload && core::resolveCaliperPreloadLibPath(preloadText).isEmpty();
    const bool missingTool = active && !core::isCaliQueryAvailable();
    const auto pal = core::managers::ThemeManager::activePalette();
    m_caliperWarningLabel->setStyleSheet(
        QStringLiteral("background: %1; color: %2; border: 1px solid %3; border-radius: 3px; "
                       "padding: 1px 5px; font-size: 8pt; font-weight: 600;")
            .arg(pal.warningBgHex, pal.warningHex, pal.borderHex));
    if (missingPreloadLib) {
      m_caliperWarningLabel->setText(tr("libcaliper.so not found"));
      m_caliperWarningLabel->setVisible(true);
    } else if (missingTool) {
      m_caliperWarningLabel->setText(tr("cali-query not in PATH"));
      m_caliperWarningLabel->setVisible(true);
    } else {
      m_caliperWarningLabel->setVisible(false);
    }
  }

  if (persist) {
    core::CaliperConfig cfg;
    cfg.preset = preset;
    cfg.customConfig = m_caliperCustomEdit ? m_caliperCustomEdit->text().trimmed() : QString();
    cfg.outputFilePath = m_caliperOutputEdit ? m_caliperOutputEdit->text().trimmed() : QString();
    cfg.preloadLibPath = m_caliperPreloadEdit ? m_caliperPreloadEdit->text().trimmed() : QString();
    core::ConfigManager::instance().saveCaliperConfig(cfg);
  }
}

}  // namespace gridlock::ui
