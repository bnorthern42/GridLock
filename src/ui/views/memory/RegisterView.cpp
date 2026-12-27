/**
 * @file RegisterView.cpp
 * @brief CPU register inspector implementation with mutation tracking.
 *
 * Implements the RegisterView widget displaying architectural CPU registers
 * with color-coded role designations (instruction pointer, stack frames, status flags)
 * and differential mutation detection across stepping events.
 */

#include "RegisterView.hpp"
#include "RegisterViewFlowLayout.hpp"
#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonObject>
#include <QJsonValue>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTextOption>
#include <QVBoxLayout>
#include "../../../core/hpc/analysis/SysVAmd64AbiDecoder.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include <utility>

namespace gridlock::ui {

/**
 * @brief Resolves a numeric hardware register index to its standard x86_64 mnemonic.
 *
 * @param idx Register index from the debugger/paged memory backend.
 * @return Register mnemonic (e.g. "rax", "rip", "rsp").
 */
QString RegisterView::x86RegisterNameForIndex(int idx) {
    // Lookup table for standard 64-bit general purpose and segment registers
    static const QHash<int, QString> kRegNames = {
        {0, QStringLiteral("rax")},    {1, QStringLiteral("rbx")},
        {2, QStringLiteral("rcx")},    {3, QStringLiteral("rdx")},
        {4, QStringLiteral("rsi")},    {5, QStringLiteral("rdi")},
        {6, QStringLiteral("rbp")},    {7, QStringLiteral("rsp")},
        {8, QStringLiteral("r8")},     {9, QStringLiteral("r9")},
        {10, QStringLiteral("r10")},   {11, QStringLiteral("r11")},
        {12, QStringLiteral("r12")},   {13, QStringLiteral("r13")},
        {14, QStringLiteral("r14")},   {15, QStringLiteral("r15")},
        {16, QStringLiteral("rip")},   {17, QStringLiteral("eflags")},
        {18, QStringLiteral("cs")},    {19, QStringLiteral("ss")},
        {20, QStringLiteral("ds")},    {21, QStringLiteral("es")},
        {22, QStringLiteral("fs")},    {23, QStringLiteral("gs")},
        {40, QStringLiteral("xmm0")},  {41, QStringLiteral("xmm1")},
        {42, QStringLiteral("xmm2")},  {43, QStringLiteral("xmm3")}
    };
    return kRegNames.value(idx, QStringLiteral("r%1").arg(idx));
}

/**
 * @brief Normalizes diverse register value representations into a canonical hexadecimal string.
 *
 * Trims extra symbols, strips comments/symbol names, and converts to lowercase hex.
 *
 * @param val Raw register value string (e.g. "0x00401120 <main+0>").
 * @return Canonical hex string (e.g. "0x401120") or lowercase trimmed string.
 */
QString RegisterView::normalizeRegValue(const QString& val) {
    QString trimmed = val.trimmed();
    if (trimmed.startsWith(QLatin1Char('{'))) return trimmed.toLower();
    int spaceIdx = trimmed.indexOf(' ');
    if (spaceIdx > 0) trimmed = trimmed.left(spaceIdx);
    bool ok = false;
    QString hexCandidate = trimmed;
    if (hexCandidate.startsWith("0x", Qt::CaseInsensitive)) hexCandidate = hexCandidate.mid(2);
    uint64_t parsed = hexCandidate.toULongLong(&ok, 16);
    if (ok) return QStringLiteral("0x%1").arg(parsed, 0, 16);
    return trimmed.toLower();
}

/**
 * @brief Constructs a new RegisterView instance.
 *
 * Initializes the two-column QTableWidget ("REG", "VALUE / ROLE"), configures
 * monospace styling, and installs cell double-click navigation and inline edit handlers.
 *
 * @param parent Optional parent widget.
 */
RegisterView::RegisterView(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Compact live search bar filtering register names, hex values, and decimal equivalents.
    m_searchEdit = new QLineEdit(this);
    m_searchEdit->setObjectName(QStringLiteral("registerSearchEdit"));
    m_searchEdit->setAccessibleName(tr("Filter registers"));
    m_searchEdit->setPlaceholderText(tr("Filter registers by name or hex/dec value..."));
    m_searchEdit->setClearButtonEnabled(true);
    m_searchEdit->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_searchEdit->setMinimumWidth(80);
    layout->addWidget(m_searchEdit);

    // System V AMD64 ABI Entry Arguments section (mounted inside m_contentSplitter by buildSimdTreeToolbarAndTabs).
    m_abiSection = new QWidget(this);
    m_abiSection->setObjectName(QStringLiteral("abiArgsSection"));
    auto* abiLay = new QVBoxLayout(m_abiSection);
    abiLay->setContentsMargins(2, 2, 2, 2);
    abiLay->setSpacing(2);

    m_abiHeaderBar = new QWidget(m_abiSection);
    m_abiHeaderBar->setObjectName(QStringLiteral("abiArgsHeaderBar"));
    QSizePolicy abiHdrSp(QSizePolicy::Expanding, QSizePolicy::Preferred);
    abiHdrSp.setHeightForWidth(true);
    m_abiHeaderBar->setSizePolicy(abiHdrSp);
    auto* abiHdrFlow = new detail::CompactFlowLayout(m_abiHeaderBar, 2, 4, 2);

    m_abiToggleBtn = new QToolButton(m_abiHeaderBar);
    m_abiToggleBtn->setObjectName(QStringLiteral("abiArgsToggleBtn"));
    m_abiToggleBtn->setAccessibleName(tr("Toggle ABI entry arguments table"));
    m_abiToggleBtn->setCheckable(true);
    m_abiToggleBtn->setChecked(false);
    m_abiToggleBtn->setAutoRaise(true);
    m_abiToggleBtn->setArrowType(Qt::RightArrow);
    m_abiToggleBtn->setToolTip(tr("Expand or collapse ABI entry arguments table"));
    connect(m_abiToggleBtn, &QToolButton::toggled, this, [this](bool checked) {
        setAbiTableExpanded(checked, true);
    });
    abiHdrFlow->addWidget(m_abiToggleBtn);

    m_abiHeaderLabel = new QLabel(tr("ABI Entry Arguments (SysV AMD64)"), m_abiHeaderBar);
    m_abiHeaderLabel->setObjectName(QStringLiteral("abiArgsHeaderLabel"));
    m_abiHeaderLabel->setWordWrap(true);
    abiHdrFlow->addWidget(m_abiHeaderLabel);

    m_castTypeBtn = new QPushButton(tr("Cast Address as Type..."), m_abiHeaderBar);
    m_castTypeBtn->setObjectName(QStringLiteral("castRegisterTypeBtn"));
    m_castTypeBtn->setAccessibleName(tr("Cast register address as type"));
    connect(m_castTypeBtn, &QPushButton::clicked, this, [this]() {
        const QString reg = selectedGprRegisterName();
        promptCastRegisterAsType(reg.isEmpty() ? QStringLiteral("rdi") : reg);
    });
    abiHdrFlow->addWidget(m_castTypeBtn);
    abiLay->addWidget(m_abiHeaderBar);

    const int rowH = (std::max)(20, QFontMetrics(core::ThemeManager::codeFont()).height() + 6);
    m_abiTable = new QTableWidget(m_abiSection);
    m_abiTable->setObjectName(QStringLiteral("abiArgsTable"));
    m_abiTable->setAccessibleName(tr("ABI entry arguments"));
    m_abiTable->setFrameShape(QFrame::NoFrame);
    m_abiTable->setAlternatingRowColors(true);
    m_abiTable->setColumnCount(2);
    m_abiTable->setHorizontalHeaderLabels({tr("SLOT / REG"), tr("DECODED VALUE")});
    m_abiTable->horizontalHeader()->setStretchLastSection(true);
    m_abiTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_abiTable->verticalHeader()->setVisible(false);
    m_abiTable->verticalHeader()->setDefaultSectionSize(rowH);
    m_abiTable->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_abiTable->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_abiTable->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_abiTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_abiTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_abiTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_abiTable->setMinimumHeight(0);
    m_abiTable->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_abiTable, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        if (QTableWidgetItem* it = m_abiTable->item(row, 0)) {
            const QString reg = it->data(Qt::UserRole).toString();
            uint64_t addr = 0ULL;
            if (parseRegisterAddress(reg, &addr)) emit openMemoryAtAddressRequested(addr);
        }
    });
    connect(m_abiTable, &QTableWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        const QModelIndex idx = m_abiTable->indexAt(pos);
        if (!idx.isValid()) return;
        QTableWidgetItem* it = m_abiTable->item(idx.row(), 0);
        if (!it) return;
        const QString reg = it->data(Qt::UserRole).toString();
        const bool isFloat = it->data(Qt::UserRole + 1).toBool();
        if (isFloat) return;
        QMenu menu(this);
        QAction* castAct = menu.addAction(tr("Cast Address as Type..."));
        QAction* memAct = menu.addAction(tr("Open in Memory View"));
        uint64_t addr = 0ULL;
        const bool hasAddr = parseRegisterAddress(reg, &addr);
        memAct->setEnabled(hasAddr);
        QAction* chosen = menu.exec(m_abiTable->viewport()->mapToGlobal(pos));
        if (chosen == castAct) promptCastRegisterAsType(reg);
        else if (chosen == memAct && hasAddr) emit openMemoryAtAddressRequested(addr);
    });
    abiLay->addWidget(m_abiTable, 1);

    // Create borderless monospace table widget with alternating rows, sorting, and scrollable columns.
    m_table = new QTableWidget(this);
    m_table->setObjectName("cutterRegisterTable");
    m_table->setAccessibleName(tr("Flat registers table"));
    m_table->setFrameShape(QFrame::NoFrame);
    m_table->setAlternatingRowColors(true);
    m_table->setColumnCount(2);
    m_table->setHorizontalHeaderLabels({"REG", "VALUE / ROLE"});
    m_table->setSortingEnabled(true);
    m_table->horizontalHeader()->setVisible(true);
    m_table->horizontalHeader()->setMinimumSectionSize(48);
    m_table->horizontalHeader()->setSectionsMovable(false);
    m_table->horizontalHeader()->setStretchLastSection(false);
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Interactive);
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Interactive);
    m_table->verticalHeader()->setVisible(false);
    m_table->verticalHeader()->setDefaultSectionSize(rowH);
    m_table->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_table->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_table->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_table->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_table->setTextElideMode(Qt::ElideNone);
    m_table->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setShowGrid(true);
    connect(m_table->horizontalHeader(), &QHeaderView::sectionResized, this, [this](int idx, int, int) {
        if (!m_adjustingColumns && idx == 0) m_userResizedTableCol0 = true;
    });

    QFont monoFont = core::ThemeManager::codeFont();
    monoFont.setStyleHint(QFont::Monospace);
    m_table->setFont(monoFont);
    if (m_abiTable) m_abiTable->setFont(monoFont);

    // Filter rows live whenever the search query text changes.
    connect(m_searchEdit, &QLineEdit::textChanged, this, &RegisterView::filterRegisters);

    // Activating (double-click or Enter) column 0 seeks to address; column 1 starts inline register editing.
    connect(m_table, &QTableWidget::cellActivated, this, [this](int row, int col) {
        if (col == 0) {
            if (QTableWidgetItem* nameItem = m_table->item(row, 0)) activateRegister(nameItem->text());
        } else if (col == 1 && m_table->item(row, 1)) {
            m_table->editItem(m_table->item(row, 1));
        }
    });

    // Commit inline cell edits on column 1 and emit registerEditRequested (reverting invalid values).
    connect(m_table, &QTableWidget::cellChanged, this, [this](int row, int col) {
        if (m_updatingTable || col != 1) return;
        const QString regName = m_table->item(row, 0) ? m_table->item(row, 0)->text().trimmed().toLower() : QString();
        const QString rawVal = m_table->item(row, 1) ? m_table->item(row, 1)->text().trimmed() : QString();
        if (regName.isEmpty() || rawVal.isEmpty()) return;
        if (!setRegisterValue(regName, rawVal) && m_table->item(row, 1)) {
            m_updatingTable = true;
            m_table->item(row, 1)->setText(m_currentRegisters.value(regName));
            m_updatingTable = false;
        }
    });

    m_table->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_table, &QTableWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        const QModelIndex idx = m_table->indexAt(pos);
        if (!idx.isValid()) return;
        const int row = idx.row();
        const QString regName = m_table->item(row, 0) ? m_table->item(row, 0)->text().trimmed() : QString();
        const QString fullVal = m_table->item(row, 1) ? m_table->item(row, 1)->text().trimmed() : QString();
        const QString regVal = fullVal.section(QLatin1Char(' '), 0, 0).trimmed();
        if (regVal.isEmpty()) return;
        QMenu menu(this);
        QAction* editAct = menu.addAction(tr("Edit Register Value..."));
        QAction* inspectAct = menu.addAction(tr("Inspect Full Value..."));
        menu.addSeparator();
        QAction* castAct = menu.addAction(tr("Cast Address as Type..."));
        QAction* memAct = menu.addAction(tr("Open in Memory View"));
        uint64_t parsedAddr = 0ULL;
        const bool hasAddr = parseRegisterAddress(regName, &parsedAddr);
        memAct->setEnabled(hasAddr);
        menu.addSeparator();
        QAction* calcAct = menu.addAction(tr("Open Register in Programmer's Calculator"));
        QAction* seekAct = menu.addAction(tr("Seek to Register Address"));
        QAction* chosen = menu.exec(m_table->viewport()->mapToGlobal(pos));
        if (chosen == editAct && m_table->item(row, 1)) {
            m_table->editItem(m_table->item(row, 1));
        } else if (chosen == inspectAct) {
            inspectFullValue(QStringLiteral("$%1 (Rank %2)").arg(regName).arg(m_focusedRank), fullVal);
        } else if (chosen == castAct) {
            promptCastRegisterAsType(regName);
        } else if (chosen == memAct && hasAddr) {
            emit openMemoryAtAddressRequested(parsedAddr);
        } else if (chosen == calcAct) {
            emit sendToCalculatorRequested(regVal);
            if (QWidget* win = window()) {
                QMetaObject::invokeMethod(win, "openProgrammerCalculatorWithText", Q_ARG(QString, regVal));
            }
        } else if (chosen == seekAct) {
            activateRegister(regName);
        }
    });

    buildSimdTreeToolbarAndTabs(this);
    syncRegisterChromeTheme();
    applyResponsiveControlMetrics();
    clearRegisters();

    auto refreshThemeAndCells = [this]() {
        syncRegisterChromeTheme();
        if (!m_table) return;
        const auto pal = gridlock::core::managers::ThemeManager::activePalette();
        const QColor canvasBg(pal.canvasHex);
        auto legible = [&](const QString& hex, const QColor& bg) -> QColor {
            const QColor c(hex);
            if (c.isValid() && gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(c, bg) >= 4.5) {
                return c;
            }
            return QColor(pal.contrastTextFor(bg.name()));
        };
        const QColor diffBg(pal.errorBgHex);
        const QColor diffFg = legible(pal.errorHex, diffBg);
        const QColor defaultFg(pal.textHex);
        const QColor ripFg = legible(pal.successHex, canvasBg);
        const QColor spFg = legible(pal.infoHex, canvasBg);
        const QColor flagsFg = legible(pal.warningHex, canvasBg);
        const bool prevUpdating = m_updatingTable;
        m_updatingTable = true;
        for (int r = 0; r < m_table->rowCount(); ++r) {
            QTableWidgetItem* nameItem = m_table->item(r, 0);
            QTableWidgetItem* valItem = m_table->item(r, 1);
            if (!nameItem || !valItem) continue;
            const QString key = nameItem->text().trimmed().toLower();
            if (m_modifiedRegisters.contains(key)) {
                nameItem->setForeground(diffFg);
                valItem->setForeground(diffFg);
                nameItem->setBackground(diffBg);
                valItem->setBackground(diffBg);
            } else {
                QColor roleFg = defaultFg;
                if (key == QStringLiteral("rip") || key == QStringLiteral("eip") || key == QStringLiteral("pc")) roleFg = ripFg;
                else if (key == QStringLiteral("rsp") || key == QStringLiteral("rbp") ||
                         key == QStringLiteral("esp") || key == QStringLiteral("ebp")) roleFg = spFg;
                else if (key.contains(QStringLiteral("flags"))) roleFg = flagsFg;
                nameItem->setForeground(roleFg);
                valItem->setForeground(roleFg);
                nameItem->setData(Qt::BackgroundRole, QVariant());
                valItem->setData(Qt::BackgroundRole, QVariant());
            }
        }
        m_updatingTable = prevUpdating;
        const int rh = (std::max)(20, QFontMetrics(core::ThemeManager::codeFont()).height() + 6);
        m_table->verticalHeader()->setDefaultSectionSize(rh);
        if (m_abiTable) m_abiTable->verticalHeader()->setDefaultSectionSize(rh);
        updateAbiSectionHighlightStyle();
        refreshAbiArgumentsTable();
        rebuildRegisterTree(m_lastOrderedRegs);
        applyResponsiveControlMetrics();
        updateResponsiveColumnWidths();
    };
    connect(&gridlock::core::managers::ThemeManager::instance(),
            &gridlock::core::managers::ThemeManager::themeChanged, this,
            [refreshThemeAndCells](const QString&) { refreshThemeAndCells(); });
    connect(&gridlock::core::managers::ThemeManager::instance(),
            &gridlock::core::managers::ThemeManager::themeModeChanged, this,
            [refreshThemeAndCells](bool) { refreshThemeAndCells(); });
}

bool RegisterView::setRegisterValue(const QString& regName, const QString& newValue) {
    QString key = regName.trimmed().toLower();
    if (key.startsWith(QLatin1Char('$'))) key = key.mid(1).trimmed();
    if (newValue.trimmed().startsWith(QLatin1Char('{'))) return false;
    const QString cleanVal = newValue.trimmed().section(QLatin1Char(' '), 0, 0).trimmed();
    if (key.isEmpty() || cleanVal.isEmpty()) return false;
    static const QRegularExpression kValidRegLiteralRe(
        QStringLiteral("^(?:0[xX][0-9a-fA-F]+|-?[0-9]+(?:\\.[0-9]+(?:[eE][+-]?[0-9]+)?)?)$"));
    if (!kValidRegLiteralRe.match(cleanVal).hasMatch()) return false;
    m_previousRegisters.insert(key, normalizeRegValue(m_currentRegisters.value(key)));
    m_currentRegisters.insert(key, cleanVal);
    m_modifiedRegisters.insert(key);
    for (auto& pair : m_lastOrderedRegs) {
        if (pair.first.trimmed().compare(key, Qt::CaseInsensitive) == 0) {
            pair.second = cleanVal;
        }
    }
    if (m_table && !m_updatingTable) {
        m_updatingTable = true;
        for (int r = 0; r < m_table->rowCount(); ++r) {
            if (m_table->item(r, 0) && m_table->item(r, 0)->text().compare(key, Qt::CaseInsensitive) == 0) {
                if (m_table->item(r, 1)) m_table->item(r, 1)->setText(cleanVal);
                break;
            }
        }
        m_updatingTable = false;
    }
    if (!m_lastOrderedRegs.isEmpty()) rebuildRegisterTree(m_lastOrderedRegs);
    emit registerEditRequested(m_focusedRank, key, cleanVal);
    return true;
}

QDialog* RegisterView::inspectFullValue(const QString& title, const QString& fullText) {
    m_lastInspectedFullValue = fullText;
    auto* dlg = findChild<QDialog*>(QStringLiteral("fullValueInspectorDialog"));
    if (!dlg) {
        dlg = new QDialog(this);
        dlg->setObjectName(QStringLiteral("fullValueInspectorDialog"));
        dlg->resize(520, 240);
        auto* v = new QVBoxLayout(dlg);
        v->setContentsMargins(10, 10, 10, 10);
        v->setSpacing(8);
        auto* te = new QPlainTextEdit(dlg);
        te->setObjectName(QStringLiteral("fullValueInspectorTextEdit"));
        te->setReadOnly(true);
        te->setWordWrapMode(QTextOption::WrapAnywhere);
        QFont mf(QStringLiteral("JetBrains Mono"), 10);
        mf.setStyleHint(QFont::Monospace);
        te->setFont(mf);
        v->addWidget(te, 1);
        auto* hb = new QHBoxLayout();
        hb->addStretch(1);
        auto* copyBtn = new QPushButton(tr("Copy to Clipboard"), dlg);
        copyBtn->setObjectName(QStringLiteral("fullValueInspectorCopyBtn"));
        auto* closeBtn = new QPushButton(tr("Close"), dlg);
        closeBtn->setObjectName(QStringLiteral("fullValueInspectorCloseBtn"));
        connect(copyBtn, &QPushButton::clicked, dlg, [te]() { QApplication::clipboard()->setText(te->toPlainText()); });
        connect(closeBtn, &QPushButton::clicked, dlg, &QDialog::close);
        hb->addWidget(copyBtn);
        hb->addWidget(closeBtn);
        v->addLayout(hb);
    }
    dlg->setWindowTitle(tr("Inspect Full Value - %1").arg(title));
    if (auto* te = dlg->findChild<QPlainTextEdit*>(QStringLiteral("fullValueInspectorTextEdit"))) te->setPlainText(fullText);
    dlg->show();
    return dlg;
}

/**
 * @brief Checks if a named register underwent mutation in the last update.
 *
 * @param name Register identifier (e.g., "rax", "rip").
 * @return True if register mutated, false otherwise.
 */
bool RegisterView::isRegisterModified(const QString& name) const {
    return m_modifiedRegisters.contains(name.trimmed().toLower());
}

/**
 * @brief Activates a register by parsing its address and emitting addressActivated.
 *
 * @param name Register identifier.
 * @return True if register contained a valid 64-bit hex address; false otherwise.
 */
bool RegisterView::activateRegister(const QString& name) {
    const QString key = name.trimmed().toLower();
    if (!m_currentRegisters.contains(key)) {
        return false;
    }
    bool ok = false;
    QString valStr = m_currentRegisters.value(key).trimmed();
    if (valStr.startsWith("0x", Qt::CaseInsensitive)) {
        valStr = valStr.mid(2);
    }
    const int spaceIdx = valStr.indexOf(' ');
    if (spaceIdx > 0) {
        valStr = valStr.left(spaceIdx);
    }
    const uint64_t addr = valStr.toULongLong(&ok, 16);
    if (!ok) {
        return false;
    }
    emit addressActivated(addr);
    return true;
}

/**
 * @brief Updates table items from an ordered list of register names and values.
 */
void RegisterView::applyRegisterMap(const QList<std::pair<QString, QString>>& orderedRegs,
                                    const QSet<QString>& extraChangedRegs) {
    if (orderedRegs.isEmpty()) {
        return;
    }
    m_updatingTable = true;

    const auto pal = gridlock::core::managers::ThemeManager::activePalette();
    const QColor canvasBg(pal.canvasHex);
    QPalette regPal = m_table->palette();
    regPal.setColor(QPalette::Base, canvasBg);
    regPal.setColor(QPalette::Text, QColor(pal.textHex));
    m_table->setPalette(regPal);
    auto legible = [&](const QString& hex, const QColor& bg) -> QColor {
        const QColor c(hex);
        if (c.isValid() && gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(c, bg) >= 4.5) {
            return c;
        }
        return QColor(pal.contrastTextFor(bg.name()));
    };
    const QColor diffBg(pal.errorBgHex);
    const QColor diffFg = legible(pal.errorHex, diffBg);
    const QColor defaultFg(pal.textHex);
    const QColor ripFg = legible(pal.successHex, canvasBg);
    const QColor spFg = legible(pal.infoHex, canvasBg);
    const QColor flagsFg = legible(pal.warningHex, canvasBg);

    const bool hasBaseline = !m_previousRegisters.isEmpty();
    m_modifiedRegisters.clear();
    for (const QString& rn : extraChangedRegs) {
        const QString norm = rn.trimmed().toLower();
        if (!norm.isEmpty()) m_modifiedRegisters.insert(norm);
    }
    m_currentRegisters.clear();

    QVector<QString> discoveredNames;
    discoveredNames.reserve(orderedRegs.size());
    for (const auto& p : orderedRegs) discoveredNames.append(p.first);
    auto archForStep = core::hpc::RegisterCatalog::detectArchitecture(discoveredNames);
    if (archForStep == core::hpc::CpuArch::Unknown) archForStep = m_preferredArch;

    const bool wasSorting = m_table->isSortingEnabled();
    m_table->setSortingEnabled(false);

    if (m_table->rowCount() != orderedRegs.size()) {
        m_table->setRowCount(orderedRegs.size());
    }

    QFont regularFont = m_table->font();
    QFont boldFont = regularFont;
    boldFont.setBold(true);

    m_widestTableCol0Text = QStringLiteral("eflags");
    m_widestTableCol1Text = QStringLiteral("0x0000000000000000");

    for (int row = 0; row < orderedRegs.size(); ++row) {
        const QString rawName = orderedRegs[row].first.trimmed();
        const QString key = rawName.toLower();
        const QString regVal = orderedRegs[row].second.trimmed();
        if (key.size() > m_widestTableCol0Text.size()) m_widestTableCol0Text = key;
        if (regVal.size() > m_widestTableCol1Text.size()) m_widestTableCol1Text = regVal;
        const QString normVal = normalizeRegValue(regVal);
        const bool isVec = core::hpc::RegisterCatalog::isVectorRegister(key, archForStep);

        bool changed = m_modifiedRegisters.contains(key);
        if (isVec) {
            const QString vecKey = QStringLiteral("%1:%2").arg(m_focusedRank).arg(key);
            const QByteArray nextBytes = core::hpc::RegisterCatalog::parseRegisterBytes(
                regVal, core::hpc::RegisterCatalog::expectedVectorByteWidth(key));
            if (const auto prevIt = m_currentVectorBytes.constFind(vecKey);
                prevIt != m_currentVectorBytes.constEnd()) {
                m_previousVectorBytes.insert(vecKey, prevIt.value());
                if (hasBaseline && prevIt.value() != nextBytes) {
                    changed = true;
                    m_modifiedRegisters.insert(key);
                }
            } else {
                m_previousVectorBytes.remove(vecKey);
            }
            m_currentVectorBytes.insert(vecKey, nextBytes);
        } else if (hasBaseline && m_previousRegisters.contains(key) &&
                   m_previousRegisters.value(key) != normVal) {
            changed = true;
            m_modifiedRegisters.insert(key);
        }

        m_previousRegisters.insert(key, normVal);
        m_currentRegisters.insert(key, regVal);

        QTableWidgetItem* nameItem = m_table->item(row, 0);
        if (!nameItem) {
            nameItem = new QTableWidgetItem(key);
            m_table->setItem(row, 0, nameItem);
        } else {
            nameItem->setText(key);
        }
        nameItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);

        QTableWidgetItem* valItem = m_table->item(row, 1);
        if (!valItem) {
            valItem = new QTableWidgetItem(regVal);
            m_table->setItem(row, 1, valItem);
        } else {
            valItem->setText(regVal);
        }
        const bool editable = !key.isEmpty() && !isVec && !regVal.startsWith(QLatin1Char('{'));
        valItem->setFlags(editable ? (Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable)
                                   : (Qt::ItemIsEnabled | Qt::ItemIsSelectable));

        QColor roleColor = defaultFg;
        if (key == QStringLiteral("rip") || key == QStringLiteral("eip") || key == QStringLiteral("pc")) {
            roleColor = ripFg;
        } else if (key == QStringLiteral("rsp") || key == QStringLiteral("rbp") ||
                   key == QStringLiteral("esp") || key == QStringLiteral("ebp")) {
            roleColor = spFg;
        } else if (key.contains(QStringLiteral("flags"))) {
            roleColor = flagsFg;
        }

        if (changed) {
            nameItem->setForeground(diffFg);
            valItem->setForeground(diffFg);
            nameItem->setBackground(diffBg);
            valItem->setBackground(diffBg);
            nameItem->setFont(boldFont);
            valItem->setFont(boldFont);
        } else {
            nameItem->setForeground(roleColor);
            valItem->setForeground(roleColor);
            nameItem->setBackground(Qt::NoBrush);
            valItem->setBackground(Qt::NoBrush);
            nameItem->setFont(regularFont);
            valItem->setFont(regularFont);
        }
    }

    m_table->setSortingEnabled(wasSorting);
    m_updatingTable = false;
    m_lastOrderedRegs = orderedRegs;
    rebuildRegisterTree(orderedRegs);
    filterRegisters(m_searchEdit ? m_searchEdit->text() : QString());
    refreshAbiArgumentsTable();
    updateResponsiveColumnWidths();
}

/**
 * @brief Filters visible register rows against @p filterText (name, hex, or decimal value).
 */
void RegisterView::filterRegisters(const QString& filterText) {
    if (!m_table) {
        return;
    }
    const QString q = filterText.trimmed();
    for (int r = 0; r < m_table->rowCount(); ++r) {
        if (q.isEmpty()) {
            m_table->setRowHidden(r, false);
            continue;
        }
        const QString regName = m_table->item(r, 0) ? m_table->item(r, 0)->text() : QString();
        const QString regVal = m_table->item(r, 1) ? m_table->item(r, 1)->text() : QString();
        bool match = regName.contains(q, Qt::CaseInsensitive) || regVal.contains(q, Qt::CaseInsensitive);
        if (!match && !regVal.isEmpty()) {
            // Also check unsigned decimal value when the register holds a hex address/integer.
            const QString normHex = normalizeRegValue(regVal);
            bool ok = false;
            const qulonglong decVal = normHex.startsWith(QLatin1String("0x"))
                                          ? normHex.mid(2).toULongLong(&ok, 16)
                                          : normHex.toULongLong(&ok, 16);
            if (ok && QString::number(decVal).contains(q)) {
                match = true;
            }
        }
        m_table->setRowHidden(r, !match);
    }
    filterRegisterTree(filterText);
}

/**
 * @brief Slot to update registers from a RankState telemetry snapshot.
 * @param state RankState struct containing integer-keyed register map.
 */
void RegisterView::updateRegisters(const gridlock::RankState& state) {
    setFrameHasSourceInfo(!core::hpc::SysVAmd64AbiDecoder::isStrippedOrSourcelessFrame(state.currentFile, state.currentLine));
    if (state.registers.isEmpty()) {
        return;
    }

    QList<std::pair<QString, QString>> ordered;
    for (auto it = state.registers.constBegin(); it != state.registers.constEnd(); ++it) {
        ordered.append({x86RegisterNameForIndex(it.key()), it.value()});
    }
    applyRegisterMap(ordered);
}

/**
 * @brief Slot to update registers from a QJsonArray of register objects.
 * @param registers JSON array of objects with "name" and "value" keys.
 */
void RegisterView::updateRegisters(const QJsonArray& registers) {
    if (registers.isEmpty()) {
        return;
    }

    QList<std::pair<QString, QString>> ordered;
    ordered.reserve(registers.size());
    for (int row = 0; row < registers.size(); ++row) {
        QJsonObject reg = registers[row].toObject();
        ordered.append({reg["name"].toString(), reg["value"].toString()});
    }
    applyRegisterMap(ordered);
}

/**
 * @brief Slot to update registers from a string-keyed QHash.
 *
 * Orders critical architectural registers (RIP, RSP, RBP) first for optimal inspection ergonomics.
 *
 * @param registers Map of register names to string values.
 */
void RegisterView::updateRegisters(const QHash<QString, QString>& registers) {
    if (registers.isEmpty()) {
        return;
    }

    QList<std::pair<QString, QString>> ordered;
    // Place rip, rsp, rbp first if present for inspection ergonomics
    const QStringList priorityKeys = {QStringLiteral("rip"), QStringLiteral("rsp"), QStringLiteral("rbp")};
    QSet<QString> seen;
    for (const QString& pk : priorityKeys) {
        for (auto it = registers.constBegin(); it != registers.constEnd(); ++it) {
            if (it.key().compare(pk, Qt::CaseInsensitive) == 0) {
                ordered.append({it.key().toLower(), it.value()});
                seen.insert(it.key().toLower());
            }
        }
    }
    for (auto it = registers.constBegin(); it != registers.constEnd(); ++it) {
        const QString k = it.key().toLower();
        if (!seen.contains(k)) {
            ordered.append({k, it.value()});
            seen.insert(k);
        }
    }
    applyRegisterMap(ordered);
}

void RegisterView::clearRegisters() {
    // Reset all cached register snapshots and clear table/tree rows for idle state.
    m_previousRegisters.clear();
    m_currentRegisters.clear();
    m_lastOrderedRegs.clear();
    m_previousVectorBytes.clear();
    m_currentVectorBytes.clear();
    m_opmaskValues.clear();
    m_activeOpmaskReg.clear();
    m_modifiedRegisters.clear();
    clearFtzDazSamples();
    m_detectedArch = core::hpc::CpuArch::Unknown;
    if (m_tree) m_tree->clear();
    if (m_archBadgeLabel) m_archBadgeLabel->setText(QStringLiteral("ARCH: -"));
    m_widestTreeCol0Text.clear();
    m_widestTreeCol1Text.clear();
    m_widestTableCol0Text.clear();
    m_widestTableCol1Text.clear();
    m_abiUserToggled = false;
    m_abiExpanded = false;
    if (m_opmaskCombo) {
        m_opmaskCombo->blockSignals(true);
        m_opmaskCombo->clear();
        m_opmaskCombo->addItem(tr("Mask: Off"), QString());
        m_opmaskCombo->setVisible(false);
        m_opmaskCombo->blockSignals(false);
    }
    if (m_table) m_table->setRowCount(0);
    if (m_abiTable) m_abiTable->setRowCount(0);
    if (m_abiSection) m_abiSection->setVisible(false);
    setFrameHasSourceInfo(true);
}

void RegisterView::setFrameHasSourceInfo(bool hasSource) {
    m_abiHighlighted = !hasSource;
    updateAbiSectionHighlightStyle();
    if (m_abiSection && m_abiSection->isVisible() && !m_abiUserToggled) {
        setAbiTableExpanded(m_abiHighlighted || height() >= 440, false);
    }
}

void RegisterView::updateAbiSectionHighlightStyle() {
    if (!m_abiHeaderLabel || !m_abiSection) return;
    const auto pal = core::managers::ThemeManager::instance().paletteForTheme(
        core::managers::ThemeManager::instance().activeThemeId());
    const QFont uiF = core::managers::ThemeManager::uiFont();
    const QString abiPt = QString::number((std::max)(8.0, (uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0) - 0.5), 'f', 1);
    if (m_abiHighlighted) {
        m_abiHeaderLabel->setText(tr("ABI Entry Arguments (SysV AMD64 - Stripped Frame)"));
        m_abiHeaderLabel->setStyleSheet(QStringLiteral("font-weight: 700; color: %1; font-size: %2pt;").arg(pal.warningHex, abiPt));
        m_abiSection->setStyleSheet(QStringLiteral("QWidget#abiArgsSection { border: 1px solid %1; border-radius: 3px; }").arg(pal.warningHex));
    } else {
        m_abiHeaderLabel->setText(tr("ABI Entry Arguments (SysV AMD64)"));
        m_abiHeaderLabel->setStyleSheet(QStringLiteral("font-weight: 600; color: %1; font-size: %2pt;").arg(pal.mutedTextHex, abiPt));
        m_abiSection->setStyleSheet(QStringLiteral("QWidget#abiArgsSection { border-bottom: 1px solid %1; }").arg(pal.borderHex));
    }
}

void RegisterView::refreshAbiArgumentsTable() {
    if (!m_abiTable) return;
    const bool isAmd64 = (effectiveArchitecture() == core::hpc::CpuArch::X86_64);
    const auto abiSlots = isAmd64 ? core::hpc::SysVAmd64AbiDecoder::decodeArguments(m_currentRegisters)
                                  : QVector<core::hpc::AbiArgumentSlot>{};
    m_abiTable->setRowCount(abiSlots.size());
    if (m_abiSection) m_abiSection->setVisible(!abiSlots.isEmpty());
    if (!abiSlots.isEmpty() && !m_abiUserToggled) {
        setAbiTableExpanded(m_abiHighlighted || height() >= 440, false);
    }
    const auto pal = core::managers::ThemeManager::instance().paletteForTheme(
        core::managers::ThemeManager::instance().activeThemeId());
    for (int i = 0; i < abiSlots.size(); ++i) {
        const auto& s = abiSlots[i];
        auto* slotItem = new QTableWidgetItem(QStringLiteral("%1 ($%2)").arg(s.roleLabel, s.regName));
        slotItem->setData(Qt::UserRole, s.regName);
        slotItem->setData(Qt::UserRole + 1, s.isFloat);
        auto* valItem = new QTableWidgetItem(s.decodedSummary);
        if (s.looksLikePointer) {
            valItem->setForeground(QColor(pal.accentHex));
            valItem->setToolTip(tr("Double-click or right-click to Cast Address as Type or Open in Memory View"));
        }
        m_abiTable->setItem(i, 0, slotItem);
        m_abiTable->setItem(i, 1, valItem);
    }
    updateResponsiveLayout();
}

QString RegisterView::selectedGprRegisterName() const {
    if (m_abiTable && m_abiTable->currentRow() >= 0) {
        if (QTableWidgetItem* it = m_abiTable->item(m_abiTable->currentRow(), 0)) {
            if (!it->data(Qt::UserRole + 1).toBool()) return it->data(Qt::UserRole).toString();
        }
    }
    if (m_table && m_table->currentRow() >= 0) {
        if (QTableWidgetItem* it = m_table->item(m_table->currentRow(), 0)) {
            return it->text().trimmed().toLower();
        }
    }
    return QString();
}

bool RegisterView::parseRegisterAddress(const QString& regName, uint64_t* outAddr) const {
    if (!outAddr) return false;
    const QString key = regName.trimmed().toLower();
    if (!m_currentRegisters.contains(key)) return false;
    QString valStr = m_currentRegisters.value(key).trimmed().section(QLatin1Char(' '), 0, 0).trimmed();
    if (valStr.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)) valStr = valStr.mid(2);
    bool ok = false;
    const uint64_t addr = valStr.toULongLong(&ok, 16);
    if (!ok) return false;
    *outAddr = addr;
    return true;
}

bool RegisterView::castRegisterAsType(const QString& regName, const QString& typeName) {
    const QString expr = core::hpc::SysVAmd64AbiDecoder::formatCastExpression(typeName, regName);
    if (expr.isEmpty()) return false;
    m_lastCastType = typeName.trimmed();
    emit castRegisterAsTypeRequested(regName.trimmed().toLower(), m_lastCastType, expr);
    return true;
}

void RegisterView::promptCastRegisterAsType(const QString& regName) {
    const QString cleanReg = regName.trimmed().toLower();
    if (cleanReg.isEmpty()) return;
    bool ok = false;
    const QString typeName = QInputDialog::getText(
        this, tr("Cast Register Address as Type"),
        tr("C++ type for $%1 (e.g. mfem::Vector, mfem::GMRESSolver, double[16]):").arg(cleanReg),
        QLineEdit::Normal, m_lastCastType, &ok).trimmed();
    if (ok && !typeName.isEmpty()) {
        (void)castRegisterAsType(cleanReg, typeName);
    }
}

void RegisterView::seedPreviewRegisters() {
    // Populate realistic baseline x86_64 registers exclusively for preview fixtures.
    const QHash<QString, QString> seedRegs = {
        {QStringLiteral("rax"), QStringLiteral("0x0000000000000000")},
        {QStringLiteral("rbx"), QStringLiteral("0x0000000000000001")},
        {QStringLiteral("rcx"), QStringLiteral("0x00007ffff7dc45a0")},
        {QStringLiteral("rdx"), QStringLiteral("0x00007fffffffe598")},
        {QStringLiteral("rsi"), QStringLiteral("0x00007fffffffe588")},
        {QStringLiteral("rdi"), QStringLiteral("0x0000000000000001")},
        {QStringLiteral("rbp"), QStringLiteral("0x00007fffffffe4a0")},
        {QStringLiteral("rsp"), QStringLiteral("0x00007fffffffe480")},
        {QStringLiteral("rip"), QStringLiteral("0x00401120 <main+0>")},
        {QStringLiteral("eflags"), QStringLiteral("0x00000246 [ PF ZF IF ]")},
        {QStringLiteral("r8"), QStringLiteral("0x0000000000000000")},
        {QStringLiteral("r9"), QStringLiteral("0x00007ffff7fe3b80")}};
    m_previousRegisters.clear();
    m_modifiedRegisters.clear();
    updateRegisters(seedRegs);
}

}  // namespace gridlock::ui

