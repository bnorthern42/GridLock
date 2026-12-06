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
#include <QTableWidget>
#include <QWidget>

#include "../../../core/hpc/analysis/MpiQueueAnalyzer.hpp"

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

  QTableWidget* queueTable() const noexcept { return m_queueTable; }
  QTableWidget* requestTable() const noexcept { return m_requestTable; }
  QListWidget* diagnosticsList() const noexcept { return m_diagnosticsList; }

  Q_INVOKABLE void reloadStyle();

 signals:
  void jumpToCallsiteRequested(int rank, const QString& file, int line);

 private:
  void rebuildTables();

  gridlock::core::MpiQueueSnapshot m_snapshot;
  QueueSectionFilter m_sectionFilter = QueueSectionFilter::All;
  QString m_textFilter;

  QWidget* m_summaryStrip = nullptr;
  QLabel* m_summaryBadge = nullptr;
  QPushButton* m_allBtn = nullptr;
  QPushButton* m_postedBtn = nullptr;
  QPushButton* m_unexpectedBtn = nullptr;
  QPushButton* m_sendsBtn = nullptr;
  QPushButton* m_requestsBtn = nullptr;

  QTableWidget* m_queueTable = nullptr;
  QTableWidget* m_requestTable = nullptr;
  QListWidget* m_diagnosticsList = nullptr;
};

}  // namespace gridlock::ui
