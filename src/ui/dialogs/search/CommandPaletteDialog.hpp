/**
 * @file CommandPaletteDialog.hpp
 * @brief Multi-scope Search Everywhere and fuzzy Command Palette overlay for GridLock.
 *
 * Supports Double-Shift (All), Ctrl+P (Files), and Ctrl+Shift+P (Actions), tabbed scope
 * switching (All | Files | Symbols | Text | Actions | Ranks) via click or Tab/Shift+Tab,
 * CamelCase/acronym fuzzy ranking, empty-query Recent Files & Actions, and a live
 * syntax-highlighted split preview pane with Enter / Ctrl+Enter navigation.
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>

#include <QDialog>
#include <QEvent>
#include <QFutureWatcher>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPointer>
#include <QShowEvent>
#include <QSplitter>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QToolButton>
#include <QVector>
#include <QWidget>

#include "../../../core/utils/SearchEverywhereEngine.hpp"

namespace gridlock::ui {

class MainWindow;

/**
 * @struct PaletteItem
 * @brief Represents a single searchable, previewable, and executable entry in Search Everywhere.
 */
struct PaletteItem {
    enum class Category : uint8_t {
        Action,  ///< Menu bar action, toolbar command, or debugger workflow (>).
        File,    ///< Workspace or tutorial source, header, script, or build file.
        Symbol,  ///< C/C++/Fortran/Python or ELF symbol entry (@).
        Rank,    ///< Active MPI process rank or cluster execution context (#).
        Theme,   ///< Workstation color theme from ThemeManager (theme:).
        Text     ///< Live workspace line grep match (/).
    };

    QString title;
    QString subtitle;
    QString badge;
    std::function<void()> callback;
    QString filePath = {};
    std::function<void()> splitCallback = {};
    int lineNumber = 1;
    Category category = Category::Action;
    bool isRecent = false;

    PaletteItem() = default;
    PaletteItem(Category cat,
                QString t,
                QString sub,
                QString b,
                std::function<void()> cb,
                QString fp = {},
                int ln = 1,
                bool recent = false,
                std::function<void()> scb = {})
        : title(std::move(t)),
          subtitle(std::move(sub)),
          badge(std::move(b)),
          callback(std::move(cb)),
          filePath(std::move(fp)),
          splitCallback(std::move(scb)),
          lineNumber(ln),
          category(cat),
          isRecent(recent) {}
};

int fuzzyScore(const QString& pattern, const QString& candidate,
               QVector<int>* matchedIndices = nullptr);

/**
 * @class CommandPaletteDialog
 * @brief Frameless top-centered Search Everywhere overlay with scope tabs and live code preview.
 */
class CommandPaletteDialog : public QDialog {
    Q_OBJECT

public:
    using Category = PaletteItem::Category;
    using Scope = gridlock::core::utils::SearchScope;

    explicit CommandPaletteDialog(QWidget* parent = nullptr);
    ~CommandPaletteDialog() override;

    static int fuzzyScore(const QString& pattern, const QString& candidate,
                          QVector<int>* matchedIndices = nullptr);

    /** @brief Uniform strict-weak-ordering comparator for mixed static/dynamic palette hits. */
    static bool compareScoredOrder(int scoreA, qsizetype titleLenA, bool isDynamicA, int indexA,
                                   int scoreB, qsizetype titleLenB, bool isDynamicB, int indexB,
                                   bool hasQuery) noexcept;

    /** @brief Computes the dynamic category pill width for @p baseFont so 5-letter tags never clip. */
    static int computeCategoryTagWidth(const QFont& baseFont, Category category = Category::Theme);

    /** @brief Returns true while an async workspace text search is pending or running. */
    bool isTextSearchActive() const;

    void setItems(const QVector<PaletteItem>& items);
    void addItem(const PaletteItem& item);
    void clearItems();

    const QVector<PaletteItem>& allItems() const { return m_allItems; }
    const QVector<PaletteItem>& filteredItems() const { return m_filteredItems; }

    void populateFromMainWindow(MainWindow* mainWindow);

    void setFilterText(const QString& text);
    QString filterText() const;

    Scope activeScope() const { return m_activeScope; }
    void setActiveScope(Scope scope);
    void cycleScope(int delta = 1);

    void openWithScope(Scope scope, const QString& initialQuery = QString());
    void openWithPrefix(const QString& initialPrefix = QString());

    int resultCount() const;
    int selectedIndex() const;
    void setSelectedIndex(int row);
    PaletteItem resultItemAt(int row) const;

    void moveSelection(int delta);
    bool triggerSelected(bool openInSplit = false);

    QLineEdit* inputEdit() const { return m_inputEdit; }
    QListWidget* resultsList() const { return m_resultsList; }
    QWidget* headerBar() const { return m_headerBar; }
    QToolButton* sizePresetButton() const { return m_sizePresetBtn; }
    QToolButton* previewToggleButton() const { return m_previewToggleBtn; }
    QToolButton* closeButton() const { return m_closeBtn; }
    QToolButton* openInFindInFilesButton() const { return m_openInFindDockBtn; }
    QToolButton* caseSensitiveButton() const { return m_caseSensitiveBtn; }
    QToolButton* wholeWordButton() const { return m_wholeWordBtn; }
    QToolButton* regexButton() const { return m_regexBtn; }
    QLabel* regexErrorLabel() const { return m_regexErrorLabel; }
    bool isCaseSensitive() const;
    void setCaseSensitive(bool enabled);
    bool isWholeWord() const;
    void setWholeWord(bool enabled);
    bool isRegexEnabled() const;
    void setRegexEnabled(bool enabled);
    gridlock::core::utils::SearchMatchOptions matchOptions() const;
    QToolButton* scopeTabButton(Scope scope) const;
    QPlainTextEdit* previewEdit() const { return m_previewEdit; }
    QLabel* previewHeaderLabel() const { return m_previewHeaderLabel; }
    bool isPreviewVisible() const;
    void setPreviewVisible(bool visible);
    void applySizePreset(const QString& preset = QString());
    void cycleSizePreset();

    void reloadStyle();

signals:
    void openInFindInFilesRequested(const QString& query,
                                    const gridlock::core::utils::SearchMatchOptions& options,
                                    gridlock::core::utils::FindFocusTarget focusTarget);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    struct ScoredEntry {
        int itemIndex = -1;
        int score = 0;
        QVector<int> matchedIndices;
        PaletteItem dynamicItem = {};
        bool isDynamic = false;
    };

    enum class TextSearchMode : uint8_t {
        None = 0,
        Deferred = 1,
        Immediate = 2,
    };

    struct PreviewLoadResult {
        QString header;
        QString text;
        int highlightBlock = -1;
        bool isSnippet = false;
    };

    void installResultItemDelegate();
    void initAsyncPreviewPipeline();
    void startAsyncPreviewForRow(int row);
    void applyPreviewResult(const PreviewLoadResult& res);
    void syncScopeTabButtons(Scope visualScope);
    void updateScopeTabHeights();
    void refreshFilteredResults(TextSearchMode textSearchMode = TextSearchMode::Deferred);
    void launchAsyncTextSearch(const QString& query, Scope effectiveScope, int maxResults,
                               const gridlock::core::utils::SearchMatchOptions& options);
    void setInvalidRegexState(const QString& errorMessage);
    void triggerOpenInFindInFiles(bool focusReplace = false);
    void cancelPendingBackgroundScans();
    void updatePreviewForRow(int row);
    void positionOverlayNearTopCenter();

    Scope m_activeScope = Scope::All;
    bool m_initialShowDone = false;
    bool m_reloadingStyle = false;
    bool m_invalidRegexActive = false;
    QWidget* m_headerBar = nullptr;
    QLineEdit* m_inputEdit = nullptr;
    QLabel* m_modePillLabel = nullptr;
    QToolButton* m_caseSensitiveBtn = nullptr;
    QToolButton* m_wholeWordBtn = nullptr;
    QToolButton* m_regexBtn = nullptr;
    QLabel* m_regexErrorLabel = nullptr;
    QLabel* m_countLabel = nullptr;
    QToolButton* m_sizePresetBtn = nullptr;
    QToolButton* m_previewToggleBtn = nullptr;
    QToolButton* m_closeBtn = nullptr;
    QToolButton* m_openInFindDockBtn = nullptr;
    QVector<QToolButton*> m_scopeButtons;
    QSplitter* m_contentSplitter = nullptr;
    QLabel* m_resultsHeaderLabel = nullptr;
    QListWidget* m_resultsList = nullptr;
    QWidget* m_previewPane = nullptr;
    QLabel* m_previewHeaderLabel = nullptr;
    QPlainTextEdit* m_previewEdit = nullptr;

    gridlock::core::utils::SearchEverywhereEngine m_engine;
    QPointer<MainWindow> m_boundMainWindow;
    QString m_activeWorkspaceRoot;
    QString m_indexedFilesRoot;
    QStringList m_indexedRelFiles;
    QVector<PaletteItem> m_allItems;
    QVector<PaletteItem> m_filteredItems;
    QVector<QVector<int>> m_filteredMatchIndices;
    QStringList m_recentFiles;
    QStringList m_recentActions;
    QTimer* m_textSearchDebounceTimer = nullptr;
    QFutureWatcher<QVector<gridlock::core::utils::TextSearchHit>>* m_textSearchWatcher = nullptr;
    QFutureWatcher<QVector<gridlock::core::utils::IndexedFile>>* m_fileIndexWatcher = nullptr;
    std::shared_ptr<std::atomic<uint64_t>> m_searchGeneration = std::make_shared<std::atomic<uint64_t>>(0);
    std::shared_ptr<std::atomic<uint64_t>> m_fileIndexGeneration = std::make_shared<std::atomic<uint64_t>>(0);
    QString m_pendingTextQuery;
    Scope m_pendingTextScope = Scope::All;
    int m_pendingTextMaxResults = 24;
    gridlock::core::utils::SearchMatchOptions m_pendingTextOptions = {};
    uint64_t m_inFlightTextGen = 0;
    QString m_asyncTextQuery;
    Scope m_asyncTextScope = Scope::All;
    gridlock::core::utils::SearchMatchOptions m_asyncTextOptions = {};
    QVector<gridlock::core::utils::TextSearchHit> m_asyncTextHits;
    uint64_t m_inFlightFileIndexGen = 0;
    QString m_inFlightFileIndexRoot;
    QSet<QString> m_inFlightRecentFileSet;
    QTimer* m_previewDebounceTimer = nullptr;
    uint64_t m_previewGeneration = 0;
    int m_pendingPreviewRow = -1;
};

namespace dialogs {
using CommandPaletteDialog = gridlock::ui::CommandPaletteDialog;
using PaletteItem = gridlock::ui::PaletteItem;
}  // namespace dialogs

}  // namespace gridlock::ui
