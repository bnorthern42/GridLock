/**
 * @file MpiMessageQueueWidget.cpp
 * @brief Implementation of the Point-to-Point Message Queue & MPI_Request Inspector widget.
 */

#include "MpiMessageQueueWidget.hpp"

#include "../../../core/managers/ThemeManager.hpp"

#include <QAbstractItemView>
#include <QButtonGroup>
#include <QColor>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QSplitter>
#include <QVBoxLayout>
#include <algorithm>

namespace gridlock::ui {

namespace {

void configureQueueTable(QTableWidget* table, const QString& objectName) {
  table->setObjectName(objectName);
  table->setFrameShape(QFrame::NoFrame);
  table->setAlternatingRowColors(true);
  table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table->setSelectionBehavior(QAbstractItemView::SelectRows);
  table->setSelectionMode(QAbstractItemView::SingleSelection);
  table->verticalHeader()->setVisible(false);
  table->verticalHeader()->setDefaultSectionSize(22);
  table->setHorizontalHeaderLabels({
      QStringLiteral("RANK"),
      QStringLiteral("PEER"),
      QStringLiteral("DIRECTION"),
      QStringLiteral("TAG"),
      QStringLiteral("BYTES"),
      QStringLiteral("REQUEST"),
      QStringLiteral("CALLSITE"),
      QStringLiteral("STATUS"),
      QStringLiteral("DATATYPE / PREVIEW"),
  });
  table->horizontalHeader()->setStretchLastSection(true);
  table->horizontalHeader()->setSectionsMovable(false);
  table->setColumnWidth(0, 72);
  table->setColumnWidth(1, 72);
  table->setColumnWidth(2, 108);
  table->setColumnWidth(3, 68);
  table->setColumnWidth(4, 84);
  table->setColumnWidth(5, 120);
  table->setColumnWidth(6, 155);
  table->setColumnWidth(7, 130);
}

QString formatDatatypePreviewText(const gridlock::core::MpiQueueEntry& e) {
  if (!e.datatypeSignature.isEmpty() && !e.payloadPreview.isEmpty()) {
    return QStringLiteral("%1: %2").arg(e.datatypeSignature).arg(e.payloadPreview);
  }
  if (!e.datatypeSignature.isEmpty()) {
    return e.elementCount > 1
               ? QStringLiteral("%1 x%2").arg(e.datatypeSignature).arg(e.elementCount)
               : e.datatypeSignature;
  }
  if (!e.payloadPreview.isEmpty()) return e.payloadPreview;
  return QStringLiteral("—");
}

void configureEightColumnTable(QTableWidget* table, const QString& objectName) {
  table->setObjectName(objectName);
  table->setFrameShape(QFrame::NoFrame);
  table->setAlternatingRowColors(true);
  table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table->setSelectionBehavior(QAbstractItemView::SelectRows);
  table->setSelectionMode(QAbstractItemView::SingleSelection);
  table->verticalHeader()->setVisible(false);
  table->verticalHeader()->setDefaultSectionSize(22);
  table->setHorizontalHeaderLabels({
      QStringLiteral("RANK"),
      QStringLiteral("PEER"),
      QStringLiteral("DIRECTION"),
      QStringLiteral("TAG"),
      QStringLiteral("BYTES"),
      QStringLiteral("REQUEST"),
      QStringLiteral("CALLSITE"),
      QStringLiteral("STATUS"),
  });
  table->horizontalHeader()->setStretchLastSection(true);
  table->horizontalHeader()->setSectionsMovable(false);
  table->setColumnWidth(0, 72);
  table->setColumnWidth(1, 72);
  table->setColumnWidth(2, 108);
  table->setColumnWidth(3, 68);
  table->setColumnWidth(4, 84);
  table->setColumnWidth(5, 128);
  table->setColumnWidth(6, 170);
}

QString formatPeerText(int peer) {
  return peer < 0 ? QStringLiteral("ANY") : QStringLiteral("Rank %1").arg(peer);
}

QString formatTagText(int tag) {
  return tag < 0 ? QStringLiteral("ANY") : QString::number(tag);
}

QString formatPtrText(uint64_t ptr) {
  return ptr == 0ULL ? QStringLiteral("—") : QStringLiteral("0x%1").arg(ptr, 0, 16);
}

bool rowMatchesTextFilter(const QStringList& cells, const QString& filter) {
  const QString q = filter.trimmed();
  if (q.isEmpty()) return true;
  for (const QString& c : cells) {
    if (c.contains(q, Qt::CaseInsensitive)) return true;
  }
  return false;
}

}  // namespace

MpiMessageQueueWidget::MpiMessageQueueWidget(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("MpiMessageQueueWidget"));
  auto* rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(0, 0, 0, 0);
  rootLayout->setSpacing(0);

  m_summaryStrip = new QWidget(this);
  m_summaryStrip->setObjectName(QStringLiteral("mpiQueueSummaryStrip"));
  auto* stripLayout = new QHBoxLayout(m_summaryStrip);
  stripLayout->setContentsMargins(6, 2, 6, 2);
  stripLayout->setSpacing(4);

  auto makeFilterBtn = [&](const QString& label, const QString& objName, QueueSectionFilter f, bool checked) {
    auto* btn = new QPushButton(label, m_summaryStrip);
    btn->setObjectName(objName);
    btn->setCheckable(true);
    btn->setChecked(checked);
    stripLayout->addWidget(btn);
    connect(btn, &QPushButton::clicked, this, [this, f]() { setSectionFilter(f); });
    return btn;
  };

  m_allBtn = makeFilterBtn(tr("All"), QStringLiteral("mpiQueueFilterAllBtn"), QueueSectionFilter::All, true);
  m_postedBtn = makeFilterBtn(tr("Posted Recvs"), QStringLiteral("mpiQueueFilterPostedBtn"), QueueSectionFilter::PostedReceives, false);
  m_unexpectedBtn = makeFilterBtn(tr("Unexpected"), QStringLiteral("mpiQueueFilterUnexpectedBtn"), QueueSectionFilter::UnexpectedMessages, false);
  m_sendsBtn = makeFilterBtn(tr("Active Sends"), QStringLiteral("mpiQueueFilterSendsBtn"), QueueSectionFilter::ActiveSends, false);
  m_requestsBtn = makeFilterBtn(tr("Open Requests"), QStringLiteral("mpiQueueFilterRequestsBtn"), QueueSectionFilter::OpenRequests, false);

  auto* group = new QButtonGroup(this);
  group->setExclusive(true);
  group->addButton(m_allBtn, 0);
  group->addButton(m_postedBtn, 1);
  group->addButton(m_unexpectedBtn, 2);
  group->addButton(m_sendsBtn, 3);
  group->addButton(m_requestsBtn, 4);

  stripLayout->addStretch(1);
  m_clearPairFilterBtn = new QPushButton(tr("Clear Pair Filter"), m_summaryStrip);
  m_clearPairFilterBtn->setObjectName(QStringLiteral("mpiClearPairFilterBtn"));
  m_clearPairFilterBtn->setVisible(false);
  connect(m_clearPairFilterBtn, &QPushButton::clicked, this, &MpiMessageQueueWidget::clearRankPairFilter);
  stripLayout->addWidget(m_clearPairFilterBtn);

  m_summaryBadge = new QLabel(tr("QUEUES: IDLE"), m_summaryStrip);
  m_summaryBadge->setObjectName(QStringLiteral("mpiQueueSummaryBadge"));
  stripLayout->addWidget(m_summaryBadge);
  rootLayout->addWidget(m_summaryStrip);

  m_mpirTabs = new QTabWidget(this);
  m_mpirTabs->setObjectName(QStringLiteral("mpiMpirQueueTabs"));

  auto* splitter = new QSplitter(Qt::Vertical, m_mpirTabs);
  splitter->setChildrenCollapsible(false);

  m_queueTable = new QTableWidget(0, 9, splitter);
  configureQueueTable(m_queueTable, QStringLiteral("mpiMessageQueueTable"));

  m_requestTable = new QTableWidget(0, 8, splitter);
  configureEightColumnTable(m_requestTable, QStringLiteral("mpiOpenRequestTable"));

  m_diagnosticsList = new QListWidget(splitter);
  m_diagnosticsList->setObjectName(QStringLiteral("mpiQueueDiagnosticsList"));
  m_diagnosticsList->setFrameShape(QFrame::NoFrame);
  m_diagnosticsList->setMaximumHeight(68);
  m_diagnosticsList->setVisible(false);

  splitter->addWidget(m_queueTable);
  splitter->addWidget(m_requestTable);
  splitter->addWidget(m_diagnosticsList);
  splitter->setStretchFactor(0, 55);
  splitter->setStretchFactor(1, 35);
  splitter->setStretchFactor(2, 10);
  m_mpirTabs->addTab(splitter, tr("Unified & Requests"));

  auto makeMpirSevenColTable = [&](const QString& objName, const QStringList& headers) {
    auto* t = new QTableWidget(0, 7, m_mpirTabs);
    t->setObjectName(objName);
    t->setHorizontalHeaderLabels(headers);
    t->setFrameShape(QFrame::NoFrame);
    t->setAlternatingRowColors(true);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setSelectionMode(QAbstractItemView::SingleSelection);
    t->verticalHeader()->setVisible(false);
    t->verticalHeader()->setDefaultSectionSize(20);
    t->horizontalHeader()->setStretchLastSection(true);
    connect(t, &QTableWidget::cellClicked, this, [this, t](int row, int col) {
      if (col == 4) {
        if (const QTableWidgetItem* addrItem = t->item(row, 4)) {
          const uint64_t bufAddr = addrItem->data(Qt::UserRole).toULongLong();
          const int rank = addrItem->data(Qt::UserRole + 1).toInt();
          if (bufAddr != 0ULL) {
            emit openMemoryAtAddressRequested(rank, bufAddr);
            return;
          }
        }
      }
      if (const QTableWidgetItem* it = t->item(row, 0)) {
        emit jumpToCallsiteRequested(it->data(Qt::UserRole).toInt(),
                                     it->data(Qt::UserRole + 1).toString(),
                                     it->data(Qt::UserRole + 2).toInt());
      }
    });
    return t;
  };

  m_postedReceivesTable = makeMpirSevenColTable(
      QStringLiteral("mpirPostedReceivesTable"),
      {tr("Rank"), tr("Comm"), tr("Source"), tr("Tag"), tr("Buffer Addr"), tr("Bytes"), tr("Status")});
  m_pendingSendsTable = makeMpirSevenColTable(
      QStringLiteral("mpirPendingSendsTable"),
      {tr("Rank"), tr("Comm"), tr("Dest"), tr("Tag"), tr("Buffer Addr"), tr("Bytes"), tr("Status")});
  m_unexpectedMessagesTable = makeMpirSevenColTable(
      QStringLiteral("mpirUnexpectedMessagesTable"),
      {tr("Rank"), tr("Comm"), tr("Source"), tr("Tag"), tr("Buffer Addr"), tr("Bytes"), tr("Age / Match Hint")});

  m_commMatrixTable = new QTableWidget(0, 0, m_mpirTabs);
  m_commMatrixTable->setObjectName(QStringLiteral("mpirCommMatrixTable"));
  m_commMatrixTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_commMatrixTable->setSelectionMode(QAbstractItemView::SingleSelection);
  connect(m_commMatrixTable, &QTableWidget::cellClicked, this, [this](int row, int col) {
    setRankPairFilter(row, col);
  });

  m_mpirTabs->addTab(m_postedReceivesTable, tr("Posted Receives"));
  m_mpirTabs->addTab(m_pendingSendsTable, tr("Pending Sends"));
  m_mpirTabs->addTab(m_unexpectedMessagesTable, tr("Unexpected Messages"));
  m_mpirTabs->addTab(m_commMatrixTable, tr("2D Comm Matrix"));
  connect(m_mpirTabs, &QTabWidget::currentChanged, this, [this](int idx) {
    const bool isUnifiedTab = (idx == 0);
    for (QPushButton* b : {m_allBtn, m_postedBtn, m_unexpectedBtn, m_sendsBtn, m_requestsBtn}) {
      if (b) b->setVisible(isUnifiedTab);
    }
  });
  rootLayout->addWidget(m_mpirTabs, 1);

  auto bindTableJump = [this](QTableWidget* tbl) {
    auto emitJump = [this, tbl](int row, int) {
      if (const QTableWidgetItem* it = tbl->item(row, 0)) {
        const int rank = it->data(Qt::UserRole).toInt();
        const QString file = it->data(Qt::UserRole + 1).toString();
        const int line = it->data(Qt::UserRole + 2).toInt();
        emit jumpToCallsiteRequested(rank, file, line);
      }
    };
    connect(tbl, &QTableWidget::cellActivated, this, emitJump);
  };
  bindTableJump(m_queueTable);
  bindTableJump(m_requestTable);

  auto emitDiagJump = [this](QListWidgetItem* item) {
    if (!item) return;
    emit jumpToCallsiteRequested(item->data(Qt::UserRole).toInt(),
                                 item->data(Qt::UserRole + 1).toString(),
                                 item->data(Qt::UserRole + 2).toInt());
  };
  connect(m_diagnosticsList, &QListWidget::itemActivated, this, emitDiagJump);

  reloadStyle();
}

void MpiMessageQueueWidget::updateSnapshot(const gridlock::core::MpiQueueSnapshot& snapshot) {
  m_snapshot = snapshot;
  rebuildTables();
}

void MpiMessageQueueWidget::clear() {
  m_snapshot = {};
  rebuildTables();
}

void MpiMessageQueueWidget::setSectionFilter(QueueSectionFilter filter) {
  m_sectionFilter = filter;
  if (m_allBtn) m_allBtn->setChecked(filter == QueueSectionFilter::All);
  if (m_postedBtn) m_postedBtn->setChecked(filter == QueueSectionFilter::PostedReceives);
  if (m_unexpectedBtn) m_unexpectedBtn->setChecked(filter == QueueSectionFilter::UnexpectedMessages);
  if (m_sendsBtn) m_sendsBtn->setChecked(filter == QueueSectionFilter::ActiveSends);
  if (m_requestsBtn) m_requestsBtn->setChecked(filter == QueueSectionFilter::OpenRequests);
  rebuildTables();
}

void MpiMessageQueueWidget::applyTextFilter(const QString& filterText) {
  m_textFilter = filterText;
  rebuildTables();
}

void MpiMessageQueueWidget::setRankPairFilter(int senderRank, int receiverRank) {
  m_filterSenderRank = senderRank;
  m_filterReceiverRank = receiverRank;
  if (m_clearPairFilterBtn) {
    const bool active = (m_filterSenderRank >= 0 && m_filterReceiverRank >= 0);
    m_clearPairFilterBtn->setVisible(active);
    if (active) {
      m_clearPairFilterBtn->setText(
          tr("Filter: R%1 -> R%2 \u2715").arg(m_filterSenderRank).arg(m_filterReceiverRank));
    }
  }
  rebuildTables();
}

void MpiMessageQueueWidget::clearRankPairFilter() {
  setRankPairFilter(-1, -1);
}

void MpiMessageQueueWidget::rebuildTables() {
  const auto pal = gridlock::core::ThemeManager::activePalette();
  const QColor issueFg(pal.errorHex);
  const QColor issueBg(pal.errorBgHex);
  const QColor warnFg(pal.warningHex);
  const QColor normalFg(pal.textHex);
  QFont boldFont = gridlock::core::ThemeManager::uiFont();
  boldFont.setBold(true);

  m_queueTable->setRowCount(0);
  m_requestTable->setRowCount(0);
  m_diagnosticsList->clear();

  const bool showQueues = (m_sectionFilter != QueueSectionFilter::OpenRequests);
  const bool showRequests = (m_sectionFilter == QueueSectionFilter::All ||
                             m_sectionFilter == QueueSectionFilter::OpenRequests);
  m_queueTable->setVisible(showQueues);
  m_requestTable->setVisible(showRequests);

  auto matchesPairFilter = [&](const gridlock::core::MpiQueueEntry& e) -> bool {
    if (m_filterSenderRank < 0 || m_filterReceiverRank < 0) return true;
    if (e.category == gridlock::core::MpiQueueCategory::ActiveSend) {
      return e.rank == m_filterSenderRank && e.peer == m_filterReceiverRank;
    }
    return e.peer == m_filterSenderRank && e.rank == m_filterReceiverRank;
  };

  auto appendQueueRow = [&](const gridlock::core::MpiQueueEntry& e, const QString& dirLabel) {
    if (!matchesPairFilter(e)) return;
    const QString dtypePreview = formatDatatypePreviewText(e);
    const QStringList cells = {
        QStringLiteral("Rank %1").arg(e.rank),
        formatPeerText(e.peer),
        dirLabel,
        formatTagText(e.tag),
        QStringLiteral("%1 B").arg(e.bytes),
        formatPtrText(e.requestPtr),
        e.formattedCallsite(),
        e.status,
        dtypePreview,
    };
    if (!rowMatchesTextFilter(cells, m_textFilter)) return;
    const int row = m_queueTable->rowCount();
    m_queueTable->insertRow(row);
    for (int col = 0; col < cells.size(); ++col) {
      auto* item = new QTableWidgetItem(cells[col]);
      if (col == 0) {
        item->setData(Qt::UserRole, e.rank);
        item->setData(Qt::UserRole + 1, e.callsiteFile);
        item->setData(Qt::UserRole + 2, e.callsiteLine);
      }
      if (e.hasIssue) {
        item->setForeground(issueFg);
        item->setBackground(issueBg);
        if (col == 2 || col == 7 || col == 8) item->setFont(boldFont);
      } else {
        item->setForeground(normalFg);
      }
      QString tip = QStringLiteral("%1 (%2) @ %3")
                        .arg(e.primitive, e.comm, e.callsiteFile.isEmpty() ? e.formattedCallsite() : e.callsiteFile);
      if (!e.datatypeSignature.isEmpty()) {
        tip += QStringLiteral("\nDatatype: %1 (count=%2)").arg(e.datatypeSignature).arg(e.elementCount);
      }
      if (!e.payloadPreview.isEmpty()) {
        tip += QStringLiteral("\nPayload: %1").arg(e.payloadPreview);
      }
      item->setToolTip(tip);
      m_queueTable->setItem(row, col, item);
    }
  };

  if (m_sectionFilter == QueueSectionFilter::All || m_sectionFilter == QueueSectionFilter::PostedReceives) {
    for (const auto& e : m_snapshot.postedReceives) appendQueueRow(e, QStringLiteral("POSTED RECV"));
  }
  if (m_sectionFilter == QueueSectionFilter::All || m_sectionFilter == QueueSectionFilter::UnexpectedMessages) {
    for (const auto& e : m_snapshot.unexpectedMessages) appendQueueRow(e, QStringLiteral("UNEXPECTED"));
  }
  if (m_sectionFilter == QueueSectionFilter::All || m_sectionFilter == QueueSectionFilter::ActiveSends) {
    for (const auto& e : m_snapshot.activeSends) appendQueueRow(e, QStringLiteral("ACTIVE SEND"));
  }

  if (showRequests) {
    for (const auto& r : m_snapshot.openRequests) {
      const QStringList cells = {
          QStringLiteral("Rank %1").arg(r.rank),
          formatPeerText(r.peer),
          QStringLiteral("%1 (%2)").arg(r.direction, r.primitive),
          formatTagText(r.tag),
          QStringLiteral("%1 B").arg(r.bytes),
          formatPtrText(r.requestPtr),
          r.formattedCallsite(),
          r.status,
      };
      if (!rowMatchesTextFilter(cells, m_textFilter)) continue;
      const int row = m_requestTable->rowCount();
      m_requestTable->insertRow(row);
      const bool severe = r.overwritten || r.orphanedAtFinalize;
      for (int col = 0; col < cells.size(); ++col) {
        auto* item = new QTableWidgetItem(cells[col]);
        if (col == 0) {
          item->setData(Qt::UserRole, r.rank);
          item->setData(Qt::UserRole + 1, r.callsiteFile);
          item->setData(Qt::UserRole + 2, r.callsiteLine);
        }
        if (severe) {
          item->setForeground(issueFg);
          item->setBackground(issueBg);
          if (col == 5 || col == 7) item->setFont(boldFont);
        } else if (r.orphaned) {
          item->setForeground(warnFg);
          if (col == 7) item->setFont(boldFont);
        } else {
          item->setForeground(normalFg);
        }
        item->setToolTip(QStringLiteral("MPI_Request %1 (%2) @ %3")
                             .arg(formatPtrText(r.requestPtr), r.comm,
                                  r.callsiteFile.isEmpty() ? r.formattedCallsite() : r.callsiteFile));
        m_requestTable->setItem(row, col, item);
      }
    }
  }

  for (const auto& d : m_snapshot.diagnostics) {
    auto* item = new QListWidgetItem(QStringLiteral("[!] %1").arg(d.summary));
    item->setData(Qt::UserRole, d.rank);
    item->setData(Qt::UserRole + 1, d.callsiteFile);
    item->setData(Qt::UserRole + 2, d.callsiteLine);
    item->setForeground(issueFg);
    m_diagnosticsList->addItem(item);
  }
  m_diagnosticsList->setVisible(m_diagnosticsList->count() > 0);

  if (m_summaryBadge) {
    const int nDiag = m_snapshot.diagnostics.size();
    m_summaryBadge->setText(
        nDiag > 0
            ? tr("ISSUES: %1 | POSTED: %2 | UNEXP: %3 | SENDS: %4 | REQS: %5")
                  .arg(nDiag)
                  .arg(m_snapshot.postedReceives.size())
                  .arg(m_snapshot.unexpectedMessages.size())
                  .arg(m_snapshot.activeSends.size())
                  .arg(m_snapshot.openRequests.size())
            : tr("POSTED: %1 | UNEXP: %2 | SENDS: %3 | REQS: %4")
                  .arg(m_snapshot.postedReceives.size())
                  .arg(m_snapshot.unexpectedMessages.size())
                  .arg(m_snapshot.activeSends.size())
                  .arg(m_snapshot.openRequests.size()));
    const QString fg = nDiag > 0 ? pal.errorHex : pal.successHex;
    const QString bg = nDiag > 0 ? pal.errorBgHex : pal.successBgHex;
    m_summaryBadge->setStyleSheet(
        QStringLiteral("color: %1; background: %2; border: 1px solid %1; border-radius: 2px; padding: 1px 6px; font-weight: bold;")
            .arg(fg, bg));
  }
  rebuildMpirTabsAndMatrix();
}

void MpiMessageQueueWidget::rebuildMpirTabsAndMatrix() {
  const auto pal = gridlock::core::ThemeManager::activePalette();
  const QColor issueFg(pal.errorHex);
  const QColor issueBg(pal.errorBgHex);
  const QColor warnFg(pal.warningHex);
  const QColor warnBg(pal.warningBgHex);
  const QColor okFg(pal.successHex);
  const QColor okBg(pal.successBgHex);
  const QColor normalFg(pal.textHex);
  const QColor linkFg(pal.accentHex);

  auto matchesPair = [&](const gridlock::core::MpiQueueEntry& e) -> bool {
    if (m_filterSenderRank < 0 || m_filterReceiverRank < 0) return true;
    if (e.category == gridlock::core::MpiQueueCategory::ActiveSend) {
      return e.rank == m_filterSenderRank && e.peer == m_filterReceiverRank;
    }
    return e.peer == m_filterSenderRank && e.rank == m_filterReceiverRank;
  };

  auto fillSevenCol = [&](QTableWidget* tbl, const QVector<gridlock::core::MpiQueueEntry>& entries,
                          bool isUnexpected) {
    if (!tbl) return;
    tbl->setRowCount(0);
    for (const auto& e : entries) {
      if (!matchesPair(e)) continue;
      const QString addrStr =
          (e.bufferAddr != 0ULL) ? QStringLiteral("0x%1").arg(e.bufferAddr, 0, 16) : QStringLiteral("—");
      const QString tailCol =
          isUnexpected ? (e.ageOrMatchHint.isEmpty() ? e.status : e.ageOrMatchHint) : e.status;
      const QStringList cells = {
          QStringLiteral("Rank %1").arg(e.rank),
          e.comm,
          formatPeerText(e.peer),
          formatTagText(e.tag),
          addrStr,
          QStringLiteral("%1 B").arg(e.bytes),
          tailCol,
      };
      if (!rowMatchesTextFilter(cells, m_textFilter)) continue;
      const int row = tbl->rowCount();
      tbl->insertRow(row);
      for (int c = 0; c < 7; ++c) {
        auto* item = new QTableWidgetItem(cells[c]);
        if (c == 0) {
          item->setData(Qt::UserRole, e.rank);
          item->setData(Qt::UserRole + 1, e.callsiteFile);
          item->setData(Qt::UserRole + 2, e.callsiteLine);
        } else if (c == 4) {
          item->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(e.bufferAddr));
          item->setData(Qt::UserRole + 1, e.rank);
          if (e.bufferAddr != 0ULL) {
            item->setForeground(linkFg);
            item->setToolTip(tr("Click to open Rank %1 @ %2 in Memory View").arg(e.rank).arg(addrStr));
          }
        }
        if (isUnexpected || e.hasIssue) {
          if (c != 4 || e.bufferAddr == 0ULL) item->setForeground(issueFg);
          item->setBackground(issueBg);
        } else if (c != 4 || e.bufferAddr == 0ULL) {
          item->setForeground(normalFg);
        }
        tbl->setItem(row, c, item);
      }
    }
  };

  fillSevenCol(m_postedReceivesTable, m_snapshot.postedReceives, false);
  fillSevenCol(m_pendingSendsTable, m_snapshot.activeSends, false);
  fillSevenCol(m_unexpectedMessagesTable, m_snapshot.unexpectedMessages, true);

  if (m_commMatrixTable) {
    const auto mat = gridlock::core::mpir::MpirMessageQueueAdapter::computeCommMatrix(m_snapshot);
    m_commMatrixTable->setRowCount(mat.rankCount);
    m_commMatrixTable->setColumnCount(mat.rankCount);
    QStringList rowHdrs;
    QStringList colHdrs;
    for (int r = 0; r < mat.rankCount; ++r) {
      rowHdrs.append(QStringLiteral("Src R%1").arg(r));
      colHdrs.append(QStringLiteral("Dst R%1").arg(r));
    }
    m_commMatrixTable->setVerticalHeaderLabels(rowHdrs);
    m_commMatrixTable->setHorizontalHeaderLabels(colHdrs);
    for (int src = 0; src < mat.rankCount; ++src) {
      for (int dst = 0; dst < mat.rankCount; ++dst) {
        const auto cell = mat.cellAt(src, dst);
        const int total = cell.totalTraffic();
        auto* item = new QTableWidgetItem(
            total > 0 ? (cell.unexpectedCount > 0
                             ? QStringLiteral("%1 (%2!)").arg(total).arg(cell.unexpectedCount)
                             : QString::number(total))
                      : QStringLiteral("·"));
        item->setTextAlignment(Qt::AlignCenter);
        item->setToolTip(
            tr("Sender R%1 -> Receiver R%2\nPending Sends: %3 | Posted Recvs: %4 | Unexpected: %5")
                .arg(src)
                .arg(dst)
                .arg(cell.pendingSendCount)
                .arg(cell.postedRecvCount)
                .arg(cell.unexpectedCount));
        if (cell.unexpectedCount > 0) {
          item->setForeground(issueFg);
          item->setBackground(issueBg);
        } else if (cell.unmatchedCount > 0) {
          item->setForeground(warnFg);
          item->setBackground(warnBg);
        } else if (total > 0) {
          item->setForeground(okFg);
          item->setBackground(okBg);
        }
        m_commMatrixTable->setItem(src, dst, item);
      }
    }
  }
}

void MpiMessageQueueWidget::reloadStyle() {
  const auto pal = gridlock::core::ThemeManager::activePalette();
  const QFont uiF = gridlock::core::ThemeManager::uiFont();
  const int ctrlH = (std::max)(22, QFontMetrics(uiF).height() + 6);
  const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
  const QString uiPtStr = QString::number(uiF.pointSizeF(), 'g', 4);
  const QColor altBg(pal.altRowHex);

  if (m_summaryStrip) {
    m_summaryStrip->setMinimumHeight(ctrlH + 4);
    m_summaryStrip->setStyleSheet(QStringLiteral(
        "#mpiQueueSummaryStrip { background-color: %1; border-bottom: 1px solid %2; font-family: %5; }"
        "#mpiQueueSummaryStrip QPushButton { background-color: %3; color: %4; border: 1px solid %2; border-radius: 2px; padding: 2px 7px; font-family: %5; font-size: %6pt; font-weight: 400; min-height: %8px; }"
        "#mpiQueueSummaryStrip QPushButton:focus { border: 1.5px solid %7; outline: none; }"
        "#mpiQueueSummaryStrip QPushButton:checked { color: %7; border-color: %7; font-weight: 600; }")
                                      .arg(pal.headerHex, pal.borderHex, pal.canvasHex, pal.textHex, uiStack, uiPtStr, pal.accentHex)
                                      .arg(ctrlH));
  }
  for (QPushButton* b : {m_allBtn, m_postedBtn, m_unexpectedBtn, m_sendsBtn, m_requestsBtn, m_clearPairFilterBtn}) {
    if (b) b->setMinimumHeight(ctrlH);
  }

  const QString tblCss = QStringLiteral(
      "QTableWidget { background-color: %1; alternate-background-color: %2; color: %3; gridline-color: %4; border: none; font-family: %5; font-size: %6pt; }"
      "QTableWidget::item { padding: 1px 4px; }"
      "QTableWidget::item:selected { background-color: %8; color: %9; }"
      "QTableWidget QHeaderView::section { background-color: %7; color: %3; border: 1px solid %4; padding: 2px 6px; font-family: %5; font-size: %6pt; font-weight: 600; }")
                             .arg(pal.canvasHex, altBg.name(), pal.textHex, pal.borderHex, uiStack, uiPtStr,
                                  pal.headerHex, pal.selectionBgHex, pal.selectionTextHex);
  for (QTableWidget* t : {m_queueTable, m_requestTable, m_postedReceivesTable, m_pendingSendsTable,
                          m_unexpectedMessagesTable, m_commMatrixTable}) {
    if (t) {
      t->setStyleSheet(tblCss);
      if (t != m_commMatrixTable) t->verticalHeader()->setDefaultSectionSize(ctrlH);
    }
  }
  if (m_diagnosticsList) {
    m_diagnosticsList->setStyleSheet(
        QStringLiteral("QListWidget#mpiQueueDiagnosticsList { background-color: %1; color: %2; border-top: 1px solid %3; font-family: %4; font-size: %5pt; padding: 2px 6px; }")
            .arg(pal.canvasHex, pal.errorHex, pal.borderHex, uiStack, uiPtStr));
  }
  rebuildTables();
}

}  // namespace gridlock::ui
