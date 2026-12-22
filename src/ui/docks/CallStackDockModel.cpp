/**
 * @file CallStackDockModel.cpp
 * @brief Thread/frame population, row activation, plugin context menus, OpenMP runtime collapsing,
 *        MPI communicator filtering, and STAT-style merged parallel call-stack trie rendering
 *        for `CallStackDockWidget`.
 */

#include "CallStackDockWidget.hpp"

#include "../../core/hpc/openmp/OmpdInspector.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../../core/plugins/PluginHostBridge.hpp"

#include <algorithm>
#include <functional>
#include <memory>
#include <utility>

#include <QApplication>
#include <QBrush>
#include <QClipboard>
#include <QColor>
#include <QFileInfo>
#include <QFont>
#include <QMenu>
#include <QSignalBlocker>
#include <QTreeWidgetItem>

namespace gridlock::ui {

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

}  // namespace gridlock::ui
