/**
 * @file CommandPaletteCatalog.cpp
 * @brief Fuzzy scoring, async workspace text search, result filtering, and MainWindow catalog population for CommandPaletteDialog.
 */

#include "CommandPaletteDialog.hpp"
#include "CommandPaletteMatcher.hpp"
#include "../../../core/binary/ElfBinaryInspector.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ShortcutManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../../core/mpi/MpiLimits.hpp"
#include "../../../core/plugins/PluginHostBridge.hpp"
#include "../../../core/plugins/loader/PluginManager.hpp"

#include <QAction>
#include <QDir>
#include <QFileInfo>
#include <QKeySequence>
#include <QListWidgetItem>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QSet>
#include <QStatusBar>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>

#include "../../../services/editor/TreeSitterService.hpp"
#include "../../EditorTabManager.hpp"
#include "../../docks/git/GitDockWidget.hpp"
#include "../../mainwindow/MainWindow.hpp"
#include "../../views/editor/EditorRefactorController.hpp"
#include "../../views/editor/SourceCodeView.hpp"
#include "../../views/mpi/ServerRackView.hpp"
#include "../../widgets/explorer/ProjectExplorerWidget.hpp"

namespace gridlock::ui {

namespace detail {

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

}  // namespace detail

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
                               [mw, abs, ln]() { if (mw) detail::openFileInMainWindow(mw, abs, ln, false); }, abs, ln, false, [mw, abs, ln]() { if (mw) detail::openFileInMainWindow(mw, abs, ln, true); }};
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
    mainWindow->refreshVcsMenuActionStates();
    m_boundMainWindow = mainWindow;
    QVector<PaletteItem> catalog; catalog.reserve(512);
    QSet<QString> recentActSet(m_recentActions.begin(), m_recentActions.end());
    if (recentActSet.isEmpty()) { recentActSet.insert(QStringLiteral("File: New Project...")); recentActSet.insert(QStringLiteral("Debug: Run Target")); recentActSet.insert(QStringLiteral("Debug: Attach to Process...")); }
    QSet<QString> seenActions;
    QSet<QString> seenNormKeys;
    auto normTitleKey = [](const QString& title) -> QString {
        QString k = title.trimmed().toLower();
        if (k.endsWith(QStringLiteral("..."))) k.chop(3);
        return k.simplified();
    };
    auto regAct = [&](const QString& title, const QString& sub, const QString& badge, std::function<void()> cb) {
        const QString nk = normTitleKey(title);
        if (!title.isEmpty() && !seenActions.contains(title) && !seenNormKeys.contains(nk)) {
            seenActions.insert(title);
            seenNormKeys.insert(nk);
            catalog.append(PaletteItem{Category::Action, title, sub, badge, std::move(cb), {}, 1, recentActSet.contains(title), {}});
        }
    };
    const auto& shortcutMgr = gridlock::core::ShortcutManager::instance();
    auto badgeForAction = [&shortcutMgr](const QAction* act, const QString& fallbackId = QString()) -> QString {
        QKeySequence ks;
        if (act && !act->objectName().isEmpty()) {
            const QString id = (act->objectName() == QLatin1String("actionRunTarget"))
                                   ? QStringLiteral("debug.launch_session")
                                   : act->objectName();
            ks = shortcutMgr.shortcutForAction(id);
        }
        if (ks.isEmpty() && !fallbackId.isEmpty()) ks = shortcutMgr.shortcutForAction(fallbackId);
        if (ks.isEmpty() && act) ks = act->shortcut();
        return ks.toString(QKeySequence::NativeText);
    };
    if (QMenuBar* mb = mainWindow->menuBar()) {
        auto cleanLabel = [](const QString& s) {
            QString out;
            out.reserve(s.size());
            for (int i = 0; i < s.size(); ++i) {
                if (s[i] == QLatin1Char('&')) {
                    if (i + 1 < s.size() && s[i + 1] == QLatin1Char('&')) {
                        out.append(QLatin1Char('&'));
                        ++i;
                    }
                    continue;
                }
                out.append(s[i]);
            }
            return out.simplified().trimmed();
        };
        std::function<void(QMenu*, const QString&)> walk = [&](QMenu* menu, const QString& pfx) {
            if (!menu) return;
            auto registerLeafAction = [&](QAction* act) {
                if (!act || act->isSeparator() || !act->isVisible() || act->menu() != nullptr) return;
                if (act->property("gl_feature_unavailable").toBool()) return;
                const QString t = cleanLabel(act->text());
                if (t.isEmpty() || t.startsWith(QStringLiteral("(No "))) return;
                const QString tip = act->toolTip().trimmed();
                const QPointer<QAction> actGuard(act);
                regAct(QStringLiteral("%1: %2").arg(pfx.section(QStringLiteral(" -> "), -1), t),
                       (!tip.isEmpty() && tip != t) ? tip : (QStringLiteral("Menu -> ") + pfx),
                       badgeForAction(act), [actGuard]() { if (actGuard) actGuard->trigger(); });
            };
            bool hasWidgetAction = false;
            for (QAction* act : menu->actions()) {
                if (!act || act->isSeparator() || !act->isVisible()) continue;
                if (QMenu* sub = act->menu()) {
                    const QString t = cleanLabel(act->text());
                    if (!t.isEmpty() && !t.startsWith(QStringLiteral("(No "))) {
                        walk(sub, pfx + QStringLiteral(" -> ") + t);
                    }
                    continue;
                }
                if (act->inherits("QWidgetAction")) {
                    hasWidgetAction = true;
                    continue;
                }
                registerLeafAction(act);
            }
            if (hasWidgetAction) {
                for (QAction* childAct : menu->findChildren<QAction*>(QString(), Qt::FindDirectChildrenOnly)) {
                    if (childAct && !childAct->inherits("QWidgetAction")) {
                        registerLeafAction(childAct);
                    }
                }
            }
        };
        for (QAction* top : mb->actions()) if (top && top->menu()) walk(top->menu(), cleanLabel(top->menu()->title()));
    }
    for (QAction* act : mainWindow->actions()) {
        if (!act || !act->property("gl_panel_grid_action").toBool()) continue;
        const QString t = act->text().trimmed();
        if (t.isEmpty()) continue;
        const QString tip = act->toolTip().trimmed();
        const QPointer<QAction> actGuard(act);
        regAct(QStringLiteral("View: %1").arg(t),
               !tip.isEmpty() ? tip : QStringLiteral("Preferences -> Docks & Panels"),
               badgeForAction(act), [actGuard]() { if (actGuard) actGuard->trigger(); });
    }
    const QPointer<MainWindow> mw(mainWindow);
    auto badgeForId = [&shortcutMgr](const QString& id, const QString& fallback = QString()) -> QString {
        const QKeySequence ks = shortcutMgr.shortcutForAction(id);
        return !ks.isEmpty() ? ks.toString(QKeySequence::NativeText) : fallback;
    };
    struct ActSpec { QString title; QString sub; QString badge; std::function<void()> cb; };
    for (const auto& a : {ActSpec{QStringLiteral("View: Switch to Source Perspective"), QStringLiteral("Full-width source editor workspace"), badgeForId(QStringLiteral("view.perspective_source"), QStringLiteral("Alt+1")), [mw]() { if (mw) mw->setWorkspacePerspective(QStringLiteral("Source")); }},
                          ActSpec{QStringLiteral("View: Switch to Debug Perspective"), QStringLiteral("Source editor + Variables + Call Stack"), badgeForId(QStringLiteral("view.perspective_debug"), QStringLiteral("Alt+2")), [mw]() { if (mw) mw->setWorkspacePerspective(QStringLiteral("Debug")); }},
                          ActSpec{QStringLiteral("View: Switch to Binary Perspective"), QStringLiteral("CFG disassembly, decompiler, registers, memory"), badgeForId(QStringLiteral("view.perspective_binary"), QStringLiteral("Alt+3")), [mw]() { if (mw) mw->setWorkspacePerspective(QStringLiteral("Binary")); }},
                          ActSpec{QStringLiteral("View: Toggle ZEN Editing Mode"), QStringLiteral("Hide docks, toolbars, menu bar, and status bar for distraction-free editing (Esc to restore)"), badgeForId(QStringLiteral("view.toggle_zen_mode"), QStringLiteral("Ctrl+Alt+Z")), [mw]() { if (mw) mw->toggleZenMode(); }},
                          ActSpec{QStringLiteral("Edit: Find in Files..."), QStringLiteral("Search across workspace files with include/exclude globs"), badgeForId(QStringLiteral("edit.find_in_files"), QStringLiteral("Ctrl+Shift+F")), [mw]() { if (mw) mw->openFindInFilesDock(false); }},
                          ActSpec{QStringLiteral("Edit: Replace in Files..."), QStringLiteral("Search and replace across workspace files atomically"), badgeForId(QStringLiteral("edit.replace_in_files"), QStringLiteral("Ctrl+Shift+H")), [mw]() { if (mw) mw->openFindInFilesDock(true); }},
                          ActSpec{QStringLiteral("Tools: OpenMP Logical Region & Barrier Inspector"), QStringLiteral("Inspect OpenMP teams, thread IDs, barrier waits, and omp task backtraces"), QString(), [mw]() { if (mw) mw->openOpenMpInspector(); }},
                          ActSpec{QStringLiteral("Tools: OS Threads & Locks (Deadlock & Contention)"), QStringLiteral("Inspect 1:1 OS kernel threads, mutex/condvar contention, and wait-for deadlock cycles"), QString(), [mw]() { if (mw) mw->openOsThreadsView(); }},
                          ActSpec{QStringLiteral("Tools: Toggle Pthread Contention Tracing (LD_PRELOAD)"), QStringLiteral("Enable or disable libgridlock_pthread.so LD_PRELOAD tracing for the next launch"), QString(), [mw]() { if (mw) mw->togglePthreadTracing(); }},
                          ActSpec{QStringLiteral("Debug: Create Event Point..."), QStringLiteral("Open universal Create Event Point dialog for breakpoints, watchpoints, catchpoints, tracepoints, and MPI events"), QString(), [mw]() { if (mw) mw->openCreateEventPointDialog(); }},
                          ActSpec{QStringLiteral("Quick Fix / Code Action..."), QStringLiteral("Open LSP Quick Fix, Refactor, and Source Action menu at cursor"), badgeForId(QStringLiteral("editor.quick_fix"), QStringLiteral("Alt+Enter")), [mw]() { if (auto* sv = mw ? mw->sourceCodeView() : nullptr) (void)sv->triggerCodeActionsAtCursor(); }},
                          ActSpec{QStringLiteral("Refactor..."), QStringLiteral("Open LSP Refactor actions at cursor or selection (clangd / fortls / rust-analyzer / zls / ols)"), badgeForId(QStringLiteral("editor.refactor"), QStringLiteral("Ctrl+Shift+R")), [mw]() { if (auto* sv = mw ? mw->sourceCodeView() : nullptr) (void)sv->triggerRefactorAtCursor(); }},
                          ActSpec{QStringLiteral("Editor: Trigger Signature Help"), QStringLiteral("Show function/template overload parameter hints at cursor"), badgeForId(QStringLiteral("editor.signature_help"), QStringLiteral("Ctrl+Shift+Space")), [mw]() { if (auto* sv = mw ? mw->sourceCodeView() : nullptr) (void)sv->triggerSignatureHelpAtCursor(); }},
                          ActSpec{QStringLiteral("LSP: Find References"), QStringLiteral("Find all references to the symbol at cursor across workspace files via LSP"), badgeForId(QStringLiteral("actionFindReferences"), QStringLiteral("Shift+F12")), [mw]() { if (mw) (void)mw->findReferencesAtCursor(); }},
                          ActSpec{QStringLiteral("Navigate: Show Call Hierarchy"), QStringLiteral("Explore incoming callers and outgoing callees at cursor via LSP"), badgeForId(QStringLiteral("editor.call_hierarchy"), QStringLiteral("Ctrl+Alt+H")), [mw]() { if (auto* sv = mw ? mw->sourceCodeView() : nullptr) sv->triggerCallHierarchyAtCursor(); }},
                          ActSpec{QStringLiteral("Navigate: Show Type Hierarchy"), QStringLiteral("Explore base supertypes and derived subtypes at cursor via LSP"), badgeForId(QStringLiteral("editor.type_hierarchy"), QStringLiteral("Shift+Alt+H")), [mw]() { if (auto* sv = mw ? mw->sourceCodeView() : nullptr) sv->triggerTypeHierarchyAtCursor(); }},
                          ActSpec{QStringLiteral("View: Show LSP Inlay Hints"), QStringLiteral("Toggle inline C++/Fortran deduced type and parameter name annotations"), QString(), []() { auto& c = gridlock::core::ConfigManager::instance(); c.setInlayHintsEnabled(!c.inlayHintsEnabled()); }},
                          ActSpec{QStringLiteral("View: Enable LSP Semantic Highlighting & Inactive #ifdef Dimming"), QStringLiteral("Toggle LSP semantic token modifiers and inactive #if 0 / #ifdef preprocessor dimming"), QString(), []() { auto& c = gridlock::core::ConfigManager::instance(); c.setSemanticHighlightingEnabled(!c.semanticHighlightingEnabled()); }},
                          ActSpec{QStringLiteral("Editor: Fold Block"), QStringLiteral("Collapse enclosing C/C++ or Fortran code block"), QStringLiteral("Ctrl+Shift+["), [mw]() { if (auto* sv = mw ? mw->sourceCodeView() : nullptr) sv->foldBlockAtLine(sv->currentLineNumber()); }},
                          ActSpec{QStringLiteral("Editor: Unfold Block"), QStringLiteral("Expand collapsed C/C++ or Fortran code block"), QStringLiteral("Ctrl+Shift+]"), [mw]() { if (auto* sv = mw ? mw->sourceCodeView() : nullptr) sv->unfoldBlockAtLine(sv->currentLineNumber()); }},
                          ActSpec{QStringLiteral("Editor: Fold All"), QStringLiteral("Collapse all foldable code blocks in the active editor"), QStringLiteral("Ctrl+K, Ctrl+0"), [mw]() { if (auto* sv = mw ? mw->sourceCodeView() : nullptr) sv->foldAll(); }},
                          ActSpec{QStringLiteral("Editor: Unfold All"), QStringLiteral("Expand all collapsed code blocks in the active editor"), QStringLiteral("Ctrl+K, Ctrl+J"), [mw]() { if (auto* sv = mw ? mw->sourceCodeView() : nullptr) sv->unfoldAll(); }},
                          ActSpec{QStringLiteral("Tools: UI Control Showcase"), QStringLiteral("Inspect workstation checkboxes, radio buttons, inputs, and themes"), QString(), [mw]() { if (mw) mw->openUiControlShowcase(); }},
                          ActSpec{QStringLiteral("Git: Open Panel"), QStringLiteral("Open the Git workbench dock (Changes, Stashes, Graph, Reflog, Bisect, Branches, Worktrees, Notes)"), QString(), [mw]() { if (mw) mw->openGitDock(); }},
                          ActSpec{QStringLiteral("Git: Add Note"), QStringLiteral("Open the Git Notes tab to add or edit commit notes"), QString(), [mw]() { if (mw) mw->openGitDock(GitDockWidget::TabNotes); }},
                          ActSpec{QStringLiteral("Git: Start Bisect"), QStringLiteral("Open the Git Bisect tab to start or step an interactive bisect"), QString(), [mw]() { if (mw) mw->openGitDock(GitDockWidget::TabBisect, false, true); }},
                          ActSpec{QStringLiteral("Git: Manage Worktrees"), QStringLiteral("Open the Git Worktrees, Submodules & Maintenance tab"), QString(), [mw]() { if (mw) mw->openGitDock(GitDockWidget::TabWorktrees); }},
                          ActSpec{QStringLiteral("Git: Branches, Tags & Remotes"), QStringLiteral("Open the Git Branches, Merges, Tags, Remotes, Restore, Reset & Inspection tab"), QString(), [mw]() { if (mw) mw->openGitDock(GitDockWidget::TabBranches); }},
                          ActSpec{QStringLiteral("Git: Grep Repository"), QStringLiteral("Open the Git workbench and search tracked repository files with git grep"), QString(), [mw]() { if (mw) { mw->openGitDock(GitDockWidget::TabBranches); if (auto* gd = mw->gitDockWidget()) gd->openBranchesTab(true); } }},
                          ActSpec{QStringLiteral("Git: Show Reflog"), QStringLiteral("Open the Git Reflog viewer to recover branches or checkout detached"), QString(), [mw]() { if (mw) mw->openGitDock(GitDockWidget::TabReflog, true, false); }},
                          ActSpec{QStringLiteral("Git: Init Repository..."),
                                  (mw && mw->hasActiveGitRepository())
                                      ? QStringLiteral("Disabled: A Git repository already exists in this folder.")
                                      : QStringLiteral("Initialize a new Git repository in the current folder."),
                                  QString(),
                                  [mw]() {
                                      if (!mw) return;
                                      if (mw->hasActiveGitRepository()) {
                                          if (mw->statusBar()) {
                                              mw->statusBar()->showMessage(
                                                  QObject::tr("A Git repository already exists in this folder."), 4000);
                                          }
                                          return;
                                      }
                                      mw->openGitSetupConfigDialog(0);
                                  }},
                          ActSpec{QStringLiteral("Git: Clone Repository..."), QStringLiteral("Clone a remote or local Git repository with live progress"), QString(), [mw]() { if (mw) mw->openGitSetupConfigDialog(0); }},
                          ActSpec{QStringLiteral("Git: Config, Aliases & Diagnostics..."), QStringLiteral("Inspect and edit Git config, aliases, credential helpers, help, and bugreport"), QString(), [mw]() { if (mw) mw->openGitSetupConfigDialog(1); }},
                          ActSpec{QStringLiteral("Git: Patches & Email..."), QStringLiteral("Apply patches, run git am, format-patch, request-pull, and preview git send-email"), QString(), [mw]() { if (mw) { mw->openGitDock(); if (auto* gd = mw->gitDockWidget()) gd->openPatchEmailDialog(0); } }},
                          ActSpec{QStringLiteral("Git: Plumbing Inspector"), QStringLiteral("Inspect low-level Git objects, trees, refs, ignore rules, and attributes"), QString(), [mw]() { if (mw) { mw->openGitDock(); if (auto* gd = mw->gitDockWidget()) gd->openPlumbingInspectorDialog(0, false); } }},
                          ActSpec{QStringLiteral("Git: Run Command..."), QStringLiteral("Browse all installed Git commands and run safe argument-array Git commands"), QString(), [mw]() { if (mw) { mw->openGitDock(); if (auto* gd = mw->gitDockWidget()) gd->openPlumbingInspectorDialog(1, true); } }}}) regAct(a.title, a.sub, a.badge, a.cb);

    for (const auto& entry : EditorRefactorController::commandPaletteEntries(
             [mw]() -> SourceCodeView* { return mw ? mw->sourceCodeView() : nullptr; },
             mainWindow)) {
        regAct(entry.title, entry.subtitle, entry.shortcutBadge, entry.callback);
    }

    if (auto* pm = mainWindow->pluginManager(); pm && pm->hostBridge()) {
        const QPointer<gridlock::core::plugins::PluginHostBridge> bridgeGuard(pm->hostBridge());
        for (const auto& cmd : bridgeGuard->commandRegistry()->commands()) {
            if (cmd.hiddenFromMenu || cmd.isSeparator) continue;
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
            catalog.append(PaletteItem{Category::File, f.relPath, abs, f.badge, [mw, abs]() { if (mw) detail::openFileInMainWindow(mw.data(), abs, 1, false); },
                                       abs, 1, recentFileSet.contains(QFileInfo(abs).absoluteFilePath()), [mw, abs]() { if (mw) detail::openFileInMainWindow(mw.data(), abs, 1, true); }});
        }
    } else if (!m_activeWorkspaceRoot.isEmpty() && m_fileIndexWatcher) {
        const QDir wsDir(m_activeWorkspaceRoot);
        for (const QString& rf : recentFileSet) {
            if (!QFileInfo::exists(rf)) continue;
            const QString rel = wsDir.relativeFilePath(rf);
            catalog.append(PaletteItem{Category::File, rel.isEmpty() ? QFileInfo(rf).fileName() : rel, rf, QStringLiteral("Recent"),
                                       [mw, rf]() { if (mw) detail::openFileInMainWindow(mw.data(), rf, 1, false); },
                                       rf, 1, true, [mw, rf]() { if (mw) detail::openFileInMainWindow(mw.data(), rf, 1, true); }});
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
        const QString fileLabel = activeFile.isEmpty() ? QStringLiteral("<buffer>") : QFileInfo(activeFile).fileName();
        if (svGuard->hasPluginOutlineEntries()) {
            for (const auto& entry : svGuard->pluginOutlineEntries()) {
                const uint32_t target0 = (entry.selectionLine >= entry.startLine && entry.selectionLine <= entry.endLine)
                                             ? entry.selectionLine
                                             : entry.startLine;
                const int ln = static_cast<int>(target0) + 1;
                const QString kindTag = gridlock::core::plugins::LanguageProviderRegistry::outlineKindLabel(entry.kind);
                const QString sub = entry.detail.isEmpty()
                                        ? QStringLiteral("%1:%2").arg(fileLabel).arg(ln)
                                        : QStringLiteral("%1:%2 - %3").arg(fileLabel).arg(ln).arg(entry.detail);
                seenAstSymbols.insert(QStringLiteral("%1:%2").arg(entry.label).arg(ln));
                catalog.append(PaletteItem{Category::Symbol, entry.label, sub, kindTag,
                                           [svGuard, ln]() { if (svGuard) { svGuard->goToLine(ln); svGuard->setFocus(); } },
                                           activeFile, ln, false,
                                           [mw, activeFile, ln]() { if (mw && !activeFile.isEmpty()) detail::openFileInMainWindow(mw.data(), activeFile, ln, true); }});
            }
        } else {
            const std::string activeFileUtf8 = activeFile.toStdString();
            const auto astSyms = gridlock::services::editor::TreeSitterService::extractSymbols(
                svGuard->bufferEngine().piece_table(), svGuard->languageMode(), activeFileUtf8);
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
                                           [mw, activeFile, ln]() { if (mw && !activeFile.isEmpty()) detail::openFileInMainWindow(mw.data(), activeFile, ln, true); }});
            }
        }
    }
    for (const auto& sym : m_engine.collectSymbols(m_activeWorkspaceRoot, activeFile, svGuard ? svGuard->toPlainText() : QString())) {
        const QString abs = sym.absPath; const int ln = sym.lineNumber;
        if (abs == activeFile && seenAstSymbols.contains(QStringLiteral("%1:%2").arg(sym.name).arg(ln))) continue;
        catalog.append(PaletteItem{Category::Symbol, sym.name, QStringLiteral("%1:%2").arg(sym.relPath).arg(ln), sym.kind,
                                   [mw, abs, ln]() { if (mw) detail::openFileInMainWindow(mw.data(), abs, ln, false); }, abs, ln, false, [mw, abs, ln]() { if (mw) detail::openFileInMainWindow(mw.data(), abs, ln, true); }});
    }
    if (auto* elf = mainWindow->elfInspector(); elf && elf->isValid()) {
        for (const auto& sym : elf->symbols()) {
            if (sym.name.isEmpty() || sym.address == 0ULL) continue;
            const QString addr = QStringLiteral("0x%1").arg(sym.address, 8, 16, QLatin1Char('0'));
            catalog.append(PaletteItem{Category::Symbol, sym.name, QStringLiteral("ELF Symbol @ %1").arg(addr), sym.isFunction ? QStringLiteral("FUNC") : QStringLiteral("OBJ"), [mw, addr]() { if (mw) mw->seekToAddressOrExpression(addr); }});
        }
    }
    const auto& states = mainWindow->latestRankStates();
    const int sessionRanks = (mainWindow->coordinator() && mainWindow->coordinator()->processCount() > 0)
                                 ? mainWindow->coordinator()->processCount()
                                 : static_cast<int>(states.size());
    const int rackRanks = mainWindow->serverRackView() ? mainWindow->serverRackView()->rankNodeCount() : 1;
    const int rankCount = std::clamp(
        (std::max)({mainWindow->configuredRankCount(), rackRanks, sessionRanks}), 1, gridlock::core::mpi::kMaxMpiRanks);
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
