/**
 * @file DifferentialGrid.cpp
 * @brief Differential multi-rank variable grid implementation.
 *
 * Implements the DifferentialGrid table widget, which tracks watched expressions
 * across all active MPI ranks and detects statistical divergence using majority-vote
 * consensus highlighting.
 */

#include "DifferentialGrid.hpp"
#include "../../../core/analyzers/FloatingPointDiagnostics.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <algorithm>

#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QMenu>
#include <QPaintEvent>
#include <QPainter>
#include <QPalette>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QTextOption>
#include <QVBoxLayout>

namespace gridlock::ui {

namespace {
bool parseLeadingNumber(const QString& raw, double* outVal) {
    static const QRegularExpression kNumRe(QStringLiteral(R"(^\s*([-+]?(?:0x[0-9a-fA-F]+|\d+(?:\.\d+)?(?:[eE][-+]?\d+)?)))"));
    const QRegularExpressionMatch m = kNumRe.match(raw);
    if (!m.hasMatch()) return false;
    const QString tok = m.captured(1);
    bool ok = false;
    const double v = tok.contains(QLatin1String("0x"), Qt::CaseInsensitive) ? static_cast<double>(tok.toLongLong(&ok, 16)) : tok.toDouble(&ok);
    if (ok && outVal) *outVal = v;
    return ok;
}

void showGridFullValueDialog(DifferentialGrid* grid, int row, int col) {
    if (!grid || col < 1 || col >= grid->columnCount()) return;
    const QString colExpr = grid->horizontalHeaderItem(col) ? grid->horizontalHeaderItem(col)->text() : QStringLiteral("Watch");
    QString fullText;
    if (row >= 1 && row < grid->rowCount() && grid->item(row, col)) {
        fullText = grid->item(row, col)->text();
    } else {
        QStringList lines;
        for (int r = 1; r < grid->rowCount(); ++r) {
            const QString rankLbl = grid->verticalHeaderItem(r) ? grid->verticalHeaderItem(r)->text() : QStringLiteral("Rank %1").arg(r - 1);
            const QString val = grid->item(r, col) ? grid->item(r, col)->text() : QStringLiteral("-");
            lines << QStringLiteral("%1: %2").arg(rankLbl, val);
        }
        fullText = lines.join(QLatin1Char('\n'));
    }
    grid->setProperty("lastInspectedFullValue", fullText);
    auto* dlg = grid->findChild<QDialog*>(QStringLiteral("fullValueInspectorDialog"), Qt::FindDirectChildrenOnly);
    if (!dlg) {
        dlg = new QDialog(grid);
        dlg->setObjectName(QStringLiteral("fullValueInspectorDialog"));
        dlg->setModal(false);
        dlg->resize(560, 280);
        auto* v = new QVBoxLayout(dlg);
        v->setContentsMargins(10, 10, 10, 10);
        v->setSpacing(8);
        auto* edit = new QPlainTextEdit(dlg);
        edit->setObjectName(QStringLiteral("fullValueInspectorTextEdit"));
        edit->setReadOnly(true);
        edit->setWordWrapMode(QTextOption::WrapAnywhere);
        edit->setFont(gridlock::core::ThemeManager::codeFont());
        v->addWidget(edit, 1);
        auto* btnRow = new QHBoxLayout();
        btnRow->addStretch();
        auto* copyBtn = new QPushButton(QObject::tr("Copy to Clipboard"), dlg);
        copyBtn->setObjectName(QStringLiteral("fullValueInspectorCopyBtn"));
        QObject::connect(copyBtn, &QPushButton::clicked, dlg, [edit]() {
            QApplication::clipboard()->setText(edit->toPlainText());
        });
        auto* closeBtn = new QPushButton(QObject::tr("Close"), dlg);
        QObject::connect(closeBtn, &QPushButton::clicked, dlg, &QDialog::close);
        btnRow->addWidget(copyBtn);
        btnRow->addWidget(closeBtn);
        v->addLayout(btnRow);
    }
    dlg->setWindowTitle(row >= 1 ? QStringLiteral("Full Value - Rank %1: %2").arg(row - 1).arg(colExpr)
                                 : QStringLiteral("Full Values - %1 (All Ranks)").arg(colExpr));
    if (auto* edit = dlg->findChild<QPlainTextEdit*>(QStringLiteral("fullValueInspectorTextEdit"))) {
        edit->setPlainText(fullText);
    }
    dlg->show();
    dlg->raise();
}
}  // namespace

DifferentialGrid::DifferentialGrid(QWidget *parent) : QTableWidget(parent) {
    setAccessibleName(tr("Watch expressions"));
    setFrameShape(QFrame::NoFrame);
    setAlternatingRowColors(true);
    setTextElideMode(Qt::ElideRight);
    horizontalHeader()->setVisible(true);
    horizontalHeader()->setMinimumSectionSize(64);
    horizontalHeader()->setDefaultSectionSize(96);
    horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    horizontalHeader()->setStretchLastSection(true);
    horizontalHeader()->setTextElideMode(Qt::ElideRight);
    verticalHeader()->setDefaultSectionSize(
        (std::max)(22, QFontMetrics(gridlock::core::ThemeManager::codeFont()).height() + 6));

    setContextMenuPolicy(Qt::CustomContextMenu);
    horizontalHeader()->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(this, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        const QModelIndex idx = indexAt(pos);
        showWatchContextMenu(idx.isValid() ? idx.row() : currentRow(),
                             idx.isValid() ? idx.column() : currentColumn(),
                             viewport()->mapToGlobal(pos));
    });
    connect(horizontalHeader(), &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        const int col = horizontalHeader()->logicalIndexAt(pos);
        showWatchContextMenu(-1, col >= 0 ? col : currentColumn(), horizontalHeader()->mapToGlobal(pos));
    });
    connect(this, &QTableWidget::cellActivated, this, [this](int row, int col) {
        if (row >= 1 && col >= 1) showGridFullValueDialog(this, row, col);
    });

    reloadStyle();
    connect(&gridlock::core::ThemeManager::instance(),
            &gridlock::core::ThemeManager::themeChanged,
            this, [this](const QString&) {
                gridlock::core::ThemeManager::syncOrDeferTheme(this, [this]() { reloadStyle(); });
            });

    // Seed initial row/col for inline watch input
    setRowCount(1);
    setColumnCount(1);
    setVerticalHeaderItem(0, new QTableWidgetItem("Add Watch ->"));
    setHorizontalHeaderItem(0, new QTableWidgetItem("New Variable"));
    setItem(0, 0, new QTableWidgetItem(""));
    setColumnWidth(0, 140);
    
    connect(this, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        if (row >= 1) emit rankFocusRequested(row - 1);
    });
    // When user types an expression in cell (0, 0), dispatch watchVariableAdded
    connect(this, &QTableWidget::cellChanged, this, [this](int row, int col) {
        if (row == 0 && col == 0) {
            QTableWidgetItem* cell = item(row, col);
            if (!cell) return;
            QString newVarName = cell->text().trimmed();
            if (!newVarName.isEmpty() && newVarName != "...") {
                emit watchVariableAdded(newVarName);
                this->blockSignals(true);
                cell->setText("...");
                this->blockSignals(false);
            }
        }
    });
}

QString DifferentialGrid::emptyPlaceholderText() const {
    return QStringLiteral("No watch expressions - enter a C/C++ expression above and click + Watch");
}

void DifferentialGrid::paintEvent(QPaintEvent* event) {
    QTableWidget::paintEvent(event);
    if (!getWatchExpressions().empty() || !viewport()) return;
    QPainter p(viewport());
    QColor muted = palette().color(QPalette::Text);
    muted.setAlpha(140);
    p.setPen(muted);
    QRect r = viewport()->rect().adjusted(14, isRowHidden(0) ? 12 : 30, -14, -12);
    p.drawText(r, Qt::AlignCenter | Qt::TextWordWrap, emptyPlaceholderText());
}

void DifferentialGrid::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Delete && currentColumn() >= 1) {
        removeWatchColumn(currentColumn());
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Copy)) {
        if (const QTableWidgetItem* it = currentItem(); it && currentRow() >= 1 && currentColumn() >= 1) {
            QApplication::clipboard()->setText(it->text());
            event->accept();
            return;
        }
    }
    QTableWidget::keyPressEvent(event);
}

void DifferentialGrid::showWatchContextMenu(int row, int col, const QPoint& globalPos) {
    const QString colExpr = (col >= 1 && horizontalHeaderItem(col)) ? horizontalHeaderItem(col)->text() : QString();
    const QString cellVal = (row >= 1 && col >= 1 && item(row, col)) ? item(row, col)->text() : QString();
    const int rankId = (row >= 1) ? (row - 1) : -1;
    QMenu menu(this);
    QAction* focusRankAct = nullptr;
    if (rankId >= 0) {
        focusRankAct = menu.addAction(tr("Focus Rank %1 (Source & Call Stack)").arg(rankId));
        focusRankAct->setObjectName(QStringLiteral("diffGridFocusRankAction"));
        menu.addSeparator();
    }
    QAction* inspectAct = menu.addAction(tr("Inspect Full Value..."));
    inspectAct->setEnabled(col >= 1);
    QAction* copyAct = menu.addAction(tr("Copy Value (Ctrl+C)"));
    copyAct->setEnabled(!cellVal.isEmpty());
    QAction* rmColAct = menu.addAction(colExpr.isEmpty() ? QStringLiteral("Remove Watch Column (Del)")
                                                         : QStringLiteral("Remove Watch Column '%1' (Del)").arg(colExpr));
    rmColAct->setEnabled(col >= 1);
    QAction* clearAct = menu.addAction(tr("Clear All Watches"));
    clearAct->setEnabled(columnCount() > 1);
    menu.addSeparator();
    QAction* plotAct = menu.addAction(tr("Plot 1D/2D Array..."));
    plotAct->setEnabled(!colExpr.isEmpty());
    QAction* graphAct = menu.addAction(tr("Graph Pointer / Struct..."));
    graphAct->setEnabled(!colExpr.isEmpty());

    QAction* chosen = menu.exec(globalPos);
    if (chosen && chosen == focusRankAct && rankId >= 0) emit rankFocusRequested(rankId);
    else if (chosen == inspectAct && col >= 1) showGridFullValueDialog(this, row, col);
    else if (chosen == copyAct && !cellVal.isEmpty()) QApplication::clipboard()->setText(cellVal);
    else if (chosen == rmColAct && col >= 1) removeWatchColumn(col);
    else if (chosen == clearAct) clearWatches();
    else if (chosen == plotAct && !colExpr.isEmpty()) emit plotArrayRequested(colExpr);
    else if (chosen == graphAct && !colExpr.isEmpty()) emit graphPointerRequested(colExpr, cellVal);
}

bool DifferentialGrid::horizontalHeaderStretchEnabled() const {
    return horizontalHeader() != nullptr &&
           horizontalHeader()->sectionResizeMode(0) == QHeaderView::Stretch;
}

void DifferentialGrid::ensureColumnStatsCapacity(int cols) {
    if (m_columnStats.size() < cols) m_columnStats.resize(cols);
}

void DifferentialGrid::rebuildColumnIndexMap() {
    m_colByName.clear();
    for (int c = 1; c < columnCount(); ++c) {
        if (const QTableWidgetItem* hdr = horizontalHeaderItem(c)) {
            m_colByName.insert(hdr->text(), c);
        }
    }
    m_columnStats.resize(columnCount());
}

void DifferentialGrid::setVariableData(int rankId, const QHash<QString, QString>& variables) {
    if (rankId < 0 || variables.isEmpty()) return;
    const bool prevUpdates = updatesEnabled();
    if (prevUpdates) setUpdatesEnabled(false);
    for (auto it = variables.constBegin(); it != variables.constEnd(); ++it) {
        updateVariableDisplay(rankId, it.key(), it.value());
    }
    if (prevUpdates) setUpdatesEnabled(true);
}

void DifferentialGrid::addVariableColumn(const QString& name) {
    horizontalHeader()->setVisible(true);
    verticalHeader()->setVisible(true);
    int col = m_colByName.value(name, -1);
    if (col < 1 || col >= columnCount() || !horizontalHeaderItem(col) || horizontalHeaderItem(col)->text() != name) {
        col = -1;
        for (int c = 0; c < columnCount(); ++c) {
            if (horizontalHeaderItem(c) && horizontalHeaderItem(c)->text() == name) { col = c; break; }
        }
    }
    if (col == -1) {
        const bool prevSignals = blockSignals(true);
        col = columnCount();
        setColumnCount(col + 1);
        auto* hdrItem = new QTableWidgetItem(name);
        hdrItem->setToolTip(name);
        setHorizontalHeaderItem(col, hdrItem);
        for (int r = 0; r < rowCount(); ++r) setItem(r, col, new QTableWidgetItem("-"));
        m_colByName.insert(name, col);
        ensureColumnStatsCapacity(columnCount());
        blockSignals(prevSignals);
    }
    if (viewport()) viewport()->update();
}

bool DifferentialGrid::removeWatchColumn(int col) {
    if (col < 1 || col >= columnCount()) return false;
    const QString removedName = horizontalHeaderItem(col) ? horizontalHeaderItem(col)->text() : QString();
    removeColumn(col);
    if (col < m_columnStats.size()) m_columnStats.removeAt(col);
    rebuildColumnIndexMap();
    if (columnCount() <= 1 && isColumnHidden(0)) {
        horizontalHeader()->setVisible(false);
        verticalHeader()->setVisible(false);
    }
    if (!removedName.isEmpty()) emit watchVariableRemoved(removedName);
    if (viewport()) viewport()->update();
    return true;
}

bool DifferentialGrid::removeWatchExpression(const QString& name) {
    const int col = m_colByName.value(name, -1);
    if (col >= 1 && col < columnCount() && horizontalHeaderItem(col) && horizontalHeaderItem(col)->text() == name) {
        return removeWatchColumn(col);
    }
    for (int c = 1; c < columnCount(); ++c) {
        if (horizontalHeaderItem(c) && horizontalHeaderItem(c)->text() == name) return removeWatchColumn(c);
    }
    return false;
}

std::vector<std::string> DifferentialGrid::getWatchExpressions() const {
    std::vector<std::string> watches;
    for (int c = 1; c < columnCount(); ++c) {
        if (auto* item = horizontalHeaderItem(c)) watches.push_back(item->text().toStdString());
    }
    return watches;
}

void DifferentialGrid::clearWatches() {
    const auto prior = getWatchExpressions();
    const bool prevSignals = blockSignals(true);
    setColumnCount(1);
    setHorizontalHeaderItem(0, new QTableWidgetItem("New Variable"));
    setRowCount(1);
    setItem(0, 0, new QTableWidgetItem(""));
    m_colByName.clear();
    m_columnStats.clear();
    m_columnStats.resize(1);
    blockSignals(prevSignals);
    if (isColumnHidden(0)) {
        horizontalHeader()->setVisible(false);
        verticalHeader()->setVisible(false);
    }
    for (const auto& w : prior) emit watchVariableRemoved(QString::fromStdString(w));
    if (viewport()) viewport()->update();
}

void DifferentialGrid::resetWatchValues(int rankCount) {
    const int cleanRanks = (std::max)(0, rankCount);
    const bool prevSignals = blockSignals(true);
    const bool prevUpdates = updatesEnabled();
    if (prevUpdates) setUpdatesEnabled(false);
    setRowCount(1 + cleanRanks);
    setVerticalHeaderItem(0, new QTableWidgetItem(QStringLiteral("Add Watch ->")));
    if (!item(0, 0)) setItem(0, 0, new QTableWidgetItem(QString()));
    for (int c = 1; c < columnCount(); ++c) {
        setItem(0, c, new QTableWidgetItem(QStringLiteral("-")));
    }
    for (int r = 1; r <= cleanRanks; ++r) {
        setVerticalHeaderItem(r, new QTableWidgetItem(QStringLiteral("Rank %1").arg(r - 1)));
        for (int c = 0; c < columnCount(); ++c) {
            setItem(r, c, new QTableWidgetItem(QStringLiteral("-")));
        }
    }
    ensureColumnStatsCapacity(columnCount());
    for (int c = 0; c < m_columnStats.size(); ++c) {
        m_columnStats[c] = ColumnStats{};
    }
    if (prevUpdates) setUpdatesEnabled(true);
    blockSignals(prevSignals);
    applyRankRowFilter();
    if (viewport()) viewport()->update();
}

void DifferentialGrid::setRankFilter(const QSet<int>& allowedWorldRanks, const QString& commId) {
    if (commId == QLatin1String("MPI_COMM_WORLD")) {
        clearRankFilter();
        return;
    }
    m_hasRankFilter = true;
    m_activeCommId = commId;
    m_allowedWorldRanks = allowedWorldRanks;
    applyRankRowFilter();
}

void DifferentialGrid::clearRankFilter() {
    if (!m_hasRankFilter && m_activeCommId.isEmpty()) return;
    m_hasRankFilter = false;
    m_activeCommId.clear();
    m_allowedWorldRanks.clear();
    applyRankRowFilter();
}

int DifferentialGrid::visibleRankRowCount() const {
    int visible = 0;
    for (int r = 1; r < rowCount(); ++r) {
        if (!isRowHidden(r)) ++visible;
    }
    return visible;
}

void DifferentialGrid::applyRankRowFilter() {
    for (int r = 1; r < rowCount(); ++r) {
        const int worldRank = r - 1;
        const bool hide = m_hasRankFilter && !m_allowedWorldRanks.contains(worldRank);
        setRowHidden(r, hide);
    }
    if (viewport()) viewport()->update();
}

void DifferentialGrid::styleCellForColumn(int row, int col, const QString& varName,
                                          const ColumnStats& stats, bool hasRank0Num,
                                          double rank0Num, const QColor& divFg) {
    QTableWidgetItem* it = item(row, col);
    if (!it) return;
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QString val = it->text();
    const bool hasDivergence = (stats.valueCounts.size() > 1);
    const bool divergent = (val != QLatin1String("-") && val != stats.majorityStr && hasDivergence);
    const auto fpDiag = (val != QLatin1String("-") && val != QLatin1String("<Out of Scope>"))
                            ? gridlock::core::analyzers::FloatingPointDiagnostics::analyzeVariableFpDiagnostic(
                                  varName, QString(), val)
                            : std::nullopt;
    if (fpDiag.has_value() && fpDiag->severity == gridlock::core::analyzers::FpDiagSeverity::Critical) {
        it->setBackground(QColor(pal.errorBgHex));
        it->setForeground(QColor(pal.errorHex));
    } else if (divergent) {
        it->setBackground(QColor(pal.errorBgHex));
        it->setForeground(divFg);
    } else if (fpDiag.has_value()) {
        it->setBackground(QColor(pal.warningBgHex));
        it->setForeground(QColor(pal.warningHex));
    } else {
        it->setBackground(QBrush());
        it->setForeground(val == QLatin1String("<Out of Scope>") ? QBrush(QColor(pal.mutedTextHex)) : QBrush());
    }
    QString tip = QStringLiteral("Rank %1: %2 = %3").arg(row - 1).arg(varName, val);
    if (fpDiag.has_value()) {
        tip += QStringLiteral("\nFP Diagnostic %1: %2").arg(fpDiag->badge, fpDiag->message);
    }
    double curNum = 0.0;
    if (row > 1 && hasRank0Num && val != QLatin1String("-") && parseLeadingNumber(val, &curNum)) {
        const double delta = curNum - rank0Num;
        tip += QStringLiteral("\nDelta vs Rank 0 (%1): %2%3")
                   .arg(stats.rank0Str, delta >= 0.0 ? QStringLiteral("+") : QString())
                   .arg(delta);
    }
    if (!stats.majorityStr.isEmpty() && hasDivergence) {
        tip += divergent ? QStringLiteral("\nConsensus: %1 (DIVERGENT)").arg(stats.majorityStr)
                         : QStringLiteral("\nMatches consensus (%1)").arg(stats.majorityStr);
    }
    it->setToolTip(tip);
}

void DifferentialGrid::updateVariableDisplay(int rankId, const QString& varName, const QString& value) {
    if (rankId < 0) return;
    horizontalHeader()->setVisible(true);
    verticalHeader()->setVisible(true);
    const int targetRow = rankId + 1;
    const bool prevSignals = blockSignals(true);

    int col = m_colByName.value(varName, -1);
    if (col < 1 || col >= columnCount() || !horizontalHeaderItem(col) || horizontalHeaderItem(col)->text() != varName) {
        col = -1;
        for (int c = 1; c < columnCount(); ++c) {
            if (horizontalHeaderItem(c) && horizontalHeaderItem(c)->text() == varName) {
                col = c;
                m_colByName.insert(varName, c);
                break;
            }
        }
    }
    if (col == -1) {
        col = columnCount();
        setColumnCount(col + 1);
        auto* hdrItem = new QTableWidgetItem(varName);
        hdrItem->setToolTip(varName);
        setHorizontalHeaderItem(col, hdrItem);
        for (int r = 0; r < rowCount(); ++r) setItem(r, col, new QTableWidgetItem("-"));
        m_colByName.insert(varName, col);
        QTableWidgetItem* inputCell = item(0, 0);
        if (inputCell && inputCell->text() == "...") inputCell->setText("");
    }
    if (targetRow >= rowCount()) {
        const int oldRow = rowCount();
        setRowCount(targetRow + 1);
        for (int r = oldRow; r <= targetRow; ++r) {
            setVerticalHeaderItem(r, new QTableWidgetItem(QString("Rank %1").arg(r - 1)));
            for (int c = 0; c < columnCount(); ++c) setItem(r, c, new QTableWidgetItem("-"));
            if (m_hasRankFilter && !m_allowedWorldRanks.contains(r - 1)) {
                setRowHidden(r, true);
            }
        }
    }
    ensureColumnStatsCapacity(columnCount());

    QTableWidgetItem* cellItem = item(targetRow, col);
    const QString oldVal = cellItem ? cellItem->text() : QStringLiteral("-");
    if (!cellItem) { cellItem = new QTableWidgetItem(value); setItem(targetRow, col, cellItem); }
    else if (oldVal != value) cellItem->setText(value);

    QFont font = cellItem->font();
    font.setItalic(value == "<Out of Scope>");
    cellItem->setFont(font);

    // Incremental O(1) hash-bucket frequency update for column consensus.
    ColumnStats& stats = m_columnStats[col];
    const QString prevMajority = stats.majorityStr;
    const bool prevDivergence = (stats.valueCounts.size() > 1);
    const QString prevRank0 = stats.rank0Str;
    if (oldVal != value) {
        if (oldVal != QLatin1String("-")) {
            auto it = stats.valueCounts.find(oldVal);
            if (it != stats.valueCounts.end()) {
                if (--it.value() <= 0) stats.valueCounts.erase(it);
            }
        }
        if (value != QLatin1String("-")) {
            ++stats.valueCounts[value];
        }
        if (targetRow == 1) stats.rank0Str = value;
        stats.majorityStr.clear();
        stats.maxCount = 0;
        for (auto it = stats.valueCounts.constBegin(); it != stats.valueCounts.constEnd(); ++it) {
            const bool better = (it.value() > stats.maxCount) ||
                                (it.value() == stats.maxCount &&
                                 (it.key() == stats.rank0Str ||
                                  (stats.majorityStr != stats.rank0Str && it.key() < stats.majorityStr)));
            if (better) {
                stats.maxCount = it.value();
                stats.majorityStr = it.key();
            }
        }
    }

    const bool nowDivergence = (stats.valueCounts.size() > 1);
    const bool columnWideChange = (stats.majorityStr != prevMajority) ||
                                  (nowDivergence != prevDivergence) ||
                                  (targetRow == 1 && stats.rank0Str != prevRank0);
    if (columnWideChange) {
        updateColumnHighlights(col);
    } else {
        const auto pal = gridlock::core::ThemeManager::activePalette();
        const QColor divFg(pal.errorHex);
        double rank0Num = 0.0;
        const bool hasRank0Num = (stats.rank0Str != QLatin1String("-")) && parseLeadingNumber(stats.rank0Str, &rank0Num);
        styleCellForColumn(targetRow, col, varName, stats, hasRank0Num, rank0Num, divFg);
    }
    blockSignals(prevSignals);
}

void DifferentialGrid::updateColumnHighlights(int col) {
    if (col < 1 || col >= columnCount()) return;
    ensureColumnStatsCapacity(columnCount());
    const bool prevSignals = blockSignals(true);
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QColor divFg(pal.errorHex);
    const QString varName = horizontalHeaderItem(col) ? horizontalHeaderItem(col)->text() : QString();

    ColumnStats& stats = m_columnStats[col];
    stats.valueCounts.clear();
    stats.majorityStr.clear();
    stats.maxCount = 0;
    stats.rank0Str = (rowCount() > 1 && item(1, col)) ? item(1, col)->text() : QString();
    for (int row = 1; row < rowCount(); ++row) {
        if (const QTableWidgetItem* it = item(row, col); it && it->text() != QLatin1String("-")) {
            ++stats.valueCounts[it->text()];
        }
    }
    for (auto it = stats.valueCounts.constBegin(); it != stats.valueCounts.constEnd(); ++it) {
        const bool better = (it.value() > stats.maxCount) ||
                            (it.value() == stats.maxCount &&
                             (it.key() == stats.rank0Str ||
                              (stats.majorityStr != stats.rank0Str && it.key() < stats.majorityStr)));
        if (better) {
            stats.maxCount = it.value();
            stats.majorityStr = it.key();
        }
    }
    double rank0Num = 0.0;
    const bool hasRank0Num = (stats.rank0Str != QLatin1String("-")) && parseLeadingNumber(stats.rank0Str, &rank0Num);

    for (int row = 1; row < rowCount(); ++row) {
        styleCellForColumn(row, col, varName, stats, hasRank0Num, rank0Num, divFg);
    }
    blockSignals(prevSignals);
}

void DifferentialGrid::updateHighlights() {
    const bool prevUpdates = updatesEnabled();
    if (prevUpdates) setUpdatesEnabled(false);
    for (int col = 1; col < columnCount(); ++col) {
        updateColumnHighlights(col);
    }
    if (prevUpdates) setUpdatesEnabled(true);
}

/**
 * @brief Returns active table canvas background color according to the theme.
 */
QColor DifferentialGrid::activeCanvasBackgroundColor() const {
    return palette().color(QPalette::Base);
}

/**
 * @brief Reloads widget styling according to the active theme palette.
 */
void DifferentialGrid::reloadStyle() {
    auto& tm = gridlock::core::ThemeManager::instance();
    const auto pal = tm.paletteForTheme(tm.activeThemeId());
    const QColor canvasColor(pal.canvasHex);
    const QColor headerColor(pal.headerHex);
    const QColor textColor(pal.textHex);
    const QColor altColor(pal.altRowHex);
    const QColor selBgColor(pal.selectionBgHex);
    const QColor selFgColor(pal.selectionTextHex);

    QPalette p = palette();
    p.setColor(QPalette::Base, canvasColor);
    p.setColor(QPalette::AlternateBase, altColor);
    p.setColor(QPalette::Window, canvasColor);
    p.setColor(QPalette::Button, headerColor);
    p.setColor(QPalette::Text, textColor);
    p.setColor(QPalette::WindowText, textColor);
    p.setColor(QPalette::ButtonText, textColor);
    p.setColor(QPalette::Highlight, selBgColor);
    p.setColor(QPalette::HighlightedText, selFgColor);
    setPalette(p);

    QPalette hp = p;
    hp.setColor(QPalette::Window, headerColor);
    hp.setColor(QPalette::Base, headerColor);
    hp.setColor(QPalette::Button, headerColor);

    if (viewport()) {
        viewport()->setAutoFillBackground(true);
        viewport()->setPalette(p);
    }
    if (verticalHeader()) {
        verticalHeader()->setAutoFillBackground(true);
        verticalHeader()->setPalette(hp);
        if (verticalHeader()->viewport()) {
            verticalHeader()->viewport()->setAutoFillBackground(true);
            verticalHeader()->viewport()->setPalette(hp);
        }
    }
    if (horizontalHeader()) {
        horizontalHeader()->setAutoFillBackground(true);
        horizontalHeader()->setPalette(hp);
        if (horizontalHeader()->viewport()) {
            horizontalHeader()->viewport()->setAutoFillBackground(true);
            horizontalHeader()->viewport()->setPalette(hp);
        }
    }

    const QString qss = QStringLiteral(
        "QTableWidget, QTableView { background-color: %1; alternate-background-color: %2; "
        "color: %3; border: none; gridline-color: %4; selection-background-color: %6; selection-color: %7; } "
        "QTableWidget::item { padding: 1px 4px; } "
        "QTableWidget::item:selected, QTableWidget::item:selected:active, QTableWidget::item:selected:!active { "
        "background-color: %6; color: %7; } "
        "QHeaderView, QHeaderView:vertical, QHeaderView:horizontal { background-color: %5; color: %3; border: none; } "
        "QHeaderView::section { background-color: %5; color: %3; padding: 2px 6px; "
        "border: 0px; border-right: 1px solid %4; border-bottom: 1px solid %4; font-weight: 600; } "
        "QTableCornerButton::section { background-color: %5; border: 0px; border-right: 1px solid %4; border-bottom: 1px solid %4; }")
        .arg(pal.canvasHex, altColor.name(), pal.textHex, pal.borderHex, pal.headerHex,
             pal.selectionBgHex, pal.selectionTextHex);
    if (styleSheet() != qss) {
        setStyleSheet(qss);
        if (QStyle* st = style()) {
            st->unpolish(this);
            st->polish(this);
        }
    }

    updateHighlights();
    update();
    if (viewport()) viewport()->update();
    if (horizontalHeader()) horizontalHeader()->update();
    if (verticalHeader()) verticalHeader()->update();
}

void DifferentialGrid::setOpenMpTeamThreadMode(int mpiRank, uint64_t teamId, int threadCount) {
    m_ompTeamMode = true;
    m_ompMpiRank = (std::max)(0, mpiRank);
    m_ompTeamId = teamId;
    const int safeThreads = (std::clamp)(threadCount, 1, 256);

    if (auto* hdr = horizontalHeaderItem(0)) {
        hdr->setText(tr("OMP Thread (R%1 Team #%2)").arg(m_ompMpiRank).arg(m_ompTeamId));
    }
    setRowCount(safeThreads + 1);
    for (int tid = 0; tid < safeThreads; ++tid) {
        const int row = tid + 1;
        auto* idItem = item(row, 0);
        if (!idItem) {
            idItem = new QTableWidgetItem();
            setItem(row, 0, idItem);
        }
        idItem->setText(QStringLiteral("R%1 / T%2").arg(m_ompMpiRank).arg(tid));
        idItem->setData(Qt::UserRole, tid);
        setRowHidden(row, false);
    }
    updateHighlights();
}

void DifferentialGrid::clearOpenMpTeamThreadMode() {
    m_ompTeamMode = false;
    m_ompMpiRank = 0;
    m_ompTeamId = 0;
    if (auto* hdr = horizontalHeaderItem(0)) {
        hdr->setText(tr("Rank"));
    }
    for (int row = 1; row < rowCount(); ++row) {
        if (auto* idItem = item(row, 0)) {
            idItem->setText(QStringLiteral("Rank %1").arg(row - 1));
            idItem->setData(Qt::UserRole, row - 1);
        }
    }
    applyRankRowFilter();
    updateHighlights();
}

void DifferentialGrid::updateOpenMpThreadVariable(int ompTid, const QString& varName, const QString& value) {
    if (ompTid < 0 || ompTid >= 256) return;
    if (!m_ompTeamMode) {
        setOpenMpTeamThreadMode(0, 0, ompTid + 1);
    } else if (ompTid + 1 >= rowCount()) {
        setOpenMpTeamThreadMode(m_ompMpiRank, m_ompTeamId, ompTid + 1);
    }
    updateVariableDisplay(ompTid, varName, value);
    if (auto* idItem = item(ompTid + 1, 0)) {
        idItem->setText(QStringLiteral("R%1 / T%2").arg(m_ompMpiRank).arg(ompTid));
        idItem->setData(Qt::UserRole, ompTid);
    }
}

bool DifferentialGrid::populateFortranSlice(int rankId,
                                            const QString& sliceExpr,
                                            const core::hpc::FortranArrayDescriptor& desc,
                                            const QVector<QString>& flatColumnMajorValues) {
    if (rankId < 0 || rankId >= 256) return false;
    const auto slice = core::hpc::FortranArrayDescriptorResolver::resolveSlice(sliceExpr, desc);
    if (!slice.valid) return false;
    for (int i = 0; i < slice.linearOffsets.size(); ++i) {
        const int64_t off = slice.linearOffsets[i];
        if (off < 0 || off >= flatColumnMajorValues.size()) continue;
        const QString colHeader = QStringLiteral("%1%2").arg(slice.arrayName, slice.indexLabels[i]);
        updateVariableDisplay(rankId, colHeader, flatColumnMajorValues[static_cast<qsizetype>(off)]);
    }
    return true;
}

}  // namespace gridlock::ui

