/**
 * @file EditorTabManagerTabs.cpp
 * @brief Tab queries, closing, saving, navigation, header/source switching, and cross-tab sync
 *        for EditorTabManager.
 */

#include "EditorTabManager.hpp"

#include <algorithm>
#include <utility>

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPointer>
#include <QSet>

#include "../core/lsp/ClangdLspClient.hpp"
#include "../core/lsp/FortlsLspClient.hpp"
#include "../core/managers/ThemeManager.hpp"
#include "../services/editor/HeaderSourceSwitcher.hpp"
#include "views/editor/SourceCodeView.hpp"

namespace gridlock::ui {

SourceCodeView* EditorTabManager::currentSourceCodeView() {
    return const_cast<SourceCodeView*>(std::as_const(*this).currentSourceCodeView());
}

const SourceCodeView* EditorTabManager::currentSourceCodeView() const {
    if (m_splitActive && m_secondaryTabWidget) {
        QWidget* fw = QApplication::focusWidget();
        if (fw && (fw == m_secondaryTabWidget || m_secondaryTabWidget->isAncestorOf(fw))) {
            if (auto* sv = qobject_cast<SourceCodeView*>(m_secondaryTabWidget->currentWidget())) {
                return sv;
            }
        }
        if (fw && m_primaryTabWidget &&
            (fw == m_primaryTabWidget || m_primaryTabWidget->isAncestorOf(fw))) {
            if (auto* pv = qobject_cast<SourceCodeView*>(m_primaryTabWidget->currentWidget())) {
                return pv;
            }
        }
        if (m_focusedPane == SplitPane::Secondary) {
            if (auto* sv = qobject_cast<SourceCodeView*>(m_secondaryTabWidget->currentWidget())) {
                return sv;
            }
        }
    }
    if (m_primaryTabWidget) {
        if (auto* pv = qobject_cast<SourceCodeView*>(m_primaryTabWidget->currentWidget())) {
            return pv;
        }
    }
    return secondaryEditorView();
}

QString EditorTabManager::activeFilePath() const {
    if (auto* view = currentSourceCodeView()) {
        const QString prop = view->property("absolutePath").toString();
        return !prop.isEmpty() ? prop : view->currentFile();
    }
    const QTabWidget* activeTabs =
        (m_splitActive && m_focusedPane == SplitPane::Secondary) ? m_secondaryTabWidget : m_primaryTabWidget;
    if (activeTabs && activeTabs->currentWidget()) {
        return activeTabs->currentWidget()->property("absolutePath").toString();
    }
    return QString();
}

SourceCodeView* EditorTabManager::getSourceCodeViewForFile(const QString& filePath) {
    const QList<SourceCodeView*> matches = viewsForFile(filePath);
    return matches.isEmpty() ? nullptr : matches.first();
}

const SourceCodeView* EditorTabManager::getSourceCodeViewForFile(const QString& filePath) const {
    const QList<SourceCodeView*> matches = viewsForFile(filePath);
    return matches.isEmpty() ? nullptr : matches.first();
}

QList<SourceCodeView*> EditorTabManager::viewsForFile(const QString& filePath) const {
    QList<SourceCodeView*> views;
    if (filePath.isEmpty()) return views;
    const QString absolutePath = resolveCanonicalOrAbsolutePath(filePath);
    auto matchesPath = [&](SourceCodeView* v) {
        if (!v) return false;
        const QString propPath = v->property("absolutePath").toString();
        const QString curPath = v->currentFile();
        return propPath == absolutePath || curPath == absolutePath || curPath == filePath ||
               (!curPath.isEmpty() && QFileInfo(curPath).canonicalFilePath() == absolutePath);
    };
    for (const QTabWidget* tabs : {m_primaryTabWidget, m_secondaryTabWidget}) {
        if (!tabs) continue;
        for (int i = 0; i < tabs->count(); ++i) {
            auto* v = qobject_cast<SourceCodeView*>(tabs->widget(i));
            if (matchesPath(v) && !views.contains(v)) {
                views.append(v);
            }
        }
    }
    return views;
}

void EditorTabManager::clearAllExecutionLines() {
    for (SourceCodeView* v : openViews()) {
        if (v) v->highlightExecutionLine(-1);
    }
}

void EditorTabManager::closePaneTabUnchecked(QTabWidget* tabWidget, int index) {
    if (!tabWidget || index < 0 || index >= tabWidget->count()) return;
    QWidget* w = tabWidget->widget(index);
    if (!w) return;
    const QString path = w->property("absolutePath").toString();
    tabWidget->removeTab(index);
    if (tabWidget == m_primaryTabWidget) {
        syncPrimaryOpenFilesMap();
    }
    if (!path.isEmpty() && m_openPreviewTabs.value(path) == w) {
        m_openPreviewTabs.remove(path);
    }
    if (auto* sv = qobject_cast<SourceCodeView*>(w); sv && !path.isEmpty() && viewsForFile(path).isEmpty()) {
        clearRecoverySnapshotForView(sv);
        if (gridlock::core::FortlsLspClient::isFortranFile(path)) {
            gridlock::core::FortlsLspClient::instance().closeDocument(path);
        } else {
            gridlock::core::ClangdLspClient::instance().closeDocument(path);
        }
        emit fileClosed(path);
    }
    w->deleteLater();
    if (tabWidget == m_secondaryTabWidget) {
        collapseSecondaryPaneIfEmpty();
    }
}

bool EditorTabManager::closeTabsForFile(const QString& filePath) {
    const QString targetAbs = QFileInfo(filePath).absoluteFilePath();
    if (targetAbs.isEmpty()) return false;
    bool closedAny = false;
    for (QTabWidget* pane : {m_secondaryTabWidget, m_primaryTabWidget}) {
        if (!pane) continue;
        for (int i = pane->count() - 1; i >= 0; --i) {
            QWidget* w = pane->widget(i);
            if (!w) continue;
            const QString tabAbs = QFileInfo(w->property("absolutePath").toString()).absoluteFilePath();
            if (tabAbs == targetAbs) {
                closePaneTabUnchecked(pane, i);
                closedAny = true;
            }
        }
    }
    return closedAny;
}

bool EditorTabManager::hasOpenPreviewTab(const QString& filePath) const {
    const QString targetAbs = QFileInfo(filePath).absoluteFilePath();
    return !m_openPreviewTabs.value(targetAbs).isNull();
}

void EditorTabManager::closeTabUnchecked(int index) {
    closePaneTabUnchecked(m_primaryTabWidget, index);
}

QMessageBox::StandardButton EditorTabManager::promptUnsavedDecision(const QString& filePath) const {
    if (m_unsavedPromptHandler) return m_unsavedPromptHandler(filePath);
    if (QGuiApplication::platformName() == QStringLiteral("offscreen")) return QMessageBox::Discard;
    const QString name = filePath.isEmpty() ? QStringLiteral("Untitled") : QFileInfo(filePath).fileName();
    return QMessageBox::warning(
        const_cast<EditorTabManager*>(this), QStringLiteral("Unsaved Changes"),
        QStringLiteral("Save changes to \"%1\" before closing?").arg(name),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
}

void EditorTabManager::onTabCloseRequested(int index) {
    closeTabInPane(m_primaryTabWidget, index);
}

void EditorTabManager::onSecondaryTabCloseRequested(int index) {
    closeTabInPane(m_secondaryTabWidget, index);
}

void EditorTabManager::clearAllTabs() {
    while (m_primaryTabWidget && m_primaryTabWidget->count() > 0) {
        closePaneTabUnchecked(m_primaryTabWidget, 0);
    }
    while (m_secondaryTabWidget && m_secondaryTabWidget->count() > 0) {
        if (auto* sv = qobject_cast<SourceCodeView*>(m_secondaryTabWidget->widget(0))) {
            sv->setModified(false);
        }
        closePaneTabUnchecked(m_secondaryTabWidget, 0);
    }
    if (m_splitActive) {
        closeSplit();
    }
}

bool EditorTabManager::isPaneTabModified(const QTabWidget* tabWidget, int index) const {
    if (!tabWidget || index < 0 || index >= tabWidget->count()) return false;
    auto* view = qobject_cast<SourceCodeView*>(tabWidget->widget(index));
    return view && view->isModified();
}

bool EditorTabManager::isTabModified(int index) const {
    return isPaneTabModified(m_primaryTabWidget, index);
}

bool EditorTabManager::savePaneTab(QTabWidget* tabWidget, int index) {
    if (!tabWidget || index < 0 || index >= tabWidget->count()) return false;
    auto* view = qobject_cast<SourceCodeView*>(tabWidget->widget(index));
    if (!view) return false;
    if (view->property("hasInvalidUtf8").toBool() && !view->property("allowLossyUtf8Save").toBool()) {
        const QString path = view->property("absolutePath").toString();
        if (QGuiApplication::platformName() == QStringLiteral("offscreen")) {
            emit fileLoadWarning(path, QStringLiteral("Refused silent lossy UTF-8 save."));
            return false;
        }
        const auto choice = QMessageBox::warning(
            this, QStringLiteral("Lossy UTF-8 Save Warning"),
            QStringLiteral("\"%1\" originally contained invalid UTF-8 bytes. Saving as UTF-8 will replace them with U+FFFD. Continue?")
                .arg(QFileInfo(path).fileName()),
            QMessageBox::Save | QMessageBox::Cancel, QMessageBox::Cancel);
        if (choice != QMessageBox::Save) return false;
        view->setProperty("allowLossyUtf8Save", true);
    }
    if (!view->saveToFile()) return false;
    clearRecoverySnapshotForView(view);
    updateTabTitleForView(view);
    const auto sharedEng = view->sharedBufferEngine();
    for (auto* sib : viewsForFile(view->property("absolutePath").toString())) {
        if (sib && sib != view && sib->sharedBufferEngine() == sharedEng) { sib->setModified(false); clearRecoverySnapshotForView(sib); updateTabTitleForView(sib); }
    }
    return true;
}

bool EditorTabManager::saveTab(int index) {
    return savePaneTab(m_primaryTabWidget, index);
}

bool EditorTabManager::hasModifiedTabs() const {
    for (const QTabWidget* tabs : {m_primaryTabWidget, m_secondaryTabWidget}) {
        if (!tabs) continue;
        for (int i = 0; i < tabs->count(); ++i) {
            if (isPaneTabModified(tabs, i)) return true;
        }
    }
    return false;
}

int EditorTabManager::saveAllModifiedTabs() {
    int savedCount = 0;
    for (QTabWidget* tabs : {m_primaryTabWidget, m_secondaryTabWidget}) {
        if (!tabs) continue;
        for (int i = 0; i < tabs->count(); ++i) {
            if (isPaneTabModified(tabs, i) && !isVirtualOrPlaygroundTab(tabs->widget(i)) && savePaneTab(tabs, i)) {
                ++savedCount;
            }
        }
    }
    return savedCount;
}

bool EditorTabManager::switchHeaderSource(std::optional<Qt::Orientation> splitOrientation) {
    auto* view = currentSourceCodeView();
    if (!view) return false;
    const QString activePath = view->property("absolutePath").toString();
    const QFileInfo fi(activePath);
    if (!fi.exists()) return false;

    QStringList openPaths;
    for (SourceCodeView* v : openViews()) {
        if (!v) continue;
        const QString p = v->property("absolutePath").toString();
        if (!p.isEmpty()) openPaths.append(p);
    }

    const QString companion = services::editor::HeaderSourceSwitcher::resolveCompanion(
        activePath, QDir::currentPath(), openPaths, true);
    if (companion.isEmpty()) {
        emit timepointStatusMessage(
            tr("No companion header/source file found for '%1'.").arg(fi.fileName()));
        return false;
    }

    if (splitOrientation.has_value()) {
        return openFileInSplit(companion, *splitOrientation) != nullptr;
    }
    if (m_splitActive && m_focusedPane == SplitPane::Secondary) {
        return openFileInSplit(companion, m_splitOrientation) != nullptr;
    }
    return openFile(companion) != nullptr;
}

SourceCodeView* EditorTabManager::navigateToLocation(const QString& filePath, int oneBasedLine, int zeroBasedColumn) {
    SourceCodeView* view = (m_splitActive && m_focusedPane == SplitPane::Secondary)
                               ? openFileInSplit(filePath, m_splitOrientation)
                               : openFile(filePath);
    if (!view) return nullptr;

    const int targetLine = std::clamp(oneBasedLine, 1, (std::max)(1, view->blockCount()));
    view->setCursorPosition(targetLine, (std::max)(0, zeroBasedColumn));
    view->ensureCursorVisible();
    view->highlightCurrentLine(targetLine);
    view->setFocus();
    emit definitionJumpRequested(view->currentFile(), (std::max)(1, oneBasedLine), (std::max)(0, zeroBasedColumn));
    return view;
}

void EditorTabManager::rehighlightAllTabs() {
    for (SourceCodeView* view : openViews()) {
        if (!view) continue;
        const QPointer<SourceCodeView> guarded(view);
        gridlock::core::ThemeManager::syncOrDeferTheme(view, [guarded]() {
            if (guarded) guarded->reloadStyle();
        });
    }
    updateSplitFocusStyles();
    refreshBreadcrumbBar();
}

void EditorTabManager::setActiveFocusRank(int rankId) {
    m_activeFocusRank = (std::max)(0, rankId);
    for (SourceCodeView* view : openViews()) {
        if (view) view->setActiveFocusRank(m_activeFocusRank);
    }
}

QList<SourceCodeView*> EditorTabManager::openViews() const {
    QList<SourceCodeView*> views;
    for (const QTabWidget* tabs : {m_primaryTabWidget, m_secondaryTabWidget}) {
        if (!tabs) continue;
        for (int i = 0; i < tabs->count(); ++i) {
            if (auto* v = qobject_cast<SourceCodeView*>(tabs->widget(i)); v && !views.contains(v)) {
                views.append(v);
            }
        }
    }
    return views;
}

void EditorTabManager::setPluginMenuHooks(EditorPluginMenuHook editorHook, BreakpointPluginMenuHook breakpointHook) {
    m_editorPluginMenuHook = std::move(editorHook);
    m_breakpointPluginMenuHook = std::move(breakpointHook);
    for (SourceCodeView* v : openViews()) {
        if (v) {
            v->setEditorPluginMenuHook(m_editorPluginMenuHook);
            v->setBreakpointPluginMenuHook(m_breakpointPluginMenuHook);
        }
    }
}

void EditorTabManager::setInlineVariableValues(const QHash<QString, QString>& varValues) {
    QSet<SourceCodeView*> updated;
    if (auto* cur = currentSourceCodeView()) {
        cur->setInlineVariableValues(varValues);
        updated.insert(cur);
        const QString path = cur->property("absolutePath").toString().isEmpty() ? cur->currentFile() : cur->property("absolutePath").toString();
        for (SourceCodeView* v : viewsForFile(path)) {
            if (v && !updated.contains(v)) {
                v->setInlineVariableValues(varValues);
                updated.insert(v);
            }
        }
    }
    for (SourceCodeView* v : openViews()) {
        if (v && v->executionLine() > 0 && !updated.contains(v)) {
            v->setInlineVariableValues(varValues);
            updated.insert(v);
        }
    }
}

void EditorTabManager::mergeInlineVariableValue(const QString& key, const QString& val) {
    QSet<SourceCodeView*> updated;
    if (auto* cur = currentSourceCodeView()) {
        cur->mergeInlineVariableValue(key, val);
        updated.insert(cur);
        const QString path = cur->property("absolutePath").toString().isEmpty() ? cur->currentFile() : cur->property("absolutePath").toString();
        for (SourceCodeView* v : viewsForFile(path)) {
            if (v && !updated.contains(v)) {
                v->mergeInlineVariableValue(key, val);
                updated.insert(v);
            }
        }
    }
    for (SourceCodeView* v : openViews()) {
        if (v && v->executionLine() > 0 && !updated.contains(v)) {
            v->mergeInlineVariableValue(key, val);
            updated.insert(v);
        }
    }
}

void EditorTabManager::clearInlineVariableValues() {
    for (SourceCodeView* v : openViews()) {
        if (v) v->clearInlineVariableValues();
    }
}

void EditorTabManager::setCurrentIndex(int index) {
    setFocusedPaneInternal(SplitPane::Primary, false);
    if (m_primaryTabWidget) m_primaryTabWidget->setCurrentIndex(index);
}

void EditorTabManager::setCurrentWidget(QWidget* w) {
    if (m_splitActive && m_secondaryTabWidget && m_secondaryTabWidget->indexOf(w) >= 0) {
        setFocusedPaneInternal(SplitPane::Secondary, false);
        m_secondaryTabWidget->setCurrentWidget(w);
        return;
    }
    setFocusedPaneInternal(SplitPane::Primary, false);
    if (m_primaryTabWidget) m_primaryTabWidget->setCurrentWidget(w);
}

void EditorTabManager::setTabText(int index, const QString& text) {
    if (m_primaryTabWidget) m_primaryTabWidget->setTabText(index, text);
}

void EditorTabManager::setDocumentMode(bool enabled) {
    if (m_primaryTabWidget) m_primaryTabWidget->setDocumentMode(enabled);
    if (m_secondaryTabWidget) m_secondaryTabWidget->setDocumentMode(enabled);
}

}  // namespace gridlock::ui
