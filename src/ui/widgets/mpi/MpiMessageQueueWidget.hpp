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

/// @class MpiMessageQueueWidget
/// @brief Point-to-point MPI message queue and `MPI_Request` inspector widget.
class MpiMessageQueueWidget : public QWidget {
  Q_OBJECT

 public:
  /// @brief Filter selecting which message queue subsection is displayed on Tab 0.
  enum class QueueSectionFilter : int {
    All = 0,
    PostedReceives = 1,
    UnexpectedMessages = 2,
    ActiveSends = 3,
    OpenRequests = 4,
  };

  /// @brief Constructs the MPI Message Queue Inspector widget.
  explicit MpiMessageQueueWidget(QWidget* parent = nullptr);
  /// @brief Default virtual destructor.
  ~MpiMessageQueueWidget() override = default;

  /// @brief Replaces the displayed queue snapshot and rebuilds all tables and comm matrix.
  void updateSnapshot(const gridlock::core::MpiQueueSnapshot& snapshot);
  /// @brief Clears all queue rows and resets status badges.
  void clear();

  /// @brief Sets the active Tab-0 section filter.
  void setSectionFilter(QueueSectionFilter filter);
  /// @brief Returns the active Tab-0 section filter.
  QueueSectionFilter sectionFilter() const noexcept { return m_sectionFilter; }
  /// @brief Filters visible queue rows by substring `filterText`.
  void applyTextFilter(const QString& filterText);

  /// @brief Filters queue tables to a specific `(senderRank, receiverRank)` pair (`< 0` clears).
  void setRankPairFilter(int senderRank, int receiverRank);
  /// @brief Clears any active sender/receiver rank-pair filter.
  void clearRankPairFilter();
  /// @brief Returns the filtered sender rank (`-1` if unfiltered).
  [[nodiscard]] int filterSenderRank() const noexcept { return m_filterSenderRank; }
  /// @brief Returns the filtered receiver rank (`-1` if unfiltered).
  [[nodiscard]] int filterReceiverRank() const noexcept { return m_filterReceiverRank; }

  /// @brief Returns the unified queue table.
  QTableWidget* queueTable() const noexcept { return m_queueTable; }
  /// @brief Returns the active `MPI_Request` handles table.
  QTableWidget* requestTable() const noexcept { return m_requestTable; }
  /// @brief Returns the queue anomaly diagnostics list.
  QListWidget* diagnosticsList() const noexcept { return m_diagnosticsList; }
  /// @brief Returns the MPIR tab widget.
  QTabWidget* mpirTabs() const noexcept { return m_mpirTabs; }
  /// @brief Returns the posted receives table.
  QTableWidget* postedReceivesTable() const noexcept { return m_postedReceivesTable; }
  /// @brief Returns the pending sends table.
  QTableWidget* pendingSendsTable() const noexcept { return m_pendingSendsTable; }
  /// @brief Returns the unexpected messages table.
  QTableWidget* unexpectedMessagesTable() const noexcept { return m_unexpectedMessagesTable; }
  /// @brief Returns the rank-to-rank communication matrix table.
  QTableWidget* commMatrixTable() const noexcept { return m_commMatrixTable; }

  /// @brief Re-applies active `ThemeManager` colors and font-scaled strip heights.
  Q_INVOKABLE void reloadStyle();

 signals:
  /// @brief Emitted when the user activates a row to jump to `file:line` on `rank`.
  void jumpToCallsiteRequested(int rank, const QString& file, int line);
  /// @brief Emitted when the user requests inspecting buffer `address` on `rank` in `MemView`.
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
