/**
 * @file LspCodeActionPopup.cpp
 * @brief Implementation of `LspCodeActionPopup`.
 */

#include "LspCodeActionPopup.hpp"

#include "QtAwesome.h"

#include "../../../core/managers/ThemeManager.hpp"
#include "../../../core/utils/ErrorLog.hpp"

#include <QAbstractItemView>
#include <QApplication>
#include <QFont>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QListWidgetItem>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QShowEvent>
#include <QTimer>
#include <QWindow>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {
constexpr int kActionIndexRole = Qt::UserRole;
constexpr int kIsHeaderRole = Qt::UserRole + 1;
constexpr int kShadowMarginPx = 4;
constexpr qreal kCornerRadiusPx = 8.0;
}  // namespace

LspCodeActionPopup::LspCodeActionPopup(QWidget* parent) : QFrame(parent) {
  setObjectName(QStringLiteral("lspCodeActionPopup"));
  setFrameShape(QFrame::NoFrame);
  setWindowFlags(Qt::ToolTip | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
  setAttribute(Qt::WA_ShowWithoutActivating, true);
  setAttribute(Qt::WA_TranslucentBackground, true);
  setAutoFillBackground(false);
  setFocusPolicy(Qt::NoFocus);

  const QFontMetrics initFm(core::ThemeManager::uiFont());
  const int padH = kShadowMarginPx + (std::max)(6, initFm.height() / 3);
  const int padV = kShadowMarginPx + (std::max)(5, initFm.height() / 4);

  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(padH, padV, padH, padV);
  layout->setSpacing(4);

  m_filterBar = new QWidget(this);
  m_filterBar->setObjectName(QStringLiteral("lspCodeActionFilterBar"));
  auto* filterRow = new QHBoxLayout(m_filterBar);
  filterRow->setContentsMargins(0, 0, 0, 2);
  filterRow->setSpacing(4);

  auto makeFilterBtn = [this](const QString& objName, const QString& text) {
    auto* btn = new QToolButton(m_filterBar);
    btn->setObjectName(objName);
    btn->setText(text);
    btn->setCheckable(true);
    btn->setFocusPolicy(Qt::NoFocus);
    btn->setCursor(Qt::PointingHandCursor);
    btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    btn->setIconSize(QSize(12, 12));
    return btn;
  };
  m_filterAllBtn = makeFilterBtn(QStringLiteral("codeActionFilterAllBtn"), tr("All"));
  m_filterQuickFixBtn = makeFilterBtn(QStringLiteral("codeActionFilterQuickFixBtn"), tr("Quick Fix"));
  m_filterRefactorBtn = makeFilterBtn(QStringLiteral("codeActionFilterRefactorBtn"), tr("Refactor"));
  m_filterAllBtn->setChecked(true);

  filterRow->addWidget(m_filterAllBtn);
  filterRow->addWidget(m_filterQuickFixBtn);
  filterRow->addWidget(m_filterRefactorBtn);
  filterRow->addStretch(1);
  m_filterBar->setVisible(false);
  layout->addWidget(m_filterBar);

  connect(m_filterAllBtn, &QToolButton::clicked, this, [this]() { setCategoryFilter(std::nullopt); });
  connect(m_filterQuickFixBtn, &QToolButton::clicked, this, [this]() {
    setCategoryFilter(core::LspCodeActionCategory::QuickFix);
  });
  connect(m_filterRefactorBtn, &QToolButton::clicked, this, [this]() {
    bool hasRefactor = false;
    for (const auto& a : m_actions) {
      if (a.category == core::LspCodeActionCategory::Refactor) {
        hasRefactor = true;
        break;
      }
    }
    if (hasRefactor) {
      setCategoryFilter(core::LspCodeActionCategory::Refactor);
    } else {
      const QPoint anchor = pos();
      emit refactorQueryRequested(anchor);
      QTimer::singleShot(0, this, &QWidget::hide);
    }
  });

  m_listWidget = new QListWidget(this);
  m_listWidget->setObjectName(QStringLiteral("lspCodeActionList"));
  m_listWidget->setFrameShape(QFrame::NoFrame);
  m_listWidget->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  m_listWidget->setSelectionMode(QAbstractItemView::SingleSelection);
  m_listWidget->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_listWidget->setFocusPolicy(Qt::NoFocus);
  m_listWidget->setMouseTracking(true);
  m_listWidget->setIconSize(QSize(14, 14));
  m_listWidget->installEventFilter(this);
  layout->addWidget(m_listWidget, 1);

  m_previewLabel = new QLabel(this);
  m_previewLabel->setObjectName(QStringLiteral("lspCodeActionPreview"));
  m_previewLabel->setWordWrap(true);
  m_previewLabel->setTextFormat(Qt::PlainText);
  layout->addWidget(m_previewLabel, 0);

  connect(m_listWidget, &QListWidget::currentRowChanged, this, [this](int) {
    updatePreviewFooter();
  });
  connect(m_listWidget, &QListWidget::itemEntered, this, [this](QListWidgetItem* item) {
    if (!item || item->data(kIsHeaderRole).toBool()) return;
    const QString tip = item->toolTip();
    if (!tip.isEmpty()) {
      QToolTip::showText(QCursor::pos(), tip, m_listWidget);
    }
  });
  connect(m_listWidget, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
    if (!item || item->data(kIsHeaderRole).toBool()) {
      glLogTrace("ui", QStringLiteral("Ignored code-action click on null or header row"));
      return;
    }
    glLogTrace("ui", QStringLiteral("Code action item clicked"), item->text());
    m_listWidget->setCurrentItem(item);
    (void)triggerCurrent();
  });

  reloadStyle();
  connect(&core::ThemeManager::instance(), &core::ThemeManager::themeModeChanged,
          this, [this](bool) { reloadStyle(); });
}

void LspCodeActionPopup::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QColor accent(pal.accentHex);
  const QString selBgCss = QStringLiteral("rgba(%1, %2, %3, 0.22)")
                               .arg(accent.red())
                               .arg(accent.green())
                               .arg(accent.blue());

  const QFont uiF = core::ThemeManager::uiFont();
  const qreal baseUiPt = uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0;
  const QString uiPtStr = QString::number((std::max)(8.0, baseUiPt), 'f', 1);
  const QString pillPtStr = QString::number((std::max)(8.0, baseUiPt - 0.5), 'f', 1);
  setStyleSheet(QStringLiteral(
      "#lspCodeActionPopup { background: transparent; border: none; }\n"
      "#lspCodeActionFilterBar { background: transparent; }\n"
      "#lspCodeActionList { background: transparent; border: none; outline: none; }\n"
      "#lspCodeActionList::item { padding: 4px 8px; border-radius: 5px; border: 1px solid transparent; color: %1; }\n"
      "#lspCodeActionList::item:selected { background: %2; color: %1; border: 1px solid %7; }\n"
      "#lspCodeActionList::item:hover:!selected { background: %3; }\n"
      "#lspCodeActionPreview { background: transparent; color: %4; border-top: 1px solid %5; "
      "padding: 5px 6px 2px 6px; font-size: %8pt; }\n"
      "QToolButton#codeActionFilterAllBtn, QToolButton#codeActionFilterQuickFixBtn, "
      "QToolButton#codeActionFilterRefactorBtn {"
      "  background: %6; color: %1; border: 1px solid %5; border-radius: 5px;"
      "  padding: 2px 8px; font-size: %9pt; font-weight: 600;"
      "}\n"
      "QToolButton#codeActionFilterAllBtn:checked, QToolButton#codeActionFilterQuickFixBtn:checked, "
      "QToolButton#codeActionFilterRefactorBtn:checked {"
      "  background: %2; color: %1; border-color: %7;"
      "}\n")
                    .arg(pal.textHex, selBgCss, pal.headerHex, pal.mutedTextHex,
                         pal.borderHex, pal.surfaceHex, pal.accentHex, uiPtStr, pillPtStr));

  if (m_filterQuickFixBtn) {
    m_filterQuickFixBtn->setIcon(
        core::ThemeManager::faIcon(fa::fa_solid, fa::fa_lightbulb, QColor(pal.warningHex)));
  }
  if (m_filterRefactorBtn) {
    m_filterRefactorBtn->setIcon(
        core::ThemeManager::faIcon(fa::fa_solid, fa::fa_screwdriver_wrench, QColor(pal.infoHex)));
  }
  update();
}

void LspCodeActionPopup::paintEvent(QPaintEvent* /*event*/) {
  const auto pal = core::ThemeManager::activePalette();
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);

  const QRectF cardRect(kShadowMarginPx, kShadowMarginPx,
                        (std::max)(1, width() - 2 * kShadowMarginPx),
                        (std::max)(1, height() - 2 * kShadowMarginPx));

  // Soft translucent shadow kept strictly inside widget bounds so the 4 outer corner pixels remain alpha == 0.
  for (int layer = 2; layer >= 1; --layer) {
    QColor shadowCol = pal.isDark ? QColor(0, 0, 0, layer == 2 ? 42 : 76)
                                  : QColor(15, 23, 42, layer == 2 ? 20 : 38);
    QPainterPath sp;
    sp.addRoundedRect(cardRect.adjusted(-layer + 1, -layer + 2, layer - 1, layer),
                      kCornerRadiusPx + 1.0, kCornerRadiusPx + 1.0);
    painter.fillPath(sp, shadowCol);
  }

  QPainterPath cardPath;
  cardPath.addRoundedRect(cardRect.adjusted(0.5, 0.5, -0.5, -0.5),
                          kCornerRadiusPx, kCornerRadiusPx);
  painter.fillPath(cardPath, QColor(pal.canvasHex));
  painter.setPen(QPen(QColor(pal.borderHex), 1.0));
  painter.setBrush(Qt::NoBrush);
  painter.drawPath(cardPath);
}

void LspCodeActionPopup::showEvent(QShowEvent* event) {
  QFrame::showEvent(event);
  if (qApp && !m_appFilterInstalled) {
    qApp->installEventFilter(this);
    m_appFilterInstalled = true;
  }
}

void LspCodeActionPopup::hideEvent(QHideEvent* event) {
  if (qApp && m_appFilterInstalled) {
    qApp->removeEventFilter(this);
    m_appFilterInstalled = false;
  }
  QFrame::hideEvent(event);
}

QString LspCodeActionPopup::previewFooterText() const {
  return m_previewLabel ? m_previewLabel->text() : QString();
}

void LspCodeActionPopup::syncFilterButtonChecks() {
  if (m_filterAllBtn) m_filterAllBtn->setChecked(!m_categoryFilter.has_value());
  if (m_filterQuickFixBtn) {
    m_filterQuickFixBtn->setChecked(m_categoryFilter == core::LspCodeActionCategory::QuickFix);
  }
  if (m_filterRefactorBtn) {
    m_filterRefactorBtn->setChecked(m_categoryFilter == core::LspCodeActionCategory::Refactor);
  }
}

void LspCodeActionPopup::setCategoryFilter(std::optional<core::LspCodeActionCategory> filter) {
  m_categoryFilter = filter;
  syncFilterButtonChecks();
  rebuildListRows();
}

void LspCodeActionPopup::setActions(const QVector<core::LspCodeActionItem>& actions,
                                    std::optional<core::LspCodeActionCategory> initialFilter) {
  if (actions.isEmpty()) {
    glLogTrace("ui", QStringLiteral("LspCodeActionPopup::setActions called with empty action list"));
  }
  m_actions = actions;
  m_categoryFilter = initialFilter;
  syncFilterButtonChecks();
  rebuildListRows();
}

void LspCodeActionPopup::rebuildListRows() {
  m_listWidget->clear();
  if (m_actions.isEmpty()) {
    if (m_filterBar) m_filterBar->setVisible(false);
    m_previewLabel->clear();
    hide();
    return;
  }

  int quickFixCount = 0;
  int refactorCount = 0;
  int sourceCount = 0;
  for (const auto& act : m_actions) {
    if (act.category == core::LspCodeActionCategory::QuickFix) ++quickFixCount;
    else if (act.category == core::LspCodeActionCategory::Refactor) ++refactorCount;
    else ++sourceCount;
  }

  const bool showFilterBar = (quickFixCount > 0 && refactorCount > 0);
  if (m_filterBar) m_filterBar->setVisible(showFilterBar);

  if (m_categoryFilter.has_value()) {
    const int filteredCount = (*m_categoryFilter == core::LspCodeActionCategory::QuickFix) ? quickFixCount
                              : (*m_categoryFilter == core::LspCodeActionCategory::Refactor) ? refactorCount
                                                                                            : sourceCount;
    if (filteredCount == 0) {
      m_categoryFilter.reset();
      syncFilterButtonChecks();
    }
  }

  const auto pal = core::ThemeManager::activePalette();
  const QFont baseFont = core::ThemeManager::uiFont();
  QFont headerFont = baseFont;
  headerFont.setBold(true);
  headerFont.setPointSizeF((std::max)(8.0, baseFont.pointSizeF() - 1.0));

  QFont preferredFont = baseFont;
  preferredFont.setBold(true);

  const core::LspCodeActionCategory categories[] = {
      core::LspCodeActionCategory::QuickFix,
      core::LspCodeActionCategory::Refactor,
      core::LspCodeActionCategory::SourceAction,
  };

  int visibleCategoryCount = 0;
  for (const auto cat : categories) {
    if (m_categoryFilter.has_value() && *m_categoryFilter != cat) continue;
    for (const auto& act : m_actions) {
      if (act.category == cat) {
        ++visibleCategoryCount;
        break;
      }
    }
  }

  int firstSelectableRow = -1;
  int firstPreferredRow = -1;
  int maxTextWidth = 240;
  const QFontMetrics fm(preferredFont);

  for (const auto cat : categories) {
    if (m_categoryFilter.has_value() && *m_categoryFilter != cat) continue;
    bool emittedHeader = false;
    for (int i = 0; i < m_actions.size(); ++i) {
      const auto& act = m_actions.at(i);
      if (act.category != cat) continue;
      if (visibleCategoryCount > 1 && !emittedHeader) {
        auto* hdr = new QListWidgetItem(core::LspCodeActionItem::categoryDisplayName(cat).toUpper(),
                                        m_listWidget);
        hdr->setData(kIsHeaderRole, true);
        hdr->setData(kActionIndexRole, -1);
        hdr->setFlags(Qt::NoItemFlags);
        hdr->setFont(headerFont);
        hdr->setForeground(QColor(pal.mutedTextHex));
        hdr->setSizeHint(QSize(0, (std::max)(20, fm.height() + 4)));
        emittedHeader = true;
      }

      const QString label =
          act.isPreferred ? QStringLiteral("%1  ★").arg(act.title) : act.title;
      auto* row = new QListWidgetItem(label, m_listWidget);
      row->setData(kIsHeaderRole, false);
      row->setData(kActionIndexRole, i);
      row->setToolTip(act.previewTooltip());
      row->setFont(act.isPreferred ? preferredFont : baseFont);

      if (cat == core::LspCodeActionCategory::QuickFix) {
        const QColor bulbCol(act.isPreferred ? pal.warningHex : pal.accentHex);
        row->setIcon(core::ThemeManager::faIcon(fa::fa_solid, fa::fa_lightbulb, bulbCol));
      } else if (cat == core::LspCodeActionCategory::Refactor) {
        row->setIcon(core::ThemeManager::faIcon(fa::fa_solid, fa::fa_screwdriver_wrench,
                                                QColor(pal.infoHex)));
      } else {
        row->setIcon(
            core::ThemeManager::faIcon(fa::fa_solid, fa::fa_file_import, QColor(pal.successHex)));
      }

      const int rowH = (std::max)(26, fm.height() + 10);
      row->setSizeHint(QSize(0, rowH));
      maxTextWidth = (std::max)(maxTextWidth, fm.horizontalAdvance(label) + 56);

      const int listRow = m_listWidget->count() - 1;
      if (firstSelectableRow < 0) firstSelectableRow = listRow;
      if (act.isPreferred && firstPreferredRow < 0) firstPreferredRow = listRow;
    }
  }

  const int initialRow = (firstPreferredRow >= 0) ? firstPreferredRow : firstSelectableRow;
  if (initialRow >= 0) m_listWidget->setCurrentRow(initialRow);
  updatePreviewFooter();

  const int visibleRows = (std::min)(10, m_listWidget->count());
  int listHeight = 6;
  for (int r = 0; r < visibleRows; ++r) {
    listHeight += (std::max)(22, m_listWidget->sizeHintForRow(r));
  }
  const int filterExtraH = showFilterBar ? (fm.height() + 18) : 0;
  const int footerH = (std::max)(26, fm.height() + 14);
  const int chromePad = 2 * kShadowMarginPx + 14;
  const int popupW = std::clamp(maxTextWidth + 2 * kShadowMarginPx + 24, 300, 580);
  const int popupH = std::clamp(listHeight + filterExtraH + footerH + chromePad, 88, 440);
  resize(popupW, popupH);
}

int LspCodeActionPopup::selectedActionIndex() const {
  if (!m_listWidget) return -1;
  const QListWidgetItem* cur = m_listWidget->currentItem();
  if (!cur || cur->data(kIsHeaderRole).toBool()) return -1;
  bool ok = false;
  const int idx = cur->data(kActionIndexRole).toInt(&ok);
  return (ok && idx >= 0 && idx < m_actions.size()) ? idx : -1;
}

int LspCodeActionPopup::totalRowCount() const {
  return m_listWidget ? m_listWidget->count() : 0;
}

void LspCodeActionPopup::moveSelectableRow(int delta) {
  if (!m_listWidget || m_listWidget->count() == 0 || delta == 0) return;
  const int count = m_listWidget->count();
  int cur = m_listWidget->currentRow();
  if (cur < 0) cur = (delta > 0) ? -1 : count;
  for (int step = 0; step < count; ++step) {
    cur = (cur + (delta > 0 ? 1 : -1) + count) % count;
    const QListWidgetItem* cand = m_listWidget->item(cur);
    if (cand && !cand->data(kIsHeaderRole).toBool()) {
      m_listWidget->setCurrentRow(cur);
      m_listWidget->scrollToItem(cand);
      return;
    }
  }
}

void LspCodeActionPopup::selectNext() { moveSelectableRow(+1); }
void LspCodeActionPopup::selectPrevious() { moveSelectableRow(-1); }

bool LspCodeActionPopup::triggerCurrent() {
  const int idx = selectedActionIndex();
  if (idx < 0 || idx >= m_actions.size()) {
    glLogWarn("ui", QStringLiteral("triggerCurrent aborted: invalid selection index"),
              QStringLiteral("idx=%1 count=%2").arg(idx).arg(m_actions.size()));
    return false;
  }
  // Copy the selected action by value and emit BEFORE hiding so no focus/deactivation handler can invalidate it.
  const core::LspCodeActionItem chosen = m_actions.at(idx);
  glLogTrace("ui", QStringLiteral("Triggering selected code action"),
             QStringLiteral("idx=%1 title=%2 command=%3 hasEdit=%4")
                .arg(idx)
                .arg(chosen.title, chosen.commandId,
                     chosen.hasEdit ? QStringLiteral("1") : QStringLiteral("0")));
  emit actionTriggered(chosen);
  hide();
  return true;
}

void LspCodeActionPopup::popupAt(const QPoint& globalAnchor) {
  if (m_actions.isEmpty()) {
    glLogTrace("ui", QStringLiteral("popupAt skipped: m_actions is empty"));
    return;
  }
  QScreen* screen = QGuiApplication::screenAt(globalAnchor);
  if (!screen) screen = QGuiApplication::primaryScreen();
  const QRect avail = screen ? screen->availableGeometry() : QRect(0, 0, 1600, 960);

  const int w = width();
  const int h = height();
  const int maxX = (std::max)(avail.left() + 8, avail.right() - w - 8);
  const int maxY = (std::max)(avail.top() + 8, avail.bottom() - h - 8);
  const int x = std::clamp(globalAnchor.x() - kShadowMarginPx, avail.left() + 8, maxX);
  int y = globalAnchor.y() - kShadowMarginPx;
  if (y + h > avail.bottom() - 8 && (globalAnchor.y() - h - 24) >= avail.top() + 8) {
    y = globalAnchor.y() - h - 24;
  } else {
    y = std::clamp(y, avail.top() + 8, maxY);
  }
  move(x, y);
  show();
  raise();
}

void LspCodeActionPopup::updatePreviewFooter() {
  if (!m_previewLabel) return;
  const int idx = selectedActionIndex();
  if (idx < 0 || idx >= m_actions.size()) {
    m_previewLabel->clear();
    return;
  }
  const auto& act = m_actions.at(idx);
  if (act.hasEdit && !act.edit.isEmpty()) {
    const QString fullTip = act.previewTooltip();
    const QStringList tipLines = fullTip.split(QLatin1Char('\n'));
    if (tipLines.size() > 1) {
      m_previewLabel->setText(tipLines.mid(1, 2).join(QLatin1Char('\n')));
      return;
    }
  }
  m_previewLabel->setText(tr("Enter to apply  |  Esc to close"));
}

void LspCodeActionPopup::keyPressEvent(QKeyEvent* event) {
  if (!event) return;
  const int key = event->key();
  const auto mods =
      event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
  if (key == Qt::Key_Down || (mods == Qt::NoModifier && key == Qt::Key_J) ||
      (mods == Qt::ControlModifier && key == Qt::Key_N)) {
    selectNext();
    event->accept();
    return;
  }
  if (key == Qt::Key_Up || (mods == Qt::NoModifier && key == Qt::Key_K) ||
      (mods == Qt::ControlModifier && key == Qt::Key_P)) {
    selectPrevious();
    event->accept();
    return;
  }
  if (key == Qt::Key_Return || key == Qt::Key_Enter) {
    (void)triggerCurrent();
    event->accept();
    return;
  }
  if (key == Qt::Key_Escape) {
    hide();
    event->accept();
    return;
  }
  QFrame::keyPressEvent(event);
}

bool LspCodeActionPopup::eventFilter(QObject* watched, QEvent* event) {
  if (watched == m_listWidget && event && event->type() == QEvent::KeyPress) {
    keyPressEvent(static_cast<QKeyEvent*>(event));
    return true;
  }
  if (isVisible() && event != nullptr) {
    if (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) {
      const bool isKeyTarget =
          watched && (watched->isWidgetType() ||
                      (qApp && !qApp->focusWidget() && watched->isWindowType()));
      if (isKeyTarget) {
        auto* ke = static_cast<QKeyEvent*>(event);
        const int key = ke->key();
        const bool isPopupNavKey =
            (key == Qt::Key_Up || key == Qt::Key_Down || key == Qt::Key_Return ||
             key == Qt::Key_Enter || key == Qt::Key_Escape);
        if (event->type() == QEvent::ShortcutOverride) {
          if (isPopupNavKey) {
            ke->accept();
            return true;
          }
        } else if (isPopupNavKey) {
          if (key == Qt::Key_Down) {
            selectNext();
          } else if (key == Qt::Key_Up) {
            selectPrevious();
          } else if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            glLogTrace("ui", QStringLiteral("Triggering code action via Enter key"));
            (void)triggerCurrent();
          } else if (key == Qt::Key_Escape) {
            glLogTrace("ui", QStringLiteral("Dismissing code-action popup via Escape key"));
            hide();
          }
          ke->accept();
          return true;
        }
      }
    }
    if (event->type() == QEvent::MouseButtonPress) {
      auto* watchedWidget = qobject_cast<QWidget*>(watched);
      auto* watchedWindow = qobject_cast<QWindow*>(watched);
      const bool insidePopup =
          (watched == this) ||
          (watchedWidget != nullptr && (watchedWidget == this || isAncestorOf(watchedWidget))) ||
          (windowHandle() != nullptr && watchedWindow == windowHandle());
      if (!insidePopup) {
        glLogTrace("ui", QStringLiteral("Dismissing code-action popup on outside mouse press"),
                   watched ? QString::fromLatin1(watched->metaObject()->className())
                           : QStringLiteral("null"));
        // Dismiss without consuming the event so sibling gutter lightbulbs receive the click directly.
        hide();
      }
      return false;
    }
    if (event->type() == QEvent::ApplicationDeactivate) {
      glLogTrace("ui", QStringLiteral("Dismissing code-action popup on ApplicationDeactivate"));
      hide();
      return false;
    }
  }
  return QFrame::eventFilter(watched, event);
}

}  // namespace gridlock::ui
