/**
 * @file XrefInspectorDialog.cpp
 * @brief Implementation of the interactive cross-references and call-graph dialog.
 *
 * Implements XrefInspectorDialog, providing a dual-table interface for incoming
 * and outgoing code references, real-time substring filtering, context previews,
 * and synchronized double-click address navigation.
 */

#include <QGuiApplication>
#include <QScreen>
#include "XrefInspectorDialog.hpp"

#include <QColor>
#include <QDialogButtonBox>
#include <QFont>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>
#include <algorithm>

#include "core/managers/ThemeManager.hpp"
#include "../../widgets/EmptyStateItemView.hpp"

namespace gridlock::ui {

/**
 * @brief Constructs a new XrefInspectorDialog widget.
 *
 * Initializes the dialog geometry, sets up the workstation theme styles,
 * constructs the filter bar, split table layouts, and preview editor.
 *
 * @param parent Optional parent widget.
 */
XrefInspectorDialog::XrefInspectorDialog(QWidget* parent)
    : QDialog(parent) {
    setObjectName(QStringLiteral("XrefInspectorDialog"));
    setWindowTitle(tr("Cross References & Call Graph"));
    int minW = 760, minH = 460, targetW = 850, targetH = 520;
    if (const QScreen* scr = parent ? parent->screen() : QGuiApplication::primaryScreen()) {
        const QRect avail = scr->availableGeometry();
        if (avail.width() > 0 && avail.height() > 0) {
            const int maxW = (std::max)(480, avail.width() - 40);
            const int maxH = (std::max)(340, avail.height() - 40);
            minW = (std::min)(minW, maxW); minH = (std::min)(minH, maxH);
            targetW = (std::min)(targetW, maxW); targetH = (std::min)(targetH, maxH);
        }
    }
    setMinimumSize(minW, minH);
    resize(targetW, targetH);
    setupUi();
    reloadStyle();
    connect(&core::ThemeManager::instance(), &core::ThemeManager::themeModeChanged,
            this, [this](bool) { reloadStyle(); });
}

/**
 * @brief Builds the visual hierarchy and configures signal-slot connections.
 */
void XrefInspectorDialog::setupUi() {
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(8, 8, 8, 8);
    mainLayout->setSpacing(6);

    // Header bar with target title and search filter input
    auto* headerWidget = new QWidget(this);
    auto* headerLayout = new QHBoxLayout(headerWidget);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(8);

    m_titleLabel = new QLabel(tr("XREFS & CALL GRAPH: 0x00000000"), headerWidget);
    m_titleLabel->setObjectName(QStringLiteral("xrefTitleLabel"));
    headerLayout->addWidget(m_titleLabel);

    m_filterEdit = new QLineEdit(headerWidget);
    m_filterEdit->setObjectName(QStringLiteral("xrefFilterEdit"));
    m_filterEdit->setPlaceholderText(
        tr("Filter xrefs by address, symbol, or mnemonic..."));
    m_filterEdit->setClearButtonEnabled(true);
    headerLayout->addWidget(m_filterEdit, 1);
    mainLayout->addWidget(headerWidget);

    // Primary vertical splitter dividing tables from context preview pane
    auto* mainSplitter = new QSplitter(Qt::Vertical, this);
    mainSplitter->setHandleWidth(4);

    // Horizontal splitter dividing incoming callers from outgoing calls
    auto* tableSplitter = new QSplitter(Qt::Horizontal, mainSplitter);
    tableSplitter->setHandleWidth(4);

    // Helper lambda to create standardized borderless reference tables with empty-state guidance
    auto createTable = [this](const QString& title, QLabel** outHeader,
                              EmptyStateItemView<QTableWidget>::TextProvider emptyProvider) -> QTableWidget* {
        auto* container = new QWidget(this);
        auto* lay = new QVBoxLayout(container);
        lay->setContentsMargins(0, 0, 0, 0);
        lay->setSpacing(2);

        auto* lbl = new QLabel(title, container);
        if (outHeader) *outHeader = lbl;
        lay->addWidget(lbl);

        auto* tbl = new EmptyStateItemView<QTableWidget>(std::move(emptyProvider), container);
        tbl->setFrameShape(QFrame::NoFrame);
        tbl->setAlternatingRowColors(true);
        tbl->setColumnCount(4);
        tbl->setHorizontalHeaderLabels({QStringLiteral("TYPE"), QStringLiteral("FROM"),
                                        QStringLiteral("TO"), QStringLiteral("INSTRUCTION")});
        tbl->horizontalHeader()->setVisible(true);
        tbl->horizontalHeader()->setMinimumSectionSize(48);
        tbl->horizontalHeader()->setStretchLastSection(true);
        tbl->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Interactive);
        tbl->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Interactive);
        tbl->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Interactive);
        tbl->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
        tbl->setColumnWidth(0, 64);
        tbl->setColumnWidth(1, 96);
        tbl->setColumnWidth(2, 96);
        tbl->verticalHeader()->setVisible(false);
        tbl->setSelectionBehavior(QAbstractItemView::SelectRows);
        tbl->setSelectionMode(QAbstractItemView::SingleSelection);
        tbl->setEditTriggers(QAbstractItemView::NoEditTriggers);
        lay->addWidget(tbl);
        return tbl;
    };

    m_incomingTable = createTable(
        QStringLiteral("XREFS TO (INCOMING CALLERS / BRANCHES)"),
        &m_incomingHeaderLabel,
        [this]() {
            return m_filterText.isEmpty()
                       ? tr("No incoming references found.")
                       : tr("No incoming references match \"%1\".").arg(m_filterText);
        });
    m_incomingTable->setObjectName(QStringLiteral("xrefIncomingTable"));
    m_outgoingTable = createTable(
        QStringLiteral("XREFS FROM (OUTGOING CALLS / REFERENCES)"),
        &m_outgoingHeaderLabel,
        [this]() {
            return m_filterText.isEmpty()
                       ? tr("No outgoing references found.")
                       : tr("No outgoing references match \"%1\".").arg(m_filterText);
        });
    m_outgoingTable->setObjectName(QStringLiteral("xrefOutgoingTable"));

    auto* leftContainer = m_incomingTable->parentWidget();
    auto* rightContainer = m_outgoingTable->parentWidget();
    tableSplitter->addWidget(leftContainer);
    tableSplitter->addWidget(rightContainer);
    tableSplitter->setSizes({400, 400});
    mainSplitter->addWidget(tableSplitter);

    // Bottom pane: Context preview editor
    auto* previewContainer = new QWidget(mainSplitter);
    auto* previewLayout = new QVBoxLayout(previewContainer);
    previewLayout->setContentsMargins(0, 0, 0, 0);
    previewLayout->setSpacing(2);

    m_previewHeaderLabel = new QLabel(tr("ASSEMBLY & CODE CONTEXT PREVIEW"), previewContainer);
    previewLayout->addWidget(m_previewHeaderLabel);

    m_previewEdit = new QPlainTextEdit(previewContainer);
    m_previewEdit->setObjectName(QStringLiteral("xrefPreviewEdit"));
    m_previewEdit->setReadOnly(true);
    m_previewEdit->setPlaceholderText(
        tr("Select an incoming or outgoing reference above to inspect its instruction context."));
    previewLayout->addWidget(m_previewEdit);

    mainSplitter->addWidget(previewContainer);
    mainSplitter->setSizes({340, 140});
    mainLayout->addWidget(mainSplitter, 1);

    // Footer Close button box so dialog has an explicit dismissal button alongside Escape
    m_buttonBox = new QDialogButtonBox(QDialogButtonBox::Close, this);
    m_buttonBox->setObjectName(QStringLiteral("xrefInspectorFooterBox"));
    connect(m_buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    mainLayout->addWidget(m_buttonBox);

    // Connect signals for keyboard (Enter) + double-click navigation and real-time filtering
    connect(m_filterEdit, &QLineEdit::textChanged, this, &XrefInspectorDialog::onFilterChanged);
    connect(m_incomingTable, &QTableWidget::cellActivated,
            this, &XrefInspectorDialog::onIncomingCellActivated);
    connect(m_outgoingTable, &QTableWidget::cellActivated,
            this, &XrefInspectorDialog::onOutgoingCellActivated);
    connect(m_incomingTable, &QTableWidget::itemSelectionChanged,
            this, &XrefInspectorDialog::onIncomingSelectionChanged);
    connect(m_outgoingTable, &QTableWidget::itemSelectionChanged,
            this, &XrefInspectorDialog::onOutgoingSelectionChanged);
}

void XrefInspectorDialog::reloadStyle() {
    const auto pal = core::ThemeManager::activePalette();
    const QFont uiF = core::ThemeManager::uiFont();
    const QFont codeF = core::ThemeManager::codeFont();
    const double uiPt = uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0;
    const double codePt = codeF.pointSizeF() > 0.0 ? codeF.pointSizeF() : 9.0;
    const QString codeCss = core::ThemeManager::codeFontCssStack();
    const QFontMetrics uiFm(uiF);
    const QFontMetrics codeFm(codeF);
    const int filterMinH = (std::max)(24, uiFm.height() + 8);
    const int rowH = (std::max)(22, codeFm.height() + 6);

    setStyleSheet(QStringLiteral(
        "QDialog#XrefInspectorDialog { background: %1; color: %2; }\n"
        "QDialog#XrefInspectorDialog QPushButton { background: %3; color: %2; border: 1px solid %4; border-radius: 4px; "
        "padding: 4px 12px; min-height: %5px; font-size: %6pt; }\n"
        "QDialog#XrefInspectorDialog QPushButton:hover { background: %8; border-color: %7; }\n"
        "QDialog#XrefInspectorDialog QPushButton:pressed { background: %4; border-color: %7; }\n"
        "QDialog#XrefInspectorDialog QPushButton:focus { border: 1.5px solid %7; outline: none; }\n"
        "QDialog#XrefInspectorDialog QPushButton:disabled { background: %9; color: %10; border-color: %4; }\n")
        .arg(pal.canvasHex, pal.textHex, pal.headerHex, pal.borderHex,
             QString::number(filterMinH), QString::number(uiPt, 'f', 1), pal.accentHex,
             pal.hoverHex, pal.disabledBgHex)
        .arg(pal.disabledTextHex));

    if (m_titleLabel) {
        QFont titleFont = codeF;
        titleFont.setBold(true);
        m_titleLabel->setFont(titleFont);
        m_titleLabel->setStyleSheet(QStringLiteral("color: %1;").arg(pal.infoHex));
    }
    if (m_filterEdit) {
        m_filterEdit->setFont(codeF);
        m_filterEdit->setMinimumHeight(filterMinH);
        m_filterEdit->setStyleSheet(
            QStringLiteral("QLineEdit { background: %1; color: %2; "
                           "border: 1px solid %3; border-radius: 3px; padding: 2px 6px; "
                           "font-family: %4; font-size: %5pt; min-height: %6px; }\n"
                           "QLineEdit:focus { border-color: %7; }")
                .arg(pal.inputHex, pal.textHex, pal.borderHex, codeCss,
                     QString::number(codePt, 'f', 1), QString::number(filterMinH), pal.accentHex));
    }
    const QString sectionHdrCss = QStringLiteral("color: %1; font-weight: bold; font-size: %2pt;")
                                      .arg(pal.successHex, QString::number((std::max)(8.0, uiPt - 0.5), 'f', 1));
    if (m_incomingHeaderLabel) m_incomingHeaderLabel->setStyleSheet(sectionHdrCss);
    if (m_outgoingHeaderLabel) m_outgoingHeaderLabel->setStyleSheet(sectionHdrCss);
    if (m_previewHeaderLabel) {
        m_previewHeaderLabel->setStyleSheet(
            QStringLiteral("color: %1; font-weight: bold; font-size: %2pt;")
                .arg(pal.warningHex, QString::number((std::max)(8.0, uiPt - 0.5), 'f', 1)));
    }

    const QString tableCss =
        QStringLiteral("QTableWidget { background: %1; alternate-background-color: %2; "
                       "color: %3; border: 1px solid %4; gridline-color: %4; "
                       "font-family: %8; font-size: %9pt; }\n"
                       "QHeaderView::section { background: %5; color: %3; "
                       "padding: 2px 6px; border: 1px solid %4; font-size: %10pt; }\n"
                       "QTableWidget::item:selected { background: %6; color: %7; }")
            .arg(pal.canvasHex, pal.altRowHex, pal.textHex, pal.borderHex,
                 pal.headerHex, pal.selectionBgHex, pal.selectionTextHex,
                 codeCss, QString::number(codePt, 'f', 1),
                 QString::number((std::max)(8.0, uiPt - 0.5), 'f', 1));
    for (QTableWidget* tbl : {m_incomingTable, m_outgoingTable}) {
        if (!tbl) continue;
        tbl->setFont(codeF);
        tbl->verticalHeader()->setDefaultSectionSize(rowH);
        tbl->setStyleSheet(tableCss);
    }

    if (m_previewEdit) {
        m_previewEdit->setFont(codeF);
        m_previewEdit->setStyleSheet(
            QStringLiteral("QPlainTextEdit { background: %1; color: %2; "
                           "border: 1px solid %3; font-family: %4; font-size: %5pt; }")
                .arg(pal.inputHex, pal.textHex, pal.borderHex, codeCss,
                     QString::number(codePt, 'f', 1)));
    }
    populateTables();
}

/**
 * @brief Sets the focal memory address and updates the dialog header label.
 * @param address 64-bit virtual memory address.
 */
void XrefInspectorDialog::setTargetAddress(uint64_t address) {
    m_targetAddress = address;
    if (m_titleLabel) {
        m_titleLabel->setText(
            QStringLiteral("XREFS & CALL GRAPH: 0x%1")
                .arg(address, 8, 16, QChar('0')));
    }
}

/**
 * @brief Populates the incoming and outgoing cross-reference collections.
 *
 * Updates internal collections, refreshes visible table rows according
 * to active filter text, and initializes the assembly context preview pane.
 *
 * @param incoming Vector of incoming branch and call references.
 * @param outgoing Vector of outgoing calls, jumps, and memory references.
 * @param contextPreview Formatted assembly preview string.
 */
void XrefInspectorDialog::setXrefs(const QVector<XrefRecord>& incoming,
                                   const QVector<XrefRecord>& outgoing,
                                   const QString& contextPreview) {
    m_allIncoming = incoming;
    m_allOutgoing = outgoing;
    populateTables();
    if (!contextPreview.isEmpty() && m_previewEdit) {
        m_previewEdit->setPlainText(contextPreview);
    }
}

/**
 * @brief Returns number of visible rows in the incoming reference table.
 */
int XrefInspectorDialog::incomingRowCount() const {
    return static_cast<int>(m_filteredIncoming.size());
}

/**
 * @brief Returns number of visible rows in the outgoing reference table.
 */
int XrefInspectorDialog::outgoingRowCount() const {
    return static_cast<int>(m_filteredOutgoing.size());
}

/**
 * @brief Applies a new filter query text and updates table views.
 * @param text Query substring to match against instructions and addresses.
 */
void XrefInspectorDialog::setFilterText(const QString& text) {
    m_filterText = text.trimmed();
    if (m_filterEdit && m_filterEdit->text() != m_filterText) {
        const QSignalBlocker blocker(m_filterEdit);
        m_filterEdit->setText(m_filterText);
    }
    populateTables();
}

/**
 * @brief Returns the text contents of the context preview editor.
 */
QString XrefInspectorDialog::previewText() const {
    return m_previewEdit ? m_previewEdit->toPlainText() : QString();
}

/**
 * @brief Sets the text contents of the context preview editor.
 * @param text Text snippet to display.
 */
void XrefInspectorDialog::setPreviewText(const QString& text) {
    if (m_previewEdit) {
        m_previewEdit->setPlainText(text);
    }
}

/**
 * @brief Activates an incoming reference row and emits the addressActivated signal.
 * @param index 0-based row index in filtered incoming table.
 * @return True if index is valid and signal was emitted.
 */
bool XrefInspectorDialog::activateIncomingXref(int index) {
    if (index < 0 || index >= m_filteredIncoming.size()) {
        return false;
    }
    const uint64_t callerAddr = m_filteredIncoming.at(index).fromAddress;
    emit addressActivated(callerAddr);
    return true;
}

/**
 * @brief Activates an outgoing reference row and emits the addressActivated signal.
 * @param index 0-based row index in filtered outgoing table.
 * @return True if index is valid and signal was emitted.
 */
bool XrefInspectorDialog::activateOutgoingXref(int index) {
    if (index < 0 || index >= m_filteredOutgoing.size()) {
        return false;
    }
    const uint64_t targetAddr = m_filteredOutgoing.at(index).toAddress;
    emit addressActivated(targetAddr);
    return true;
}

/**
 * @brief Handles text changes in the search filter line edit.
 * @param text Updated filter query.
 */
void XrefInspectorDialog::onFilterChanged(const QString& text) {
    m_filterText = text.trimmed();
    populateTables();
}

/**
 * @brief Handles Enter/Return or double-click activation on incoming table cells.
 */
void XrefInspectorDialog::onIncomingCellActivated(int row, int /*column*/) {
    activateIncomingXref(row);
}

/**
 * @brief Handles Enter/Return or double-click activation on outgoing table cells.
 */
void XrefInspectorDialog::onOutgoingCellActivated(int row, int /*column*/) {
    activateOutgoingXref(row);
}

/**
 * @brief Updates the preview pane when user selects an incoming reference row.
 */
void XrefInspectorDialog::onIncomingSelectionChanged() {
    if (!m_incomingTable || !m_previewEdit) return;
    const int row = m_incomingTable->currentRow();
    if (row >= 0 && row < m_filteredIncoming.size()) {
        const auto& xr = m_filteredIncoming.at(row);
        const QString info = QStringLiteral(
            "[INCOMING XREF CONTEXT]\n"
            "Origin:      0x%1\n"
            "Target:      0x%2\n"
            "Type:        %3\n"
            "Instruction: %4\n")
            .arg(xr.fromAddress, 8, 16, QChar('0'))
            .arg(xr.toAddress, 8, 16, QChar('0'))
            .arg(xr.type)
            .arg(xr.instructionText);
        m_previewEdit->setPlainText(info);
    }
}

/**
 * @brief Updates the preview pane when user selects an outgoing reference row.
 */
void XrefInspectorDialog::onOutgoingSelectionChanged() {
    if (!m_outgoingTable || !m_previewEdit) return;
    const int row = m_outgoingTable->currentRow();
    if (row >= 0 && row < m_filteredOutgoing.size()) {
        const auto& xr = m_filteredOutgoing.at(row);
        const QString info = QStringLiteral(
            "[OUTGOING REFERENCE / CALL CONTEXT]\n"
            "Origin:      0x%1\n"
            "Target:      0x%2\n"
            "Type:        %3\n"
            "Instruction: %4\n")
            .arg(xr.fromAddress, 8, 16, QChar('0'))
            .arg(xr.toAddress, 8, 16, QChar('0'))
            .arg(xr.type)
            .arg(xr.instructionText);
        m_previewEdit->setPlainText(info);
    }
}

/**
 * @brief Filters and populates both the incoming and outgoing reference tables.
 */
void XrefInspectorDialog::populateTables() {
    auto matches = [this](const XrefRecord& r) -> bool {
        if (m_filterText.isEmpty()) {
            return true;
        }
        const QString q = m_filterText.toLower();
        const QString fromStr = QStringLiteral("0x%1").arg(r.fromAddress, 0, 16);
        const QString toStr = QStringLiteral("0x%1").arg(r.toAddress, 0, 16);
        return r.type.toLower().contains(q) ||
               r.mnemonic.toLower().contains(q) ||
               r.instructionText.toLower().contains(q) ||
               r.targetSymbol.toLower().contains(q) ||
               fromStr.contains(q) ||
               toStr.contains(q);
    };

    // Filter incoming records
    m_filteredIncoming.clear();
    for (const auto& r : m_allIncoming) {
        if (matches(r)) {
            m_filteredIncoming.append(r);
        }
    }

    // Filter outgoing records
    m_filteredOutgoing.clear();
    for (const auto& r : m_allOutgoing) {
        if (matches(r)) {
            m_filteredOutgoing.append(r);
        }
    }

    // Populate both UI tables
    updateTableRows(m_incomingTable, m_filteredIncoming);
    updateTableRows(m_outgoingTable, m_filteredOutgoing);
}

/**
 * @brief Renders reference records into standard 4-column QTableWidget rows.
 * @param table Pointer to destination table widget.
 * @param records Reference records to display.
 */
void XrefInspectorDialog::updateTableRows(QTableWidget* table,
                                          const QVector<XrefRecord>& records) {
    if (!table) return;
    const auto pal = core::ThemeManager::activePalette();
    table->setRowCount(0);
    table->setRowCount(static_cast<int>(records.size()));

    for (int i = 0; i < records.size(); ++i) {
        const auto& r = records[i];

        auto* typeItem = new QTableWidgetItem(r.type);
        // Color-code reference types from active ThemePalette for WCAG contrast in Light and Dark themes
        if (r.type == QStringLiteral("CALL")) {
            typeItem->setForeground(QColor(pal.warningHex));
        } else if (r.type == QStringLiteral("CJMP")) {
            typeItem->setForeground(QColor(pal.accentHex));
        } else if (r.type == QStringLiteral("JMP")) {
            typeItem->setForeground(QColor(pal.infoHex));
        } else {
            typeItem->setForeground(QColor(pal.successHex));
        }

        auto* fromItem = new QTableWidgetItem(
            QStringLiteral("0x%1").arg(r.fromAddress, 8, 16, QChar('0')));
        auto* toItem = new QTableWidgetItem(
            QStringLiteral("0x%1").arg(r.toAddress, 8, 16, QChar('0')));
        auto* insnItem = new QTableWidgetItem(r.instructionText);

        table->setItem(i, 0, typeItem);
        table->setItem(i, 1, fromItem);
        table->setItem(i, 2, toItem);
        table->setItem(i, 3, insnItem);
    }
    if (auto* emptyTbl = dynamic_cast<EmptyStateItemView<QTableWidget>*>(table)) {
        emptyTbl->syncEmptyStateProperty();
    }
    if (table->viewport()) table->viewport()->update();
}

}  // namespace gridlock::ui
