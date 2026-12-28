/**
 * @file GdbConsoleWidget.hpp
 * @brief Interactive multi-rank GDB MI console widget.
 *
 * Defines the GdbConsoleWidget class, providing an interactive terminal
 * view for GDB Machine Interface traffic, rank-based output filtering,
 * command execution, and formatted console log rendering.
 */

#pragma once

#include <deque>

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStringList>
#include <QVBoxLayout>
#include <QWidget>

namespace gridlock::ui {

class InlineFindBar;

/**
 * @class GdbConsoleWidget
 * @brief Terminal widget displaying input and output streams for GDB debugger instances.
 *
 * Supports switching between raw MI2 protocol streams and cleaned console
 * text, filtering logs by rank ID and text search patterns, executing
 * arbitrary GDB commands against all or individual MPI ranks, persistent
 * command history (`Up`/`Down`), incremental reverse search (`Ctrl+R`), and
 * live `complete` tab completion (`Tab`).
 */
class GdbConsoleWidget : public QWidget {
    Q_OBJECT

public:
    static constexpr int kMaxLogEntries = 20000;
    static constexpr qsizetype kMaxLogBytes = 16 * 1024 * 1024;
    static constexpr int kMaxLogLineChars = 8192;
    static constexpr int kMaxRenderedFilterLines = 5000;

    /**
     * @brief Constructs the GDB console widget.
     * @param parent Optional parent widget context.
     */
    explicit GdbConsoleWidget(QWidget* parent = nullptr);

    /**
     * @brief Virtual destructor for clean resource release.
     */
    ~GdbConsoleWidget() override = default;

    /** @brief Opens and focuses the compact inline search bar (`Ctrl+F`) inside the console viewport. */
    void openFindBar();
    /** @brief Returns the inline search bar widget attached to the console viewport. */
    InlineFindBar* findBar() const { return m_findBar; }

    /**
     * @brief Resets the rank filter dropdown for a new debugging session.
     * @param count Number of MPI ranks in the session.
     */
    void resetRanks(int count);

    /**
     * @brief Synchronizes the rank selector dropdown count without clearing retained console logs.
     * @param count Active number of MPI ranks in the session.
     */
    void ensureRankCount(int count);

    /**
     * @brief Formats a raw MI log string into human-readable console text.
     * @param rank MPI rank identifier.
     * @param text Raw MI record string.
     * @param isInput True if command originated from user, false if output.
     * @param showRaw If true, returns unscrubbed raw protocol text.
     * @return Formatted log string, or empty if suppressed.
     */
    static QString formatLogEntry(int rank, const QString& text, bool isInput,
                                  bool showRaw);

    /**
     * @brief Returns the pixel height of the top filter/target header strip.
     * @return Header bar height in pixels.
     */
    int headerBarHeight() const;

    /**
     * @brief Returns the pixel height of the bottom gdb> command prompt strip.
     * @return Prompt bar height in pixels.
     */
    int promptBarHeight() const;

    /** @brief Returns the interactive command input QLineEdit (`#gdbConsoleCommandEdit`). */
    QLineEdit* commandEdit() const { return m_commandEdit; }

    /** @brief Returns the loaded persistent command history list (oldest to newest, max 500 entries). */
    QStringList commandHistory() const { return m_history; }

    /** @brief Reloads command history from `ConfigManager::instance().gdbHistoryFilePath()`. */
    void loadCommandHistory();

    /** @brief Returns true when `(reverse-i-search)` mode (`Ctrl+R`) is currently active. */
    bool isReverseSearchActive() const { return m_reverseSearchActive; }

    /** @brief Returns the current `(reverse-i-search)` query string. */
    QString reverseSearchQuery() const { return m_reverseSearchQuery; }

    /** @brief Returns the currently matched history command in `(reverse-i-search)` mode. */
    QString reverseSearchMatch() const { return m_reverseSearchMatch; }

    /** @brief Returns the inline `(reverse-i-search)` banner label (`#gdbReverseSearchStrip`). */
    QLabel* reverseSearchLabel() const { return m_reverseSearchLabel; }

    /** @brief Returns the `Tab` completion popup list widget (`#GdbCompletionPopup`). */
    QListWidget* completionPopup() const { return m_completionPopup; }

    /** @brief Re-applies active ThemeManager colors to header, console viewport, popups, and prompt bar. */
    Q_INVOKABLE void reloadStyle();

    /** @brief Enables or disables live ANSI + semantic colorization of GDB console output. */
    void setColorizeOutput(bool enabled);
    /** @brief Returns true when GDB console output colorization is enabled. */
    bool isColorizeOutputEnabled() const noexcept { return m_colorizeOutput; }
    /** @brief Refreshes `debug.colorize_gdb_output` from `ConfigManager` and re-renders live. */
    void refreshColorizationSettings();
    /** @brief Returns the console output viewport widget (`#gdbConsoleViewport`). */
    QPlainTextEdit* consoleViewport() const noexcept { return m_consoleEdit; }
    /** @brief Immediately flushes any pending batched console lines to the viewport. */
    void flushPendingOutputNow() { flushConsoleBatch(); }

    /** @brief Returns the number of retained log entries in the bounded ring buffer. */
    int retainedLogCount() const { return static_cast<int>(m_logs.size()); }

    /** @brief Returns the total UTF-16 byte footprint of retained log entries. */
    qsizetype retainedLogBytes() const { return m_totalLogBytes; }

public slots:
    /**
     * @brief Appends asynchronous output received from GDB for a rank.
     * @param rank Target rank index.
     * @param output Received GDB output stream content.
     */
    void appendGdbOutput(int rank, const QString& output);

    /**
     * @brief Appends command input dispatched to GDB for a rank.
     * @param rank Target rank index.
     * @param input Command string sent to GDB stdin.
     */
    void appendGdbInput(int rank, const QString& input);

    /**
     * @brief Appends interactive REPL evaluation output or sanitizer diagnostics for a rank.
     * @param rank Target MPI rank index (or -1 for broadcast diagnostics).
     * @param output Formatted debugger console response or error message.
     * @param isError True when @p output represents an error or security rejection.
     */
    void appendDebuggerConsoleOutput(int rank, const QString& output, bool isError = false);

    /**
     * @brief Receives live GDB `complete <prefix>` suggestions and applies common prefix or shows `#GdbCompletionPopup`.
     */
    void onConsoleCompletionsReady(const QString& prefix, const QStringList& completions);

signals:
    /**
     * @brief Emitted when the user enters a GDB command in the input edit box.
     * @param rank Selected rank ID (-1 for broadcast to all ranks).
     * @param command Command string to execute.
     */
    void commandEntered(int rank, const QString& command);

    /**
     * @brief Emitted when `Tab` is pressed and live GDB `complete <prefix>` suggestions are requested.
     */
    void completionRequested(const QString& prefix);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
    void onClearClicked();
    void onCommandReturnPressed();
    void onFilterTextChanged(const QString& text);
    void onRankFilterChanged(int index);
    void onRawMiToggled(bool checked);

private:
    enum class RetainedLogKind : uint8_t { Output = 0, Input = 1, ReplOutput = 2, ReplError = 3 };
    void appendRetainedLog(int rank, const QString& text, RetainedLogKind kind);
    /** @brief Re-evaluates active filter constraints and updates the console edit. */
    void applyFilter();
    /** @brief Flushes coalesced pending console lines using sticky-scroll preservation. */
    void flushConsoleBatch();
    void recordCommandInHistory(const QString& command);
    void saveCommandHistory() const;
    void navigateHistory(int delta);
    void startOrCycleReverseSearch();
    void updateReverseSearchMatch(bool cycleOlder);
    void exitReverseSearch(bool restorePrior);
    void triggerTabCompletion();
    void applyCompletionCandidates(const QString& prefix, const QStringList& candidates);
    void acceptSelectedCompletion();
    void hideCompletionPopup();
    static QStringList offlineCompletionsForPrefix(const QString& prefix);

    QWidget* m_headerBar = nullptr;
    QWidget* m_promptBar = nullptr;
    QLabel* m_promptLabel = nullptr;
    QLineEdit* m_filterEdit = nullptr;
    QPushButton* m_clearButton = nullptr;
    QPushButton* m_sendButton = nullptr;
    QCheckBox* m_rawMiCheckbox = nullptr;
    QComboBox* m_rankCombo = nullptr;
    QPlainTextEdit* m_consoleEdit = nullptr;
    QLineEdit* m_commandEdit = nullptr;
    InlineFindBar* m_findBar = nullptr;
    QLabel* m_reverseSearchLabel = nullptr;
    QListWidget* m_completionPopup = nullptr;
    class QTimer* m_flushTimer = nullptr;
    class QTimer* m_filterTimer = nullptr;
    class QTimer* m_completionFallbackTimer = nullptr;
    QString m_pendingCompletionPrefix;
    struct PendingLine {
        QString text;
        bool isError = false;
    };
    QVector<PendingLine> m_pendingBatch;
    bool m_colorizeOutput = true;

    QStringList m_history;
    int m_historyIndex = 0;
    QString m_pendingDraft;
    bool m_reverseSearchActive = false;
    QString m_reverseSearchQuery;
    QString m_reverseSearchMatch;
    QString m_reverseSearchPriorInput;
    int m_reverseSearchHistoryIdx = -1;
    bool m_awaitingLiveCompletion = false;

    /// Internal structure recording individual GDB MI and interactive REPL log events.
    struct LogEntry {
        QString text;
        int rank = 0;
        bool isInput = false;
        bool isRepl = false;
        bool isError = false;
    };
    std::deque<LogEntry> m_logs;
    qsizetype m_totalLogBytes = 0;
};

}  // namespace gridlock::ui
