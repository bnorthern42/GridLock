/**
 * @file WhatKeyPopup.hpp
 * @brief Non-activating theme-aware multi-column `what-key` chord overlay anchored inside `MainWindow`.
 */

#pragma once

#include "../../core/input/KeyChordTrie.hpp"

#include <QFrame>
#include <QIcon>
#include <QPoint>
#include <QRect>
#include <QString>
#include <QTimer>
#include <QVector>

namespace gridlock::ui {

class SnippetHoverCard;

class WhatKeyPopup : public QFrame {
  Q_OBJECT

 public:
  explicit WhatKeyPopup(QWidget* hostWindow = nullptr);
  ~WhatKeyPopup() override = default;

  /// @brief Populates and positions the overlay for `breadcrumb` and `entries`.
  void showChordMenu(const QString& breadcrumb,
                     const QVector<core::input::KeyChordChildEntry>& entries,
                     const QString& activeFilePath = QString());

  void dismiss();

  [[nodiscard]] QString breadcrumb() const noexcept { return m_breadcrumb; }
  [[nodiscard]] const QVector<core::input::KeyChordChildEntry>& entries() const noexcept {
    return m_entries;
  }
  [[nodiscard]] SnippetHoverCard* snippetHoverCard() noexcept { return m_snippetHoverCard; }

  /// @brief Simulates hovering entry `index` (used by mouse tracking and behavioral unit tests).
  bool previewSnippetAtEntry(int index, const QPoint& globalPos = QPoint());

 protected:
  void paintEvent(QPaintEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void leaveEvent(QEvent* event) override;
  void hideEvent(QHideEvent* event) override;

 private:
  struct CellRect {
    QRect rect;
    int entryIndex = -1;
  };

  void recomputeLayoutAndPlace();

  QWidget* m_hostWindow = nullptr;
  QString m_breadcrumb;
  QString m_activeFilePath;
  QVector<core::input::KeyChordChildEntry> m_entries;
  QVector<CellRect> m_cells;
  int m_hoveredIndex = -1;
  int m_columns = 3;
  int m_rowHeight = 26;
  int m_headerHeight = 32;
  QTimer* m_hoverTimer = nullptr;
  QPoint m_lastHoverGlobalPos;
  SnippetHoverCard* m_snippetHoverCard = nullptr;
  struct EntryIconCache {
    uint64_t generation = 0;
    QIcon groupIcon;
    QIcon snippetIcon;
    QIcon actionIcon;
  };
  mutable EntryIconCache m_iconCache;
};

}  // namespace gridlock::ui
