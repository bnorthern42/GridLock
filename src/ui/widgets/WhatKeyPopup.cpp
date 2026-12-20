/**
 * @file WhatKeyPopup.cpp
 * @brief Implementation of frameless non-activating multi-column `WhatKeyPopup`.
 */

#include "WhatKeyPopup.hpp"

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
#include <cmath>

namespace gridlock::ui {

WhatKeyPopup::WhatKeyPopup(QWidget* hostWindow)
    : QFrame(hostWindow),
      m_hostWindow(hostWindow),
      m_hoverTimer(new QTimer(this)) {
  setObjectName(QStringLiteral("whatKeyPopup"));
  setWindowFlags(Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
  setAttribute(Qt::WA_TranslucentBackground, true);
  setAttribute(Qt::WA_ShowWithoutActivating, true);
  setMouseTracking(true);

  m_hoverTimer->setSingleShot(true);
  m_hoverTimer->setInterval(180);
  connect(m_hoverTimer, &QTimer::timeout, this, [this]() {
    if (m_hoveredIndex >= 0 && m_hoveredIndex < m_entries.size()) {
      (void)previewSnippetAtEntry(m_hoveredIndex, m_lastHoverGlobalPos);
    }
  });
}

void WhatKeyPopup::showChordMenu(const QString& breadcrumb,
                                  const QVector<core::input::KeyChordChildEntry>& entries,
                                  const QString& activeFilePath) {
  if (entries.isEmpty()) {
    dismiss();
    return;
  }
  m_breadcrumb = breadcrumb;
  m_entries = entries;
  m_activeFilePath = activeFilePath;
  m_hoveredIndex = -1;
  if (m_snippetHoverCard) m_snippetHoverCard->hide();

  recomputeLayoutAndPlace();
  show();
  update();
}

void WhatKeyPopup::dismiss() {
  m_hoverTimer->stop();
  m_hoveredIndex = -1;
  if (m_snippetHoverCard) m_snippetHoverCard->hide();
  hide();
}

void WhatKeyPopup::recomputeLayoutAndPlace() {
  const QFont uiFont = core::managers::ThemeManager::uiFont();
  setFont(uiFont);
  const QFontMetrics fm(uiFont);

  m_rowHeight = (std::max)(26, fm.height() + 10);
  m_headerHeight = (std::max)(32, fm.height() + 14);

  int maxCellW = 190;
  for (const auto& e : m_entries) {
    const int keyW = (std::max)(28, fm.horizontalAdvance(e.keycap) + 16);
    const int lblW = fm.horizontalAdvance(e.label) + 34;
    maxCellW = (std::max)(maxCellW, (std::min)(300, keyW + lblW));
  }

  const int count = static_cast<int>(m_entries.size());
  m_columns = (count <= 4) ? (std::min)(2, (std::max)(1, count))
            : (count <= 9) ? 3
                           : 4;

  const QRect hostGlobal =
      (m_hostWindow && m_hostWindow->isVisible())
          ? QRect(m_hostWindow->mapToGlobal(QPoint(0, 0)), m_hostWindow->size())
          : (QGuiApplication::primaryScreen()
                 ? QGuiApplication::primaryScreen()->availableGeometry()
                 : QRect(0, 0, 1280, 800));

  while (m_columns > 1 && (m_columns * maxCellW + 28) > hostGlobal.width() - 24) {
    --m_columns;
  }

  const int rows = (count + m_columns - 1) / m_columns;
  const int popupW = (std::min)(hostGlobal.width() - 24, (std::max)(340, m_columns * maxCellW + 24));
  const int popupH = m_headerHeight + rows * m_rowHeight + 16;
  const int colW = (popupW - 24) / m_columns;

  m_cells.clear();
  m_cells.reserve(count);
  for (int idx = 0; idx < count; ++idx) {
    const int r = idx / m_columns;
    const int c = idx % m_columns;
    const QRect cell(12 + c * colW, m_headerHeight + 4 + r * m_rowHeight, colW - 6, m_rowHeight - 2);
    m_cells.append(CellRect{cell, idx});
  }

  resize(popupW, popupH);
  const int x = hostGlobal.right() - popupW - 16;
  const int y = hostGlobal.bottom() - popupH - 28;
  move((std::max)(hostGlobal.left() + 12, x), (std::max)(hostGlobal.top() + 12, y));
}

bool WhatKeyPopup::previewSnippetAtEntry(int index, const QPoint& globalPos) {
  if (index < 0 || index >= m_entries.size()) return false;
  const auto& entry = m_entries[index];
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

void WhatKeyPopup::paintEvent(QPaintEvent*) {
  const auto pal = core::managers::ThemeManager::activePalette();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setRenderHint(QPainter::TextAntialiasing, true);

  QPainterPath bg;
  bg.addRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), 8.0, 8.0);
  p.fillPath(bg, QColor(pal.canvasHex));
  p.setPen(QPen(QColor(pal.accentHex), 1.0));
  p.drawPath(bg);

  // Header bar: breadcrumb on left, Esc hint on right
  QFont hdrFont = font();
  hdrFont.setBold(true);
  p.setFont(hdrFont);
  p.setPen(QColor(pal.accentHex));
  p.drawText(QRect(14, 4, width() / 2, m_headerHeight - 8),
             Qt::AlignLeft | Qt::AlignVCenter,
             m_breadcrumb.isEmpty() ? QStringLiteral("What-Key") : m_breadcrumb);

  p.setFont(font());
  p.setPen(QColor(pal.mutedTextHex));
  p.drawText(QRect(width() / 2, 4, width() / 2 - 14, m_headerHeight - 8),
             Qt::AlignRight | Qt::AlignVCenter, tr("Esc to cancel"));

  p.setPen(QColor(pal.borderHex));
  p.drawLine(10, m_headerHeight, width() - 10, m_headerHeight);

  const QFontMetrics fm(font());
  QFont keyFont = font();
  keyFont.setBold(true);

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
    const auto& entry = m_entries[cell.entryIndex];
    if (cell.entryIndex == m_hoveredIndex) {
      QPainterPath hoverPath;
      hoverPath.addRoundedRect(QRectF(cell.rect), 4.0, 4.0);
      p.fillPath(hoverPath, QColor(pal.hoverHex));
    }

    const int keyW = (std::max)(24, fm.horizontalAdvance(entry.keycap) + 12);
    const QRectF keyRect(cell.rect.left() + 4, cell.rect.top() + 3, keyW, cell.rect.height() - 6);
    QPainterPath capPath;
    capPath.addRoundedRect(keyRect, 4.0, 4.0);
    p.fillPath(capPath, QColor(pal.headerHex));
    p.setPen(QPen(QColor(pal.borderHex), 1.0));
    p.drawPath(capPath);

    p.setFont(keyFont);
    p.setPen(QColor(pal.accentHex));
    p.drawText(keyRect, Qt::AlignCenter, entry.keycap);

    int textLeft = static_cast<int>(keyRect.right()) + 8;
    const QIcon& ic = entry.isGroup   ? m_iconCache.groupIcon
                    : entry.isSnippet ? m_iconCache.snippetIcon
                                      : m_iconCache.actionIcon;
    ic.paint(&p, QRect(textLeft, cell.rect.top() + (cell.rect.height() - 13) / 2, 13, 13));
    textLeft += 18;

    p.setFont(entry.isGroup ? keyFont : font());
    p.setPen(QColor(entry.isGroup ? pal.accentHex : pal.textHex));
    const QRect lblRect(textLeft, cell.rect.top(),
                        (std::max)(20, cell.rect.right() - textLeft - 2), cell.rect.height());
    p.drawText(lblRect, Qt::AlignLeft | Qt::AlignVCenter,
               fm.elidedText(entry.label, Qt::ElideRight, lblRect.width()));
  }
}

void WhatKeyPopup::mouseMoveEvent(QMouseEvent* event) {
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
    if (m_hoveredIndex >= 0 && m_entries[m_hoveredIndex].isSnippet) {
      m_lastHoverGlobalPos = event->globalPosition().toPoint();
      m_hoverTimer->start();
    }
    update();
  }
  QFrame::mouseMoveEvent(event);
}

void WhatKeyPopup::leaveEvent(QEvent* event) {
  m_hoverTimer->stop();
  m_hoveredIndex = -1;
  if (m_snippetHoverCard) m_snippetHoverCard->hide();
  update();
  QFrame::leaveEvent(event);
}

void WhatKeyPopup::hideEvent(QHideEvent* event) {
  m_hoverTimer->stop();
  if (m_snippetHoverCard) m_snippetHoverCard->hide();
  QFrame::hideEvent(event);
}

}  // namespace gridlock::ui
