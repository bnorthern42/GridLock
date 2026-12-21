/**
 * @file CallStackDockWidget.hpp
 * @brief Multi-frame Call Stack (64-frame backtrace) and OS/OpenMP Thread selector dock widget.
 *
 * Presents live OS/OpenMP threads (`threadSelectorCombo`) and unwound stack frames
 * (`callStackTable`) for the currently focused MPI rank so clicking any caller frame
 * or thread switches `SourceCodeView`, `DisassemblyView`, `VariablesDockWidget`, and
 * `RegisterView` to that frame's execution context.
 */

#pragma once

#include "../../core/hpc/IBackendCoordinator.hpp"
#include "../../core/hpc/analysis/ParallelStackTrie.hpp"
#include "../../core/mpi/MpiCommunicatorRegistry.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QHash>
#include <QLabel>
#include <QSet>
#include <QStackedWidget>
#include <QTableWidget>
#include <QToolButton>
#include <QTreeWidget>
#include <QVector>
#include <QWidget>

class QHBoxLayout;
class QMenu;
class QShowEvent;
class QSpacerItem;

namespace gridlock::core::plugins {
class PluginHostBridge;
}  // namespace gridlock::core::plugins

namespace gridlock::ui {

/**
 * @class CallStackDockWidget
 * @brief Workstation dock pane displaying OS/OpenMP threads and up to 64 call-stack frames.
 *
 * Hosted inside the top-right `CallStackDock` (`VARIABLES | REGISTERS | WATCH | CALL STACK`)
 * and dynamically styled by `ThemeManager` across both dark and light themes.
 */
class CallStackDockWidget : public QWidget {
  Q_OBJECT

 public:
  /**
   * @brief Constructs the CallStackDockWidget and initializes its header bar and frame table.
   * @param parent Optional parent widget.
   */
  explicit CallStackDockWidget(QWidget* parent = nullptr);

  /**
   * @brief Virtual destructor.
   */
  ~CallStackDockWidget() override = default;

  /**
   * @brief Populates the OS/OpenMP thread selector combobox (`#threadSelectorCombo`).
   * @param threads Ordered thread descriptors reported by GDB `-thread-info` or DAP `threads`.
   */
  void setThreads(const QVector<ThreadEntry>& threads);

  /**
   * @brief Populates the 4-column call-stack table (`#callStackTable`) and highlights @p activeLevel.
   * @param frames Unwound stack frames (`0` = innermost stop point, `1+` = caller frames).
   * @param activeLevel Zero-based frame level currently inspected by the user.
   */
  void setStackFrames(const QVector<StackFrameEntry>& frames, int activeLevel = 0);

  /**
   * @brief Clears all displayed stack frames and resets the thread selector to idle state.
   */
  void clearFrames();

  /**
   * @brief Returns the currently selected 1-based OS/OpenMP thread identifier.
   * @return Active thread ID (`>= 1`).
   */
  int activeThreadId() const { return m_activeThreadId; }

  /**
   * @brief Returns the currently highlighted 0-based stack frame level.
   * @return Active stack frame level (`0` by default).
   */
  int activeFrameLevel() const { return m_activeFrameLevel; }

  /** @brief Programmatically selects and activates stack frame @p row (e.g. on right-click context menu). */
  bool selectFrameRow(int row);

  /** @brief Returns the function name of the currently active stack frame, if known. */
  QString activeFrameFunction() const;

  /** @brief Attaches the native plugin host bridge for `GRIDLOCK_SURFACE_CALL_STACK` context actions. */
  void setPluginHostBridge(gridlock::core::plugins::PluginHostBridge* bridge) { m_pluginBridge = bridge; }

  /** @brief Updates the zero-based focused MPI rank passed in `GridLockSurfaceContext::rank`. */
  void setFocusedRank(int rank) { m_focusedRank = (rank >= 0) ? rank : 0; }

  /** @brief Builds a caller-owned context menu for call-stack @p row including matching **Plugin Actions**. */
  QMenu* createContextMenuForRow(int row, QWidget* menuParent = nullptr);

  /** @brief Reapplies active `ThemeManager` palette tokens across header chrome and frame rows. */
  Q_INVOKABLE void reloadStyle();

  /** @brief Switches between Single-Rank table mode (`false`) and STAT-style Merged Parallel Stack Tree mode (`true`). */
  void setMergedMode(bool merged);

  /** @brief Returns true when Merged Parallel Stack Tree mode is active. */
  bool isMergedMode() const { return m_mergedMode; }

  /** @brief Configures whether merged trie nodes group by function symbol only (`true`) or symbol + file:line (`false`). */
  void setMergedStackGroupBySymbolOnly(bool symbolOnly);

  /** @brief Updates the call stack for @p rank in the parallel prefix-trie aggregator and refreshes the merged tree. */
  void updateParallelRankStack(int rank, const QVector<StackFrameEntry>& frames);

  /** @brief Removes an exited @p rank from the parallel prefix-trie aggregator and refreshes the merged tree. */
  void removeParallelRank(int rank);

  /** @brief Rebuilds `#mergedCallStackTree` from the current `ParallelStackTrie` snapshot. */
  void rebuildMergedTree();

  /** @brief Returns the active merged-stack tree widget (`#mergedCallStackTree`). */
  QTreeWidget* mergedTreeWidget() const { return m_mergedTree; }

  /** @brief Enables or disables collapsing internal OpenMP runtime frames (`GOMP_*`, `__kmp_*`, `ompc_*`). */
  void setCollapseOpenMpRuntimeFrames(bool collapse);

  /** @brief Returns true when internal OpenMP runtime frames are collapsed in the call stack table. */
  bool collapseOpenMpRuntimeFrames() const { return m_collapseOmpRuntime; }

  /** @brief Populates the Merged-mode MPI communicator filter dropdown (`#callStackCommFilterCombo`). */
  void setCommunicators(const QVector<gridlock::core::mpi::MpiCommunicatorInfo>& comms);

  /** @brief Restricts the Merged Parallel Stack tree to ranks belonging to communicator @p commId. */
  void setActiveCommunicatorFilter(const QString& commId);

  /** @brief Returns the active communicator filter ID (`""` or `"MPI_COMM_WORLD"` for all ranks). */
  QString activeCommunicatorFilterId() const { return m_activeCommId; }

  /** @brief Returns the Merged-mode MPI communicator filter dropdown (`#callStackCommFilterCombo`). */
  QComboBox* communicatorFilterCombo() const { return m_commFilterCombo; }

 protected:
  void showEvent(QShowEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;

 signals:
  /**
   * @brief Emitted when the user selects a different OS/OpenMP thread in `#threadSelectorCombo`.
   * @param threadId Selected 1-based debugger thread ID.
   */
  void threadSelected(int threadId);

  /**
   * @brief Emitted when a stack frame row is clicked, double-clicked, or activated via `Enter`.
   * @param threadId Active 1-based thread ID owning the stack trace.
   * @param frameLevel Selected 0-based caller frame level.
   * @param file Resolved DWARF source file path (may be empty for stripped frames).
   * @param line 1-based DWARF source line number (`0` when unavailable).
   * @param address 64-bit instruction pointer (`$pc` / return site) for the selected frame.
   */
  void frameActivated(int threadId, int frameLevel, const QString& file,
                      int line, quint64 address);

  /** @brief Emitted when the user triggers "Force Early Return..." from a call-stack row's context menu. */
  void forceEarlyReturnRequested(int frameLevel);

  /** @brief Emitted when a merged parallel stack trie node is clicked or activated. */
  void mergedFrameActivated(int representativeRank, int frameLevel, const QString& file,
                            int line, quint64 address);

  /** @brief Emitted when the user chooses a communicator in `#callStackCommFilterCombo`. */
  void communicatorFilterChanged(const QString& commId);

 private slots:
  /**
   * @brief Handles user selection changes in `#threadSelectorCombo`.
   * @param index Newly selected combobox item index.
   */
  void onThreadComboChanged(int index);

  /**
   * @brief Handles row single-click, double-click, or `Enter` activation in `#callStackTable`.
   * @param row Activated zero-based table row index.
   * @param column Activated zero-based table column index.
   */
  void onFrameRowActivated(int row, int column);

 private:
  /**
   * @brief Builds the 26px thread selector strip and 4-column `#callStackTable`.
   */
  void setupUi();

  /**
   * @brief Refreshes row marker glyphs (`▶ #level`) and bold/accent styling for `m_activeFrameLevel`.
   */
  void refreshActiveRowHighlight();

  /**
   * @brief Rebalances `#`, `Function`, `Location`, and `Address` widths to fit inside the viewport.
   */
  void rebalanceTableColumns();

  /**
   * @brief Keeps Single, Merged, and Hide OMP left-aligned and wraps cleanly when the dock is narrow.
   */
  void updateHeaderLayout();

  void rebuildParallelTrieFromRawStacks();

  QWidget* m_headerBar = nullptr;         ///< Two-row compact control strip hosting Thread selector and mode toggles.
  QLabel* m_threadLabel = nullptr;        ///< `Thread:` prefix label on Row 1 (`#callStackThreadLabel`).
  QComboBox* m_threadCombo = nullptr;     ///< OS / OpenMP thread selector (`#threadSelectorCombo`).
  QString m_hybridContextLabel;           ///< Correlated `Rank R -> Team #T -> OMP #K` hybrid context badge.

 public:
  /** @brief Updates the correlated `MPI Rank -> OpenMP Team -> Thread/Task` label tooltip. */
  void setHybridContextLabel(const QString& context);
  /** @brief Returns the active hybrid context label string. */
  QString hybridContextLabel() const { return m_hybridContextLabel; }

 private:
  QToolButton* m_singleModeBtn = nullptr; ///< Mode toggle button for Single-Rank call stack table.
  QToolButton* m_mergedModeBtn = nullptr; ///< Mode toggle button for STAT-style Merged Parallel Stack tree.
  QCheckBox* m_groupSymbolCheck = nullptr;///< Toggle to group merged stack frames by symbol only.
  QCheckBox* m_collapseOmpCheck = nullptr;///< Toggle to collapse internal OpenMP runtime frames (`#callStackCollapseOmpCheck`).
  QComboBox* m_commFilterCombo = nullptr; ///< MPI communicator filter dropdown visible in Merged mode (`#callStackCommFilterCombo`).
  QHBoxLayout* m_modeRowLayout = nullptr; ///< Primary mode bar row (`Single`, `Merged`, `Hide OMP`).
  QSpacerItem* m_modeRowStretch = nullptr;///< Trailing left-align stretch active when comm filter is hidden.
  QWidget* m_modeWrapRow = nullptr;       ///< Secondary wrap row shown only when dock width is very narrow.
  QHBoxLayout* m_modeWrapLayout = nullptr;///< Layout for wrapped mode controls.
  bool m_modeControlsWrapped = false;     ///< Tracks whether `Hide OMP` is currently wrapped to row 2.
  QStackedWidget* m_modeStack = nullptr;  ///< Switches between `#callStackTable` and `#mergedCallStackTree`.
  QTableWidget* m_table = nullptr;        ///< 4-column call-stack table (`#callStackTable`).
  QTreeWidget* m_mergedTree = nullptr;    ///< STAT-style merged parallel stack tree (`#mergedCallStackTree`).
  gridlock::core::hpc::ParallelStackTrie m_parallelTrie;
  bool m_mergedMode = false;
  bool m_collapseOmpRuntime = false;
  bool m_hasCommFilter = false;
  QString m_activeCommId;
  QSet<int> m_commAllowedRanks;
  QVector<gridlock::core::mpi::MpiCommunicatorInfo> m_communicators;
  bool m_rebalancingColumns = false;
  QVector<StackFrameEntry> m_rawFrames;   ///< Unfiltered unwound stack frames for the focused MPI rank.
  QVector<StackFrameEntry> m_frames;      ///< Displayed stack frames (filtered if OpenMP collapsing enabled).
  QHash<int, QVector<StackFrameEntry>> m_rawRankStacks;  ///< Unfiltered per-rank stacks for merged mode Hide OMP toggling.
  QVector<ThreadEntry> m_threads;         ///< Cached OS/OpenMP threads for the focused MPI rank.
  int m_activeThreadId = 1;               ///< Currently selected 1-based thread identifier.
  int m_activeFrameLevel = 0;             ///< Currently inspected 0-based stack frame level.
  int m_focusedRank = 0;                  ///< Zero-based MPI rank owning the displayed stack trace.
  gridlock::core::plugins::PluginHostBridge* m_pluginBridge = nullptr;
};

}  // namespace gridlock::ui
