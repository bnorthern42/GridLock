/**
 * @file WhichKeyPopup.cpp
 * @brief Implementation of frameless non-activating multi-column `WhichKeyPopup`.
 */

#include "WhichKeyPopup.hpp"

#include "../../core/editor/SnippetRegistry.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../views/editor/SnippetHoverCard.hpp"

#include <QtAwesome.h>

#include <QGuiApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>

#include <algorithm>

namespace gridlock::ui {
namespace {

QString formatCategoryLabel(const QString& rawLabel, bool showIndicator) {
  QString clean = rawLabel.trimmed();
  if (clean.startsWith(QLatin1Char('+'))) {
    clean = clean.mid(1).trimmed();
  }
  if (clean.isEmpty()) clean = QStringLiteral("Group");
  return showIndicator ? (QStringLiteral("+ ") + clean) : clean;
}

}  // namespace

WhichKeyPopup::WhichKeyPopup(QWidget* hostWindow)
    : QFrame(hostWindow),
      m_hostWindow(hostWindow),
      m_hoverTimer(new QTimer(this)) {
  setObjectName(QStringLiteral("whichKeyPopup"));
  setAccessibleName(tr("Which-Key popup"));
  setWindowFlags(Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
  setAttribute(Qt::WA_TranslucentBackground, true);
  setAttribute(Qt::WA_ShowWithoutActivating, true);
  setFocusPolicy(Qt::NoFocus);
  setMouseTracking(true);

  m_hoverTimer->setSingleShot(true);
  m_hoverTimer->setInterval(180);
  connect(m_hoverTimer, &QTimer::timeout, this, [this]() {
    if (m_hoveredIndex >= 0 && m_hoveredIndex < m_displayEntries.size()) {
      (void)previewSnippetAtEntry(m_hoveredIndex, m_lastHoverGlobalPos);
    }
  });
}

void WhichKeyPopup::showSequenceMenu(
    const core::keybindings::KeySequence& activeSequence,
    const QStringList& breadcrumbs,
    const std::vector<const core::keybindings::KeyBindingNode*>& children,
    const core::keybindings::WhichKeyPreferences& prefs,
    const QString& activeFilePath) {
  m_prefs = prefs;
  if (!prefs.enableWhichKey || children.empty()) {
    dismiss();
    return;
  }

  m_currentSequenceText =
      prefs.showCurrentKeySequence
          ? core::keybindings::formatKeySequenceDisplay(activeSequence, prefs.caseSensitiveKeybindings)
          : QString();
  m_breadcrumbText =
      prefs.showBreadcrumbs ? breadcrumbs.join(QStringLiteral(" -> ")) : QString();
  QVector<core::input::KeyStroke> legacySeq;
  legacySeq.reserve(static_cast<qsizetype>(activeSequence.size()));
  for (const auto& ks : activeSequence) {
    legacySeq.append(core::input::KeyStroke::fromBindingKeyStroke(ks));
  }
  m_legacyBreadcrumb = core::input::KeyChordTrie::formatBreadcrumb(legacySeq);
  m_activeFilePath = activeFilePath;
  m_hoveredIndex = -1;
  if (m_snippetHoverCard) m_snippetHoverCard->hide();

  m_displayEntries.clear();
  m_compatEntries.clear();
  m_displayEntries.reserve(static_cast<qsizetype>(children.size()));
  m_compatEntries.reserve(static_cast<qsizetype>(children.size()));

  for (const auto* ch : children) {
    if (!ch) continue;
    const bool isCat = (ch->type != core::keybindings::KeyBindingNodeType::Action) || !ch->children.empty();
    WhichKeyDisplayEntry de;
    de.keycap = ch->stroke.toDisplayString(prefs.caseSensitiveKeybindings);
    de.isCategory = isCat;
    de.isSnippet = ch->isSnippet;
    de.actionId = ch->actionId;
    de.snippetPrefix = ch->snippetPrefix;
    const QString rawLabel = ch->displayName.trimmed().isEmpty() ? de.keycap : ch->displayName.trimmed();
    de.label = isCat ? formatCategoryLabel(rawLabel, prefs.showCategoryIndicators) : rawLabel;
    if (prefs.showActionDescriptions && !ch->description.trimmed().isEmpty() &&
        ch->description.trimmed().compare(rawLabel, Qt::CaseInsensitive) != 0) {
      de.description = ch->description.trimmed();
    }

    core::input::KeyChordChildEntry ce;
    ce.stroke = core::input::KeyStroke::fromBindingKeyStroke(ch->stroke);
    ce.keycap = de.keycap;
    ce.label = de.label;
    ce.category = ch->description;
    ce.commandId = de.actionId;
    ce.snippetPrefix = de.snippetPrefix;
    ce.isGroup = de.isCategory;
    ce.isSnippet = de.isSnippet;

    m_displayEntries.append(std::move(de));
    m_compatEntries.append(std::move(ce));
  }

  recomputeLayoutAndPlace();
  if (!isVisible()) show();
  update();
}

void WhichKeyPopup::showChordMenu(const QString& breadcrumb,
                                  const QVector<core::input::KeyChordChildEntry>& entries,
                                  const QString& activeFilePath) {
  if (entries.isEmpty()) {
    dismiss();
    return;
  }
  m_prefs = core::keybindings::WhichKeyPreferences{};
  m_currentSequenceText.clear();
  m_breadcrumbText = breadcrumb;
  m_legacyBreadcrumb = breadcrumb;
  m_activeFilePath = activeFilePath;
  m_hoveredIndex = -1;
  if (m_snippetHoverCard) m_snippetHoverCard->hide();

  m_compatEntries = entries;
  m_displayEntries.clear();
  m_displayEntries.reserve(entries.size());
  for (const auto& e : entries) {
    WhichKeyDisplayEntry de;
    de.keycap = e.keycap;
    de.isCategory = e.isGroup;
    de.isSnippet = e.isSnippet;
    de.actionId = e.commandId;
    de.snippetPrefix = e.snippetPrefix;
    de.label = e.isGroup ? formatCategoryLabel(e.label, true) : e.label;
    m_displayEntries.append(std::move(de));
  }

  recomputeLayoutAndPlace();
  if (!isVisible()) show();
  update();
}

void WhichKeyPopup::dismiss() {
  m_hoverTimer->stop();
  m_hoveredIndex = -1;
  if (m_snippetHoverCard) m_snippetHoverCard->hide();
  hide();
}

void WhichKeyPopup::recomputeLayoutAndPlace() {
  const QFont uiFont = core::managers::ThemeManager::uiFont();
  setFont(uiFont);
  const QFontMetrics fm(uiFont);

  m_rowHeight = (std::max)(28, fm.height() + 12);
  m_headerHeight = (std::max)(34, fm.height() + 16);

  int maxCellW = 200;
  for (const auto& e : m_displayEntries) {
    const int keyW = (std::max)(30, fm.horizontalAdvance(e.keycap) + 16);
    int textW = fm.horizontalAdvance(e.label) + 38;
    if (!e.description.isEmpty()) {
      textW += fm.horizontalAdvance(QStringLiteral("  ") + e.description) + 8;
    }
    maxCellW = (std::max)(maxCellW, (std::min)(380, keyW + textW));
  }

  const int count = static_cast<int>(m_displayEntries.size());
  m_columns = (count <= 4) ? (std::min)(2, (std::max)(1, count))
            : (count <= 9) ? 3
                           : 4;

  const QRect hostGlobal =
      (m_hostWindow && m_hostWindow->isVisible())
          ? QRect(m_hostWindow->mapToGlobal(QPoint(0, 0)), m_hostWindow->size())
          : (QGuiApplication::primaryScreen()
                 ? QGuiApplication::primaryScreen()->availableGeometry()
                 : QRect(0, 0, 1280, 720));

  const int maxAllowedW = (std::max)(320, hostGlobal.width() - 24);
  while (m_columns > 1 && (m_columns * maxCellW + 28) > maxAllowedW) {
    --m_columns;
  }

  const int rows = (count + m_columns - 1) / m_columns;
  const int headerMinW = fm.horizontalAdvance(m_currentSequenceText) +
                         fm.horizontalAdvance(m_breadcrumbText) +
                         fm.horizontalAdvance(tr("Bksp: Up | Esc: Cancel")) + 72;
  const int desiredW = (std::max)(380, (std::max)(headerMinW, m_columns * maxCellW + 24));
  const int popupW = (std::min)(maxAllowedW, desiredW);
  const int popupH = (std::min)((std::max)(120, hostGlobal.height() - 32),
                                m_headerHeight + rows * m_rowHeight + 16);
  const int colW = (popupW - 24) / m_columns;

  m_cells.clear();
  m_cells.reserve(count);
  for (int idx = 0; idx < count; ++idx) {
    const int r = idx / m_columns;
    const int c = idx % m_columns;
    const QRect cell(12 + c * colW, m_headerHeight + 6 + r * m_rowHeight, colW - 6, m_rowHeight - 2);
    m_cells.append(CellRect{cell, idx});
  }

  resize(popupW, popupH);
  const int x = hostGlobal.right() - popupW - 16;
  const int y = hostGlobal.bottom() - popupH - 28;
  move((std::max)(hostGlobal.left() + 12, x), (std::max)(hostGlobal.top() + 12, y));
}

bool WhichKeyPopup::previewSnippetAtEntry(int index, const QPoint& globalPos) {
  if (index < 0 || index >= m_displayEntries.size()) return false;
  const auto& entry = m_displayEntries[index];
  if (!entry.isSnippet || entry.snippetPrefix.isEmpty()) {
    if (m_snippetHoverCard) m_snippetHoverCard->hide();
    return false;
  }

  const auto all = core::editor::SnippetRegistry::allResolvedSnippets();
  const QString fileLang = core::editor::SnippetRegistry::languageKeyForFile(m_activeFilePath);
  const core::editor::SnippetTemplate* best = nullptr;
  for (const auto& sn : all) {
    if (sn.prefix != entry.snippetPrefix) continue;
    if (!fileLang.isEmpty() && sn.language == fileLang) {
      best = &sn;
      break;
    }
    if (!best) best = &sn;
  }
  if (!best) return false;

  if (!m_snippetHoverCard) m_snippetHoverCard = new SnippetHoverCard(this);
  const QPoint anchor = globalPos.isNull() ? mapToGlobal(QPoint(16, 0)) : globalPos;
  m_snippetHoverCard->showSnippet(*best, anchor);
  return true;
}

void WhichKeyPopup::paintEvent(QPaintEvent*) {
  const auto pal = core::managers::ThemeManager::activePalette();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setRenderHint(QPainter::TextAntialiasing, true);

  QPainterPath bg;
  bg.addRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), 8.0, 8.0);
  p.fillPath(bg, QColor(pal.canvasHex));
  p.setPen(QPen(QColor(pal.accentHex), 1.0));
  p.drawPath(bg);

  const QFontMetrics fm(font());
  QFont semiboldFont = font();
  semiboldFont.setWeight(QFont::DemiBold);
  const QFontMetrics sfm(semiboldFont);

  // Header bar: optional sequence badge + optional breadcrumb on left, hints on right.
  const QString hintText = tr("Bksp: Up | Esc: Cancel");
  const int hintW = fm.horizontalAdvance(hintText) + 12;
  const int leftMaxRight = (std::max)(80, width() - hintW - 18);
  int hdrX = 14;

  if (!m_currentSequenceText.isEmpty()) {
    const int pillW = (std::min)(leftMaxRight - hdrX, sfm.horizontalAdvance(m_currentSequenceText) + 16);
    if (pillW > 20) {
      const QRectF pillRect(hdrX, 6, pillW, m_headerHeight - 12);
      QPainterPath pillPath;
      pillPath.addRoundedRect(pillRect, 4.0, 4.0);
      p.fillPath(pillPath, QColor(pal.headerHex));
      p.setPen(QPen(QColor(pal.accentHex), 1.0));
      p.drawPath(pillPath);
      p.setFont(semiboldFont);
      p.setPen(QColor(pal.accentHex));
      p.drawText(pillRect.adjusted(6, 0, -6, 0), Qt::AlignCenter,
                 sfm.elidedText(m_currentSequenceText, Qt::ElideLeft, static_cast<int>(pillRect.width()) - 12));
      hdrX += pillW + 10;
    }
  }

  const QString titleText = !m_breadcrumbText.isEmpty()
                                ? m_breadcrumbText
                                : (m_currentSequenceText.isEmpty() ? tr("Which-Key") : QString());
  if (!titleText.isEmpty() && leftMaxRight - hdrX > 24) {
    p.setFont(semiboldFont);
    p.setPen(QColor(pal.textHex));
    const QRect titleRect(hdrX, 4, leftMaxRight - hdrX, m_headerHeight - 8);
    p.drawText(titleRect, Qt::AlignLeft | Qt::AlignVCenter,
               sfm.elidedText(titleText, Qt::ElideMiddle, titleRect.width()));
  }

  p.setFont(font());
  p.setPen(QColor(pal.mutedTextHex));
  p.drawText(QRect(leftMaxRight, 4, width() - leftMaxRight - 14, m_headerHeight - 8),
             Qt::AlignRight | Qt::AlignVCenter,
             fm.elidedText(hintText, Qt::ElideLeft, width() - leftMaxRight - 14));

  p.setPen(QColor(pal.borderHex));
  p.drawLine(10, m_headerHeight, width() - 10, m_headerHeight);

  const uint64_t themeGen = core::managers::ThemeManager::instance().themeGeneration();
  if (m_iconCache.generation != themeGen) {
    const QColor accentCol(pal.accentHex);
    const QColor mutedCol(pal.mutedTextHex);
    m_iconCache.groupIcon = core::managers::ThemeManager::faIcon(fa::fa_folder_open, accentCol);
    m_iconCache.snippetIcon = core::managers::ThemeManager::faIcon(fa::fa_puzzle_piece, mutedCol);
    m_iconCache.actionIcon = core::managers::ThemeManager::faIcon(fa::fa_bolt, mutedCol);
    m_iconCache.generation = themeGen;
  }

  for (const auto& cell : m_cells) {
    const auto& entry = m_displayEntries[cell.entryIndex];
    if (cell.entryIndex == m_hoveredIndex) {
      QPainterPath hoverPath;
      hoverPath.addRoundedRect(QRectF(cell.rect), 4.0, 4.0);
      p.fillPath(hoverPath, QColor(pal.hoverHex));
    }

    const int keyW = (std::max)(26, sfm.horizontalAdvance(entry.keycap) + 12);
    const QRectF keyRect(cell.rect.left() + 4, cell.rect.top() + 3, keyW, cell.rect.height() - 6);
    QPainterPath capPath;
    capPath.addRoundedRect(keyRect, 4.0, 4.0);
    p.fillPath(capPath, QColor(pal.headerHex));
    p.setPen(QPen(QColor(entry.isCategory ? pal.accentHex : pal.borderHex), 1.0));
    p.drawPath(capPath);

    p.setFont(semiboldFont);
    p.setPen(QColor(pal.accentHex));
    p.drawText(keyRect, Qt::AlignCenter, entry.keycap);

    int textLeft = static_cast<int>(keyRect.right()) + 8;
    const QIcon& ic = entry.isCategory ? m_iconCache.groupIcon
                    : entry.isSnippet  ? m_iconCache.snippetIcon
                                       : m_iconCache.actionIcon;
    ic.paint(&p, QRect(textLeft, cell.rect.top() + (cell.rect.height() - 13) / 2, 13, 13));
    textLeft += 18;

    const int availW = (std::max)(20, cell.rect.right() - textLeft - 4);
    if (!entry.description.isEmpty() && availW > 110) {
      const QFont lblFont = entry.isCategory ? semiboldFont : font();
      const QFontMetrics lfm(lblFont);
      const int lblW = (std::min)(availW / 2 + 24, lfm.horizontalAdvance(entry.label) + 4);
      p.setFont(lblFont);
      p.setPen(QColor(entry.isCategory ? pal.accentHex : pal.textHex));
      p.drawText(QRect(textLeft, cell.rect.top(), lblW, cell.rect.height()),
                 Qt::AlignLeft | Qt::AlignVCenter,
                 lfm.elidedText(entry.label, Qt::ElideRight, lblW));

      const int descLeft = textLeft + lblW + 6;
      const int descW = cell.rect.right() - descLeft - 4;
      if (descW > 20) {
        p.setFont(font());
        p.setPen(QColor(pal.mutedTextHex));
        p.drawText(QRect(descLeft, cell.rect.top(), descW, cell.rect.height()),
                   Qt::AlignLeft | Qt::AlignVCenter,
                   fm.elidedText(entry.description, Qt::ElideRight, descW));
      }
    } else {
      const QFont lblFont = entry.isCategory ? semiboldFont : font();
      const QFontMetrics lfm(lblFont);
      p.setFont(lblFont);
      p.setPen(QColor(entry.isCategory ? pal.accentHex : pal.textHex));
      p.drawText(QRect(textLeft, cell.rect.top(), availW, cell.rect.height()),
                 Qt::AlignLeft | Qt::AlignVCenter,
                 lfm.elidedText(entry.label, Qt::ElideRight, availW));
    }
  }
}

void WhichKeyPopup::mouseMoveEvent(QMouseEvent* event) {
  if (!event) return;
  int hit = -1;
  for (const auto& c : m_cells) {
    if (c.rect.contains(event->pos())) {
      hit = c.entryIndex;
      break;
    }
  }
  if (hit != m_hoveredIndex) {
    m_hoveredIndex = hit;
    m_hoverTimer->stop();
    if (m_snippetHoverCard) m_snippetHoverCard->hide();
    if (m_hoveredIndex >= 0 && m_displayEntries[m_hoveredIndex].isSnippet) {
      m_lastHoverGlobalPos = event->globalPosition().toPoint();
      m_hoverTimer->start();
    }
    update();
  }
  QFrame::mouseMoveEvent(event);
}

void WhichKeyPopup::leaveEvent(QEvent* event) {
  m_hoverTimer->stop();
  m_hoveredIndex = -1;
  if (m_snippetHoverCard) m_snippetHoverCard->hide();
  update();
  QFrame::leaveEvent(event);
}

void WhichKeyPopup::hideEvent(QHideEvent* event) {
  m_hoverTimer->stop();
  if (m_snippetHoverCard) m_snippetHoverCard->hide();
  QFrame::hideEvent(event);
}

}  // namespace gridlock::ui
