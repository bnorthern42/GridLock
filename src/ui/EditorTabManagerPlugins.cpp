/**
 * @file EditorTabManagerPlugins.cpp
 * @brief Bridges `EditorTabManager` with `PluginHostBridge` (`BufferExtensionStore` virtual buffers,
 *        cursor/selection synchronization, extmark repaints, and `BufReadPost` autocmds).
 */

#include "EditorTabManager.hpp"

#include <algorithm>

#include <QFileDialog>
#include <QFileInfo>
#include <QTextBlock>
#include <QTextCursor>

#include "../core/plugins/PluginHostBridge.hpp"
#include "../core/utils/SafeFileLoader.hpp"
#include "views/editor/SourceCodeView.hpp"

namespace gridlock::ui {

bool EditorTabManager::isVirtualOrPlaygroundTab(const QWidget* w) {
    if (!w) return false;
    const QString p = w->property("absolutePath").toString();
    return w->property("isPlaygroundTab").toBool() ||
           w->property("isVirtualPluginBuffer").toBool() ||
           p.startsWith(QStringLiteral("playground://")) ||
           p.startsWith(QStringLiteral("gridlock://"));
}

bool EditorTabManager::hasModifiedDiskTabs() const {
    for (const QTabWidget* tabs : {m_primaryTabWidget, m_secondaryTabWidget}) {
        if (!tabs) continue;
        for (int i = 0; i < tabs->count(); ++i) {
            if (isPaneTabModified(tabs, i) && !isVirtualOrPlaygroundTab(tabs->widget(i))) return true;
        }
    }
    return false;
}

SourceCodeView* EditorTabManager::viewForBufferId(uint64_t bufferId) const {
    if (bufferId == 0u) return nullptr;
    for (SourceCodeView* sv : openViews()) {
        if (sv && sv->bufferId() == bufferId) return sv;
    }
    return nullptr;
}

void EditorTabManager::onSourceViewCreatedForPlugins(SourceCodeView* view) {
    if (!view || !m_pluginBridge) return;
    view->setPluginHostBridge(m_pluginBridge);
    const QString path = view->currentFile();
    if (view->bufferId() == 0u && !path.isEmpty() && !path.startsWith(QStringLiteral("gridlock://"))) {
        const uint64_t bufId = m_pluginBridge->bufferStore()->registerOrUpdateFileBuffer(path, view->toPlainText());
        view->setBufferId(bufId);
        (void)m_pluginBridge->autocmdDispatcher()->dispatchBufferEvent(
            GRIDLOCK_AUTOCMD_BUF_READ_POST, bufId, path, 1u, 0u, false);
        view->reloadStyle();
    }
}

void EditorTabManager::materializeVirtualBufferTab(uint64_t bufferId,
                                                   const QString& uri,
                                                   const QString& title,
                                                   bool readOnly,
                                                   bool focusTab) {
    if (!m_pluginBridge || !m_primaryTabWidget || bufferId == 0u || uri.isEmpty()) return;
    const QString cleanTitle = title.trimmed().isEmpty() ? uri : title.trimmed();
    const QString text = m_pluginBridge->bufferStore()->fullText(bufferId);

    if (SourceCodeView* existing = viewForBufferId(bufferId)) {
        existing->setProperty("tabBaseTitle", cleanTitle);
        existing->applyPluginBufferText(text);
        existing->setReadOnly(readOnly);
        updateTabTitleForView(existing);
        if (focusTab) {
            setCurrentWidget(existing);
            existing->setFocus();
        }
        return;
    }

    auto* view = new SourceCodeView(m_primaryTabWidget);
    view->setProperty("absolutePath", uri);
    view->setProperty("tabBaseTitle", cleanTitle);
    view->setProperty("isVirtualPluginBuffer", true);
    view->setBufferId(bufferId);
    view->setPluginHostBridge(m_pluginBridge);
    view->setCurrentFile(uri);
    view->applyPluginBufferText(text);
    view->setReadOnly(readOnly);
    view->setActiveFocusRank(m_activeFocusRank);
    wireEditorView(view);

    const int idx = m_primaryTabWidget->addTab(view, cleanTitle);
    m_primaryTabWidget->setTabToolTip(idx, uri);
    m_openFiles[uri] = view;
    if (m_primaryTabWidget->tabBar() && m_primaryTabWidget->tabBar()->isHidden()) {
        m_primaryTabWidget->tabBar()->show();
    }
    if (focusTab) {
        setFocusedPaneInternal(SplitPane::Primary, false);
        setCurrentWidget(view);
        view->setFocus();
    }
}

void EditorTabManager::setPluginHostBridge(gridlock::core::plugins::PluginHostBridge* bridge) {
    for (const auto& c : m_pluginBridgeConns) QObject::disconnect(c);
    m_pluginBridgeConns.clear();
    m_pluginBridge = bridge;

    connect(this, &EditorTabManager::sourceViewCreated,
            this, &EditorTabManager::onSourceViewCreatedForPlugins, Qt::UniqueConnection);

    for (SourceCodeView* sv : openViews()) {
        if (!sv) continue;
        sv->setPluginHostBridge(bridge);
        if (bridge && sv->bufferId() == 0u && !sv->currentFile().isEmpty() &&
            !sv->currentFile().startsWith(QStringLiteral("gridlock://"))) {
            sv->setBufferId(bridge->bufferStore()->registerOrUpdateFileBuffer(sv->currentFile(), sv->toPlainText()));
        }
    }

    if (!bridge) return;
    auto* store = bridge->bufferStore();

    m_pluginBridgeConns.append(connect(this, &EditorTabManager::currentChanged, this, [this, store](int) {
        const SourceCodeView* active = currentSourceCodeView();
        store->setActiveBufferId(active ? active->bufferId() : 0u);
    }));

    m_pluginBridgeConns.append(connect(
        store, &core::plugins::BufferExtensionStore::virtualBufferOpened,
        this, &EditorTabManager::materializeVirtualBufferTab));

    m_pluginBridgeConns.append(connect(
        store, &core::plugins::BufferExtensionStore::bufferClosed,
        this, [this](uint64_t bufferId, const QString& uri) {
            for (QTabWidget* tabs : {m_primaryTabWidget, m_secondaryTabWidget}) {
                if (!tabs) continue;
                for (int i = tabs->count() - 1; i >= 0; --i) {
                    auto* sv = qobject_cast<SourceCodeView*>(tabs->widget(i));
                    if (sv && (sv->bufferId() == bufferId ||
                               (uri.startsWith(QStringLiteral("gridlock://")) && sv->currentFile() == uri))) {
                        closePaneTabUnchecked(tabs, i);
                    }
                }
            }
            collapseSecondaryPaneIfEmpty();
        }));

    m_pluginBridgeConns.append(connect(
        store, &core::plugins::BufferExtensionStore::bufferLinesChanged,
        this, [this](uint64_t bufferId, const QString& fullText) {
            for (SourceCodeView* sv : openViews()) {
                if (sv && sv->bufferId() == bufferId) sv->applyPluginBufferText(fullText);
            }
        }));

    m_pluginBridgeConns.append(connect(
        store, &core::plugins::BufferExtensionStore::bufferCursorRequested,
        this, [this](uint64_t bufferId, uint32_t lineOneBased, uint32_t colZeroBased) {
            for (SourceCodeView* sv : openViews()) {
                if (!sv || sv->bufferId() != bufferId || !sv->document()) continue;
                const int blkIdx = std::clamp(static_cast<int>(lineOneBased) - 1, 0,
                                              std::max(0, sv->document()->blockCount() - 1));
                const QTextBlock blk = sv->document()->findBlockByNumber(blkIdx);
                if (!blk.isValid()) continue;
                QTextCursor cur(blk);
                const int maxCol = std::max(0, blk.length() - 1);
                cur.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor,
                                 std::clamp(static_cast<int>(colZeroBased), 0, maxCol));
                sv->setTextCursor(cur);
            }
        }));

    m_pluginBridgeConns.append(connect(
        store, &core::plugins::BufferExtensionStore::bufferSelectionRequested,
        this, [this](uint64_t bufferId, uint32_t sl, uint32_t sc, uint32_t el, uint32_t ec) {
            for (SourceCodeView* sv : openViews()) {
                if (!sv || sv->bufferId() != bufferId || !sv->document()) continue;
                const int maxBlk = std::max(0, sv->document()->blockCount() - 1);
                const QTextBlock sb = sv->document()->findBlockByNumber(std::clamp(static_cast<int>(sl) - 1, 0, maxBlk));
                const QTextBlock eb = sv->document()->findBlockByNumber(std::clamp(static_cast<int>(el) - 1, 0, maxBlk));
                if (!sb.isValid() || !eb.isValid()) continue;
                QTextCursor cur(sb);
                cur.setPosition(sb.position() + std::clamp(static_cast<int>(sc), 0, std::max(0, sb.length() - 1)));
                cur.setPosition(eb.position() + std::clamp(static_cast<int>(ec), 0, std::max(0, eb.length() - 1)),
                                QTextCursor::KeepAnchor);
                sv->setTextCursor(cur);
            }
        }));

    m_pluginBridgeConns.append(connect(
        store, &core::plugins::BufferExtensionStore::bufferExtmarksChanged,
        this, [this](uint64_t bufferId) {
            for (SourceCodeView* sv : openViews()) {
                if (!sv || sv->bufferId() != bufferId) continue;
                sv->reloadStyle();
            }
        }));

    m_pluginBridgeConns.append(connect(
        bridge->diagnosticsStore(), &core::plugins::PluginDiagnosticsStore::diagnosticsChanged,
        this, [this](uint64_t bufferId) {
            for (SourceCodeView* sv : openViews()) {
                if (!sv || (bufferId != 0u && sv->bufferId() != bufferId)) continue;
                sv->reloadStyle();
            }
        }));

    for (const uint64_t vbufId : store->virtualBufferIds()) {
        materializeVirtualBufferTab(vbufId, store->uriForBuffer(vbufId), store->titleForBuffer(vbufId),
                                    store->isReadOnlyBuffer(vbufId), false);
    }
    if (const SourceCodeView* active = currentSourceCodeView()) {
        store->setActiveBufferId(active->bufferId());
    }
}

#ifdef GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND
SourceCodeView* EditorTabManager::openPlaygroundBuffer(const QString& uri,
                                                       const QString& title,
                                                       const QString& initialContent) {
    if (!m_primaryTabWidget || uri.isEmpty()) return nullptr;
    for (SourceCodeView* sv : openViews()) {
        if (sv && sv->currentFile() == uri) {
            setCurrentWidget(sv);
            return sv;
        }
    }
    auto* view = new SourceCodeView(m_primaryTabWidget);
    const QString cleanTitle = title.trimmed().isEmpty() ? uri : title.trimmed();
    view->setProperty("absolutePath", uri);
    view->setProperty("tabBaseTitle", cleanTitle);
    view->setProperty("isPlaygroundTab", true);
    if (!uri.startsWith(QStringLiteral("playground://")) &&
        !uri.startsWith(QStringLiteral("gridlock://"))) {
        view->setProperty("playgroundDiskPath", uri);
    }
    view->setCurrentFile(uri);
    view->setPlainText(initialContent);
    view->setReadOnly(false);
    if (view->document()) view->document()->setModified(false);
    view->setActiveFocusRank(m_activeFocusRank);
    wireEditorView(view);

    const int idx = m_primaryTabWidget->addTab(view, cleanTitle);
    m_primaryTabWidget->setTabToolTip(idx, uri);
    m_openFiles[uri] = view;
    if (m_primaryTabWidget->tabBar() && m_primaryTabWidget->tabBar()->isHidden()) {
        m_primaryTabWidget->tabBar()->show();
    }
    setFocusedPaneInternal(SplitPane::Primary, false);
    m_primaryTabWidget->setCurrentIndex(idx);
    return view;
}

bool EditorTabManager::savePlaygroundBuffer(SourceCodeView* view,
                                            bool forcePrompt,
                                            const QString& explicitPath) {
    if (!view || !view->document()) return false;
    QString targetPath = explicitPath.trimmed();
    if (targetPath.isEmpty() && !forcePrompt) {
        const QString bound = view->property("playgroundDiskPath").toString().trimmed();
        if (!bound.isEmpty()) {
            targetPath = bound;
        } else {
            const QString cur = view->currentFile().trimmed();
            if (!cur.isEmpty() && !cur.startsWith(QStringLiteral("playground://")) &&
                !cur.startsWith(QStringLiteral("gridlock://")) && QFileInfo(cur).isAbsolute()) {
                targetPath = cur;
            }
        }
    }
    if (targetPath.isEmpty()) {
        const bool isC = view->currentFile().endsWith(QStringLiteral(".c"), Qt::CaseInsensitive);
        const QString defName = isC ? QStringLiteral("scratch.c") : QStringLiteral("scratch.lua");
        const QString filter = isC
                                   ? tr("C99 Plugin (*.c);;Lua Plugin (*.lua);;All Files (*)")
                                   : tr("Lua Plugin (*.lua);;C99 Plugin (*.c);;All Files (*)");
        targetPath = QFileDialog::getSaveFileName(this, tr("Save Playground Script"), defName, filter);
        if (targetPath.isEmpty()) return false;
    }

    const auto wr = core::utils::SafeFileLoader::writeAtomicChecked(
        targetPath, view->toPlainText().toUtf8());
    if (!wr.isOk()) {
        emit fileLoadWarning(targetPath, wr.errorMessage);
        return false;
    }
    view->setProperty("playgroundDiskPath", targetPath);
    view->setProperty("tabBaseTitle", QFileInfo(targetPath).fileName());
    view->document()->setModified(false);
    updateTabTitleForView(view);
    return true;
}
#endif

}  // namespace gridlock::ui
