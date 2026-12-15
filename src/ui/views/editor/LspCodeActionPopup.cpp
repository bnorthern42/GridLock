/**
 * @file LspCodeActionPopup.cpp
 * @brief Implementation of `LspCodeActionPopup`.
 */

#include "LspCodeActionPopup.hpp"

#include "QtAwesome.h"

#include "../../../core/managers/ThemeManager.hpp"

#include <QAbstractItemView>
#include <QFont>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QListWidgetItem>
#include <QScreen>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {
constexpr int kActionIndexRole = Qt::UserRole;
constexpr int kIsHeaderRole = Qt::UserRole + 1;
}  // namespace

LspCodeActionPopup::LspCodeActionPopup(QWidget* parent) : QFrame(parent) {
  setObjectName(QStringLiteral("lspCodeActionPopup"));
  setWindowFlags(Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
  setFocusPolicy(Qt::StrongFocus);

  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(4, 4, 4, 4);
  layout->setSpacing(3);

  m_listWidget = new QListWidget(this);
  m_listWidget->setObjectName(QStringLiteral("lspCodeActionList"));
  m_listWidget->setFrameShape(QFrame::NoFrame);
  m_listWidget->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  m_listWidget->setSelectionMode(QAbstractItemView::SingleSelection);
  m_listWidget->setEditTriggers(QAbstractItemView::NoEditTriggers);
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
    if (!item || item->data(kIsHeaderRole).toBool()) return;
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
  const QColor selBg = pal.isDark ? accent.darker(165) : accent.lighter(175);
  const QString selFg = pal.isDark ? pal.contrastLightTextHex : accent.darker(130).name();

  setStyleSheet(QStringLiteral(
      "#lspCodeActionPopup { background: %1; border: 1px solid %2; border-radius: 6px; }\n"
      "#lspCodeActionList { background: transparent; border: none; outline: none; }\n"
      "#lspCodeActionList::item { padding: 4px 8px; border-radius: 4px; color: %3; }\n"
      "#lspCodeActionList::item:selected { background: %4; color: %5; }\n"
      "#lspCodeActionList::item:hover:!selected { background: %6; }\n"
      "#lspCodeActionPreview { background: %7; color: %8; border-top: 1px solid %9; "
      "padding: 4px 8px; border-radius: 3px; font-size: 9pt; }\n")
                    .arg(pal.canvasHex, pal.accentHex, pal.textHex, selBg.name(), selFg,
                         pal.headerHex, pal.surfaceHex, pal.mutedTextHex, pal.borderHex));
}

void LspCodeActionPopup::setActions(const QVector<core::LspCodeActionItem>& actions) {
  m_actions = actions;
  m_listWidget->clear();
  if (m_actions.isEmpty()) {
    m_previewLabel->clear();
    hide();
    return;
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

  int firstSelectableRow = -1;
  int firstPreferredRow = -1;
  int maxTextWidth = 240;
  const QFontMetrics fm(preferredFont);

  for (const auto cat : categories) {
    bool emittedHeader = false;
    for (int i = 0; i < m_actions.size(); ++i) {
      const auto& act = m_actions.at(i);
      if (act.category != cat) continue;
      if (!emittedHeader) {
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
  int listHeight = 8;
  for (int r = 0; r < visibleRows; ++r) {
    listHeight += (std::max)(22, m_listWidget->sizeHintForRow(r));
  }
  const int popupW = std::clamp(maxTextWidth + 24, 320, 580);
  const int popupH = std::clamp(listHeight + 56, 110, 420);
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
  if (idx < 0 || idx >= m_actions.size()) return false;
  const core::LspCodeActionItem chosen = m_actions.at(idx);
  hide();
  emit actionTriggered(chosen);
  return true;
}

void LspCodeActionPopup::popupAt(const QPoint& globalAnchor) {
  if (m_actions.isEmpty()) return;
  QScreen* screen = QGuiApplication::screenAt(globalAnchor);
  if (!screen) screen = QGuiApplication::primaryScreen();
  const QRect avail = screen ? screen->availableGeometry() : QRect(0, 0, 1600, 960);

  const int w = width();
  const int h = height();
  const int maxX = (std::max)(avail.left() + 8, avail.right() - w - 8);
  const int maxY = (std::max)(avail.top() + 8, avail.bottom() - h - 8);
  const int x = std::clamp(globalAnchor.x(), avail.left() + 8, maxX);
  int y = globalAnchor.y();
  if (y + h > avail.bottom() - 8 && (globalAnchor.y() - h - 24) >= avail.top() + 8) {
    y = globalAnchor.y() - h - 24;
  } else {
    y = std::clamp(y, avail.top() + 8, maxY);
  }
  move(x, y);
  show();
  raise();
  m_listWidget->setFocus();
}

void LspCodeActionPopup::updatePreviewFooter() {
  if (!m_previewLabel) return;
  const int idx = selectedActionIndex();
  if (idx < 0 || idx >= m_actions.size()) {
    m_previewLabel->clear();
    return;
  }
  const QString fullTip = m_actions.at(idx).previewTooltip();
  const QStringList tipLines = fullTip.split(QLatin1Char('\n'));
  if (tipLines.size() <= 1) {
    m_previewLabel->setText(tr("Enter to apply · Esc to dismiss"));
  } else {
    m_previewLabel->setText(tipLines.mid(1, 2).join(QLatin1Char('\n')));
  }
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
  return QFrame::eventFilter(watched, event);
}

}  // namespace gridlock::ui
