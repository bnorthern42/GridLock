/**
 * @file GitCommitGraphDelegate.hpp
 * @brief Custom QStyledItemDelegate rendering colorful multi-lane Git commit graphs
 *        and inline branch/remote/tag pill badges using ThemeManager palettes.
 */

#pragma once

#include "../../../core/git/GitCommitGraph.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QColor>
#include <QStyledItemDelegate>
#include <QVector>

namespace gridlock::ui {

/**
 * @class GitCommitGraphDelegate
 * @brief Paints SHA, smooth Bezier multi-lane commit graph, inline ref pill badges + subject,
 *        author, and compact date cells adapted to dark and light themes.
 */
class GitCommitGraphDelegate final : public QStyledItemDelegate {
  Q_OBJECT

 public:
  explicit GitCommitGraphDelegate(const core::git::GitCommitGraphModel* model,
                                  QObject* parent = nullptr);
  ~GitCommitGraphDelegate() override = default;

  /** @brief Returns a polarity-aware palette of distinct, legible lane colors. */
  [[nodiscard]] static QVector<QColor> lanePalette(const core::ThemeManager::ThemePalette& pal);

  [[nodiscard]] static int laneSpacingPx() noexcept { return 14; }
  [[nodiscard]] static int preferredGraphWidth(int maxLanes) noexcept;

  void paint(QPainter* painter,
             const QStyleOptionViewItem& option,
             const QModelIndex& index) const override;
  [[nodiscard]] QSize sizeHint(const QStyleOptionViewItem& option,
                               const QModelIndex& index) const override;

 private:
  void paintGraphCell(QPainter* painter,
                      const QRect& rect,
                      const core::git::GitCommitNode& commit,
                      const core::git::GitGraphRowLayout& layout,
                      const core::ThemeManager::ThemePalette& pal,
                      const QColor& rowBg) const;
  void paintMessageCell(QPainter* painter,
                        const QRect& rect,
                        const core::git::GitCommitNode& commit,
                        const core::ThemeManager::ThemePalette& pal,
                        bool selected) const;

  const core::git::GitCommitGraphModel* m_model = nullptr;
};

}  // namespace gridlock::ui
