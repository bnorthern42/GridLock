/**
 * @file EditorTabManager.cpp
 * @brief Core document lifecycle, file loading, breakpoint synchronization, and dirty-tab checks
 *        for EditorTabManager. Split-pane management and tab context menus live in EditorTabManagerSplits.cpp.
 */

#include "EditorTabManager.hpp"
#include "../services/editor/HeaderSourceSwitcher.hpp"

#include <algorithm>

#include <QApplication>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QSet>
#include <QTabBar>
#include <QVBoxLayout>

#include "../core/lsp/ClangdLspClient.hpp"
#include "../core/lsp/FortlsLspClient.hpp"
#include "../core/lsp/WorkspaceEditApplier.hpp"
#include "../core/managers/ConfigManager.hpp"
#include "../core/managers/ThemeManager.hpp"
#include "../core/utils/SafeFileLoader.hpp"
#include "../core/utils/SourcePathMapper.hpp"
#include "utils/FileColorHighlightUi.hpp"
#include "views/editor/CsvTablePreviewWidget.hpp"
#include "views/editor/SourceCodeView.hpp"

namespace gridlock::ui {

QString EditorTabManager::resolveCanonicalOrAbsolutePath(const QString& filePath) {
    if (filePath.isEmpty()) return QString();
    QString resolvedPath = filePath;
    if (!QFileInfo::exists(resolvedPath) && QFileInfo::exists(QStringLiteral("../") + filePath)) {
        resolvedPath = QStringLiteral("../") + filePath;
    }
    const QFileInfo resolvedInfo(resolvedPath);
    return !resolvedInfo.canonicalFilePath().isEmpty()
               ? resolvedInfo.canonicalFilePath()
               : resolvedInfo.absoluteFilePath();
}

QString EditorTabManager::tabBaseTitleForWidget(const QWidget* w) {
    if (!w) return QStringLiteral("split");
    const QString customTitle = w->property("tabBaseTitle").toString();
    if (!customTitle.isEmpty()) return customTitle;
    const QString path = w->property("absolutePath").toString();
    const QString name = QFileInfo(path).fileName();
    return name.isEmpty() ? QStringLiteral("split") : name;
}

EditorTabManager::EditorTabManager(QWidget* parent)
    : QWidget(parent) {
    setObjectName(QStringLiteral("EditorTabManager"));
    setContentsMargins(0, 0, 0, 0);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    setupBreadcrumbBar(rootLayout);

    m_splitter = new QSplitter(Qt::Horizontal, this);
    m_splitter->setObjectName(QStringLiteral("EditorInternalSplitter"));
    m_splitter->setChildrenCollapsible(false);
    m_splitter->setHandleWidth(3);

    auto configureEditorTabWidget = [](QTabWidget* tw, const QString& objName) {
        tw->setObjectName(objName);
        tw->setDocumentMode(true);
        tw->setTabsClosable(true);
        tw->setMovable(true);
        if (auto* bar = tw->tabBar()) {
            bar->setUsesScrollButtons(true);
            bar->setElideMode(Qt::ElideNone);
        }
    };

    m_primaryTabWidget = new TintedEditorTabWidget(m_splitter);
    configureEditorTabWidget(m_primaryTabWidget, QStringLiteral("PrimaryEditorTabs"));

    m_secondaryTabWidget = new TintedEditorTabWidget(m_splitter);
    configureEditorTabWidget(m_secondaryTabWidget, QStringLiteral("SecondaryEditorTabs"));
    m_secondaryTabWidget->hide();

    m_splitter->addWidget(m_primaryTabWidget);
    m_splitter->addWidget(m_secondaryTabWidget);
    m_splitter->setStretchFactor(0, 1);
    m_splitter->setStretchFactor(1, 1);
    rootLayout->addWidget(m_splitter, 1);

    connect(m_primaryTabWidget, &QTabWidget::tabCloseRequested, this, &EditorTabManager::tabCloseRequested);
    connect(this, &EditorTabManager::tabCloseRequested, this, &EditorTabManager::onTabCloseRequested);
    connect(m_secondaryTabWidget, &QTabWidget::tabCloseRequested,
            this, &EditorTabManager::onSecondaryTabCloseRequested);

    connect(m_primaryTabWidget, &QTabWidget::currentChanged, this, [this](int idx) {
        syncPrimaryOpenFilesMap();
        if (idx >= 0) {
            setFocusedPaneInternal(SplitPane::Primary, false);
        }
        if (auto* view = qobject_cast<SourceCodeView*>(m_primaryTabWidget->widget(idx))) {
            core::WorkspaceEditApplier::registerOpenBuffer(view->currentFile(), &view->bufferEngine());
            view->refreshGitDiffGutter();
        }
        emit currentChanged(idx);
    });

    connect(m_secondaryTabWidget, &QTabWidget::currentChanged, this, [this](int idx) {
        if (m_splitActive && idx >= 0) {
            setFocusedPaneInternal(SplitPane::Secondary, false);
        }
        if (auto* view = qobject_cast<SourceCodeView*>(m_secondaryTabWidget->widget(idx))) {
            core::WorkspaceEditApplier::registerOpenBuffer(view->currentFile(), &view->bufferEngine());
            view->refreshGitDiffGutter();
        }
        emit currentChanged(currentIndex());
    });

    if (qApp) {
        connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* now) {
            if (!now) return;
            if (m_splitActive && m_secondaryTabWidget &&
                (now == m_secondaryTabWidget || m_secondaryTabWidget->isAncestorOf(now))) {
                setFocusedPaneInternal(SplitPane::Secondary, true);
            } else if (m_primaryTabWidget &&
                       (now == m_primaryTabWidget || m_primaryTabWidget->isAncestorOf(now))) {
                setFocusedPaneInternal(SplitPane::Primary, true);
            }
        });
    }

    auto installTabMenu = [this](QTabWidget* tabWidget) {
        if (!tabWidget || !tabWidget->tabBar()) return;
        QTabBar* bar = tabWidget->tabBar();
        bar->installEventFilter(this);
        bar->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(bar, &QWidget::customContextMenuRequested, this, [this, tabWidget](const QPoint& pos) {
            showTabBarContextMenu(tabWidget, pos);
        });
    };
    installTabMenu(m_primaryTabWidget);
    installTabMenu(m_secondaryTabWidget);

    updateSplitFocusStyles();
    refreshBreadcrumbBar();
}

EditorTabManager::~EditorTabManager() {
    *m_alive = false;
    for (const auto& c : m_pluginBridgeConns) QObject::disconnect(c);
    m_pluginBridgeConns.clear();
    m_recoveryTimers.clear();
}

void EditorTabManager::syncPrimaryOpenFilesMap() {
    m_openFiles.clear();
    if (!m_primaryTabWidget) return;
    for (int i = 0; i < m_primaryTabWidget->count(); ++i) {
        if (auto* view = qobject_cast<SourceCodeView*>(m_primaryTabWidget->widget(i))) {
            const QString path = view->property("absolutePath").toString();
            if (!path.isEmpty() && !m_openFiles.contains(path)) {
                m_openFiles.insert(path, view);
            }
        }
    }
}

void EditorTabManager::updateTabTitleForView(SourceCodeView* view) {
    if (!view) return;
    const bool modified = view->isModified();
    const QString base = tabBaseTitleForWidget(view);
    const QString label = modified ? (QStringLiteral("● ") + base) : base;
    const QIcon dirtyIcon = modified
                                ? core::ThemeManager::iconForRole(
                                      u"tab_dirty", QColor(core::ThemeManager::activePalette().accentHex))
                                : QIcon();
    for (QTabWidget* tabs : {m_primaryTabWidget, m_secondaryTabWidget}) {
        if (!tabs) continue;
        const int idx = tabs->indexOf(view);
        if (idx >= 0) {
            tabs->setTabText(idx, label);
            tabs->setTabIcon(idx, dirtyIcon);
        }
    }
}

void EditorTabManager::wireEditorView(SourceCodeView* view) {
    if (!view) return;
    view->installEventFilter(this);
    if (m_editorPluginMenuHook) view->setEditorPluginMenuHook(m_editorPluginMenuHook);
    if (m_breakpointPluginMenuHook) view->setBreakpointPluginMenuHook(m_breakpointPluginMenuHook);
    auto syncSiblingBreakpoints = [this, view](const QString& file) {
        if (!view) return;
        const QString path = !file.isEmpty() ? file : view->property("absolutePath").toString();
        for (SourceCodeView* sibling : viewsForFile(path)) {
            if (sibling && sibling != view) {
                sibling->setBreakpoints(view->breakpoints());
                sibling->syncBreakpointMetadata(view->breakpointVisualInfoMap());
            }
        }
    };
    connect(view, &SourceCodeView::modificationStateChanged, this, [this, view](bool modified) {
        updateTabTitleForView(view);
        if (modified) scheduleRecoverySnapshot(view);
        else clearRecoverySnapshotForView(view);
    });
    connect(view, &SourceCodeView::textChanged, this, [this, view]() {
        if (view && view->isModified()) scheduleRecoverySnapshot(view);
    });
    connect(view, &SourceCodeView::toggleBreakpointRequested, this, &EditorTabManager::toggleBreakpointRequested);
    connect(view, &SourceCodeView::breakpointToggled, this,
            [this, syncSiblingBreakpoints](const QString& f, int ln, bool isSet, const QString& cond) {
                syncSiblingBreakpoints(f);
                emit breakpointToggled(f, ln, isSet, cond);
            });
    connect(view, &SourceCodeView::rankBreakpointChanged, this,
            [this, syncSiblingBreakpoints](const QString& f, int ln, bool isSet, int rf, const QString& cond) {
                syncSiblingBreakpoints(f);
                emit rankBreakpointChanged(f, ln, isSet, rf, cond);
            });
    connect(view, &SourceCodeView::breakpointOptionsChanged, this,
            [syncSiblingBreakpoints](const QString& f, int, int, const QString&) { syncSiblingBreakpoints(f); });
    connect(view, &SourceCodeView::breakpointEnabledToggled, this,
            [syncSiblingBreakpoints](const QString& f, int, bool) { syncSiblingBreakpoints(f); });
    connect(view, &SourceCodeView::temporaryBreakpointInserted, this,
            [syncSiblingBreakpoints](const QString& f, int, const QString&, int) { syncSiblingBreakpoints(f); });
    connect(view, &SourceCodeView::breakpointCommandsChanged, this,
            [syncSiblingBreakpoints](const QString& f, int, const QStringList&) { syncSiblingBreakpoints(f); });
    connect(view, &SourceCodeView::openExecutionControlRequested, this, &EditorTabManager::openExecutionControlRequested);
    connect(view, &SourceCodeView::openTimepointHitLogRequested, this, &EditorTabManager::openTimepointHitLogRequested);
    connect(view, &SourceCodeView::timepointStatusMessage, this, &EditorTabManager::timepointStatusMessage);
    connect(view, &SourceCodeView::switchHeaderSourceRequested, this, [this](int splitMode) {
        recordCurrentCursorJump();
        if (splitMode == 1) {
            (void)switchHeaderSource(Qt::Horizontal);
        } else if (splitMode == 2) {
            (void)switchHeaderSource(Qt::Vertical);
        } else {
            (void)switchHeaderSource(std::nullopt);
        }
    });
    connect(view, &SourceCodeView::splitCommandRequested, this,
            [this](Qt::Orientation orient, const QString& filePath) {
                if (!filePath.trimmed().isEmpty()) {
                    (void)openFileInSplit(filePath.trimmed(), orient);
                } else {
                    splitEditor(orient);
                }
            });
    connect(view, &SourceCodeView::closeOtherPanesRequested, this, &EditorTabManager::closeSplitEditor);
    connect(view, &SourceCodeView::switchSplitPaneFocusRequested, this, [this]() {
        if (!m_splitActive) return;
        const SplitPane next = (m_focusedPane == SplitPane::Primary) ? SplitPane::Secondary : SplitPane::Primary;
        setFocusedPaneInternal(next, true);
        if (auto* v = currentSourceCodeView()) v->setFocus(Qt::ShortcutFocusReason);
    });
    connect(view, &SourceCodeView::jumpBackRequested, this, [this]() { (void)jumpBack(); });
    connect(view, &SourceCodeView::jumpForwardRequested, this, [this]() { (void)jumpForward(); });
    connect(view, &SourceCodeView::timepointPairCreated, this, &EditorTabManager::timepointPairCreated);
    connect(view, &SourceCodeView::timepointRemoved, this, &EditorTabManager::timepointRemoved);
    connect(view, &SourceCodeView::hoverVariableRequested, this, &EditorTabManager::hoverVariableRequested);
    connect(view, &SourceCodeView::hideHoverTooltip, this, &EditorTabManager::hideHoverTooltip);
    connect(view, &SourceCodeView::pinVariableRequested, this, &EditorTabManager::pinVariableRequested);
    connect(view, &SourceCodeView::definitionJumpRequested, this,
            [this](const QString& f, int line, int col) {
                recordCurrentCursorJump();
                navigateToLocation(f, line, col);
            });
    connect(view, &SourceCodeView::callHierarchyRequested, this, &EditorTabManager::callHierarchyRequested);
    connect(view, &SourceCodeView::typeHierarchyRequested, this, &EditorTabManager::typeHierarchyRequested);
    connect(view, &SourceCodeView::cursorPositionChanged, this, [this]() { refreshBreadcrumbBar(); });
    connect(view, &SourceCodeView::closeViewRequested, this, [this, view](bool force) { closeViewTab(view, force); });
    emit sourceViewCreated(view);
}

bool EditorTabManager::eventFilter(QObject* watched, QEvent* event) {
    if (event && (event->type() == QEvent::FocusIn || event->type() == QEvent::MouseButtonPress)) {
        auto* w = qobject_cast<QWidget*>(watched);
        if (w && m_splitActive && m_secondaryTabWidget &&
            (w == m_secondaryTabWidget || m_secondaryTabWidget->isAncestorOf(w))) {
            setFocusedPaneInternal(SplitPane::Secondary, true);
        } else if (w && m_primaryTabWidget &&
                   (w == m_primaryTabWidget || m_primaryTabWidget->isAncestorOf(w))) {
            setFocusedPaneInternal(SplitPane::Primary, true);
        }
    }
    return QWidget::eventFilter(watched, event);
}

SourceCodeView* EditorTabManager::openFile(const QString& filePath) {
    QString resolvedPath = core::utils::SourcePathMapper::remapPath(
        filePath, core::ConfigManager::instance().sourceSubstitutions());
    if (!QFileInfo::exists(resolvedPath) && QFileInfo::exists(QStringLiteral("../") + resolvedPath)) {
        resolvedPath = QStringLiteral("../") + resolvedPath;
    }
    const QFileInfo resolvedInfo(resolvedPath);
    const QString absolutePath = resolveCanonicalOrAbsolutePath(resolvedPath);

    const int existingPrimaryIdx = findTabIndexForPath(m_primaryTabWidget, absolutePath);
    if (existingPrimaryIdx >= 0) {
        setFocusedPaneInternal(SplitPane::Primary, false);
        m_primaryTabWidget->setCurrentIndex(existingPrimaryIdx);
        return qobject_cast<SourceCodeView*>(m_primaryTabWidget->widget(existingPrimaryIdx));
    }
    if (m_openPreviewTabs.contains(absolutePath)) {
        QWidget* preview = m_openPreviewTabs.value(absolutePath).data();
        if (preview && m_primaryTabWidget && m_primaryTabWidget->indexOf(preview) >= 0) {
            setFocusedPaneInternal(SplitPane::Primary, false);
            m_primaryTabWidget->setCurrentWidget(preview);
            return nullptr;
        }
        if (preview && m_secondaryTabWidget && m_secondaryTabWidget->indexOf(preview) >= 0) {
            setFocusedPaneInternal(SplitPane::Secondary, false);
            m_secondaryTabWidget->setCurrentWidget(preview);
            return nullptr;
        }
        m_openPreviewTabs.remove(absolutePath);
    }

    const auto precheck = core::utils::SafeFileLoader::inspectRegularFile(resolvedPath, 0);
    if (!precheck.isOk()) {
        emit fileLoadWarning(absolutePath, precheck.errorMessage);
        return nullptr;
    }

    const QString ext = resolvedInfo.suffix().toLower();
    if ((ext == QStringLiteral("csv") || ext == QStringLiteral("tsv")) && resolvedInfo.exists() &&
        resolvedInfo.size() >= kLargeCsvPreviewThresholdBytes) {
        auto* preview = new CsvTablePreviewWidget(m_primaryTabWidget);
        if (!preview->loadFile(absolutePath)) { delete preview; return nullptr; }
        preview->setProperty("absolutePath", absolutePath);
        connect(preview, &CsvTablePreviewWidget::openRawTextRequested, this, [this](const QString& p) { openRawTextPreview(p); });
        const int idx = m_primaryTabWidget->addTab(preview, resolvedInfo.fileName());
        m_primaryTabWidget->setTabToolTip(idx, absolutePath);
        m_openPreviewTabs[absolutePath] = preview;
        setFocusedPaneInternal(SplitPane::Primary, false);
        m_primaryTabWidget->setCurrentIndex(idx);
        if (m_primaryTabWidget->tabBar() && m_primaryTabWidget->tabBar()->isHidden()) m_primaryTabWidget->tabBar()->show();
        return nullptr;
    }

    const qint64 largeLimit = SourceCodeView::isPlainDataFile(absolutePath) ? kLargeCsvPreviewThresholdBytes
                                                                            : SourceCodeView::kLargeFileThresholdBytes;
    const bool fastLargeOrData = resolvedInfo.exists() && resolvedInfo.size() >= largeLimit;
    if (fastLargeOrData && resolvedInfo.size() > 2 * 1024 * 1024) return openRawTextPreview(absolutePath, 2 * 1024 * 1024);

    QString code;
    bool seedModified = false;
    bool hasInvalidUtf8 = false;
    bool hasUtf8Bom = false;
    const QList<SourceCodeView*> existingViews = viewsForFile(absolutePath);
    const bool shareExistingEngine = (!existingViews.isEmpty() && existingViews.first() != nullptr);
    if (shareExistingEngine) {
        seedModified = existingViews.first()->isModified();
        hasInvalidUtf8 = existingViews.first()->property("hasInvalidUtf8").toBool();
        hasUtf8Bom = existingViews.first()->property("hasUtf8Bom").toBool();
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
        code = loaded.text;
        hasInvalidUtf8 = loaded.hasInvalidUtf8;
        hasUtf8Bom = loaded.hasBom;
        if (hasInvalidUtf8) {
            emit fileLoadWarning(absolutePath, QStringLiteral("Invalid UTF-8 detected; lossy save requires confirmation."));
        }
    }

    SourceCodeView* view = nullptr;
    if (shareExistingEngine) {
        if (auto* siblingVp = existingViews.first()->editorViewport()) siblingVp->set_independent_selections(true);
        view = new SourceCodeView(existingViews.first()->sharedBufferEngine(), m_primaryTabWidget);
    } else {
        view = new SourceCodeView(m_primaryTabWidget);
    }
    view->setProperty("absolutePath", absolutePath);
    view->setProperty("tabBaseTitle", resolvedInfo.fileName());
    view->setProperty("hasInvalidUtf8", hasInvalidUtf8);
    view->setProperty("hasUtf8Bom", hasUtf8Bom);
    if (fastLargeOrData) view->setLargeFileMode(true);
    view->setCurrentFile(absolutePath);
    if (!shareExistingEngine) view->setSourceCode(code);
    view->setActiveFocusRank(m_activeFocusRank);
    view->setModified(seedModified);
    const bool prevRestoring = m_restoringBreakpoints;
    m_restoringBreakpoints = true;
    if (m_breakpointRestoreHook) m_breakpointRestoreHook(true);
    if (shareExistingEngine) {
        const auto existingMeta = existingViews.first()->breakpointVisualInfoMap();
        if (!existingMeta.isEmpty()) view->syncBreakpointMetadata(existingMeta);
        else view->setBreakpoints(existingViews.first()->breakpoints());
    } else {
        applyPersistedBreakpoints(view, absolutePath);
    }
    m_restoringBreakpoints = prevRestoring;
    if (m_breakpointRestoreHook) m_breakpointRestoreHook(prevRestoring);
    wireEditorView(view);

    const QString baseName = resolvedInfo.fileName();
    const int index = m_primaryTabWidget->addTab(
        view, seedModified ? (QStringLiteral("● ") + baseName) : baseName);
    m_primaryTabWidget->setTabToolTip(index, absolutePath);
    m_openFiles[absolutePath] = view;
    setFocusedPaneInternal(SplitPane::Primary, false);
    m_primaryTabWidget->setCurrentIndex(index);
    if (m_primaryTabWidget->tabBar() && m_primaryTabWidget->tabBar()->isHidden()) m_primaryTabWidget->tabBar()->show();
    return view;
}

SourceCodeView* EditorTabManager::openRawTextPreview(const QString& filePath, qint64 maxBytes) {
    const QFileInfo fi(filePath);
    const QString absolutePath = resolveCanonicalOrAbsolutePath(filePath);
    if (const int existingIdx = findTabIndexForPath(m_primaryTabWidget, absolutePath); existingIdx >= 0) {
        if (auto* existingView = qobject_cast<SourceCodeView*>(m_primaryTabWidget->widget(existingIdx))) {
            setFocusedPaneInternal(SplitPane::Primary, false);
            m_primaryTabWidget->setCurrentIndex(existingIdx);
            return existingView;
        }
    }
    core::utils::SafeFileLoadOptions previewOpts;
    previewOpts.maxBytes = (std::max<qint64>)(1024, maxBytes);
    previewOpts.allowTruncatedPreview = true;
    previewOpts.allowBinary = false;
    previewOpts.allowInvalidUtf8 = true;
    previewOpts.normalizeCrLf = true;
    const auto loaded = core::utils::SafeFileLoader::inspectAndRead(absolutePath, previewOpts);
    if (!loaded.isOk()) {
        emit fileLoadWarning(absolutePath, loaded.errorMessage);
        return nullptr;
    }
    const qint64 totalSize = loaded.fileSizeBytes;
    const bool truncated = loaded.truncated;
    QString text = loaded.text;
    if (truncated) {
        if (const qsizetype nl = text.lastIndexOf(QLatin1Char('\n')); nl > 0) text.truncate(nl + 1);
        text.append(QStringLiteral("\n--- [Truncated at %1 KB of %2 KB for responsive viewing] ---\n")
                        .arg(loaded.rawBytes.size() / 1024).arg(totalSize / 1024));
    }
    const QString baseTitle = truncated ? (fi.fileName() + QStringLiteral(" (Raw)")) : fi.fileName();
    auto* view = new SourceCodeView(m_primaryTabWidget);
    view->setProperty("absolutePath", absolutePath);
    view->setProperty("tabBaseTitle", baseTitle);
    view->setLargeFileMode(true);
    view->setCurrentFile(absolutePath);
    view->setSourceCode(text);
    view->setReadOnly(truncated);
    wireEditorView(view);
    const int idx = m_primaryTabWidget->addTab(view, baseTitle);
    m_primaryTabWidget->setTabToolTip(idx, absolutePath);
    m_openFiles[absolutePath] = view;
    setFocusedPaneInternal(SplitPane::Primary, false);
    m_primaryTabWidget->setCurrentIndex(idx);
    if (m_primaryTabWidget->tabBar() && m_primaryTabWidget->tabBar()->isHidden()) m_primaryTabWidget->tabBar()->show();
    return view;
}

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
