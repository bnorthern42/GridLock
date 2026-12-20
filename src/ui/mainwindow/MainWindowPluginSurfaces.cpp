/**
 * @file MainWindowPluginSurfaces.cpp
 * @brief Mounts declarative v2.0 plugin UI surfaces (`gridlock_ui_api_t`): bottom/right panels,
 *        anchored floating popups, status-bar segments, and non-blocking input prompts.
 */

#include "MainWindow.hpp"

#include <algorithm>
#include <memory>

#include <QAction>
#include <QColor>
#include <QDialog>
#include <QDockWidget>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPointer>
#include <QStatusBar>
#include <QTabWidget>
#include <QTableView>
#include <QTextBlock>
#include <QTextCursor>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

#include "../../core/managers/ThemeManager.hpp"
#include "../../core/plugins/PluginHostBridge.hpp"
#include "../../core/plugins/loader/PluginManager.hpp"
#include "../../core/plugins/ui_surfaces/PluginCanvasWidget.hpp"
#include "../EditorTabManager.hpp"
#include "../docks/BuildDiagnosticsDockWidget.hpp"
#include "../views/CodeDiagnosticsPanel.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../widgets/CaliperReportWidget.hpp"
#include "../views/mpi/ServerRackView.hpp"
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

namespace {

QColor resolveSurfaceColorToken(const QString& colorToken,
                                const gridlock::core::ThemeManager::ThemePalette& pal) {
  const QString tok = colorToken.trimmed().toLower();
  if (tok == QStringLiteral("error")) return QColor(pal.errorHex);
  if (tok == QStringLiteral("warning")) return QColor(pal.warningHex);
  if (tok == QStringLiteral("success")) return QColor(pal.successHex);
  if (tok == QStringLiteral("info")) return QColor(pal.infoHex);
  if (tok == QStringLiteral("accent")) return QColor(pal.accentHex);
  if (tok == QStringLiteral("muted")) return QColor(pal.mutedTextHex);
  if (!colorToken.trimmed().isEmpty() && QColor::isValidColorName(colorToken.trimmed())) {
    return QColor(colorToken.trimmed());
  }
  return QColor(pal.textHex);
}

QString buildPopupStyleSheet(const gridlock::core::ThemeManager::ThemePalette& pal, bool border) {
  const QString bdr = border ? QStringLiteral("1px solid %1").arg(pal.borderHex) : QStringLiteral("none");
  const QFont uiF = gridlock::core::ThemeManager::uiFont();
  const QString uiPt = QString::number((std::max)(8.0, uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0), 'f', 1);
  return QStringLiteral("QFrame { background-color: %1; border: %2; border-radius: 4px; }"
                        "QLabel { color: %3; background: transparent; border: none; font-size: %4pt; }")
      .arg(pal.surfaceHex, bdr, pal.textHex, uiPt);
}

QString buildStatusSegmentStyleSheet(const gridlock::core::ThemeManager::ThemePalette& pal, const QString& colorToken) {
  const QFont uiF = gridlock::core::ThemeManager::uiFont();
  const QString segPt = QString::number((std::max)(8.0, (uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0) - 0.5), 'f', 1);
  return QStringLiteral("QToolButton { color: %1; background: transparent; border: 1px solid %2; border-radius: 3px; padding: 1px 6px; font-size: %4pt; }"
                        "QToolButton:hover { background-color: %3; }")
      .arg(resolveSurfaceColorToken(colorToken, pal).name(), pal.borderHex, pal.hoverHex, segPt);
}

void applyFloatingPanelChromeStyle(QDialog* dlg, const gridlock::core::ThemeManager::ThemePalette& pal) {
  if (!dlg) return;
  const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
  const qreal uiPt = gridlock::core::ThemeManager::uiFont().pointSizeF();
  const QString uiPtStr = QString::number(uiPt, 'g', 4), closePtStr = QString::number(uiPt + 1.5, 'g', 4);
  dlg->setStyleSheet(QStringLiteral("QDialog { background-color: %1; color: %2; border: 1px solid %3; }")
                         .arg(pal.surfaceHex, pal.textHex, pal.borderHex));
  if (auto* hdr = dlg->findChild<QWidget*>(QStringLiteral("floatingPanelHeaderBar"))) {
    hdr->setStyleSheet(QStringLiteral("QWidget#floatingPanelHeaderBar { background-color: %1; border-bottom: 1px solid %2; }").arg(pal.headerHex, pal.borderHex));
  }
  if (auto* title = dlg->findChild<QLabel*>(QStringLiteral("floatingPanelTitleLabel"))) {
    title->setStyleSheet(QStringLiteral("color: %1; font-family: %2; font-size: %3pt; font-weight: 600; background: transparent;").arg(pal.textHex, uiStack, uiPtStr));
  }
  if (auto* closeBtn = dlg->findChild<QToolButton*>(QStringLiteral("floatingPanelCloseButton"))) {
    closeBtn->setStyleSheet(QStringLiteral("QToolButton { color: %1; font-family: %4; font-size: %5pt; font-weight: 700; padding: 0px; margin: 0px; border: none; }"
                                           "QToolButton:hover { color: %2; background-color: %3; border-radius: 3px; }")
                                .arg(pal.mutedTextHex, pal.contrastTextFor(pal.errorHex), pal.errorHex, uiStack, closePtStr));
  }
}

struct DeclarativeSurfaceState {
  QHash<uint64_t, QPointer<QWidget>> panelWidgets;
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
    dock->setAllowedAreas(Qt::RightDockWidgetArea | Qt::BottomDockWidgetArea);
    auto* tabs = new QTabWidget(dock);
    tabs->setObjectName(QStringLiteral("PluginRightRailTabs"));
    tabs->setDocumentMode(true);
    dock->setWidget(tabs);
    addDockWidget(Qt::RightDockWidgetArea, dock);
    state->rightPanelDock = dock;
    state->rightPanelTabs = tabs;
    return tabs;
  };

  auto mountOrUpdatePanel = [this, bridge, safeUiReg, safeBufStore, state, ensureRightPanelDock](uint64_t panelId) {
    if (m_isShuttingDown || m_isClosing || !safeUiReg) return;
    const auto infoOpt = safeUiReg->panelInfo(panelId);
    auto* model = safeUiReg->panelModel(panelId);
    if (!infoOpt.has_value() || !model) return;
    const auto& info = *infoOpt;

    model->setColorTokenResolver([](const QString& token) -> QColor {
      return resolveSurfaceColorToken(token, gridlock::core::ThemeManager::activePalette());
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

    QWidget* panelWidget = nullptr;
    switch (info.kind) {
      case GRIDLOCK_PANEL_TABLE: {
        auto* table = new QTableView(this);
        table->setModel(model);
        table->setAlternatingRowColors(true);
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setSelectionMode(QAbstractItemView::SingleSelection);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->verticalHeader()->setVisible(false);
        table->horizontalHeader()->setStretchLastSection(true);
        table->setFont(gridlock::core::ThemeManager::uiFont());
        panelWidget = table;
        break;
      }
      case GRIDLOCK_PANEL_TREE: {
        auto* tree = new QTreeView(this);
        tree->setModel(model);
        tree->setAlternatingRowColors(true);
        tree->setSelectionBehavior(QAbstractItemView::SelectRows);
        tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
        tree->header()->setStretchLastSection(true);
        tree->setFont(gridlock::core::ThemeManager::uiFont());
        panelWidget = tree;
        break;
      }
      case GRIDLOCK_PANEL_TEXT:
      case GRIDLOCK_PANEL_CUSTOM_BUFFER: {
        auto* textEdit = new QPlainTextEdit(this);
        textEdit->setReadOnly(true);
        textEdit->setFont(gridlock::core::ThemeManager::codeFont());
        if (info.kind == GRIDLOCK_PANEL_CUSTOM_BUFFER && safeBufStore && info.customBufferId != 0u) {
          textEdit->setPlainText(safeBufStore->fullText(info.customBufferId));
        } else {
          textEdit->setPlainText(model->plainText());
        }
        panelWidget = textEdit;
        break;
      }
      case GRIDLOCK_PANEL_CANVAS: {
        panelWidget = new gridlock::core::plugins::PluginCanvasWidget(panelId, safeUiReg.data(), this);
        break;
      }
    }
    if (!panelWidget) return;
    panelWidget->setObjectName(QStringLiteral("pluginPanelWidget_") + info.panelKey);
    const QString tabTitle = info.title.isEmpty() ? info.panelKey : info.title;

    if (info.dockArea == GRIDLOCK_PANEL_DOCK_POPUP) {
      class DraggableHeaderBar final : public QWidget {
       public:
        explicit DraggableHeaderBar(QDialog* owner) : QWidget(owner), m_owner(owner) {
          setCursor(Qt::SizeAllCursor);
        }
       protected:
        void mousePressEvent(QMouseEvent* ev) override {
          if (ev && ev->button() == Qt::LeftButton && m_owner) {
            m_dragging = true;
            m_dragOffset = ev->globalPosition().toPoint() - m_owner->frameGeometry().topLeft();
            ev->accept();
            return;
          }
          QWidget::mousePressEvent(ev);
        }
        void mouseMoveEvent(QMouseEvent* ev) override {
          if (ev && m_dragging && (ev->buttons() & Qt::LeftButton) && m_owner) {
            m_owner->move(ev->globalPosition().toPoint() - m_dragOffset);
            ev->accept();
            return;
          }
          QWidget::mouseMoveEvent(ev);
        }
        void mouseReleaseEvent(QMouseEvent* ev) override {
          m_dragging = false;
          QWidget::mouseReleaseEvent(ev);
        }
       private:
        QPointer<QDialog> m_owner;
        bool m_dragging = false;
        QPoint m_dragOffset;
      };

      auto* dlg = new QDialog(
          this, Qt::Window | Qt::Tool | Qt::WindowTitleHint | Qt::WindowCloseButtonHint);
      dlg->setObjectName(QStringLiteral("pluginFloatingPanel_") + info.panelKey);
      dlg->setWindowTitle(tabTitle);
      dlg->setModal(false);
      dlg->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
      const auto pal = gridlock::core::ThemeManager::activePalette();
      auto* dlgLayout = new QVBoxLayout(dlg);
      dlgLayout->setContentsMargins(0, 0, 0, 0);
      dlgLayout->setSpacing(0);

      auto* hdrBar = new DraggableHeaderBar(dlg);
      hdrBar->setObjectName(QStringLiteral("floatingPanelHeaderBar"));
      auto* hdrLayout = new QHBoxLayout(hdrBar);
      hdrLayout->setContentsMargins(10, 4, 10, 4);
      hdrLayout->setSpacing(8);
      auto* hdrTitle = new QLabel(tabTitle, hdrBar);
      hdrTitle->setObjectName(QStringLiteral("floatingPanelTitleLabel"));
      hdrTitle->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
      hdrLayout->addWidget(hdrTitle, 1);
      auto* closeBtn = new QToolButton(hdrBar);
      closeBtn->setObjectName(QStringLiteral("floatingPanelCloseButton"));
      closeBtn->setText(QStringLiteral("\u00D7"));
      closeBtn->setToolTip(tr("Close"));
      closeBtn->setAutoRaise(true);
      closeBtn->setFixedSize(24, 24);
      closeBtn->setCursor(Qt::PointingHandCursor);
      connect(closeBtn, &QToolButton::clicked, dlg, &QDialog::reject);
      hdrLayout->addWidget(closeBtn, 0);
      dlgLayout->addWidget(hdrBar, 0);
      applyFloatingPanelChromeStyle(dlg, pal);

      panelWidget->setParent(dlg);
      panelWidget->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
      dlgLayout->addWidget(panelWidget, 1);
      dlgLayout->activate();
      constexpr int kDefaultContentW = 560;
      constexpr int kDefaultContentH = 400;
      const int chromeH = (std::max)(32, hdrBar->sizeHint().height());
      int targetW = kDefaultContentW;
      int targetH = kDefaultContentH + chromeH;
      if (isVisible() && width() > 0 && height() > 0) {
        targetW = (std::min)(targetW, (std::max)(panelWidget->minimumWidth(), width()));
        targetH = (std::min)(targetH, (std::max)(panelWidget->minimumHeight() + chromeH, height()));
      }
      dlg->resize(targetW, targetH);
      connect(dlg, &QDialog::finished, this, [safeUiReg, panelId](int) {
        if (safeUiReg) safeUiReg->destroyPanel(panelId);
      });
      dlg->show();
      dlg->raise();
      dlg->activateWindow();
      panelWidget->setFocus(Qt::OtherFocusReason);
      QPointer<QDialog> safeDlg = dlg;
      QPointer<QWidget> safePanel = panelWidget;
      QTimer::singleShot(0, dlg, [safeDlg, safePanel]() {
        if (!safeDlg || !safeDlg->isVisible()) return;
        safeDlg->raise();
        safeDlg->activateWindow();
        if (safePanel) {
          safePanel->setFocus(Qt::OtherFocusReason);
        } else {
          safeDlg->setFocus(Qt::OtherFocusReason);
        }
      });
      state->floatingPanelDialogs.insert(panelId, dlg);
    } else if (info.dockArea == GRIDLOCK_PANEL_DOCK_RIGHT) {
      QTabWidget* rightTabs = ensureRightPanelDock();
      rightTabs->addTab(panelWidget, tabTitle);
      if (state->rightPanelDock) state->rightPanelDock->show();
    } else if (m_bottomTabs) {
      m_bottomTabs->addTab(panelWidget, tabTitle);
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
    } else if (m_bottomTabs) {
      const int idx = m_bottomTabs->indexOf(w);
      if (idx >= 0) m_bottomTabs->removeTab(idx);
    }
    w->setObjectName(QString());
    w->hide();
    w->setParent(nullptr);
    w->deleteLater();
  };

  auto positionPopupFrame = [this](QFrame* frame, const gridlock::core::plugins::DeclarativePopupSpec& spec) {
    int w = std::clamp<int>(static_cast<int>(spec.widthPx), 160, 720);
    int h = std::clamp<int>(static_cast<int>(spec.heightPx), 56, 480);
    if (isVisible() && width() > 0 && height() > 0) {
      w = (std::min)(w, (std::max)(160, width() - 16));
      h = (std::min)(h, (std::max)(56, height() - 16));
    }
    frame->setMinimumSize(w, h);
    frame->resize(w, h);

    QPoint anchor(24, 48);
    bool anchoredToEditor = false;
    if (spec.anchorBufferId != 0u && m_editorTabManager) {
      if (SourceCodeView* view = m_editorTabManager->viewForBufferId(spec.anchorBufferId)) {
        const int line1 = static_cast<int>(spec.anchorLine);
        if (view->viewport() && line1 >= 1 && line1 <= view->blockCount()) {
          const QRect cr = view->lineCursorRect(line1);
          anchor = view->mapTo(this, cr.bottomLeft() + QPoint(8, 6));
          anchoredToEditor = true;
        }
      }
    }
    if (!anchoredToEditor && centralWidget() && centralWidget()->width() > 0 && centralWidget()->height() > 0) {
      const QRect cg = centralWidget()->geometry();
      anchor = QPoint((std::max)(cg.left() + 12, cg.right() - w - 16), cg.top() + 16);
    }

    if (width() > 0 && height() > 0) {
      const int maxX = (std::max)(0, width() - w - 8);
      const int maxY = (std::max)(0, height() - h - 8);
      frame->move(std::clamp(anchor.x(), 4, maxX), std::clamp(anchor.y(), 4, maxY));
    } else {
      frame->move((std::max)(4, anchor.x()), (std::max)(4, anchor.y()));
    }
  };

  auto mountOrUpdatePopup = [this, safeUiReg, state, positionPopupFrame](uint64_t popupId) {
    if (m_isShuttingDown || m_isClosing || !safeUiReg) return;
    const auto specOpt = safeUiReg->popupSpec(popupId);
    if (!specOpt.has_value()) return;
    const auto& spec = *specOpt;

    if (QFrame* old = state->popupFrames.take(popupId).data()) {
      old->setObjectName(QString());
      old->hide();
      old->setParent(nullptr);
      old->deleteLater();
    }

    auto* frame = new QFrame(this);
    frame->setObjectName(QStringLiteral("pluginFloatingPopup_%1").arg(popupId));
    frame->setFrameShape(spec.border ? QFrame::StyledPanel : QFrame::NoFrame);
    frame->setFocusPolicy(spec.focusable ? Qt::StrongFocus : Qt::NoFocus);
    frame->setAttribute(Qt::WA_StyledBackground, true);

    const auto pal = gridlock::core::ThemeManager::activePalette();
    frame->setStyleSheet(buildPopupStyleSheet(pal, spec.border));

    auto* layout = new QVBoxLayout(frame);
    layout->setContentsMargins(8, 6, 8, 6);
    layout->setSpacing(4);
    if (!spec.title.isEmpty()) {
      auto* titleLbl = new QLabel(spec.title, frame);
      titleLbl->setObjectName(QStringLiteral("pluginPopupTitle_%1").arg(popupId));
      QFont tf = gridlock::core::ThemeManager::uiFont();
      const qreal basePt = tf.pointSizeF() > 0.0 ? tf.pointSizeF() : 9.0;
      const QString titlePt = QString::number((std::max)(8.0, basePt), 'f', 1);
      tf.setBold(true);
      titleLbl->setFont(tf);
      titleLbl->setStyleSheet(QStringLiteral("color: %1; font-size: %2pt; font-weight: 600;").arg(pal.accentHex, titlePt));
      layout->addWidget(titleLbl);
    }
    auto* bodyLbl = new QLabel(spec.body, frame);
    bodyLbl->setObjectName(QStringLiteral("pluginPopupBody_%1").arg(popupId));
    bodyLbl->setWordWrap(true);
    {
      QFont bf = gridlock::core::ThemeManager::uiFont();
      if (bf.pointSizeF() > 0.0) bf.setPointSizeF((std::max)(8.0, bf.pointSizeF() - 0.5));
      bodyLbl->setFont(bf);
    }
    layout->addWidget(bodyLbl, 1);

    positionPopupFrame(frame, spec);
    auto* escPopup = new QShortcut(QKeySequence(Qt::Key_Escape), frame);
    escPopup->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escPopup, &QShortcut::activated, frame, &QWidget::hide);
    const bool hasBorder = spec.border;
    connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeChanged,
            frame, [frame, hasBorder](const QString&) {
              const auto p = gridlock::core::ThemeManager::activePalette();
              frame->setStyleSheet(buildPopupStyleSheet(p, hasBorder));
            });
    frame->show();
    frame->raise();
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
    if (m_isShuttingDown || m_isClosing || !statusBar() || !safeUiReg) return;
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
    btn->setStyleSheet(buildStatusSegmentStyleSheet(gridlock::core::ThemeManager::activePalette(), seg.colorToken));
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
            if (m_isShuttingDown || m_isClosing) {
              safeUiReg->completePrompt(promptId, false, QString());
              return;
            }
            if (property("gl_plugin_prompt_auto_accept").isValid()) {
              safeUiReg->completePrompt(promptId,
                                        property("gl_plugin_prompt_auto_accept").toBool(),
                                        property("gl_plugin_prompt_auto_value").toString());
              return;
            }
            auto* dlg = new QInputDialog(this);
            dlg->setObjectName(QStringLiteral("pluginPromptDialog_%1").arg(promptId));
            dlg->setModal(false);
            dlg->setAttribute(Qt::WA_DeleteOnClose, true);
            dlg->setWindowTitle(title.isEmpty() ? tr("Plugin Input") : title);
            dlg->setLabelText(label);
            dlg->setTextValue(defaultValue);
            if (!placeholder.isEmpty()) {
              if (auto* le = dlg->findChild<QLineEdit*>()) le->setPlaceholderText(placeholder);
            }
            auto replied = std::make_shared<bool>(false);
            QPointer<QInputDialog> safeDlg(dlg);
            connect(dlg, &QInputDialog::accepted, this, [safeUiReg, promptId, safeDlg, replied]() {
              if (*replied || !safeUiReg) return;
              *replied = true;
              safeUiReg->completePrompt(promptId, true, safeDlg ? safeDlg->textValue() : QString());
            });
            connect(dlg, &QInputDialog::rejected, this, [safeUiReg, promptId, replied]() {
              if (*replied || !safeUiReg) return;
              *replied = true;
              safeUiReg->completePrompt(promptId, false, QString());
            });
            dlg->show();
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
                applyFloatingPanelChromeStyle(dlg, pal);
              }
            }
            for (auto it = state->popupFrames.cbegin(); it != state->popupFrames.cend(); ++it) {
              if (QFrame* frame = it.value().data()) {
                frame->setStyleSheet(buildPopupStyleSheet(pal, state->popupBorders.value(it.key(), true)));
                if (auto* title = frame->findChild<QLabel*>(QStringLiteral("pluginPopupTitle_%1").arg(it.key()))) {
                  const QFont uiF = gridlock::core::ThemeManager::uiFont();
                  const QString titlePt = QString::number((std::max)(8.0, uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0), 'f', 1);
                  title->setStyleSheet(
                      QStringLiteral("color: %1; font-size: %2pt; font-weight: 600;").arg(pal.accentHex, titlePt));
                }
              }
            }
            for (auto it = state->statusSegments.cbegin(); it != state->statusSegments.cend(); ++it) {
              if (QToolButton* btn = it.value().data()) {
                btn->setStyleSheet(buildStatusSegmentStyleSheet(pal, state->statusColorTokens.value(it.key())));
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
    if (m_isShuttingDown || m_isClosing || !bridge || !bridge->diagnosticsStore()) return;
    if (m_buildDiagnosticsDock) {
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
      m_buildDiagnosticsDock->setPluginDiagnostics(converted);
      updateBuildTabTitle();
    }
    if (m_codeDiagnosticsPanel) {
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
      m_codeDiagnosticsPanel->setPluginDiagnostics(byFile);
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
      if (m_isShuttingDown || m_isClosing) return GRIDLOCK_ERR_UNSUPPORTED;
      m_focusedRank = rank;
      if (m_serverRackView) m_serverRackView->selectRank(rank);
      if (m_editorTabManager) m_editorTabManager->setActiveFocusRank(rank);
      if (frameLevel >= 0 && m_coordinator) {
        m_selectedFrameLevel[rank] = frameLevel;
        m_coordinator->selectStackFrame(rank, 0, frameLevel);
      }
      return GRIDLOCK_OK;
    });
  }

  // ABI v2.1 profile dataset & artifact push into the shared CaliperProfilerView host sink.
  connect(uiReg, &gridlock::core::plugins::DeclarativeUiRegistry::profileDatasetPublished, this,
          [this](const gridlock::core::plugins::PluginProfileDataset& ds) {
            if (m_isShuttingDown || m_isClosing || !m_caliperReportWidget || !m_caliperReportWidget->profilerView()) return;
            CaliperRun run;
            run.filePath = ds.sourcePath;
            run.label = ds.label;
            run.metadata = ds.metadata;
            run.hasTimestamps = ds.hasTimestamps;
            run.totalDurationMs = ds.totalDurationMs;
            run.spans.reserve(ds.spans.size());
            for (const auto& sp : ds.spans) {
              CaliperSpan cs;
              cs.path = sp.path;
              cs.name = sp.name;
              cs.lane = sp.lane;
              cs.depth = sp.depth;
              cs.startUs = sp.startUs;
              cs.endUs = sp.endUs;
              cs.inclusiveMs = sp.inclusiveMs;
              cs.exclusiveMs = sp.exclusiveMs;
              cs.count = sp.callCount;
              cs.attributes = sp.attributes;
              run.spans.append(std::move(cs));
            }
            if (ds.appendComparison) {
              m_caliperReportWidget->profilerView()->addComparisonRunData(run);
            } else {
              m_caliperReportWidget->profilerView()->setPrimaryRun(run);
            }
          });
  connect(uiReg, &gridlock::core::plugins::DeclarativeUiRegistry::profileArtifactPublished, this,
          [this](const gridlock::core::plugins::PluginProfileArtifact& art) {
            if (m_isShuttingDown || m_isClosing) return;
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
  if (m_projectExplorerWidget && m_editorTabManager && m_pluginManager) {
    auto* runner = new gridlock::core::plugins::PluginPlaygroundRunner(m_pluginManager, this);
    auto* sidebar = new PluginPlaygroundSidebarWidget(m_projectExplorerWidget);
    m_projectExplorerWidget->attachPlaygroundTab(sidebar);

    auto activePlaygroundView = [this]() -> SourceCodeView* {
      if (!m_editorTabManager) return nullptr;
      if (SourceCodeView* cur = m_editorTabManager->currentSourceCodeView();
          cur && cur->property("isPlaygroundTab").toBool()) {
        return cur;
      }
      for (SourceCodeView* sv : m_editorTabManager->openViews()) {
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
              if (m_editorTabManager) m_editorTabManager->openPlaygroundBuffer(uri, title, code);
            });
    connect(sidebar, &PluginPlaygroundSidebarWidget::loadExternalFileRequested, this,
            [this, sidebar](const QString& filePath) {
              QFile f(filePath);
              if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
                if (sidebar) sidebar->appendLog(QStringLiteral("Unable to read %1").arg(filePath), true);
                return;
              }
              const QString title = QFileInfo(filePath).fileName();
              if (m_editorTabManager) {
                m_editorTabManager->openPlaygroundBuffer(filePath, title, QString::fromUtf8(f.readAll()));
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
              if (m_editorTabManager) (void)m_editorTabManager->savePlaygroundBuffer(v, true);
            });

    connect(m_editorTabManager, &EditorTabManager::playgroundReloadRequested, this, triggerReloadOnView);
    connect(m_editorTabManager, &EditorTabManager::playgroundUnloadRequested, runner,
            [runner](SourceCodeView*) { runner->unloadActive(); });
    connect(m_editorTabManager, &EditorTabManager::playgroundSaveAsRequested, this,
            [this](SourceCodeView* v) {
              if (m_editorTabManager && v) (void)m_editorTabManager->savePlaygroundBuffer(v, true);
            });

    connect(runner, &gridlock::core::plugins::PluginPlaygroundRunner::logMessage,
            sidebar, &PluginPlaygroundSidebarWidget::appendLog);
    connect(runner, &gridlock::core::plugins::PluginPlaygroundRunner::activePluginChanged,
            sidebar, &PluginPlaygroundSidebarWidget::setActiveStatus);
    connect(runner, &gridlock::core::plugins::PluginPlaygroundRunner::diagnosticsProduced, this,
            [this](const QVector<gridlock::core::CompilerDiagnostic>& diags) {
              if (m_isShuttingDown || m_isClosing || !m_buildDiagnosticsDock) return;
              m_buildDiagnosticsDock->setPluginDiagnostics(diags);
              updateBuildTabTitle();
            });

    if (m_buildDiagnosticsDock) {
      connect(m_buildDiagnosticsDock, &BuildDiagnosticsDockWidget::diagnosticActivated, this,
              [this](const QString& filePath, int line, int col) {
                if (!m_editorTabManager || !filePath.startsWith(QStringLiteral("playground://"))) return;
                for (SourceCodeView* sv : m_editorTabManager->openViews()) {
                  if (sv && sv->currentFile() == filePath) {
                    m_editorTabManager->setCurrentWidget(sv);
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

bool MainWindow::populatePluginCommandSubmenus(QMenu* rootMenu) {
  if (!rootMenu || !m_pluginManager || !m_pluginManager->hostBridge()) return false;
  auto* bridge = m_pluginManager->hostBridge();
  const auto v2Commands = bridge->commandRegistry()->commands();
  if (v2Commands.isEmpty()) return false;

  QHash<QString, QString> displayNamesById;
  for (const auto& info : m_pluginManager->plugins()) {
    if (!info.id.isEmpty() && !info.name.isEmpty()) displayNamesById.insert(info.id, info.name);
  }

  QHash<QString, QVector<gridlock::core::plugins::RegisteredPluginCommand>> grouped;
  QHash<QString, QString> groupTitles;
  for (const auto& v2c : v2Commands) {
    if (v2c.hiddenFromMenu) continue;
    const QString groupKey = !v2c.pluginIdStr.trimmed().isEmpty()
                                 ? v2c.pluginIdStr.trimmed()
                                 : (v2c.ownerPluginId != 0u
                                        ? QStringLiteral("plugin_%1").arg(v2c.ownerPluginId)
                                        : QStringLiteral("plugins"));
    grouped[groupKey].append(v2c);
    if (!groupTitles.contains(groupKey)) {
      QString label = v2c.pluginDisplayName.trimmed();
      if (label.isEmpty()) label = displayNamesById.value(groupKey).trimmed();
      if (label.isEmpty()) label = groupKey;
      groupTitles.insert(groupKey, label);
    }
  }
  if (grouped.isEmpty()) return false;

  for (auto it = grouped.cbegin(); it != grouped.cend(); ++it) {
    QMenu* pluginSub = rootMenu->addMenu(groupTitles.value(it.key(), it.key()));
    pluginSub->setObjectName(QStringLiteral("pluginCmdGroup_") + it.key());
    for (const auto& v2c : it.value()) {
      QAction* act = pluginSub->addAction(v2c.title);
      act->setObjectName(QStringLiteral("pluginCmd_") + v2c.commandId);
      if (!v2c.description.isEmpty()) act->setToolTip(v2c.description);
      const QPointer<MainWindow> self(this);
      connect(act, &QAction::triggered, this, [self, cmdId = v2c.commandId]() {
        if (!self || self->m_isShuttingDown || self->m_isClosing || !self->m_pluginManager) return;
        auto* hb = self->m_pluginManager->hostBridge();
        if (!hb || !hb->commandRegistry()) return;
        (void)hb->commandRegistry()->executeCommand(cmdId);
      });
    }
  }
  return true;
}

}  // namespace gridlock::ui
