/**
 * @file MainWindowPluginSurfaces.cpp
 * @brief Mounts declarative v2.0 plugin UI surfaces (`gridlock_ui_api_t`): bottom/right panels,
 *        anchored floating popups, status-bar segments, non-blocking input prompts, host sinks, and playground wiring.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"

#include <algorithm>
#include <memory>

#include <QAbstractItemView>
#include <QColor>
#include <QDialog>
#include <QDockWidget>
#include <QFrame>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPlainTextEdit>
#include <QPointer>
#include <QStatusBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>

#include "../../core/managers/ThemeManager.hpp"
#include "../../core/plugins/PluginHostBridge.hpp"
#include "../../core/plugins/loader/PluginManager.hpp"
#include "../../core/plugins/ui_surfaces/PluginCanvasWidget.hpp"
#include "../EditorTabManager.hpp"
#include "../docks/BuildDiagnosticsDockWidget.hpp"
#include "../views/CodeDiagnosticsPanel.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../widgets/CaliperReportWidget.hpp"
#include "../widgets/DetachablePaneHost.hpp"
#include "../widgets/PaneLayoutController.hpp"
#include "../widgets/caliper/CaliperProfileModel.hpp"
#include "../widgets/caliper/CaliperProfilerView.hpp"
#ifdef GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND
#include <QFile>
#include <QFileInfo>
#include <QShortcut>
#include "../../core/plugins/playground/PluginPlaygroundRunner.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"
#include "../widgets/plugins/PluginPlaygroundSidebarWidget.hpp"
#endif

namespace gridlock::ui {

namespace plugin_surfaces {
QColor resolveSurfaceColorToken(const QString& colorToken,
                                const gridlock::core::ThemeManager::ThemePalette& pal);
QString buildStatusSegmentStyleSheet(const gridlock::core::ThemeManager::ThemePalette& pal,
                                     const QString& colorToken);
void applyFloatingPanelChromeStyle(QDialog* dlg, const gridlock::core::ThemeManager::ThemePalette& pal);
QWidget* createDeclarativePanelWidget(uint64_t panelId,
                                      const gridlock::core::plugins::DeclarativePanelInfo& info,
                                      gridlock::core::plugins::PluginPanelModel* model,
                                      gridlock::core::plugins::DeclarativeUiRegistry* uiReg,
                                      gridlock::core::plugins::BufferExtensionStore* bufStore,
                                      QWidget* parent);
QDialog* createFloatingPanelDialog(QWidget* owner,
                                   uint64_t panelId,
                                   const QString& panelKey,
                                   const QString& tabTitle,
                                   QWidget* panelWidget,
                                   gridlock::core::plugins::DeclarativeUiRegistry* uiReg);
QFrame* createDeclarativePopupFrame(QMainWindow* owner,
                                    EditorTabManager* editorTabManager,
                                    uint64_t popupId,
                                    const gridlock::core::plugins::DeclarativePopupSpec& spec);
void restyleDeclarativePopupFrame(QFrame* frame,
                                  uint64_t popupId,
                                  bool border,
                                  const gridlock::core::ThemeManager::ThemePalette& pal);
void showDeclarativePromptDialog(QWidget* owner,
                                 gridlock::core::plugins::DeclarativeUiRegistry* uiReg,
                                 uint64_t promptId,
                                 const QString& title,
                                 const QString& label,
                                 const QString& defaultValue,
                                 const QString& placeholder);
CaliperRun convertPluginProfileDatasetToCaliperRun(const gridlock::core::plugins::PluginProfileDataset& ds);
}  // namespace plugin_surfaces

namespace {

struct DeclarativeSurfaceState {
  QHash<uint64_t, QPointer<QWidget>> panelWidgets;
  QHash<uint64_t, QPointer<DetachablePaneHost>> bottomPanelHosts;
  QHash<uint64_t, QPointer<QDialog>> floatingPanelDialogs;
  QHash<uint64_t, GridLockPanelDockArea> panelDockAreas;
  QHash<uint64_t, QPointer<QFrame>> popupFrames;
  QHash<uint64_t, bool> popupBorders;
  QHash<QString, QPointer<QToolButton>> statusSegments;
  QHash<QString, QString> statusColorTokens;
  QPointer<QDockWidget> rightPanelDock;
  QPointer<QTabWidget> rightPanelTabs;
};

}  // namespace

void MainWindow::initializeDeclarativePluginSurfaces(gridlock::core::plugins::PluginHostBridge* bridge) {
  if (!bridge || !bridge->uiRegistry()) return;
  auto* uiReg = bridge->uiRegistry();
  auto* bufStore = bridge->bufferStore();
  QPointer<gridlock::core::plugins::DeclarativeUiRegistry> safeUiReg(uiReg);
  QPointer<gridlock::core::plugins::BufferExtensionStore> safeBufStore(bufStore);
  auto state = std::make_shared<DeclarativeSurfaceState>();

  auto ensureRightPanelDock = [this, state]() -> QTabWidget* {
    if (state->rightPanelTabs) return state->rightPanelTabs.data();
    auto* dock = new QDockWidget(tr("Plugin Panels"), this);
    dock->setObjectName(QStringLiteral("PluginPanelsRightDock"));
    dock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea | Qt::BottomDockWidgetArea);
    auto* tabs = new QTabWidget(dock);
    tabs->setObjectName(QStringLiteral("PluginRightRailTabs"));
    tabs->setDocumentMode(true);
    dock->setWidget(tabs);
    setupDockTitleBar(dock, QStringLiteral("PLUGIN PANELS"));
    m_state->zen.dockHomeSlots.insert(dock, {nullptr, -1, Qt::RightDockWidgetArea});
    addDockWidget(Qt::RightDockWidgetArea, dock);
    registerManagedSidebarDock(dock, QStringLiteral("plugins.panels"), tr("Plugin Panels"));
    state->rightPanelDock = dock;
    state->rightPanelTabs = tabs;
    return tabs;
  };

  auto mountOrUpdatePanel = [this, bridge, safeUiReg, safeBufStore, state, ensureRightPanelDock](uint64_t panelId) {
    if (m_state->debug.isShuttingDown || m_state->debug.isClosing || !safeUiReg) return;
    const auto infoOpt = safeUiReg->panelInfo(panelId);
    auto* model = safeUiReg->panelModel(panelId);
    if (!infoOpt.has_value() || !model) return;
    const auto& info = *infoOpt;

    model->setColorTokenResolver([](const QString& token) -> QColor {
      return plugin_surfaces::resolveSurfaceColorToken(token, gridlock::core::ThemeManager::activePalette());
    });

    QWidget* existing = state->panelWidgets.value(panelId, nullptr).data();
    if (existing) {
      if (auto* textEdit = qobject_cast<QPlainTextEdit*>(existing)) {
        if (info.kind == GRIDLOCK_PANEL_CUSTOM_BUFFER && safeBufStore && info.customBufferId != 0u) {
          textEdit->setPlainText(safeBufStore->fullText(info.customBufferId));
        } else {
          textEdit->setPlainText(model->plainText());
        }
      } else if (auto* view = qobject_cast<QAbstractItemView*>(existing)) {
        if (view->viewport()) view->viewport()->update();
      } else if (auto* canvas = qobject_cast<gridlock::core::plugins::PluginCanvasWidget*>(existing)) {
        canvas->syncFromRegistry();
        if (QDialog* dlg = state->floatingPanelDialogs.value(panelId, nullptr).data()) {
          dlg->show();
          dlg->raise();
          QPointer<QDialog> safeDlg = dlg;
          QPointer<QWidget> safeCanvas = canvas;
          QTimer::singleShot(0, dlg, [safeDlg, safeCanvas]() {
            if (!safeDlg || !safeDlg->isVisible()) return;
            safeDlg->raise();
            safeDlg->activateWindow();
            if (safeCanvas) {
              safeCanvas->setFocus(Qt::OtherFocusReason);
            } else {
              safeDlg->setFocus(Qt::OtherFocusReason);
            }
          });
        }
      }
      return;
    }

    QWidget* panelWidget = plugin_surfaces::createDeclarativePanelWidget(
        panelId, info, model, safeUiReg.data(), safeBufStore.data(), this);
    if (!panelWidget) return;
    const QString tabTitle = info.title.isEmpty() ? info.panelKey : info.title;

    if (info.dockArea == GRIDLOCK_PANEL_DOCK_POPUP) {
      QDialog* dlg = plugin_surfaces::createFloatingPanelDialog(
          this, panelId, info.panelKey, tabTitle, panelWidget, safeUiReg.data());
      state->floatingPanelDialogs.insert(panelId, dlg);
    } else if (info.dockArea == GRIDLOCK_PANEL_DOCK_RIGHT) {
      QTabWidget* rightTabs = ensureRightPanelDock();
      rightTabs->addTab(panelWidget, tabTitle);
      if (state->rightPanelDock) state->rightPanelDock->show();
    } else if (m_state->chrome.bottomTabs) {
      m_state->chrome.bottomTabs->addTab(panelWidget, tabTitle);
      const QString dynPaneId = QStringLiteral("plugins.panel.") + info.panelKey;
      auto* host = new DetachablePaneHost(dynPaneId, tabTitle, panelWidget, this);
      host->attachToTabSlot(m_state->chrome.bottomTabs, tabTitle, PaneDockArea::Bottom);
      connect(host, &DetachablePaneHost::locationChanged, this,
              [this](const QString&, PaneDockArea) { syncBottomTabsCornerControls(); });
      if (m_state->chrome.gitPaneLayoutController) m_state->chrome.gitPaneLayoutController->registerPane(host);
      state->bottomPanelHosts.insert(panelId, host);
      syncBottomTabsCornerControls();
    } else {
      QTabWidget* rightTabs = ensureRightPanelDock();
      rightTabs->addTab(panelWidget, tabTitle);
      if (state->rightPanelDock) state->rightPanelDock->show();
    }

    state->panelWidgets.insert(panelId, panelWidget);
    state->panelDockAreas.insert(panelId, info.dockArea);
    (void)bridge;
  };

  auto removePanel = [this, state](uint64_t panelId) {
    const GridLockPanelDockArea area = state->panelDockAreas.take(panelId);
    QWidget* w = state->panelWidgets.take(panelId).data();
    if (area == GRIDLOCK_PANEL_DOCK_POPUP) {
      if (QDialog* dlg = state->floatingPanelDialogs.take(panelId).data()) {
        if (w) w->setObjectName(QString());
        dlg->setObjectName(QString());
        dlg->hide();
        dlg->close();
        dlg->deleteLater();
      }
      return;
    }
    if (!w) return;
    if (area == GRIDLOCK_PANEL_DOCK_RIGHT && state->rightPanelTabs) {
      const int idx = state->rightPanelTabs->indexOf(w);
      if (idx >= 0) state->rightPanelTabs->removeTab(idx);
      if (state->rightPanelTabs->count() == 0 && state->rightPanelDock) {
        state->rightPanelDock->hide();
      }
    } else if (m_state->chrome.bottomTabs) {
      if (DetachablePaneHost* host = state->bottomPanelHosts.take(panelId).data()) {
        if (host->location() != PaneDockArea::Bottom) (void)host->moveToArea(PaneDockArea::Bottom, false);
        if (m_state->chrome.gitPaneLayoutController) m_state->chrome.gitPaneLayoutController->unregisterPane(host->paneId());
        delete host;
      }
      const int idx = m_state->chrome.bottomTabs->indexOf(w);
      if (idx >= 0) m_state->chrome.bottomTabs->removeTab(idx);
      syncBottomTabsCornerControls();
    }
    w->setObjectName(QString());
    w->hide();
    w->setParent(nullptr);
    w->deleteLater();
  };

  auto mountOrUpdatePopup = [this, safeUiReg, state](uint64_t popupId) {
    if (m_state->debug.isShuttingDown || m_state->debug.isClosing || !safeUiReg) return;
    const auto specOpt = safeUiReg->popupSpec(popupId);
    if (!specOpt.has_value()) return;
    const auto& spec = *specOpt;

    if (QFrame* old = state->popupFrames.take(popupId).data()) {
      old->setObjectName(QString());
      old->hide();
      old->setParent(nullptr);
      old->deleteLater();
    }

    QFrame* frame = plugin_surfaces::createDeclarativePopupFrame(this, m_state->chrome.editorTabManager, popupId, spec);
    state->popupFrames.insert(popupId, frame);
    state->popupBorders.insert(popupId, spec.border);
  };

  auto removePopup = [state](uint64_t popupId) {
    state->popupBorders.remove(popupId);
    if (QFrame* frame = state->popupFrames.take(popupId).data()) {
      frame->setObjectName(QString());
      frame->hide();
      frame->setParent(nullptr);
      frame->deleteLater();
    }
  };

  auto mountOrUpdateStatusSegment = [this, safeUiReg, state](const QString& segmentId) {
    if (m_state->debug.isShuttingDown || m_state->debug.isClosing || !statusBar() || !safeUiReg) return;
    const auto segOpt = safeUiReg->statusSegment(segmentId);
    if (!segOpt.has_value()) return;
    const auto& seg = *segOpt;

    QToolButton* btn = state->statusSegments.value(segmentId, nullptr).data();
    if (!btn) {
      btn = new QToolButton(statusBar());
      btn->setObjectName(QStringLiteral("pluginStatusSegment_") + segmentId);
      btn->setAutoRaise(true);
      btn->setToolButtonStyle(Qt::ToolButtonTextOnly);
      btn->setFont(gridlock::core::ThemeManager::uiFont(8.5));
      connect(btn, &QToolButton::clicked, this, [safeUiReg, segmentId]() {
        if (safeUiReg) (void)safeUiReg->invokeStatusSegmentClick(segmentId);
      });
      statusBar()->addPermanentWidget(btn);
      state->statusSegments.insert(segmentId, btn);
    }
    btn->setText(seg.text);
    btn->setToolTip(seg.tooltip);
    state->statusColorTokens.insert(segmentId, seg.colorToken);
    btn->setStyleSheet(
        plugin_surfaces::buildStatusSegmentStyleSheet(gridlock::core::ThemeManager::activePalette(), seg.colorToken));
    btn->show();
  };

  auto removeStatusSegment = [this, state](const QString& segmentId) {
    state->statusColorTokens.remove(segmentId);
    if (QToolButton* btn = state->statusSegments.take(segmentId).data()) {
      if (statusBar()) statusBar()->removeWidget(btn);
      btn->setObjectName(QString());
      btn->hide();
      btn->setParent(nullptr);
      btn->deleteLater();
    }
  };

  connect(uiReg, &gridlock::core::plugins::DeclarativeUiRegistry::panelCreated, this, mountOrUpdatePanel);
  connect(uiReg, &gridlock::core::plugins::DeclarativeUiRegistry::panelUpdated, this, mountOrUpdatePanel);
  connect(uiReg, &gridlock::core::plugins::DeclarativeUiRegistry::panelClosed, this,
          [removePanel](uint64_t panelId, const QString&) { removePanel(panelId); });
  connect(uiReg, &gridlock::core::plugins::DeclarativeUiRegistry::panelDestroyed, this, removePanel);
  connect(uiReg, &gridlock::core::plugins::DeclarativeUiRegistry::popupOpened, this, mountOrUpdatePopup);
  connect(uiReg, &gridlock::core::plugins::DeclarativeUiRegistry::popupClosed, this, removePopup);
  connect(uiReg, &gridlock::core::plugins::DeclarativeUiRegistry::statusSegmentUpdated, this, mountOrUpdateStatusSegment);
  connect(uiReg, &gridlock::core::plugins::DeclarativeUiRegistry::statusSegmentRemoved, this, removeStatusSegment);

  if (bufStore) {
    connect(bufStore, &gridlock::core::plugins::BufferExtensionStore::bufferLinesChanged, this,
            [safeUiReg, safeBufStore, state](uint64_t bufferId) {
              if (!safeUiReg || !safeBufStore) return;
              for (auto it = state->panelWidgets.cbegin(); it != state->panelWidgets.cend(); ++it) {
                const auto infoOpt = safeUiReg->panelInfo(it.key());
                if (infoOpt.has_value() && infoOpt->kind == GRIDLOCK_PANEL_CUSTOM_BUFFER &&
                    infoOpt->customBufferId == bufferId) {
                  if (auto* te = qobject_cast<QPlainTextEdit*>(it.value().data())) {
                    te->setPlainText(safeBufStore->fullText(bufferId));
                  }
                }
              }
            });
  }

  connect(uiReg, &gridlock::core::plugins::DeclarativeUiRegistry::promptRequested, this,
          [this, safeUiReg](uint64_t promptId, const QString& title, const QString& label,
                            const QString& defaultValue, const QString& placeholder) {
            if (!safeUiReg) return;
            if (m_state->debug.isShuttingDown || m_state->debug.isClosing) {
              safeUiReg->completePrompt(promptId, false, QString());
              return;
            }
            if (property("gl_plugin_prompt_auto_accept").isValid()) {
              safeUiReg->completePrompt(promptId,
                                        property("gl_plugin_prompt_auto_accept").toBool(),
                                        property("gl_plugin_prompt_auto_value").toString());
              return;
            }
            plugin_surfaces::showDeclarativePromptDialog(
                this, safeUiReg.data(), promptId, title, label, defaultValue, placeholder);
          });

  connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeModeChanged, this,
          [state]() {
            const auto pal = gridlock::core::ThemeManager::activePalette();
            for (auto it = state->panelWidgets.cbegin(); it != state->panelWidgets.cend(); ++it) {
              if (auto* canvas = qobject_cast<gridlock::core::plugins::PluginCanvasWidget*>(it.value().data())) {
                canvas->update();
              }
            }
            for (auto it = state->floatingPanelDialogs.cbegin(); it != state->floatingPanelDialogs.cend(); ++it) {
              if (QDialog* dlg = it.value().data()) {
                plugin_surfaces::applyFloatingPanelChromeStyle(dlg, pal);
              }
            }
            for (auto it = state->popupFrames.cbegin(); it != state->popupFrames.cend(); ++it) {
              if (QFrame* frame = it.value().data()) {
                plugin_surfaces::restyleDeclarativePopupFrame(
                    frame, it.key(), state->popupBorders.value(it.key(), true), pal);
              }
            }
            for (auto it = state->statusSegments.cbegin(); it != state->statusSegments.cend(); ++it) {
              if (QToolButton* btn = it.value().data()) {
                btn->setStyleSheet(
                    plugin_surfaces::buildStatusSegmentStyleSheet(pal, state->statusColorTokens.value(it.key())));
              }
            }
            for (auto it = state->panelWidgets.cbegin(); it != state->panelWidgets.cend(); ++it) {
              if (auto* view = qobject_cast<QAbstractItemView*>(it.value().data())) {
                if (view->viewport()) view->viewport()->update();
              }
            }
          });

  // Materialize any surfaces already registered before MainWindow connected.
  for (uint64_t pid : uiReg->panelIds()) mountOrUpdatePanel(pid);
  for (uint64_t popId : uiReg->popupIds()) mountOrUpdatePopup(popId);
  for (const QString& sid : uiReg->statusSegmentIds()) mountOrUpdateStatusSegment(sid);

  // Sync custom plugin diagnostics into BuildDiagnosticsDockWidget and CodeDiagnosticsPanel.
  auto syncPluginDiagnosticsToDock = [this, bridge, bufStore]() {
    if (m_state->debug.isShuttingDown || m_state->debug.isClosing || !bridge || !bridge->diagnosticsStore()) return;
    if (m_state->chrome.buildDiagnosticsDock) {
      QVector<gridlock::core::CompilerDiagnostic> converted;
      const auto raw = bridge->diagnosticsStore()->allDiagnostics();
      converted.reserve(raw.size());
      for (const auto& rec : raw) {
        gridlock::core::CompilerDiagnostic cd;
        cd.filePath = bufStore ? bufStore->uriForBuffer(rec.bufferId) : QString();
        cd.line = static_cast<int>(rec.line);
        cd.column = static_cast<int>(rec.col) + 1;
        cd.severity = (rec.severity == GRIDLOCK_DIAG_ERROR) ? gridlock::core::DiagnosticSeverity::Error
                      : (rec.severity == GRIDLOCK_DIAG_WARNING) ? gridlock::core::DiagnosticSeverity::Warning
                      : gridlock::core::DiagnosticSeverity::Note;
        cd.message = rec.code.isEmpty() ? rec.message : QStringLiteral("[%1] %2").arg(rec.code, rec.message);
        converted.append(std::move(cd));
      }
      m_state->chrome.buildDiagnosticsDock->setPluginDiagnostics(converted);
      updateBuildTabTitle();
    }
    if (m_state->chrome.codeDiagnosticsPanel) {
      QHash<QString, QVector<gridlock::core::LspDiagnostic>> byFile;
      for (const auto& rec : bridge->diagnosticsStore()->allFileDiagnostics()) {
        gridlock::core::LspDiagnostic d;
        d.line = static_cast<int>((std::max)(1u, rec.line));
        d.column = static_cast<int>(rec.col);
        d.endColumn = static_cast<int>((std::max)(rec.col, rec.endCol));
        d.severity = (rec.severity == GRIDLOCK_DIAG_ERROR) ? 1
                     : (rec.severity == GRIDLOCK_DIAG_WARNING) ? 2
                     : (rec.severity == GRIDLOCK_DIAG_INFO) ? 3 : 4;
        QString prefix = QStringLiteral("[%1]").arg(rec.sourceName);
        if (rec.rank >= 0) prefix += QStringLiteral("[Rank %1]").arg(rec.rank);
        if (!rec.code.isEmpty()) prefix += QStringLiteral("[%1]").arg(rec.code);
        d.message = prefix + QLatin1Char(' ') + rec.message;
        byFile[rec.filePath].append(std::move(d));
      }
      m_state->chrome.codeDiagnosticsPanel->setPluginDiagnostics(byFile);
      updateCodeDiagnosticsUi();
    }
  };
  if (bridge->diagnosticsStore()) {
    connect(bridge->diagnosticsStore(), &gridlock::core::plugins::PluginDiagnosticsStore::allDiagnosticsChanged,
            this, syncPluginDiagnosticsToDock);
    connect(bridge->diagnosticsStore(), &gridlock::core::plugins::PluginDiagnosticsStore::fileDiagnosticsChanged,
            this, syncPluginDiagnosticsToDock);
    syncPluginDiagnosticsToDock();
  }

  // ABI v2.1 focus_rank handler: switch active rank and optional stack frame cleanly.
  if (auto* dbgReg = bridge->debuggerRegistry()) {
    dbgReg->setFocusRankHandler([this](int32_t rank, int32_t frameLevel) -> GridLockStatus {
      if (m_state->debug.isShuttingDown || m_state->debug.isClosing) return GRIDLOCK_ERR_UNSUPPORTED;
      m_state->debug.focusedRank = rank;
      if (m_state->chrome.serverRackView) m_state->chrome.serverRackView->selectRank(rank);
      if (m_state->chrome.editorTabManager) m_state->chrome.editorTabManager->setActiveFocusRank(rank);
      if (frameLevel >= 0 && m_state->debug.coordinator) {
        m_state->debug.selectedFrameLevel[rank] = frameLevel;
        m_state->debug.coordinator->selectStackFrame(rank, 0, frameLevel);
      }
      return GRIDLOCK_OK;
    });
  }

  // ABI v2.1 profile dataset & artifact push into the shared CaliperProfilerView host sink.
  connect(uiReg, &gridlock::core::plugins::DeclarativeUiRegistry::profileDatasetPublished, this,
          [this](const gridlock::core::plugins::PluginProfileDataset& ds) {
            if (m_state->debug.isShuttingDown || m_state->debug.isClosing || !m_state->chrome.caliperReportWidget || !m_state->chrome.caliperReportWidget->profilerView()) return;
            const CaliperRun run = plugin_surfaces::convertPluginProfileDatasetToCaliperRun(ds);
            if (ds.appendComparison) {
              m_state->chrome.caliperReportWidget->profilerView()->addComparisonRunData(run);
            } else {
              m_state->chrome.caliperReportWidget->profilerView()->setPrimaryRun(run);
            }
          });
  connect(uiReg, &gridlock::core::plugins::DeclarativeUiRegistry::profileArtifactPublished, this,
          [this](const gridlock::core::plugins::PluginProfileArtifact& art) {
            if (m_state->debug.isShuttingDown || m_state->debug.isClosing) return;
            const QJsonObject obj{
                {QStringLiteral("provider"), art.providerId},
                {QStringLiteral("format"), art.format},
                {QStringLiteral("path"), art.artifactPath},
                {QStringLiteral("label"), art.label},
            };
            const QString payload = QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
            emit pluginStructuredEventEmitted(QStringLiteral("profile.artifact"), payload);
          });

#ifdef GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND
  if (m_state->chrome.projectExplorerWidget && m_state->chrome.editorTabManager && m_state->debug.pluginManager) {
    auto* runner = new gridlock::core::plugins::PluginPlaygroundRunner(m_state->debug.pluginManager, this);
    auto* sidebar = new PluginPlaygroundSidebarWidget(m_state->chrome.projectExplorerWidget);
    m_state->chrome.projectExplorerWidget->attachPlaygroundTab(sidebar);

    auto activePlaygroundView = [this]() -> SourceCodeView* {
      if (!m_state->chrome.editorTabManager) return nullptr;
      if (SourceCodeView* cur = m_state->chrome.editorTabManager->currentSourceCodeView();
          cur && cur->property("isPlaygroundTab").toBool()) {
        return cur;
      }
      for (SourceCodeView* sv : m_state->chrome.editorTabManager->openViews()) {
        if (sv && sv->property("isPlaygroundTab").toBool()) return sv;
      }
      return nullptr;
    };

    auto triggerReloadOnView = [runner, sidebar, activePlaygroundView](SourceCodeView* target) {
      if (sidebar && sidebar->isAutoClearOnReload()) sidebar->clearExecutionLog();
      SourceCodeView* v = target ? target : activePlaygroundView();
      if (!v) {
        if (sidebar) sidebar->appendLog(QStringLiteral("Open a Playground template or file first."), true);
        return;
      }
      (void)runner->reloadBuffer(v->toPlainText(), v->currentFile());
    };

    connect(sidebar, &PluginPlaygroundSidebarWidget::openTemplateRequested, this,
            [this](const QString& uri, const QString& title, const QString& code) {
              if (m_state->chrome.editorTabManager) m_state->chrome.editorTabManager->openPlaygroundBuffer(uri, title, code);
            });
    connect(sidebar, &PluginPlaygroundSidebarWidget::loadExternalFileRequested, this,
            [this, sidebar](const QString& filePath) {
              QFile f(filePath);
              if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
                if (sidebar) sidebar->appendLog(QStringLiteral("Unable to read %1").arg(filePath), true);
                return;
              }
              const QString title = QFileInfo(filePath).fileName();
              if (m_state->chrome.editorTabManager) {
                m_state->chrome.editorTabManager->openPlaygroundBuffer(filePath, title, QString::fromUtf8(f.readAll()));
              }
            });
    connect(sidebar, &PluginPlaygroundSidebarWidget::reloadActiveRequested, this,
            [triggerReloadOnView]() { triggerReloadOnView(nullptr); });
    connect(sidebar, &PluginPlaygroundSidebarWidget::unloadActiveRequested, runner,
            &gridlock::core::plugins::PluginPlaygroundRunner::unloadActive);
    connect(sidebar, &PluginPlaygroundSidebarWidget::saveActiveRequested, this,
            [this, sidebar, activePlaygroundView]() {
              SourceCodeView* v = activePlaygroundView();
              if (!v) {
                sidebar->appendLog(QStringLiteral("Open a Playground template or file first."), true);
                return;
              }
              if (m_state->chrome.editorTabManager) (void)m_state->chrome.editorTabManager->savePlaygroundBuffer(v, true);
            });

    connect(m_state->chrome.editorTabManager, &EditorTabManager::playgroundReloadRequested, this, triggerReloadOnView);
    connect(m_state->chrome.editorTabManager, &EditorTabManager::playgroundUnloadRequested, runner,
            [runner](SourceCodeView*) { runner->unloadActive(); });
    connect(m_state->chrome.editorTabManager, &EditorTabManager::playgroundSaveAsRequested, this,
            [this](SourceCodeView* v) {
              if (m_state->chrome.editorTabManager && v) (void)m_state->chrome.editorTabManager->savePlaygroundBuffer(v, true);
            });

    connect(runner, &gridlock::core::plugins::PluginPlaygroundRunner::logMessage,
            sidebar, &PluginPlaygroundSidebarWidget::appendLog);
    connect(runner, &gridlock::core::plugins::PluginPlaygroundRunner::activePluginChanged,
            sidebar, &PluginPlaygroundSidebarWidget::setActiveStatus);
    connect(runner, &gridlock::core::plugins::PluginPlaygroundRunner::diagnosticsProduced, this,
            [this](const QVector<gridlock::core::CompilerDiagnostic>& diags) {
              if (m_state->debug.isShuttingDown || m_state->debug.isClosing || !m_state->chrome.buildDiagnosticsDock) return;
              m_state->chrome.buildDiagnosticsDock->setPluginDiagnostics(diags);
              updateBuildTabTitle();
            });

    if (m_state->chrome.buildDiagnosticsDock) {
      connect(m_state->chrome.buildDiagnosticsDock, &BuildDiagnosticsDockWidget::diagnosticActivated, this,
              [this](const QString& filePath, int line, int col) {
                if (!m_state->chrome.editorTabManager || !filePath.startsWith(QStringLiteral("playground://"))) return;
                for (SourceCodeView* sv : m_state->chrome.editorTabManager->openViews()) {
                  if (sv && sv->currentFile() == filePath) {
                    m_state->chrome.editorTabManager->setCurrentWidget(sv);
                    sv->goToLine((std::max)(1, line));
                    (void)col;
                    break;
                  }
                }
              });
    }

    auto* reloadShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+Shift+R")), this);
    reloadShortcut->setObjectName(QStringLiteral("shortcutReloadPlaygroundPlugin"));
    reloadShortcut->setContext(Qt::WindowShortcut);
    connect(reloadShortcut, &QShortcut::activated, this,
            [triggerReloadOnView]() { triggerReloadOnView(nullptr); });
  }
#endif
}

}  // namespace gridlock::ui
