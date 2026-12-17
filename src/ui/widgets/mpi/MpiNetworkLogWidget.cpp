/**
 * @file MpiNetworkLogWidget.cpp
 * @brief Structured MPI network packet trace and diagnostic logging workstation view.
 *
 * Implements MpiNetworkLogWidget with a 26px #21252b control strip (substring filter,
 * traffic direction combo box, and Clear button) above a flush 6-column QTableWidget
 * displaying TIMESTAMP, SRC RANK, DST RANK, PRIMITIVE, TAG / COMM, and PAYLOAD BYTES.
 */

#include "MpiNetworkLogWidget.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../EmptyStateItemView.hpp"

#include <QAbstractItemView>
#include <QColor>
#include <QDateTime>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QPalette>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTableWidgetItem>
#include <QVBoxLayout>

namespace gridlock::ui {

/**
 * @brief Constructs a new MpiNetworkLogWidget with a 26px filter strip and 6-column table.
 * @param title Optional title banner string.
 * @param parent Optional parent widget.
 */
MpiNetworkLogWidget::MpiNetworkLogWidget(const QString& title, QWidget* parent)
    : QWidget(parent) {
    Q_UNUSED(title);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Top font-scaled control strip hosting traffic filter, direction combo, and Clear button.
    m_headerBar = new QWidget(this);
    m_headerBar->setObjectName(QStringLiteral("mpiNetworkLogHeaderBar"));
    auto* headerBar = m_headerBar;

    auto* headerLayout = new QHBoxLayout(headerBar);
    headerLayout->setContentsMargins(6, 2, 6, 2);
    headerLayout->setSpacing(6);

    // Substring filter input for rank, primitive, tag, or communicator.
    m_filterEdit = new QLineEdit(headerBar);
    m_filterEdit->setObjectName(QStringLiteral("mpiNetworkLogFilterEdit"));
    m_filterEdit->setPlaceholderText(tr("Filter traffic / rank / tag..."));
    m_filterEdit->setToolTip(tr("Filter MPI network trace rows by rank, primitive, tag, or communicator"));
    m_filterEdit->setClearButtonEnabled(true);
    headerLayout->addWidget(m_filterEdit, 1);

    // Direction filter dropdown (All Traffic, Point-to-Point, Collectives).
    m_directionCombo = new QComboBox(headerBar);
    m_directionCombo->setObjectName(QStringLiteral("mpiNetworkDirectionCombo"));
    m_directionCombo->setToolTip(tr("Filter MPI traffic by communication class"));
    m_directionCombo->addItems({
        QStringLiteral("All Traffic"),
        QStringLiteral("Point-to-Point"),
        QStringLiteral("Collectives")
    });
    m_directionCombo->setMinimumWidth(116);
    headerLayout->addWidget(m_directionCombo);

    // Action button to clear all rows in the network log table.
    m_clearBtn = new QPushButton(tr("Clear"), headerBar);
    m_clearBtn->setObjectName(QStringLiteral("mpiNetworkClearBtn"));
    m_clearBtn->setToolTip(tr("Clear all captured MPI network trace entries"));
    headerLayout->addWidget(m_clearBtn);

    layout->addWidget(headerBar);

    // Flush 6-column structured MPI traffic table with empty-state guidance.
    m_logTable = new EmptyStateItemView<QTableWidget>(
        [this]() {
            if (m_logTable && m_logTable->rowCount() > 0) {
                return tr("No MPI network events match the active filter.");
            }
            return tr("No MPI network events captured yet.\nRun an MPI target to trace point-to-point and collective calls.");
        },
        0, 6, this);
    m_logTable->setObjectName(QStringLiteral("mpiNetworkLogTable"));
    m_logTable->setFrameShape(QFrame::NoFrame);
    m_logTable->setAlternatingRowColors(true);
    m_logTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_logTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_logTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_logTable->verticalHeader()->setVisible(false);
    m_logTable->setHorizontalHeaderLabels({
        QStringLiteral("TIMESTAMP"),
        QStringLiteral("SRC RANK"),
        QStringLiteral("DST RANK"),
        QStringLiteral("PRIMITIVE"),
        QStringLiteral("TAG / COMM"),
        QStringLiteral("PAYLOAD BYTES")
    });

    QHeaderView* hdr = m_logTable->horizontalHeader();
    hdr->setVisible(true);
    hdr->setMinimumSectionSize(48);
    hdr->setSectionsMovable(false);
    hdr->setStretchLastSection(true);
    for (int col = 0; col < 6; ++col) {
        hdr->setSectionResizeMode(col, QHeaderView::Interactive);
    }
    m_logTable->setColumnWidth(0, 95);
    m_logTable->setColumnWidth(1, 90);
    m_logTable->setColumnWidth(2, 90);
    m_logTable->setColumnWidth(3, 130);
    m_logTable->setColumnWidth(4, 190);
    m_logTable->setColumnWidth(5, 100);

    layout->addWidget(m_logTable, 1);

    // Hidden backing plain-text buffer bounded to kMaxLogRows for legacy stream callers.
    m_textEdit = new QPlainTextEdit(this);
    m_textEdit->setFrameShape(QFrame::NoFrame);
    m_textEdit->setReadOnly(true);
    m_textEdit->setMaximumBlockCount(kMaxLogRows);
    m_textEdit->setVisible(false);

    // Coalesce user filter edits (50 ms) and burst scroll-to-bottom updates (16 ms).
    m_filterDebounceTimer = new QTimer(this);
    m_filterDebounceTimer->setSingleShot(true);
    m_filterDebounceTimer->setInterval(50);
    connect(m_filterDebounceTimer, &QTimer::timeout, this, &MpiNetworkLogWidget::applyTrafficFilter);

    m_scrollCoalesceTimer = new QTimer(this);
    m_scrollCoalesceTimer->setSingleShot(true);
    m_scrollCoalesceTimer->setInterval(16);
    connect(m_scrollCoalesceTimer, &QTimer::timeout, this, [this]() {
        if (m_logTable && m_logTable->rowCount() > 0) m_logTable->scrollToBottom();
    });

    // Wire live filter input, direction dropdown, and clear button.
    connect(m_filterEdit, &QLineEdit::textChanged, this, [this](const QString&) {
        if (m_filterDebounceTimer) m_filterDebounceTimer->start();
    });
    connect(m_directionCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int) {
                if (m_filterDebounceTimer) m_filterDebounceTimer->start();
            });
    connect(m_clearBtn, &QPushButton::clicked, this, &MpiNetworkLogWidget::clearLogs);
    reloadStyle();
}

/**
 * @brief Parses and appends a structured MPI traffic or system log line into the 6-column table.
 * @param message Formatted or unformatted log entry string.
 */
void MpiNetworkLogWidget::appendLog(const QString& message) {
    const QString trimmed = message.trimmed();
    if (trimmed.isEmpty()) {
        return;
    }
    if (m_textEdit) {
        m_textEdit->appendPlainText(trimmed);
    }

    // Attempt pipe-delimited parsing: "[timestamp] Rank X -> Rank Y | MPI_Primitive | Tag=... | N B"
    if (trimmed.contains(QLatin1Char('|'))) {
        const QStringList parts = trimmed.split(QLatin1Char('|'));
        QString timestamp = QDateTime::currentDateTimeUtc().toString(QStringLiteral("HH:mm:ss.zzz"));
        QString routePart = parts.value(0).trimmed();
        static const QRegularExpression tsRx(QStringLiteral("^\\[([^\\]]+)\\]\\s*(.*)$"));
        const QRegularExpressionMatch tsMatch = tsRx.match(routePart);
        if (tsMatch.hasMatch()) {
            const QString parsedTs = tsMatch.captured(1).trimmed();
            if (!parsedTs.isEmpty() &&
                parsedTs != QLatin1String("00:00:00") &&
                parsedTs != QLatin1String("00:00:00.000") &&
                parsedTs != QLatin1String("00:00.000")) {
                timestamp = parsedTs;
            }
            routePart = tsMatch.captured(2).trimmed();
        }
        QString srcRank = QStringLiteral("Rank 0");
        QString dstRank = QStringLiteral("ALL");
        if (routePart.contains(QStringLiteral("->"))) {
            const QStringList endpoints = routePart.split(QStringLiteral("->"));
            srcRank = endpoints.value(0).trimmed();
            dstRank = endpoints.value(1).trimmed();
        } else if (!routePart.isEmpty()) {
            srcRank = routePart;
        }
        const QString primitive = parts.value(1, QStringLiteral("MPI_Send")).trimmed();
        const QString tagComm = parts.value(2, QStringLiteral("MPI_COMM_WORLD")).trimmed();
        const QString payload = parts.value(3, QStringLiteral("0 B")).trimmed();
        insertStructuredRow(timestamp, srcRank, dstRank, primitive, tagComm, payload, false);
        return;
    }

    // Fallback for system/session diagnostic messages (e.g. target load or build status).
    const QString ts = QDateTime::currentDateTimeUtc().toString(QStringLiteral("HH:mm:ss.zzz"));
    const bool isErr = trimmed.startsWith(QStringLiteral("CRITICAL"), Qt::CaseInsensitive) ||
                       trimmed.contains(QStringLiteral("error"), Qt::CaseInsensitive) ||
                       trimmed.contains(QStringLiteral("failed"), Qt::CaseInsensitive);
    insertStructuredRow(ts, QStringLiteral("HOST"), QStringLiteral("SESSION"),
                        isErr ? QStringLiteral("DIAG_ERR") : QStringLiteral("SYS_EVENT"),
                        trimmed, QStringLiteral("-"), isErr);
}

/**
 * @brief Returns the number of structured rows currently stored in the MPI network log table.
 * @return Row count of the 6-column traffic table.
 */
int MpiNetworkLogWidget::logRowCount() const {
    return m_logTable ? m_logTable->rowCount() : 0;
}

/**
 * @brief Convenience overload delegating to appendText("stdout", text).
 * @param text Log message string.
 */
void MpiNetworkLogWidget::appendText(const QString& text) {
    appendText(QStringLiteral("stdout"), text);
}

/**
 * @brief Appends categorized text into both the structured table and backing buffer.
 * @param category Category identifier string.
 * @param text Content to append.
 */
void MpiNetworkLogWidget::appendText(const QString& category, const QString& text) {
    const bool isErr = (category == QStringLiteral("stderr") || category == QStringLiteral("error"));
    const QStringList lines = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString& line : lines) {
        if (isErr) {
            appendError(line);
        } else {
            appendLog(line);
        }
    }
}

/**
 * @brief Appends an error message in alert red formatting into the structured table.
 * @param text Error message text.
 */
void MpiNetworkLogWidget::appendError(const QString& text) {
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        return;
    }
    if (m_textEdit) {
        m_textEdit->appendPlainText(trimmed);
    }
    const QString ts = QDateTime::currentDateTimeUtc().toString(QStringLiteral("HH:mm:ss.zzz"));
    insertStructuredRow(ts, QStringLiteral("HOST"), QStringLiteral("ALL"),
                        QStringLiteral("MPI_ERR"), trimmed, QStringLiteral("-"), true);
}

/**
 * @brief Clears all recorded MPI network traffic rows from the table.
 */
void MpiNetworkLogWidget::clearLogs() {
    if (m_logTable) {
        m_logTable->setRowCount(0);
    }
    if (m_textEdit) {
        m_textEdit->clear();
    }
}

/**
 * @brief Convenience slot clearing all recorded MPI network traffic rows.
 */
void MpiNetworkLogWidget::clear() {
    clearLogs();
}

/**
 * @brief Inserts a structured 6-column row into the MPI traffic table.
 *
 * Applies semantic foreground accents across the 6 columns:
 * - Error rows highlight all columns in coral red (#e06c75).
 * - Normal rows highlight SRC RANK and DST RANK in teal (#4ec9b0),
 *   PRIMITIVE in sky blue (#61afef), and metadata in slate (#d7dae0).
 *
 * @param timestamp Event timestamp string (e.g., "12:00:01.042").
 * @param srcRank Source MPI rank label (e.g., "Rank 0").
 * @param dstRank Destination MPI rank or collective group label (e.g., "Rank 1" or "ALL").
 * @param primitive MPI primitive or system category (e.g., "MPI_Send").
 * @param tagComm Message tag and communicator (e.g., "Tag=0 MPI_COMM_WORLD").
 * @param payloadBytes Payload byte count or message summary.
 * @param isError True to style the row with alert red foreground accents.
 */
QColor MpiNetworkLogWidget::foregroundForColumn(int col, bool isError) const {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    if (isError) return QColor(pal.errorHex);
    if (col == 3) return QColor(pal.infoHex);
    if (col == 1 || col == 2) return QColor(pal.successHex);
    return QColor(pal.textHex);
}

void MpiNetworkLogWidget::reloadStyle() {
    auto& tm = gridlock::core::ThemeManager::instance();
    const auto pal = tm.paletteForTheme(tm.activeThemeId());
    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    const int ctrlH = (std::max)(22, QFontMetrics(uiF).height() + 6);
    const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
    const QString uiPtStr = QString::number(uiF.pointSizeF(), 'g', 4);
    if (m_headerBar) {
        m_headerBar->setMinimumHeight(ctrlH + 4);
        m_headerBar->setStyleSheet(QStringLiteral(
            "#mpiNetworkLogHeaderBar { background-color: %1; border-bottom: 1px solid %2; font-family: %3; font-size: %4pt; }")
                                       .arg(pal.headerHex, pal.borderHex, uiStack, uiPtStr));
    }
    if (m_filterEdit) m_filterEdit->setMinimumHeight(ctrlH);
    if (m_directionCombo) m_directionCombo->setMinimumHeight(ctrlH);
    if (m_clearBtn) m_clearBtn->setMinimumHeight(ctrlH);
    if (m_logTable) {
        m_logTable->verticalHeader()->setDefaultSectionSize(ctrlH);
        m_logTable->setStyleSheet(QStringLiteral(
            "QTableWidget#mpiNetworkLogTable { background-color: %1; alternate-background-color: %5; color: %2; gridline-color: %3; border: none; font-family: %6; font-size: %7pt; }"
            "QTableWidget#mpiNetworkLogTable::item:selected { background-color: %8; color: %9; }"
            "QTableWidget#mpiNetworkLogTable QHeaderView::section { background-color: %4; color: %2; border: 1px solid %3; font-family: %6; font-size: %7pt; }")
                                      .arg(pal.canvasHex, pal.textHex, pal.borderHex, pal.headerHex, pal.altRowHex,
                                           uiStack, uiPtStr, pal.selectionBgHex, pal.selectionTextHex));
        for (int row = 0; row < m_logTable->rowCount(); ++row) {
            const bool rowErr = m_logTable->item(row, 0) && m_logTable->item(row, 0)->data(Qt::UserRole).toBool();
            for (int col = 0; col < m_logTable->columnCount(); ++col) {
                if (QTableWidgetItem* item = m_logTable->item(row, col)) {
                    item->setForeground(foregroundForColumn(col, rowErr));
                }
            }
        }
    }
}

void MpiNetworkLogWidget::insertStructuredRow(const QString& timestamp, const QString& srcRank,
                                              const QString& dstRank, const QString& primitive,
                                              const QString& tagComm, const QString& payloadBytes,
                                              bool isError) {
    if (!m_logTable) {
        return;
    }
    // Enforce bounded kMaxLogRows ring cap to prevent unbounded memory growth.
    if (m_logTable->rowCount() >= kMaxLogRows) {
        const int excess = m_logTable->rowCount() - kMaxLogRows + 1;
        const bool prevUpdates = m_logTable->updatesEnabled();
        m_logTable->setUpdatesEnabled(false);
        for (int i = 0; i < excess; ++i) m_logTable->removeRow(0);
        m_logTable->setUpdatesEnabled(prevUpdates);
    }

    // Append a new row at the end of the 6-column traffic table.
    const int row = m_logTable->rowCount();
    m_logTable->insertRow(row);

    // Populate each cell with active ThemeManager semantic foreground colors.
    const QStringList cols = {timestamp, srcRank, dstRank, primitive, tagComm, payloadBytes};
    for (int col = 0; col < cols.size(); ++col) {
        auto* item = new QTableWidgetItem(cols[col]);
        if (col == 0) item->setData(Qt::UserRole, isError);
        item->setForeground(foregroundForColumn(col, isError));
        item->setToolTip(cols[col]);
        m_logTable->setItem(row, col, item);
    }

    // Evaluate active filter criteria in O(1) for only the newly inserted row.
    const QString query = m_filterEdit ? m_filterEdit->text().trimmed() : QString();
    const QString dirMode = m_directionCombo ? m_directionCombo->currentText() : QStringLiteral("All Traffic");
    const bool visible = rowMatchesFilter(dstRank, primitive, cols, query, dirMode);
    m_logTable->setRowHidden(row, !visible);
    if (m_scrollCoalesceTimer && !m_scrollCoalesceTimer->isActive()) {
        m_scrollCoalesceTimer->start();
    }
}

bool MpiNetworkLogWidget::rowMatchesFilter(const QString& dstText, const QString& primText,
                                           const QStringList& cols, const QString& query,
                                           const QString& dirMode) const {
    const bool isCollective = (dstText.compare(QStringLiteral("ALL"), Qt::CaseInsensitive) == 0) ||
                              primText.contains(QStringLiteral("Bcast"), Qt::CaseInsensitive) ||
                              primText.contains(QStringLiteral("Barrier"), Qt::CaseInsensitive) ||
                              primText.contains(QStringLiteral("Reduce"), Qt::CaseInsensitive) ||
                              primText.contains(QStringLiteral("Init"), Qt::CaseInsensitive);
    bool dirMatch = true;
    if (dirMode == QStringLiteral("Point-to-Point")) {
        dirMatch = !isCollective;
    } else if (dirMode == QStringLiteral("Collectives")) {
        dirMatch = isCollective;
    }
    if (!dirMatch) return false;
    if (query.isEmpty()) return true;
    for (const QString& colText : cols) {
        if (colText.contains(query, Qt::CaseInsensitive)) return true;
    }
    return false;
}

/**
 * @brief Filters visible table rows by the query text and traffic direction combo box.
 *
 * Evaluates both the traffic direction mode (All Traffic, Point-to-Point, Collectives)
 * and the case-insensitive substring query across all 6 columns of every row.
 */
void MpiNetworkLogWidget::applyTrafficFilter() {
    if (!m_logTable) {
        return;
    }
    const QString query = m_filterEdit ? m_filterEdit->text().trimmed() : QString();
    const QString dirMode = m_directionCombo ? m_directionCombo->currentText() : QStringLiteral("All Traffic");

    const bool prevUpdates = m_logTable->updatesEnabled();
    m_logTable->setUpdatesEnabled(false);
    for (int row = 0; row < m_logTable->rowCount(); ++row) {
        const QString dstText = m_logTable->item(row, 2) ? m_logTable->item(row, 2)->text() : QString();
        const QString primText = m_logTable->item(row, 3) ? m_logTable->item(row, 3)->text() : QString();
        QStringList cols;
        if (!query.isEmpty()) {
            cols.reserve(m_logTable->columnCount());
            for (int col = 0; col < m_logTable->columnCount(); ++col) {
                cols.append(m_logTable->item(row, col) ? m_logTable->item(row, col)->text() : QString());
            }
        }
        const bool visible = rowMatchesFilter(dstText, primText, cols, query, dirMode);
        m_logTable->setRowHidden(row, !visible);
    }
    m_logTable->setUpdatesEnabled(prevUpdates);
}

}  // namespace gridlock::ui


