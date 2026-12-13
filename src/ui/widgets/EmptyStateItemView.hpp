/**
 * @file EmptyStateItemView.hpp
 * @brief Lightweight header-only QAbstractItemView wrapper that paints centered muted empty-state guidance.
 */

#pragma once

#include <QColor>
#include <QPainter>
#include <QString>
#include <QTableWidget>
#include <QTreeView>
#include <QTreeWidget>
#include <functional>
#include <type_traits>
#include <utility>

#include "../../core/managers/ThemeManager.hpp"

namespace gridlock::ui {

/**
 * @class EmptyStateItemView
 * @brief Renders centered wrapped muted placeholder text whenever the view displays zero visible rows.
 */
template <typename BaseView>
class EmptyStateItemView final : public BaseView {
 public:
  /// @brief Callback returning the localized empty-state guidance string.
  using TextProvider = std::function<QString()>;

  /// @brief Constructs an `EmptyStateItemView` wrapping `BaseView` with placeholder `provider`.
  template <typename... Args>
  explicit EmptyStateItemView(TextProvider provider, Args&&... args)
      : BaseView(std::forward<Args>(args)...), m_provider(std::move(provider)) {
    syncEmptyStateProperty();
  }

  /// @brief Refreshes the `emptyStateText` dynamic Qt property from `m_provider`.
  void syncEmptyStateProperty() {
    this->setProperty("emptyStateText", m_provider ? m_provider() : QString());
  }

 protected:
  /// @brief Paints centered wrapped placeholder text when zero visible rows exist.
  void paintEvent(QPaintEvent* event) override {
    BaseView::paintEvent(event);
    if (!this->viewport() || hasVisibleRows()) return;
    const QString msg = m_provider ? m_provider() : QString();
    this->setProperty("emptyStateText", msg);
    if (msg.isEmpty()) return;
    QPainter p(this->viewport());
    const auto pal = gridlock::core::ThemeManager::activePalette();
    p.setPen(QColor(pal.mutedTextHex));
    p.setFont(gridlock::core::ThemeManager::uiFont());
    p.drawText(this->viewport()->rect().adjusted(12, 12, -12, -12),
               Qt::AlignCenter | Qt::TextWordWrap, msg);
  }

 private:
  bool hasVisibleRows() const {
    if constexpr (std::is_same_v<BaseView, QTableWidget>) {
      for (int r = 0; r < this->rowCount(); ++r) {
        if (!this->isRowHidden(r)) return true;
      }
      return false;
    } else if constexpr (std::is_same_v<BaseView, QTreeWidget>) {
      for (int i = 0; i < this->topLevelItemCount(); ++i) {
        if (auto* it = this->topLevelItem(i); it && !it->isHidden()) return true;
      }
      return false;
    } else {
      return this->model() && this->model()->rowCount() > 0;
    }
  }

  TextProvider m_provider;
};

}  // namespace gridlock::ui
