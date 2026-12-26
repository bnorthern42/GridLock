/**
 * @file EditorTabManagerSplits.cpp
 * @brief Independent secondary QTabWidget split management, active-pane focus chrome,
 *        and tab cross-pane migration for EditorTabManager.
 */

#include "EditorTabManager.hpp"

#include <algorithm>

#include <QColor>
#include <QDir>
#include <QFileInfo>
#include <QFontMetrics>
#include <QTabBar>

#include "../core/lsp/LspClientRegistry.hpp"
#include "../core/managers/ConfigManager.hpp"
#include "../core/managers/ThemeManager.hpp"
#include "../core/utils/SafeFileLoader.hpp"
#include "../core/utils/SourcePathMapper.hpp"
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
        auto* existingView = qobject_cast<SourceCodeView*>(m_secondaryTabWidget->widget(existingSecIdx));
        if (!m_isNavigatingJumpHistory) {
            if (auto* prev = currentSourceCodeView(); prev && prev != existingView && !prev->currentFile().isEmpty()) {
                recordCurrentCursorJump();
            }
        }
        ensureSplitVisible(orientation);
        m_secondaryTabWidget->setCurrentIndex(existingSecIdx);
        setFocusedPaneInternal(SplitPane::Secondary, true);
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

    if (!m_isNavigatingJumpHistory) {
        if (auto* prev = currentSourceCodeView();
            prev && !prev->currentFile().isEmpty() &&
            resolveCanonicalOrAbsolutePath(prev->currentFile()) != absolutePath) {
            recordCurrentCursorJump();
        }
    }

    const int secIdx = m_secondaryTabWidget->addTab(
        view, targetModified ? (QStringLiteral("● ") + baseTitle) : baseTitle);
    m_secondaryTabWidget->setTabToolTip(secIdx, absolutePath);
    ensureSplitVisible(orientation);
    m_secondaryTabWidget->setCurrentIndex(secIdx);
    setFocusedPaneInternal(SplitPane::Secondary, true);
    view->setFocus();
    return view;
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
                if (auto* client = gridlock::core::LspClientRegistry::instance().clientForFile(path)) {
                    client->closeDocument(path);
                }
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

}  // namespace gridlock::ui
