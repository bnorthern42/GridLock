/**
 * @file CallStackDockWidget.cpp
 * @brief UI construction, theme styling, and responsive header/column layout for
 *        `CallStackDockWidget` (data models and merged parallel stack trie live in
 *        `CallStackDockModel.cpp`).
 */

#include "CallStackDockWidget.hpp"

#include "../../core/managers/ThemeManager.hpp"
#include "../widgets/EmptyStateItemView.hpp"

#include <algorithm>

#include <QAbstractItemView>
#include <QButtonGroup>
#include <QEvent>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QPointer>
#include <QResizeEvent>
#include <QShowEvent>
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

void CallStackDockWidget::setHybridContextLabel(const QString& context) {
  m_hybridContextLabel = context.trimmed();
  if (m_threadCombo) {
    m_threadCombo->setToolTip(m_hybridContextLabel.isEmpty()
                                  ? tr("Active thread selector")
                                  : tr("Hybrid Context: %1").arg(m_hybridContextLabel));
  }
}

}  // namespace gridlock::ui
