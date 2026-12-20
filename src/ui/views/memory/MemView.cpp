/**
 * @file MemView.cpp
 * @brief Core MemView toolbar construction, pop-out windowing, rank focus, seek, and byte patching.
 *
 * Implements MemView UI layout (`HEX DUMP | LIBRARY MEMORY MAP`), standalone Pop-Out /
 * Dock Back window management, rank pinning and live `process_vm_readv` / debugger read
 * dispatch, byte patching, CSV/binary matrix export, and cross-rank diff triggers.
 */

#include "MemView.hpp"
#include "../../../core/hpc/memory/MemoryDiffer.hpp"
#include "../../../core/hpc/memory/MemoryExporter.hpp"
#include "../../../core/mpi/MpiLimits.hpp"

#include <QComboBox>
#include <QEvent>
#include <QFileDialog>
#include <QFont>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMetaObject>
#include <QPalette>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTextEdit>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <limits>
#include <utility>
#include <vector>
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "MemoryProfilerWidget.hpp"

namespace gridlock::ui {

/** @brief Parses a string representation of a hex or decimal (`0d`) address into a 64-bit integer. */
uint64_t MemView::parseHexAddress(const QString& address, bool* okOut) {
    QString trimmed = address.trimmed();
    bool isDecimal = false;
    if (trimmed.startsWith("0d", Qt::CaseInsensitive)) { trimmed = trimmed.mid(2); isDecimal = true; }
    else if (trimmed.startsWith("0x", Qt::CaseInsensitive)) { trimmed = trimmed.mid(2); }
    const int spaceIdx = trimmed.indexOf(' ');
    if (spaceIdx > 0) trimmed = trimmed.left(spaceIdx);
    bool ok = false;
    uint64_t val = isDecimal ? trimmed.toULongLong(&ok, 10) : trimmed.toULongLong(&ok, 16);
    if (!ok && !isDecimal) val = trimmed.toULongLong(&ok, 10);
    if (okOut) *okOut = ok;
    return ok ? val : 0ULL;
}

/** @brief Constructs a new MemView widget with segmented HEX DUMP / LIBRARY MEMORY MAP modes. */
MemView::MemView(QWidget* parent) : QWidget(parent) {
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    m_contentContainer = new QWidget(this);
    auto* containerLayout = new QVBoxLayout(m_contentContainer);
    containerLayout->setContentsMargins(0, 0, 0, 0);
    containerLayout->setSpacing(0);

    const QFont uiFont = gridlock::core::ThemeManager::uiFont();
    const int ctrlH = (std::max)(22, QFontMetrics(uiFont).height() + 6);
    auto* headerBar = new QWidget(m_contentContainer);
    m_headerBar = headerBar;
    headerBar->setObjectName("cutterMemHeader");
    headerBar->setMinimumHeight(ctrlH + 6);
    headerBar->setMaximumHeight(QWIDGETSIZE_MAX);
    auto* topLayout = new QHBoxLayout(headerBar);
    topLayout->setContentsMargins(6, 2, 6, 2);
    topLayout->setSpacing(6);

    auto configureToolbarButton = [uiFont, ctrlH](QPushButton* btn) {
        QFont boldFont = uiFont; boldFont.setBold(true); QFontMetrics fm(boldFont);
        const int textW = (std::max)(fm.horizontalAdvance(btn->text()), fm.horizontalAdvance(btn->text().toUpper()));
        btn->setMinimumWidth(textW + 20);
        btn->setMinimumHeight(ctrlH);
        btn->setMaximumHeight(QWIDGETSIZE_MAX);
        btn->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
    };

    m_hexModeBtn = new QPushButton(tr("HEX DUMP"), headerBar);
    m_hexModeBtn->setObjectName(QStringLiteral("memHexModeBtn"));
    m_hexModeBtn->setToolTip(tr("Show live hexadecimal and ASCII memory dump"));
    m_hexModeBtn->setCheckable(true); m_hexModeBtn->setChecked(true);
    configureToolbarButton(m_hexModeBtn);
    topLayout->addWidget(m_hexModeBtn);

    m_mapModeBtn = new QPushButton(tr("LIBRARY MEMORY MAP"), headerBar);
    m_mapModeBtn->setObjectName(QStringLiteral("memMapModeBtn"));
    m_mapModeBtn->setToolTip(tr("Show process virtual memory map and library regions"));
    m_mapModeBtn->setCheckable(true);
    configureToolbarButton(m_mapModeBtn);
    topLayout->addWidget(m_mapModeBtn);

    m_diffModeBtn = new QPushButton(tr("RANK DIFF"), headerBar);
    m_diffModeBtn->setObjectName(QStringLiteral("memDiffModeBtn"));
    m_diffModeBtn->setToolTip(tr("Show tabbed per-rank and per-thread memory differences"));
    m_diffModeBtn->setCheckable(true);
    configureToolbarButton(m_diffModeBtn);
    topLayout->addWidget(m_diffModeBtn);

    topLayout->addStretch(1);

    m_sourceBadge = new QLabel(tr("IDLE (NO BINARY)"), headerBar);
    m_sourceBadge->setObjectName(QStringLiteral("memSourceBadge"));
    m_sourceBadge->setToolTip(tr("Active memory data source and target rank"));
    m_sourceBadge->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
    m_sourceBadge->setMinimumHeight(ctrlH);
    m_sourceBadge->setMaximumHeight(QWIDGETSIZE_MAX);
    topLayout->addWidget(m_sourceBadge);

    m_popOutBtn = new QPushButton(tr("⤢ POP OUT"), headerBar);
    m_popOutBtn->setObjectName(QStringLiteral("memPopOutBtn"));
    m_popOutBtn->setToolTip(tr("Detach Memory View into a floating window (or dock back)"));
    configureToolbarButton(m_popOutBtn);
    topLayout->addWidget(m_popOutBtn);
    containerLayout->addWidget(headerBar);

    auto* hexBar = new QWidget(m_contentContainer);
    hexBar->setObjectName(QStringLiteral("cutterMemHexToolbar"));
    auto* hexVBox = new QVBoxLayout(hexBar);
    hexVBox->setContentsMargins(6, 3, 6, 3);
    hexVBox->setSpacing(3);
    m_hexOnlyWidgets.append(hexBar);

    auto* row1 = new QWidget(hexBar);
    row1->setObjectName(QStringLiteral("cutterMemHexRow1"));
    auto* row1Layout = new QHBoxLayout(row1);
    row1Layout->setContentsMargins(0, 0, 0, 0);
    row1Layout->setSpacing(4);

    row1Layout->addWidget(new QLabel("Addr:", row1));
    m_addressEdit = new QLineEdit(row1);
    m_addressEdit->setObjectName("cutterMemAddressEdit");
    m_addressEdit->setMinimumWidth(105);
    m_addressEdit->setPlaceholderText(tr("0x00000000"));
    m_addressEdit->setToolTip(tr("Start address or expression to inspect (hex 0x... or decimal 0d...)"));
    row1Layout->addWidget(m_addressEdit, 1);

    row1Layout->addWidget(new QLabel("Bytes:", row1));
    m_lengthBox = new QSpinBox(row1);
    m_lengthBox->setObjectName(QStringLiteral("memLengthSpin"));
    m_lengthBox->setRange(1, 4096); m_lengthBox->setValue(256);
    m_lengthBox->setMinimumWidth(68);
    m_lengthBox->setToolTip(tr("Number of bytes to read from target memory (1-4096)"));
    row1Layout->addWidget(m_lengthBox);

    row1Layout->addWidget(new QLabel("Type:", row1));
    m_typeBox = new QComboBox(row1);
    m_typeBox->setObjectName(QStringLiteral("memTypeCombo"));
    m_typeBox->addItems({"Int32", "Float", "Double", "Hex64", "Bytes"});
    m_typeBox->setMinimumWidth(74);
    m_typeBox->setToolTip(tr("Data interpretation format for memory values and export"));
    row1Layout->addWidget(m_typeBox);

    m_readBtn = new QPushButton("Read", row1);
    m_readBtn->setObjectName(QStringLiteral("memReadBtn"));
    m_readBtn->setToolTip(tr("Read memory window from the selected rank at the entered address"));
    configureToolbarButton(m_readBtn); row1Layout->addWidget(m_readBtn);
    m_exportBtn = new QPushButton("Export", row1);
    m_exportBtn->setObjectName(QStringLiteral("memExportBtn"));
    m_exportBtn->setToolTip(tr("Export current memory buffer as CSV or raw binary"));
    configureToolbarButton(m_exportBtn); row1Layout->addWidget(m_exportBtn);
    hexVBox->addWidget(row1);

    auto* row2a = new QWidget(hexBar);
    row2a->setObjectName(QStringLiteral("cutterMemHexRow2"));
    auto* row2aLayout = new QHBoxLayout(row2a);
    row2aLayout->setContentsMargins(0, 0, 0, 0);
    row2aLayout->setSpacing(4);

    row2aLayout->addWidget(new QLabel(tr("Scope:"), row2a));
    m_diffScopeCombo = new QComboBox(row2a);
    m_diffScopeCombo->setObjectName(QStringLiteral("memDiffScopeCombo"));
    m_diffScopeCombo->addItems({tr("Ranks"), tr("Threads")});
    m_diffScopeCombo->setToolTip(tr("Compare memory across MPI ranks or across threads within the Base rank"));
    row2aLayout->addWidget(m_diffScopeCombo);

    row2aLayout->addWidget(new QLabel(tr("Base:"), row2a));
    m_baselineRankBox = new QSpinBox(row2a); m_baselineRankBox->setObjectName(QStringLiteral("memBaselineRankSpin"));
    m_baselineRankBox->setRange(0, gridlock::core::mpi::kMaxMpiRanks - 1); m_baselineRankBox->setMinimumWidth(56);
    m_baselineRankBox->setToolTip(tr("Base MPI rank for memory reads and rank-to-rank diffs"));
    row2aLayout->addWidget(m_baselineRankBox);
    m_pinRankBtn = new QPushButton(tr("Pin Rank"), row2a); m_pinRankBtn->setObjectName(QStringLiteral("memPinRankBtn"));
    m_pinRankBtn->setCheckable(true); m_pinRankBtn->setChecked(false);
    m_pinRankBtn->setToolTip(tr("Pin MemView to the selected Base rank instead of following global rank focus"));
    configureToolbarButton(m_pinRankBtn); row2aLayout->addWidget(m_pinRankBtn);
    row2aLayout->addStretch(1);
    hexVBox->addWidget(row2a);

    auto* row2b = new QWidget(hexBar);
    row2b->setObjectName(QStringLiteral("cutterMemHexRow2Targets"));
    auto* row2bLayout = new QHBoxLayout(row2b);
    row2bLayout->setContentsMargins(0, 0, 0, 0);
    row2bLayout->setSpacing(4);

    row2bLayout->addWidget(new QLabel(tr("Target:"), row2b));
    m_targetRankBox = new QSpinBox(row2b);
    m_targetRankBox->setObjectName(QStringLiteral("memTargetRankSpin"));
    m_targetRankBox->setRange(0, gridlock::core::mpi::kMaxMpiRanks - 1); m_targetRankBox->setMinimumWidth(56);
    m_targetRankBox->setToolTip(tr("Comparison MPI rank (or thread ID in Threads mode)"));
    row2bLayout->addWidget(m_targetRankBox);

    m_diffTargetsEdit = new QLineEdit(row2b);
    m_diffTargetsEdit->setObjectName(QStringLiteral("memDiffTargetsEdit"));
    m_diffTargetsEdit->setPlaceholderText(tr("Targets: 1,2,3 or 1-4 or all"));
    m_diffTargetsEdit->setToolTip(tr("Optional comma/range list of ranks or threads to compare (max 16 tabs; empty uses Target)"));
    m_diffTargetsEdit->setMinimumWidth(96);
    row2bLayout->addWidget(m_diffTargetsEdit, 1);

    m_diffBtn = new QPushButton(tr("Diff Ranks"), row2b);
    m_diffBtn->setObjectName(QStringLiteral("memDiffBtn"));
    m_diffBtn->setToolTip(tr("Compare memory bytes between Base and Target ranks or threads in tabs"));
    configureToolbarButton(m_diffBtn); row2bLayout->addWidget(m_diffBtn);
    hexVBox->addWidget(row2b);
    containerLayout->addWidget(hexBar);

    m_viewStack = new QStackedWidget(m_contentContainer);
    m_dumpEdit = new QTextEdit(m_viewStack);
    m_dumpEdit->setObjectName("cutterHexDumpEdit");
    m_dumpEdit->setReadOnly(true);
    m_dumpEdit->setFrameShape(QFrame::NoFrame);
    m_dumpEdit->setFont(gridlock::core::ThemeManager::codeFont());
    m_dumpEdit->setPlaceholderText(tr("No memory loaded. Enter an address (e.g. 0x401000) and click Read, or pause execution to inspect memory."));
    m_dumpEdit->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_dumpEdit, &QTextEdit::customContextMenuRequested, this, [this](const QPoint& pos) {
        QPointer<QMenu> menu(m_dumpEdit->createStandardContextMenu());
        const QPointer<MemView> self(this);
        menu->addSeparator();
        const int byteOff = byteOffsetAtPosition(pos);
        const uint64_t cursorAddr = m_currentBaseAddress + static_cast<uint64_t>((std::max)(0, byteOff));
        const QString addrHex = QStringLiteral("0x%1").arg(cursorAddr, 0, 16).toUpper();
        QAction* addrAct = menu->addAction(tr("Open Address in Programmer's Calculator (%1)").arg(addrHex));
        int bits = 0;
        const QString wordHex = wordHexAtByteOffset(byteOff, &bits);
        QAction* wordAct = (bits > 0) ? menu->addAction(tr("Open %1-bit Word at Cursor in Programmer's Calculator (%2)").arg(bits).arg(wordHex)) : nullptr;
        QAction* chosen = menu->exec(m_dumpEdit->viewport()->mapToGlobal(pos));
        if (self) {
            if (chosen == addrAct) emit self->sendToCalculatorRequested(addrHex);
            else if (wordAct && chosen == wordAct) emit self->sendToCalculatorRequested(wordHex);
        }
        if (menu) menu->deleteLater();
    });

    QPalette p = m_dumpEdit->palette();
    p.setColor(QPalette::Base, QColor(gridlock::core::ConfigManager::instance().sourceBackground()));
    p.setColor(QPalette::Text, QColor(gridlock::core::ConfigManager::instance().sourceText()));
    m_dumpEdit->setPalette(p);

    m_profilerPlaceholder = new QWidget(m_viewStack);
    m_profilerPlaceholder->setObjectName(QStringLiteral("LazyMemoryProfilerPlaceholder"));
    m_diffTabWidget = new QTabWidget(m_viewStack);
    m_diffTabWidget->setObjectName(QStringLiteral("memDiffTabWidget"));
    m_diffTabWidget->setDocumentMode(true);
    m_diffTabWidget->setElideMode(Qt::ElideRight);
    m_viewStack->addWidget(m_dumpEdit);
    m_viewStack->addWidget(m_profilerPlaceholder);
    m_viewStack->addWidget(m_diffTabWidget);
    containerLayout->addWidget(m_viewStack, 1);
    mainLayout->addWidget(m_contentContainer, 1);

    m_placeholderWidget = new QWidget(this); m_placeholderWidget->setVisible(false);
    auto* phLayout = new QVBoxLayout(m_placeholderWidget); phLayout->addStretch(1);
    auto* dockBackBtn = new QPushButton(tr("Memory View is popped out - Click to Dock Back"), m_placeholderWidget);
    dockBackBtn->setObjectName(QStringLiteral("memDockBackPlaceholderBtn"));
    phLayout->addWidget(dockBackBtn, 0, Qt::AlignCenter); phLayout->addStretch(1);
    mainLayout->addWidget(m_placeholderWidget, 1);

    connect(m_readBtn, &QPushButton::clicked, this, &MemView::onReadClicked);
    connect(m_addressEdit, &QLineEdit::returnPressed, this, &MemView::onReadClicked);
    connect(m_exportBtn, &QPushButton::clicked, this, &MemView::onExportMatrixClicked);
    connect(m_diffBtn, &QPushButton::clicked, this, &MemView::onDiffClicked);
    connect(m_popOutBtn, &QPushButton::clicked, this, [this]() { setPoppedOut(!m_isPoppedOut); });
    connect(dockBackBtn, &QPushButton::clicked, this, [this]() { setPoppedOut(false); });
    connect(m_baselineRankBox, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int val) {
        m_focusedRank = (std::max)(0, val);
        if (!isRankPinned()) emit rankSelected(m_focusedRank);
    });

    connect(m_hexModeBtn, &QPushButton::clicked, this, [this]() {
        m_hexModeBtn->setChecked(true);
        if (m_mapModeBtn) m_mapModeBtn->setChecked(false);
        if (m_diffModeBtn) m_diffModeBtn->setChecked(false);
        setHexControlsVisible(true); if (m_viewStack) m_viewStack->setCurrentIndex(0);
    });
    connect(m_mapModeBtn, &QPushButton::clicked, this, [this]() {
        m_mapModeBtn->setChecked(true);
        if (m_hexModeBtn) m_hexModeBtn->setChecked(false);
        if (m_diffModeBtn) m_diffModeBtn->setChecked(false);
        setHexControlsVisible(false);
        MemoryProfilerWidget* prof = ensureMemoryProfiler();
        if (m_viewStack) m_viewStack->setCurrentIndex(1);
        const int rank = focusedRank();
        const qint64 pid = m_pidGetter ? m_pidGetter(rank) : 0LL;
        if (pid > 0 && prof) prof->refreshForPid(pid);
    });
    connect(m_diffModeBtn, &QPushButton::clicked, this, [this]() {
        if (m_diffModeBtn) m_diffModeBtn->setChecked(true);
        if (m_hexModeBtn) m_hexModeBtn->setChecked(false);
        if (m_mapModeBtn) m_mapModeBtn->setChecked(false);
        setHexControlsVisible(true);
        if (!m_hasDiffBatch) ensureDiffEmptyStateTab();
        if (m_viewStack) m_viewStack->setCurrentIndex(2);
    });
    connect(m_typeBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (m_hasDiffBatch) rerenderTabbedDiff();
    });

    clear(); reloadStyle();
    auto& tm = gridlock::core::ThemeManager::instance();
    connect(&tm, &gridlock::core::ThemeManager::themeChanged, this, [this](const QString&) { reloadStyle(); });
    connect(&tm, &gridlock::core::ThemeManager::themeModeChanged, this, [this](bool) {
        if (m_lastStyledThemeId != gridlock::core::ThemeManager::instance().activeThemeId()) reloadStyle();
    });
}

MemView::~MemView() {
    if (!m_popOutWindow) return;
    m_popOutWindow->removeEventFilter(this);
    if (m_isPoppedOut && m_contentContainer) {
        if (auto* l = m_popOutWindow->layout()) l->removeWidget(m_contentContainer);
        m_contentContainer->setParent(this);
    }
    delete m_popOutWindow; m_popOutWindow = nullptr;
}

MemoryProfilerWidget* MemView::ensureMemoryProfiler() {
    if (m_profilerWidget) return m_profilerWidget;
    m_profilerWidget = new MemoryProfilerWidget(m_viewStack ? static_cast<QWidget*>(m_viewStack) : static_cast<QWidget*>(this));
    if (m_viewStack && m_profilerPlaceholder) {
        const int idx = m_viewStack->indexOf(m_profilerPlaceholder);
        if (idx >= 0) {
            const bool wasCurrent = (m_viewStack->currentIndex() == idx);
            m_viewStack->removeWidget(m_profilerPlaceholder);
            m_viewStack->insertWidget(idx, m_profilerWidget);
            if (wasCurrent) m_viewStack->setCurrentIndex(idx);
            m_profilerPlaceholder->deleteLater();
            m_profilerPlaceholder = nullptr;
        }
    }
    connect(m_profilerWidget, &MemoryProfilerWidget::inspectAddressRequested, this, [this](uint64_t addr) {
        if (m_hexModeBtn) m_hexModeBtn->setChecked(true);
        if (m_mapModeBtn) m_mapModeBtn->setChecked(false);
        setHexControlsVisible(true);
        if (m_viewStack) m_viewStack->setCurrentIndex(0);
        seekToAddress(addr);
    });
    m_profilerWidget->setAvailableRanks(m_lastProfilerRankCount, m_lastProfilerRank, m_pidGetter);
    return m_profilerWidget;
}

void MemView::setLiveMemoryCallbacks(RankAddressResolver resolver, RankBytesFetcher fetcher, RankPidGetter pidGetter) {
    m_addressResolver = std::move(resolver); m_bytesFetcher = std::move(fetcher); m_pidGetter = std::move(pidGetter);
    m_lastProfilerRankCount = 1;
    m_lastProfilerRank = 0;
    if (m_profilerWidget) m_profilerWidget->setAvailableRanks(1, 0, m_pidGetter);
}

bool MemView::isMemoryMapMode() const { return m_viewStack && m_viewStack->currentIndex() == 1; }
bool MemView::isRankDiffMode() const { return m_viewStack && m_viewStack->currentIndex() == 2; }

void MemView::openRankDiffMode() {
    if (m_diffModeBtn) m_diffModeBtn->setChecked(true);
    if (m_hexModeBtn) m_hexModeBtn->setChecked(false);
    if (m_mapModeBtn) m_mapModeBtn->setChecked(false);
    setHexControlsVisible(true);
    if (m_viewStack) m_viewStack->setCurrentIndex(2);
    if (m_addressEdit) {
        m_addressEdit->setFocus(Qt::OtherFocusReason);
        m_addressEdit->selectAll();
    }
}

bool MemView::applyExamineFormat(uint64_t address, const QString& xFormat) {
    const QString fmt = xFormat.trimmed().toLower();
    m_activeExamineFormat = fmt;
    if (m_hexModeBtn) m_hexModeBtn->setChecked(true);
    if (m_mapModeBtn) m_mapModeBtn->setChecked(false);
    setHexControlsVisible(true);
    if (m_viewStack) m_viewStack->setCurrentIndex(0);

    int byteLen = 128;
    QString typeLabel = QStringLiteral("Hex64");
    if (fmt == QLatin1String("x/16gx")) {
        byteLen = 128;
        typeLabel = QStringLiteral("Hex64");
    } else if (fmt == QLatin1String("x/16wx")) {
        byteLen = 64;
        typeLabel = QStringLiteral("Int32");
    } else if (fmt == QLatin1String("x/16fx")) {
        byteLen = 64;
        typeLabel = QStringLiteral("Float");
    } else if (fmt == QLatin1String("x/8gf")) {
        byteLen = 64;
        typeLabel = QStringLiteral("Double");
    } else if (fmt == QLatin1String("x/32bx")) {
        byteLen = 32;
        typeLabel = QStringLiteral("Bytes");
    }
    if (m_lengthBox) m_lengthBox->setValue(byteLen);
    if (m_typeBox) {
        const int idx = m_typeBox->findText(typeLabel, Qt::MatchFixedString);
        if (idx >= 0) m_typeBox->setCurrentIndex(idx);
    }
    if (m_sourceBadge) {
        m_sourceBadge->setText(QStringLiteral("%1 @ 0x%2").arg(fmt.isEmpty() ? QStringLiteral("x/16gx") : fmt).arg(address, 0, 16));
    }
    return seekToAddress(address);
}
int MemView::focusedRank() const { return m_baselineRankBox ? m_baselineRankBox->value() : m_focusedRank; }
bool MemView::isRankPinned() const { return m_pinRankBtn && m_pinRankBtn->isChecked(); }
void MemView::setRankPinned(bool pinned) { if (m_pinRankBtn) m_pinRankBtn->setChecked(pinned); }

void MemView::setFocusedRank(int rank, int rankCount) {
    const int cappedCount = (rankCount > 0)
                                ? std::clamp(rankCount, 1, gridlock::core::mpi::kMaxMpiRanks)
                                : (std::max)(1, (std::min)(m_lastProfilerRankCount, gridlock::core::mpi::kMaxMpiRanks));
    const int maxRank = (std::max)(0, cappedCount - 1);
    if (rankCount > 0) {
        if (m_baselineRankBox) m_baselineRankBox->setMaximum(maxRank);
        if (m_targetRankBox) m_targetRankBox->setMaximum(maxRank);
    }
    const int target = std::clamp(rank, 0, m_baselineRankBox ? m_baselineRankBox->maximum() : maxRank);
    if (isRankPinned()) return;
    m_focusedRank = target;
    if (m_baselineRankBox && m_baselineRankBox->value() != target) {
        QSignalBlocker sb(m_baselineRankBox);
        m_baselineRankBox->setValue(target);
    }
    const qint64 pid = m_pidGetter ? m_pidGetter(target) : 0LL;
    notifyRankStoppedOrSelected(target, pid, rankCount > 0 ? rankCount : (std::max)(1, target + 1));
    if (pid > 0 && m_currentBaseAddress != 0ULL && m_bytesFetcher) {
        const QByteArray bytes = m_bytesFetcher(target, m_currentBaseAddress, m_lengthBox ? m_lengthBox->value() : 256);
        if (!bytes.isEmpty()) setMemoryData(static_cast<qint64>(m_currentBaseAddress), QString::fromLatin1(bytes.toHex()));
    }
}

void MemView::notifyRankStoppedOrSelected(int rank, qint64 pid, int rankCount) {
    if (isRankPinned() && rank != focusedRank()) return;
    if (pid > 0) setSourceModeLabel(QStringLiteral("LIVE RANK %1 (PID %2)").arg(rank).arg(pid));
    m_lastProfilerRankCount = (std::max)(1, rankCount);
    m_lastProfilerRank = (std::max)(0, rank);
    if (!m_profilerWidget) return;
    m_profilerWidget->setAvailableRanks(rankCount, rank, m_pidGetter);
    if (isMemoryMapMode() && (isVisible() || m_isPoppedOut) && pid > 0) m_profilerWidget->refreshForPid(pid);
}

void MemView::setHexControlsVisible(bool visible) {
    for (QWidget* w : m_hexOnlyWidgets) if (w) w->setVisible(visible);
}

void MemView::setPoppedOut(bool poppedOut) {
    if (poppedOut == m_isPoppedOut || !m_contentContainer) return;
    m_isPoppedOut = poppedOut;
    auto* rootLayout = qobject_cast<QVBoxLayout*>(layout());
    if (poppedOut) {
        if (!m_popOutWindow) {
            m_popOutWindow = new QWidget(nullptr, Qt::Window | Qt::WindowMinimizeButtonHint | Qt::WindowMaximizeButtonHint | Qt::WindowCloseButtonHint);
            m_popOutWindow->setWindowTitle(tr("GridLock - Memory View & Library Memory Map"));
            m_popOutWindow->resize(1280, 820);
            auto* winLayout = new QVBoxLayout(m_popOutWindow); winLayout->setContentsMargins(0, 0, 0, 0);
            m_popOutWindow->installEventFilter(this);
            connect(this, &QObject::destroyed, m_popOutWindow, &QObject::deleteLater);
        }
        if (rootLayout) rootLayout->removeWidget(m_contentContainer);
        if (m_placeholderWidget) m_placeholderWidget->setVisible(true);
        m_popOutWindow->layout()->addWidget(m_contentContainer); m_contentContainer->show();
        if (m_popOutBtn) { m_popOutBtn->setText(QStringLiteral("⤡ DOCK")); m_popOutBtn->setMinimumWidth(m_popOutBtn->fontMetrics().horizontalAdvance(QStringLiteral("⤡ DOCK")) + 24); }
        m_popOutWindow->show(); m_popOutWindow->raise(); m_popOutWindow->activateWindow();
    } else {
        if (m_popOutWindow) { m_popOutWindow->layout()->removeWidget(m_contentContainer); m_popOutWindow->hide(); }
        if (m_placeholderWidget) m_placeholderWidget->setVisible(false);
        if (rootLayout) rootLayout->insertWidget(0, m_contentContainer, 1);
        m_contentContainer->show();
        if (m_popOutBtn) { m_popOutBtn->setText(QStringLiteral("⤢ POP OUT")); m_popOutBtn->setMinimumWidth(m_popOutBtn->fontMetrics().horizontalAdvance(QStringLiteral("⤢ POP OUT")) + 24); }
    }
}

bool MemView::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_popOutWindow && event && event->type() == QEvent::Close) {
        event->ignore();
        setPoppedOut(false);
        return true;
    }
    return QWidget::eventFilter(watched, event);
}

void MemView::clear() {
    m_currentBaseAddress = 0ULL; m_previousBaseAddress = 0ULL;
    m_changedByteCount = 0; m_hasDiffBaseline = false;
    m_hasUserPinnedWatch = false;
    m_lastRawData.clear(); m_previousRawData.clear();
    m_unpatchedRawData.clear(); m_patchedBytes.clear();
    if (m_addressEdit) m_addressEdit->clear();
    if (m_dumpEdit) m_dumpEdit->clear();
    if (m_profilerWidget) m_profilerWidget->clear();
    setSourceModeLabel(QStringLiteral("IDLE (NO BINARY)"));
}

bool MemView::syncStackPointerIfUnpinned(uint64_t spAddress, const QString& regExpr) {
    if (hasPinnedWatchAddress()) return false;
    if (m_hexModeBtn) m_hexModeBtn->setChecked(true);
    if (m_mapModeBtn) m_mapModeBtn->setChecked(false);
    setHexControlsVisible(true);
    if (m_viewStack) m_viewStack->setCurrentIndex(0);

    if (spAddress != 0ULL) {
        return seekToAddress(spAddress);
    }
    const QString expr = regExpr.trimmed();
    if (expr.isEmpty()) return false;
    const int rank = m_baselineRankBox ? m_baselineRankBox->value() : m_focusedRank;
    bool ok = false;
    const uint64_t resolved = m_addressResolver ? m_addressResolver(rank, expr, &ok) : 0ULL;
    if (ok && resolved != 0ULL) {
        return seekToAddress(resolved);
    }
    if (m_addressEdit) m_addressEdit->setText(expr);
    emit requestMemory(expr, m_lengthBox ? m_lengthBox->value() : 256);
    return true;
}

bool MemView::seekToAddress(uint64_t address) {
    if (address == 0ULL) return false;
    m_currentBaseAddress = address;
    const QString formatted = QStringLiteral("0x%1").arg(address, 8, 16, QChar('0'));
    if (m_addressEdit) m_addressEdit->setText(formatted);
    const int rank = m_baselineRankBox ? m_baselineRankBox->value() : 0;
    const int len = m_lengthBox ? m_lengthBox->value() : 256;
    const qint64 pid = m_pidGetter ? m_pidGetter(rank) : 0LL;
    if (pid > 0 && m_bytesFetcher) {
        const QByteArray liveBytes = m_bytesFetcher(rank, address, len);
        if (!liveBytes.isEmpty()) {
            setMemoryData(static_cast<qint64>(address), QString::fromLatin1(liveBytes.toHex()));
            setSourceModeLabel(QStringLiteral("LIVE RANK %1 (PID %2)").arg(rank).arg(pid));
            return true;
        }
    }
    emit requestMemory(formatted, len);
    return true;
}

void MemView::onReadClicked() {
    const QString rawInput = m_addressEdit ? m_addressEdit->text().trimmed() : QString();
    if (gridlock::core::hpc::DwarfStructLayoutAnalyzer::parseTypedCastExpression(rawInput, nullptr, nullptr)) {
        (void)applyTypedCastExpression(rawInput);
        return;
    }
    const QString addr = m_addressEdit ? m_addressEdit->text().trimmed() : QString();
    if (addr.isEmpty()) return;
    m_hasUserPinnedWatch = true;
    const int rank = m_baselineRankBox ? m_baselineRankBox->value() : 0;
    const int len = m_lengthBox ? m_lengthBox->value() : 256;

    bool ok = false;
    uint64_t resolved = m_addressResolver ? m_addressResolver(rank, addr, &ok) : 0ULL;
    if (!ok || resolved == 0ULL) resolved = parseHexAddress(addr, &ok);
    if (ok && resolved != 0ULL) m_currentBaseAddress = resolved;

    const qint64 pid = m_pidGetter ? m_pidGetter(rank) : 0LL;
    if (ok && resolved != 0ULL && pid > 0 && m_bytesFetcher) {
        const QByteArray liveBytes = m_bytesFetcher(rank, resolved, len);
        if (!liveBytes.isEmpty()) {
            bool isLiteralHex = false;
            (void)parseHexAddress(addr, &isLiteralHex);
            setMemoryData(static_cast<qint64>(resolved), QString::fromLatin1(liveBytes.toHex()));
            setSourceModeLabel(QStringLiteral("LIVE RANK %1 (PID %2)").arg(rank).arg(pid));
            if (!isLiteralHex && m_addressEdit) m_addressEdit->setText(addr);
            return;
        }
    }
    emit requestMemory(addr, len);
}

bool MemView::patchBytes(uint64_t address, const QByteArray& newBytes) {
    if (newBytes.isEmpty()) return false;
    const uint64_t spanMinusOne = static_cast<uint64_t>(newBytes.size() - 1);
    if (spanMinusOne > (std::numeric_limits<uint64_t>::max)() - address) return false;
    for (int i = 0; i < newBytes.size(); ++i) m_patchedBytes.insert(address + static_cast<uint64_t>(i), newBytes.at(i));
    if (!m_lastRawData.isEmpty() && address >= m_currentBaseAddress &&
        (address - m_currentBaseAddress) < static_cast<uint64_t>(m_lastRawData.size())) {
        const qsizetype baseOffset = static_cast<qsizetype>(address - m_currentBaseAddress);
        const qsizetype copyLen = (std::min)(newBytes.size(), m_lastRawData.size() - baseOffset);
        for (qsizetype i = 0; i < copyLen; ++i) m_lastRawData[baseOffset + i] = newBytes.at(i);
        if (m_dumpEdit) m_dumpEdit->setHtml(formatHexDumpHtml(m_currentBaseAddress, m_lastRawData, m_previousRawData));
    }
    emit bytesPatched(address, newBytes);
    return true;
}

void MemView::revertAllPatches() {
    m_patchedBytes.clear();
    if (!m_unpatchedRawData.isEmpty()) {
        m_lastRawData = m_unpatchedRawData;
        if (m_dumpEdit) m_dumpEdit->setHtml(formatHexDumpHtml(m_currentBaseAddress, m_lastRawData, m_previousRawData));
    }
}

void MemView::onExportMatrixClicked() {
    if (m_lastRawData.isEmpty()) {
        QMessageBox::warning(this, "No Data", "No memory data available to export. Please read memory first.");
        return;
    }
    const QString fileName = QFileDialog::getSaveFileName(this, "Export Memory Matrix", "", "CSV Files (*.csv);;Binary Files (*.bin);;All Files (*)");
    if (fileName.isEmpty()) return;

    std::vector<uint8_t> buffer(m_lastRawData.begin(), m_lastRawData.end());
    const int typeIndex = m_typeBox->currentIndex();
    if (m_exportBtn) { m_exportBtn->setEnabled(false); m_exportBtn->setText(tr("Exporting...")); }
    QPointer<MemView> self(this);
    (void)QtConcurrent::run([self, buffer = std::move(buffer), fileName, typeIndex]() {
        bool ok = false;
        if (fileName.endsWith(".csv", Qt::CaseInsensitive)) {
            gridlock::core::hpc::DataType type = gridlock::core::hpc::DataType::Int32;
            int typeSize = sizeof(int32_t);
            if (typeIndex == 1) { type = gridlock::core::hpc::DataType::Float; typeSize = sizeof(float); }
            else if (typeIndex == 2) { type = gridlock::core::hpc::DataType::Double; typeSize = sizeof(double); }
            const int cols = (std::max)(1, static_cast<int>(buffer.size()) / typeSize);
            ok = gridlock::core::hpc::MemoryExporter::exportToCsv(fileName.toStdString(), buffer, 1, cols, type);
        } else {
            ok = gridlock::core::hpc::MemoryExporter::exportToBinary(fileName.toStdString(), buffer);
        }
        if (!self) return;
        QMetaObject::invokeMethod(
            self,
            [self, ok, fileName]() {
                if (!self) return;
                if (self->m_exportBtn) { self->m_exportBtn->setEnabled(true); self->m_exportBtn->setText(tr("Export")); }
                if (ok) {
                    QMessageBox::information(self, tr("Export Complete"),
                                             tr("Exported memory buffer to:\n%1").arg(fileName));
                } else {
                    QMessageBox::warning(self, tr("Export Failed"),
                                         tr("Could not write memory buffer to:\n%1").arg(fileName));
                }
            },
            Qt::QueuedConnection);
    });
}

void MemView::onDiffClicked() {
    const int baselineRank = m_baselineRankBox ? m_baselineRankBox->value() : 0;
    const int targetVal = m_targetRankBox ? m_targetRankBox->value() : 0;
    const QString addrStr = m_addressEdit ? m_addressEdit->text().trimmed() : QString();
    const int length = m_lengthBox ? std::clamp(m_lengthBox->value(), 1, MemoryRankDiffCoordinator::kMaxDiffBytes) : 256;
    if (addrStr.isEmpty()) {
        QMessageBox::warning(this, tr("Invalid Address"), tr("Please enter a valid hex address, register, or symbol expression."));
        return;
    }

    const MemoryCompareScope scope =
        (m_diffScopeCombo && m_diffScopeCombo->currentIndex() == 1)
            ? MemoryCompareScope::Threads
            : MemoryCompareScope::Ranks;
    const int maxCount = (scope == MemoryCompareScope::Threads)
                             ? gridlock::core::mpi::kMaxMpiRanks
                             : (std::max)(1, (std::min)(m_lastProfilerRankCount, gridlock::core::mpi::kMaxMpiRanks));
    QVector<int> targets;
    const QString spec = m_diffTargetsEdit ? m_diffTargetsEdit->text().trimmed() : QString();
    if (!spec.isEmpty()) {
        targets = MemoryRankDiffCoordinator::parseTargetSpec(
            spec, scope == MemoryCompareScope::Threads ? 0 : baselineRank, maxCount);
    }
    if (targets.isEmpty()) {
        targets.append(targetVal);
    }

    MemoryDiffRequest req;
    req.scope = scope;
    req.baselineRank = baselineRank;
    req.baselineThreadId = 0;
    req.targetIds = std::move(targets);
    req.addressExpression = addrStr;
    req.length = length;

    emit requestTabbedMemoryDiff(req);
    emit requestMemoryDiff(baselineRank, req.targetIds.first(), addrStr, length);
}

}  // namespace gridlock::ui
