/**
 * @file CommandPaletteDialog.cpp
 * @brief Multi-scope Search Everywhere and fuzzy Command Palette overlay UI, lifecycle, and keyboard/event handling.
 */

#include "CommandPaletteDialog.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QChildEvent>
#include <QFileInfo>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QKeySequence>
#include <QListWidgetItem>
#include <QPointer>
#include <QSet>
#include <QShortcut>
#include <QVBoxLayout>

#include <algorithm>

#include "../../mainwindow/MainWindow.hpp"
#include "../../widgets/EmptyStateItemView.hpp"

namespace gridlock::ui {

namespace detail {
void openFileInMainWindow(MainWindow* mw, const QString& absPath, int lineOneBased, bool split);
}  // namespace detail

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
    QFont mono = gridlock::core::ThemeManager::codeFont();
    mono.setStyleHint(QFont::Monospace);
    m_previewEdit->setFont(mono);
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
                                          [mw, abs]() { if (mw) detail::openFileInMainWindow(mw, abs, 1, false); },
                                          abs, 1, m_inFlightRecentFileSet.contains(QFileInfo(abs).absoluteFilePath()),
                                          [mw, abs]() { if (mw) detail::openFileInMainWindow(mw, abs, 1, true); }});
        }
        if (isVisible()) refreshFilteredResults(TextSearchMode::None);
    });
    initAsyncPreviewPipeline();
    gridlock::core::ConfigManager::instance().registerSearchPopupSizeListener(
        this, [this](const QString& preset) { applySizePreset(preset); });
    syncScopeTabButtons(m_activeScope); reloadStyle(); applySizePreset();
    connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeChanged,
            this, [this](const QString&) { reloadStyle(); });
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

}  // namespace gridlock::ui
