/**
 * @file EditorTabManagerSplits.cpp
 * @brief Independent secondary QTabWidget split management, active-pane focus chrome,
 *        tab cross-pane migration, and tab-header context menus for EditorTabManager.
 */

#include "EditorTabManager.hpp"

#include <algorithm>

#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QMenu>
#include <QSettings>
#include <QStandardPaths>
#include <QStyle>
#include <QTabBar>
#include <QTimer>

#include "../core/managers/ConfigManager.hpp"
#include "../core/managers/ThemeManager.hpp"
#include "../core/utils/BufferRecoveryJournal.hpp"
#include "../core/utils/SafeFileLoader.hpp"
#include "../core/utils/SourcePathMapper.hpp"
#include "utils/FileColorHighlightUi.hpp"
#include "views/editor/EditorBreadcrumbBar.hpp"
#include "views/editor/SourceCodeView.hpp"

namespace gridlock::ui {

int EditorTabManager::findTabIndexForPath(const QTabWidget* tabWidget, const QString& canonicalPath) const {
    if (!tabWidget || canonicalPath.isEmpty()) return -1;
    for (int i = 0; i < tabWidget->count(); ++i) {
        QWidget* w = tabWidget->widget(i);
        if (!w) continue;
        const QString propPath = w->property("absolutePath").toString();
        if (propPath == canonicalPath) return i;
        if (auto* sv = qobject_cast<SourceCodeView*>(w)) {
            const QString cur = sv->currentFile();
            if (cur == canonicalPath || (!cur.isEmpty() && QFileInfo(cur).canonicalFilePath() == canonicalPath)) {
                return i;
            }
        }
    }
    return -1;
}

SourceCodeView* EditorTabManager::secondaryEditorView() {
    if (!m_splitActive || !m_secondaryTabWidget) return nullptr;
    return qobject_cast<SourceCodeView*>(m_secondaryTabWidget->currentWidget());
}

const SourceCodeView* EditorTabManager::secondaryEditorView() const {
    if (!m_splitActive || !m_secondaryTabWidget) return nullptr;
    return qobject_cast<const SourceCodeView*>(m_secondaryTabWidget->currentWidget());
}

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

    const QPointer<SourceCodeView> viewGuard(sv);
    m_breadcrumbBar->setContext(
        wsRoot, filePath, large ? QString() : sv->currentScopeBreadcrumb(),
        std::function<QString()>([viewGuard]() { return viewGuard ? viewGuard->toPlainText() : QString(); }),
        large);
}

void EditorTabManager::setFocusedPaneInternal(SplitPane pane, bool emitSignal) {
    const SplitPane normalized =
        (m_splitActive && pane == SplitPane::Secondary) ? SplitPane::Secondary : SplitPane::Primary;
    if (m_focusedPane == normalized) {
        refreshBreadcrumbBar();
        return;
    }
    m_focusedPane = normalized;
    updateSplitFocusStyles();
    refreshBreadcrumbBar();
    if (emitSignal) {
        emit currentChanged(currentIndex());
    }
}

void EditorTabManager::updateSplitFocusStyles() {
    if (m_breadcrumbBar) m_breadcrumbBar->reloadStyle();
    const auto pal = core::managers::ThemeManager::activePalette();
    const auto fallbackPal = core::managers::ThemeManager::paletteForTheme(QStringLiteral("gridlock_slate"));
    const QString accentHex = pal.accentHex.isEmpty() ? fallbackPal.accentHex : pal.accentHex;
    const QString borderHex = pal.borderHex.isEmpty() ? fallbackPal.borderHex : pal.borderHex;
    const QString surfaceHex = pal.canvasHex.isEmpty() ? fallbackPal.canvasHex : pal.canvasHex;
    const QString bgHex = pal.headerHex.isEmpty() ? fallbackPal.headerHex : pal.headerHex;
    const QString textHex = pal.textHex.isEmpty() ? fallbackPal.textHex : pal.textHex;
    const QString hoverHex = pal.hoverHex.isEmpty() ? fallbackPal.hoverHex : pal.hoverHex;
    const QFont uiF = core::managers::ThemeManager::uiFont();
    const int uiFmH = QFontMetrics(uiF).height();
    const int slimTabMinH = (std::max)(18, uiFmH + 2);

    QColor mutedText(textHex);
    mutedText.setAlpha(165);
    const QString mutedRgba = QStringLiteral("rgba(%1,%2,%3,%4)")
                                  .arg(mutedText.red())
                                  .arg(mutedText.green())
                                  .arg(mutedText.blue())
                                  .arg(mutedText.alpha());

    auto styleTabWidget = [&](QTabWidget* tabs, bool isActivePane) {
        if (!tabs) return;
        tabs->setProperty("activeSplitPane", isActivePane);
        const QString selIndicator = isActivePane ? accentHex : borderHex;
        const QString selText = isActivePane ? textHex : mutedRgba;
        const QString topBarAccent =
            m_splitActive
                ? (isActivePane ? QStringLiteral("border-top: 2px solid %1;").arg(accentHex)
                                : QStringLiteral("border-top: 2px solid transparent;"))
                : QStringLiteral("border-top: none;");
        const QString qss = QStringLiteral(
            "QTabWidget#%1 { %2 border-left: none; border-right: none; border-bottom: none; }"
            "QTabWidget#%1::pane { border: none; border-top: 1px solid %4; margin: 0px; padding: 0px; background-color: %6; }"
            "QTabWidget#%1 > QTabBar { background-color: %3; border: none; qproperty-drawBase: 0; }"
            "QTabWidget#%1 > QTabBar::tab {"
            "  background-color: %3; color: %5; padding: 2px 9px; margin: 0px; min-height: %9px;"
            "  border: none; border-right: 1px solid %4; border-bottom: 2px solid transparent;"
            "}"
            "QTabWidget#%1 > QTabBar::tab:hover {"
            "  background-color: %10; color: %7;"
            "}"
            "QTabWidget#%1 > QTabBar::tab:selected {"
            "  background-color: %6; color: %7; border-bottom: 2px solid %8; font-weight: 600;"
            "}"
            "QTabWidget#%1 > QTabBar::close-button {"
            "  subcontrol-origin: padding; subcontrol-position: right;"
            "  margin: 0px 2px 0px 4px; padding: 1px;"
            "}")
            .arg(tabs->objectName(), topBarAccent, bgHex, borderHex, mutedRgba, surfaceHex, selText, selIndicator)
            .arg(slimTabMinH)
            .arg(hoverHex);
        if (tabs->styleSheet() != qss) {
            tabs->setStyleSheet(qss);
        }
    };

    const bool primaryActive = !m_splitActive || (m_focusedPane == SplitPane::Primary);
    const bool secondaryActive = m_splitActive && (m_focusedPane == SplitPane::Secondary);
    styleTabWidget(m_primaryTabWidget, primaryActive);
    styleTabWidget(m_secondaryTabWidget, secondaryActive);
}

void EditorTabManager::ensureSplitVisible(Qt::Orientation orientation) {
    if (!m_splitter || !m_secondaryTabWidget) return;
    const bool wasActive = m_splitActive;
    const bool orientationChanged = (m_splitOrientation != orientation);
    m_splitOrientation = orientation;
    m_splitter->setOrientation(orientation);
    m_splitActive = true;
    m_secondaryTabWidget->show();
    if (m_secondaryTabWidget->tabBar() && m_secondaryTabWidget->tabBar()->isHidden()) {
        m_secondaryTabWidget->tabBar()->show();
    }
    if (!wasActive || orientationChanged || m_splitter->sizes().value(1, 0) < 40) {
        const int span = (orientation == Qt::Horizontal) ? (std::max)(280, width()) : (std::max)(200, height());
        m_splitter->setSizes({span / 2, span - (span / 2)});
    }
    updateSplitFocusStyles();
    if (!wasActive || orientationChanged) {
        emit splitStateChanged(true, m_splitOrientation);
    }
}

void EditorTabManager::collapseSecondaryPaneIfEmpty() {
    if (!m_secondaryTabWidget || m_secondaryTabWidget->count() > 0) return;
    const bool wasActive = m_splitActive;
    m_splitActive = false;
    m_focusedPane = SplitPane::Primary;
    m_secondaryTabWidget->hide();
    if (m_splitter) {
        m_splitter->setSizes({(std::max)(240, width()), 0});
    }
    updateSplitFocusStyles();
    if (m_primaryTabWidget && m_primaryTabWidget->currentWidget()) {
        m_primaryTabWidget->currentWidget()->setFocus();
    }
    if (wasActive) {
        emit splitStateChanged(false, m_splitOrientation);
    }
    emit currentChanged(currentIndex());
}

SourceCodeView* EditorTabManager::openFileInSplit(const QString& filePath, Qt::Orientation orientation) {
    if (!m_splitter || !m_secondaryTabWidget || filePath.trimmed().isEmpty()) return nullptr;
    QString resolvedPath = core::utils::SourcePathMapper::remapPath(
        filePath, core::ConfigManager::instance().sourceSubstitutions());
    if (!QFileInfo::exists(resolvedPath) && QFileInfo::exists(QStringLiteral("../") + resolvedPath)) {
        resolvedPath = QStringLiteral("../") + resolvedPath;
    }
    const QFileInfo resolvedInfo(resolvedPath);
    const QString absolutePath = resolveCanonicalOrAbsolutePath(resolvedPath);

    const int existingSecIdx = findTabIndexForPath(m_secondaryTabWidget, absolutePath);
    if (existingSecIdx >= 0) {
        ensureSplitVisible(orientation);
        m_secondaryTabWidget->setCurrentIndex(existingSecIdx);
        setFocusedPaneInternal(SplitPane::Secondary, true);
        auto* existingView = qobject_cast<SourceCodeView*>(m_secondaryTabWidget->widget(existingSecIdx));
        if (existingView) existingView->setFocus();
        return existingView;
    }

    QString targetCode;
    bool targetModified = false;
    bool targetInvalidUtf8 = false;
    bool targetUtf8Bom = false;
    const QList<SourceCodeView*> openMatches = viewsForFile(absolutePath);
    if (!openMatches.isEmpty() && openMatches.first()) {
        targetCode = openMatches.first()->toPlainText();
        targetModified = openMatches.first()->isModified();
        targetInvalidUtf8 = openMatches.first()->property("hasInvalidUtf8").toBool();
        targetUtf8Bom = openMatches.first()->property("hasUtf8Bom").toBool();
    } else {
        core::utils::SafeFileLoadOptions loadOpts;
        loadOpts.normalizeCrLf = true;
        loadOpts.allowBinary = false;
        loadOpts.allowInvalidUtf8 = true;
        const auto loaded = core::utils::SafeFileLoader::inspectAndRead(resolvedPath, loadOpts);
        if (!loaded.isOk()) {
            emit fileLoadWarning(absolutePath, loaded.errorMessage);
            return nullptr;
        }
        targetCode = loaded.text;
        targetInvalidUtf8 = loaded.hasInvalidUtf8;
        targetUtf8Bom = loaded.hasBom;
    }

    const qint64 largeLimit = SourceCodeView::isPlainDataFile(absolutePath) ? kLargeCsvPreviewThresholdBytes
                                                                            : SourceCodeView::kLargeFileThresholdBytes;
    const bool fastLargeOrData = resolvedInfo.exists() && resolvedInfo.size() >= largeLimit;

    const bool shareExistingEngine = (!openMatches.isEmpty() && openMatches.first() != nullptr);
    SourceCodeView* view = nullptr;
    if (shareExistingEngine) {
        if (auto* primaryVp = openMatches.first()->editorViewport()) {
            primaryVp->set_independent_selections(true);
        }
        view = new SourceCodeView(openMatches.first()->sharedBufferEngine(), m_secondaryTabWidget);
    } else {
        view = new SourceCodeView(m_secondaryTabWidget);
    }
    const QString baseTitle = resolvedInfo.fileName().isEmpty() ? QStringLiteral("split") : resolvedInfo.fileName();
    view->setProperty("absolutePath", absolutePath);
    view->setProperty("tabBaseTitle", baseTitle);
    view->setProperty("hasInvalidUtf8", targetInvalidUtf8);
    view->setProperty("hasUtf8Bom", targetUtf8Bom);
    if (fastLargeOrData) view->setLargeFileMode(true);
    view->setCurrentFile(absolutePath);
    if (!shareExistingEngine) {
        view->setSourceCode(targetCode);
    }
    view->setActiveFocusRank(m_activeFocusRank);
    view->setModified(targetModified);
    const bool prevRestoring = m_restoringBreakpoints;
    m_restoringBreakpoints = true;
    if (m_breakpointRestoreHook) m_breakpointRestoreHook(true);
    if (!openMatches.isEmpty() && openMatches.first()) {
        const auto existingMeta = openMatches.first()->breakpointVisualInfoMap();
        if (!existingMeta.isEmpty()) view->syncBreakpointMetadata(existingMeta);
        else view->setBreakpoints(openMatches.first()->breakpoints());
    } else {
        applyPersistedBreakpoints(view, absolutePath);
    }
    m_restoringBreakpoints = prevRestoring;
    if (m_breakpointRestoreHook) m_breakpointRestoreHook(prevRestoring);
    wireEditorView(view);

    const int secIdx = m_secondaryTabWidget->addTab(
        view, targetModified ? (QStringLiteral("● ") + baseTitle) : baseTitle);
    m_secondaryTabWidget->setTabToolTip(secIdx, absolutePath);
    ensureSplitVisible(orientation);
    m_secondaryTabWidget->setCurrentIndex(secIdx);
    setFocusedPaneInternal(SplitPane::Secondary, true);
    view->setFocus();
    return view;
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

void EditorTabManager::splitEditor(Qt::Orientation orientation) {
    if (!m_splitter || !m_secondaryTabWidget) return;

    auto* primaryView = qobject_cast<SourceCodeView*>(currentWidget());
    if (!primaryView) {
        if (m_secondaryTabWidget->count() == 0) {
            auto* emptyView = new SourceCodeView(m_secondaryTabWidget);
            emptyView->setProperty("tabBaseTitle", QStringLiteral("split"));
            emptyView->setActiveFocusRank(m_activeFocusRank);
            wireEditorView(emptyView);
            m_secondaryTabWidget->addTab(emptyView, QStringLiteral("split"));
        }
        ensureSplitVisible(orientation);
        setFocusedPaneInternal(SplitPane::Secondary, true);
        if (auto* sv = secondaryEditorView()) sv->setFocus();
        return;
    }

    const QString activePath = primaryView->property("absolutePath").toString();
    const QFileInfo fi(activePath);
    QString targetPath = activePath;
    QString targetCode = primaryView->toPlainText();
    bool targetModified = primaryView->isModified();

    if (fi.exists()) {
        const QString ext = fi.suffix().toLower();
        const bool isHdr = (ext == QStringLiteral("hpp") || ext == QStringLiteral("h") ||
                            ext == QStringLiteral("hxx") || ext == QStringLiteral("hh"));
        const QStringList exts = isHdr
                                     ? QStringList{QStringLiteral("cpp"), QStringLiteral("cxx"), QStringLiteral("cc"), QStringLiteral("c")}
                                     : QStringList{QStringLiteral("hpp"), QStringLiteral("h"), QStringLiteral("hxx"), QStringLiteral("hh")};
        for (const QString& e : exts) {
            const QString cand = fi.dir().filePath(fi.completeBaseName() + QLatin1Char('.') + e);
            if (!QFileInfo::exists(cand)) continue;
            const QString candCanonical = resolveCanonicalOrAbsolutePath(cand);
            const QList<SourceCodeView*> openCompanions = viewsForFile(candCanonical);
            if (!openCompanions.isEmpty() && openCompanions.first()) {
                targetPath = candCanonical;
                targetCode = openCompanions.first()->toPlainText();
                targetModified = openCompanions.first()->isModified();
                break;
            }
            core::utils::SafeFileLoadOptions compOpts;
            compOpts.normalizeCrLf = true;
            compOpts.allowBinary = false;
            const auto loaded = core::utils::SafeFileLoader::inspectAndRead(cand, compOpts);
            if (loaded.isOk()) {
                targetPath = candCanonical;
                targetCode = loaded.text;
                targetModified = false;
                break;
            }
        }
    }

    const int existingSecIdx = findTabIndexForPath(m_secondaryTabWidget, targetPath);
    if (m_splitActive && existingSecIdx >= 0) {
        auto* existingSecView = qobject_cast<SourceCodeView*>(m_secondaryTabWidget->widget(existingSecIdx));
        const bool alreadyShared =
            existingSecView && existingSecView->sharedBufferEngine() == primaryView->sharedBufferEngine();
        if (existingSecView && !alreadyShared && existingSecView->isModified()) {
            const auto choice = promptUnsavedDecision(targetPath);
            if (choice == QMessageBox::Save) {
                if (!existingSecView->saveToFile()) return;
                updateTabTitleForView(existingSecView);
                ensureSplitVisible(orientation);
                m_secondaryTabWidget->setCurrentIndex(existingSecIdx);
                setFocusedPaneInternal(SplitPane::Secondary, true);
                existingSecView->setFocus();
                return;
            }
            if (choice != QMessageBox::Discard) {
                return;
            }
            existingSecView->setSourceCode(targetCode);
            existingSecView->setModified(targetModified);
            updateTabTitleForView(existingSecView);
        }
        ensureSplitVisible(orientation);
        m_secondaryTabWidget->setCurrentIndex(existingSecIdx);
        setFocusedPaneInternal(SplitPane::Secondary, true);
        if (existingSecView) existingSecView->setFocus();
        return;
    }

    if (!targetPath.isEmpty()) {
        openFileInSplit(targetPath, orientation);
        return;
    }

    auto* fallbackView = new SourceCodeView(m_secondaryTabWidget);
    fallbackView->setProperty("tabBaseTitle", QStringLiteral("split"));
    fallbackView->setLanguageMode(primaryView->languageMode());
    fallbackView->setSourceCode(targetCode);
    fallbackView->setActiveFocusRank(m_activeFocusRank);
    fallbackView->setModified(targetModified);
    wireEditorView(fallbackView);
    const int idx = m_secondaryTabWidget->addTab(
        fallbackView, targetModified ? QStringLiteral("● split") : QStringLiteral("split"));
    ensureSplitVisible(orientation);
    m_secondaryTabWidget->setCurrentIndex(idx);
    setFocusedPaneInternal(SplitPane::Secondary, true);
    fallbackView->setFocus();
}

void EditorTabManager::closeSplit() {
    if (!m_secondaryTabWidget) return;
    if (m_splitActive) {
        for (int i = 0; i < m_secondaryTabWidget->count(); ++i) {
            if (!isPaneTabModified(m_secondaryTabWidget, i)) continue;
            m_secondaryTabWidget->setCurrentIndex(i);
            auto* view = qobject_cast<SourceCodeView*>(m_secondaryTabWidget->widget(i));
            const QString path = view ? view->property("absolutePath").toString() : QString();
            const auto choice = promptUnsavedDecision(path);
            if (choice == QMessageBox::Save) {
                if (!savePaneTab(m_secondaryTabWidget, i)) return;
            } else if (choice != QMessageBox::Discard) {
                return;
            }
            if (view) view->setModified(false);
        }
    }
    while (m_secondaryTabWidget->count() > 0) {
        QWidget* w = m_secondaryTabWidget->widget(0);
        const QString path = w ? w->property("absolutePath").toString() : QString();
        m_secondaryTabWidget->removeTab(0);
        if (w) {
            if (!path.isEmpty() && m_openPreviewTabs.value(path) == w) {
                m_openPreviewTabs.remove(path);
            }
            if (qobject_cast<SourceCodeView*>(w) && !path.isEmpty() && viewsForFile(path).isEmpty()) {
                gridlock::core::ClangdLspClient::instance().closeDocument(path);
            }
            w->deleteLater();
        }
    }
    const bool wasActive = m_splitActive;
    m_splitActive = false;
    m_focusedPane = SplitPane::Primary;
    m_secondaryTabWidget->hide();
    if (m_splitter) m_splitter->setSizes({(std::max)(240, width()), 0});
    updateSplitFocusStyles();
    if (m_primaryTabWidget && m_primaryTabWidget->currentWidget()) {
        m_primaryTabWidget->currentWidget()->setFocus();
    }
    if (wasActive) {
        emit splitStateChanged(false, m_splitOrientation);
    }
    emit currentChanged(currentIndex());
}

bool EditorTabManager::moveTabToOtherSplit(QTabWidget* sourceTabs, int tabIndex) {
    if (!sourceTabs || tabIndex < 0 || tabIndex >= sourceTabs->count()) return false;
    if (sourceTabs == m_primaryTabWidget && m_primaryTabWidget->count() <= 1 && !m_splitActive) {
        return false;
    }

    QTabWidget* destTabs = (sourceTabs == m_primaryTabWidget) ? m_secondaryTabWidget : m_primaryTabWidget;
    if (!destTabs) return false;

    QWidget* page = sourceTabs->widget(tabIndex);
    if (!page) return false;
    const QString title = sourceTabs->tabText(tabIndex);
    const QString toolTip = sourceTabs->tabToolTip(tabIndex);

    sourceTabs->removeTab(tabIndex);
    const int newIdx = destTabs->addTab(page, title);
    destTabs->setTabToolTip(newIdx, toolTip);
    syncPrimaryOpenFilesMap();

    if (destTabs == m_secondaryTabWidget) {
        ensureSplitVisible(m_splitActive ? m_splitOrientation : Qt::Horizontal);
        destTabs->setCurrentIndex(newIdx);
        setFocusedPaneInternal(SplitPane::Secondary, true);
    } else {
        destTabs->setCurrentIndex(newIdx);
        if (m_secondaryTabWidget->count() == 0) {
            collapseSecondaryPaneIfEmpty();
        } else {
            setFocusedPaneInternal(SplitPane::Primary, true);
        }
    }
    page->setFocus();
    return true;
}

SourceCodeView* EditorTabManager::openTabCopyInSplit(QTabWidget* sourceTabs,
                                                     int tabIndex,
                                                     Qt::Orientation orientation) {
    if (!sourceTabs || tabIndex < 0 || tabIndex >= sourceTabs->count()) return nullptr;
    QWidget* w = sourceTabs->widget(tabIndex);
    if (!w) return nullptr;
    const QString path = w->property("absolutePath").toString();
    if (!path.isEmpty()) {
        return openFileInSplit(path, orientation);
    }
    auto* srcView = qobject_cast<SourceCodeView*>(w);
    if (!srcView || !m_secondaryTabWidget) return nullptr;

    auto* copyView = new SourceCodeView(m_secondaryTabWidget);
    const QString baseTitle = tabBaseTitleForWidget(srcView);
    copyView->setProperty("tabBaseTitle", baseTitle);
    copyView->setLanguageMode(srcView->languageMode());
    copyView->setSourceCode(srcView->toPlainText());
    copyView->setActiveFocusRank(m_activeFocusRank);
    const bool modified = srcView->isModified();
    copyView->setModified(modified);
    copyView->setBreakpoints(srcView->breakpoints());
    copyView->syncBreakpointMetadata(srcView->breakpointVisualInfoMap());
    wireEditorView(copyView);

    const int idx = m_secondaryTabWidget->addTab(
        copyView, modified ? (QStringLiteral("● ") + baseTitle) : baseTitle);
    ensureSplitVisible(orientation);
    m_secondaryTabWidget->setCurrentIndex(idx);
    setFocusedPaneInternal(SplitPane::Secondary, true);
    copyView->setFocus();
    return copyView;
}

bool EditorTabManager::closeTabInPane(QTabWidget* tabWidget, int tabIndex) {
    if (!tabWidget || tabIndex < 0 || tabIndex >= tabWidget->count()) return false;
    if (isPaneTabModified(tabWidget, tabIndex)) {
        tabWidget->setCurrentIndex(tabIndex);
        auto* view = qobject_cast<SourceCodeView*>(tabWidget->widget(tabIndex));
        const QString filePath = view ? view->property("absolutePath").toString() : QString();
        const auto choice = promptUnsavedDecision(filePath);
        if (choice == QMessageBox::Save) {
            if (!savePaneTab(tabWidget, tabIndex)) return false;
        } else if (choice != QMessageBox::Discard) {
            return false;
        }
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

#ifdef GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND
    if (hasValidTab) {
        if (auto* pgView = qobject_cast<SourceCodeView*>(tabWidget->widget(effectiveIdx));
            pgView && pgView->property("isPlaygroundTab").toBool()) {
            QAction* reloadPgAct = menu->addAction(
                tr("Reload Playground Plugin (Ctrl+Alt+Shift+R)"), this, [this, pgView]() {
                    emit playgroundReloadRequested(pgView);
                });
            reloadPgAct->setObjectName(QStringLiteral("tabActionReloadPlaygroundPlugin"));
            QAction* unloadPgAct = menu->addAction(
                tr("Unload Playground Plugin"), this, [this, pgView]() {
                    emit playgroundUnloadRequested(pgView);
                });
            unloadPgAct->setObjectName(QStringLiteral("tabActionUnloadPlaygroundPlugin"));
            QAction* savePgAct = menu->addAction(
                tr("Save Playground As..."), this, [this, pgView]() {
                    emit playgroundSaveAsRequested(pgView);
                });
            savePgAct->setObjectName(QStringLiteral("tabActionSavePlaygroundAs"));
            menu->addSeparator();
        }
    }
#endif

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

    menu->addSeparator();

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
    QAction* splitRightAct = menu->addAction(tr("Split Editor Right (Ctrl+\\)"), this, [this]() { splitEditor(Qt::Horizontal); });
    splitRightAct->setObjectName(QStringLiteral("tabActionSplitEditorRight"));
    QAction* splitDownAct = menu->addAction(tr("Split Editor Down"), this, [this]() { splitEditor(Qt::Vertical); });
    splitDownAct->setObjectName(QStringLiteral("tabActionSplitEditorDown"));
    QAction* closeSplitAct = menu->addAction(tr("Close Split"), this, &EditorTabManager::closeSplit);
    closeSplitAct->setEnabled(m_splitActive);
    menu->addSeparator();
    QAction* openDisasmRightAct = menu->addAction(tr("Open Disassembly Split Right"), this, [this]() {
        emit disassemblySplitRequested(Qt::Horizontal);
    });
    openDisasmRightAct->setObjectName(QStringLiteral("tabActionOpenDisassemblySplitRight"));
    QAction* openDisasmDownAct = menu->addAction(tr("Open Disassembly Split Down"), this, [this]() {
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

void EditorTabManager::scheduleRecoverySnapshot(SourceCodeView* view) {
    if (!view || !view->isModified()) return;
    if (QGuiApplication::platformName() == QStringLiteral("offscreen") &&
        !QStandardPaths::isTestModeEnabled()) {
        return;
    }
    const QString path = view->property("absolutePath").toString();
    if (path.isEmpty()) return;
    QPointer<QTimer>& timerRef = m_recoveryTimers[view];
    if (!timerRef) {
        auto* timer = new QTimer(view);
        timer->setSingleShot(true);
        QPointer<SourceCodeView> guarded(view);
        connect(timer, &QTimer::timeout, this, [guarded]() {
            if (!guarded || !guarded->isModified()) return;
            const QString curPath = guarded->property("absolutePath").toString();
            if (curPath.isEmpty()) return;
            core::utils::BufferRecoveryEntry entry;
            entry.workspaceRoot = core::ConfigManager::instance().workspacePath();
            entry.originalPath = curPath;
            entry.utf8Content = guarded->toPlainText();
            entry.cursorLine = guarded->currentLineNumber();
            entry.cursorColumn = guarded->cursorColumnZeroBased();
            core::utils::BufferRecoveryJournal journal;
            (void)journal.recordSnapshot(entry);
        });
        const std::shared_ptr<bool> alive = m_alive;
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
    if (QGuiApplication::platformName() == QStringLiteral("offscreen") &&
        !QStandardPaths::isTestModeEnabled()) {
        return;
    }
    const QString path = view->property("absolutePath").toString();
    if (path.isEmpty()) return;
    core::utils::BufferRecoveryJournal journal;
    (void)journal.clearSnapshot(core::ConfigManager::instance().workspacePath(), path);
}

bool EditorTabManager::confirmCloseAllModifiedTabs() {
    for (QTabWidget* tabs : {m_primaryTabWidget, m_secondaryTabWidget}) {
        if (!tabs) continue;
        for (int i = 0; i < tabs->count(); ++i) {
            if (!isPaneTabModified(tabs, i)) continue;
            tabs->setCurrentIndex(i);
            auto* view = qobject_cast<SourceCodeView*>(tabs->widget(i));
            const QString filePath = view ? view->property("absolutePath").toString() : QString();
            const auto choice = promptUnsavedDecision(filePath);
            if (choice == QMessageBox::Save) {
                if (!savePaneTab(tabs, i)) return false;
            } else if (choice != QMessageBox::Discard) {
                return false;
            }
        }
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
}

bool EditorTabManager::jumpBack() {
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
