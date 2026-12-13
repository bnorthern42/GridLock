/**
 * @file CommandPaletteDialog.cpp
 * @brief Multi-scope Search Everywhere and fuzzy Command Palette overlay for GridLock.
 */

#include "CommandPaletteDialog.hpp"
#include "CommandPaletteMatcher.hpp"
#include "../../../core/binary/ElfBinaryInspector.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../../core/plugins/PluginHostBridge.hpp"
#include "../../../core/plugins/loader/PluginManager.hpp"

#include <QAbstractButton>
#include <QAction>
#include <QChildEvent>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QListWidgetItem>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QSet>
#include <QShortcut>
#include <QStyle>
#include <QTextBlock>
#include <QTextCursor>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include "../../../services/editor/TreeSitterService.hpp"
#include "../../EditorTabManager.hpp"
#include "../../mainwindow/MainWindow.hpp"
#include "../../views/mpi/ServerRackView.hpp"
#include "../../views/editor/SourceCodeView.hpp"
#include "../../widgets/EmptyStateItemView.hpp"
#include "../../widgets/explorer/ProjectExplorerWidget.hpp"

namespace gridlock::ui {
namespace {

void openFileInMainWindow(MainWindow* mw, const QString& absPath, int lineOneBased, bool split) {
    if (!mw || absPath.isEmpty()) return;
    if (split && mw->editorTabManager()) {
        auto* etm = mw->editorTabManager();
        if (SourceCodeView* sec = etm->openFileInSplit(absPath, Qt::Horizontal)) {
            sec->setCursorPosition((std::max)(1, lineOneBased), 0);
            sec->centerCursor();
            sec->setFocus();
            return;
        }
    }
    if (mw->editorTabManager() && lineOneBased > 1)
        if (auto* sv = mw->editorTabManager()->navigateToLocation(absPath, lineOneBased, 0)) { sv->setFocus(); return; }
    mw->loadSourceFile(absPath);
    if (SourceCodeView* view = mw->sourceCodeView()) {
        if (lineOneBased > 1) { view->setCursorPosition(lineOneBased, 0); view->centerCursor(); }
        view->setFocus();
    }
}
}  // namespace

int fuzzyScore(const QString& pattern, const QString& candidate, QVector<int>* matchedIndices) { return CommandPaletteDialog::fuzzyScore(pattern, candidate, matchedIndices); }
int CommandPaletteDialog::fuzzyScore(const QString& pattern, const QString& candidate, QVector<int>* matchedIndices) { return gridlock::core::utils::SearchEverywhereEngine::scoreMatch(pattern, candidate, matchedIndices); }
bool CommandPaletteDialog::compareScoredOrder(int scoreA, qsizetype titleLenA, bool isDynamicA, int indexA,
                                              int scoreB, qsizetype titleLenB, bool isDynamicB, int indexB,
                                              bool hasQuery) noexcept {
    if (scoreA != scoreB) return scoreA > scoreB;
    if (hasQuery && titleLenA != titleLenB) return titleLenA < titleLenB;
    if (isDynamicA != isDynamicB) return !isDynamicA;
    return indexA < indexB;
}

CommandPaletteDialog::CommandPaletteDialog(QWidget* parent)
    : QDialog(parent, Qt::Dialog | Qt::FramelessWindowHint) {
    setObjectName(QStringLiteral("CommandPaletteDialog")); setWindowTitle(tr("Search Everywhere"));
    setModal(false); resize(960, 560);
    auto* rootLayout = new QVBoxLayout(this); rootLayout->setContentsMargins(12, 10, 12, 10); rootLayout->setSpacing(6);

    m_headerBar = new QWidget(this);
    m_headerBar->setObjectName(QStringLiteral("commandPaletteHeaderBar"));
    auto* scopeBar = new QHBoxLayout(m_headerBar); scopeBar->setObjectName(QStringLiteral("commandPaletteScopeBar"));
    scopeBar->setContentsMargins(0, 0, 0, 2); scopeBar->setSpacing(6);
    struct TabSpec { Scope scope; const char* label; const char* objName; const char* tip; };
    for (const auto& ts : {TabSpec{Scope::All, "All", "scopeTabAll", "Search Everywhere (Double Shift)"},
                           TabSpec{Scope::Files, "Files", "scopeTabFiles", "Search Files (Ctrl+P)"},
                           TabSpec{Scope::Symbols, "Symbols", "scopeTabSymbols", "Search Symbols (@)"},
                           TabSpec{Scope::Text, "Text", "scopeTabText", "Search Workspace Text (/)"},
                           TabSpec{Scope::Actions, "Actions", "scopeTabActions", "Search Commands & Actions (Ctrl+Shift+P / >)"},
                           TabSpec{Scope::Ranks, "Ranks", "scopeTabRanks", "Search MPI Ranks (#)"}}) {
        auto* btn = new QToolButton(m_headerBar); btn->setObjectName(QLatin1String(ts.objName)); btn->setProperty("gl_scope_tab", true);
        btn->setText(QLatin1String(ts.label)); btn->setToolTip(tr("%1 - press Ctrl+Tab / Ctrl+Shift+Tab to cycle").arg(QLatin1String(ts.tip)));
        btn->setCheckable(true); btn->setFocusPolicy(Qt::TabFocus); btn->setCursor(Qt::PointingHandCursor);
        btn->setToolButtonStyle(Qt::ToolButtonTextOnly);
        const Scope sc = ts.scope;
        connect(btn, &QToolButton::clicked, this, [this, sc]() { setActiveScope(sc); });
        m_scopeButtons.append(btn);
        scopeBar->addWidget(btn, 0, Qt::AlignVCenter);
    }
    scopeBar->addStretch(1);

    m_countLabel = new QLabel(tr("0 matches"), m_headerBar); m_countLabel->setObjectName(QStringLiteral("CommandPaletteCountLabel"));
    m_countLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    scopeBar->addWidget(m_countLabel, 0, Qt::AlignVCenter);

    m_sizePresetBtn = new QToolButton(m_headerBar); m_sizePresetBtn->setObjectName(QStringLiteral("commandPaletteSizePresetBtn"));
    m_sizePresetBtn->setText(QStringLiteral("L"));
    m_sizePresetBtn->setFocusPolicy(Qt::TabFocus); m_sizePresetBtn->setCursor(Qt::PointingHandCursor);
    m_sizePresetBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);
    connect(m_sizePresetBtn, &QToolButton::clicked, this, &CommandPaletteDialog::cycleSizePreset);
    scopeBar->addWidget(m_sizePresetBtn, 0, Qt::AlignVCenter);

    m_previewToggleBtn = new QToolButton(m_headerBar); m_previewToggleBtn->setObjectName(QStringLiteral("commandPalettePreviewToggleBtn"));
    m_previewToggleBtn->setText(tr("Preview"));
    m_previewToggleBtn->setToolTip(tr("Toggle live source preview pane (Alt+P) - Enter: jump, Ctrl+Enter: open in split"));
    m_previewToggleBtn->setCheckable(true); m_previewToggleBtn->setChecked(true);
    m_previewToggleBtn->setFocusPolicy(Qt::TabFocus); m_previewToggleBtn->setCursor(Qt::PointingHandCursor);
    m_previewToggleBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);
    connect(m_previewToggleBtn, &QToolButton::toggled, this, &CommandPaletteDialog::setPreviewVisible);
    auto* previewShortcut = new QShortcut(QKeySequence(Qt::ALT | Qt::Key_P), this);
    previewShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(previewShortcut, &QShortcut::activated, m_previewToggleBtn, &QToolButton::toggle);
    auto* sizeShortcut = new QShortcut(QKeySequence(Qt::ALT | Qt::Key_S), this);
    sizeShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(sizeShortcut, &QShortcut::activated, this, &CommandPaletteDialog::cycleSizePreset);
    scopeBar->addWidget(m_previewToggleBtn, 0, Qt::AlignVCenter);

    m_closeBtn = new QToolButton(m_headerBar); m_closeBtn->setObjectName(QStringLiteral("commandPaletteCloseBtn"));
    m_closeBtn->setText(QStringLiteral("ESC")); m_closeBtn->setToolTip(tr("Close Command Palette (Esc)"));
    m_closeBtn->setFocusPolicy(Qt::TabFocus); m_closeBtn->setCursor(Qt::PointingHandCursor);
    m_closeBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);
    scopeBar->addWidget(m_closeBtn, 0, Qt::AlignVCenter);
    rootLayout->addWidget(m_headerBar);

    auto* headerSep = new QFrame(this);
    headerSep->setObjectName(QStringLiteral("commandPaletteHeaderSep"));
    headerSep->setFixedHeight(1);
    rootLayout->addWidget(headerSep);
    rootLayout->addSpacing(2);

    auto* topBarLayout = new QHBoxLayout(); topBarLayout->setContentsMargins(0, 0, 0, 0); topBarLayout->setSpacing(6);
    m_modePillLabel = new QLabel(tr("ALL"), this); m_modePillLabel->setObjectName(QStringLiteral("CommandPaletteModePill"));
    m_modePillLabel->setAlignment(Qt::AlignCenter);
    m_inputEdit = new QLineEdit(this); m_inputEdit->setObjectName(QStringLiteral("CommandPaletteInput"));
    m_inputEdit->setPlaceholderText(tr("Search Everywhere (CamelCase e.g. MWC, > actions, @ symbols, / text, # ranks - Ctrl+Tab cycles scopes)..."));
    m_inputEdit->setClearButtonEnabled(true);
    topBarLayout->addWidget(m_modePillLabel, 0, Qt::AlignVCenter);
    topBarLayout->addWidget(m_inputEdit, 1, Qt::AlignVCenter);

    auto* filterPillLayout = new QHBoxLayout();
    filterPillLayout->setContentsMargins(0, 0, 0, 0);
    filterPillLayout->setSpacing(4);
    auto makeFilterPill = [this, filterPillLayout](const QString& objName, const QString& label,
                                                   const QString& tip, Qt::Key key) -> QToolButton* {
        auto* btn = new QToolButton(this);
        btn->setObjectName(objName);
        btn->setProperty("gl_search_filter_pill", true);
        btn->setText(label);
        btn->setToolTip(tip);
        btn->setCheckable(true);
        btn->setFocusPolicy(Qt::TabFocus);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setToolButtonStyle(Qt::ToolButtonTextOnly);
        connect(btn, &QToolButton::toggled, this, [this]() {
            m_asyncTextQuery.clear();
            m_asyncTextHits.clear();
            refreshFilteredResults(TextSearchMode::Immediate);
        });
        auto* sc = new QShortcut(QKeySequence(Qt::ALT | key), this);
        sc->setContext(Qt::WidgetWithChildrenShortcut);
        connect(sc, &QShortcut::activated, btn, &QToolButton::toggle);
        filterPillLayout->addWidget(btn, 0, Qt::AlignVCenter);
        return btn;
    };
    m_caseSensitiveBtn = makeFilterPill(QStringLiteral("searchCaseSensitiveBtn"), QStringLiteral("Aa"),
                                        tr("Match Case (Alt+C)"), Qt::Key_C);
    m_wholeWordBtn = makeFilterPill(QStringLiteral("searchWholeWordBtn"), QStringLiteral("W"),
                                    tr("Match Whole Word (Alt+W)"), Qt::Key_W);
    m_regexBtn = makeFilterPill(QStringLiteral("searchRegexBtn"), QStringLiteral(".*"),
                                tr("Use Regular Expression (Alt+R)"), Qt::Key_R);
    topBarLayout->addLayout(filterPillLayout, 0);
    rootLayout->addLayout(topBarLayout);

    m_regexErrorLabel = new QLabel(this);
    m_regexErrorLabel->setObjectName(QStringLiteral("searchRegexErrorLabel"));
    m_regexErrorLabel->setVisible(false);
    rootLayout->addWidget(m_regexErrorLabel);

    m_contentSplitter = new QSplitter(Qt::Horizontal, this); m_contentSplitter->setObjectName(QStringLiteral("commandPaletteSplitter"));
    m_contentSplitter->setChildrenCollapsible(false);
    m_contentSplitter->setHandleWidth(8);

    auto* resultsPane = new QWidget(m_contentSplitter); resultsPane->setObjectName(QStringLiteral("commandPaletteResultsPane"));
    auto* resultsLayout = new QVBoxLayout(resultsPane); resultsLayout->setContentsMargins(0, 0, 0, 0); resultsLayout->setSpacing(4);
    auto* resultsHeaderRow = new QHBoxLayout(); resultsHeaderRow->setContentsMargins(0, 0, 0, 0); resultsHeaderRow->setSpacing(6);
    m_resultsHeaderLabel = new QLabel(tr("Matching Items"), resultsPane); m_resultsHeaderLabel->setObjectName(QStringLiteral("commandPaletteResultsHeader"));
    m_openInFindDockBtn = new QToolButton(resultsPane);
    m_openInFindDockBtn->setObjectName(QStringLiteral("paletteOpenInFindDockBtn"));
    m_openInFindDockBtn->setText(tr("Open in Find in Files (Ctrl+Shift+H)"));
    m_openInFindDockBtn->setToolTip(tr("Transfer query and match flags into the bottom Find in Files panel (Ctrl+Shift+H / Alt+Enter)"));
    m_openInFindDockBtn->setFocusPolicy(Qt::TabFocus);
    m_openInFindDockBtn->setCursor(Qt::PointingHandCursor);
    m_openInFindDockBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_openInFindDockBtn->setVisible(false);
    connect(m_openInFindDockBtn, &QToolButton::clicked, this, [this]() { triggerOpenInFindInFiles(false); });
    resultsHeaderRow->addWidget(m_resultsHeaderLabel, 0, Qt::AlignVCenter);
    resultsHeaderRow->addStretch(1);
    resultsHeaderRow->addWidget(m_openInFindDockBtn, 0, Qt::AlignVCenter);
    m_resultsList = new EmptyStateItemView<QListWidget>(
        [this]() -> QString {
            if (m_invalidRegexActive) return tr("Invalid regular expression");
            return isTextSearchActive() ? tr("Searching workspace...") : tr("No matching items");
        }, resultsPane);
    m_resultsList->setObjectName(QStringLiteral("CommandPaletteResults"));
    installResultItemDelegate();
    m_resultsList->setMouseTracking(true); m_resultsList->setUniformItemSizes(true);
    m_resultsList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); m_resultsList->setSelectionMode(QAbstractItemView::SingleSelection);
    resultsLayout->addLayout(resultsHeaderRow); resultsLayout->addWidget(m_resultsList, 1);

    m_previewPane = new QWidget(m_contentSplitter); m_previewPane->setObjectName(QStringLiteral("commandPalettePreviewPane"));
    auto* prevLayout = new QVBoxLayout(m_previewPane); prevLayout->setContentsMargins(0, 0, 0, 0); prevLayout->setSpacing(4);
    m_previewHeaderLabel = new QLabel(tr("Live Preview"), m_previewPane); m_previewHeaderLabel->setObjectName(QStringLiteral("commandPalettePreviewHeader"));
    m_previewEdit = new QPlainTextEdit(m_previewPane); m_previewEdit->setObjectName(QStringLiteral("commandPalettePreviewEdit"));
    // Non-interactive read-only preview pane; keyboard focus stays on search input and results list.
    m_previewEdit->setReadOnly(true); m_previewEdit->setLineWrapMode(QPlainTextEdit::NoWrap); m_previewEdit->setFocusPolicy(Qt::NoFocus);
    QFont mono(gridlock::core::ConfigManager::instance().terminalSettings().fontFamily, 9); mono.setStyleHint(QFont::Monospace); m_previewEdit->setFont(mono);
    prevLayout->addWidget(m_previewHeaderLabel); prevLayout->addWidget(m_previewEdit, 1);

    m_contentSplitter->addWidget(resultsPane); m_contentSplitter->addWidget(m_previewPane);
    m_contentSplitter->setStretchFactor(0, 56); m_contentSplitter->setStretchFactor(1, 44); m_contentSplitter->setSizes({530, 410});
    rootLayout->addWidget(m_contentSplitter, 1);

    auto* escShortcut = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    escShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escShortcut, &QShortcut::activated, this, &QDialog::reject);
    auto* openInFindShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_H), this);
    openInFindShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(openInFindShortcut, &QShortcut::activated, this, [this]() { triggerOpenInFindInFiles(true); });
    connect(m_closeBtn, &QToolButton::clicked, this, &QDialog::reject);
    installEventFilter(this);
    for (QWidget* child : findChildren<QWidget*>()) child->installEventFilter(this);

    connect(m_inputEdit, &QLineEdit::textChanged, this, [this]() { refreshFilteredResults(TextSearchMode::Deferred); });
    connect(m_resultsList, &QListWidget::currentRowChanged, this, &CommandPaletteDialog::updatePreviewForRow);
    connect(m_resultsList, &QListWidget::itemActivated, this, [this](QListWidgetItem*) { triggerSelected(false); });
    m_textSearchDebounceTimer = new QTimer(this);
    m_textSearchDebounceTimer->setSingleShot(true);
    m_textSearchDebounceTimer->setInterval(120);
    connect(m_textSearchDebounceTimer, &QTimer::timeout, this, [this]() {
        if (!m_pendingTextQuery.isEmpty() && !m_activeWorkspaceRoot.isEmpty()) {
            launchAsyncTextSearch(m_pendingTextQuery, m_pendingTextScope, m_pendingTextMaxResults, m_pendingTextOptions);
        }
    });
    m_textSearchWatcher = new QFutureWatcher<QVector<gridlock::core::utils::TextSearchHit>>(this);
    connect(m_textSearchWatcher, &QFutureWatcherBase::finished, this, [this]() {
        if (m_inFlightTextGen != m_searchGeneration->load(std::memory_order_acquire) || !isVisible()) return;
        m_asyncTextHits = m_textSearchWatcher->result();
        m_asyncTextQuery = m_pendingTextQuery;
        m_asyncTextScope = m_pendingTextScope;
        m_asyncTextOptions = m_pendingTextOptions;
        refreshFilteredResults(TextSearchMode::None);
    });
    m_fileIndexWatcher = new QFutureWatcher<QVector<gridlock::core::utils::IndexedFile>>(this);
    connect(m_fileIndexWatcher, &QFutureWatcherBase::finished, this, [this]() {
        if (m_inFlightFileIndexGen != m_fileIndexGeneration->load(std::memory_order_acquire)) return;
        const auto files = m_fileIndexWatcher->result();
        m_indexedFilesRoot = m_inFlightFileIndexRoot;
        m_indexedRelFiles.clear();
        m_indexedRelFiles.reserve(files.size());
        QSet<QString> existingPaths;
        for (const auto& item : m_allItems) {
            if (item.category == Category::File && !item.filePath.isEmpty()) existingPaths.insert(item.filePath);
        }
        const QPointer<MainWindow> mw = m_boundMainWindow;
        for (const auto& f : files) {
            m_indexedRelFiles.append(f.relPath);
            const QString abs = f.absPath;
            if (existingPaths.contains(abs)) continue;
            existingPaths.insert(abs);
            m_allItems.append(PaletteItem{Category::File, f.relPath, abs, f.badge,
                                          [mw, abs]() { if (mw) openFileInMainWindow(mw, abs, 1, false); },
                                          abs, 1, m_inFlightRecentFileSet.contains(QFileInfo(abs).absoluteFilePath()),
                                          [mw, abs]() { if (mw) openFileInMainWindow(mw, abs, 1, true); }});
        }
        if (isVisible()) refreshFilteredResults(TextSearchMode::None);
    });
    initAsyncPreviewPipeline();
    gridlock::core::ConfigManager::instance().registerSearchPopupSizeListener(
        this, [this](const QString& preset) { applySizePreset(preset); });
    syncScopeTabButtons(m_activeScope); reloadStyle(); applySizePreset();
}

CommandPaletteDialog::~CommandPaletteDialog() {
    cancelPendingBackgroundScans();
}

void CommandPaletteDialog::cancelPendingBackgroundScans() {
    if (m_textSearchDebounceTimer) m_textSearchDebounceTimer->stop();
    if (m_previewDebounceTimer) m_previewDebounceTimer->stop();
    ++m_previewGeneration;
    m_searchGeneration->fetch_add(1, std::memory_order_acq_rel);
    m_fileIndexGeneration->fetch_add(1, std::memory_order_acq_rel);
}

void CommandPaletteDialog::hideEvent(QHideEvent* event) {
    cancelPendingBackgroundScans();
    QDialog::hideEvent(event);
}

QToolButton* CommandPaletteDialog::scopeTabButton(Scope scope) const {
    const int idx = static_cast<int>(scope);
    return (idx >= 0 && idx < m_scopeButtons.size()) ? m_scopeButtons.at(idx) : nullptr;
}
bool CommandPaletteDialog::isCaseSensitive() const { return m_caseSensitiveBtn && m_caseSensitiveBtn->isChecked(); }
void CommandPaletteDialog::setCaseSensitive(bool enabled) {
    if (m_caseSensitiveBtn && m_caseSensitiveBtn->isChecked() != enabled) m_caseSensitiveBtn->setChecked(enabled);
}
bool CommandPaletteDialog::isWholeWord() const { return m_wholeWordBtn && m_wholeWordBtn->isChecked(); }
void CommandPaletteDialog::setWholeWord(bool enabled) {
    if (m_wholeWordBtn && m_wholeWordBtn->isChecked() != enabled) m_wholeWordBtn->setChecked(enabled);
}
bool CommandPaletteDialog::isRegexEnabled() const { return m_regexBtn && m_regexBtn->isChecked(); }
void CommandPaletteDialog::setRegexEnabled(bool enabled) {
    if (m_regexBtn && m_regexBtn->isChecked() != enabled) m_regexBtn->setChecked(enabled);
}
gridlock::core::utils::SearchMatchOptions CommandPaletteDialog::matchOptions() const {
    return {isCaseSensitive(), isWholeWord(), isRegexEnabled()};
}
void CommandPaletteDialog::setActiveScope(Scope scope) {
    m_activeScope = scope; syncScopeTabButtons(scope);
    if (m_inputEdit && !m_inputEdit->text().isEmpty()) {
        const char16_t c0 = m_inputEdit->text().at(0).unicode();
        if (c0 == u'>' || c0 == u'@' || c0 == u'#' || c0 == u'/') {
            m_inputEdit->blockSignals(true); m_inputEdit->setText(m_inputEdit->text().mid(1).trimmed()); m_inputEdit->blockSignals(false);
        }
    }
    refreshFilteredResults();
}
void CommandPaletteDialog::cycleScope(int delta) {
    int next = (static_cast<int>(m_activeScope) + delta) % 6;
    setActiveScope(static_cast<Scope>(next < 0 ? next + 6 : next));
}

void CommandPaletteDialog::setItems(const QVector<PaletteItem>& items) { m_allItems = items; refreshFilteredResults(); }
void CommandPaletteDialog::addItem(const PaletteItem& item) { m_allItems.append(item); refreshFilteredResults(); }
void CommandPaletteDialog::clearItems() {
    m_allItems.clear(); m_filteredItems.clear(); m_filteredMatchIndices.clear();
    if (m_resultsList) m_resultsList->clear();
    if (m_countLabel) m_countLabel->setText(QStringLiteral("0 matches"));
}
void CommandPaletteDialog::setFilterText(const QString& text) {
    if (!m_inputEdit) return;
    if (m_inputEdit->text() == text) refreshFilteredResults(); else m_inputEdit->setText(text);
}
QString CommandPaletteDialog::filterText() const { return m_inputEdit ? m_inputEdit->text() : QString(); }

void CommandPaletteDialog::openWithScope(Scope scope, const QString& initialQuery) {
    m_activeScope = scope; syncScopeTabButtons(scope); reloadStyle();
    if (m_inputEdit) { m_inputEdit->blockSignals(true); m_inputEdit->setText(initialQuery); m_inputEdit->blockSignals(false); }
    positionOverlayNearTopCenter(); show(); raise(); activateWindow();
    refreshFilteredResults(initialQuery.trimmed().isEmpty() ? TextSearchMode::Deferred : TextSearchMode::Immediate);
    if (m_inputEdit) { m_inputEdit->setFocus(Qt::ShortcutFocusReason); m_inputEdit->setCursorPosition(m_inputEdit->text().size()); }
}
void CommandPaletteDialog::openWithPrefix(const QString& initialPrefix) {
    Scope sc = Scope::Files;
    if (initialPrefix.startsWith(QLatin1Char('>'))) sc = Scope::Actions;
    else if (initialPrefix.startsWith(QLatin1Char('@'))) sc = Scope::Symbols;
    else if (initialPrefix.startsWith(QLatin1Char('#')) || initialPrefix.startsWith(QStringLiteral("rank:"), Qt::CaseInsensitive)) sc = Scope::Ranks;
    else if (initialPrefix.startsWith(QLatin1Char('/'))) sc = Scope::Text;
    openWithScope(sc, initialPrefix);
}

int CommandPaletteDialog::resultCount() const { return m_resultsList ? m_resultsList->count() : 0; }
int CommandPaletteDialog::selectedIndex() const { return m_resultsList ? m_resultsList->currentRow() : -1; }
void CommandPaletteDialog::setSelectedIndex(int row) {
    if (m_resultsList && row >= 0 && row < m_resultsList->count()) { m_resultsList->setCurrentRow(row); m_resultsList->scrollToItem(m_resultsList->item(row)); }
}
PaletteItem CommandPaletteDialog::resultItemAt(int row) const { return (row >= 0 && row < m_filteredItems.size()) ? m_filteredItems.at(row) : PaletteItem{}; }
void CommandPaletteDialog::moveSelection(int delta) {
    const int total = resultCount();
    if (total <= 0) return;
    const int next = ((selectedIndex() < 0 ? 0 : selectedIndex()) + delta) % total;
    setSelectedIndex(next < 0 ? next + total : next);
}

bool CommandPaletteDialog::triggerSelected(bool openInSplit) {
    const int row = selectedIndex();
    if (row < 0 || row >= m_filteredItems.size()) return false;
    const PaletteItem item = m_filteredItems.at(row);
    if (item.category == Category::Action) {
        m_recentActions.removeAll(item.title); m_recentActions.prepend(item.title);
        while (m_recentActions.size() > 12) m_recentActions.removeLast();
    } else if (!item.filePath.isEmpty()) {
        m_recentFiles.removeAll(item.filePath); m_recentFiles.prepend(item.filePath);
        while (m_recentFiles.size() > 12) m_recentFiles.removeLast();
    }
    const auto cb = (openInSplit && item.splitCallback) ? item.splitCallback : item.callback;
    accept(); if (cb) cb();
    return true;
}

bool CommandPaletteDialog::eventFilter(QObject* watched, QEvent* event) {
    if (!event) return QDialog::eventFilter(watched, event);
    if (event->type() == QEvent::ChildAdded) {
        if (auto* cw = qobject_cast<QWidget*>(static_cast<QChildEvent*>(event)->child())) cw->installEventFilter(this);
    } else if (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) {
        auto* ke = static_cast<QKeyEvent*>(event);
        if (ke->key() == Qt::Key_Escape) { ke->accept(); if (isVisible()) reject(); return true; }
        if ((ke->key() == Qt::Key_Tab || ke->key() == Qt::Key_Backtab) && (ke->modifiers() & Qt::ControlModifier)) {
            ke->accept();
            if (event->type() == QEvent::KeyPress) cycleScope((ke->key() == Qt::Key_Backtab || (ke->modifiers() & Qt::ShiftModifier)) ? -1 : +1);
            return true;
        }
        if (event->type() == QEvent::KeyPress &&
            (watched == this || watched == m_inputEdit || watched == m_resultsList || (m_resultsList && watched == m_resultsList->viewport()))) {
            const int key = ke->key();
            const auto mods = ke->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);
            if (key == Qt::Key_Down || (key == Qt::Key_N && mods == Qt::ControlModifier)) { moveSelection(+1); return true; }
            if (key == Qt::Key_Up || (key == Qt::Key_P && mods == Qt::ControlModifier)) { moveSelection(-1); return true; }
            if (key == Qt::Key_PageDown || key == Qt::Key_PageUp) {
                const int total = resultCount();
                if (total > 0) {
                    const int rowH = (m_resultsList && m_resultsList->sizeHintForRow(0) > 0) ? m_resultsList->sizeHintForRow(0) : 42;
                    const int pageStep = (std::max)(1, (m_resultsList && m_resultsList->viewport()) ? (m_resultsList->viewport()->height() / rowH) : 8);
                    const int cur = (selectedIndex() < 0) ? 0 : selectedIndex();
                    setSelectedIndex(std::clamp(cur + (key == Qt::Key_PageDown ? pageStep : -pageStep), 0, total - 1));
                }
                return true;
            }
            if ((key == Qt::Key_Return || key == Qt::Key_Enter) && mods == Qt::AltModifier) { triggerOpenInFindInFiles(false); return true; }
            if (key == Qt::Key_H && mods == (Qt::ControlModifier | Qt::ShiftModifier)) { triggerOpenInFindInFiles(true); return true; }
            if (key == Qt::Key_Return || key == Qt::Key_Enter) { triggerSelected((mods & Qt::ControlModifier) != 0); return true; }
        }
    }
    return QDialog::eventFilter(watched, event);
}

void CommandPaletteDialog::keyPressEvent(QKeyEvent* event) {
    if (event && event->key() == Qt::Key_Escape) { reject(); event->accept(); return; }
    QDialog::keyPressEvent(event);
}

void CommandPaletteDialog::triggerOpenInFindInFiles(bool focusReplace) {
    QString raw = m_inputEdit ? m_inputEdit->text().trimmed() : QString();
    if (raw.startsWith(QLatin1Char('/'))) raw = raw.mid(1).trimmed();
    const gridlock::core::utils::SearchMatchOptions opts{
        .caseSensitive = isCaseSensitive(), .wholeWord = isWholeWord(), .useRegex = isRegexEnabled()};
    const auto target = focusReplace ? gridlock::core::utils::FindFocusTarget::ReplaceInput
                                     : gridlock::core::utils::FindFocusTarget::SearchInput;
    accept();
    emit openInFindInFilesRequested(raw, opts, target);
}

void CommandPaletteDialog::launchAsyncTextSearch(const QString& query, Scope effectiveScope, int maxResults,
                                                 const gridlock::core::utils::SearchMatchOptions& options) {
    if (!m_textSearchWatcher || m_activeWorkspaceRoot.isEmpty() || query.trimmed().isEmpty()) return;
    const uint64_t gen = m_searchGeneration->fetch_add(1, std::memory_order_acq_rel) + 1;
    m_inFlightTextGen = gen;
    m_pendingTextQuery = query;
    m_pendingTextScope = effectiveScope;
    m_pendingTextMaxResults = maxResults;
    m_pendingTextOptions = options;
    const QString wsRoot = m_activeWorkspaceRoot;
    const QStringList cachedFiles = (m_indexedFilesRoot == wsRoot) ? m_indexedRelFiles : QStringList{};
    auto genPtr = m_searchGeneration;
    m_textSearchWatcher->setFuture(QtConcurrent::run([wsRoot, cachedFiles, query, maxResults, genPtr, gen, options]() {
        return gridlock::core::utils::SearchEverywhereEngine::searchWorkspaceTextStateless(
            wsRoot, cachedFiles, query, maxResults, genPtr.get(), gen, options);
    }));
    if (m_filteredItems.isEmpty() && m_countLabel) m_countLabel->setText(tr("Searching..."));
    if (m_resultsList && m_resultsList->viewport()) m_resultsList->viewport()->update();
}

void CommandPaletteDialog::refreshFilteredResults(TextSearchMode textSearchMode) {
    const bool scheduleTextSearch = (textSearchMode != TextSearchMode::None);
    const bool immediateTextSearch = (textSearchMode == TextSearchMode::Immediate);
    if (!m_resultsList) return;
    QString trimmedLeft = m_inputEdit ? m_inputEdit->text() : QString();
    while (!trimmedLeft.isEmpty() && trimmedLeft.at(0).isSpace()) trimmedLeft.remove(0, 1);
    Scope effectiveScope = m_activeScope; bool forceThemeOnly = false; QString query = trimmedLeft.trimmed();
    if (trimmedLeft.startsWith(QLatin1Char('>'))) { effectiveScope = Scope::Actions; query = trimmedLeft.mid(1).trimmed(); }
    else if (trimmedLeft.startsWith(QLatin1Char('@'))) { effectiveScope = Scope::Symbols; query = trimmedLeft.mid(1).trimmed(); }
    else if (trimmedLeft.startsWith(QLatin1Char('#'))) { effectiveScope = Scope::Ranks; query = trimmedLeft.mid(1).trimmed(); }
    else if (trimmedLeft.startsWith(QStringLiteral("rank:"), Qt::CaseInsensitive)) { effectiveScope = Scope::Ranks; query = trimmedLeft.mid(5).trimmed(); }
    else if (trimmedLeft.startsWith(QLatin1Char('/'))) { effectiveScope = Scope::Text; query = trimmedLeft.mid(1).trimmed(); }
    else if (trimmedLeft.startsWith(QStringLiteral("theme:"), Qt::CaseInsensitive)) { forceThemeOnly = true; query = trimmedLeft.mid(6).trimmed(); }

    syncScopeTabButtons(effectiveScope);
    static const QStringList kPills = {QStringLiteral("ALL"), QStringLiteral("FILES"), QStringLiteral("SYMBOLS (@)"), QStringLiteral("TEXT (/)"), QStringLiteral("ACTIONS (>)"), QStringLiteral("MPI RANKS (#)")};
    static const QStringList kHeaders = {QStringLiteral("All Workspace Items"), QStringLiteral("Workspace Files"), QStringLiteral("Workspace & ELF Symbols"), QStringLiteral("Workspace Text Matches"), QStringLiteral("Commands & Actions"), QStringLiteral("MPI Process Ranks")};
    if (m_modePillLabel) {
        m_modePillLabel->setText(forceThemeOnly ? QStringLiteral("THEMES") : kPills.value(static_cast<int>(effectiveScope)));
        m_modePillLabel->setMinimumWidth(
            (std::max)(54, m_modePillLabel->fontMetrics().horizontalAdvance(m_modePillLabel->text()) + 22));
    }
    if (m_resultsHeaderLabel) {
        m_resultsHeaderLabel->setText(forceThemeOnly ? tr("Workstation Themes") : kHeaders.value(static_cast<int>(effectiveScope)));
    }
    if (m_openInFindDockBtn) {
        m_openInFindDockBtn->setVisible(!forceThemeOnly && effectiveScope == Scope::Text);
    }

    const auto opts = matchOptions();
    const SearchQueryMatcher matcher = buildSearchQueryMatcher(query, opts);
    if (!matcher.valid) {
        setInvalidRegexState(matcher.errorString);
        if (m_textSearchDebounceTimer) m_textSearchDebounceTimer->stop();
        m_searchGeneration->fetch_add(1, std::memory_order_acq_rel);
        m_asyncTextQuery.clear();
        m_asyncTextHits.clear();
        m_filteredItems.clear();
        m_filteredMatchIndices.clear();
        m_resultsList->clear();
        if (m_countLabel) m_countLabel->setText(tr("0 matches"));
        updatePreviewForRow(-1);
        return;
    }
    setInvalidRegexState(QString());

    auto matchesScope = [&](Category cat) -> bool {
        if (forceThemeOnly) return cat == Category::Theme;
        switch (effectiveScope) {
            case Scope::All: return true; case Scope::Files: return cat == Category::File;
            case Scope::Symbols: return cat == Category::Symbol; case Scope::Text: return cat == Category::Text;
            case Scope::Actions: return cat == Category::Action; case Scope::Ranks: return cat == Category::Rank;
        }
        return true;
    };

    QVector<ScoredEntry> scored; scored.reserve(m_allItems.size() + 64);
    for (int idx = 0; idx < m_allItems.size(); ++idx) {
        const PaletteItem& item = m_allItems.at(idx);
        if (!matchesScope(item.category)) continue;
        if (query.isEmpty()) {
            const int base = item.isRecent ? 900 : (item.category == Category::File ? 500 : (item.category == Category::Action ? 400 : 300));
            scored.append(ScoredEntry{idx, base, {}, {}, false}); continue;
        }
        QVector<int> matched; int sc = matcher.match(item.title, &matched);
        if (sc < 0 && !item.subtitle.isEmpty()) { const int subSc = matcher.match(item.subtitle, nullptr); if (subSc >= 0) sc = (std::max)(1, subSc - 20); }
        if (sc >= 0) scored.append(ScoredEntry{idx, sc + (item.isRecent ? 25 : 0), matched, {}, false});
    }

    const bool wantsTextSearch = !forceThemeOnly && !m_activeWorkspaceRoot.isEmpty() &&
                                 ((effectiveScope == Scope::Text && !query.isEmpty()) || (effectiveScope == Scope::All && query.size() >= 2));
    if (wantsTextSearch) {
        if (m_asyncTextQuery == query && m_asyncTextScope == effectiveScope && m_asyncTextOptions == opts) {
            const QPointer<MainWindow> mw = m_boundMainWindow;
            for (const auto& h : m_asyncTextHits) {
                QVector<int> mIdx; const int sc = (std::max)(60, matcher.match(h.linePreview, &mIdx));
                const QString abs = h.absPath; const int ln = h.lineNumber;
                PaletteItem ti = {Category::Text, h.linePreview, QStringLiteral("%1:%2").arg(h.relPath).arg(ln), QStringLiteral("L%1").arg(ln),
                               [mw, abs, ln]() { if (mw) openFileInMainWindow(mw, abs, ln, false); }, abs, ln, false, [mw, abs, ln]() { if (mw) openFileInMainWindow(mw, abs, ln, true); }};
                scored.append(ScoredEntry{static_cast<int>(scored.size()), sc, mIdx, std::move(ti), true});
            }
        } else if (scheduleTextSearch) {
            m_pendingTextQuery = query;
            m_pendingTextScope = effectiveScope;
            m_pendingTextMaxResults = (effectiveScope == Scope::Text) ? 80 : 24;
            m_pendingTextOptions = opts;
            if (immediateTextSearch) {
                if (m_textSearchDebounceTimer) m_textSearchDebounceTimer->stop();
                launchAsyncTextSearch(query, effectiveScope, m_pendingTextMaxResults, opts);
            } else {
                m_searchGeneration->fetch_add(1, std::memory_order_acq_rel);
                if (m_textSearchDebounceTimer) m_textSearchDebounceTimer->start();
            }
        }
    } else if (scheduleTextSearch) {
        if (m_textSearchDebounceTimer) m_textSearchDebounceTimer->stop();
        m_searchGeneration->fetch_add(1, std::memory_order_acq_rel);
        m_asyncTextQuery.clear();
        m_asyncTextHits.clear();
    }
    auto titleLenOf = [this](const ScoredEntry& e) -> qsizetype {
        return e.isDynamic ? e.dynamicItem.title.size() : m_allItems.at(e.itemIndex).title.size();
    };
    const bool hasQuery = !query.isEmpty();
    std::stable_sort(scored.begin(), scored.end(), [&](const ScoredEntry& a, const ScoredEntry& b) {
        return compareScoredOrder(a.score, titleLenOf(a), a.isDynamic, a.itemIndex,
                                  b.score, titleLenOf(b), b.isDynamic, b.itemIndex, hasQuery);
    });

    m_filteredItems.clear(); m_filteredMatchIndices.clear(); m_resultsList->clear();
    QString wsPrefix = QDir::cleanPath(m_activeWorkspaceRoot);
    if (!wsPrefix.isEmpty() && !wsPrefix.endsWith(QLatin1Char('/'))) wsPrefix.append(QLatin1Char('/'));
    const int maxVisible = (std::min)(static_cast<int>(scored.size()), 250);
    for (int i = 0; i < maxVisible; ++i) {
        const ScoredEntry& se = scored.at(i);
        const PaletteItem item = se.isDynamic ? se.dynamicItem : m_allItems.at(se.itemIndex);
        m_filteredItems.append(item); m_filteredMatchIndices.append(se.matchedIndices);
        QString displaySub = item.subtitle;
        if (!wsPrefix.isEmpty() && displaySub.startsWith(wsPrefix)) displaySub = displaySub.mid(wsPrefix.size());
        auto* li = new QListWidgetItem(item.title, m_resultsList);
        li->setToolTip(item.subtitle.isEmpty() ? item.title : item.subtitle);
        li->setData(Qt::UserRole, item.title); li->setData(Qt::UserRole + 1, displaySub);
        li->setData(Qt::UserRole + 2, item.isRecent && query.isEmpty() ? QStringLiteral("Recent") : item.badge);
        li->setData(Qt::UserRole + 3, static_cast<int>(item.category));
        QVariantList matchVars; for (int pos : se.matchedIndices) matchVars.append(pos);
        li->setData(Qt::UserRole + 4, matchVars);
    }
    if (m_countLabel) {
        if (m_filteredItems.isEmpty() && isTextSearchActive()) m_countLabel->setText(tr("Searching..."));
        else m_countLabel->setText(QStringLiteral("%1 %2").arg(m_filteredItems.size()).arg(m_filteredItems.size() == 1 ? QStringLiteral("match") : QStringLiteral("matches")));
    }
    if (m_resultsList->count() > 0) m_resultsList->setCurrentRow(0);
    else { updatePreviewForRow(-1); if (m_resultsList->viewport()) m_resultsList->viewport()->update(); }
}

void CommandPaletteDialog::populateFromMainWindow(MainWindow* mainWindow) {
    if (!mainWindow) return;
    m_boundMainWindow = mainWindow;
    QVector<PaletteItem> catalog; catalog.reserve(512);
    QSet<QString> recentActSet(m_recentActions.begin(), m_recentActions.end());
    if (recentActSet.isEmpty()) { recentActSet.insert(QStringLiteral("File: New Project...")); recentActSet.insert(QStringLiteral("Debug: Run / Launch Target")); recentActSet.insert(QStringLiteral("Debug: Attach to Process...")); }
    QSet<QString> seenActions;
    auto regAct = [&](const QString& title, const QString& sub, const QString& badge, std::function<void()> cb) {
        if (!title.isEmpty() && !seenActions.contains(title)) { seenActions.insert(title); catalog.append(PaletteItem{Category::Action, title, sub, badge, std::move(cb), {}, 1, recentActSet.contains(title), {}}); }
    };
    if (QMenuBar* mb = mainWindow->menuBar()) {
        auto cleanLabel = [](QString s) { return s.remove(QLatin1Char('&')).trimmed(); };
        std::function<void(QMenu*, const QString&)> walk = [&](QMenu* menu, const QString& pfx) {
            if (!menu) return;
            for (QAction* act : menu->actions()) {
                if (!act || act->isSeparator() || !act->isVisible()) continue;
                const QString t = cleanLabel(act->text());
                if (t.isEmpty() || t.startsWith(QStringLiteral("(No "))) continue;
                if (QMenu* sub = act->menu()) { walk(sub, pfx + QStringLiteral(" -> ") + t); continue; }
                const QString tip = act->toolTip().trimmed();
                const QPointer<QAction> actGuard(act);
                regAct(QStringLiteral("%1: %2").arg(pfx.section(QStringLiteral(" -> "), -1), t), (!tip.isEmpty() && tip != t) ? tip : (QStringLiteral("Menu -> ") + pfx),
                       act->shortcut().toString(QKeySequence::NativeText), [actGuard]() { if (actGuard) actGuard->trigger(); });
            }
        };
        for (QAction* top : mb->actions()) if (top && top->menu()) walk(top->menu(), cleanLabel(top->menu()->title()));
    }
    const QPointer<MainWindow> mw(mainWindow);
    const QString sd = mainWindow->isAllRanksExecutionScope() ? QStringLiteral("All Ranks") : QStringLiteral("Rank %1").arg(mainWindow->activeSteppingRank());
    struct ActSpec { QString title; QString sub; QString badge; std::function<void()> cb; };
    for (const auto& a : {ActSpec{QStringLiteral("Debug: Attach to Process..."), QStringLiteral("Attach GDB or LLDB-DAP to running /proc PIDs"), QStringLiteral("Ctrl+Alt+P"), [mw]() { if (mw) mw->attachToProcessWorkflow(); }},
                          ActSpec{QStringLiteral("Debug: Run / Launch Target"), QStringLiteral("Compile and start configured MPI session"), QStringLiteral("F5"), [mw]() { if (mw) mw->startTargetWorkflow(); }},
                          ActSpec{QStringLiteral("Debug: Run without Debugger"), QStringLiteral("Execute active target directly without GDB/DAP"), QStringLiteral("Ctrl+F5"), [mw]() { if (mw) mw->runTargetWithoutDebuggerWorkflow(); }},
                          ActSpec{QStringLiteral("Project: Run / Debug Configurations..."), QStringLiteral("Manage named launch configurations and environment variables"), QString(), [mw]() { if (mw) mw->openLaunchConfigurationsDialog(); }},
                          ActSpec{QStringLiteral("Debug: Continue Execution"), QStringLiteral("Resume execution on %1").arg(sd), QStringLiteral("F5"), [mw]() { if (mw) mw->continueExecutionWorkflow(); }},
                          ActSpec{QStringLiteral("Debug: Step Over"), QStringLiteral("Step over source line on %1").arg(sd), QStringLiteral("F10"), [mw]() { if (mw) mw->stepOverWorkflow(); }},
                          ActSpec{QStringLiteral("Debug: Step Into"), QStringLiteral("Step into called function on %1").arg(sd), QStringLiteral("F11"), [mw]() { if (mw) mw->stepIntoWorkflow(); }},
                          ActSpec{QStringLiteral("Debug: Step Out"), QStringLiteral("Finish stack frame on %1").arg(sd), QStringLiteral("Shift+F11"), [mw]() { if (mw) mw->stepOutWorkflow(); }},
                          ActSpec{QStringLiteral("Debug: Step Instruction"), QStringLiteral("Single-step one machine instruction"), QStringLiteral("Alt+S"), [mw]() { if (mw) mw->stepInstructionWorkflow(); }},
                          ActSpec{QStringLiteral("Debug: Step Over Instruction (nexti)"), QStringLiteral("Step over one machine instruction"), QStringLiteral("Ctrl+Shift+F10"), [mw]() { if (mw) mw->nextInstructionWorkflow(); }},
                          ActSpec{QStringLiteral("Debug: Run to Cursor"), QStringLiteral("Execute until active source/disassembly line"), QStringLiteral("Ctrl+F10"), [mw]() { if (mw) mw->runToCursorWorkflow(); }},
                          ActSpec{QStringLiteral("Debug: Pause All Ranks"), QStringLiteral("Interrupt all MPI ranks immediately"), QStringLiteral("F6"), [mw]() { if (mw) mw->pauseAllRanksWorkflow(); }},
                          ActSpec{QStringLiteral("Debug: Stop Debugging Session"), QStringLiteral("Terminate all active MPI ranks"), QStringLiteral("Shift+F5"), [mw]() { if (mw) mw->stopTargetWorkflow(); }},
                          ActSpec{QStringLiteral("View: Switch to Source Perspective"), QStringLiteral("Full-width source editor workspace"), QStringLiteral("Alt+1"), [mw]() { if (mw) mw->setWorkspacePerspective(QStringLiteral("Source")); }},
                          ActSpec{QStringLiteral("View: Switch to Debug Perspective"), QStringLiteral("Source editor + Variables + Call Stack"), QStringLiteral("Alt+2"), [mw]() { if (mw) mw->setWorkspacePerspective(QStringLiteral("Debug")); }},
                          ActSpec{QStringLiteral("View: Switch to Binary Perspective"), QStringLiteral("CFG disassembly, decompiler, registers, memory"), QStringLiteral("Alt+3"), [mw]() { if (mw) mw->setWorkspacePerspective(QStringLiteral("Binary")); }},
                          ActSpec{QStringLiteral("View: Toggle Disassembly Split"), QStringLiteral("Show or hide side-by-side Source and Disassembly split"), QStringLiteral("Ctrl+Alt+D"), [mw]() { if (mw) mw->toggleDisassemblySplit(); }},
                          ActSpec{QStringLiteral("Edit: Revert All Binary Patches"), QStringLiteral("Restore all patched disassembly instructions to original machine code"), QString(), [mw]() { if (mw) mw->revertAllBinaryPatches(); }},
                          ActSpec{QStringLiteral("Edit: Find in Files..."), QStringLiteral("Search across workspace files with include/exclude globs"), QStringLiteral("Ctrl+Shift+F"), [mw]() { if (mw) mw->openFindInFilesDock(false); }},
                          ActSpec{QStringLiteral("Edit: Replace in Files..."), QStringLiteral("Search and replace across workspace files atomically"), QStringLiteral("Ctrl+Shift+H"), [mw]() { if (mw) mw->openFindInFilesDock(true); }},
                          ActSpec{QStringLiteral("Programmer's Calculator"), QStringLiteral("Hex / Dec / Oct / Bin calculator & 64-bit grid"), QStringLiteral("Ctrl+Alt+C"), [mw]() { if (mw) mw->openProgrammerCalculator(); }},
                          ActSpec{QStringLiteral("Struct Layout & Cache-Line Inspector..."), QStringLiteral("Inspect DWARF struct offsets, padding holes, and 64-byte cache lines"), QString(), [mw]() { if (mw) mw->openStructLayoutInspector(); }},
                          ActSpec{QStringLiteral("OpenMP Logical Region & Barrier Inspector"), QStringLiteral("Inspect OpenMP teams, thread IDs, barrier waits, and omp task backtraces"), QString(), [mw]() { if (mw) mw->openOpenMpInspector(); }},
                          ActSpec{QStringLiteral("Debug: Create Event Point..."), QStringLiteral("Open universal Create Event Point dialog for breakpoints, watchpoints, catchpoints, tracepoints, and MPI events"), QString(), [mw]() { if (mw) mw->openCreateEventPointDialog(); }},
                          ActSpec{QStringLiteral("View: Execution Control Center"), QStringLiteral("Open Unified Execution Control Center dock"), QStringLiteral("Ctrl+Shift+B"), [mw]() { if (mw) mw->openExecutionControlCenter(); }},
                          ActSpec{QStringLiteral("Signals & Catchpoints..."), QStringLiteral("Configure POSIX signals and C++/syscall catchpoints"), QStringLiteral("Ctrl+Alt+S"), [mw]() { if (mw) mw->openSignalsAndCatchpoints(); }},
                          ActSpec{QStringLiteral("Process Checkpoints..."), QStringLiteral("Create/restore copy-on-write fork checkpoints"), QStringLiteral("Ctrl+Alt+K"), [mw]() { if (mw) mw->openProcessCheckpoints(); }},
                          ActSpec{QStringLiteral("Editor: Fold Block"), QStringLiteral("Collapse enclosing C/C++ or Fortran code block"), QStringLiteral("Ctrl+Shift+["), [mw]() { if (auto* sv = mw ? mw->sourceCodeView() : nullptr) sv->foldBlockAtLine(sv->currentLineNumber()); }},
                          ActSpec{QStringLiteral("Editor: Unfold Block"), QStringLiteral("Expand collapsed C/C++ or Fortran code block"), QStringLiteral("Ctrl+Shift+]"), [mw]() { if (auto* sv = mw ? mw->sourceCodeView() : nullptr) sv->unfoldBlockAtLine(sv->currentLineNumber()); }},
                          ActSpec{QStringLiteral("Editor: Fold All"), QStringLiteral("Collapse all foldable code blocks in the active editor"), QStringLiteral("Ctrl+K, Ctrl+0"), [mw]() { if (auto* sv = mw ? mw->sourceCodeView() : nullptr) sv->foldAll(); }},
                          ActSpec{QStringLiteral("Editor: Unfold All"), QStringLiteral("Expand all collapsed code blocks in the active editor"), QStringLiteral("Ctrl+K, Ctrl+J"), [mw]() { if (auto* sv = mw ? mw->sourceCodeView() : nullptr) sv->unfoldAll(); }},
                          ActSpec{QStringLiteral("Tools: UI Control Showcase"), QStringLiteral("Inspect workstation checkboxes, radio buttons, inputs, and themes"), QString(), [mw]() { if (mw) mw->openUiControlShowcase(); }}}) regAct(a.title, a.sub, a.badge, a.cb);

    if (auto* pm = mainWindow->pluginManager(); pm && pm->hostBridge()) {
        const QPointer<gridlock::core::plugins::PluginHostBridge> bridgeGuard(pm->hostBridge());
        for (const auto& cmd : bridgeGuard->commandRegistry()->commands()) {
            if (cmd.hiddenFromMenu) continue;
            const QString hint = bridgeGuard->keymapEngine()->shortcutHintForCommand(cmd.commandId);
            const QString label = QStringLiteral("%1 (%2)").arg(cmd.title, cmd.commandId);
            const QString sub = cmd.description.isEmpty()
                                    ? QStringLiteral("Plugin Command [%1]").arg(cmd.commandId)
                                    : QStringLiteral("%1 [%2]").arg(cmd.description, cmd.commandId);
            regAct(label, sub, hint, [bridgeGuard, cmdId = cmd.commandId]() {
                if (bridgeGuard) (void)bridgeGuard->commandRegistry()->executeCommand(cmdId);
            });
        }
    }

    m_activeWorkspaceRoot = gridlock::core::utils::SearchEverywhereEngine::resolveWorkspaceRoot(
        mainWindow->activeWorkspaceDirectory(), mainWindow->projectExplorerWidget() ? mainWindow->projectExplorerWidget()->rootPath() : QString());
    QSet<QString> recentFileSet(m_recentFiles.begin(), m_recentFiles.end());
    if (auto* etm = mainWindow->editorTabManager()) for (SourceCodeView* v : etm->openViews()) if (v && !v->currentFile().isEmpty()) recentFileSet.insert(QFileInfo(v->currentFile()).absoluteFilePath());
    if (!mainWindow->activeTargetSourcePath().isEmpty()) recentFileSet.insert(QFileInfo(mainWindow->activeTargetSourcePath()).absoluteFilePath());
    for (const QString& rs : gridlock::core::ConfigManager::instance().recentSessions()) if (QFileInfo(rs).isFile()) recentFileSet.insert(QFileInfo(rs).absoluteFilePath());

    // Seed already-open/recent files synchronously for instant display, then scan workspace tree asynchronously off the GUI thread.
    if (m_indexedFilesRoot == m_activeWorkspaceRoot && !m_indexedRelFiles.isEmpty()) {
        for (const auto& f : gridlock::core::utils::SearchEverywhereEngine::discoverPrioritizedFilesFromList(m_activeWorkspaceRoot, m_indexedRelFiles)) {
            const QString abs = f.absPath;
            catalog.append(PaletteItem{Category::File, f.relPath, abs, f.badge, [mw, abs]() { if (mw) openFileInMainWindow(mw.data(), abs, 1, false); },
                                       abs, 1, recentFileSet.contains(QFileInfo(abs).absoluteFilePath()), [mw, abs]() { if (mw) openFileInMainWindow(mw.data(), abs, 1, true); }});
        }
    } else if (!m_activeWorkspaceRoot.isEmpty() && m_fileIndexWatcher) {
        const QDir wsDir(m_activeWorkspaceRoot);
        for (const QString& rf : recentFileSet) {
            if (!QFileInfo::exists(rf)) continue;
            const QString rel = wsDir.relativeFilePath(rf);
            catalog.append(PaletteItem{Category::File, rel.isEmpty() ? QFileInfo(rf).fileName() : rel, rf, QStringLiteral("Recent"),
                                       [mw, rf]() { if (mw) openFileInMainWindow(mw.data(), rf, 1, false); },
                                       rf, 1, true, [mw, rf]() { if (mw) openFileInMainWindow(mw.data(), rf, 1, true); }});
        }
        const uint64_t idxGen = m_fileIndexGeneration->fetch_add(1, std::memory_order_acq_rel) + 1;
        m_inFlightFileIndexGen = idxGen;
        m_inFlightFileIndexRoot = m_activeWorkspaceRoot;
        m_inFlightRecentFileSet = recentFileSet;
        const QString wsRootCopy = m_activeWorkspaceRoot;
        auto genPtr = m_fileIndexGeneration;
        m_fileIndexWatcher->setFuture(QtConcurrent::run([wsRootCopy, genPtr, idxGen]() {
            return gridlock::core::utils::SearchEverywhereEngine::discoverPrioritizedFilesCancellable(
                wsRootCopy, genPtr.get(), idxGen);
        }));
    }
    const QPointer<SourceCodeView> svGuard(mainWindow->sourceCodeView());
    const QString activeFile = (svGuard && !svGuard->currentFile().isEmpty()) ? svGuard->currentFile() : mainWindow->activeTargetSourcePath();
    QSet<QString> seenAstSymbols;
    if (svGuard) {
        const auto astSyms = gridlock::services::editor::TreeSitterService::extractSymbols(
            svGuard->bufferEngine().piece_table());
        const QString fileLabel = activeFile.isEmpty() ? QStringLiteral("<buffer>") : QFileInfo(activeFile).fileName();
        for (const auto& sym : astSyms) {
            const int ln = static_cast<int>(sym.line) + 1;
            const QString symName = QString::fromStdString(sym.name);
            QString kindTag = QStringLiteral("Function");
            if (sym.kind == gridlock::services::editor::AstSymbolKind::Namespace) kindTag = QStringLiteral("Namespace");
            else if (sym.kind == gridlock::services::editor::AstSymbolKind::Class) kindTag = QStringLiteral("Class");
            else if (sym.kind == gridlock::services::editor::AstSymbolKind::Struct) kindTag = QStringLiteral("Struct");
            else if (sym.kind == gridlock::services::editor::AstSymbolKind::Method) kindTag = QStringLiteral("Method");
            seenAstSymbols.insert(QStringLiteral("%1:%2").arg(symName).arg(ln));
            catalog.append(PaletteItem{Category::Symbol, symName, QStringLiteral("%1:%2").arg(fileLabel).arg(ln), kindTag,
                                       [svGuard, ln]() { if (svGuard) { svGuard->goToLine(ln); svGuard->setFocus(); } },
                                       activeFile, ln, false,
                                       [mw, activeFile, ln]() { if (mw && !activeFile.isEmpty()) openFileInMainWindow(mw.data(), activeFile, ln, true); }});
        }
    }
    for (const auto& sym : m_engine.collectSymbols(m_activeWorkspaceRoot, activeFile, svGuard ? svGuard->toPlainText() : QString())) {
        const QString abs = sym.absPath; const int ln = sym.lineNumber;
        if (abs == activeFile && seenAstSymbols.contains(QStringLiteral("%1:%2").arg(sym.name).arg(ln))) continue;
        catalog.append(PaletteItem{Category::Symbol, sym.name, QStringLiteral("%1:%2").arg(sym.relPath).arg(ln), sym.kind,
                                   [mw, abs, ln]() { if (mw) openFileInMainWindow(mw.data(), abs, ln, false); }, abs, ln, false, [mw, abs, ln]() { if (mw) openFileInMainWindow(mw.data(), abs, ln, true); }});
    }
    if (auto* elf = mainWindow->elfInspector(); elf && elf->isValid()) {
        for (const auto& sym : elf->symbols()) {
            if (sym.name.isEmpty() || sym.address == 0ULL) continue;
            const QString addr = QStringLiteral("0x%1").arg(sym.address, 8, 16, QLatin1Char('0'));
            catalog.append(PaletteItem{Category::Symbol, sym.name, QStringLiteral("ELF Symbol @ %1").arg(addr), sym.isFunction ? QStringLiteral("FUNC") : QStringLiteral("OBJ"), [mw, addr]() { if (mw) mw->seekToAddressOrExpression(addr); }});
        }
    }
    const int rankCount = std::clamp((std::max)(mainWindow->configuredRankCount(), mainWindow->serverRackView() ? mainWindow->serverRackView()->rankNodeCount() : 1), 1, 64);
    const auto& states = mainWindow->latestRankStates();
    for (int r = 0; r < rankCount; ++r) {
        QString st = QStringLiteral("IDLE");
        if (auto it = states.find(r); it != states.end() && !it->second.isUnknown()) st = it->second.displayStateName();
        catalog.append(PaletteItem{Category::Rank, QStringLiteral("Rank %1").arg(r), QStringLiteral("Focus MPI Rank %1 (%2)").arg(r).arg(st),
                                   (r == mainWindow->focusedRank()) ? QStringLiteral("%1 [FOCUSED]").arg(st) : st,
                                   [mw, r]() { if (!mw) return; if (auto* rack = mw->serverRackView()) rack->selectRank(r); mw->onRankSelected(r); }});
    }
    auto& tm = gridlock::core::ThemeManager::instance();
    for (const QString& tid : tm.availableThemes()) {
        const QString dn = gridlock::core::ThemeManager::themeDisplayName(tid); const auto pal = gridlock::core::ThemeManager::paletteForTheme(tid);
        catalog.append(PaletteItem{Category::Theme, QStringLiteral("Theme: %1").arg(dn), QStringLiteral("Switch workstation palette to %1").arg(dn),
                                   (tid == tm.activeThemeId()) ? QStringLiteral("Active") : (pal.isDark ? QStringLiteral("Dark") : QStringLiteral("Light")),
                                   [mw, tid]() { gridlock::core::ThemeManager::instance().applyTheme(tid); if (mw) mw->propagateThemeToAllWidgets(); }});
    }
    setItems(catalog);
}
}  // namespace gridlock::ui
