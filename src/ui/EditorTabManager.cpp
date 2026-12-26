/**
 * @file EditorTabManager.cpp
 * @brief Core container construction, view signal wiring, and file/preview opening for EditorTabManager.
 *        Tab queries/closing/saving/navigation live in EditorTabManagerTabs.cpp; split-pane management
 *        lives in EditorTabManagerSplits.cpp; breadcrumbs/context menus live in EditorTabManagerActions.cpp.
 */

#include "EditorTabManager.hpp"

#include <algorithm>

#include <QApplication>
#include <QEvent>
#include <QFileInfo>
#include <QTabBar>
#include <QVBoxLayout>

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
    view->setJumpHistoryQuery([this]() { return canJumpBack(); },
                              [this]() { return canJumpForward(); });
    if (m_debugHoverActiveQuery) {
        view->setDebugHoverActiveQuery(m_debugHoverActiveQuery);
    }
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
    connect(view, &SourceCodeView::findReferencesRequested, this, &EditorTabManager::findReferencesRequested);
    connect(view, &SourceCodeView::callHierarchyRequested, this, &EditorTabManager::callHierarchyRequested);
    connect(view, &SourceCodeView::typeHierarchyRequested, this, &EditorTabManager::typeHierarchyRequested);
    connect(view, &SourceCodeView::cursorPositionChanged, this, [this]() { refreshBreadcrumbBar(); });
    connect(view, &SourceCodeView::pluginOutlineChanged, this, [this]() {
        m_lastBreadcrumbValid = false;
        refreshBreadcrumbBar();
    });
    connect(view, &SourceCodeView::closeViewRequested, this, [this, view](bool force) { closeViewTab(view, force); });
    emit sourceViewCreated(view);
}

void EditorTabManager::setDebugHoverActiveQuery(std::function<bool()> query) {
    m_debugHoverActiveQuery = std::move(query);
    for (SourceCodeView* v : openViews()) {
        if (v) v->setDebugHoverActiveQuery(m_debugHoverActiveQuery);
    }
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
        auto* existingView = qobject_cast<SourceCodeView*>(m_primaryTabWidget->widget(existingPrimaryIdx));
        if (!m_isNavigatingJumpHistory) {
            if (auto* prev = currentSourceCodeView(); prev && prev != existingView && !prev->currentFile().isEmpty()) {
                recordCurrentCursorJump();
            }
        }
        setFocusedPaneInternal(SplitPane::Primary, false);
        m_primaryTabWidget->setCurrentIndex(existingPrimaryIdx);
        return existingView;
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

    if (!m_isNavigatingJumpHistory) {
        if (auto* prev = currentSourceCodeView();
            prev && !prev->currentFile().isEmpty() &&
            resolveCanonicalOrAbsolutePath(prev->currentFile()) != absolutePath) {
            recordCurrentCursorJump();
        }
    }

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
            if (!m_isNavigatingJumpHistory) {
                if (auto* prev = currentSourceCodeView(); prev && prev != existingView && !prev->currentFile().isEmpty()) {
                    recordCurrentCursorJump();
                }
            }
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
    if (!m_isNavigatingJumpHistory) {
        if (auto* prev = currentSourceCodeView();
            prev && !prev->currentFile().isEmpty() &&
            resolveCanonicalOrAbsolutePath(prev->currentFile()) != absolutePath) {
            recordCurrentCursorJump();
        }
    }
    const int idx = m_primaryTabWidget->addTab(view, baseTitle);
    m_primaryTabWidget->setTabToolTip(idx, absolutePath);
    m_openFiles[absolutePath] = view;
    setFocusedPaneInternal(SplitPane::Primary, false);
    m_primaryTabWidget->setCurrentIndex(idx);
    if (m_primaryTabWidget->tabBar() && m_primaryTabWidget->tabBar()->isHidden()) m_primaryTabWidget->tabBar()->show();
    return view;
}

}  // namespace gridlock::ui
