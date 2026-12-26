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

/// @brief Stores full source document context for virtual-buffer `clangd` LSP expression completion.
void ConditionalBreakpointDialog::setSourceDocumentContext(const QString& filePath,
                                                           const QString& fullSourceText,
                                                           int lineOneBased) {
    m_sourceFilePath = filePath;
    m_fullSourceText = fullSourceText;
    if (lineOneBased > 0) m_targetLine = lineOneBased;
}

/// @brief Queries ClangdLspClient for member/symbol completions matching expr at m_targetLine.
QStringList ConditionalBreakpointDialog::completionsForExpression(const QString& expr) const {
    if (m_fullSourceText.isEmpty()) return {};
    return core::ClangdLspClient::instance().completeExpressionAtLine(
        m_sourceFilePath, m_fullSourceText, (std::max)(1, m_targetLine), expr);
}

/// @brief Appends or replaces the trailing member/identifier token in m_conditionEdit with completionLabel.
void ConditionalBreakpointDialog::applyCompletionItem(const QString& completionLabel) {
    if (!m_conditionEdit || completionLabel.trimmed().isEmpty()) return;
    const QString current = m_conditionEdit->text();
    int replaceStart = current.size();
    while (replaceStart > 0 && (current.at(replaceStart - 1).isLetterOrNumber() ||
                                current.at(replaceStart - 1) == QLatin1Char('_'))) {
        --replaceStart;
    }
    const QString updated = current.left(replaceStart) + completionLabel.trimmed();
    m_conditionEdit->setText(updated);
    m_conditionEdit->setCursorPosition(updated.size());
    m_conditionEdit->setFocus();
    if (m_completionPopup) m_completionPopup->hide();
}

/// @brief Returns the active title banner text displayed at the top of the popover.
QString ConditionalBreakpointDialog::targetLineSummaryText() const {
    return m_titleLabel ? m_titleLabel->text() : QString();
}

/// @brief Checks whether the breakpoint remains enabled (not unchecked and not removed).
bool ConditionalBreakpointDialog::isBreakpointEnabled() const {
    return !m_removeRequested && m_enabledCheck && m_enabledCheck->isChecked();
}

/// @brief Updates the Enabled checkbox state.
void ConditionalBreakpointDialog::setBreakpointEnabled(bool enabled) {
    m_initialEnabled = enabled;
    if (m_enabledCheck) m_enabledCheck->setChecked(enabled);
    if (enabled) m_removeRequested = false;
}

void ConditionalBreakpointDialog::accept() {
    if (m_saveDefaultScopeOnAccept) {
        QSettings settings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
        settings.setValue(QStringLiteral("debugger/default_bp_suspend_scope"), m_pendingDefaultSuspendScope);
        m_saveDefaultScopeOnAccept = false;
    }
    const bool currentEnabled = isBreakpointEnabled();
    if (!m_removeRequested && m_targetLine > 0 && currentEnabled != m_initialEnabled) {
        m_initialEnabled = currentEnabled;
        emit breakpointEnabledToggled(m_sourceFilePath, m_targetLine, currentEnabled);
    }
    QDialog::accept();
}

/// @brief Resolves the selected execution suspension scope ("All", "Rank", or "None").
QString ConditionalBreakpointDialog::suspendScope() const {
    if (m_suspendCheck && !m_suspendCheck->isChecked()) return QStringLiteral("None");
    if (m_suspendRankRadio && m_suspendRankRadio->isChecked()) return QStringLiteral("Rank");
    return QStringLiteral("All");
}

/// @brief Applies a previously stored suspension scope ("All", "Rank", or "None") to the controls.
void ConditionalBreakpointDialog::setSuspendScope(const QString& scope) {
    if (scope.compare(QStringLiteral("None"), Qt::CaseInsensitive) == 0) {
        if (m_suspendCheck) m_suspendCheck->setChecked(false);
        return;
    }
    if (m_suspendCheck) m_suspendCheck->setChecked(true);
    if (scope.compare(QStringLiteral("Rank"), Qt::CaseInsensitive) == 0) {
        if (m_suspendRankRadio) m_suspendRankRadio->setChecked(true);
    } else if (m_suspendAllRadio) {
        m_suspendAllRadio->setChecked(true);
    }
}

/// @brief Inserts a preset expression into the condition input field and focuses it for editing.
void ConditionalBreakpointDialog::applyQuickPreset(const QString& expr) {
    if (!m_conditionEdit) return;
    m_conditionEdit->setText(expr.trimmed());
    m_conditionEdit->setFocus();
}

/**
 * @brief Extracts the entered condition with leading/trailing whitespace removed.
 * @return Cleaned predicate expression string.
 */
QString ConditionalBreakpointDialog::condition() const {
    return m_conditionEdit ? m_conditionEdit->text().trimmed() : QString();
}

/** @brief Returns configured pass/ignore hit count (`0` = stop immediately). */
int ConditionalBreakpointDialog::ignoreCount() const { return m_ignoreCountSpin ? m_ignoreCountSpin->value() : 0; }
/** @brief Sets the pass/ignore hit count spinbox value. */
void ConditionalBreakpointDialog::setIgnoreCount(int count) { if (m_ignoreCountSpin) m_ignoreCountSpin->setValue((std::max)(0, count)); }
/** @brief Returns true when Non-Suspending Logpoint mode is active with a non-empty message. */
bool ConditionalBreakpointDialog::isLogpoint() const { return m_logpointCheck && m_logpointCheck->isChecked() && !logMessage().isEmpty(); }
/** @brief Returns the trimmed Logpoint trace message (empty when disabled). */
QString ConditionalBreakpointDialog::logMessage() const {
    return (m_logpointCheck && m_logpointCheck->isChecked() && m_logMessageEdit) ? m_logMessageEdit->text().trimmed() : QString();
}
/** @brief Populates the Logpoint checkbox and trace message field. */
void ConditionalBreakpointDialog::setLogMessage(const QString& message) {
    const QString clean = message.trimmed();
    if (m_logpointCheck) m_logpointCheck->setChecked(!clean.isEmpty());
    if (m_logMessageEdit) { m_logMessageEdit->setText(clean); m_logMessageEdit->setEnabled(!clean.isEmpty()); }
}
/** @brief Returns true when Temporary (one-shot tbreak) mode is checked. */
bool ConditionalBreakpointDialog::isTemporary() const { return m_temporaryCheck && m_temporaryCheck->isChecked(); }
/** @brief Updates the Temporary (one-shot tbreak) checkbox state. */
void ConditionalBreakpointDialog::setTemporary(bool temporary) { if (m_temporaryCheck) m_temporaryCheck->setChecked(temporary); }
/** @brief Returns non-empty trimmed GDB hit command lines (`commands ... end`). */
QStringList ConditionalBreakpointDialog::commands() const {
    if (!m_commandsEdit) return {};
    QStringList out;
    for (const QString& line : m_commandsEdit->toPlainText().split(QLatin1Char('\n')))
        if (const QString t = line.trimmed(); !t.isEmpty()) out.append(t);
    return out;
}
/** @brief Populates the multi-line GDB hit commands editor. */
void ConditionalBreakpointDialog::setCommands(const QStringList& commands) {
    if (m_commandsEdit) m_commandsEdit->setPlainText(commands.join(QLatin1Char('\n')));
}

/**
 * @brief Positions the popover directly beneath globalAnchorPos and aligns the top callout caret.
 * @param globalAnchorPos Global coordinate at the bottom-center of the clicked gutter icon.
 */
void ConditionalBreakpointDialog::reloadStyle() {
    const auto pal = core::managers::ThemeManager::paletteForTheme(
        core::managers::ThemeManager::instance().activeThemeId());
    const QFont uiF = core::managers::ThemeManager::uiFont();
    const QFont codeF = core::managers::ThemeManager::codeFont();
    const double uiPt = uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0;
    const double codePt = codeF.pointSizeF() > 0.0 ? codeF.pointSizeF() : 9.0;
    const QString codeCss = core::managers::ThemeManager::codeFontCssStack();
    const int ctrlMinH = (std::max)(24, QFontMetrics(uiF).height() + 8);
    const QColor accent(pal.accentHex);
    const QColor header(pal.headerHex);
    const QString titleHex = pal.isDark ? QColor(pal.textHex).lighter(110).name() : pal.textHex;
    const QString inputBg = pal.isDark ? pal.canvasHex : pal.inputHex;
    const QString selBg = pal.isDark ? accent.darker(170).name() : accent.lighter(175).name();
    const QString btnHover = pal.isDark ? header.lighter(125).name() : header.darker(106).name();
    const QString dangerHex = pal.errorHex;
    const QString dangerHover = pal.errorBgHex;
    const QString doneFg = pal.accentTextHex;
    const QString doneHover = pal.isDark ? accent.lighter(112).name() : accent.darker(110).name();

    setStyleSheet(QStringLiteral(
        "QDialog#ConditionalBreakpointDialog QLabel { color: %1; background: transparent; font-size: %13pt; }\n"
        "QLabel#breakpointPopoverTitle { color: %2; font-size: %14pt; font-weight: 700; }\n"
        "QDialog#ConditionalBreakpointDialog QCheckBox, QDialog#ConditionalBreakpointDialog QRadioButton { color: %1; background: transparent; font-size: %13pt; spacing: 8px; padding: 2px 0px; }\n"
        "QDialog#ConditionalBreakpointDialog QLineEdit, QDialog#ConditionalBreakpointDialog QSpinBox { background: %3; color: %1; border: 1px solid %4; "
        "border-radius: 4px; padding: 1px 6px; min-height: %17px; "
        "font-family: %16; font-size: %15pt; }\n"
        "QDialog#ConditionalBreakpointDialog QLineEdit:focus, QDialog#ConditionalBreakpointDialog QPlainTextEdit:focus, QDialog#ConditionalBreakpointDialog QSpinBox:focus { border: 1px solid %5; }\n"
        "QDialog#ConditionalBreakpointDialog QPlainTextEdit { background: %3; color: %1; border: 1px solid %4; "
        "border-radius: 4px; padding: 3px 6px; font-family: %16; font-size: %15pt; }\n"
        "QDialog#ConditionalBreakpointDialog QComboBox { background: %3; color: %1; border: 1px solid %4; "
        "border-radius: 4px; padding: 1px 22px 1px 8px; text-align: left; min-height: %17px; font-size: %13pt; }\n"
        "QDialog#ConditionalBreakpointDialog QComboBox:hover { border-color: %5; }\n"
        "QDialog#ConditionalBreakpointDialog QComboBox QAbstractItemView { background: %3; color: %1; border: 1px solid %4; border-radius: 6px; padding: 4px; padding-left: 4px; outline: none; "
        "selection-background-color: %6; selection-color: %1; }\n"
        "QDialog#ConditionalBreakpointDialog QComboBox QAbstractItemView::item { text-align: left; min-height: %17px; padding: 5px 12px; margin: 1px 2px; border: none; border-left: 2px solid transparent; border-radius: 4px; color: %1; }\n"
        "QDialog#ConditionalBreakpointDialog QComboBox QAbstractItemView::item:hover { background: %8; color: %1; }\n"
        "QDialog#ConditionalBreakpointDialog QComboBox QAbstractItemView::item:selected { background: %6; color: %1; border: none; border-left: 2px solid %5; border-radius: 4px; font-weight: 600; }\n"
        "QDialog#ConditionalBreakpointDialog QPushButton { background: %7; color: %1; border: 1px solid %4; "
        "border-radius: 4px; padding: 2px 10px; min-height: %17px; font-size: %13pt; }\n"
        "QDialog#ConditionalBreakpointDialog QPushButton:hover, QDialog#ConditionalBreakpointDialog QPushButton:focus { background: %8; border-color: %5; }\n"
        "QDialog#ConditionalBreakpointDialog QPushButton:disabled { background: %18; color: %19; border-color: %4; }\n"
        "QPushButton#removeBreakpointBtn { background: transparent; color: %9; border: 1px solid transparent; "
        "padding: 2px 6px; font-weight: 600; }\n"
        "QPushButton#removeBreakpointBtn:hover { background: %10; border-color: %9; }\n"
        "QPushButton#doneBreakpointBtn { background: %5; color: %11; border: 1px solid %5; "
        "font-weight: 600; padding: 2px 14px; }\n"
        "QPushButton#doneBreakpointBtn:hover { background: %12; }\n"
        "QPushButton#openExecutionControlCenterBtn { background: %3; color: %5; border: 1px solid %4; "
        "font-weight: 600; padding: 2px 10px; }\n"
        "QPushButton#openExecutionControlCenterBtn:hover { background: %8; border-color: %5; }\n")
        .arg(pal.textHex, titleHex, inputBg, pal.borderHex, pal.accentHex,
             selBg, pal.headerHex, btnHover, dangerHex, dangerHover, doneFg, doneHover,
             QString::number(uiPt, 'f', 1),
             QString::number(uiPt + 0.5, 'f', 1),
             QString::number(codePt, 'f', 1),
             codeCss,
             QString::number(ctrlMinH),
             pal.disabledBgHex,
             pal.disabledTextHex));

    if (m_makeDefaultBtn) m_makeDefaultBtn->setMinimumHeight(ctrlMinH);
    if (m_conditionEdit) m_conditionEdit->setMinimumHeight(ctrlMinH);
    if (m_divider) m_divider->setStyleSheet(QStringLiteral("background: %1; border: none;").arg(pal.borderHex));
    if (m_completionPopup) m_completionPopup->reloadStyle();
    update();
}

void ConditionalBreakpointDialog::positionNearAnchor(const QPoint& globalAnchorPos) {
    adjustSize();
    const int dlgW = (std::max)({width(), sizeHint().width(), kPopoverWidthPx});
    const int dlgH = (std::max)({height(), sizeHint().height(), kPopoverMinHeightPx});

    // Offset left by 18px so the top callout caret (x ≈ 18..24) sits directly beneath globalAnchorPos.
    int targetX = (std::max)(kScreenEdgeMarginPx, globalAnchorPos.x() - kDefaultAnchorCaretOffsetPx);
    int targetY = globalAnchorPos.y() + kAnchorVerticalGapPx;

    // Unconditionally clamp popover coordinates against available screen geometry,
    // even on short viewports where avail.height() < dlgH + 2 * kScreenEdgeMarginPx.
    QScreen* screen = QGuiApplication::screenAt(globalAnchorPos);
    if (!screen) {
        screen = QGuiApplication::primaryScreen();
    }
    if (screen) {
        const QRect avail = screen->availableGeometry();
        if (avail.isValid()) {
            const int minX = avail.left() + kScreenEdgeMarginPx;
            const int maxX = (std::max)(minX, avail.right() - dlgW - kScreenEdgeMarginPx);
            const int minY = avail.top() + kScreenEdgeMarginPx;
            const int maxY = (std::max)(minY, avail.bottom() - dlgH - kScreenEdgeMarginPx);
            targetX = std::clamp(targetX, minX, maxX);
            targetY = std::clamp(targetY, minY, maxY);
        }
    }

    // Track horizontal caret center relative to clamped card X so ▲ always points at globalAnchorPos.x().
    m_caretCenterX = std::clamp(globalAnchorPos.x() - targetX, 18, dlgW - 18);
    m_anchoredGlobalPos = QPoint(targetX, targetY);
    m_hasExplicitAnchor = true;
    setAttribute(Qt::WA_Moved, true);
    move(m_anchoredGlobalPos);
    update();
}

/**
 * @brief Anchors the popover beneath globalAnchorPos, shows it, and focuses the condition input.
 * @param globalAnchorPos Global coordinate of the gutter breakpoint marker.
 */
void ConditionalBreakpointDialog::showAtGlobalPos(const QPoint& globalAnchorPos) {
    positionNearAnchor(globalAnchorPos);
    show();
    raise();
    activateWindow();
    if (m_conditionEdit) {
        m_conditionEdit->setFocus();
    }
}

/**
 * @brief Re-enforces cursor-anchored global position on showEvent so parent-centering never overrides it.
 * @param event Qt show event.
 */
void ConditionalBreakpointDialog::triggerRemoveBreakpoint() {
    if (m_removeRequested) return;
    m_removeRequested = true;
    if (m_enabledCheck) m_enabledCheck->setChecked(false);
    emit removeBreakpointRequested();
    accept();
}

bool ConditionalBreakpointDialog::hasFocusInsideDialogOrOwnedPopup() const {
    if (m_completionPopup && m_completionPopup->isVisible()) return true;
    if (QWidget* popup = QApplication::activePopupWidget(); popup && (popup == this || isAncestorOf(popup))) return true;
    if (QWidget* activeWin = QApplication::activeWindow(); activeWin && (activeWin == this || isAncestorOf(activeWin))) return true;
    if (QWidget* focusW = QApplication::focusWidget(); focusW && (focusW == this || isAncestorOf(focusW))) return true;
    return false;
}

void ConditionalBreakpointDialog::keyPressEvent(QKeyEvent* event) {
    if (!event) { QDialog::keyPressEvent(event); return; }
    if (isRemoveShortcutKeyEvent(event)) {
        event->accept();
        triggerRemoveBreakpoint();
        return;
    }
    if (event->key() == Qt::Key_Escape) {
        if (m_completionPopup && m_completionPopup->isVisible()) { m_completionPopup->hide(); event->accept(); return; }
        event->accept();
        reject();
        return;
    }
    QDialog::keyPressEvent(event);
}

bool ConditionalBreakpointDialog::event(QEvent* event) {
    if (event && event->type() == QEvent::ShortcutOverride) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        if (isRemoveShortcutKeyEvent(keyEvent)) { keyEvent->accept(); return true; }
    }
    if (event && event->type() == QEvent::WindowDeactivate && !isModal() && isVisible()) {
        const QPointer<ConditionalBreakpointDialog> selfGuard(this);
        QTimer::singleShot(0, this, [selfGuard]() {
            if (selfGuard && selfGuard->isVisible() && !selfGuard->isModal() && !selfGuard->hasFocusInsideDialogOrOwnedPopup()) {
                selfGuard->reject();
            }
        });
    }
    return QDialog::event(event);
}

void ConditionalBreakpointDialog::showEvent(QShowEvent* event) {
    QDialog::showEvent(event);
    if (qApp && !m_appFilterInstalled) {
        qApp->installEventFilter(this);
        m_appFilterInstalled = true;
    }
    if (event && !event->spontaneous()) {
        m_removeRequested = false;
        if (QGuiApplication::platformName() != QLatin1String("offscreen")) raise();
        activateWindow();
        if (m_conditionEdit) m_conditionEdit->setFocus();
    }
    if (m_hasExplicitAnchor) move(m_anchoredGlobalPos);
}

void ConditionalBreakpointDialog::hideEvent(QHideEvent* event) {
    if (qApp && m_appFilterInstalled) {
        qApp->removeEventFilter(this);
        m_appFilterInstalled = false;
    }
    QDialog::hideEvent(event);
}

/**
 * @brief Consumes context menu events inside the popup so right-clicks never bubble to parent views.
 * @param event Context menu event descriptor.
 */
void ConditionalBreakpointDialog::contextMenuEvent(QContextMenuEvent* event) {
    if (event) {
        event->accept();
    }
}

/**
 * @brief Draws the unified 8px-rounded dark-slate card and top upward callout triangle with antialiasing.
 * @param event Paint event covering the popover geometry.
 */
void ConditionalBreakpointDialog::paintEvent(QPaintEvent* event) {
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    // Construct rounded card body starting below the 10px top callout pointer strip.
    const qreal topY = static_cast<qreal>(kCalloutCaretHeightPx);
    const QRectF cardRect(0.5, topY + 0.5, width() - 1.0, height() - topY - 1.0);
    QPainterPath cardPath;
    cardPath.addRoundedRect(cardRect, 8.0, 8.0);

    // Construct upward callout pointer triangle (▲) merging seamlessly into the top card edge.
    const qreal cx = static_cast<qreal>(std::clamp(m_caretCenterX, 18, width() - 18));
    QPainterPath caretPath;
    caretPath.moveTo(cx - 7.5, topY + 1.5);
    caretPath.lineTo(cx, 1.5);
    caretPath.lineTo(cx + 7.5, topY + 1.5);
    caretPath.closeSubpath();

    // Unite card and caret paths so border stroke wraps cleanly around the pointer without a seam.
    const auto pal = core::managers::ThemeManager::paletteForTheme(
        core::managers::ThemeManager::instance().activeThemeId());
    const QColor cardBg = pal.isDark ? QColor(pal.headerHex).lighter(115) : QColor(pal.canvasHex);
    const QPainterPath calloutShape = cardPath.united(caretPath);
    painter.setPen(QPen(QColor(pal.borderHex), 1.2));
    painter.setBrush(cardBg);
    painter.drawPath(calloutShape);
}

int ConditionalBreakpointDialog::ompThreadFilter() const noexcept {
    if (!m_ompTidCheck || !m_ompTidSpin || !m_ompTidCheck->isChecked()) return -1;
    return m_ompTidSpin->value();
}

void ConditionalBreakpointDialog::setOmpThreadFilter(int tid) {
    if (!m_ompTidCheck || !m_ompTidSpin) return;
    if (tid >= 0) {
        m_ompTidCheck->setChecked(true);
        m_ompTidSpin->setValue((std::clamp)(tid, 0, 255));
        m_ompTidSpin->setEnabled(true);
    } else {
        m_ompTidCheck->setChecked(false);
        m_ompTidSpin->setEnabled(false);
    }
}

QString ConditionalBreakpointDialog::effectiveCondition() const {
    const QString base = condition();
    const int tid = ompThreadFilter();
    if (tid < 0) return base;
    const QString ompPred = QStringLiteral("omp_get_thread_num() == %1").arg(tid);
    if (base.isEmpty()) return ompPred;
    if (base.contains(ompPred)) return base;
    return QStringLiteral("(%1) && (%2)").arg(base, ompPred);
}

}  // namespace gridlock::ui
