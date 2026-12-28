/**
 * @file OsThreadsView.cpp
 * @brief Implementation of the OS Threads & Locks Qt6 Widgets panel.
 */

#include "OsThreadsView.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../widgets/EmptyStateItemView.hpp"

#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

class NumericSortTableItem final : public QTableWidgetItem {
 public:
  NumericSortTableItem(const QString& text, double sortValue)
      : QTableWidgetItem(text), m_sortValue(sortValue) {}

  bool operator<(const QTableWidgetItem& other) const override {
    if (const auto* o = dynamic_cast<const NumericSortTableItem*>(&other)) {
      return m_sortValue < o->m_sortValue;
    }
    return QTableWidgetItem::operator<(other);
  }

 private:
  double m_sortValue = 0.0;
};

QString fmtHex(uint64_t addr) {
  return addr == 0ULL ? QStringLiteral("-") : QStringLiteral("0x%1").arg(addr, 0, 16);
}

QString fmtMs(uint64_t ns) {
  return QString::number(static_cast<double>(ns) / 1e6, 'f', 2);
}

}  // namespace

OsThreadsView::OsThreadsView(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("OsThreadsView"));
  setupUi();
  reloadStyle();

  auto& tm = core::ThemeManager::instance();
  connect(&tm, &core::ThemeManager::themeChanged, this, [this](const QString&) { reloadStyle(); });
  connect(&tm, &core::ThemeManager::themeModeChanged, this, [this](bool) { reloadStyle(); });

  m_pollTimer = new QTimer(this);
  m_pollTimer->setInterval(250);
  connect(m_pollTimer, &QTimer::timeout, this, &OsThreadsView::pollTraceFileNow);
}

void OsThreadsView::setupUi() {
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(6, 6, 6, 6);
  root->setSpacing(6);

  // Row 1: actions and summary badge.
  auto* row1 = new QHBoxLayout();
  row1->setContentsMargins(0, 0, 0, 0);
  row1->setSpacing(6);

  m_refreshBtn = new QPushButton(tr("Refresh"), this);
  m_refreshBtn->setObjectName(QStringLiteral("osThreadsRefreshBtn"));
  m_refreshBtn->setToolTip(tr("Poll pthread trace file and refresh thread/lock views"));
  m_refreshBtn->setAccessibleName(tr("Refresh OS threads and locks"));
  connect(m_refreshBtn, &QPushButton::clicked, this, [this]() {
    pollTraceFileNow();
    refreshView();
    emit refreshRequested();
  });
  row1->addWidget(m_refreshBtn);

  m_traceToggleBtn = new QPushButton(tr("Trace Pthreads (LD_PRELOAD)"), this);
  m_traceToggleBtn->setObjectName(QStringLiteral("osThreadsTraceToggleBtn"));
  m_traceToggleBtn->setCheckable(true);
  m_traceToggleBtn->setToolTip(
      tr("Inject libgridlock_pthread.so via LD_PRELOAD on next launch to trace mutex/condvar contention"));
  m_traceToggleBtn->setAccessibleName(tr("Toggle pthread contention tracing"));
  connect(m_traceToggleBtn, &QPushButton::toggled, this, &OsThreadsView::tracingToggled);
  row1->addWidget(m_traceToggleBtn);

  m_clearBtn = new QPushButton(tr("Clear"), this);
  m_clearBtn->setObjectName(QStringLiteral("osThreadsClearBtn"));
  m_clearBtn->setToolTip(tr("Clear captured OS thread and lock contention history"));
  m_clearBtn->setAccessibleName(tr("Clear OS thread history"));
  connect(m_clearBtn, &QPushButton::clicked, this, &OsThreadsView::clearData);
  row1->addWidget(m_clearBtn);

  row1->addStretch(1);

  m_summaryLabel = new QLabel(tr("0 threads | 0 locks"), this);
  m_summaryLabel->setObjectName(QStringLiteral("osThreadsSummaryLabel"));
  row1->addWidget(m_summaryLabel);
  root->addLayout(row1);

  // Row 2: filter input.
  m_filterEdit = new QLineEdit(this);
  m_filterEdit->setObjectName(QStringLiteral("osThreadsFilterEdit"));
  m_filterEdit->setPlaceholderText(tr("Filter by OS TID, thread name, state, or lock address..."));
  m_filterEdit->setClearButtonEnabled(true);
  m_filterEdit->setAccessibleName(tr("Filter OS threads and locks"));
  connect(m_filterEdit, &QLineEdit::textChanged, this, [this](const QString&) {
    rebuildThreadsTable();
    rebuildLocksTable();
  });
  root->addWidget(m_filterEdit);

  // Deadlock & lock-inversion alert banner (hidden when clean).
  m_alertBanner = new QFrame(this);
  m_alertBanner->setObjectName(QStringLiteral("osThreadsAlertBanner"));
  m_alertBanner->setVisible(false);
  auto* alertLay = new QVBoxLayout(m_alertBanner);
  alertLay->setContentsMargins(10, 6, 10, 6);
  alertLay->setSpacing(4);

  m_alertTitleLabel = new QLabel(m_alertBanner);
  m_alertTitleLabel->setObjectName(QStringLiteral("osThreadsAlertTitle"));
  alertLay->addWidget(m_alertTitleLabel);

  m_alertDetailLabel = new QLabel(m_alertBanner);
  m_alertDetailLabel->setObjectName(QStringLiteral("osThreadsAlertDetail"));
  m_alertDetailLabel->setWordWrap(true);
  alertLay->addWidget(m_alertDetailLabel);

  m_alertChipsLayout = new QHBoxLayout();
  m_alertChipsLayout->setContentsMargins(0, 2, 0, 0);
  m_alertChipsLayout->setSpacing(6);
  alertLay->addLayout(m_alertChipsLayout);
  root->addWidget(m_alertBanner);

  // Tabbed sub-views: OS Threads and Mutexes/Condvars.
  m_tabs = new QTabWidget(this);
  m_tabs->setObjectName(QStringLiteral("osThreadsTabs"));
  m_tabs->setDocumentMode(true);

  m_threadsTable = new EmptyStateItemView<QTableWidget>(
      []() {
        return QObject::tr(
            "No OS threads captured yet. Start a debug session or enable Trace Pthreads (LD_PRELOAD).");
      },
      0, 8, m_tabs);
  m_threadsTable->setObjectName(QStringLiteral("osThreadsTable"));
  m_threadsTable->setHorizontalHeaderLabels(
      {tr("OS TID"), tr("pthread_t"), tr("Name"), tr("Rank"), tr("State"),
       tr("Held Locks"), tr("Waiting On"), tr("Location")});
  m_threadsTable->verticalHeader()->setVisible(false);
  m_threadsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_threadsTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_threadsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_threadsTable->setAlternatingRowColors(true);
  m_threadsTable->setSortingEnabled(true);
  m_threadsTable->horizontalHeader()->setStretchLastSection(true);
  connect(m_threadsTable, &QTableWidget::cellActivated, this, [this](int row, int) {
    if (!m_threadsTable || row < 0 || row >= m_threadsTable->rowCount()) return;
    QTableWidgetItem* tidItem = m_threadsTable->item(row, 0);
    if (!tidItem) return;
    const int rank = tidItem->data(Qt::UserRole + 1).toInt();
    const qint64 osTid = tidItem->data(Qt::UserRole + 2).toLongLong();
    const int dbgTid = tidItem->data(Qt::UserRole + 3).toInt();
    emit focusThreadRequested(rank, osTid, dbgTid);
  });

  m_locksTable = new EmptyStateItemView<QTableWidget>(
      []() {
        return QObject::tr(
            "No mutex or condvar contention recorded. Enable Trace Pthreads (LD_PRELOAD) to capture locks.");
      },
      0, 8, m_tabs);
  m_locksTable->setObjectName(QStringLiteral("osLocksTable"));
  m_locksTable->setHorizontalHeaderLabels(
      {tr("Type"), tr("Address"), tr("Owner TID"), tr("Locks / Signals"),
       tr("Contentions"), tr("Total Wait (ms)"), tr("Max Wait (ms)"), tr("Active Waiters")});
  m_locksTable->verticalHeader()->setVisible(false);
  m_locksTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_locksTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_locksTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_locksTable->setAlternatingRowColors(true);
  m_locksTable->setSortingEnabled(true);
  m_locksTable->horizontalHeader()->setStretchLastSection(true);

  m_tabs->addTab(m_threadsTable, tr("OS Threads"));
  m_tabs->addTab(m_locksTable, tr("Mutexes & Condvars"));
  root->addWidget(m_tabs, 1);
}

void OsThreadsView::updateFromDebuggerThreads(int rank, const QVector<ThreadEntry>& threads) {
  m_tracker.ingestDebuggerThreads(rank, threads);
  refreshView();
}

void OsThreadsView::setTraceFilePath(const QString& traceFilePath) {
  m_traceFilePath = traceFilePath.trimmed();
  m_traceFileOffset = 0;
  if (m_pollTimer) {
    if (m_traceFilePath.isEmpty()) {
      m_pollTimer->stop();
    } else {
      m_pollTimer->start();
    }
  }
  pollTraceFileNow();
}

bool OsThreadsView::ingestTraceLine(const QString& line) {
  const bool ok = m_tracker.ingestTraceLine(line);
  if (ok) refreshView();
  return ok;
}

void OsThreadsView::setTracingEnabled(bool enabled) {
  if (!m_traceToggleBtn) return;
  QSignalBlocker guard(m_traceToggleBtn);
  m_traceToggleBtn->setChecked(enabled);
}

bool OsThreadsView::isTracingEnabled() const {
  return m_traceToggleBtn && m_traceToggleBtn->isChecked();
}

void OsThreadsView::clearData() {
  m_tracker.clear();
  m_traceFileOffset = 0;
  refreshView();
}

void OsThreadsView::pollTraceFileNow() {
  if (m_traceFilePath.isEmpty()) return;
  if (m_tracker.pollTraceFile(m_traceFilePath, &m_traceFileOffset) > 0) {
    refreshView();
  }
}

void OsThreadsView::refreshView() {
  rebuildAlertBanner();
  rebuildThreadsTable();
  rebuildLocksTable();
  if (m_summaryLabel) {
    const int nThreads = m_tracker.threads().size();
    const int nLocks = m_tracker.mutexes().size() + m_tracker.condvars().size();
    const int nAlerts = m_tracker.detectDeadlockCycles().size() + m_tracker.lockOrderInversions().size();
    m_summaryLabel->setText(
        nAlerts > 0
            ? tr("%1 threads | %2 locks | %3 alert(s)").arg(nThreads).arg(nLocks).arg(nAlerts)
            : tr("%1 threads | %2 locks").arg(nThreads).arg(nLocks));
  }
}

void OsThreadsView::rebuildAlertBanner() {
  if (!m_alertBanner || !m_alertTitleLabel || !m_alertDetailLabel || !m_alertChipsLayout) return;
  while (QLayoutItem* item = m_alertChipsLayout->takeAt(0)) {
    if (QWidget* w = item->widget()) w->deleteLater();
    delete item;
  }

  const auto cycles = m_tracker.detectDeadlockCycles();
  const auto inversions = m_tracker.lockOrderInversions();
  if (cycles.isEmpty() && inversions.isEmpty()) {
    m_alertBanner->setVisible(false);
    return;
  }

  const auto pal = core::ThemeManager::activePalette();
  const bool hasDeadlock = !cycles.isEmpty();
  const QString bgHex = hasDeadlock ? pal.errorBgHex : pal.warningBgHex;
  const QString fgHex = hasDeadlock ? pal.errorHex : pal.warningHex;
  m_alertBanner->setStyleSheet(QStringLiteral(
      "QFrame#osThreadsAlertBanner { background-color: %1; border: 1px solid %2; border-radius: 4px; }"
      "QLabel#osThreadsAlertTitle { color: %2; font-weight: 700; background: transparent; }"
      "QLabel#osThreadsAlertDetail { color: %3; background: transparent; }"
      "QPushButton[gl_thread_chip=\"true\"] { background-color: %4; color: %3; border: 1px solid %2; "
      "  border-radius: 3px; padding: 2px 8px; font-weight: 600; }"
      "QPushButton[gl_thread_chip=\"true\"]:hover { background-color: %2; color: %5; }"
      "QPushButton[gl_thread_chip=\"true\"]:focus { border: 1.5px solid %3; outline: none; }")
                                   .arg(bgHex, fgHex, pal.textHex, pal.surfaceHex,
                                        pal.contrastTextFor(fgHex)));

  QStringList lines;
  if (hasDeadlock) {
    m_alertTitleLabel->setText(tr("DEADLOCK DETECTED (%1 cycle(s))").arg(cycles.size()));
    for (const auto& c : cycles) {
      lines << QStringLiteral("Rank %1: %2").arg(c.rank).arg(c.summary);
    }
  } else {
    m_alertTitleLabel->setText(tr("LOCK-ORDER INVERSION WARNING (%1 pattern(s))").arg(inversions.size()));
  }
  for (const auto& inv : inversions) {
    lines << inv.summary;
  }
  m_alertDetailLabel->setText(lines.join(QLatin1Char('\n')));

  // Build clickable thread chips for deadlocked threads.
  QHash<int64_t, int> dbgTidMap;
  for (const auto& th : m_tracker.threads()) {
    dbgTidMap.insert(th.osTid, th.debuggerThreadId);
  }
  QSet<int64_t> addedTids;
  for (const auto& c : cycles) {
    for (int64_t tid : c.threadTids) {
      if (addedTids.contains(tid)) continue;
      addedTids.insert(tid);
      auto* chip = new QPushButton(tr("Focus T%1").arg(tid), m_alertBanner);
      chip->setProperty("gl_thread_chip", true);
      chip->setAccessibleName(tr("Focus deadlocked thread %1").arg(tid));
      const int rank = c.rank;
      const int dbgTid = dbgTidMap.value(tid, 0);
      connect(chip, &QPushButton::clicked, this, [this, rank, tid, dbgTid]() {
        emit focusThreadRequested(rank, tid, dbgTid);
      });
      m_alertChipsLayout->addWidget(chip);
    }
  }
  m_alertChipsLayout->addStretch(1);
  m_alertBanner->setVisible(true);
}

void OsThreadsView::rebuildThreadsTable() {
  if (!m_threadsTable) return;
  const QString filter = m_filterEdit ? m_filterEdit->text().trimmed().toLower() : QString();
  const auto pal = core::ThemeManager::activePalette();
  const auto allThreads = m_tracker.threads();

  m_threadsTable->setSortingEnabled(false);
  m_threadsTable->setRowCount(0);
  for (const auto& th : allThreads) {
    const QString stateStr = core::hpc::threads::osThreadStateLabel(th.state);
    QStringList heldList;
    for (uint64_t m : th.heldMutexes) heldList << fmtHex(m);
    const QString heldStr = heldList.isEmpty() ? QStringLiteral("-") : heldList.join(QStringLiteral(", "));
    const QString waitStr = th.waitingOnMutex != 0ULL
                                ? QStringLiteral("Mutex %1").arg(fmtHex(th.waitingOnMutex))
                                : (th.waitingOnCondvar != 0ULL
                                       ? QStringLiteral("Cond %1").arg(fmtHex(th.waitingOnCondvar))
                                       : QStringLiteral("-"));
    const QString locStr = th.frameFunction.isEmpty()
                               ? QStringLiteral("-")
                               : (th.frameFile.isEmpty()
                                      ? th.frameFunction
                                      : QStringLiteral("%1 (%2:%3)")
                                            .arg(th.frameFunction, th.frameFile)
                                            .arg(th.frameLine));
    if (!filter.isEmpty()) {
      const QString haystack = QStringLiteral("%1 %2 %3 %4 %5 %6")
                                   .arg(th.osTid)
                                   .arg(th.name, stateStr, heldStr, waitStr, locStr)
                                   .toLower();
      if (!haystack.contains(filter)) continue;
    }

    const int row = m_threadsTable->rowCount();
    m_threadsTable->insertRow(row);
    auto* tidItem = new NumericSortTableItem(QString::number(th.osTid), static_cast<double>(th.osTid));
    tidItem->setData(Qt::UserRole + 1, th.rank);
    tidItem->setData(Qt::UserRole + 2, static_cast<qint64>(th.osTid));
    tidItem->setData(Qt::UserRole + 3, th.debuggerThreadId);
    m_threadsTable->setItem(row, 0, tidItem);
    m_threadsTable->setItem(row, 1, new QTableWidgetItem(fmtHex(th.pthreadId)));
    m_threadsTable->setItem(row, 2, new QTableWidgetItem(th.name.isEmpty() ? QStringLiteral("-") : th.name));
    m_threadsTable->setItem(row, 3, new NumericSortTableItem(QString::number(th.rank), static_cast<double>(th.rank)));

    auto* stateItem = new QTableWidgetItem(stateStr);
    if (th.state == core::hpc::threads::OsThreadState::BlockedOnMutex) {
      stateItem->setForeground(QColor(pal.errorHex));
    } else if (th.state == core::hpc::threads::OsThreadState::WaitingOnCondvar) {
      stateItem->setForeground(QColor(pal.warningHex));
    } else if (th.state == core::hpc::threads::OsThreadState::Exited ||
               th.state == core::hpc::threads::OsThreadState::Joined) {
      stateItem->setForeground(QColor(pal.mutedTextHex));
    } else {
      stateItem->setForeground(QColor(pal.successHex));
    }
    m_threadsTable->setItem(row, 4, stateItem);
    m_threadsTable->setItem(row, 5, new QTableWidgetItem(heldStr));
    m_threadsTable->setItem(row, 6, new QTableWidgetItem(waitStr));
    m_threadsTable->setItem(row, 7, new QTableWidgetItem(locStr));
  }
  m_threadsTable->setSortingEnabled(true);
}

void OsThreadsView::rebuildLocksTable() {
  if (!m_locksTable) return;
  const QString filter = m_filterEdit ? m_filterEdit->text().trimmed().toLower() : QString();
  const auto allMutexes = m_tracker.mutexes();
  const auto allCondvars = m_tracker.condvars();

  m_locksTable->setSortingEnabled(false);
  m_locksTable->setRowCount(0);
  for (const auto& m : allMutexes) {
    const QString addrStr = fmtHex(m.mutexAddr);
    const QString ownerStr = m.ownerTid > 0 ? QString::number(m.ownerTid) : QStringLiteral("-");
    if (!filter.isEmpty()) {
      const QString hay = QStringLiteral("mutex %1 %2 %3").arg(addrStr, m.name, ownerStr).toLower();
      if (!hay.contains(filter)) continue;
    }
    const int row = m_locksTable->rowCount();
    m_locksTable->insertRow(row);
    m_locksTable->setItem(row, 0, new QTableWidgetItem(tr("Mutex")));
    m_locksTable->setItem(row, 1, new QTableWidgetItem(m.name.isEmpty() ? addrStr : QStringLiteral("%1 (%2)").arg(m.name, addrStr)));
    m_locksTable->setItem(row, 2, new NumericSortTableItem(ownerStr, static_cast<double>(m.ownerTid)));
    m_locksTable->setItem(row, 3, new NumericSortTableItem(QString::number(m.lockCount), static_cast<double>(m.lockCount)));
    m_locksTable->setItem(row, 4, new NumericSortTableItem(QString::number(m.contentionCount), static_cast<double>(m.contentionCount)));
    m_locksTable->setItem(row, 5, new NumericSortTableItem(fmtMs(m.totalWaitNs), static_cast<double>(m.totalWaitNs)));
    m_locksTable->setItem(row, 6, new NumericSortTableItem(fmtMs(m.maxWaitNs), static_cast<double>(m.maxWaitNs)));
    m_locksTable->setItem(row, 7, new NumericSortTableItem(QString::number(m.waiters.size()), static_cast<double>(m.waiters.size())));
  }

  for (const auto& cv : allCondvars) {
    const QString addrStr = fmtHex(cv.condvarAddr);
    if (!filter.isEmpty()) {
      const QString hay = QStringLiteral("condvar %1").arg(addrStr).toLower();
      if (!hay.contains(filter)) continue;
    }
    const int row = m_locksTable->rowCount();
    m_locksTable->insertRow(row);
    const uint64_t wakes = cv.signalCount + cv.broadcastCount;
    m_locksTable->setItem(row, 0, new QTableWidgetItem(tr("Condvar")));
    m_locksTable->setItem(row, 1, new QTableWidgetItem(addrStr));
    m_locksTable->setItem(row, 2, new QTableWidgetItem(QStringLiteral("-")));
    m_locksTable->setItem(row, 3, new NumericSortTableItem(QStringLiteral("%1 / %2").arg(cv.waitCount).arg(wakes), static_cast<double>(wakes)));
    m_locksTable->setItem(row, 4, new NumericSortTableItem(QString::number(cv.waitCount), static_cast<double>(cv.waitCount)));
    m_locksTable->setItem(row, 5, new NumericSortTableItem(fmtMs(cv.totalWaitNs), static_cast<double>(cv.totalWaitNs)));
    m_locksTable->setItem(row, 6, new NumericSortTableItem(fmtMs(cv.maxWaitNs), static_cast<double>(cv.maxWaitNs)));
    m_locksTable->setItem(row, 7, new NumericSortTableItem(QString::number(cv.activeWaiters.size()), static_cast<double>(cv.activeWaiters.size())));
  }
  m_locksTable->setSortingEnabled(true);
}

void OsThreadsView::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiF = core::ThemeManager::uiFont();
  const QFont codeF = core::ThemeManager::codeFont();
  const QString uiStack = core::ThemeManager::uiFontCssStack();
  const QString codeStack = core::ThemeManager::codeFontCssStack();
  const qreal baseUiPt = uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0;
  const qreal baseCodePt = codeF.pointSizeF() > 0.0 ? codeF.pointSizeF() : 9.0;
  const QString uiPt = QString::number((std::max)(8.0, baseUiPt), 'f', 1);
  const QString codePt = QString::number((std::max)(8.0, baseCodePt), 'f', 1);
  const int ctrlH = (std::max)(22, QFontMetrics(uiF).height() + 6);

  setStyleSheet(QStringLiteral(
      "QWidget#OsThreadsView { background-color: %1; color: %2; font-family: %8; font-size: %10pt; }"
      "QWidget#OsThreadsView QPushButton { background-color: %3; color: %2; border: 1px solid %4; "
      "  border-radius: 3px; padding: 2px 9px; min-height: %12px; font-family: %8; font-size: %10pt; font-weight: 400; }"
      "QWidget#OsThreadsView QPushButton:hover { background-color: %5; border-color: %6; }"
      "QWidget#OsThreadsView QPushButton:pressed { background-color: %4; border-color: %6; }"
      "QWidget#OsThreadsView QPushButton:checked { background-color: %6; color: %7; border-color: %6; font-weight: 600; }"
      "QWidget#OsThreadsView QPushButton:focus { border: 1.5px solid %6; outline: none; }"
      "QWidget#OsThreadsView QPushButton:disabled { background-color: %13; color: %14; border-color: %4; }"
      "QWidget#OsThreadsView QLineEdit { background-color: %15; color: %2; border: 1px solid %4; "
      "  border-radius: 3px; padding: 2px 6px; min-height: %12px; font-family: %8; font-size: %10pt; }"
      "QWidget#OsThreadsView QLineEdit:focus { border: 1.5px solid %6; }"
      "QLabel#osThreadsSummaryLabel { color: %16; font-family: %8; font-size: %10pt; font-weight: 600; }"
      "QTabWidget#osThreadsTabs::pane { border: 1px solid %4; background-color: %1; }"
      "QTabWidget#osThreadsTabs QTabBar::tab { background-color: %17; color: %16; border-right: 1px solid %4; "
      "  padding: 4px 12px; min-height: %12px; font-family: %8; font-size: %10pt; font-weight: 400; }"
      "QTabWidget#osThreadsTabs QTabBar::tab:selected { background-color: %1; color: %2; border-bottom: 2px solid %6; font-weight: 600; }"
      "QTabWidget#osThreadsTabs QTableWidget { background-color: %1; alternate-background-color: %3; color: %2; "
      "  border: none; font-family: %9; font-size: %11pt; }"
      "QTabWidget#osThreadsTabs QHeaderView::section { background-color: %17; color: %2; border: none; "
      "  border-right: 1px solid %4; border-bottom: 1px solid %4; padding: 3px 6px; font-family: %8; font-size: %10pt; font-weight: 600; }")
                    .arg(pal.canvasHex, pal.textHex, pal.surfaceHex, pal.borderHex,
                         pal.hoverHex, pal.accentHex, pal.accentTextHex, uiStack, codeStack)
                    .arg(uiPt, codePt)
                    .arg(ctrlH)
                    .arg(pal.disabledBgHex, pal.disabledTextHex, pal.inputHex, pal.mutedTextHex, pal.headerHex));

  if (m_threadsTable) m_threadsTable->setFont(codeF);
  if (m_locksTable) m_locksTable->setFont(codeF);
  rebuildAlertBanner();
  rebuildThreadsTable();
}

}  // namespace gridlock::ui
