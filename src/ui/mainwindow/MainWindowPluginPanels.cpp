/**
 * @file MainWindowPluginPanels.cpp
 * @brief Declarative v2.0 plugin UI widget builders, floating dialog chrome, anchored popup layout,
 *        input prompt dialogs, and profile dataset conversion for `MainWindowPluginSurfaces.cpp`.
 */

#include <algorithm>
#include <memory>

#include <QAbstractItemView>
#include <QColor>
#include <QDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPointer>
#include <QShortcut>
#include <QTableView>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>
#include <QWidget>

#include "DockOwnershipGuard.hpp"

#include "../../core/managers/ThemeManager.hpp"
#include "../../core/plugins/PluginHostBridge.hpp"
#include "../../core/plugins/ui_surfaces/PluginCanvasWidget.hpp"
#include "../EditorTabManager.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../widgets/caliper/CaliperProfileModel.hpp"

namespace gridlock::ui::plugin_surfaces {

namespace {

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

}  // namespace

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

QWidget* createDeclarativePanelWidget(uint64_t panelId,
                                      const gridlock::core::plugins::DeclarativePanelInfo& info,
                                      gridlock::core::plugins::PluginPanelModel* model,
                                      gridlock::core::plugins::DeclarativeUiRegistry* uiReg,
                                      gridlock::core::plugins::BufferExtensionStore* bufStore,
                                      QWidget* parent) {
  QWidget* panelWidget = nullptr;
  switch (info.kind) {
    case GRIDLOCK_PANEL_TABLE: {
      auto* table = new QTableView(parent);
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
      auto* tree = new QTreeView(parent);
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
      auto* textEdit = new QPlainTextEdit(parent);
      textEdit->setReadOnly(true);
      textEdit->setFont(gridlock::core::ThemeManager::codeFont());
      if (info.kind == GRIDLOCK_PANEL_CUSTOM_BUFFER && bufStore && info.customBufferId != 0u) {
        textEdit->setPlainText(bufStore->fullText(info.customBufferId));
      } else {
        textEdit->setPlainText(model->plainText());
      }
      panelWidget = textEdit;
      break;
    }
    case GRIDLOCK_PANEL_CANVAS: {
      panelWidget = new gridlock::core::plugins::PluginCanvasWidget(panelId, uiReg, parent);
      break;
    }
  }
  if (panelWidget) {
    panelWidget->setObjectName(QStringLiteral("pluginPanelWidget_") + info.panelKey);
  }
  return panelWidget;
}

QDialog* createFloatingPanelDialog(QWidget* owner,
                                   uint64_t panelId,
                                   const QString& panelKey,
                                   const QString& tabTitle,
                                   QWidget* panelWidget,
                                   gridlock::core::plugins::DeclarativeUiRegistry* uiReg) {
  auto* dlg = new QDialog(
      owner, Qt::Window | Qt::Tool | Qt::WindowTitleHint | Qt::WindowCloseButtonHint);
  dlg->setObjectName(QStringLiteral("pluginFloatingPanel_") + panelKey);
  dlg->setWindowTitle(tabTitle);
  if (auto* ownerMw = qobject_cast<QMainWindow*>(owner)) {
    if (auto* guard = gridlock::ui::DockOwnershipGuard::forWindow(ownerMw)) {
      guard->registerFloatingPopout(dlg, tabTitle);
    }
  }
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
  closeBtn->setToolTip(QWidget::tr("Close"));
  closeBtn->setAutoRaise(true);
  closeBtn->setFixedSize(24, 24);
  closeBtn->setCursor(Qt::PointingHandCursor);
  QObject::connect(closeBtn, &QToolButton::clicked, dlg, &QDialog::reject);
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
  if (owner && owner->isVisible() && owner->width() > 0 && owner->height() > 0) {
    targetW = (std::min)(targetW, (std::max)(panelWidget->minimumWidth(), owner->width()));
    targetH = (std::min)(targetH, (std::max)(panelWidget->minimumHeight() + chromeH, owner->height()));
  }
  dlg->resize(targetW, targetH);
  QPointer<gridlock::core::plugins::DeclarativeUiRegistry> safeUiReg(uiReg);
  QObject::connect(dlg, &QDialog::finished, owner, [safeUiReg, panelId](int) {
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
  return dlg;
}

void positionDeclarativePopupFrame(QMainWindow* owner,
                                   EditorTabManager* editorTabManager,
                                   QFrame* frame,
                                   const gridlock::core::plugins::DeclarativePopupSpec& spec) {
  int w = std::clamp<int>(static_cast<int>(spec.widthPx), 160, 720);
  int h = std::clamp<int>(static_cast<int>(spec.heightPx), 56, 480);
  if (owner && owner->isVisible() && owner->width() > 0 && owner->height() > 0) {
    w = (std::min)(w, (std::max)(160, owner->width() - 16));
    h = (std::min)(h, (std::max)(56, owner->height() - 16));
  }
  frame->setMinimumSize(w, h);
  frame->resize(w, h);

  QPoint anchor(24, 48);
  bool anchoredToEditor = false;
  if (spec.anchorBufferId != 0u && editorTabManager && owner) {
    if (SourceCodeView* view = editorTabManager->viewForBufferId(spec.anchorBufferId)) {
      const int line1 = static_cast<int>(spec.anchorLine);
      if (view->viewport() && line1 >= 1 && line1 <= view->blockCount()) {
        const QRect cr = view->lineCursorRect(line1);
        anchor = view->mapTo(owner, cr.bottomLeft() + QPoint(8, 6));
        anchoredToEditor = true;
      }
    }
  }
  if (!anchoredToEditor && owner && owner->centralWidget() &&
      owner->centralWidget()->width() > 0 && owner->centralWidget()->height() > 0) {
    const QRect cg = owner->centralWidget()->geometry();
    anchor = QPoint((std::max)(cg.left() + 12, cg.right() - w - 16), cg.top() + 16);
  }

  if (owner && owner->width() > 0 && owner->height() > 0) {
    const int maxX = (std::max)(0, owner->width() - w - 8);
    const int maxY = (std::max)(0, owner->height() - h - 8);
    frame->move(std::clamp(anchor.x(), 4, maxX), std::clamp(anchor.y(), 4, maxY));
  } else {
    frame->move((std::max)(4, anchor.x()), (std::max)(4, anchor.y()));
  }
}

QFrame* createDeclarativePopupFrame(QMainWindow* owner,
                                    EditorTabManager* editorTabManager,
                                    uint64_t popupId,
                                    const gridlock::core::plugins::DeclarativePopupSpec& spec) {
  auto* frame = new QFrame(owner);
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

  positionDeclarativePopupFrame(owner, editorTabManager, frame, spec);
  auto* escPopup = new QShortcut(QKeySequence(Qt::Key_Escape), frame);
  escPopup->setContext(Qt::WidgetWithChildrenShortcut);
  QObject::connect(escPopup, &QShortcut::activated, frame, &QWidget::hide);
  const bool hasBorder = spec.border;
  QObject::connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeChanged,
                   frame, [frame, hasBorder](const QString&) {
                     const auto p = gridlock::core::ThemeManager::activePalette();
                     frame->setStyleSheet(buildPopupStyleSheet(p, hasBorder));
                   });
  frame->show();
  frame->raise();
  return frame;
}

void restyleDeclarativePopupFrame(QFrame* frame,
                                  uint64_t popupId,
                                  bool border,
                                  const gridlock::core::ThemeManager::ThemePalette& pal) {
  if (!frame) return;
  frame->setStyleSheet(buildPopupStyleSheet(pal, border));
  if (auto* title = frame->findChild<QLabel*>(QStringLiteral("pluginPopupTitle_%1").arg(popupId))) {
    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    const QString titlePt = QString::number((std::max)(8.0, uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0), 'f', 1);
    title->setStyleSheet(
        QStringLiteral("color: %1; font-size: %2pt; font-weight: 600;").arg(pal.accentHex, titlePt));
  }
}

void showDeclarativePromptDialog(QWidget* owner,
                                 gridlock::core::plugins::DeclarativeUiRegistry* uiReg,
                                 uint64_t promptId,
                                 const QString& title,
                                 const QString& label,
                                 const QString& defaultValue,
                                 const QString& placeholder) {
  auto* dlg = new QInputDialog(owner);
  dlg->setObjectName(QStringLiteral("pluginPromptDialog_%1").arg(promptId));
  dlg->setModal(false);
  dlg->setAttribute(Qt::WA_DeleteOnClose, true);
  dlg->setWindowTitle(title.isEmpty() ? QWidget::tr("Plugin Input") : title);
  dlg->setLabelText(label);
  dlg->setTextValue(defaultValue);
  if (!placeholder.isEmpty()) {
    if (auto* le = dlg->findChild<QLineEdit*>()) le->setPlaceholderText(placeholder);
  }
  auto replied = std::make_shared<bool>(false);
  QPointer<QInputDialog> safeDlg(dlg);
  QPointer<gridlock::core::plugins::DeclarativeUiRegistry> safeUiReg(uiReg);
  QObject::connect(dlg, &QInputDialog::accepted, owner, [safeUiReg, promptId, safeDlg, replied]() {
    if (*replied || !safeUiReg) return;
    *replied = true;
    safeUiReg->completePrompt(promptId, true, safeDlg ? safeDlg->textValue() : QString());
  });
  QObject::connect(dlg, &QInputDialog::rejected, owner, [safeUiReg, promptId, replied]() {
    if (*replied || !safeUiReg) return;
    *replied = true;
    safeUiReg->completePrompt(promptId, false, QString());
  });
  dlg->show();
}

CaliperRun convertPluginProfileDatasetToCaliperRun(const gridlock::core::plugins::PluginProfileDataset& ds) {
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
  return run;
}

}  // namespace gridlock::ui::plugin_surfaces
