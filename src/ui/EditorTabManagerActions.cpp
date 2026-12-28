/**
 * @file EditorTabManagerActions.cpp
 * @brief Breadcrumb bar sync, persisted breakpoint restoration, tab-bar context menus,
 *        tab closing, disk reload sync, crash-recovery snapshots, and cursor jump history.
 */

#include "EditorTabManager.hpp"

#include <algorithm>

#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMenu>
#include <QSettings>
#include <QStandardPaths>
#include <QTabBar>
#include <QTimer>

#include "../core/managers/ConfigManager.hpp"
#include "../core/utils/BufferRecoveryJournal.hpp"
#include "utils/FileColorHighlightUi.hpp"
#include "views/editor/EditorBreadcrumbBar.hpp"
#include "views/editor/SourceCodeView.hpp"

namespace gridlock::ui {

void EditorTabManager::setupBreadcrumbBar(QVBoxLayout* rootLayout) {
    if (!rootLayout || m_breadcrumbBar) return;
    m_breadcrumbBar = new EditorBreadcrumbBar(this);
    rootLayout->addWidget(m_breadcrumbBar);
    connect(m_breadcrumbBar, &EditorBreadcrumbBar::openFileRequested, this, [this](const QString& absPath) {
        if (m_splitActive && m_focusedPane == SplitPane::Secondary) {
            (void)openFileInSplit(absPath, m_splitOrientation);
        } else {
            (void)openFile(absPath);
        }
    });
    connect(m_breadcrumbBar, &EditorBreadcrumbBar::jumpToLineRequested, this, [this](int line) {
        if (auto* sv = currentSourceCodeView()) {
            if (std::abs(line - sv->currentLineNumber()) > core::editor::CursorJumpHistory::kCoalesceLineRadius) {
                recordCurrentCursorJump();
            }
            sv->goToLine(line);
            sv->setFocus();
        }
    });
}

void EditorTabManager::refreshBreadcrumbBar() {
    if (!m_breadcrumbBar) return;
    auto* sv = currentSourceCodeView();
    if (!sv) {
        const QString fallbackPath = activeFilePath();
        const QString wsRoot = fallbackPath.isEmpty() ? QString() : core::ConfigManager::instance().workspacePath();
        if (m_lastBreadcrumbValid && m_lastBreadcrumbView.isNull() &&
            m_lastBreadcrumbWsRoot == wsRoot && m_lastBreadcrumbFile == fallbackPath) {
            return;
        }
        m_lastBreadcrumbView.clear();
        m_lastBreadcrumbWsRoot = wsRoot;
        m_lastBreadcrumbFile = fallbackPath;
        m_lastBreadcrumbLine = -1;
        m_lastBreadcrumbRevision = 0;
        m_lastBreadcrumbLarge = false;
        m_lastBreadcrumbValid = true;
        m_breadcrumbBar->setContext(wsRoot, fallbackPath, QString(), QString(), false);
        return;
    }
    const QString wsRoot = core::ConfigManager::instance().workspacePath();
    const QString filePath = !sv->currentFile().isEmpty()
                                 ? sv->currentFile()
                                 : sv->property("absolutePath").toString();
    const bool large = sv->isLargeFileMode();
    const int curLine = sv->cursorLineZeroBased();
    const uint64_t curRev = sv->bufferEngine().revision();
    if (m_lastBreadcrumbValid && m_lastBreadcrumbView == sv && m_lastBreadcrumbWsRoot == wsRoot &&
        m_lastBreadcrumbFile == filePath && m_lastBreadcrumbLine == curLine &&
        m_lastBreadcrumbRevision == curRev && m_lastBreadcrumbLarge == large) {
        return;
    }
    m_lastBreadcrumbView = sv;
    m_lastBreadcrumbWsRoot = wsRoot;
    m_lastBreadcrumbFile = filePath;
    m_lastBreadcrumbLine = curLine;
    m_lastBreadcrumbRevision = curRev;
    m_lastBreadcrumbLarge = large;
    m_lastBreadcrumbValid = true;

    QVector<EditorBreadcrumbBar::CustomOutlineSymbol> customOutline;
    if (!large && sv->hasPluginOutlineEntries()) {
        const auto& entries = sv->pluginOutlineEntries();
        customOutline.reserve(static_cast<qsizetype>(entries.size()));
        for (const auto& e : entries) {
            const uint32_t target0 = (e.selectionLine >= e.startLine && e.selectionLine <= e.endLine)
                                         ? e.selectionLine
                                         : e.startLine;
            customOutline.push_back(EditorBreadcrumbBar::CustomOutlineSymbol{
                e.label,
                core::plugins::LanguageProviderRegistry::outlineKindLabel(e.kind),
                static_cast<int>(target0) + 1});
        }
    }
    m_breadcrumbBar->setCustomOutlineSymbols(std::move(customOutline));

    const QPointer<SourceCodeView> viewGuard(sv);
    m_breadcrumbBar->setContext(
        wsRoot, filePath, large ? QString() : sv->currentScopeBreadcrumb(),
        std::function<QString()>([viewGuard]() { return viewGuard ? viewGuard->toPlainText() : QString(); }),
        large);
}

void EditorTabManager::applyPersistedBreakpoints(SourceCodeView* view, const QString& absolutePath) const {
    if (!view || absolutePath.isEmpty()) return;
    const bool prevRestoring = m_restoringBreakpoints;
    m_restoringBreakpoints = true;
    if (m_breakpointRestoreHook) m_breakpointRestoreHook(true);
    auto restoreExit = qScopeGuard([this, prevRestoring]() {
        m_restoringBreakpoints = prevRestoring;
        if (m_breakpointRestoreHook) m_breakpointRestoreHook(prevRestoring);
    });
    QSettings prefs(core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    if (prefs.value(QStringLiteral("behavior/restore_breakpoints"), QStringLiteral("Always"))
            .toString()
            .compare(QStringLiteral("Never"), Qt::CaseInsensitive) == 0) {
        view->setBreakpoints({});
        return;
    }
    const QFileInfo targetFi(absolutePath);
    const QString targetAbs = targetFi.absoluteFilePath();
    const QString targetCanon = targetFi.canonicalFilePath().isEmpty() ? targetAbs : targetFi.canonicalFilePath();
    auto matchesTarget = [&](const QString& candidate) {
        const QFileInfo cfi(candidate);
        const QString cAbs = cfi.absoluteFilePath();
        const QString cCanon = cfi.canonicalFilePath().isEmpty() ? cAbs : cfi.canonicalFilePath();
        return cAbs == targetAbs || cCanon == targetCanon;
    };

    auto& cfg = core::ConfigManager::instance();
    QHash<int, SourceCodeView::BreakpointVisualInfo> meta;
    const auto bps = cfg.breakpoints();
    for (auto it = bps.constBegin(); it != bps.constEnd(); ++it) {
        if (!matchesTarget(it.key())) continue;
        for (int ln : *it) {
            if (ln > 0) meta.insert(ln, SourceCodeView::BreakpointVisualInfo{-1, QString(), 0, QString(), true});
        }
    }
    for (const auto& bc : cfg.breakpointConfigs()) {
        if (bc.line <= 0 || !matchesTarget(bc.file)) continue;
        meta.insert(bc.line, SourceCodeView::BreakpointVisualInfo{
                                 bc.rankFilter < 0 ? -1 : bc.rankFilter, bc.condition.trimmed(),
                                 (std::max)(0, bc.ignoreCount), bc.logMessage.trimmed(), bc.enabled});
    }
    if (!meta.isEmpty()) view->syncBreakpointMetadata(meta);
    else view->setBreakpoints({});
}

bool EditorTabManager::closeTabInPane(QTabWidget* tabWidget, int tabIndex) {
    if (!tabWidget || tabIndex < 0 || tabIndex >= tabWidget->count()) return false;
    QPointer<QTabWidget> tabGuard(tabWidget);
    QPointer<SourceCodeView> viewGuard(qobject_cast<SourceCodeView*>(tabWidget->widget(tabIndex)));
    if (isPaneTabModified(tabWidget, tabIndex) && !isVirtualOrPlaygroundTab(viewGuard)) {
        tabWidget->setCurrentIndex(tabIndex);
        const QString filePath = (viewGuard && !viewGuard->property("absolutePath").toString().isEmpty())
                                     ? viewGuard->property("absolutePath").toString()
                                     : (viewGuard ? viewGuard->property("recoveredOriginalPath").toString() : QString());
        const auto choice = promptUnsavedDecision(filePath);
        if (!tabGuard) return false;
        if (!viewGuard) return true;
        const int liveIdx = tabGuard->indexOf(viewGuard);
        if (liveIdx < 0) return true;
        if (choice == QMessageBox::Save) {
            if (!savePaneTab(tabGuard, liveIdx)) return false;
        } else if (choice == QMessageBox::Discard) {
            const auto sharedBuf = viewGuard->sharedBufferEngine();
            clearRecoverySnapshotForView(viewGuard);
            viewGuard->setModified(false);
            if (sharedBuf) {
                for (SourceCodeView* sibling : openViews()) {
                    if (sibling && sibling != viewGuard && sibling->sharedBufferEngine() == sharedBuf) {
                        clearRecoverySnapshotForView(sibling);
                        sibling->setModified(false);
                    }
                }
            }
        } else {
            return false;
        }
        const int postIdx = tabGuard->indexOf(viewGuard);
        if (postIdx >= 0) closePaneTabUnchecked(tabGuard, postIdx);
        return true;
    }
    if (viewGuard && isVirtualOrPlaygroundTab(viewGuard)) {
        clearRecoverySnapshotForView(viewGuard);
        viewGuard->setModified(false);
    }
    closePaneTabUnchecked(tabWidget, tabIndex);
    return true;
}

bool EditorTabManager::closeOtherTabsInPane(QTabWidget* tabWidget, int keepIndex) {
    if (!tabWidget || keepIndex < 0 || keepIndex >= tabWidget->count()) return false;
    QWidget* keepWidget = tabWidget->widget(keepIndex);
    if (!keepWidget) return false;

    for (int i = tabWidget->count() - 1; i >= 0; --i) {
        if (tabWidget->widget(i) == keepWidget) continue;
        if (!closeTabInPane(tabWidget, i)) {
            return false;
        }
    }
    const int finalIdx = tabWidget->indexOf(keepWidget);
    if (finalIdx >= 0) tabWidget->setCurrentIndex(finalIdx);
    return true;
}

void EditorTabManager::populateTabBarContextMenu(QMenu* menu, QTabWidget* tabWidget, int tabIndex) {
    if (!menu || !tabWidget) return;
    const int effectiveIdx = (tabIndex >= 0 && tabIndex < tabWidget->count()) ? tabIndex : tabWidget->currentIndex();
    const bool hasValidTab = (effectiveIdx >= 0 && effectiveIdx < tabWidget->count());

    QAction* closeTabAct = menu->addAction(tr("Close Tab"), this, [this, tabWidget, effectiveIdx]() {
        closeTabInPane(tabWidget, effectiveIdx);
    });
    closeTabAct->setObjectName(QStringLiteral("tabActionCloseTab"));
    closeTabAct->setEnabled(hasValidTab);

    QAction* closeOthersAct = menu->addAction(
        tr("Close Other Tabs"), this, [this, tabWidget, effectiveIdx]() {
            closeOtherTabsInPane(tabWidget, effectiveIdx);
        });
    closeOthersAct->setObjectName(QStringLiteral("tabActionCloseOtherTabs"));
    closeOthersAct->setEnabled(hasValidTab && tabWidget->count() > 1);

    menu->addSeparator();

    QAction* moveAct = menu->addAction(tr("Move to Other Split"), this, [this, tabWidget, effectiveIdx]() {
        moveTabToOtherSplit(tabWidget, effectiveIdx);
    });
    moveAct->setObjectName(QStringLiteral("tabActionMoveToOtherSplit"));
    const bool canMove =
        hasValidTab && !(tabWidget == m_primaryTabWidget && m_primaryTabWidget->count() <= 1 && !m_splitActive);
    moveAct->setEnabled(canMove);

    QAction* openSplitRightAct = menu->addAction(
        tr("Open in Split Right"), this, [this, tabWidget, effectiveIdx]() {
            openTabCopyInSplit(tabWidget, effectiveIdx, Qt::Horizontal);
        });
    openSplitRightAct->setObjectName(QStringLiteral("tabActionOpenInSplitRight"));
    openSplitRightAct->setEnabled(hasValidTab);

    QMenu* splitSub = menu->addMenu(tr("Split Editor"));
    splitSub->setObjectName(QStringLiteral("tabMenuSplitEditor"));
    QAction* splitRightAct = splitSub->addAction(tr("Split Editor Right (Ctrl+\\)"), this, [this]() { splitEditor(Qt::Horizontal); });
    splitRightAct->setObjectName(QStringLiteral("tabActionSplitEditorRight"));
    QAction* splitDownAct = splitSub->addAction(tr("Split Editor Down"), this, [this]() { splitEditor(Qt::Vertical); });
    splitDownAct->setObjectName(QStringLiteral("tabActionSplitEditorDown"));
    QAction* closeSplitAct = splitSub->addAction(tr("Close Split"), this, &EditorTabManager::closeSplit);
    closeSplitAct->setEnabled(m_splitActive);
    splitSub->addSeparator();
    QAction* openDisasmRightAct = splitSub->addAction(tr("Open Disassembly Split Right"), this, [this]() {
        emit disassemblySplitRequested(Qt::Horizontal);
    });
    openDisasmRightAct->setObjectName(QStringLiteral("tabActionOpenDisassemblySplitRight"));
    QAction* openDisasmDownAct = splitSub->addAction(tr("Open Disassembly Split Down"), this, [this]() {
        emit disassemblySplitRequested(Qt::Vertical);
    });
    openDisasmDownAct->setObjectName(QStringLiteral("tabActionOpenDisassemblySplitDown"));

    menu->addSeparator();
    menu->addAction(tr("Switch to Header/Source (Alt+O)"), this, [this]() { (void)switchHeaderSource(); });
    if (hasValidTab) {
        if (QWidget* tabPage = tabWidget->widget(effectiveIdx)) {
            const QString tabPath = tabPage->property("absolutePath").toString();
            (void)populateHighlightColorMenu(menu, tabPath, this,
                                             [this](const QString& cfgPath) { (void)openFile(cfgPath); });
        }
    }

#ifdef GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND
    if (hasValidTab) {
        if (auto* pgView = qobject_cast<SourceCodeView*>(tabWidget->widget(effectiveIdx));
            pgView && pgView->property("isPlaygroundTab").toBool()) {
            menu->addSeparator();
            QMenu* pgSub = menu->addMenu(tr("Plugin Playground"));
            pgSub->setObjectName(QStringLiteral("tabMenuPluginPlayground"));
            QAction* reloadPgAct = pgSub->addAction(
                tr("Reload Playground Plugin (Ctrl+Alt+Shift+R)"), this, [this, pgView]() {
                    emit playgroundReloadRequested(pgView);
                });
            reloadPgAct->setObjectName(QStringLiteral("tabActionReloadPlaygroundPlugin"));
            QAction* unloadPgAct = pgSub->addAction(
                tr("Unload Playground Plugin"), this, [this, pgView]() {
                    emit playgroundUnloadRequested(pgView);
                });
            unloadPgAct->setObjectName(QStringLiteral("tabActionUnloadPlaygroundPlugin"));
            QAction* savePgAct = pgSub->addAction(
                tr("Save Playground As..."), this, [this, pgView]() {
                    emit playgroundSaveAsRequested(pgView);
                });
            savePgAct->setObjectName(QStringLiteral("tabActionSavePlaygroundAs"));
        }
    }
#endif
}

void EditorTabManager::showTabBarContextMenu(QTabWidget* tabWidget, const QPoint& pos) {
    if (!tabWidget || !tabWidget->tabBar()) return;
    QTabBar* bar = tabWidget->tabBar();
    const int clickedTab = bar->tabAt(pos);
    QMenu menu(this);
    populateTabBarContextMenu(&menu, tabWidget, clickedTab);
    menu.exec(bar->mapToGlobal(pos));
}

void EditorTabManager::syncFilesFromDisk(const QStringList& filePaths) {
    for (const QString& rawPath : filePaths) {
        if (rawPath.trimmed().isEmpty()) continue;
        const QList<SourceCodeView*> views = viewsForFile(rawPath);
        if (views.isEmpty()) continue;
        QFile file(rawPath);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
        QString updatedText = QString::fromUtf8(file.readAll());
        updatedText.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        file.close();

        for (SourceCodeView* sv : views) {
            if (!sv) continue;
            if (sv->toPlainText() == updatedText) {
                sv->setModified(false);
                updateTabTitleForView(sv);
                continue;
            }
            const int prevLine = sv->currentLineNumber();
            const int prevCol = sv->cursorColumnZeroBased();

            sv->bufferEngine().replace_range(0, sv->bufferEngine().byte_length(), updatedText.toStdString());
            sv->setModified(false);

            const int clampedLine = std::clamp(prevLine, 1, (std::max)(1, sv->blockCount()));
            sv->setCursorPosition(clampedLine, (std::max)(0, prevCol));
            updateTabTitleForView(sv);
        }
    }
}

void EditorTabManager::stopAllRecoveryTimers() {
    for (auto it = m_recoveryTimers.begin(); it != m_recoveryTimers.end(); ++it) {
        if (it.value()) it.value()->stop();
    }
}

void EditorTabManager::setShuttingDown(bool shuttingDown) {
    m_shuttingDown = shuttingDown;
    if (shuttingDown) {
        stopAllRecoveryTimers();
    } else {
        for (SourceCodeView* v : openViews()) {
            if (v && v->isModified() && !isVirtualOrPlaygroundTab(v) && !v->isReadOnly()) {
                scheduleRecoverySnapshot(v);
            }
        }
    }
}

void EditorTabManager::clearAllOpenRecoverySnapshots() {
    stopAllRecoveryTimers();
    for (SourceCodeView* v : openViews()) {
        if (v) clearRecoverySnapshotForView(v);
    }
}

void EditorTabManager::scheduleRecoverySnapshot(SourceCodeView* view) {
    if (!view || !view->isModified() || m_restoringRecovery || m_shuttingDown) return;
    if (isVirtualOrPlaygroundTab(view) || view->isReadOnly()) return;
    const QString overrideDir = view->property("recoveredJournalDir").toString();
    if (overrideDir.isEmpty() &&
        QGuiApplication::platformName() == QStringLiteral("offscreen") &&
        !QStandardPaths::isTestModeEnabled()) {
        return;
    }
    const QString path = !view->property("recoveredOriginalPath").toString().isEmpty()
                             ? view->property("recoveredOriginalPath").toString()
                             : view->property("absolutePath").toString();
    const QString untitledId = view->property("recoveredUntitledId").toString();
    if (path.isEmpty() && untitledId.isEmpty()) return;
    if (core::utils::BufferRecoveryJournal::isVirtualOrNonFileUri(path)) return;
    QPointer<QTimer>& timerRef = m_recoveryTimers[view];
    if (!timerRef) {
        auto* timer = new QTimer(view);
        timer->setSingleShot(true);
        QPointer<SourceCodeView> guarded(view);
        const std::shared_ptr<bool> alive = m_alive;
        connect(timer, &QTimer::timeout, this, [this, alive, guarded]() {
            if (!alive || !*alive || m_shuttingDown || m_restoringRecovery) return;
            if (!guarded || !guarded->isModified() || isVirtualOrPlaygroundTab(guarded) || guarded->isReadOnly()) {
                return;
            }
            const QString curPath = !guarded->property("recoveredOriginalPath").toString().isEmpty()
                                        ? guarded->property("recoveredOriginalPath").toString()
                                        : guarded->property("absolutePath").toString();
            const QString curUntitled = guarded->property("recoveredUntitledId").toString();
            if (curPath.isEmpty() && curUntitled.isEmpty()) return;
            if (core::utils::BufferRecoveryJournal::isVirtualOrNonFileUri(curPath)) return;

            const QString curOverride = guarded->property("recoveredJournalDir").toString();
            const QString wsRoot = guarded->property("recoveredWorkspaceRoot").isValid()
                                       ? guarded->property("recoveredWorkspaceRoot").toString()
                                       : core::ConfigManager::instance().workspacePath();
            const QString storedId = guarded->property("recoveredJournalId").toString().trimmed();

            core::utils::BufferRecoveryEntry entry;
            entry.journalId = storedId.isEmpty()
                                  ? core::utils::BufferRecoveryJournal::computeJournalId(wsRoot, curPath, curUntitled)
                                  : storedId;
            entry.workspaceRoot = wsRoot;
            entry.originalPath = curPath;
            entry.tempUntitledId = curUntitled;
            entry.utf8Content = guarded->toPlainText();
            entry.cursorLine = guarded->currentLineNumber();
            entry.cursorColumn = guarded->cursorColumnZeroBased();
            core::utils::BufferRecoveryJournal journal(curOverride);
            if (journal.recordSnapshot(entry)) {
                guarded->setProperty("recoveredJournalId", entry.journalId);
            }
        });
        connect(view, &QObject::destroyed, this, [this, alive, view]() {
            if (alive && *alive) {
                m_recoveryTimers.remove(view);
            }
        });
        timerRef = timer;
    }
    timerRef->start(800);
}

void EditorTabManager::clearRecoverySnapshotForView(const SourceCodeView* view) {
    if (!view) return;
    if (auto it = m_recoveryTimers.find(view); it != m_recoveryTimers.end() && it.value()) {
        it.value()->stop();
    }
    const QString overrideDir = view->property("recoveredJournalDir").toString();
    if (overrideDir.isEmpty() &&
        QGuiApplication::platformName() == QStringLiteral("offscreen") &&
        !QStandardPaths::isTestModeEnabled()) {
        return;
    }
    const QString storedId = view->property("recoveredJournalId").toString().trimmed();
    const QString path = !view->property("recoveredOriginalPath").toString().isEmpty()
                             ? view->property("recoveredOriginalPath").toString()
                             : view->property("absolutePath").toString();
    const QString untitledId = view->property("recoveredUntitledId").toString();
    if (storedId.isEmpty() && path.isEmpty() && untitledId.isEmpty()) return;
    const QString wsRoot = view->property("recoveredWorkspaceRoot").isValid()
                               ? view->property("recoveredWorkspaceRoot").toString()
                               : core::ConfigManager::instance().workspacePath();
    core::utils::BufferRecoveryJournal journal(overrideDir);
    if (!storedId.isEmpty()) {
        (void)journal.clearSnapshotById(storedId);
    }
    if (!path.isEmpty() || !untitledId.isEmpty()) {
        (void)journal.clearSnapshot(wsRoot, path, untitledId);
    }
    const_cast<SourceCodeView*>(view)->setProperty("recoveredJournalId", QString());
}

int EditorTabManager::restoreRecoverySnapshots(const QString& workspaceRootFilter,
                                               const QString& journalOverrideDir,
                                               QStringList* restoredLabelsOut) {
    core::utils::BufferRecoveryJournal journal(journalOverrideDir);
    (void)journal.pruneVirtualAndDuplicateSnapshots();
    if (!journal.hasUncleanShutdownMarker()) return 0;

    const auto allEntries = journal.pendingSnapshots();
    if (allEntries.isEmpty()) return 0;

    auto canonicalize = [](const QString& raw) -> QString {
        const QString trimmed = raw.trimmed();
        if (trimmed.isEmpty()) return {};
        const QFileInfo fi(trimmed);
        const QString canon = fi.canonicalFilePath();
        return !canon.isEmpty() ? canon : QDir::cleanPath(fi.absoluteFilePath());
    };
    const QString normFilter = canonicalize(workspaceRootFilter);
    const QString filterPrefix = normFilter.isEmpty() ? QString() : (normFilter + QLatin1Char('/'));

    const bool prevRestoring = m_restoringRecovery;
    m_restoringRecovery = true;
    auto restoreGuard = qScopeGuard([this, prevRestoring]() { m_restoringRecovery = prevRestoring; });

    int restoredCount = 0;
    for (const auto& entry : allEntries) {
        if (entry.originalPath.contains(QChar(0)) ||
            entry.originalPath.contains(QLatin1Char('\r')) ||
            entry.originalPath.contains(QLatin1Char('\n'))) {
            continue;
        }
        if (core::utils::BufferRecoveryJournal::isVirtualOrNonFileUri(entry.originalPath)) {
            continue;
        }
        if (!normFilter.isEmpty()) {
            const QString entryWs = canonicalize(entry.workspaceRoot);
            if (!entryWs.isEmpty()) {
                if (entryWs != normFilter) continue;
            } else if (!entry.originalPath.isEmpty()) {
                const QString normOrig = canonicalize(entry.originalPath);
                if (!normOrig.startsWith(filterPrefix) && normOrig != normFilter) continue;
            }
        }

        // Skip if an already-open tab represents this exact recovered journal ID or missing file path.
        bool alreadyRestored = false;
        const QString normOrigPath = canonicalize(entry.originalPath);
        for (SourceCodeView* existing : openViews()) {
            if (!existing) continue;
            if (!entry.journalId.isEmpty() &&
                existing->property("recoveredJournalId").toString() == entry.journalId) {
                alreadyRestored = true;
                break;
            }
            if (!normOrigPath.isEmpty() &&
                canonicalize(existing->property("recoveredOriginalPath").toString()) == normOrigPath) {
                alreadyRestored = true;
                break;
            }
        }
        if (alreadyRestored) continue;

        QString recoveredText = entry.utf8Content;
        recoveredText.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));

        SourceCodeView* view = nullptr;
        QString label;
        const QFileInfo origInfo(entry.originalPath);
        if (!entry.originalPath.isEmpty() && origInfo.exists() && origInfo.isFile()) {
            view = openFile(entry.originalPath);
            if (!view) continue;
            view->bufferEngine().replace_range(0, view->bufferEngine().byte_length(),
                                               recoveredText.toStdString());
            view->setModified(true);
            const int clampedLine = std::clamp(entry.cursorLine, 1, (std::max)(1, view->blockCount()));
            view->setCursorPosition(clampedLine, (std::max)(0, entry.cursorColumn));
            view->setProperty("recoveredJournalId", entry.journalId);
            view->setProperty("recoveredWorkspaceRoot", entry.workspaceRoot);
            view->setProperty("recoveredOriginalPath", entry.originalPath);
            if (!journalOverrideDir.isEmpty()) {
                view->setProperty("recoveredJournalDir", journalOverrideDir);
            }
            updateTabTitleForView(view);
            label = origInfo.fileName();
        } else {
            view = new SourceCodeView(m_primaryTabWidget);
            QString cleanName = origInfo.fileName();
            while (cleanName.endsWith(QStringLiteral(" (Recovered)"))) {
                cleanName.chop(QStringLiteral(" (Recovered)").size());
            }
            const QString baseName = !cleanName.isEmpty()
                                         ? (cleanName + QStringLiteral(" (Recovered)"))
                                         : QStringLiteral("Untitled (Recovered)");
            view->setProperty("tabBaseTitle", baseName);
            view->setProperty("recoveredJournalId", entry.journalId);
            view->setProperty("recoveredWorkspaceRoot", entry.workspaceRoot);
            view->setProperty("recoveredOriginalPath", entry.originalPath);
            view->setProperty("recoveredUntitledId", entry.tempUntitledId);
            if (!journalOverrideDir.isEmpty()) {
                view->setProperty("recoveredJournalDir", journalOverrideDir);
            }
            view->setSourceCode(recoveredText);
            view->setActiveFocusRank(m_activeFocusRank);
            view->setModified(true);
            const int clampedLine = std::clamp(entry.cursorLine, 1, (std::max)(1, view->blockCount()));
            view->setCursorPosition(clampedLine, (std::max)(0, entry.cursorColumn));
            wireEditorView(view);
            const int idx = m_primaryTabWidget->addTab(view, QStringLiteral("● ") + baseName);
            m_primaryTabWidget->setTabToolTip(
                idx,
                entry.originalPath.isEmpty()
                    ? baseName
                    : tr("%1 (original file missing on disk)").arg(entry.originalPath));
            setFocusedPaneInternal(SplitPane::Primary, false);
            m_primaryTabWidget->setCurrentIndex(idx);
            if (m_primaryTabWidget->tabBar() && m_primaryTabWidget->tabBar()->isHidden()) {
                m_primaryTabWidget->tabBar()->show();
            }
            updateTabTitleForView(view);
            label = baseName;
        }
        ++restoredCount;
        if (restoredLabelsOut && !label.isEmpty()) restoredLabelsOut->append(label);
    }
    return restoredCount;
}

bool EditorTabManager::confirmCloseAllModifiedTabs() {
    QList<QPointer<SourceCodeView>> candidateViews;
    QSet<const void*> seenBuffers;
    for (QTabWidget* tabs : {m_primaryTabWidget, m_secondaryTabWidget}) {
        if (!tabs) continue;
        for (int i = 0; i < tabs->count(); ++i) {
            auto* view = qobject_cast<SourceCodeView*>(tabs->widget(i));
            if (!view || !isPaneTabModified(tabs, i)) continue;
            if (isVirtualOrPlaygroundTab(view)) {
                clearRecoverySnapshotForView(view);
                continue;
            }
            const void* bufKey = view->sharedBufferEngine()
                                     ? static_cast<const void*>(view->sharedBufferEngine().get())
                                     : static_cast<const void*>(view);
            if (seenBuffers.contains(bufKey)) continue;
            seenBuffers.insert(bufKey);
            candidateViews.append(QPointer<SourceCodeView>(view));
        }
    }

    auto findPaneAndIndex = [this](SourceCodeView* v) -> std::pair<QTabWidget*, int> {
        if (!v) return {nullptr, -1};
        for (QTabWidget* tabs : {m_primaryTabWidget, m_secondaryTabWidget}) {
            if (!tabs) continue;
            const int idx = tabs->indexOf(v);
            if (idx >= 0) return {tabs, idx};
        }
        return {nullptr, -1};
    };

    QList<QPointer<SourceCodeView>> discardedViews;
    for (const QPointer<SourceCodeView>& viewGuard : candidateViews) {
        if (!viewGuard) continue;
        auto [tabs, idx] = findPaneAndIndex(viewGuard);
        if (!tabs || idx < 0 || !isPaneTabModified(tabs, idx)) continue;
        tabs->setCurrentIndex(idx);
        const QString filePath = !viewGuard->property("absolutePath").toString().isEmpty()
                                     ? viewGuard->property("absolutePath").toString()
                                     : viewGuard->property("recoveredOriginalPath").toString();
        const auto choice = promptUnsavedDecision(filePath);
        if (!viewGuard) continue;
        if (choice == QMessageBox::Save) {
            auto [liveTabs, liveIdx] = findPaneAndIndex(viewGuard);
            if (liveTabs && liveIdx >= 0 && !savePaneTab(liveTabs, liveIdx)) return false;
        } else if (choice == QMessageBox::Discard) {
            discardedViews.append(viewGuard);
            if (const auto sharedBuf = viewGuard->sharedBufferEngine()) {
                for (SourceCodeView* sibling : openViews()) {
                    if (sibling && sibling != viewGuard && sibling->sharedBufferEngine() == sharedBuf) {
                        discardedViews.append(QPointer<SourceCodeView>(sibling));
                    }
                }
            }
        } else {
            return false;
        }
    }
    for (const QPointer<SourceCodeView>& v : discardedViews) {
        if (!v) continue;
        clearRecoverySnapshotForView(v);
        v->setModified(false);
    }
    return true;
}

void EditorTabManager::recordCurrentCursorJump() {
    auto* view = currentSourceCodeView();
    if (!view) return;
    const QString path = view->currentFile();
    if (path.isEmpty()) return;
    m_jumpHistory.recordJump(core::editor::CursorJumpEntry{
        .filePath = path.toStdString(),
        .line = view->currentLineNumber(),
        .column = view->cursorColumnZeroBased(),
        .splitPaneId = (m_splitActive && m_focusedPane == SplitPane::Secondary) ? 1 : 0,
    });
    emit jumpHistoryChanged();
}

bool EditorTabManager::jumpBack() {
    const bool prevNav = m_isNavigatingJumpHistory;
    m_isNavigatingJumpHistory = true;
    auto navGuard = qScopeGuard([this, prevNav]() {
        m_isNavigatingJumpHistory = prevNav;
        emit jumpHistoryChanged();
    });

    core::editor::CursorJumpEntry cur;
    if (auto* view = currentSourceCodeView()) {
        cur.filePath = view->currentFile().toStdString();
        cur.line = view->currentLineNumber();
        cur.column = view->cursorColumnZeroBased();
        cur.splitPaneId = (m_splitActive && m_focusedPane == SplitPane::Secondary) ? 1 : 0;
    }
    while (const auto target = m_jumpHistory.jumpBack(cur)) {
        const QString targetPath = QString::fromStdString(target->filePath);
        const bool isOpen =
            findTabIndexForPath(m_primaryTabWidget, targetPath) >= 0 ||
            (m_secondaryTabWidget && findTabIndexForPath(m_secondaryTabWidget, targetPath) >= 0);
        if (!QFileInfo::exists(targetPath) && !isOpen) {
            cur = *target;
            continue;
        }
        if (target->splitPaneId == 1 && m_splitActive) setFocusedPaneInternal(SplitPane::Secondary, true);
        else setFocusedPaneInternal(SplitPane::Primary, true);
        if (navigateToLocation(targetPath, target->line, target->column) != nullptr) return true;
        cur = *target;
    }
    return false;
}

bool EditorTabManager::jumpForward() {
    const bool prevNav = m_isNavigatingJumpHistory;
    m_isNavigatingJumpHistory = true;
    auto navGuard = qScopeGuard([this, prevNav]() {
        m_isNavigatingJumpHistory = prevNav;
        emit jumpHistoryChanged();
    });

    while (const auto target = m_jumpHistory.jumpForward()) {
        const QString targetPath = QString::fromStdString(target->filePath);
        const bool isOpen =
            findTabIndexForPath(m_primaryTabWidget, targetPath) >= 0 ||
            (m_secondaryTabWidget && findTabIndexForPath(m_secondaryTabWidget, targetPath) >= 0);
        if (!QFileInfo::exists(targetPath) && !isOpen) {
            continue;
        }
        if (target->splitPaneId == 1 && m_splitActive) setFocusedPaneInternal(SplitPane::Secondary, true);
        else setFocusedPaneInternal(SplitPane::Primary, true);
        if (navigateToLocation(targetPath, target->line, target->column) != nullptr) return true;
    }
    return false;
}

}  // namespace gridlock::ui
