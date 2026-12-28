/**
 * @file WhichKeyPopup.hpp
 * @brief Non-activating theme-aware multi-column Which-Key popup overlay powered by
 *        `KeyBindingNode` and `WhichKeyPreferences` (superseding `WhatKeyPopup`).
 */

#pragma once

#include "../../core/input/KeyChordTrie.hpp"
#include "../../core/keybindings/KeyBindingNode.hpp"
#include "../../core/keybindings/KeyStroke.hpp"

#include <QFrame>
#include <QIcon>
#include <QPoint>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVector>

#include <vector>

namespace gridlock::ui {

class SnippetHoverCard;

/// @brief Rendered row/cell item inside `WhichKeyPopup`.
struct WhichKeyDisplayEntry {
  QString keycap;
  QString label;
  QString description;
  QString actionId;
  QString snippetPrefix;
  bool isCategory = false;
  bool isSnippet = false;
};

/// @brief Frameless, non-focus-stealing multi-column Which-Key popup overlay anchored to the host window.
class WhichKeyPopup : public QFrame {
  Q_OBJECT

 public:
  explicit WhichKeyPopup(QWidget* hostWindow = nullptr);
  ~WhichKeyPopup() override = default;

  /// @brief Updates the existing popup in-place from live `KeyBindingTrie` resolution and `WhichKeyPreferences`.
  void showSequenceMenu(const core::keybindings::KeySequence& activeSequence,
                        const QStringList& breadcrumbs,
                        const std::vector<const core::keybindings::KeyBindingNode*>& children,
                        const core::keybindings::WhichKeyPreferences& prefs,
                        const QString& activeFilePath = QString());

  /// @brief Compatibility overload for legacy `KeyChordChildEntry` callers and snippet hover previews.
  void showChordMenu(const QString& breadcrumb,
                     const QVector<core::input::KeyChordChildEntry>& entries,
                     const QString& activeFilePath = QString());

  /// @brief Hides the popup and any active snippet hover card cleanly.
  void dismiss();

  [[nodiscard]] QString currentSequenceText() const noexcept { return m_currentSequenceText; }
  [[nodiscard]] QString breadcrumbText() const noexcept { return m_breadcrumbText; }
  [[nodiscard]] QString breadcrumb() const noexcept { return m_legacyBreadcrumb; }
  [[nodiscard]] const QVector<WhichKeyDisplayEntry>& displayedEntries() const noexcept { return m_displayEntries; }
  [[nodiscard]] const QVector<core::input::KeyChordChildEntry>& entries() const noexcept { return m_compatEntries; }
  [[nodiscard]] const core::keybindings::WhichKeyPreferences& activePreferences() const noexcept { return m_prefs; }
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
  QString m_currentSequenceText;
  QString m_breadcrumbText;
  QString m_legacyBreadcrumb;
  QString m_activeFilePath;
  core::keybindings::WhichKeyPreferences m_prefs;
  QVector<WhichKeyDisplayEntry> m_displayEntries;
  QVector<core::input::KeyChordChildEntry> m_compatEntries;
  QVector<CellRect> m_cells;
  int m_hoveredIndex = -1;
  int m_columns = 3;
  int m_rowHeight = 28;
  int m_headerHeight = 36;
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
