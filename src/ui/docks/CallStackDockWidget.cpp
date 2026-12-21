/**
 * @file CallStackDockWidget.cpp
 * @brief Implementation of the multi-frame Call Stack and OS/OpenMP Thread selector dock widget.
 *
 * Renders up to 64 unwound stack frames (`#`, `Function`, `Location`, `Address`) alongside
 * an interactive OS/OpenMP thread selector dropdown, applying `ThemeManager` dark and light
 * palettes cleanly with `>= 12px` typography and unclipped column headers.
 */

#include "CallStackDockWidget.hpp"

#include "../../core/hpc/openmp/OmpdInspector.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../../core/plugins/PluginHostBridge.hpp"
#include "../widgets/EmptyStateItemView.hpp"

#include <algorithm>
#include <cmath>
#include <memory>

#include <QAbstractItemView>
#include <QApplication>
#include <QBrush>
#include <QButtonGroup>
#include <QClipboard>
#include <QColor>
#include <QPointer>
#include <QEvent>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QResizeEvent>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSpacerItem>
#include <QTimer>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

namespace gridlock::ui {

/**
 * @brief Constructs CallStackDockWidget, builds UI controls, and applies the active theme.
 * @param parent Optional parent widget.
 */
CallStackDockWidget::CallStackDockWidget(QWidget* parent) : QWidget(parent) {
  setupUi();
  reloadStyle();
}

/**
 * @brief Builds the two-row compact control strip and 4-column `#callStackTable` view.
 */
void CallStackDockWidget::setupUi() {
  setMinimumWidth(0);
  auto* rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(0, 0, 0, 0);
  rootLayout->setSpacing(0);

  // Two-row compact control bar so Thread selector and mode toggles fit cleanly at narrow dock widths.
  m_headerBar = new QWidget(this);
  m_headerBar->setObjectName(QStringLiteral("callStackHeaderBar"));
  m_headerBar->setMinimumWidth(0);
  m_headerBar->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);

  auto* headerLayout = new QVBoxLayout(m_headerBar);
  headerLayout->setContentsMargins(4, 3, 4, 3);
  headerLayout->setSpacing(3);

  auto* threadRow = new QHBoxLayout();
  threadRow->setContentsMargins(0, 0, 0, 0);
  threadRow->setSpacing(4);

  m_threadLabel = new QLabel(tr("Thread:"), m_headerBar);
  m_threadLabel->setObjectName(QStringLiteral("callStackThreadLabel"));
  m_threadLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);

  m_threadCombo = new QComboBox(m_headerBar);
  m_threadCombo->setObjectName(QStringLiteral("threadSelectorCombo"));
  m_threadCombo->setToolTip(tr("Active thread selector"));
  m_threadCombo->setAccessibleName(tr("Thread"));
  m_threadCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  m_threadCombo->setMinimumContentsLength(4);
  m_threadCombo->setMinimumWidth(0);
  m_threadCombo->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  m_threadCombo->addItem(QStringLiteral("Thread #1 [idle]"), 1);

  m_groupSymbolCheck = new QCheckBox(tr("Symbol"), m_headerBar);
  m_groupSymbolCheck->setObjectName(QStringLiteral("callStackGroupSymbolCheck"));
  m_groupSymbolCheck->setAccessibleName(tr("Group merged stack frames by symbol only"));
  m_groupSymbolCheck->setToolTip(tr("Group merged stack frames by function symbol only (ignore line differences)"));
  m_groupSymbolCheck->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
  m_groupSymbolCheck->setVisible(false);

  threadRow->addWidget(m_threadLabel, 0);
  threadRow->addWidget(m_threadCombo, 1);
  threadRow->addWidget(m_groupSymbolCheck, 0);
  headerLayout->addLayout(threadRow);

  m_modeRowLayout = new QHBoxLayout();
  m_modeRowLayout->setContentsMargins(0, 0, 0, 0);
  m_modeRowLayout->setSpacing(4);

  auto* modeGrp = new QButtonGroup(m_headerBar);
  modeGrp->setExclusive(true);
  m_singleModeBtn = new QToolButton(m_headerBar);
  m_singleModeBtn->setObjectName(QStringLiteral("callStackModeSingleBtn"));
  m_singleModeBtn->setText(tr("Single"));
  m_singleModeBtn->setAccessibleName(tr("Single-rank call stack mode"));
  m_singleModeBtn->setToolTip(tr("Show call stack for the focused MPI rank"));
  m_singleModeBtn->setCheckable(true);
  m_singleModeBtn->setChecked(true);
  m_singleModeBtn->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
  modeGrp->addButton(m_singleModeBtn);

  m_mergedModeBtn = new QToolButton(m_headerBar);
  m_mergedModeBtn->setObjectName(QStringLiteral("callStackModeMergedBtn"));
  m_mergedModeBtn->setText(tr("Merged"));
  m_mergedModeBtn->setAccessibleName(tr("Merged parallel call stack mode"));
  m_mergedModeBtn->setToolTip(tr("STAT-style prefix-trie call graph merged across all active MPI ranks"));
  m_mergedModeBtn->setCheckable(true);
  m_mergedModeBtn->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
  modeGrp->addButton(m_mergedModeBtn);

  m_collapseOmpCheck = new QCheckBox(tr("Hide OMP"), m_headerBar);
  m_collapseOmpCheck->setObjectName(QStringLiteral("callStackCollapseOmpCheck"));
  m_collapseOmpCheck->setAccessibleName(tr("Hide internal OpenMP runtime frames"));
  m_collapseOmpCheck->setToolTip(
      tr("Fold internal OpenMP runtime frames (__kmpc_fork_call, GOMP_parallel, gomp_thread_start, GOMP_*, __kmp_*, ompc_*)"));
  m_collapseOmpCheck->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);

  m_commFilterCombo = new QComboBox(m_headerBar);
  m_commFilterCombo->setObjectName(QStringLiteral("callStackCommFilterCombo"));
  m_commFilterCombo->setAccessibleName(tr("MPI communicator filter"));
  m_commFilterCombo->setToolTip(tr("Filter Merged Parallel Stack ranks by MPI communicator"));
  m_commFilterCombo->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  m_commFilterCombo->setMinimumContentsLength(4);
  m_commFilterCombo->setMinimumWidth(0);
  m_commFilterCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  m_commFilterCombo->addItem(tr("All (MPI_COMM_WORLD)"), QStringLiteral("MPI_COMM_WORLD"));
  m_commFilterCombo->setVisible(false);

  m_modeRowStretch = new QSpacerItem(0, 0, QSizePolicy::Expanding, QSizePolicy::Minimum);
  m_modeRowLayout->addWidget(m_singleModeBtn, 0);
  m_modeRowLayout->addWidget(m_mergedModeBtn, 0);
  m_modeRowLayout->addWidget(m_collapseOmpCheck, 0);
  m_modeRowLayout->addWidget(m_commFilterCombo, 1);
  m_modeRowLayout->addSpacerItem(m_modeRowStretch);
  headerLayout->addLayout(m_modeRowLayout);

  m_modeWrapRow = new QWidget(m_headerBar);
  m_modeWrapRow->setObjectName(QStringLiteral("callStackModeWrapRow"));
  m_modeWrapLayout = new QHBoxLayout(m_modeWrapRow);
  m_modeWrapLayout->setContentsMargins(0, 0, 0, 0);
  m_modeWrapLayout->setSpacing(4);
  m_modeWrapLayout->addStretch(1);
  m_modeWrapRow->setVisible(false);
  headerLayout->addWidget(m_modeWrapRow);

  rootLayout->addWidget(m_headerBar);

  m_modeStack = new QStackedWidget(this);
  m_modeStack->setObjectName(QStringLiteral("callStackModeStack"));

  // Configure borderless, alternating-row 4-column Call Stack QTableWidget with empty-state guidance.
  m_table = new EmptyStateItemView<QTableWidget>(
      []() { return tr("No call stack frames.\nPause execution or hit a breakpoint to inspect frames."); },
      0, 4, m_modeStack);
  m_table->setObjectName(QStringLiteral("callStackTable"));
  m_table->setAccessibleName(tr("Call stack frames"));
  m_table->setHorizontalHeaderLabels({QStringLiteral("#"),
                                      QStringLiteral("Function"),
                                      QStringLiteral("Location"),
                                      QStringLiteral("Address")});
  m_table->setFrameShape(QFrame::NoFrame);
  m_table->setAlternatingRowColors(true);
  m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_table->setSelectionMode(QAbstractItemView::SingleSelection);
  m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_table->setTextElideMode(Qt::ElideRight);
  m_table->setWordWrap(false);
  m_table->verticalHeader()->setVisible(false);

  QHeaderView* hdr = m_table->horizontalHeader();
  hdr->setVisible(true);
  hdr->setMinimumSectionSize(20);
  hdr->setStretchLastSection(false);
  hdr->setSectionResizeMode(0, QHeaderView::Interactive);
  hdr->setSectionResizeMode(1, QHeaderView::Interactive);
  hdr->setSectionResizeMode(2, QHeaderView::Interactive);
  hdr->setSectionResizeMode(3, QHeaderView::Interactive);
  if (m_table->viewport()) m_table->viewport()->installEventFilter(this);

  // Configure STAT-style Merged Parallel Stack QTreeWidget with empty-state guidance.
  m_mergedTree = new EmptyStateItemView<QTreeWidget>(
      []() { return tr("No merged call stack frames.\nPause multiple ranks to inspect the parallel stack tree."); },
      m_modeStack);
  m_mergedTree->setObjectName(QStringLiteral("mergedCallStackTree"));
  m_mergedTree->setAccessibleName(tr("Merged parallel call stack tree"));
  m_mergedTree->setColumnCount(3);
  m_mergedTree->setHeaderLabels({QStringLiteral("Function"), QStringLiteral("Ranks [M/N]"), QStringLiteral("Location")});
  m_mergedTree->setFrameShape(QFrame::NoFrame);
  m_mergedTree->setAlternatingRowColors(true);
  m_mergedTree->setUniformRowHeights(true);
  m_mergedTree->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_mergedTree->setSelectionMode(QAbstractItemView::SingleSelection);
  QHeaderView* treeHdr = m_mergedTree->header();
  treeHdr->setMinimumSectionSize(56);
  treeHdr->setStretchLastSection(true);
  treeHdr->setSectionResizeMode(0, QHeaderView::Interactive);
  treeHdr->setSectionResizeMode(1, QHeaderView::Interactive);
  treeHdr->setSectionResizeMode(2, QHeaderView::Interactive);
  m_mergedTree->setColumnWidth(0, 128);
  m_mergedTree->setColumnWidth(1, 124);
  m_mergedTree->setColumnWidth(2, 120);

  m_modeStack->addWidget(m_table);
  m_modeStack->addWidget(m_mergedTree);
  rootLayout->addWidget(m_modeStack, 1);

  connect(m_singleModeBtn, &QToolButton::clicked, this, [this]() { setMergedMode(false); });
  connect(m_mergedModeBtn, &QToolButton::clicked, this, [this]() { setMergedMode(true); });
  connect(m_groupSymbolCheck, &QCheckBox::toggled, this, &CallStackDockWidget::setMergedStackGroupBySymbolOnly, Qt::UniqueConnection);
  connect(m_collapseOmpCheck, &QCheckBox::toggled, this, &CallStackDockWidget::setCollapseOpenMpRuntimeFrames, Qt::UniqueConnection);
  connect(m_commFilterCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
    if (!m_commFilterCombo || idx < 0) return;
    const QString cid = m_commFilterCombo->itemData(idx).toString();
    setActiveCommunicatorFilter(cid);
    emit communicatorFilterChanged(cid);
  });
  auto onMergedActivate = [this](QTreeWidgetItem* item, int) {
    if (!item) return;
    const QString file = item->data(0, Qt::UserRole + 2).toString();
    if (file == QLatin1String("<openmp-runtime>")) return;
    const int repRank = item->data(0, Qt::UserRole).toInt();
    const int frameLvl = item->data(0, Qt::UserRole + 1).toInt();
    const int line = item->data(0, Qt::UserRole + 3).toInt();
    const quint64 addr = item->data(0, Qt::UserRole + 4).toULongLong();
    emit mergedFrameActivated(repRank, frameLvl, file, line, addr);
  };
  connect(m_mergedTree, &QTreeWidget::itemClicked, this, onMergedActivate);
  connect(m_mergedTree, &QTreeWidget::itemActivated, this, onMergedActivate);

  // Connect OS/OpenMP thread dropdown changes and single/double-click + Enter row activations.
  connect(m_threadCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
          this, &CallStackDockWidget::onThreadComboChanged);
  connect(m_table, &QTableWidget::cellClicked,
          this, &CallStackDockWidget::onFrameRowActivated);
  connect(m_table, &QTableWidget::cellActivated,
          this, &CallStackDockWidget::onFrameRowActivated);
  m_table->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(m_table, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
    const int row = m_table->rowAt(pos.y());
    if (row < 0) return;
    QPointer<QMenu> menu(createContextMenuForRow(row, this));
    if (!menu) return;
    menu->exec(m_table->viewport()->mapToGlobal(pos));
    if (menu) menu->deleteLater();
  });
}

/**
 * @brief Populates `#threadSelectorCombo` with live OS/OpenMP thread states without spurious signals.
 * @param threads Thread list reported by `IBackendCoordinator::threadsUpdated`.
 */
void CallStackDockWidget::setThreads(const QVector<ThreadEntry>& threads) {
  m_threads = threads;
  const QSignalBlocker blocker(m_threadCombo);
  m_threadCombo->clear();

  // Reset to a single placeholder entry when no inferior threads are currently reported.
  if (threads.isEmpty()) {
    m_activeThreadId = 1;
    m_threadCombo->addItem(QStringLiteral("Thread #1 [idle]"), 1);
    return;
  }

  // Format each OS/OpenMP thread with its ID, name, and execution state (`stopped` / `running`).
  int currentIndex = 0;
  for (int i = 0; i < threads.size(); ++i) {
    const ThreadEntry& th = threads.at(i);
    const QString cleanName = th.name.isEmpty() ? QStringLiteral("main") : th.name;
    const QString cleanState = th.state.isEmpty() ? QStringLiteral("stopped") : th.state;
    const QString label = QStringLiteral("Thread #%1 [%2] (%3)")
                              .arg(th.threadId)
                              .arg(cleanName, cleanState);
    m_threadCombo->addItem(label, th.threadId);
    // Attach top-frame summary tooltip when provided by GDB `-thread-info` or DAP `threads`.
    if (!th.topFrameSummary.isEmpty()) {
      m_threadCombo->setItemData(i, th.topFrameSummary, Qt::ToolTipRole);
    }
    if (th.isCurrent) {
      currentIndex = i;
      m_activeThreadId = th.threadId;
    }
  }
  // Synchronize combo selection with the debugger's active thread ID.
  m_threadCombo->setCurrentIndex(currentIndex);
  m_activeThreadId = m_threadCombo->itemData(currentIndex).toInt();
}

/**
 * @brief Populates `#callStackTable` with unwound frames and marks @p activeLevel as active.
 * @param frames Ordered call-stack frames from innermost (`level == 0`) to entry frame.
 * @param activeLevel Zero-based frame level currently inspected.
 */
void CallStackDockWidget::setStackFrames(const QVector<StackFrameEntry>& frames,
                                         int activeLevel) {
  m_rawFrames = frames;
  m_frames = m_collapseOmpRuntime
                 ? gridlock::core::hpc::OmpdInspector::collapseRuntimeFrames(frames)
                 : frames;
  m_activeFrameLevel = (activeLevel >= 0) ? activeLevel : 0;

  // Block table item signals while rebuilding rows to avoid spurious frame activations.
  const QSignalBlocker blocker(m_table);
  m_table->setRowCount(m_frames.size());

  // Populate #, Function, Location (basename:line), and 64-bit hex Address columns.
  for (int row = 0; row < m_frames.size(); ++row) {
    const StackFrameEntry& f = m_frames.at(row);
    const QString funcText = f.function.isEmpty() ? QStringLiteral("??") : f.function;
    const QString baseFile = f.file.isEmpty() ? QString() : QFileInfo(f.file).fileName();
    const QString locText = (!baseFile.isEmpty() && f.line > 0)
                                ? QStringLiteral("%1:%2").arg(baseFile).arg(f.line)
                                : (!baseFile.isEmpty() ? baseFile : QStringLiteral("<unknown>:0"));
    const QString addrText = QStringLiteral("0x%1").arg(f.address, 8, 16, QLatin1Char('0'));

    auto* levelItem = new QTableWidgetItem(QStringLiteral("#%1").arg(f.level));
    auto* funcItem = new QTableWidgetItem(funcText);
    auto* locItem = new QTableWidgetItem(locText);
    auto* addrItem = new QTableWidgetItem(addrText);

    // Expose full canonical file path, line number, and hex PC in row hover tooltips.
    const QString fullTip = (!f.file.isEmpty() && f.line > 0)
                                ? QStringLiteral("#%1 %2 at %3:%4 (%5)")
                                      .arg(f.level)
                                      .arg(funcText, f.file)
                                      .arg(f.line)
                                      .arg(addrText)
                                : QStringLiteral("#%1 %2 (%3)").arg(f.level).arg(funcText, addrText);
    for (QTableWidgetItem* it : {levelItem, funcItem, locItem, addrItem}) {
      it->setToolTip(fullTip);
    }

    m_table->setItem(row, 0, levelItem);
    m_table->setItem(row, 1, funcItem);
    m_table->setItem(row, 2, locItem);
    m_table->setItem(row, 3, addrItem);
  }

  refreshActiveRowHighlight();
  rebalanceTableColumns();
}

/**
 * @brief Clears cached stack/thread models and empties `#callStackTable` on session termination.
 */
void CallStackDockWidget::clearFrames() {
  m_rawFrames.clear();
  m_frames.clear();
  m_rawRankStacks.clear();
  m_threads.clear();
  m_parallelTrie.clear();
  m_activeThreadId = 1;
  m_activeFrameLevel = 0;

  // Clear all stack-frame table rows cleanly without emitting selection events.
  const QSignalBlocker tableBlocker(m_table);
  m_table->setRowCount(0);
  if (m_mergedTree) {
    const QSignalBlocker treeBlocker(m_mergedTree);
    m_mergedTree->clear();
  }

  // Restore idle placeholder item in `#threadSelectorCombo` after session teardown.
  const QSignalBlocker comboBlocker(m_threadCombo);
  m_threadCombo->clear();
  m_threadCombo->addItem(QStringLiteral("Thread #1 [idle]"), 1);
  rebalanceTableColumns();
}

/**
 * @brief Updates the `▶` frame indicator, font weight, and accent tint for `m_activeFrameLevel`.
 */
void CallStackDockWidget::refreshActiveRowHighlight() {
  // Resolve foreground and accent colors from ThemeManager so Dark and Light themes stay legible.
  const auto& tm = gridlock::core::ThemeManager::instance();
  const auto pal = tm.paletteForTheme(tm.activeThemeId());
  const QColor normalFg(pal.textHex);
  const QColor activeFg(pal.accentHex);

  const QSignalBlocker blocker(m_table);
  int selectedRow = -1;
  // Decorate the active caller frame with a `▶` glyph and bold typography, and italicize folded OMP markers.
  const QColor mutedFg(pal.mutedTextHex);
  for (int row = 0; row < m_frames.size() && row < m_table->rowCount(); ++row) {
    const StackFrameEntry& f = m_frames.at(row);
    const bool isOmpFoldMarker = (f.file == QLatin1String("<openmp-runtime>"));
    const bool isActive = !isOmpFoldMarker && (f.level == m_activeFrameLevel);
    if (isActive) selectedRow = row;

    if (QTableWidgetItem* lvl = m_table->item(row, 0)) {
      lvl->setText(isActive ? QStringLiteral("▶ #%1").arg(f.level)
                            : QStringLiteral("#%1").arg(f.level));
    }
    for (int col = 0; col < 4; ++col) {
      if (QTableWidgetItem* it = m_table->item(row, col)) {
        QFont fnt = it->font();
        fnt.setBold(isActive);
        fnt.setItalic(isOmpFoldMarker);
        it->setFont(fnt);
        it->setForeground(QBrush(isOmpFoldMarker ? mutedFg : (isActive && col == 0 ? activeFg : normalFg)));
      }
    }
  }
  if (selectedRow >= 0) m_table->selectRow(selectedRow);
}

/**
 * @brief Emits `threadSelected(threadId)` when the user chooses a thread in `#threadSelectorCombo`.
 * @param index Selected dropdown index.
 */
void CallStackDockWidget::onThreadComboChanged(int index) {
  if (index < 0 || index >= m_threadCombo->count()) return;
  const int threadId = m_threadCombo->itemData(index).toInt();
  if (threadId <= 0) return;
  m_activeThreadId = threadId;
  m_activeFrameLevel = 0;
  emit threadSelected(threadId);
}

bool CallStackDockWidget::selectFrameRow(int row) {
  if (row < 0 || row >= m_frames.size()) return false;
  if (m_table) m_table->selectRow(row);
  onFrameRowActivated(row, 0);
  return true;
}

QString CallStackDockWidget::activeFrameFunction() const {
  for (const auto& f : m_frames) {
    if (f.level == m_activeFrameLevel) return f.function;
  }
  return m_frames.isEmpty() ? QString() : m_frames.first().function;
}

void CallStackDockWidget::onFrameRowActivated(int row, int column) {
  Q_UNUSED(column);
  if (row < 0 || row >= m_frames.size()) return;
  const StackFrameEntry& entry = m_frames.at(row);
  if (entry.file == QLatin1String("<openmp-runtime>")) return;
  m_activeFrameLevel = entry.level;
  refreshActiveRowHighlight();
  emit frameActivated(m_activeThreadId, entry.level, entry.file, entry.line, entry.address);
}

QMenu* CallStackDockWidget::createContextMenuForRow(int row, QWidget* menuParent) {
  if (row < 0 || row >= m_frames.size()) return nullptr;
  selectFrameRow(row);
  const StackFrameEntry entry = m_frames.at(row);

  auto* menu = new QMenu(menuParent ? menuParent : this);
  const QString summary = QStringLiteral("#%1 %2 (%3:%4)")
                              .arg(entry.level)
                              .arg(entry.function.isEmpty() ? QStringLiteral("??") : entry.function,
                                   entry.file.isEmpty() ? QStringLiteral("<unknown>") : entry.file)
                              .arg(entry.line);
  const bool isOmpFoldMarker = (entry.file == QLatin1String("<openmp-runtime>"));
  QAction* copyAct = menu->addAction(tr("Copy Frame Summary"), this,
                                     [summary]() { QApplication::clipboard()->setText(summary); });
  copyAct->setObjectName(QStringLiteral("callStackCopyFrameAction"));
  if (isOmpFoldMarker) {
    return menu;
  }
  QAction* forceRetAct = menu->addAction(tr("Force Early Return..."), this,
                                         [this, level = entry.level]() { emit forceEarlyReturnRequested(level); });
  forceRetAct->setObjectName(QStringLiteral("callStackForceEarlyReturnAction"));

  if (m_pluginBridge != nullptr) {
    const auto matches =
        m_pluginBridge->matchingContextActions(GRIDLOCK_SURFACE_CALL_STACK, entry.function.left(2048));
    if (!matches.isEmpty()) {
      menu->addSeparator();
      QMenu* plugSub = menu->addMenu(tr("Plugin Actions"));
      plugSub->setObjectName(QStringLiteral("callStackPluginActionsMenu"));
      const int rank = m_focusedRank;
      for (const auto& act : matches) {
        const QString actId = act.actionId;
        QAction* pAct = plugSub->addAction(act.menuLabel);
        pAct->setObjectName(QStringLiteral("pluginCtxAct_") + actId);
        connect(pAct, &QAction::triggered, this, [this, actId, rank, entry]() {
          if (m_pluginBridge == nullptr) return;
          const QByteArray fnUtf8 = entry.function.toUtf8();
          const QByteArray fileUtf8 = entry.file.toUtf8();
          GridLockSurfaceContext ctx = {};
          ctx.struct_size = static_cast<uint32_t>(sizeof(GridLockSurfaceContext));
          ctx.abi_major = GRIDLOCK_PLUGIN_ABI_MAJOR;
          ctx.abi_minor = GRIDLOCK_PLUGIN_ABI_MINOR;
          ctx.surface = GRIDLOCK_SURFACE_CALL_STACK;
          ctx.rank = rank;
          ctx.frame_level = entry.level;
          ctx.line = (entry.line > 0) ? entry.line : -1;
          ctx.column = -1;
          ctx.bp_id = -1;
          ctx.address = entry.address;
          ctx.symbol_utf8 = fnUtf8.isEmpty() ? nullptr : fnUtf8.constData();
          ctx.file_utf8 = fileUtf8.isEmpty() ? nullptr : fileUtf8.constData();
          (void)m_pluginBridge->invokeContextAction(actId, ctx);
        });
      }
    }
  }
  return menu;
}

/**
 * @brief Applies active `ThemeManager` dark or light palette tokens to header, combobox, and table.
 */
void CallStackDockWidget::reloadStyle() {
  const auto pal = gridlock::core::ThemeManager::activePalette();
  const QFont uiF = gridlock::core::ThemeManager::uiFont();
  const int ctrlH = (std::max)(22, QFontMetrics(uiF).height() + 6);
  const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
  const QString uiPtStr = QString::number(uiF.pointSizeF(), 'g', 4);

  if (m_threadCombo) m_threadCombo->setMinimumHeight(ctrlH);
  if (m_commFilterCombo) m_commFilterCombo->setMinimumHeight(ctrlH);
  if (m_singleModeBtn) m_singleModeBtn->setMinimumHeight(ctrlH);
  if (m_mergedModeBtn) m_mergedModeBtn->setMinimumHeight(ctrlH);
  if (m_table) m_table->verticalHeader()->setDefaultSectionSize(ctrlH);

  // Style header bar, thread combobox, call-stack table, and section headers at the unified UI font scale.
  setStyleSheet(QStringLiteral(
      "#callStackHeaderBar { background-color: %1; border-bottom: 1px solid %2; font-family: %8; } "
      "#callStackHeaderBar QLabel { color: %3; font-family: %8; font-size: %9pt; font-weight: 600; background: transparent; padding: 0px 2px 0px 0px; } "
      "QComboBox#threadSelectorCombo, QComboBox#callStackCommFilterCombo { background-color: %4; color: %3; border: 1px solid %2; "
      "border-radius: 3px; padding: 0px 5px; min-height: %10px; font-family: %8; font-size: %9pt; } "
      "QComboBox#threadSelectorCombo:focus, QComboBox#callStackCommFilterCombo:focus { border: 1px solid %5; } "
      "QTableWidget#callStackTable, QTreeWidget#mergedCallStackTree { background-color: %4; alternate-background-color: %6; "
      "color: %3; gridline-color: %2; border: none; font-family: %8; font-size: %9pt; } "
      "QTableWidget#callStackTable::item { padding: 1px 3px; } "
      "QTableWidget#callStackTable::item:selected, QTreeWidget#mergedCallStackTree::item:selected { background-color: %5; color: %7; } "
      "QToolButton#callStackModeSingleBtn, QToolButton#callStackModeMergedBtn { background-color: %4; color: %3; "
      "border: 1px solid %2; border-radius: 3px; padding: 1px 5px; min-width: 0px; font-family: %8; font-size: %9pt; font-weight: 600; text-transform: none; } "
      "QToolButton#callStackModeSingleBtn:checked, QToolButton#callStackModeMergedBtn:checked { background-color: %5; color: %7; border-color: %5; } "
      "QCheckBox#callStackGroupSymbolCheck, QCheckBox#callStackCollapseOmpCheck { color: %3; font-family: %8; font-size: %9pt; spacing: 4px; padding: 0px 1px; background: transparent; } "
      "QHeaderView::section { background-color: %1; color: %3; border: none; "
      "border-right: 1px solid %2; border-bottom: 1px solid %2; padding: 3px 4px; "
      "font-family: %8; font-size: %9pt; font-weight: 600; }")
      .arg(pal.headerHex, pal.borderHex, pal.textHex, pal.canvasHex, pal.accentHex,
           pal.altRowHex, pal.accentTextHex, uiStack, uiPtStr)
      .arg(ctrlH));

  refreshActiveRowHighlight();
  updateHeaderLayout();
  rebalanceTableColumns();
  rebuildMergedTree();
}

void CallStackDockWidget::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  updateHeaderLayout();
  rebalanceTableColumns();
  QTimer::singleShot(0, this, [this]() {
    updateHeaderLayout();
    rebalanceTableColumns();
  });
}

void CallStackDockWidget::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  updateHeaderLayout();
  rebalanceTableColumns();
}

bool CallStackDockWidget::eventFilter(QObject* watched, QEvent* event) {
  if (m_table && watched == m_table->viewport() && event && event->type() == QEvent::Resize) {
    rebalanceTableColumns();
  }
  return QWidget::eventFilter(watched, event);
}

void CallStackDockWidget::updateHeaderLayout() {
  if (!m_headerBar || !m_modeRowLayout || !m_modeWrapRow || !m_modeWrapLayout ||
      !m_singleModeBtn || !m_mergedModeBtn || !m_collapseOmpCheck || !m_commFilterCombo) {
    return;
  }

  const int availW = (m_headerBar->width() > 0 ? m_headerBar->width() : width()) - 8;
  const int singleW = m_singleModeBtn->sizeHint().width();
  const int mergedW = m_mergedModeBtn->sizeHint().width();
  const int ompW = m_collapseOmpCheck->sizeHint().width();
  const int commMinW = m_mergedMode ? 84 : 0;
  const int neededSingleRowW = singleW + mergedW + ompW + commMinW + (m_mergedMode ? 12 : 8);
  const bool shouldWrap = (availW > 0 && availW < neededSingleRowW);

  if (m_modeRowStretch) {
    m_modeRowStretch->changeSize(0, 0,
                                 (!m_mergedMode || shouldWrap) ? QSizePolicy::Expanding : QSizePolicy::Fixed,
                                 QSizePolicy::Minimum);
  }

  if (shouldWrap != m_modeControlsWrapped) {
    m_modeControlsWrapped = shouldWrap;
    if (shouldWrap) {
      m_modeRowLayout->removeWidget(m_collapseOmpCheck);
      m_modeRowLayout->removeWidget(m_commFilterCombo);
      m_collapseOmpCheck->setParent(m_modeWrapRow);
      m_commFilterCombo->setParent(m_modeWrapRow);
      m_modeWrapLayout->insertWidget(0, m_collapseOmpCheck, 0);
      m_modeWrapLayout->insertWidget(1, m_commFilterCombo, 1);
      m_collapseOmpCheck->setVisible(true);
      m_commFilterCombo->setVisible(m_mergedMode);
      m_modeWrapRow->setVisible(true);
    } else {
      m_modeWrapLayout->removeWidget(m_collapseOmpCheck);
      m_modeWrapLayout->removeWidget(m_commFilterCombo);
      m_collapseOmpCheck->setParent(m_headerBar);
      m_commFilterCombo->setParent(m_headerBar);
      m_modeRowLayout->insertWidget(2, m_collapseOmpCheck, 0);
      m_modeRowLayout->insertWidget(3, m_commFilterCombo, 1);
      m_collapseOmpCheck->setVisible(true);
      m_commFilterCombo->setVisible(m_mergedMode);
      m_modeWrapRow->setVisible(false);
    }
    m_modeRowLayout->invalidate();
    m_modeWrapLayout->invalidate();
    if (auto* hl = m_headerBar->layout()) hl->activate();
  } else {
    m_commFilterCombo->setVisible(m_mergedMode);
    m_modeWrapRow->setVisible(m_modeControlsWrapped);
    if (auto* hl = m_headerBar->layout()) hl->invalidate();
  }
}

void CallStackDockWidget::rebalanceTableColumns() {
  if (!m_table || m_rebalancingColumns) return;
  QHeaderView* hdr = m_table->horizontalHeader();
  if (!hdr || m_table->columnCount() < 4) return;
  m_rebalancingColumns = true;

  hdr->ensurePolished();
  const QFontMetrics hdrFm = hdr->fontMetrics();
  const QFontMetrics cellFm = m_table->fontMetrics();

  const int vw = (m_table->viewport() && m_table->viewport()->width() > 0)
                     ? m_table->viewport()->width()
                     : (std::max)(width(), 240);

  // Size `#` and `Address` compactly so they never expand to push `Location`/`Address` off-screen.
  const int idealCol0 = (std::max)(hdrFm.horizontalAdvance(QStringLiteral("#")) + 12,
                                   cellFm.horizontalAdvance(QStringLiteral("▶ #99")) + 10);
  const int col0W = std::clamp(idealCol0, 28, (std::max)(28, (vw * 17) / 100));

  const int idealCol3 = (std::max)(hdrFm.horizontalAdvance(tr("Address")) + 12,
                                   cellFm.horizontalAdvance(QStringLiteral("0x00401183")) + 12);
  const int maxCol3 = (std::max)(56, (vw * 29) / 100);
  const int col3W = std::clamp(idealCol3, 52, maxCol3);

  const int rem = (std::max)(0, vw - col0W - col3W);
  const int minFuncW = (std::min)(rem / 2, (std::max)(36, hdrFm.horizontalAdvance(tr("Function")) + 8));
  const int minLocW = (std::min)(rem - minFuncW, (std::max)(34, hdrFm.horizontalAdvance(tr("Location")) + 8));

  int col1W = minFuncW;
  int col2W = minLocW;
  if (rem >= minFuncW + minLocW && rem > 0) {
    col1W = std::clamp((rem * 54) / 100, minFuncW, rem - minLocW);
    col2W = rem - col1W;
  } else if (rem > 0) {
    col1W = (rem * 54) / 100;
    col2W = rem - col1W;
  }

  m_table->setColumnWidth(0, col0W);
  m_table->setColumnWidth(1, col1W);
  m_table->setColumnWidth(2, col2W);
  m_table->setColumnWidth(3, col3W);
  m_rebalancingColumns = false;
}

void CallStackDockWidget::setMergedMode(bool merged) {
  m_mergedMode = merged;
  if (m_singleModeBtn) {
    const QSignalBlocker sb(m_singleModeBtn);
    m_singleModeBtn->setChecked(!merged);
  }
  if (m_mergedModeBtn) {
    const QSignalBlocker sb(m_mergedModeBtn);
    m_mergedModeBtn->setChecked(merged);
  }
  if (m_groupSymbolCheck) m_groupSymbolCheck->setVisible(merged);
  if (m_commFilterCombo) m_commFilterCombo->setVisible(merged);
  if (m_modeStack) m_modeStack->setCurrentIndex(merged ? 1 : 0);
  updateHeaderLayout();
  if (merged) rebuildMergedTree();
}

void CallStackDockWidget::setCommunicators(const QVector<gridlock::core::mpi::MpiCommunicatorInfo>& comms) {
  m_communicators = comms;
  if (m_commFilterCombo) {
    const QSignalBlocker sb(m_commFilterCombo);
    const QString prevId = m_activeCommId;
    m_commFilterCombo->clear();
    bool hasWorld = false;
    for (const auto& c : comms) {
      if (c.id == QLatin1String("MPI_COMM_WORLD")) {
        hasWorld = true;
        break;
      }
    }
    if (!hasWorld) {
      m_commFilterCombo->addItem(tr("All (MPI_COMM_WORLD)"), QStringLiteral("MPI_COMM_WORLD"));
    }
    for (const auto& c : comms) {
      m_commFilterCombo->addItem(c.label, c.id);
    }
    const int restoreIdx = prevId.isEmpty() ? 0 : m_commFilterCombo->findData(prevId);
    m_commFilterCombo->setCurrentIndex(restoreIdx >= 0 ? restoreIdx : 0);
  }
  if (!m_activeCommId.isEmpty()) {
    setActiveCommunicatorFilter(m_activeCommId);
  }
}

void CallStackDockWidget::setActiveCommunicatorFilter(const QString& commId) {
  const QString clean = commId.trimmed();
  if (clean.isEmpty() || clean == QLatin1String("MPI_COMM_WORLD")) {
    m_hasCommFilter = false;
    m_activeCommId.clear();
    m_commAllowedRanks.clear();
  } else {
    bool found = false;
    for (const auto& c : std::as_const(m_communicators)) {
      if (c.id == clean) {
        m_hasCommFilter = true;
        m_activeCommId = clean;
        m_commAllowedRanks = c.worldRankSet();
        found = true;
        break;
      }
    }
    if (!found) {
      m_hasCommFilter = false;
      m_activeCommId.clear();
      m_commAllowedRanks.clear();
    }
  }
  if (m_commFilterCombo) {
    const QSignalBlocker sb(m_commFilterCombo);
    const int idx = m_commFilterCombo->findData(m_activeCommId.isEmpty() ? QStringLiteral("MPI_COMM_WORLD")
                                                                         : m_activeCommId);
    if (idx >= 0) m_commFilterCombo->setCurrentIndex(idx);
  }
  rebuildParallelTrieFromRawStacks();
  if (m_mergedMode) rebuildMergedTree();
}

void CallStackDockWidget::rebuildParallelTrieFromRawStacks() {
  m_parallelTrie.clear();
  for (auto it = m_rawRankStacks.constBegin(); it != m_rawRankStacks.constEnd(); ++it) {
    if (m_hasCommFilter && !m_commAllowedRanks.contains(it.key())) continue;
    const QVector<StackFrameEntry> effective =
        m_collapseOmpRuntime ? gridlock::core::hpc::OmpdInspector::collapseRuntimeFrames(it.value())
                             : it.value();
    m_parallelTrie.updateRankStack(it.key(), effective);
  }
}

void CallStackDockWidget::setMergedStackGroupBySymbolOnly(bool symbolOnly) {
  m_parallelTrie.setGroupingMode(symbolOnly ? gridlock::core::hpc::StackGroupingMode::FunctionOnly
                                            : gridlock::core::hpc::StackGroupingMode::FunctionAndLocation);
  if (m_groupSymbolCheck && m_groupSymbolCheck->isChecked() != symbolOnly) {
    const QSignalBlocker sb(m_groupSymbolCheck);
    m_groupSymbolCheck->setChecked(symbolOnly);
  }
  rebuildMergedTree();
}

void CallStackDockWidget::setCollapseOpenMpRuntimeFrames(bool collapse) {
  m_collapseOmpRuntime = collapse;
  if (m_collapseOmpCheck && m_collapseOmpCheck->isChecked() != collapse) {
    const QSignalBlocker sb(m_collapseOmpCheck);
    m_collapseOmpCheck->setChecked(collapse);
  }
  setStackFrames(m_rawFrames, m_activeFrameLevel);
  if (!m_rawRankStacks.isEmpty()) {
    rebuildParallelTrieFromRawStacks();
    if (m_mergedMode) rebuildMergedTree();
  }
}

void CallStackDockWidget::updateParallelRankStack(int rank, const QVector<StackFrameEntry>& frames) {
  m_rawRankStacks.insert(rank, frames);
  if (m_hasCommFilter && !m_commAllowedRanks.contains(rank)) {
    m_parallelTrie.removeRank(rank);
  } else {
    const QVector<StackFrameEntry> effective =
        m_collapseOmpRuntime ? gridlock::core::hpc::OmpdInspector::collapseRuntimeFrames(frames)
                             : frames;
    m_parallelTrie.updateRankStack(rank, effective);
  }
  if (m_mergedMode) rebuildMergedTree();
}

void CallStackDockWidget::removeParallelRank(int rank) {
  m_rawRankStacks.remove(rank);
  m_parallelTrie.removeRank(rank);
  if (m_mergedMode) rebuildMergedTree();
}

void CallStackDockWidget::rebuildMergedTree() {
  if (!m_mergedTree) return;
  const QSignalBlocker blocker(m_mergedTree);
  m_mergedTree->clear();

  int totalRanks = 0;
  const auto root = m_parallelTrie.buildMergedTree(&totalRanks);
  if (!root || totalRanks <= 0) return;

  const auto& tm = gridlock::core::ThemeManager::instance();
  const auto pal = tm.paletteForTheme(tm.activeThemeId());
  const QColor normalFg(pal.textHex);
  const QColor mutedFg(pal.mutedTextHex);
  const QColor divergedFg(pal.warningHex);
  const QColor fullFg(pal.successHex);

  auto formatRankBadge = [](const QString& rankRanges, int count, int total) -> QString {
    if (count == 1) {
      return QStringLiteral("Rank %1 (%2/%3)").arg(rankRanges).arg(count).arg(total);
    }
    return QStringLiteral("Ranks %1 (%2/%3)").arg(rankRanges).arg(count).arg(total);
  };

  std::function<void(const std::shared_ptr<gridlock::core::hpc::ParallelStackNode>&, QTreeWidgetItem*)> populate =
      [&](const std::shared_ptr<gridlock::core::hpc::ParallelStackNode>& node, QTreeWidgetItem* parentItem) {
        for (const auto& ch : node->children) {
          auto* item = parentItem ? new QTreeWidgetItem(parentItem) : new QTreeWidgetItem(m_mergedTree);
          const bool isOmpFoldMarker = (ch->file == QLatin1String("<openmp-runtime>"));
          const QString baseFile = ch->file.isEmpty() ? QString() : QFileInfo(ch->file).fileName();
          const QString locText = (!baseFile.isEmpty() && ch->line > 0)
                                      ? QStringLiteral("%1:%2").arg(baseFile).arg(ch->line)
                                      : (!baseFile.isEmpty() ? baseFile : QStringLiteral("<unknown>"));
          const QString rankList = ch->formattedRankRanges();
          const QString ratioText = formatRankBadge(rankList, ch->ranks.size(), totalRanks);
          const QString tip = QStringLiteral("%1 (%2)\nRanks: %3 (%4 of %5)")
                                  .arg(ch->function)
                                  .arg(locText)
                                  .arg(rankList)
                                  .arg(ch->ranks.size())
                                  .arg(totalRanks);

          item->setText(0, ch->function);
          item->setText(1, ratioText);
          item->setText(2, locText);
          for (int c = 0; c < 3; ++c) {
            item->setToolTip(c, tip);
            item->setForeground(
                c, isOmpFoldMarker ? mutedFg : (c == 1 ? (ch->isDiverged(totalRanks) ? divergedFg : fullFg) : normalFg));
            if (isOmpFoldMarker) {
              QFont mf = item->font(c);
              mf.setItalic(true);
              item->setFont(c, mf);
            }
          }
          if (!isOmpFoldMarker && ch->isDiverged(totalRanks)) {
            QFont f = item->font(0);
            f.setBold(true);
            item->setFont(0, f);
          }
          item->setData(0, Qt::UserRole, ch->representativeRank);
          item->setData(0, Qt::UserRole + 1, ch->representativeFrameLevel);
          item->setData(0, Qt::UserRole + 2, ch->file);
          item->setData(0, Qt::UserRole + 3, ch->line);
          item->setData(0, Qt::UserRole + 4, static_cast<qulonglong>(ch->address));
          populate(ch, item);
        }
      };

  populate(root, nullptr);
  m_mergedTree->expandAll();
  m_mergedTree->resizeColumnToContents(0);
  m_mergedTree->resizeColumnToContents(1);
  m_mergedTree->setColumnWidth(0, (std::max)(m_mergedTree->columnWidth(0) + 12, 112));
  m_mergedTree->setColumnWidth(1, (std::max)(m_mergedTree->columnWidth(1) + 10, 110));
}

void CallStackDockWidget::setHybridContextLabel(const QString& context) {
  m_hybridContextLabel = context.trimmed();
  if (m_threadCombo) {
    m_threadCombo->setToolTip(m_hybridContextLabel.isEmpty()
                                  ? tr("Active thread selector")
                                  : tr("Hybrid Context: %1").arg(m_hybridContextLabel));
  }
}

}  // namespace gridlock::ui
