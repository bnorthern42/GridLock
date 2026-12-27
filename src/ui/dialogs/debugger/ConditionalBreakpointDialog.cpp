/**
 * @file ConditionalBreakpointDialog.cpp
 * @brief Implementation of the cursor-anchored breakpoint configuration callout popover.
 *
 * Implements a frameless dark-slate popover card with an antialiased top callout pointer
 * triangle, breakpoint enablement checkbox, multi-rank vs. single-rank suspension scope
 * radio controls, MPI condition presets, and screen-clamped global anchor positioning.
 */

#include "ConditionalBreakpointDialog.hpp"
#include "core/lsp/ClangdLspClient.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"

#include <algorithm>

#include <QAbstractItemView>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDialogButtonBox>
#include <QFontMetrics>
#include <QFrame>
#include <QGuiApplication>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QShowEvent>
#include <QSpinBox>
#include <QStringListModel>
#include <QTimer>
#include <QVBoxLayout>
#include <QWindow>

namespace gridlock::ui {

namespace {
constexpr int kPopoverWidthPx = 396;
constexpr int kPopoverMinHeightPx = 310;
constexpr int kCalloutCaretHeightPx = 10;
constexpr int kDefaultAnchorCaretOffsetPx = 18;
constexpr int kAnchorVerticalGapPx = 6;
constexpr int kScreenEdgeMarginPx = 8;

bool isRemoveShortcutKeyEvent(const QKeyEvent* keyEvent) noexcept {
    if (!keyEvent || keyEvent->key() != Qt::Key_F9) return false;
    // Reject Ctrl, Shift, and Meta chords while accepting plain F9 as well as KeypadModifier,
    // GroupSwitchModifier, and AltModifier (libxdo / xdotool key F9 sets Mod1Mask on Linux
    // evdev XKB maps where XK_F9 spans levels 0..5 before XF86Switch_VT_9).
    constexpr Qt::KeyboardModifiers kDisallowedMods =
        Qt::ControlModifier | Qt::ShiftModifier | Qt::MetaModifier;
    return (keyEvent->modifiers() & kDisallowedMods) == Qt::NoModifier;
}
}  // namespace

/**
 * @brief Intercepts F9 across all dialog children and arrow/enter/tab keys for LSP completion navigation.
 */
bool ConditionalBreakpointDialog::eventFilter(QObject* watched, QEvent* event) {
    if (event && (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        if (isRemoveShortcutKeyEvent(keyEvent)) {
            bool inDialog = (watched == this) || (windowHandle() && watched == windowHandle());
            if (!inDialog) {
                if (auto* w = qobject_cast<QWidget*>(watched)) {
                    inDialog = (w == this || isAncestorOf(w));
                }
            }
            if (!inDialog && isVisible() && isModal() && QApplication::activeModalWidget() == this) {
                inDialog = true;
            }
            if (inDialog) {
                if (event->type() == QEvent::ShortcutOverride) {
                    keyEvent->accept();
                    return true;
                }
                keyEvent->accept();
                triggerRemoveBreakpoint();
                return true;
            }
        }
    }
    if (watched == m_conditionEdit && event && event->type() == QEvent::KeyPress && m_completionPopup && m_completionPopup->isVisible()) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        if (keyEvent->key() == Qt::Key_Down) {
            m_completionPopup->selectNext();
            return true;
        }
        if (keyEvent->key() == Qt::Key_Up) {
            m_completionPopup->selectPrevious();
            return true;
        }
        if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter || keyEvent->key() == Qt::Key_Tab) {
            if (m_completionPopup->selectCurrent()) {
                return true;
            }
        }
        if (keyEvent->key() == Qt::Key_Escape) {
            m_completionPopup->hide();
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

/**
 * @brief Constructs the frameless cursor-anchored breakpoint callout popover.
 * @param currentCondition Initial boolean predicate expression to populate in the condition box.
 * @param parent Optional parent widget.
 */
ConditionalBreakpointDialog::~ConditionalBreakpointDialog() {
    if (m_appFilterInstalled && qApp) {
        qApp->removeEventFilter(this);
        m_appFilterInstalled = false;
    }
    if (m_completionDebounceTimer) m_completionDebounceTimer->stop();
    if (m_activeCompletionSeq > 0) {
        core::ClangdLspClient::instance().cancelCompletionSeq(m_activeCompletionSeq);
        m_activeCompletionSeq = 0;
    }
}

ConditionalBreakpointDialog::ConditionalBreakpointDialog(const QString& currentCondition,
                                                         QWidget* parent)
    : QDialog(parent) {
    // Configure frameless Qt::Dialog flags (never Qt::Popup) so AT-SPI2 exposes child controls cleanly.
    setObjectName(QStringLiteral("ConditionalBreakpointDialog"));
    setWindowTitle(tr("Line Breakpoint"));
    setAccessibleName(tr("Line Breakpoint"));
    setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setMinimumWidth(kPopoverWidthPx);
    int minH = kPopoverMinHeightPx;
    if (const QScreen* scr = parent ? parent->screen() : QGuiApplication::primaryScreen()) {
        const QRect avail = scr->availableGeometry();
        if (avail.height() > 0) {
            const int maxH = (std::max)(260, avail.height() - 40);
            minH = (std::min)(minH, maxH);
            setMaximumHeight(maxH);
        }
    }
    setMinimumHeight(minH);

    // Reserve top 10px above the card interior for the upward-pointing callout caret.
    auto* outerLayout = new QVBoxLayout(this);
    outerLayout->setContentsMargins(14, kCalloutCaretHeightPx + 10, 14, 12);
    outerLayout->setSpacing(6);

    // Header Row: Bold "Line <N> breakpoint" banner with subtle horizontal divider.
    m_titleLabel = new QLabel(tr("Line breakpoint"), this);
    m_titleLabel->setObjectName(QStringLiteral("breakpointPopoverTitle"));
    m_titleLabel->setAccessibleName(tr("Breakpoint Target Line"));
    outerLayout->addWidget(m_titleLabel);

    m_divider = new QFrame(this);
    m_divider->setFrameShape(QFrame::HLine);
    m_divider->setFixedHeight(1);
    outerLayout->addWidget(m_divider);

    auto* bodyScroll = new QScrollArea(this);
    bodyScroll->setObjectName(QStringLiteral("breakpointBodyScrollArea"));
    bodyScroll->setWidgetResizable(true);
    bodyScroll->setFrameShape(QFrame::NoFrame);
    bodyScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    bodyScroll->viewport()->setAutoFillBackground(false);
    auto* bodyWidget = new QWidget(bodyScroll);
    bodyWidget->setAutoFillBackground(false);
    auto* rootLayout = new QVBoxLayout(bodyWidget);
    rootLayout->setContentsMargins(0, 0, 2, 0);
    rootLayout->setSpacing(6);
    bodyScroll->setWidget(bodyWidget);
    outerLayout->addWidget(bodyScroll, 1);

    // Row 1: Non-destructive Enabled toggle + Temporary (one-shot tbreak) checkbox.
    auto* stateRow = new QHBoxLayout();
    stateRow->setContentsMargins(0, 0, 0, 0);
    stateRow->setSpacing(14);
    m_enabledCheck = new QCheckBox(tr("Enabled"), this);
    m_enabledCheck->setObjectName(QStringLiteral("bpEnabledCheck"));
    m_enabledCheck->setAccessibleName(tr("Enabled"));
    m_enabledCheck->setChecked(true);
    m_temporaryCheck = new QCheckBox(tr("Temporary (one-shot tbreak)"), this);
    m_temporaryCheck->setObjectName(QStringLiteral("bpTemporaryCheck"));
    m_temporaryCheck->setAccessibleName(tr("Temporary (one-shot tbreak)"));
    m_temporaryCheck->setChecked(false);
    stateRow->addWidget(m_enabledCheck);
    stateRow->addWidget(m_temporaryCheck);
    stateRow->addStretch(1);
    rootLayout->addLayout(stateRow);

    // Row 2: Suspend scope row ("Suspend:" checkbox + "All" / "Rank / Thread" radios + "Make Default").
    auto* suspendRow = new QHBoxLayout();
    suspendRow->setContentsMargins(0, 0, 0, 0);
    suspendRow->setSpacing(8);

    m_suspendCheck = new QCheckBox(tr("Suspend:"), this);
    m_suspendCheck->setObjectName(QStringLiteral("bpSuspendCheck"));
    m_suspendCheck->setAccessibleName(tr("Suspend"));
    m_suspendCheck->setChecked(true);
    m_suspendAllRadio = new QRadioButton(tr("All"), this);
    m_suspendAllRadio->setObjectName(QStringLiteral("bpSuspendAllRadio"));
    m_suspendAllRadio->setAccessibleName(tr("Suspend All"));
    m_suspendAllRadio->setChecked(true);
    m_suspendRankRadio = new QRadioButton(tr("Rank / Thread"), this);
    m_suspendRankRadio->setObjectName(QStringLiteral("bpSuspendRankRadio"));
    m_suspendRankRadio->setAccessibleName(tr("Suspend Rank / Thread"));

    const int ctrlMinH = (std::max)(24, fontMetrics().height() + 8);
    m_makeDefaultBtn = new QPushButton(tr("Make Default"), this);
    m_makeDefaultBtn->setObjectName(QStringLiteral("makeDefaultScopeBtn"));
    m_makeDefaultBtn->setAccessibleName(tr("Make Default"));
    m_makeDefaultBtn->setMinimumHeight(ctrlMinH);

    suspendRow->addWidget(m_suspendCheck);
    suspendRow->addWidget(m_suspendAllRadio);
    suspendRow->addWidget(m_suspendRankRadio);
    suspendRow->addStretch(1);
    suspendRow->addWidget(m_makeDefaultBtn);
    rootLayout->addLayout(suspendRow);

    // Enable or disable radio buttons dynamically when the Suspend checkbox is toggled.
    connect(m_suspendCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (m_suspendAllRadio) m_suspendAllRadio->setEnabled(checked);
        if (m_suspendRankRadio) m_suspendRankRadio->setEnabled(checked);
    });
    // Stage user's preferred suspend scope when "Make Default" is clicked; persist on accept().
    {
        QSettings settings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
        setSuspendScope(settings.value(QStringLiteral("debugger/default_bp_suspend_scope"), QStringLiteral("All")).toString());
    }
    connect(m_makeDefaultBtn, &QPushButton::clicked, this, [this]() {
        m_pendingDefaultSuspendScope = suspendScope();
        m_saveDefaultScopeOnAccept = true;
        if (m_makeDefaultBtn) {
            m_makeDefaultBtn->setText(tr("Default Staged"));
            QPointer<QPushButton> btnPtr(m_makeDefaultBtn);
            QTimer::singleShot(1500, this, [btnPtr]() {
                if (btnPtr) btnPtr->setText(tr("Make Default"));
            });
        }
    });

    // Row 3: Condition caption + monospace predicate input + MPI preset dropdown.
    auto* condLabel = new QLabel(tr("Condition:"), this);
    rootLayout->addWidget(condLabel);

    auto* condRow = new QHBoxLayout();
    condRow->setContentsMargins(0, 0, 0, 0);
    condRow->setSpacing(6);

    m_conditionEdit = new QLineEdit(this);
    m_conditionEdit->setObjectName(QStringLiteral("breakpointConditionEdit"));
    m_conditionEdit->setAccessibleName(tr("Breakpoint Condition"));
    m_conditionEdit->setMinimumHeight(ctrlMinH);
    m_conditionEdit->setPlaceholderText(tr("e.g. rank == 0 && data[i].coords.x > 1.0"));
    m_conditionEdit->setText(currentCondition);
    m_conditionEdit->installEventFilter(this);

    // Attach sleek floating LSP IntelliSense popup card with 100 ms debounce and async cancellation.
    m_completionPopup = new LspCompletionPopup(this);
    m_completionDebounceTimer = new QTimer(this);
    m_completionDebounceTimer->setSingleShot(true);
    m_completionDebounceTimer->setInterval(100);

    auto showPopupItems = [this](const QVector<core::ClangdLspClient::LspCompletionItem>& items) {
        if (!m_completionPopup || !m_conditionEdit) return;
        if (!items.isEmpty()) {
            m_completionPopup->setItems(items);
            const QPoint belowPos = m_conditionEdit->mapToGlobal(QPoint(0, m_conditionEdit->height() + 2));
            m_completionPopup->positionBelow(belowPos, (std::max)(320, m_conditionEdit->width()), m_conditionEdit->height() + 2);
            m_completionPopup->show();
        } else {
            m_completionPopup->hide();
        }
    };

    connect(m_completionPopup, &LspCompletionPopup::itemChosen,
            this, &ConditionalBreakpointDialog::applyCompletionItem);
    connect(m_conditionEdit, &QLineEdit::textEdited, this, [this](const QString& text) {
        if (!m_completionPopup || m_fullSourceText.isEmpty()) return;
        if (m_activeCompletionSeq > 0) {
            core::ClangdLspClient::instance().cancelCompletionSeq(m_activeCompletionSeq);
            m_activeCompletionSeq = 0;
        }
        m_pendingCompletionExpr = text;
        if (text.trimmed().isEmpty()) {
            m_completionDebounceTimer->stop();
            m_completionPopup->hide();
            return;
        }
        m_completionDebounceTimer->start();
    });
    connect(m_completionDebounceTimer, &QTimer::timeout, this, [this, showPopupItems]() {
        if (!m_completionPopup || m_fullSourceText.isEmpty() || m_pendingCompletionExpr.trimmed().isEmpty()) return;
        const int line = (std::max)(1, m_targetLine);
        m_localCompletionItems = core::ClangdLspClient::completeDetailedAtLine(
            m_sourceFilePath, m_fullSourceText, line, m_pendingCompletionExpr, std::chrono::milliseconds::zero());
        showPopupItems(m_localCompletionItems);
        m_activeCompletionSeq = core::ClangdLspClient::instance().requestVirtualCompletionAsync(
            m_sourceFilePath, m_fullSourceText, line, m_pendingCompletionExpr);
    });
    const QPointer<ConditionalBreakpointDialog> selfGuard(this);
    connect(&core::ClangdLspClient::instance(), &core::ClangdLspClient::completionReady, this,
            [selfGuard, showPopupItems](quint64 reqSeq, const QString&,
                                        const QVector<core::ClangdLspClient::LspCompletionItem>& lspItems) {
                if (!selfGuard || reqSeq == 0 || reqSeq != selfGuard->m_activeCompletionSeq || !selfGuard->isVisible()) return;
                QVector<core::ClangdLspClient::LspCompletionItem> merged = selfGuard->m_localCompletionItems;
                for (const auto& item : lspItems) {
                    const bool dup = std::any_of(merged.cbegin(), merged.cend(), [&](const auto& ex) {
                        return ex.label == item.label;
                    });
                    if (!dup) merged.append(item);
                }
                showPopupItems(merged);
            });
    connect(this, &QDialog::finished, this, [this](int) {
        if (m_completionDebounceTimer) m_completionDebounceTimer->stop();
        if (m_activeCompletionSeq > 0) {
            core::ClangdLspClient::instance().cancelCompletionSeq(m_activeCompletionSeq);
            m_activeCompletionSeq = 0;
        }
    });

    m_presetCombo = new QComboBox(this);
    m_presetCombo->setObjectName(QStringLiteral("breakpointPresetCombo"));
    m_presetCombo->setAccessibleName(tr("Condition Presets"));
    m_presetCombo->setMinimumHeight(ctrlMinH);
    m_presetCombo->setMinimumWidth((std::max)(122, m_presetCombo->sizeHint().width() + 16));
    m_presetCombo->addItems({
        QStringLiteral("Presets ▾"),
        QStringLiteral("rank == 0"),
        QStringLiteral("rank > 0"),
        QStringLiteral("rank == size - 1"),
        QStringLiteral("omp_get_thread_num() == 0"),
        QStringLiteral("omp_get_thread_num() > 0"),
        QStringLiteral("i == 0"),
        QStringLiteral("i == 2")
    });

    condRow->addWidget(m_conditionEdit, 1);
    condRow->addWidget(m_presetCombo);
    rootLayout->addLayout(condRow);

    // OpenMP Thread Predicate row (`tid == K`).
    auto* ompRow = new QHBoxLayout();
    ompRow->setContentsMargins(0, 0, 0, 0);
    ompRow->setSpacing(6);
    m_ompTidCheck = new QCheckBox(tr("OpenMP Thread (tid ==):"), this);
    m_ompTidCheck->setObjectName(QStringLiteral("bpOmpTidCheck"));
    m_ompTidCheck->setAccessibleName(tr("OpenMP Thread Filter"));
    m_ompTidSpin = new QSpinBox(this);
    m_ompTidSpin->setObjectName(QStringLiteral("bpOmpTidSpin"));
    m_ompTidSpin->setAccessibleName(tr("OpenMP Thread ID"));
    m_ompTidSpin->setRange(0, 255);
    m_ompTidSpin->setValue(0);
    m_ompTidSpin->setMinimumHeight(ctrlMinH);
    m_ompTidSpin->setEnabled(false);
    connect(m_ompTidCheck, &QCheckBox::toggled, m_ompTidSpin, &QSpinBox::setEnabled);
    ompRow->addWidget(m_ompTidCheck);
    ompRow->addWidget(m_ompTidSpin);
    ompRow->addStretch(1);
    rootLayout->addLayout(ompRow);

    // Ignore Count (Pass Count) row: skip first N hits before breaking.
    auto* ignoreRow = new QHBoxLayout();
    ignoreRow->setContentsMargins(0, 0, 0, 0);
    ignoreRow->setSpacing(6);
    ignoreRow->addWidget(new QLabel(tr("Ignore:"), this));
    m_ignoreCountSpin = new QSpinBox(this);
    m_ignoreCountSpin->setObjectName(QStringLiteral("bpIgnoreCountSpin"));
    m_ignoreCountSpin->setAccessibleName(tr("Ignore Hit Count"));
    m_ignoreCountSpin->setRange(0, 10000000);
    m_ignoreCountSpin->setSuffix(QStringLiteral(" hits (0 = stop immediately)"));
    m_ignoreCountSpin->setMinimumHeight(ctrlMinH);
    ignoreRow->addWidget(m_ignoreCountSpin, 1);
    rootLayout->addLayout(ignoreRow);

    // Non-Suspending Logpoint row: stream formatted {expr} message without pausing rank.
    auto* logRow = new QHBoxLayout();
    logRow->setContentsMargins(0, 0, 0, 0);
    logRow->setSpacing(6);
    m_logpointCheck = new QCheckBox(tr("Logpoint:"), this);
    m_logpointCheck->setObjectName(QStringLiteral("bpLogpointCheck"));
    m_logpointCheck->setAccessibleName(tr("Logpoint"));
    m_logMessageEdit = new QLineEdit(this);
    m_logMessageEdit->setObjectName(QStringLiteral("bpLogMessageEdit"));
    m_logMessageEdit->setAccessibleName(tr("Logpoint Message"));
    m_logMessageEdit->setMinimumHeight(ctrlMinH);
    m_logMessageEdit->setPlaceholderText(tr("e.g., solver iter={iter}, norm={x_norm} (prints without pausing rank)"));
    m_logMessageEdit->setEnabled(false);
    m_logMessageEdit->installEventFilter(this);
    connect(m_logpointCheck, &QCheckBox::toggled, this, [this](bool on) {
        if (m_logMessageEdit) m_logMessageEdit->setEnabled(on);
        if (m_suspendCheck) m_suspendCheck->setChecked(!on);
    });
    logRow->addWidget(m_logpointCheck);
    logRow->addWidget(m_logMessageEdit, 1);
    rootLayout->addLayout(logRow);

    // Multi-line GDB Commands on Hit (commands ... end) editor.
    rootLayout->addWidget(new QLabel(tr("GDB Commands on Hit (commands ... end):"), this));
    m_commandsEdit = new QPlainTextEdit(this);
    m_commandsEdit->setObjectName(QStringLiteral("bpCommandsEdit"));
    m_commandsEdit->setAccessibleName(tr("GDB Commands on Hit"));
    m_commandsEdit->setMinimumHeight((std::max)(58, fontMetrics().height() * 3 + 12));
    m_commandsEdit->setMaximumHeight((std::max)(76, fontMetrics().height() * 4 + 14));
    m_commandsEdit->setPlaceholderText(QStringLiteral("silent\nprintf \"rank=%d iter=%d\\n\", rank, i\nbt 3\ncontinue"));
    m_commandsEdit->installEventFilter(this);
    rootLayout->addWidget(m_commandsEdit);

    // Populate condition field immediately when an MPI preset item is selected.
    connect(m_presetCombo, &QComboBox::activated, this, [this](int index) {
        if (index > 0 && m_presetCombo) {
            applyQuickPreset(m_presetCombo->itemText(index));
            m_presetCombo->setCurrentIndex(0);
        }
    });
    // Pressing Enter inside the condition text box accepts and closes the popover.
    connect(m_conditionEdit, &QLineEdit::returnPressed, this, &QDialog::accept);

    rootLayout->addStretch(1);

    // Bottom Row: Left "Remove Breakpoint (F9)" link action + Right QDialogButtonBox (Cancel / Done).
    auto* bottomRow = new QHBoxLayout();
    bottomRow->setContentsMargins(0, 2, 0, 0);
    bottomRow->setSpacing(8);

    m_removeBtn = new QPushButton(tr("Remove Breakpoint (F9)"), this);
    m_removeBtn->setObjectName(QStringLiteral("removeBreakpointBtn"));
    m_removeBtn->setAccessibleName(tr("Remove Breakpoint (F9)"));
    m_removeBtn->setMinimumHeight(ctrlMinH);

    auto* buttonBox = new QDialogButtonBox(QDialogButtonBox::Cancel | QDialogButtonBox::Ok, this);
    buttonBox->setObjectName(QStringLiteral("breakpointDialogButtonBox"));
    m_cancelBtn = buttonBox->button(QDialogButtonBox::Cancel);
    if (m_cancelBtn) {
        m_cancelBtn->setObjectName(QStringLiteral("cancelBreakpointBtn"));
        m_cancelBtn->setAccessibleName(tr("Cancel"));
        m_cancelBtn->setMinimumHeight(ctrlMinH);
    }
    m_doneBtn = buttonBox->button(QDialogButtonBox::Ok);
    if (m_doneBtn) {
        m_doneBtn->setText(tr("Done"));
        m_doneBtn->setObjectName(QStringLiteral("doneBreakpointBtn"));
        m_doneBtn->setAccessibleName(tr("Done"));
        m_doneBtn->setMinimumHeight(ctrlMinH);
        m_doneBtn->setDefault(true);
    }

    bottomRow->addWidget(m_removeBtn);
    bottomRow->addStretch(1);
    bottomRow->addWidget(buttonBox);
    outerLayout->addLayout(bottomRow);

    m_openExecCenterBtn = new QPushButton(tr("Execution Control Center..."), this);
    m_openExecCenterBtn->setObjectName(QStringLiteral("openExecutionControlCenterBtn"));
    m_openExecCenterBtn->setAccessibleName(tr("Execution Control Center"));
    m_openExecCenterBtn->setMinimumHeight(ctrlMinH);
    m_openExecCenterBtn->setCursor(Qt::PointingHandCursor);
    outerLayout->addWidget(m_openExecCenterBtn);
    connect(m_openExecCenterBtn, &QPushButton::clicked, this, [this]() {
        m_openExecutionControlRequested = true;
        emit openExecutionControlRequested();
        accept();
    });

    reloadStyle();
    connect(&core::managers::ThemeManager::instance(), &core::managers::ThemeManager::themeModeChanged,
            this, [this](bool) { reloadStyle(); });
    adjustSize();

    // Wire Remove Breakpoint button; F9 is handled unambiguously via ShortcutOverride + KeyPress.
    connect(m_removeBtn, &QPushButton::clicked, this, &ConditionalBreakpointDialog::triggerRemoveBreakpoint);

    // Wire Cancel to reject cleanly and primary Done button to accept changes and close popover.
    connect(m_cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_doneBtn, &QPushButton::clicked, this, &QDialog::accept);
}

/**
 * @brief Updates the header title with the 1-based line number and an elided source preview.
 * @param lineOneBased 1-based source line number.
 * @param sourceSnippet Optional code statement on that line.
 */
void ConditionalBreakpointDialog::setTargetLineContext(int lineOneBased, const QString& sourceSnippet) {
    m_targetLine = lineOneBased;
    if (!m_titleLabel) return;

    QString snippet = sourceSnippet.trimmed();
    if (snippet.size() > 30) {
        snippet = snippet.left(29).trimmed() + QStringLiteral("…");
    }
    const QString summary = snippet.isEmpty()
                                ? QStringLiteral("Line %1 breakpoint").arg(lineOneBased)
                                : QStringLiteral("Line %1 breakpoint — %2").arg(lineOneBased).arg(snippet);
    m_titleLabel->setText(summary);
}

}  // namespace gridlock::ui
