/**
 * @file MemoryProfilerWidget.hpp
 * @brief Visual library, VMA region, and caller-attributed heap memory profiler widget.
 *
 * Combines live `/proc/<pid>/smaps` virtual-memory-area aggregation with an optional
 * lightweight `LD_PRELOAD` caller-attribution tracker (`gridlock_memtrack`) to render
 * an interactive proportional stacked bar, 2D squarified treemap, and sortable table.
 */

#pragma once

#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRectF>
#include <QString>
#include <QTableWidget>
#include <QVector>
#include <QWidget>
#include <cstdint>
#include <functional>

#include "../../../core/hpc/analysis/ProcSmapsCollector.hpp"

namespace gridlock::ui {

/** @brief Alias for the core `/proc/<pid>/smaps` + heap-tracker memory entry record. */
using MemoryProfileEntry = gridlock::core::MemoryProfileEntry;

/**
 * @brief Interactive 2D proportional stacked bar and balanced treemap canvas widget.
 */
class MemoryTreemapCanvas : public QWidget {
  Q_OBJECT

 public:
  /// Positioned visual rectangle bound to an index in `m_entries`.
  struct Tile {
    QRectF rect;
    int entryIndex = -1;
  };

  explicit MemoryTreemapCanvas(QWidget* parent = nullptr);
  ~MemoryTreemapCanvas() override = default;

  /// Replaces the rendered memory entries and recomputes stacked bar + treemap geometry.
  void setEntries(const QVector<MemoryProfileEntry>& entries, uint64_t totalBytes);

  /// Clears all entries, selection state, and cached tile rectangles.
  void clear();

  /// Returns the number of laid-out 2D treemap rectangles currently visible on the canvas.
  int treemapRectCount() const { return static_cast<int>(m_treemapTiles.size()); }

  /// Highlights the tile corresponding to `entryIndex` (`-1` clears selection).
  void setSelectedEntryIndex(int entryIndex);

  /// Returns the currently selected entry index (`-1` if none).
  int selectedEntryIndex() const noexcept { return m_selectedEntry; }

  /// Refreshes cached ThemeManager palette colors and schedules a repaint.
  void reloadTheme();

 signals:
  /// Emitted when the user single-clicks a tile to focus/filter the breakdown table.
  void entryClicked(const QString& entryName, uint64_t startAddress);
  /// Emitted when the user double-clicks a tile to jump `MemView` `HEX DUMP` to `startAddress`.
  void addressActivated(uint64_t startAddress);

 protected:
  /// Renders the top proportional stacked bar and 2D treemap cards via `QPainter`.
  void paintEvent(QPaintEvent* event) override;
  /// Recomputes tile rectangles whenever the canvas viewport resizes.
  void resizeEvent(QResizeEvent* event) override;
  /// Updates hovered tile highlight and displays rich per-module memory tooltips.
  void mouseMoveEvent(QMouseEvent* event) override;
  /// Clears hover highlight when the cursor leaves the canvas.
  void leaveEvent(QEvent* event) override;
  /// Selects the clicked module tile and notifies the breakdown table.
  void mousePressEvent(QMouseEvent* event) override;
  /// Activates hex-dump navigation at the clicked tile's start address.
  void mouseDoubleClickEvent(QMouseEvent* event) override;
  /// Enables arrow-key tile navigation and Enter/Space address activation.
  void keyPressEvent(QKeyEvent* event) override;

 private:
  void rebuildLayout();
  void subdivideTreemap(int beginIdx, int endIdx, const QRectF& bounds);
  int tileAtPosition(const QPointF& pos) const;

  QVector<MemoryProfileEntry> m_entries;
  QVector<Tile> m_barTiles;
  QVector<Tile> m_treemapTiles;
  uint64_t m_totalBytes = 0;
  int m_hoveredEntry = -1;
  int m_selectedEntry = -1;
  QColor m_canvasBg;
  QColor m_mutedFg;
  QColor m_accentFg;
  QColor m_borderFg;
  QColor m_contrastDarkFg;
  QColor m_contrastLightFg;
};

/**
 * @brief Interactive visual library, `/proc/<pid>/smaps`, and caller-heap memory profiler.
 *
 * @par Threading & Lifetime
 * Offloads `/proc/<pid>/smaps` and `addr2line` attribution scans onto `QtConcurrent::run` guarded
 * by a monotonic generation counter so late background results are discarded if the target PID or
 * widget is torn down before completion.
 */
class MemoryProfilerWidget : public QWidget {
  Q_OBJECT

 public:
  /// Callback resolving the live OS PID for a given MPI rank index.
  using RankPidGetter = std::function<qint64(int rank)>;

  explicit MemoryProfilerWidget(QWidget* parent = nullptr);
  ~MemoryProfilerWidget() override = default;

  /// Binds the rank-to-PID callback and updates the rank selector combo box.
  void setAvailableRanks(int rankCount, int focusedRank, RankPidGetter pidGetter);

  /// Parses `/proc/<pid>/smaps` + `/tmp/gridlock_mem_<pid>.tsv` and updates treemap and table.
  Q_INVOKABLE void refreshForPid(qint64 pid);

  /// Aggregates `/proc/<pid>/smaps` + tracker files across all active ranks (`0..rankCount-1`) off the GUI thread.
  Q_INVOKABLE void refreshAllRanks();

  /// Returns true while an asynchronous `refreshAllRanks()` background collection is in flight.
  bool isAsyncRefreshInFlight() const { return m_asyncRefreshInFlight; }

  /// Returns the number of non-empty 2D treemap tiles rendered in `#memoryTreemapCanvas`.
  Q_INVOKABLE int treemapRectCount() const;

  /// Resets treemap tiles, breakdown rows, search filter, and summary badge to idle state.
  void clear();

  /// Re-applies active `ThemeManager` colors to controls, treemap canvas, and breakdown table.
  Q_INVOKABLE void reloadStyle();

  /// Computes a per-block fill color from the active palette scheme (`Distinct`, `Viridis`, `Plasma`, `Ocean`, `HighContrast`).
  static QColor colorForEntry(int index, int totalCount, const MemoryProfileEntry& entry, const QString& scheme);

  /// Compiles `/tmp/gridlock_memtrack_v1_<uid>.so` if available and syncs `GRIDLOCK_MEMTRACK_SO`.
  static QString syncPreloadTrackerEnvironment(bool enabled);

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 signals:
  /// Emitted when the user double-clicks a treemap tile or breakdown row to inspect hex bytes.
  void inspectAddressRequested(uint64_t address);
  /// Emitted when an asynchronous `refreshAllRanks()` worker finishes populating merged entries.
  void allRanksRefreshCompleted(int sampledRanks);

 private slots:
  void onRefreshClicked();
  void applySearchFilter(const QString& text);

 private:
  static QVector<MemoryProfileEntry> collectEntriesForPid(qint64 pid);
  static QString demangleSymbol(const QString& rawSym);
  static QString formatMegabytes(uint64_t bytes);
  void populateFromEntries(const QVector<MemoryProfileEntry>& rawEntries, const QString& contextLabel);
  void reapplyColors();
  void syncRefreshButtonState();

  QComboBox* m_rankCombo = nullptr;
  QPushButton* m_refreshBtn = nullptr;
  QCheckBox* m_preloadCheck = nullptr;
  QComboBox* m_schemeCombo = nullptr;
  QLineEdit* m_searchEdit = nullptr;
  QLabel* m_summaryLabel = nullptr;
  MemoryTreemapCanvas* m_canvas = nullptr;
  QTableWidget* m_table = nullptr;

  RankPidGetter m_pidGetter = {};
  int m_rankCount = 1;
  qint64 m_lastPid = 0;
  int m_sortColumn = 2;
  Qt::SortOrder m_sortOrder = Qt::DescendingOrder;
  quint64 m_refreshGeneration = 0;
  bool m_asyncRefreshInFlight = false;
  QVector<MemoryProfileEntry> m_entries;
};

}  // namespace gridlock::ui
