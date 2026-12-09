/**
 * @file InlineFindBar.hpp
 * @brief Compact floating inline text search bar attached to a QPlainTextEdit viewport.
 *
 * Provides non-intrusive editor and console text search (`Ctrl+F`) with live match
 * highlighting, match counter telemetry, forward/backward navigation (`Enter` /
 * `Shift+Enter`), case-sensitivity toggling, and `Escape` dismissal that returns
 * keyboard focus directly to the host editor without stealing focus to global bars.
 */

#pragma once

#include <QCheckBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTextEdit>
#include <QToolButton>
#include <QVector>
#include <QWidget>
#include <cstddef>
#include <utility>
#include <vector>

namespace gridlock::core::editor {
class PieceTable;
}  // namespace gridlock::core::editor

namespace gridlock::ui {

class SourceCodeView;

/**
 * @class InlineFindBar
 * @brief Floating top-right search bar bound to a `SourceCodeView` or `QPlainTextEdit` instance.
 */
class InlineFindBar : public QWidget {
    Q_OBJECT

public:
    explicit InlineFindBar(QPlainTextEdit* editor, bool externalSelectionSync = false);
    explicit InlineFindBar(SourceCodeView* sourceView, bool externalSelectionSync = true);

    /** @brief Destructor. */
    ~InlineFindBar() override = default;

    /**
     * @brief Shows the find bar, seeds query from any single-line selection, and focuses the input field.
     */
    void openAndFocus();

    /**
     * @brief Shows the find bar with the collapsible Replace row expanded and focuses Replace/Find.
     */
    void openReplaceAndFocus();

    /** @brief Shows or hides the collapsible Replace row and updates bar geometry. */
    void setReplaceVisible(bool visible);

    /** @brief Returns true when the collapsible Replace row is currently visible. */
    bool isReplaceVisible() const;

    /**
     * @brief Hides the find bar, clears match highlights, and restores keyboard focus to the host editor.
     */
    void closeBar();

    /**
     * @brief Advances to the next match (wrapping around at document end).
     * @return True if at least one match exists and was selected.
     */
    bool findNext();

    /**
     * @brief Moves to the previous match (wrapping around at document start).
     * @return True if at least one match exists and was selected.
     */
    bool findPrevious();

    /** @brief Sets the search query string programmatically and recomputes matches. */
    void setSearchText(const QString& text);

    /** @brief Returns the current search query text. */
    QString searchText() const;

    /** @brief Returns whether case-sensitive matching is enabled. */
    bool isCaseSensitive() const;

    /** @brief Enables or disables case-sensitive matching and recomputes matches. */
    void setCaseSensitive(bool enabled);

    /** @brief Returns whether whole-word matching (`\b`) is enabled. */
    bool isWholeWord() const;

    /** @brief Enables or disables whole-word matching and recomputes matches. */
    void setWholeWord(bool enabled);

    /** @brief Returns whether regular-expression matching (`.*`) is enabled. */
    bool isRegex() const;

    /** @brief Enables or disables regular-expression matching and recomputes matches. */
    void setRegex(bool enabled);

    /** @brief Replaces the active match with `m_replaceEdit->text()` and advances to the next match. */
    bool replaceCurrent();

    /** @brief Replaces all matches in the host document inside a single undoable edit block. */
    int replaceAll();

    /** @brief Populates `SelectionSet` on `SourceCodeView` with every match range in one atomic step. */
    int selectAllMatches();

    /**
     * @brief Scans a `PieceTable` directly and returns sorted UTF-8 `{start_byte, end_byte}` match spans
     *        for literal, whole-word, or regex queries.
     */
    [[nodiscard]] static std::vector<std::pair<size_t, size_t>> findAll(
        const core::editor::PieceTable& table,
        const QString& query,
        bool caseSensitive,
        bool wholeWord,
        bool useRegex,
        bool* validOut = nullptr);

    /** @brief Returns the total number of matches in the host document for the current query. */
    int matchCount() const {
        return m_sourceView ? static_cast<int>(m_byteMatches.size()) : static_cast<int>(m_matches.size());
    }

    /** @brief Returns the 0-based active match index, or -1 when no match is active. */
    int currentMatchIndex() const { return m_activeMatchIndex; }
    int activeMatchIndex() const noexcept { return m_activeMatchIndex; }

    /** @brief Returns the sorted UTF-16 `{start, end}` match ranges (legacy `QPlainTextEdit` host). */
    const QVector<std::pair<int, int>>& matchRanges() const noexcept { return m_matches; }

    /** @brief Returns the sorted native UTF-8 `{start_byte, end_byte}` match ranges (`SourceCodeView` host). */
    const std::vector<std::pair<size_t, size_t>>& matchByteRanges() const noexcept { return m_byteMatches; }

    /** @brief Returns the search input `QLineEdit` (`#inlineFindEdit`). */
    QLineEdit* findEdit() const { return m_findEdit; }

    /** @brief Returns the `"Next"` button (`#inlineFindNextBtn`). */
    QPushButton* nextButton() const { return m_nextBtn; }

    /** @brief Returns the `"Previous"` button (`#inlineFindPrevBtn`). */
    QPushButton* previousButton() const { return m_prevBtn; }

    /** @brief Returns the `"Case Sensitive"` checkbox (`#inlineFindCaseCheck`). */
    QCheckBox* caseSensitiveCheckBox() const { return m_caseCheck; }

    /** @brief Returns the `"Whole Word"` pill button (`#inlineFindWholeWordBtn`). */
    QToolButton* wholeWordButton() const { return m_wholeWordBtn; }

    /** @brief Returns the `"Regex"` pill button (`#inlineFindRegexBtn`). */
    QToolButton* regexButton() const { return m_regexBtn; }

    /** @brief Returns the replacement input `QLineEdit` (`#inlineReplaceEdit`). */
    QLineEdit* replaceEdit() const { return m_replaceEdit; }

    /** @brief Returns whether match-option toggles are currently wrapped onto a second row. */
    bool isOptionsRowWrapped() const noexcept { return m_optionsWrapped; }

    /** @brief Returns the last invalid regular expression error string, or empty if valid. */
    QString regexErrorString() const { return m_regexErrorString; }

    /** @brief Returns `ExtraSelection` highlights for all matches and the active match. */
    QList<QTextEdit::ExtraSelection> matchSelections() const;

    /** @brief Refreshes dark/light chrome styling from the host editor palette and repositions the bar. */
    void updatePositionAndStyle();

signals:
    /** @brief Emitted whenever match highlights change or the bar opens/closes. */
    void matchesUpdated();

protected:
    /**
     * @brief Intercepts host editor resize events and `Ctrl+F` / `Enter` / `Shift+Enter` / `Esc` keystrokes.
     */
    bool eventFilter(QObject* watched, QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    /** @brief Re-scans the host document for all occurrences of `searchText()` and selects the nearest match. */
    void recomputeMatches(bool preserveNearestToCursor);

    /** @brief Moves the host editor cursor to `m_matches[m_activeMatchIndex]` and updates telemetry. */
    void focusActiveMatch(bool moveEditorCursor);

    /** @brief Updates the `"k/N"` match count badge label. */
    void updateMatchLabel();
    void syncReadOnlyState();
    void syncControlMetrics();
    void setOptionsWrapped(bool wrapped);

    void initUi();
    QWidget* hostWidget() const;
    QTextDocument* hostDocument() const;
    QString hostPlainText() const;
    QTextCursor hostTextCursor() const;
    void setHostTextCursor(const QTextCursor& cur);
    void ensureHostCursorVisible();
    bool hostIsReadOnly() const;

    QPlainTextEdit* m_editor = nullptr;
    SourceCodeView* m_sourceView = nullptr;
    QHBoxLayout* m_findRowLayout = nullptr;
    QWidget* m_optionsRow = nullptr;
    QHBoxLayout* m_optionsLayout = nullptr;
    QToolButton* m_toggleReplaceBtn = nullptr;
    QLineEdit* m_findEdit = nullptr;
    QLabel* m_matchLabel = nullptr;
    QPushButton* m_prevBtn = nullptr;
    QPushButton* m_nextBtn = nullptr;
    QCheckBox* m_caseCheck = nullptr;
    QToolButton* m_wholeWordBtn = nullptr;
    QToolButton* m_regexBtn = nullptr;
    QPushButton* m_closeBtn = nullptr;
    QWidget* m_replaceRow = nullptr;
    QLineEdit* m_replaceEdit = nullptr;
    QPushButton* m_replaceOneBtn = nullptr;
    QPushButton* m_replaceAllBtn = nullptr;
    QPushButton* m_selectAllBtn = nullptr;
    QVector<std::pair<int, int>> m_matches;
    std::vector<std::pair<size_t, size_t>> m_byteMatches;
    int m_activeMatchIndex = -1;
    bool m_externalSelectionSync = false;
    bool m_replacingInProgress = false;
    bool m_invalidRegex = false;
    bool m_optionsWrapped = false;
    QString m_regexErrorString;
};

}  // namespace gridlock::ui
