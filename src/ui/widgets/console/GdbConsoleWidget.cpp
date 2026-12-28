/**
 * @file GdbConsoleWidget.cpp
 * @brief Implementation of the interactive GDB MI console widget.
 *
 * Implements GDB MI protocol stream formatting, log retention, regular
 * expression / rank-based log filtering, and interactive command dispatch.
 */

#include "GdbConsoleWidget.hpp"
#include "GdbOutputColorizer.hpp"

#include <algorithm>
#include <QApplication>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QKeyEvent>
#include <QLabel>
#include <QMetaMethod>
#include <QSaveFile>
#include <QScrollBar>
#include <QTextCursor>
#include <QTimer>
#include <QWidget>

#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../../core/text/AnsiColorParser.hpp"
#include "../explorer/InlineFindBar.hpp"

namespace gridlock::ui {

namespace {
bool isThreadLifecycleSpam(const QString& text) {
    return text.startsWith(QLatin1String("=thread-created")) ||
           text.startsWith(QLatin1String("=thread-exited")) ||
           text.startsWith(QLatin1String("~\"[New Thread")) ||
           text.startsWith(QLatin1String("~\"[Thread "));
}
}  // namespace

/**
 * @brief Formats an MI protocol stream entry for terminal presentation.
 * @param rank Rank index associated with the stream.
 * @param text Raw stream text.
 * @param isInput True for stdin commands, false for stdout/stderr.
 * @param showRaw True if raw MI syntax should be preserved verbatim.
 * @return Formatted string for console display, or empty if suppressed.
 */
QString GdbConsoleWidget::formatLogEntry(int rank, const QString& text,
                                         bool isInput, bool showRaw) {
    if (showRaw) {
        const QString prefix =
            isInput ? "[GDB IN Rank %1]: %2" : "[GDB OUT Rank %1]: %2";
        return prefix.arg(rank).arg(text);
    }

    if (isInput || isThreadLifecycleSpam(text)) {
        return QString();
    }

    // Parse MI console stream (~), target stream (@), and log stream (&).
    if (text.startsWith("~") || text.startsWith("@") || text.startsWith("&")) {
        QString content = text.mid(1);
        if (content.startsWith("\"") && content.endsWith("\"")) {
            content = content.mid(1, content.size() - 2);
        }
        return content.replace(QStringLiteral("\\033"), QString(QChar(0x1Bu)))
            .replace(QStringLiteral("\\e"), QString(QChar(0x1Bu)))
            .replace(QStringLiteral("\\n"), QStringLiteral("\n"))
            .replace(QStringLiteral("\\t"), QStringLiteral("\t"))
            .replace(QStringLiteral("\\\""), QStringLiteral("\""))
            .trimmed();
    }

    return QString();
}

/**
 * @brief Constructs the console widget and assembles the 26px header bar, flush text view, and 26px gdb> prompt bar.
 * @param parent Optional parent widget context.
 */
GdbConsoleWidget::GdbConsoleWidget(QWidget* parent)
    : QWidget(parent) {
    setContentsMargins(0, 0, 0, 0);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_headerBar = new QWidget(this);
    m_headerBar->setObjectName(QStringLiteral("gdbConsoleHeaderBar"));

    auto* topLayout = new QHBoxLayout(m_headerBar);
    topLayout->setContentsMargins(6, 2, 6, 2);
    topLayout->setSpacing(6);

    auto* targetLabel = new QLabel(tr("TARGET:"), m_headerBar);
    targetLabel->setObjectName(QStringLiteral("gdbConsoleTargetLabel"));
    m_rankCombo = new QComboBox(m_headerBar);
    m_rankCombo->setObjectName(QStringLiteral("gdbConsoleRankCombo"));
    m_rankCombo->setToolTip(tr("Filter console output and route commands to a specific MPI rank"));
    m_rankCombo->addItem(QStringLiteral("All Ranks"), -1);

    m_filterEdit = new QLineEdit(m_headerBar);
    m_filterEdit->setObjectName(QStringLiteral("gdbConsoleFilterEdit"));
    m_filterEdit->setPlaceholderText(tr("Filter GDB/MI stream..."));
    m_filterEdit->setToolTip(tr("Filter GDB console output by substring"));
    m_filterEdit->setClearButtonEnabled(true);

    m_rawMiCheckbox = new QCheckBox(tr("Raw MI"), m_headerBar);
    m_rawMiCheckbox->setToolTip(tr("Show raw GDB/MI protocol records instead of formatted output"));
    m_rawMiCheckbox->setChecked(false);

    m_clearButton = new QPushButton(tr("Clear"), m_headerBar);
    m_clearButton->setObjectName(QStringLiteral("gdbConsoleClearBtn"));
    m_clearButton->setToolTip(tr("Clear GDB console output history"));

    topLayout->addWidget(targetLabel);
    topLayout->addWidget(m_rankCombo);
    topLayout->addWidget(m_filterEdit, 1);
    topLayout->addWidget(m_rawMiCheckbox);
    topLayout->addWidget(m_clearButton);

    // 2. Flush read-only monospace console viewport with QFrame::NoFrame and lock-free batch settings.
    m_consoleEdit = new QPlainTextEdit(this);
    m_consoleEdit->setObjectName(QStringLiteral("gdbConsoleViewport"));
    m_consoleEdit->setFrameShape(QFrame::NoFrame);
    m_consoleEdit->setReadOnly(true);
    m_consoleEdit->setUndoRedoEnabled(false);
    m_consoleEdit->setMaximumBlockCount(5000);
    m_consoleEdit->setWordWrapMode(QTextOption::NoWrap);
    m_consoleEdit->setTextInteractionFlags(Qt::TextBrowserInteraction |
                                           Qt::TextSelectableByKeyboard);
    m_findBar = new InlineFindBar(m_consoleEdit, false);
    m_flushTimer = new QTimer(this);
    m_flushTimer->setSingleShot(true);
    m_flushTimer->setInterval(16);
    connect(m_flushTimer, &QTimer::timeout, this, &GdbConsoleWidget::flushConsoleBatch);

    m_filterTimer = new QTimer(this);
    m_filterTimer->setSingleShot(true);
    m_filterTimer->setInterval(120);
    connect(m_filterTimer, &QTimer::timeout, this, &GdbConsoleWidget::applyFilter);

    m_reverseSearchLabel = new QLabel(this);
    m_reverseSearchLabel->setObjectName(QStringLiteral("gdbReverseSearchStrip"));
    m_reverseSearchLabel->hide();

    m_completionPopup = new QListWidget(this);
    m_completionPopup->setObjectName(QStringLiteral("GdbCompletionPopup"));
    m_completionPopup->setWindowFlags(Qt::SubWindow);
    m_completionPopup->setFocusPolicy(Qt::NoFocus);
    m_completionPopup->hide();
    connect(m_completionPopup, &QListWidget::itemActivated, this, [this](QListWidgetItem*) { acceptSelectedCompletion(); });
    connect(m_completionPopup, &QListWidget::itemClicked, this, [this](QListWidgetItem*) { acceptSelectedCompletion(); });

    m_promptBar = new QWidget(this);
    m_promptBar->setObjectName(QStringLiteral("gdbConsolePromptBar"));

    auto* promptLayout = new QHBoxLayout(m_promptBar);
    promptLayout->setContentsMargins(6, 2, 6, 2);
    promptLayout->setSpacing(6);

    m_promptLabel = new QLabel(tr("gdb>"), m_promptBar);
    auto* promptLabel = m_promptLabel;

    m_commandEdit = new QLineEdit(m_promptBar);
    m_commandEdit->setObjectName(QStringLiteral("gdbConsoleCommandEdit"));
    m_commandEdit->setPlaceholderText(tr("Enter GDB command (e.g., info registers, bt, x/16gx $rsp)..."));
    m_commandEdit->installEventFilter(this);

    m_sendButton = new QPushButton(tr("Execute"), m_promptBar);
    m_sendButton->setObjectName(QStringLiteral("gdbConsoleExecuteBtn"));
    m_sendButton->setToolTip(tr("Execute the entered GDB command (Enter)"));

    promptLayout->addWidget(promptLabel);
    promptLayout->addWidget(m_commandEdit, 1);
    promptLayout->addWidget(m_sendButton);

    layout->addWidget(m_headerBar);
    layout->addWidget(m_consoleEdit, 1);
    layout->addWidget(m_reverseSearchLabel);
    layout->addWidget(m_promptBar);

    m_colorizeOutput = gridlock::core::ConfigManager::instance().colorizeGdbOutput();
    loadCommandHistory();

    connect(m_clearButton, &QPushButton::clicked, this, &GdbConsoleWidget::onClearClicked);
    connect(m_commandEdit, &QLineEdit::returnPressed, this, &GdbConsoleWidget::onCommandReturnPressed);
    connect(m_sendButton, &QPushButton::clicked, this, &GdbConsoleWidget::onCommandReturnPressed);
    connect(m_filterEdit, &QLineEdit::textChanged, this, &GdbConsoleWidget::onFilterTextChanged);
    connect(m_rankCombo, &QComboBox::currentIndexChanged, this, &GdbConsoleWidget::onRankFilterChanged);
    connect(m_rawMiCheckbox, &QCheckBox::toggled, this, &GdbConsoleWidget::onRawMiToggled);
    reloadStyle();
}

void GdbConsoleWidget::reloadStyle() {
    auto& tm = gridlock::core::ThemeManager::instance();
    const auto pal = tm.paletteForTheme(tm.activeThemeId());
    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    const QFont codeF = gridlock::core::ThemeManager::codeFont();
    const int ctrlH = (std::max)(22, QFontMetrics(uiF).height() + 6);
    const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
    const QString codeStack = gridlock::core::ThemeManager::codeFontCssStack();
    const QString uiPt = QString::number(uiF.pointSizeF(), 'g', 4);
    const QString codePt = QString::number(codeF.pointSizeF(), 'g', 4);
    if (m_headerBar) {
        m_headerBar->setMinimumHeight(ctrlH + 4);
        m_headerBar->setStyleSheet(QStringLiteral(
            "#gdbConsoleHeaderBar { background-color: %1; border-bottom: 1px solid %2; font-family: %4; }"
            "#gdbConsoleHeaderBar QLabel { color: %3; font-family: %4; font-size: %5pt; font-weight: 600; }")
                                       .arg(pal.headerHex, pal.borderHex, pal.textHex, uiStack, uiPt));
    }
    for (QWidget* w : {static_cast<QWidget*>(m_rankCombo), static_cast<QWidget*>(m_filterEdit),
                       static_cast<QWidget*>(m_clearButton), static_cast<QWidget*>(m_reverseSearchLabel),
                       static_cast<QWidget*>(m_commandEdit), static_cast<QWidget*>(m_sendButton)}) {
        if (w) w->setMinimumHeight(ctrlH);
    }
    if (m_consoleEdit) {
        m_consoleEdit->setStyleSheet(QStringLiteral(
            "QPlainTextEdit#gdbConsoleViewport { background-color: %1; color: %2; border: none; "
            "font-family: %3; font-size: %4pt; padding: 4px 6px; }")
                                         .arg(pal.canvasHex, pal.textHex, codeStack, codePt));
    }
    if (m_reverseSearchLabel) {
        m_reverseSearchLabel->setStyleSheet(QStringLiteral(
            "QLabel#gdbReverseSearchStrip { background-color: %1; color: %2; border-top: 1px solid %3; "
            "font-family: %4; font-size: %5pt; padding: 2px 8px; }")
                                                .arg(pal.headerHex, pal.warningHex, pal.borderHex, codeStack, codePt));
    }
    if (m_completionPopup) {
        m_completionPopup->setStyleSheet(QStringLiteral(
            "QListWidget#GdbCompletionPopup { background-color: %1; color: %2; border: 1px solid %3; "
            "font-family: %4; font-size: %5pt; }"
            "QListWidget#GdbCompletionPopup::item:selected { background-color: %6; color: %7; }"
            "QListWidget#GdbCompletionPopup::item:hover { background-color: %8; }")
                                             .arg(pal.headerHex, pal.textHex, pal.accentHex, codeStack, codePt,
                                                  pal.selectionBgHex, pal.selectionTextHex, pal.hoverHex));
    }
    if (m_promptBar) {
        m_promptBar->setMinimumHeight(ctrlH + 4);
        m_promptBar->setStyleSheet(QStringLiteral(
            "#gdbConsolePromptBar { background-color: %1; border-top: 1px solid %2; }")
                                       .arg(pal.headerHex, pal.borderHex));
    }
    if (m_promptLabel) {
        m_promptLabel->setStyleSheet(QStringLiteral(
            "color: %1; font-family: %2; font-size: %3pt; font-weight: 600;")
                                         .arg(pal.accentHex, codeStack, codePt));
    }
    if (!m_logs.empty()) {
        applyFilter();
    }
}

void GdbConsoleWidget::setColorizeOutput(bool enabled) {
    if (m_colorizeOutput == enabled) return;
    m_colorizeOutput = enabled;
    applyFilter();
}

void GdbConsoleWidget::refreshColorizationSettings() {
    setColorizeOutput(gridlock::core::ConfigManager::instance().colorizeGdbOutput());
}

/**
 * @brief Returns the pixel height of the top filter/target header strip.
 * @return Header bar height in pixels.
 */
void GdbConsoleWidget::openFindBar() {
    if (m_findBar) m_findBar->openAndFocus();
}

int GdbConsoleWidget::headerBarHeight() const {
    return m_headerBar ? m_headerBar->height() : 0;
}

/**
 * @brief Returns the pixel height of the bottom gdb> command prompt strip.
 * @return Prompt bar height in pixels.
 */
int GdbConsoleWidget::promptBarHeight() const {
    return m_promptBar ? m_promptBar->height() : 0;
}

/**
 * @brief Resets the rank selection dropdown items for a new debug session.
 * @param count Number of MPI ranks participating in the session.
 */
void GdbConsoleWidget::resetRanks(int count) {
    m_logs.clear();
    m_totalLogBytes = 0;
    m_pendingBatch.clear();
    if (m_flushTimer) m_flushTimer->stop();
    if (m_filterTimer) m_filterTimer->stop();
    m_consoleEdit->clear();
    ensureRankCount(count);
}

/**
 * @brief Synchronizes the rank selector dropdown count without clearing retained console logs.
 * @param count Active number of MPI ranks in the session.
 */
void GdbConsoleWidget::ensureRankCount(int count) {
    if (!m_rankCombo || count < 0) return;
    if (count > 0) {
        const bool multi = (count > 1);
        m_rankCombo->setVisible(multi);
        if (auto* tl = findChild<QLabel*>(QStringLiteral("gdbConsoleTargetLabel"))) tl->setVisible(multi);
        if (!multi && m_rankCombo->currentIndex() != 0) m_rankCombo->setCurrentIndex(0);
    }
    if (m_rankCombo->count() == count + 1) return;
    const int previousSelection = m_rankCombo->currentData().toInt();
    m_rankCombo->blockSignals(true);
    m_rankCombo->clear();
    m_rankCombo->addItem(QStringLiteral("All Ranks"), -1);
    for (int i = 0; i < count; ++i) {
        m_rankCombo->addItem(QStringLiteral("Rank %1").arg(i), i);
    }
    const int restoredIdx = m_rankCombo->findData(previousSelection);
    m_rankCombo->setCurrentIndex(restoredIdx >= 0 ? restoredIdx : 0);
    m_rankCombo->blockSignals(false);
}

/**
 * @brief Appends debugger stdout records and queues matching lines for 60 FPS batch insertion.
 * @param rank Rank index that produced output.
 * @param output Output payload string.
 */
void GdbConsoleWidget::appendRetainedLog(int rank, const QString& text, RetainedLogKind kind) {
    QString stored = (text.size() > kMaxLogLineChars)
                         ? (text.left(kMaxLogLineChars) + QStringLiteral("... [truncated]"))
                         : text;
    const qsizetype entryBytes = stored.size() * static_cast<qsizetype>(sizeof(QChar));
    const bool isInput = (kind == RetainedLogKind::Input);
    const bool isRepl = (kind == RetainedLogKind::ReplOutput || kind == RetainedLogKind::ReplError);
    m_logs.push_back({std::move(stored), rank, isInput, isRepl, kind == RetainedLogKind::ReplError});
    m_totalLogBytes += entryBytes;
    while (static_cast<int>(m_logs.size()) > kMaxLogEntries ||
           (m_totalLogBytes > kMaxLogBytes && m_logs.size() > 1)) {
        m_totalLogBytes -= m_logs.front().text.size() * static_cast<qsizetype>(sizeof(QChar));
        m_logs.pop_front();
    }
    if (m_totalLogBytes < 0) m_totalLogBytes = 0;
}

void GdbConsoleWidget::appendGdbOutput(int rank, const QString& output) {
    const bool showRaw = m_rawMiCheckbox->isChecked();
    // Drop high-frequency OpenMP/pthread lifecycle spam when Raw MI mode is disabled.
    if (!showRaw && isThreadLifecycleSpam(output)) return;

    appendRetainedLog(rank, output, RetainedLogKind::Output);
    const QString& retained = m_logs.back().text;
    const int selectedRank = m_rankCombo->currentData().toInt();
    if (selectedRank != -1 && selectedRank != rank) return;

    const QString displayStr = formatLogEntry(rank, retained, false, showRaw);
    if (displayStr.isEmpty()) return;

    const QString filterText = m_filterEdit->text();
    const QString matchTarget = filterText.isEmpty() ? QString() : core::text::stripAnsi(displayStr);
    if (filterText.isEmpty() || matchTarget.contains(filterText, Qt::CaseInsensitive)) {
        m_pendingBatch.append({displayStr, false});
        if (m_flushTimer && !m_flushTimer->isActive()) m_flushTimer->start();
    }
}

/**
 * @brief Records stdin command input dispatched to a specific rank and queues matching lines.
 * @param rank Target rank index.
 * @param input Command string dispatched.
 */
void GdbConsoleWidget::appendGdbInput(int rank, const QString& input) {
    appendRetainedLog(rank, input, RetainedLogKind::Input);
    const QString& retained = m_logs.back().text;
    const int selectedRank = m_rankCombo->currentData().toInt();
    if (selectedRank != -1 && selectedRank != rank) return;

    const QString displayStr = formatLogEntry(rank, retained, true, m_rawMiCheckbox->isChecked());
    if (displayStr.isEmpty()) return;

    const QString filterText = m_filterEdit->text();
    const QString matchTarget = filterText.isEmpty() ? QString() : core::text::stripAnsi(displayStr);
    if (filterText.isEmpty() || matchTarget.contains(filterText, Qt::CaseInsensitive)) {
        m_pendingBatch.append({displayStr, false});
        if (m_flushTimer && !m_flushTimer->isActive()) m_flushTimer->start();
    }
}

/**
 * @brief Appends interactive REPL evaluation output or sanitizer diagnostics for a rank.
 * @param rank Target MPI rank index (or -1 for broadcast diagnostics).
 * @param output Formatted debugger console response or error message.
 * @param isError True when @p output represents an error or security rejection.
 */
void GdbConsoleWidget::appendDebuggerConsoleOutput(int rank, const QString& output,
                                                   bool isError) {
    const QString trimmed = output.trimmed();
    if (trimmed.isEmpty()) return;

    const int normRank = rank < 0 ? 0 : rank;
    const QString displayStr = isError
                                   ? QStringLiteral("[Rank %1 ERR] %2").arg(normRank).arg(trimmed)
                                   : QStringLiteral("[Rank %1] %2").arg(normRank).arg(trimmed);
    appendRetainedLog(normRank, displayStr, isError ? RetainedLogKind::ReplError : RetainedLogKind::ReplOutput);
    const QString& retained = m_logs.back().text;

    const int selectedRank = m_rankCombo->currentData().toInt();
    if (selectedRank != -1 && rank >= 0 && selectedRank != rank) return;

    const QString filterText = m_filterEdit->text();
    const QString matchTarget = filterText.isEmpty() ? QString() : core::text::stripAnsi(retained);
    if (filterText.isEmpty() || matchTarget.contains(filterText, Qt::CaseInsensitive)) {
        m_pendingBatch.append({retained, isError});
        if (m_flushTimer && !m_flushTimer->isActive()) m_flushTimer->start();
    }
}

/**
 * @brief Flushes coalesced pending console lines in one QTextCursor operation while preserving scroll.
 */
void GdbConsoleWidget::flushConsoleBatch() {
    if (m_flushTimer) m_flushTimer->stop();
    if (!m_consoleEdit || m_pendingBatch.isEmpty()) return;

    QScrollBar* sb = m_consoleEdit->verticalScrollBar();
    const int prevVal = sb ? sb->value() : 0;
    const bool stickToBottom = sb && (prevVal >= sb->maximum() - 8);
    const QVector<PendingLine> batch = std::move(m_pendingBatch);
    m_pendingBatch.clear();

    const auto pal = core::ThemeManager::activePalette();
    QTextCharFormat baseFmt;
    baseFmt.setForeground(QColor(pal.textHex));

    m_consoleEdit->setUpdatesEnabled(false);
    QTextCursor cur(m_consoleEdit->document());
    cur.movePosition(QTextCursor::End);
    bool docEmpty = m_consoleEdit->document()->isEmpty();
    for (const PendingLine& entry : batch) {
        if (!docEmpty) cur.insertText(QStringLiteral("\n"), baseFmt);
        appendColorizedGdbText(cur, entry.text, m_colorizeOutput, entry.isError, pal, baseFmt);
        docEmpty = false;
    }
    if (sb) sb->setValue(stickToBottom ? sb->maximum() : prevVal);
    m_consoleEdit->setUpdatesEnabled(true);
}

/**
 * @brief Clears the log retention cache and viewport text.
 */
void GdbConsoleWidget::onClearClicked() {
    m_logs.clear();
    m_totalLogBytes = 0;
    m_pendingBatch.clear();
    if (m_flushTimer) m_flushTimer->stop();
    if (m_filterTimer) m_filterTimer->stop();
    m_consoleEdit->clear();
}

/**
 * @brief Dispatches the current command input string to the selected rank.
 */
void GdbConsoleWidget::onCommandReturnPressed() {
    if (m_completionPopup && m_completionPopup->isVisible()) {
        acceptSelectedCompletion();
        return;
    }
    if (m_reverseSearchActive) {
        exitReverseSearch(false);
    }
    const QString cmd = m_commandEdit->text();
    if (cmd.trimmed().isEmpty()) return;

    recordCommandInHistory(cmd);
    // Emit -1 when "All Ranks" is active, or the specific 0-based MPI rank index.
    const int rank = m_rankCombo->currentData().toInt();
    emit commandEntered(rank, cmd);
    m_commandEdit->clear();
    m_pendingDraft.clear();
}

void GdbConsoleWidget::loadCommandHistory() {
    m_history.clear();
    const QString path = gridlock::core::ConfigManager::resolveGdbHistoryFilePath();
    QFile file(path);
    if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        for (const QByteArray& rawLine : file.readAll().split('\n')) {
            const QString line = QString::fromUtf8(rawLine).trimmed();
            if (!line.isEmpty() && (m_history.isEmpty() || m_history.last() != line)) {
                m_history.append(line);
            }
        }
    }
    while (m_history.size() > 500) m_history.removeFirst();
    m_historyIndex = m_history.size();
    m_pendingDraft.clear();
}

void GdbConsoleWidget::saveCommandHistory() const {
    const QString path = gridlock::core::ConfigManager::resolveGdbHistoryFilePath();
    if (path.isEmpty()) return;
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        file.write((m_history.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8());
        file.commit();
    }
}

void GdbConsoleWidget::recordCommandInHistory(const QString& command) {
    const QString trimmed = command.trimmed();
    if (trimmed.isEmpty()) return;
    m_history.removeAll(trimmed);
    m_history.append(trimmed);
    while (m_history.size() > 500) m_history.removeFirst();
    m_historyIndex = m_history.size();
    saveCommandHistory();
}

void GdbConsoleWidget::navigateHistory(int delta) {
    if (m_history.isEmpty() || !m_commandEdit) return;
    if (m_historyIndex == m_history.size() && delta < 0) {
        m_pendingDraft = m_commandEdit->text();
    }
    const int nextIdx = std::clamp(m_historyIndex + delta, 0, static_cast<int>(m_history.size()));
    if (nextIdx == m_historyIndex) return;
    m_historyIndex = nextIdx;
    if (m_historyIndex == m_history.size()) {
        m_commandEdit->setText(m_pendingDraft);
    } else {
        m_commandEdit->setText(m_history.at(m_historyIndex));
    }
    m_commandEdit->setCursorPosition(m_commandEdit->text().size());
}

void GdbConsoleWidget::startOrCycleReverseSearch() {
    if (!m_reverseSearchActive) {
        m_reverseSearchActive = true;
        m_reverseSearchPriorInput = m_commandEdit ? m_commandEdit->text() : QString();
        m_reverseSearchQuery.clear();
        m_reverseSearchMatch = m_reverseSearchPriorInput;
        m_reverseSearchHistoryIdx = m_history.size();
        hideCompletionPopup();
        updateReverseSearchMatch(false);
        if (m_reverseSearchLabel) m_reverseSearchLabel->show();
    } else {
        updateReverseSearchMatch(true);
    }
}

void GdbConsoleWidget::updateReverseSearchMatch(bool cycleOlder) {
    int startIdx = cycleOlder ? (m_reverseSearchHistoryIdx - 1) : (m_history.size() - 1);
    if (startIdx >= m_history.size()) startIdx = m_history.size() - 1;
    int foundIdx = -1;
    if (!m_reverseSearchQuery.isEmpty()) {
        for (int i = startIdx; i >= 0; --i) {
            if (m_history.at(i).contains(m_reverseSearchQuery, Qt::CaseInsensitive)) {
                foundIdx = i;
                break;
            }
        }
    } else if (!m_history.isEmpty() && startIdx >= 0) {
        foundIdx = startIdx;
    }
    if (foundIdx >= 0) {
        m_reverseSearchHistoryIdx = foundIdx;
        m_reverseSearchMatch = m_history.at(foundIdx);
        if (m_commandEdit) {
            m_commandEdit->setText(m_reverseSearchMatch);
            m_commandEdit->setCursorPosition(m_commandEdit->text().size());
        }
    } else if (!cycleOlder && m_reverseSearchQuery.isEmpty()) {
        m_reverseSearchMatch = m_reverseSearchPriorInput;
    }
    if (m_reverseSearchLabel) {
        const QString prefix = (foundIdx < 0 && !m_reverseSearchQuery.isEmpty())
                                   ? QStringLiteral("(failed reverse-i-search)")
                                   : QStringLiteral("(reverse-i-search)");
        m_reverseSearchLabel->setText(
            QStringLiteral("%1`%2': %3").arg(prefix, m_reverseSearchQuery, m_reverseSearchMatch));
    }
}

void GdbConsoleWidget::exitReverseSearch(bool restorePrior) {
    if (!m_reverseSearchActive) return;
    m_reverseSearchActive = false;
    if (m_reverseSearchLabel) m_reverseSearchLabel->hide();
    if (m_commandEdit) {
        m_commandEdit->setText(restorePrior ? m_reverseSearchPriorInput : m_reverseSearchMatch);
        m_commandEdit->setCursorPosition(m_commandEdit->text().size());
    }
}

QStringList GdbConsoleWidget::offlineCompletionsForPrefix(const QString& prefix) {
    static const QStringList kDict = {
        QStringLiteral("backtrace"), QStringLiteral("break"), QStringLiteral("catch"), QStringLiteral("catch catch"),
        QStringLiteral("catch load"), QStringLiteral("catch rethrow"), QStringLiteral("catch syscall"), QStringLiteral("catch throw"),
        QStringLiteral("catch unload"), QStringLiteral("checkpoint"), QStringLiteral("continue"), QStringLiteral("delete"),
        QStringLiteral("disable"), QStringLiteral("disassemble"), QStringLiteral("enable"), QStringLiteral("finish"),
        QStringLiteral("frame"), QStringLiteral("handle"), QStringLiteral("info"), QStringLiteral("info args"),
        QStringLiteral("info breakpoints"), QStringLiteral("info frame"), QStringLiteral("info functions"), QStringLiteral("info handle"),
        QStringLiteral("info locals"), QStringLiteral("info registers"), QStringLiteral("info sharedlibrary"), QStringLiteral("info signals"),
        QStringLiteral("info threads"), QStringLiteral("info variables"), QStringLiteral("jump"), QStringLiteral("list"),
        QStringLiteral("next"), QStringLiteral("nexti"), QStringLiteral("print"), QStringLiteral("ptype"),
        QStringLiteral("rbreak"), QStringLiteral("record"), QStringLiteral("record full"), QStringLiteral("record stop"),
        QStringLiteral("restart"), QStringLiteral("return"), QStringLiteral("run"), QStringLiteral("set"),
        QStringLiteral("set pagination off"), QStringLiteral("signal"), QStringLiteral("step"), QStringLiteral("stepi"),
        QStringLiteral("tbreak"), QStringLiteral("thread"), QStringLiteral("until"), QStringLiteral("watch"),
        QStringLiteral("x/")};
    const QString clean = prefix.trimmed();
    QStringList out;
    for (const QString& entry : kDict) {
        if (prefix.startsWith(entry + QLatin1Char(' '), Qt::CaseInsensitive)) continue;
        if (entry.startsWith(prefix, Qt::CaseInsensitive) ||
            (!clean.isEmpty() && !prefix.endsWith(QLatin1Char(' ')) && entry.startsWith(clean, Qt::CaseInsensitive) && !entry.contains(QLatin1Char(' ')))) {
            if (!out.contains(entry)) out.append(entry);
        }
    }
    return out;
}

void GdbConsoleWidget::triggerTabCompletion() {
    if (!m_commandEdit) return;
    if (m_completionPopup && m_completionPopup->isVisible() && m_completionPopup->count() > 0) { acceptSelectedCompletion(); return; }
    const QString prefix = m_commandEdit->text().left(m_commandEdit->cursorPosition());
    m_awaitingLiveCompletion = true;
    m_pendingCompletionPrefix = prefix;
    if (!m_completionFallbackTimer) {
        m_completionFallbackTimer = new QTimer(this);
        m_completionFallbackTimer->setSingleShot(true);
        connect(m_completionFallbackTimer, &QTimer::timeout, this, [this]() {
            if (!m_awaitingLiveCompletion || !m_commandEdit) return;
            m_awaitingLiveCompletion = false;
            if (m_commandEdit->text().left(m_commandEdit->cursorPosition()) == m_pendingCompletionPrefix)
                applyCompletionCandidates(m_pendingCompletionPrefix, offlineCompletionsForPrefix(m_pendingCompletionPrefix));
        });
    }
    m_completionFallbackTimer->stop();
    const bool hasLiveListener = isSignalConnected(QMetaMethod::fromSignal(&GdbConsoleWidget::completionRequested));
    if (hasLiveListener) m_completionFallbackTimer->start(120);
    emit completionRequested(prefix);
    if (!hasLiveListener && m_awaitingLiveCompletion) { m_awaitingLiveCompletion = false; applyCompletionCandidates(prefix, offlineCompletionsForPrefix(prefix)); }
}

void GdbConsoleWidget::onConsoleCompletionsReady(const QString& prefix, const QStringList& completions) {
    if (m_completionFallbackTimer) m_completionFallbackTimer->stop();
    m_awaitingLiveCompletion = false;
    if (!m_commandEdit || m_commandEdit->text().left(m_commandEdit->cursorPosition()) != prefix) return;
    applyCompletionCandidates(prefix, completions.isEmpty() ? offlineCompletionsForPrefix(prefix) : completions);
}

void GdbConsoleWidget::applyCompletionCandidates(const QString& prefix, const QStringList& candidates) {
    if (!m_commandEdit || candidates.isEmpty()) {
        hideCompletionPopup();
        return;
    }
    const QString suffix = m_commandEdit->text().mid(m_commandEdit->cursorPosition());
    if (candidates.size() == 1) {
        const QString completed = candidates.first();
        m_commandEdit->setText(completed + suffix);
        m_commandEdit->setCursorPosition(completed.size());
        hideCompletionPopup();
        return;
    }
    // Compute longest common prefix across all candidates.
    QString lcp = candidates.first();
    for (int i = 1; i < candidates.size(); ++i) {
        const QString& s = candidates.at(i);
        int j = 0;
        while (j < lcp.size() && j < s.size() && lcp.at(j).toLower() == s.at(j).toLower()) ++j;
        lcp.truncate(j);
    }
    if (lcp.size() > prefix.size()) {
        m_commandEdit->setText(lcp + suffix);
        m_commandEdit->setCursorPosition(lcp.size());
    }
    if (m_completionPopup) {
        m_completionPopup->clear();
        m_completionPopup->addItems(candidates);
        m_completionPopup->setCurrentRow(0);
        const int popW = (std::min)(480, (std::max)(120, width() - 16));
        const int popH = (std::min)(160, (std::max)(48, static_cast<int>(candidates.size()) * 22 + 8));
        const int popY = (std::max)(0, height() - (m_promptBar ? m_promptBar->height() : 26) - popH - 2);
        m_completionPopup->setGeometry(8, popY, popW, popH);
        m_completionPopup->raise();
        m_completionPopup->show();
    }
}

void GdbConsoleWidget::acceptSelectedCompletion() {
    if (!m_completionPopup || !m_completionPopup->isVisible() || !m_commandEdit) return;
    if (const QListWidgetItem* item = m_completionPopup->currentItem()) {
        const QString completed = item->text();
        const QString suffix = m_commandEdit->text().mid(m_commandEdit->cursorPosition());
        m_commandEdit->setText(completed + suffix);
        m_commandEdit->setCursorPosition(completed.size());
    }
    hideCompletionPopup();
}

void GdbConsoleWidget::hideCompletionPopup() {
    if (m_completionPopup) m_completionPopup->hide();
}

bool GdbConsoleWidget::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_commandEdit && event && event->type() == QEvent::FocusOut) {
        QWidget* fw = QApplication::focusWidget();
        const bool toPopup = m_completionPopup && fw && (fw == m_completionPopup || m_completionPopup->isAncestorOf(fw));
        if (!toPopup) hideCompletionPopup();
        return false;
    }
    if (watched == m_commandEdit && event && event->type() == QEvent::KeyPress) {
        auto* ke = static_cast<QKeyEvent*>(event);
        const int key = ke->key();
        const auto mods = ke->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);

        if (key == Qt::Key_R && mods == Qt::ControlModifier) {
            startOrCycleReverseSearch();
            return true;
        }
        if (m_reverseSearchActive) {
            if (key == Qt::Key_Escape || (key == Qt::Key_G && mods == Qt::ControlModifier)) {
                exitReverseSearch(true);
                return true;
            }
            if (key == Qt::Key_Tab || key == Qt::Key_Right || key == Qt::Key_Left) {
                exitReverseSearch(false);
                return true;
            }
            if (key == Qt::Key_Return || key == Qt::Key_Enter) {
                onCommandReturnPressed();
                return true;
            }
            if (key == Qt::Key_Backspace) {
                if (!m_reverseSearchQuery.isEmpty()) m_reverseSearchQuery.chop(1);
                updateReverseSearchMatch(false);
                return true;
            }
            const QString txt = ke->text();
            if (!txt.isEmpty() && txt.at(0).isPrint() && !(mods & Qt::ControlModifier)) {
                m_reverseSearchQuery += txt;
                updateReverseSearchMatch(false);
                return true;
            }
        }
        if (key == Qt::Key_Tab && mods == Qt::NoModifier) {
            triggerTabCompletion();
            return true;
        }
        if (m_completionPopup && m_completionPopup->isVisible()) {
            if (key == Qt::Key_Escape) {
                hideCompletionPopup();
                return true;
            }
            if (key == Qt::Key_Down || key == Qt::Key_Up) {
                const int cnt = m_completionPopup->count();
                if (cnt > 0) {
                    const int cur = m_completionPopup->currentRow();
                    const int nxt = (key == Qt::Key_Down) ? ((cur + 1) % cnt) : ((cur - 1 + cnt) % cnt);
                    m_completionPopup->setCurrentRow(nxt);
                }
                return true;
            }
            if (key == Qt::Key_Return || key == Qt::Key_Enter) {
                acceptSelectedCompletion();
                return true;
            }
            if (!ke->text().isEmpty()) hideCompletionPopup();
        }
        if (key == Qt::Key_Up && mods == Qt::NoModifier) {
            navigateHistory(-1);
            return true;
        }
        if (key == Qt::Key_Down && mods == Qt::NoModifier) {
            navigateHistory(1);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

/** @brief Re-applies viewport filtering when the substring search box changes. */
void GdbConsoleWidget::onFilterTextChanged(const QString& /*text*/) {
    if (m_filterTimer) m_filterTimer->start();
    else applyFilter();
}

/** @brief Re-applies viewport filtering when the target MPI rank selector changes. */
void GdbConsoleWidget::onRankFilterChanged(int /*index*/) { applyFilter(); }

/** @brief Re-renders retained log entries when Raw MI visibility is toggled. */
void GdbConsoleWidget::onRawMiToggled(bool /*checked*/) { applyFilter(); }

/**
 * @brief Replays newest retained logs (up to 5,000 matches) against active filter predicates.
 */
void GdbConsoleWidget::applyFilter() {
    if (m_filterTimer) m_filterTimer->stop();
    if (m_flushTimer) m_flushTimer->stop();
    m_pendingBatch.clear();
    const int selectedRank = m_rankCombo->currentData().toInt();
    const QString filterText = m_filterEdit->text();
    const bool showRaw = m_rawMiCheckbox->isChecked();

    QVector<PendingLine> matching;
    matching.reserve((std::min)(static_cast<int>(m_logs.size()), kMaxRenderedFilterLines));
    for (auto it = m_logs.rbegin(); it != m_logs.rend() && matching.size() < kMaxRenderedFilterLines; ++it) {
        const auto& log = *it;
        if (selectedRank != -1 && selectedRank != log.rank) continue;
        // Preserve formatted REPL/sanitizer lines verbatim regardless of Raw MI checkbox state.
        const QString displayStr =
            log.isRepl ? log.text : formatLogEntry(log.rank, log.text, log.isInput, showRaw);
        if (displayStr.isEmpty()) continue;
        const QString matchTarget = filterText.isEmpty() ? QString() : core::text::stripAnsi(displayStr);
        if (filterText.isEmpty() || matchTarget.contains(filterText, Qt::CaseInsensitive)) {
            matching.append({displayStr, log.isError});
        }
    }
    std::reverse(matching.begin(), matching.end());
    const auto pal = core::ThemeManager::activePalette();
    QTextCharFormat baseFmt;
    baseFmt.setForeground(QColor(pal.textHex));
    m_consoleEdit->setUpdatesEnabled(false);
    m_consoleEdit->clear();
    QTextCursor cur(m_consoleEdit->document());
    for (int i = 0; i < matching.size(); ++i) {
        if (i > 0) cur.insertText(QStringLiteral("\n"), baseFmt);
        appendColorizedGdbText(cur, matching.at(i).text, m_colorizeOutput, matching.at(i).isError, pal, baseFmt);
    }
    if (QScrollBar* sb = m_consoleEdit->verticalScrollBar()) sb->setValue(sb->maximum());
    m_consoleEdit->setUpdatesEnabled(true);
}

}  // namespace gridlock::ui
