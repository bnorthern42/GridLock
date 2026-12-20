/**
 * @file OsThreadsView.hpp
 * @brief Qt6 Widgets panel for 1:1 OS thread lifecycles, lock contention, and deadlock alerts.
 */

#pragma once

#include "../../../core/hpc/threads/OsThreadTracker.hpp"

#include <QWidget>

class QFrame;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QTabWidget;
class QTableWidget;
class QTimer;

namespace gridlock::ui {

/**
 * @class OsThreadsView
 * @brief Displays 1:1 OS kernel threads, mutex/condvar contention metrics, and live deadlock alerts.
 */
class OsThreadsView : public QWidget {
  Q_OBJECT

 public:
  explicit OsThreadsView(QWidget* parent = nullptr);
  ~OsThreadsView() override = default;

  /** @brief Updates tracked state from a debugger `-thread-info` / DAP snapshot. */
  void updateFromDebuggerThreads(int rank, const QVector<ThreadEntry>& threads);

  /** @brief Sets an active `libgridlock_pthread.so` trace file to tail asynchronously. */
  void setTraceFilePath(const QString& traceFilePath);

  /** @brief Directly ingests a trace line (useful for tests or streaming bridges). */
  bool ingestTraceLine(const QString& line);

  /** @brief Synchronizes the opt-in LD_PRELOAD tracing toggle state without emitting signals. */
  void setTracingEnabled(bool enabled);
  [[nodiscard]] bool isTracingEnabled() const;

  /** @brief Clears tracked threads, locks, and alert banners. */
  void clearData();

  /** @brief Refreshes tables and deadlock/inversion banners from the tracker state. */
  void refreshView();

  /** @brief Reapplies active ThemeManager colors and fonts. */
  void reloadStyle();

  [[nodiscard]] const core::hpc::threads::OsThreadTracker& tracker() const noexcept { return m_tracker; }
  [[nodiscard]] QTableWidget* threadsTable() const noexcept { return m_threadsTable; }
  [[nodiscard]] QTableWidget* locksTable() const noexcept { return m_locksTable; }
  [[nodiscard]] QFrame* alertBanner() const noexcept { return m_alertBanner; }

 signals:
  /** @brief Emitted when the user activates a thread row or deadlock thread chip. */
  void focusThreadRequested(int rank, qint64 osTid, int debuggerThreadId);

  /** @brief Emitted when the user clicks Refresh. */
  void refreshRequested();

  /** @brief Emitted when the user toggles the LD_PRELOAD pthread tracing button. */
  void tracingToggled(bool enabled);

 private:
  void setupUi();
  void rebuildThreadsTable();
  void rebuildLocksTable();
  void rebuildAlertBanner();
  void pollTraceFileNow();

  core::hpc::threads::OsThreadTracker m_tracker;
  QString m_traceFilePath;
  qint64 m_traceFileOffset = 0;
  QTimer* m_pollTimer = nullptr;

  QPushButton* m_refreshBtn = nullptr;
  QPushButton* m_traceToggleBtn = nullptr;
  QPushButton* m_clearBtn = nullptr;
  QLabel* m_summaryLabel = nullptr;
  QLineEdit* m_filterEdit = nullptr;

  QFrame* m_alertBanner = nullptr;
  QLabel* m_alertTitleLabel = nullptr;
  QLabel* m_alertDetailLabel = nullptr;
  QHBoxLayout* m_alertChipsLayout = nullptr;

  QTabWidget* m_tabs = nullptr;
  QTableWidget* m_threadsTable = nullptr;
  QTableWidget* m_locksTable = nullptr;
};

}  // namespace gridlock::ui
