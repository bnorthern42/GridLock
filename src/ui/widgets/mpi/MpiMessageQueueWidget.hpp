/**
 * @file MpiMessageQueueWidget.hpp
 * @brief Point-to-point MPI Message Queue & `MPI_Request` Inspector panel.
 *
 * Displays Posted Receives, Unexpected Messages, Active Sends, and Open `MPI_Request`
 * Handles (`Rank`, `Peer`, `Direction`, `Tag`, `Bytes`, `Request`, `Callsite`, `Status`),
 * highlighting tag/partner mismatches and orphaned/overwritten requests with click-to-jump
 * navigation to the originating solver callsite.
 */

#pragma once

#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QTabWidget>
#include <QTableWidget>
#include <QWidget>

#include "../../../core/hpc/analysis/MpiQueueAnalyzer.hpp"
#include "../../../core/hpc/mpir/MpirMessageQueueAdapter.hpp"

namespace gridlock::ui {

class MpiMessageQueueWidget : public QWidget {
  Q_OBJECT

 public:
  enum class QueueSectionFilter : int {
    All = 0,
    PostedReceives = 1,
    UnexpectedMessages = 2,
    ActiveSends = 3,
    OpenRequests = 4,
  };

  explicit MpiMessageQueueWidget(QWidget* parent = nullptr);
  ~MpiMessageQueueWidget() override = default;

  void updateSnapshot(const gridlock::core::MpiQueueSnapshot& snapshot);
  void clear();

  void setSectionFilter(QueueSectionFilter filter);
  QueueSectionFilter sectionFilter() const noexcept { return m_sectionFilter; }
  void applyTextFilter(const QString& filterText);

  /** @brief Filters queue tables to a specific `(senderRank, receiverRank)` pair (`< 0` clears). */
  void setRankPairFilter(int senderRank, int receiverRank);
  void clearRankPairFilter();
  [[nodiscard]] int filterSenderRank() const noexcept { return m_filterSenderRank; }
  [[nodiscard]] int filterReceiverRank() const noexcept { return m_filterReceiverRank; }

  QTableWidget* queueTable() const noexcept { return m_queueTable; }
  QTableWidget* requestTable() const noexcept { return m_requestTable; }
  QListWidget* diagnosticsList() const noexcept { return m_diagnosticsList; }
  QTabWidget* mpirTabs() const noexcept { return m_mpirTabs; }
  QTableWidget* postedReceivesTable() const noexcept { return m_postedReceivesTable; }
  QTableWidget* pendingSendsTable() const noexcept { return m_pendingSendsTable; }
  QTableWidget* unexpectedMessagesTable() const noexcept { return m_unexpectedMessagesTable; }
  QTableWidget* commMatrixTable() const noexcept { return m_commMatrixTable; }

  Q_INVOKABLE void reloadStyle();

 signals:
  void jumpToCallsiteRequested(int rank, const QString& file, int line);
  void openMemoryAtAddressRequested(int rank, uint64_t address);

 private:
  void rebuildTables();
  void rebuildMpirTabsAndMatrix();

  gridlock::core::MpiQueueSnapshot m_snapshot;
  QueueSectionFilter m_sectionFilter = QueueSectionFilter::All;
  QString m_textFilter;
  int m_filterSenderRank = -1;
  int m_filterReceiverRank = -1;

  QWidget* m_summaryStrip = nullptr;
  QLabel* m_summaryBadge = nullptr;
  QPushButton* m_allBtn = nullptr;
  QPushButton* m_postedBtn = nullptr;
  QPushButton* m_unexpectedBtn = nullptr;
  QPushButton* m_sendsBtn = nullptr;
  QPushButton* m_requestsBtn = nullptr;
  QPushButton* m_clearPairFilterBtn = nullptr;

  QTabWidget* m_mpirTabs = nullptr;
  QTableWidget* m_queueTable = nullptr;
  QTableWidget* m_requestTable = nullptr;
  QListWidget* m_diagnosticsList = nullptr;
  QTableWidget* m_postedReceivesTable = nullptr;
  QTableWidget* m_pendingSendsTable = nullptr;
  QTableWidget* m_unexpectedMessagesTable = nullptr;
  QTableWidget* m_commMatrixTable = nullptr;
};

}  // namespace gridlock::ui
